#include "fb.h"
#include "display_core.h"
#include "gpu_core.h"
#include "memory.h"
#include "vmm.h"
#include "sync.h"
#include "timer.h"

#include <zeroos/font8x8.h>

extern void serial_write_public(const char *text);
extern const char zeroos_build_revision[];

/* Multiboot2 boot-info tag types (info stream, not the header). */
#define MB2_INFO_TAG_END 0U
#define MB2_INFO_TAG_FRAMEBUFFER 8U

/* FB lives at a dedicated slice of the shared supervisor MMIO window:
 * +0x000000 Local APIC, +0x1000..+0x10000 IOAPICs, +0x100000 VMM self-test
 * (transient), so +0x20000000 stays clear of every existing mapping. */
#define FB_MMIO_WINDOW_OFFSET 0x20000000ULL
#define FB_MAX_BYTES (256ULL * 1024ULL * 1024ULL)
/* Mirror of vmm.c PHYS_MASK (52-bit physical frames); kept local so fb.c
 * does not reach into VMM-private headers. */
#define FB_PHYS_MASK 0x000ffffffffff000ULL

struct mb2_info_tag {
    uint32_t type;
    uint32_t size;
};

/* Multiboot2 info framebuffer tag (type 8), fixed 32-byte payload. */
struct mb2_info_tag_framebuffer {
    uint32_t type;
    uint32_t size;
    uint64_t address;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bpp;
    uint8_t fb_type; /* 0 indexed, 1 RGB, 2 EGA text */
    uint16_t reserved;
    uint8_t red_field;
    uint8_t red_position;
    uint8_t green_field;
    uint8_t green_position;
    uint8_t blue_field;
    uint8_t blue_position;
    uint8_t reserved2;
};

#define MB2_FB_TYPE_RGB 1U
#define MB2_FB_TYPE_TEXT 2U
#define MB2_INFO_MIN_TOTAL 16U
#define MB2_INFO_MAX_TOTAL (16ULL * 1024ULL * 1024ULL)
#define MB2_TAG_MIN_SIZE 8U

static struct zeroos_display_info display_state;
/* Section P: the single GPU command/resource core. The present path is its
 * only command producer today, so the core bounds it to one command in
 * flight and fails closed with -EIO if a present overruns the timeout. */
static struct zd_gpu_core present_gpu_core;
static struct zeroos_display_info boot_framebuffer;
static uint64_t fb_kernel_virtual;
static uint8_t boot_framebuffer_valid;
static const char *boot_framebuffer_error;
static struct spinlock present_lock;
static volatile uint32_t present_stopped;
static volatile uint32_t presents_in_flight;
/* Native channel layout from the Multiboot2 tag (audit D-65): kernel-private
 * conversion state. The ABI format enum stays depth-derived; these positions
 * drive XRGB<->native conversion so an RGB-order scanout is never mistaken
 * for BGR (previously every colour inverted on such panels). */
static uint8_t fb_red_position, fb_green_position, fb_blue_position;
static uint8_t fb_red_field, fb_green_field, fb_blue_field;
/* Set once userspace presents a full-width top band: the desktop owns the
 * panel and the serial console mirror stops scribbling over it (D-66). */
static volatile uint32_t fb_desktop_owned;
/* Set when the tag layout failed validation and the legacy BGR layout was
 * substituted instead (see fb_validate_geometry). Diagnostic only. */
static uint8_t fb_layout_fallback;

/* Converter defined with the pixel primitives below; the boot splash paints
 * before them and routes through it. */
void fb_convert_xrgb_to_native(uint32_t xrgb, uint8_t *destination);

static void fb_write_u64(uint64_t value) {
    char buffer[21];
    int pos=20;
    buffer[pos]='\0';
    if (value==0) {
        serial_write_public("0");
        return;
    }
    while (value && pos>0) {
        buffer[--pos]=(char)('0'+(value%10ULL));
        value/=10ULL;
    }
    serial_write_public(&buffer[pos]);
}

static const char *format_name(uint32_t format) {
    switch (format) {
    case ZEROOS_DISPLAY_FORMAT_RGB565: return "rgb565";
    case ZEROOS_DISPLAY_FORMAT_RGB888: return "rgb888";
    case ZEROOS_DISPLAY_FORMAT_XRGB8888: return "xrgb8888";
    case ZEROOS_DISPLAY_FORMAT_EGA_TEXT: return "ega-text";
    default: return "indexed";
    }
}

static uint32_t format_for_depth(uint8_t bpp, uint8_t fb_type) {
    if (fb_type==MB2_FB_TYPE_TEXT)
        return ZEROOS_DISPLAY_FORMAT_EGA_TEXT;
    if (bpp==32U)
        return ZEROOS_DISPLAY_FORMAT_XRGB8888;
    if (bpp==24U)
        return ZEROOS_DISPLAY_FORMAT_RGB888;
    if (bpp==16U)
        return ZEROOS_DISPLAY_FORMAT_RGB565;
    if (fb_type==0U)
        return ZEROOS_DISPLAY_FORMAT_INDEXED;
    return ZEROOS_DISPLAY_FORMAT_INDEXED;
}

static void degrade(const char *reason) {
    serial_write_public("ZEROOS: framebuffer unavailable (");
    serial_write_public(reason);
    serial_write_public("); serial console remains the display path.\n");
    serial_write_public("ZEROOS: display primitive degraded (serial-only).\n");
}

static int fb_validate_geometry(const struct mb2_info_tag_framebuffer *tag,
                                struct zeroos_display_info *out) {
    uint64_t bytes;
    uint64_t minimum_pitch;

    if (!tag || !out || tag->size<32U)
        return -1;
    if (!tag->address || !tag->width || !tag->height || !tag->pitch)
        return -1;
    if (tag->address & (ZEROOS_PAGE_SIZE-1ULL))
        return -1; /* unaligned LFB cannot be mapped page-wise yet */
    if (tag->fb_type!=MB2_FB_TYPE_RGB)
        return -1; /* indexed/text scanout has no linear RGB consumer */
    if (tag->bpp!=16U && tag->bpp!=24U && tag->bpp!=32U)
        return -1;
    minimum_pitch=((uint64_t)tag->width*(uint64_t)tag->bpp + 7ULL)/8ULL;
    if (tag->pitch<minimum_pitch)
        return -1;
    bytes=(uint64_t)tag->pitch*tag->height;
    if (!bytes || bytes>FB_MAX_BYTES)
        return -1;
    if ((tag->address & ~FB_PHYS_MASK)!=0)
        return -1;

    /* Channel layout (audit D-65): the tag's red/green/blue positions and
     * fields are the only truthful description of the scanout byte order.
     * They were previously ignored with BGR assumed, inverting every colour
     * on RGB-order panels. Honour a sane permutation (byte-aligned,
     * disjoint channels) exactly; on a degenerate tag (zeroed/duplicated
     * positions seen in the wild) fall back to the legacy BGR layout
     * instead of degrading the whole display — assumed-layout colour beats
     * no desktop. fb_layout_fallback marks the substitution for the
     * acquired-geometry diagnostic line in fb_init. */
    {
        int layout_ok=1;

        if (tag->bpp==32U || tag->bpp==24U) {
            const uint8_t positions[3]={tag->red_position,
                                        tag->green_position,
                                        tag->blue_position};
            uint32_t used=0;
            uint32_t limit=(tag->bpp==32U)?24U:16U;

            for (uint32_t i=0; i<3U && layout_ok; ++i) {
                uint32_t pos=positions[i];
                if (pos>limit || (pos&7U)!=0 ||
                    ((used>>(pos/8U))&1U)!=0)
                    layout_ok=0;
                else
                    used|=1U<<(pos/8U);
            }
        } else {
            const uint8_t positions[3]={tag->red_position,
                                        tag->green_position,
                                        tag->blue_position};
            const uint8_t fields[3]={tag->red_field,tag->green_field,
                                     tag->blue_field};

            for (uint32_t i=0; i<3U && layout_ok; ++i) {
                if (fields[i]<1U || fields[i]>8U ||
                    (uint32_t)positions[i]+fields[i]>16U) {
                    layout_ok=0;
                    break;
                }
                for (uint32_t j=i+1U; j<3U; ++j) {
                    uint32_t a0=positions[i], a1=a0+fields[i];
                    uint32_t b0=positions[j], b1=b0+fields[j];
                    if (a0<b1 && b0<a1)
                        layout_ok=0; /* overlapping channel fields */
                }
            }
        }
        if (layout_ok) {
            fb_red_position=tag->red_position;
            fb_green_position=tag->green_position;
            fb_blue_position=tag->blue_position;
            fb_red_field=tag->red_field;
            fb_green_field=tag->green_field;
            fb_blue_field=tag->blue_field;
            fb_layout_fallback=0;
        } else {
            fb_layout_fallback=1;
            if (tag->bpp==16U) {
                fb_red_position=11; fb_green_position=5;
                fb_blue_position=0;
                fb_red_field=5; fb_green_field=6; fb_blue_field=5;
            } else {
                fb_red_position=16; fb_green_position=8;
                fb_blue_position=0;
                fb_red_field=8; fb_green_field=8; fb_blue_field=8;
            }
        }
    }

    out->physical_address=tag->address;
    out->byte_size=bytes;
    out->width=tag->width;
    out->height=tag->height;
    out->pitch=tag->pitch;
    out->bpp=tag->bpp;
    out->format=format_for_depth(tag->bpp,tag->fb_type);
    out->flags=ZEROOS_DISPLAY_FLAG_PRESENT;
    return 0;
}

static int fb_map_and_verify(struct zeroos_display_info *info) {
    uint64_t page_count=(info->byte_size+ZEROOS_PAGE_SIZE-1ULL)/ZEROOS_PAGE_SIZE;
    uint64_t virtual_base=VMM_MMIO_BASE+FB_MMIO_WINDOW_OFFSET;
    uint64_t mapped=0;
    uint8_t probe_saved;
    volatile uint8_t *probe;

    for (; mapped<page_count; ++mapped) {
        if (vmm_map_mmio_page(virtual_base+mapped*ZEROOS_PAGE_SIZE,
                              info->physical_address+mapped*ZEROOS_PAGE_SIZE,
                              VMM_WRITABLE|VMM_CACHE_DISABLE|
                              VMM_NO_EXECUTE)!=0)
            break;
    }
    if (mapped!=page_count) {
        while (mapped) {
            --mapped;
            (void)vmm_unmap_mmio_page(virtual_base+mapped*ZEROOS_PAGE_SIZE);
        }
        return -1;
    }
    if (vmm_translate(virtual_base)!=info->physical_address) {
        for (mapped=0; mapped<page_count; ++mapped)
            (void)vmm_unmap_mmio_page(virtual_base+mapped*ZEROOS_PAGE_SIZE);
        return -1;
    }

    /* Non-destructive readback: capture byte 0, rewrite it, compare. A
     * device that cannot round-trip through the UC mapping is unfit for a
     * software scanout consumer. */
    probe=(volatile uint8_t *)virtual_base;
    probe_saved=probe[0];
    probe[0]=probe_saved;
    for (uint64_t flush=0; flush<ZEROOS_PAGE_SIZE; flush+=64ULL)
        (void)*(volatile uint8_t *)(virtual_base+flush);
    if (probe[0]!=probe_saved) {
        for (mapped=0; mapped<page_count; ++mapped)
            (void)vmm_unmap_mmio_page(virtual_base+mapped*ZEROOS_PAGE_SIZE);
        return -1;
    }

    fb_kernel_virtual=virtual_base;
    return 0;
}

/* Boot splash: the instant the framebuffer is acquired, before any userspace
 * runs, the kernel paints the whole panel and stamps the build revision. This
 * is the earliest possible on-screen proof of which image is booting and that
 * every scanout byte is writable on this hardware; the Ring-3 session later
 * overpaints it with the desktop. It also consumes the build_info revision
 * string, which would otherwise sit unread inside the image. */
static void fb_splash_pixel(uint32_t x, uint32_t y, uint32_t c) {
    uint32_t bytes_pp = (display_state.bpp + 7U) / 8U;
    volatile uint8_t *p = (volatile uint8_t *)(fb_kernel_virtual +
                          (uint64_t)y * display_state.pitch +
                          (uint64_t)x * bytes_pp);
    uint8_t native[4];

    /* c is an XRGB8888 word; the converter honours the tag's channel
     * positions, so the splash and console are correct on RGB- and
     * BGR-order panels alike (audit D-65). */
    fb_convert_xrgb_to_native(c, native);
    for (uint32_t i = 0; i < bytes_pp; ++i)
        p[i] = native[i];
}

/* ---- On-screen kernel console ----
 *
 * The serial port is invisible on a laptop without a null-modem cable, so
 * every line that reaches serial_write_public is mirrored here once the
 * framebuffer is live. On real hardware this turns the panel into the boot
 * log: a session that halts leaves its last "FAILED" line on screen instead
 * of a frozen splash. */
#define CONSOLE_LEFT 8U
#define CONSOLE_TOP 32U
#define CONSOLE_COLOUR 0xFFC7D0D9U

static struct spinlock console_lock;
static uint32_t console_x;
static uint32_t console_y;
static uint8_t console_ready;

static void console_scroll(void) {
    uint32_t bytes_pp = (display_state.bpp + 7U) / 8U;
    uint64_t rowbytes = (uint64_t)display_state.width * bytes_pp;
    uint8_t *base = (uint8_t *)(uint64_t)fb_kernel_virtual;
    uint32_t y;
    uint64_t i;

    for (y = CONSOLE_TOP; y + 8U < display_state.height; ++y) {
        uint8_t *dst = base + (uint64_t)y * display_state.pitch;
        const uint8_t *src = base + (uint64_t)(y + 8U) * display_state.pitch;
        for (i = 0; i < rowbytes; ++i)
            dst[i] = src[i];
    }
    for (y = display_state.height - 8U; y < display_state.height; ++y) {
        uint8_t *dst = base + (uint64_t)y * display_state.pitch;
        for (i = 0; i < rowbytes; ++i)
            dst[i] = 0;
    }
}

static void console_newline(void) {
    console_x = CONSOLE_LEFT;
    console_y += 8U;
    if (console_y + 8U > display_state.height) {
        console_scroll();
        console_y -= 8U;
    }
}

static void console_char(char c) {
    const unsigned char *glyph;
    uint32_t row, col;

    if (c == '\r')
        return;
    if (c == '\n') {
        console_newline();
        return;
    }
    if (console_x + 8U > display_state.width)
        console_newline();
    glyph = font8x8_glyph((unsigned char)c);
    for (row = 0; row < FONT8X8_ROWS; ++row) {
        uint32_t y = console_y + row;
        if (y >= display_state.height)
            continue;
        for (col = 0; col < 8U; ++col)
            if (glyph[row] & (0x80U >> col))
                fb_splash_pixel(console_x + col, y, CONSOLE_COLOUR);
    }
    console_x += 8U;
}

void fb_console_write(const char *text) {
    uint64_t flags;

    if (!text || !console_ready || fb_desktop_owned)
        return;
    flags = spin_lock_irqsave(&console_lock);
    for (; *text; ++text)
        console_char(*text);
    spin_unlock_irqrestore(&console_lock, flags);
}

static void fb_splash(void) {
    char line[96];
    uint64_t n = 0;
    uint32_t x, y;
    const char *s;

    if (!fb_present_active())
        return;
    for (y = 0; y < display_state.height; ++y)
        for (x = 0; x < display_state.width; ++x)
            fb_splash_pixel(x, y, 0xFF141B24U);
    for (y = 0; y < 27U && y < display_state.height; ++y)
        for (x = 0; x < display_state.width; ++x)
            fb_splash_pixel(x, y, 0xFF101418U);
    spinlock_init_rank(&console_lock,LOCK_RANK_LEAF);
    console_x = CONSOLE_LEFT;
    console_y = CONSOLE_TOP;
    console_ready = (display_state.height > CONSOLE_TOP + 16U) ? 1U : 0U;
    for (s = "ZEROOS  boot "; *s && n + 1 < sizeof(line); ++s)
        line[n++] = *s;
    for (s = zeroos_build_revision; *s && n + 1 < sizeof(line); ++s)
        line[n++] = *s;
    line[n] = 0;
    fb_console_write(line);
    fb_console_write("\n");
}

static void fb_parse_boot_descriptor(uint64_t multiboot_info) {
    const struct mb2_info_tag *tag;
    const struct mb2_info_tag *end;
    uint32_t total_size;

    boot_framebuffer=(struct zeroos_display_info){0};
    boot_framebuffer_valid=0;
    boot_framebuffer_error="no linear framebuffer tag";
    if (!multiboot_info) {
        boot_framebuffer_error="no boot info";
        return;
    }
    total_size=*(const uint32_t *)(uint64_t)multiboot_info;
    if (total_size<MB2_INFO_MIN_TOTAL || total_size>MB2_INFO_MAX_TOTAL) {
        boot_framebuffer_error="boot info size invalid";
        return;
    }

    tag=(const struct mb2_info_tag *)(uint64_t)(multiboot_info+8ULL);
    end=(const struct mb2_info_tag *)(uint64_t)(multiboot_info+total_size);
    while (tag<end && tag->type!=MB2_INFO_TAG_END &&
           tag->size>=MB2_TAG_MIN_SIZE) {
        if (tag->type==MB2_INFO_TAG_FRAMEBUFFER) {
            struct zeroos_display_info candidate={0};
            if (fb_validate_geometry((const struct
                                      mb2_info_tag_framebuffer *)tag,
                                      &candidate)==0) {
                boot_framebuffer=candidate;
                boot_framebuffer_valid=1;
                boot_framebuffer_error=0;
                return;
            }
            boot_framebuffer_error="framebuffer geometry invalid";
        }
        uint64_t step=(tag->size+7ULL)&~7ULL;
        if (step<8ULL)
            break;
        tag=(const struct mb2_info_tag *)((const uint8_t *)tag+step);
    }
}

int fb_capture_boot_descriptor(uint64_t multiboot_info) {
    fb_parse_boot_descriptor(multiboot_info);
    return boot_framebuffer_valid ? 0 : -1;
}

int fb_init(void) {
    display_state.flags=0;
    fb_kernel_virtual=0;
    spinlock_init_rank(&present_lock,LOCK_RANK_LEAF);
    gpu_core_init(&present_gpu_core);

    if (!boot_framebuffer_valid) {
        degrade(boot_framebuffer_error ? boot_framebuffer_error :
                "boot descriptor unavailable");
        return -1;
    }

    display_state=boot_framebuffer;
    memory_reserve_physical(display_state.physical_address,
                            display_state.byte_size);
    if (fb_map_and_verify(&display_state)!=0) {
        display_state.flags=0;
        degrade("MMIO map/readback failed");
        return -1;
    }
    fb_splash();
    serial_write_public("ZEROOS: framebuffer acquired: ");
    fb_write_u64(display_state.width);
    serial_write_public("x");
    fb_write_u64(display_state.height);
    serial_write_public(" pitch=");
    fb_write_u64(display_state.pitch);
    serial_write_public(" bpp=");
    fb_write_u64(display_state.bpp);
    serial_write_public(" format=");
    serial_write_public(format_name(display_state.format));
    serial_write_public(fb_layout_fallback ? " layout=legacyfallback(r" :
                                            " layout=tag(r");
    fb_write_u64(fb_red_position);
    serial_write_public("g");
    fb_write_u64(fb_green_position);
    serial_write_public("b");
    fb_write_u64(fb_blue_position);
    serial_write_public(") size=");
    fb_write_u64(display_state.byte_size);
    serial_write_public(" bytes.\n");
    serial_write_public("ZEROOS: display primitive ready.\n");
    serial_write_public("ZEROOS: framebuffer splash painted (build ");
    serial_write_public(zeroos_build_revision);
    serial_write_public(").\n");
    return 0;
}

const struct zeroos_display_info *fb_display_info(void) {
    return &display_state;
}

/* ---- Pixel-mapping primitives (DISPLAY_PRESENT scanout path) ---- */

int fb_present_active(void) {
    int live=(display_state.flags & ZEROOS_DISPLAY_FLAG_PRESENT) &&
             fb_kernel_virtual!=0;
    return display_present_admissible(
        live,__atomic_load_n(&present_stopped,__ATOMIC_ACQUIRE) != 0);
}

/* STOP_DISPLAY phase (section AF): after this point no scanout write can be
 * accepted, so a reboot during an active compositor present cannot race the
 * power cut. Idempotent; the console mirror also stops. */
void fb_stop_presentation(void) {
    __atomic_store_n(&present_stopped,1U,__ATOMIC_RELEASE);
}

/* In-flight scanout present accounting (section AF): a DISPLAY_PRESENT call
 * brackets its pixel copies with enter/leave, so the STOP_DISPLAY phase can
 * report exactly how many presents a power transition interrupted instead of
 * guessing from the mere presence of a scanout. */
void fb_present_enter(void) {
    __atomic_fetch_add(&presents_in_flight,1U,__ATOMIC_ACQ_REL);
}

void fb_present_leave(void) {
    __atomic_sub_fetch(&presents_in_flight,1U,__ATOMIC_ACQ_REL);
}

uint32_t fb_presents_in_flight(void) {
    return __atomic_load_n(&presents_in_flight,__ATOMIC_ACQUIRE);
}

/* ---- Section P: GPU command gating for the present path ---- */

/* Bracket one present command in the GPU core: at most one in flight, and
 * fail closed (-ZEROOS_EIO) while the core is hung. Returns 0 when the
 * present may proceed, or a negative ZEROOS_* errno. */
int fb_present_command_begin(void) {
    int rc = gpu_core_begin_command(&present_gpu_core, timer_ticks());
    if (rc == 0)
        return 0;
    if (rc == -16)
        return -ZEROOS_EBUSY;
    if (rc == -5)
        return -ZEROOS_EIO;
    return -ZEROOS_EINVAL;
}

void fb_present_command_end(int success) {
    (void)gpu_core_end_command(&present_gpu_core, timer_ticks(), success);
}

/* Hang watchdog tick (called from the monitor loop): a present that has
 * not completed within ZD_GPU_COMMAND_TIMEOUT_TICKS marks the core hung. */
void fb_present_command_tick(void) {
    gpu_core_tick(&present_gpu_core, timer_ticks());
}

/* Authorised GPU reset (kernel-only token): returns the core to READY after
 * a hang so the display service can recover by re-attaching. */
int fb_present_command_reset(void) {
    if (!fb_presentation_stopped())
        return gpu_core_reset(&present_gpu_core, ZD_GPU_RESET_AUTHORITY);
    return -ZEROOS_EINVAL;
}

int fb_present_command_hung(void) {
    return gpu_core_hung(&present_gpu_core);
}

int fb_presentation_stopped(void) {
    return __atomic_load_n(&present_stopped,__ATOMIC_ACQUIRE) != 0;
}

void fb_mark_desktop_owned(void) {
    __atomic_store_n(&fb_desktop_owned,1U,__ATOMIC_RELEASE);
}

static uint32_t fb_bytes_per_pixel(void) {
    return (display_state.bpp+7U)/8U;
}

int fb_write_pixels(uint32_t x, uint32_t y, uint32_t count,
                    const uint8_t *source) {
    uint32_t bytes_pp;
    uint64_t offset;
    volatile uint8_t *destination;
    uint64_t length;
    uint64_t flags;

    if (!source || !count || !fb_present_active())
        return -1;
    if (x>=display_state.width || y>=display_state.height ||
        count>display_state.width-x)
        return -1;
    bytes_pp=fb_bytes_per_pixel();
    offset=(uint64_t)y*display_state.pitch+(uint64_t)x*bytes_pp;
    if (offset+(uint64_t)count*bytes_pp>display_state.byte_size)
        return -1;
    destination=(volatile uint8_t *)(fb_kernel_virtual+offset);
    length=(uint64_t)count*bytes_pp;

    flags=spin_lock_irqsave(&present_lock);
    for (uint64_t i=0; i<length; ++i)
        destination[i]=source[i];
    spin_unlock_irqrestore(&present_lock,flags);
    return 0;
}

/* Sub-8-bit channel widening: replicate the high bits into the vacated low
 * positions (5->8: v<<3|v>>2; 6->8: v<<2|v>>4; 4->8: v<<4|v). */
static uint32_t fb_field_expand(uint32_t value, uint8_t field) {
    uint32_t wide=value;
    uint32_t bits=field;

    if (field==0U)
        return 0;
    if (field>=8U)
        return value&0xFFU;
    while (bits<8U) {
        wide=(wide<<field)|value;
        bits+=field;
    }
    return (wide>>(bits-8U))&0xFFU;
}

/* Native scanout bytes -> XRGB8888, honouring the boot tag's channel
 * positions/fields (audit D-65), for verification and feedback. */
static uint32_t fb_native_to_xrgb(const uint8_t *source) {
    uint32_t word=0;
    uint32_t bytes_pp=fb_bytes_per_pixel();
    uint32_t r,g,b;

    for (uint32_t i=0; i<bytes_pp; ++i)
        word|=(uint32_t)source[i]<<(8U*i);
    if (display_state.bpp==16U) {
        r=fb_field_expand((word>>fb_red_position)&
                          ((1U<<fb_red_field)-1U),fb_red_field);
        g=fb_field_expand((word>>fb_green_position)&
                          ((1U<<fb_green_field)-1U),fb_green_field);
        b=fb_field_expand((word>>fb_blue_position)&
                          ((1U<<fb_blue_field)-1U),fb_blue_field);
    } else {
        r=(word>>fb_red_position)&0xFFU;
        g=(word>>fb_green_position)&0xFFU;
        b=(word>>fb_blue_position)&0xFFU;
    }
    return 0xFF000000U|(r<<16)|(g<<8)|b;
}

/* XRGB8888 -> native scanout bytes, honouring the boot tag's channel
 * positions/fields. Exported for the DISPLAY_PRESENT syscall conversion. */
void fb_convert_xrgb_to_native(uint32_t xrgb, uint8_t *destination) {
    uint32_t r=(xrgb>>16)&0xFFU;
    uint32_t g=(xrgb>>8)&0xFFU;
    uint32_t b=xrgb&0xFFU;

    if (display_state.bpp==16U) {
        uint16_t packed=(uint16_t)(((r>>(8U-fb_red_field))<<fb_red_position) |
                                    ((g>>(8U-fb_green_field))<<fb_green_position) |
                                    ((b>>(8U-fb_blue_field))<<fb_blue_position));
        destination[0]=(uint8_t)(packed&0xFFU);
        destination[1]=(uint8_t)(packed>>8);
        return;
    }
    destination[fb_red_position/8U]=(uint8_t)r;
    destination[fb_green_position/8U]=(uint8_t)g;
    destination[fb_blue_position/8U]=(uint8_t)b;
    if (display_state.bpp==32U) {
        uint32_t used=(1U<<(fb_red_position/8U))|
                      (1U<<(fb_green_position/8U))|
                      (1U<<(fb_blue_position/8U));
        for (uint32_t i=0; i<4U; ++i)
            if (((used>>i)&1U)==0)
                destination[i]=0xFFU;
    }
}

int fb_read_pixel(uint32_t x, uint32_t y, uint32_t *xrgb_out) {
    uint32_t bytes_pp;
    uint64_t offset;
    const volatile uint8_t *source;
    uint8_t native[4];
    uint64_t flags;

    if (!xrgb_out || !fb_present_active())
        return -1;
    if (x>=display_state.width || y>=display_state.height)
        return -1;
    bytes_pp=fb_bytes_per_pixel();
    if (bytes_pp>4U)
        return -1;
    offset=(uint64_t)y*display_state.pitch+(uint64_t)x*bytes_pp;
    if (offset+bytes_pp>display_state.byte_size)
        return -1;
    source=(const volatile uint8_t *)(fb_kernel_virtual+offset);

    flags=spin_lock_irqsave(&present_lock);
    for (uint32_t i=0; i<bytes_pp; ++i)
        native[i]=source[i];
    spin_unlock_irqrestore(&present_lock,flags);
    *xrgb_out=fb_native_to_xrgb(native);
    return 0;
}

/* Deterministic probe pattern: opaque, non-uniform across both axes so a
 * swapped row/column or stale buffer cannot pass verification. */
uint32_t fb_probe_pixel(uint32_t x, uint32_t y) {
    return 0xFF000000U | ((x*1973U + y*9277U + 0x5A3C17U) & 0x00FFFFFFU);
}

int fb_fill_probe_native(uint8_t *destination, uint64_t capacity) {
    uint32_t bytes_pp;
    uint64_t stride;

    if (!destination || !fb_present_active())
        return -1;
    bytes_pp=fb_bytes_per_pixel();
    if (!bytes_pp || bytes_pp>4U)
        return -1;
    stride=(uint64_t)FB_PRESENT_PROBE_W*bytes_pp;
    if (capacity<stride*FB_PRESENT_PROBE_H)
        return -1;
    for (uint32_t row=0; row<FB_PRESENT_PROBE_H; ++row) {
        for (uint32_t column=0; column<FB_PRESENT_PROBE_W; ++column) {
            fb_convert_xrgb_to_native(fb_probe_pixel(column,row),
                              destination+row*stride+column*bytes_pp);
        }
    }
    return 0;
}

int fb_probe_verify(void) {
    if (!fb_present_active())
        return -1;
    for (uint32_t row=0; row<FB_PRESENT_PROBE_H; ++row) {
        for (uint32_t column=0; column<FB_PRESENT_PROBE_W; ++column) {
            uint32_t pixel=0;
            if (fb_read_pixel(column,row,&pixel)!=0)
                return -1;
            if (pixel!=fb_probe_pixel(column,row))
                return -1;
        }
    }
    return 0;
}
