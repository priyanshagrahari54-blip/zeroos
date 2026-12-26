#include "intel_ironlake.h"
#include "intel_ironlake_core.h"
#include "pci.h"
#include "kstring.h"
#include "sync.h"
#include "interrupts.h"
#include "wait.h"
#include "timer.h"
#include "task.h"
#include "syscall.h"

/* Intel Ironlake/Arrandale display register locations. These are read-only in
 * this probe. BAR0 must already have firmware memory decoding enabled. */
#define IRONLAKE_VENDOR_ID       0x8086U
#define IRONLAKE_DEVICE_ID       0x0046U
#define IRONLAKE_LENOVO_SUBVENDOR 0x17aaU
#define IRONLAKE_G560_SUBDEVICE  0x3920U
#define IRONLAKE_G560_REVISION   0x02U
#define IRONLAKE_MMIO_SPAN       0x80000ULL
#define IRONLAKE_PIPE_A_CONF     0x70008U
#define IRONLAKE_PIPE_B_CONF     0x71008U
#define IRONLAKE_PIPE_A_HTOTAL   0x60000U
#define IRONLAKE_PIPE_A_VTOTAL   0x6000cU
#define IRONLAKE_PIPE_B_HTOTAL   0x61000U
#define IRONLAKE_PIPE_B_VTOTAL   0x6100cU
#define IRONLAKE_PIPE_A_SRC      0x6001cU
#define IRONLAKE_PIPE_B_SRC      0x6101cU
#define IRONLAKE_PLANE_A_CTRL    0x70180U
#define IRONLAKE_PLANE_A_STRIDE  0x70188U
#define IRONLAKE_PLANE_A_SURFACE 0x7019cU
#define IRONLAKE_PLANE_B_CTRL    0x71180U
#define IRONLAKE_PLANE_B_STRIDE  0x71188U
#define IRONLAKE_PLANE_B_SURFACE 0x7119cU
#define IRONLAKE_PIPE_ENABLE     (1U<<31)
#define IRONLAKE_PLANE_ENABLE    (1U<<31)
#define IRONLAKE_PLANE_GAMMA     (1U<<30)
#define IRONLAKE_PIPE_GAMMA_MODE_MASK (3U<<24)
#define IRONLAKE_LGC_PALETTE_A   0x4a000U
#define IRONLAKE_LGC_PALETTE_B   0x4a800U
#define IRONLAKE_LGC_PALETTE_ENTRIES 256U
#define IRONLAKE_PIPE_A_STAT      0x70024U
#define IRONLAKE_PIPE_B_STAT      0x71024U
#define IRONLAKE_PIPESTAT_VBLANK_ENABLE (1U<<17)
#define IRONLAKE_PIPESTAT_VBLANK_STATUS (1U<<1)
#define IRONLAKE_PIPESTAT_ENABLE_MASK 0x7fff0000U
#define IRONLAKE_DEIMR            0x44004U
#define IRONLAKE_DEIIR            0x44008U
#define IRONLAKE_DEIER            0x4400cU
#define IRONLAKE_DE_MASTER_IRQ    (1U<<31)
#define IRONLAKE_DE_PIPE_A_VBLANK (1U<<7)
#define IRONLAKE_DE_PIPE_B_VBLANK (1U<<15)

static struct intel_ironlake_status status;
static volatile uint32_t *mmio;
static volatile uint32_t *mmio_rw;
static volatile uint32_t *ggtt_ro;
static struct pci_device *matched_device;
static struct spinlock gamma_lock;
static volatile uint64_t vblank_count;
static struct spinlock vblank_wait_lock;
static struct wait_queue vblank_waiters;
static uint32_t vblank_event_mask;
static int vblank_vector=-1;
static int probe_complete;
static int probe_result;

static int ironlake_supported_variant(void) {
    return matched_device &&
           matched_device->subsystem_vendor==IRONLAKE_LENOVO_SUBVENDOR &&
           matched_device->subsystem_device==IRONLAKE_G560_SUBDEVICE &&
           matched_device->revision==IRONLAKE_G560_REVISION;
}

static uint32_t mmio_read(uint32_t offset) {
    if (!mmio || offset>IRONLAKE_MMIO_SPAN-4U || (offset&3U))
        return 0xffffffffU;
    return mmio[offset/4U];
}

static uint32_t encoded_dimension(uint32_t value, uint32_t shift) {
    return ((value>>shift)&0xffffU)+1U;
}

static volatile uint32_t *ensure_mmio_writable(void) {
    if (!mmio_rw && matched_device)
        mmio_rw=(volatile uint32_t *)pci_map_assigned_display_bar(
            matched_device,0,IRONLAKE_MMIO_SPAN);
    return mmio_rw;
}

static void ironlake_inspect_surface(uint32_t surface, uint32_t stride,
                                     uint32_t height, uint32_t *pte_out,
                                     uint64_t *physical_out,
                                     uint32_t *page_count_out,
                                     uint32_t *valid_pages_out) {
    if (!ggtt_ro || !pte_out || !physical_out || !page_count_out ||
        !valid_pages_out)
        return;
    (void)ironlake_gtt_scan_surface(ggtt_ro,surface,stride,height,
                                    status.ggtt_bytes,pte_out,physical_out,
                                    page_count_out,valid_pages_out);
}

static void ironlake_probe_ggtt(void) {
    uint32_t bytes;
    if (!ironlake_supported_variant() || !mmio)
        return;
    status.pgetbl_ctl=mmio_read(0x02020U);
    status.ggtt_enabled=(status.pgetbl_ctl&IRONLAKE_PGETBL_ENABLE)!=0;
    bytes=ironlake_gtt_size_bytes(status.pgetbl_ctl);
    status.ggtt_bytes=bytes;
    if (!status.ggtt_enabled || !bytes || bytes>IRONLAKE_GGTT_MAX_BYTES)
        return;
    /* Ironlake Gen5's CPU GGTT alias is GTTMMADR + 2 MiB. Map only the
     * byte count declared in the live PGETBL_CTL and never write a PTE. */
    ggtt_ro=(volatile uint32_t *)pci_map_assigned_display_bar_readonly_window(
        matched_device,0,IRONLAKE_GGTT_BAR_OFFSET,bytes);
    if (!ggtt_ro)
        return;
    status.ggtt_mapped=1;
    if (status.pipe_a_enabled && status.plane_a_enabled)
        ironlake_inspect_surface(status.plane_a_surface,
                                 status.plane_a_stride,
                                 status.pipe_a_height,
                                 &status.plane_a_surface_pte,
                                 &status.plane_a_surface_phys,
                                 &status.plane_a_gtt_pages,
                                 &status.plane_a_gtt_valid_pages);
    if (status.pipe_b_enabled && status.plane_b_enabled)
        ironlake_inspect_surface(status.plane_b_surface,
                                 status.plane_b_stride,
                                 status.pipe_b_height,
                                 &status.plane_b_surface_pte,
                                 &status.plane_b_surface_phys,
                                 &status.plane_b_gtt_pages,
                                 &status.plane_b_gtt_valid_pages);
}

static void ironlake_vblank_irq(uint8_t vector,
                                struct interrupt_frame *frame,
                                void *context) {
    uint32_t pending,ack_count=0;
    (void)vector;
    (void)frame;
    (void)context;
    if (!mmio_rw || !vblank_event_mask)
        return;
    pending=mmio_rw[IRONLAKE_DEIIR/4U]&vblank_event_mask;
    if (!pending)
        return;
    if (pending&IRONLAKE_DE_PIPE_A_VBLANK) {
        uint32_t stat=mmio_rw[IRONLAKE_PIPE_A_STAT/4U];
        mmio_rw[IRONLAKE_PIPE_A_STAT/4U]=
            (stat&IRONLAKE_PIPESTAT_ENABLE_MASK)|
            IRONLAKE_PIPESTAT_VBLANK_STATUS;
        ++ack_count;
    }
    if (pending&IRONLAKE_DE_PIPE_B_VBLANK) {
        uint32_t stat=mmio_rw[IRONLAKE_PIPE_B_STAT/4U];
        mmio_rw[IRONLAKE_PIPE_B_STAT/4U]=
            (stat&IRONLAKE_PIPESTAT_ENABLE_MASK)|
            IRONLAKE_PIPESTAT_VBLANK_STATUS;
        ++ack_count;
    }
    mmio_rw[IRONLAKE_DEIIR/4U]=pending; /* W1C the serviced display events */
    if (ack_count) {
        uint64_t flags=spin_lock_irqsave(&vblank_wait_lock);
        __atomic_fetch_add(&vblank_count,(uint64_t)ack_count,__ATOMIC_RELAXED);
        spin_unlock_irqrestore(&vblank_wait_lock,flags);
        (void)wait_queue_wake_all(&vblank_waiters);
    }
}

static int __attribute__((unused)) enable_vblank_interrupts(void) {
    uint32_t pipe_mask=0,event_mask=0,de_mask,de_enable;
    int vector;
    /* Do not arm unvalidated interrupt writes on another OEM's 0046 board. */
    if (!ironlake_supported_variant() || !pci_msi_supported())
        return 0;
    if (status.pipe_a_enabled && status.plane_a_enabled) {
        pipe_mask|=1U;
        event_mask|=IRONLAKE_DE_PIPE_A_VBLANK;
    }
    if (status.pipe_b_enabled && status.plane_b_enabled) {
        pipe_mask|=2U;
        event_mask|=IRONLAKE_DE_PIPE_B_VBLANK;
    }
    if (!event_mask)
        return 0;
    vector=irq_vector_alloc(ironlake_vblank_irq,&status);
    if (vector<0)
        return 0;
    if (pci_enable_msi(matched_device,(uint8_t)vector)!=0) {
        (void)irq_vector_free(vector);
        return 0;
    }
    spin_lock(&gamma_lock);
    if (!ensure_mmio_writable()) {
        spin_unlock(&gamma_lock);
        pci_disable_msi(matched_device);
        (void)irq_vector_free(vector);
        return 0;
    }
    vblank_event_mask=event_mask;
    vblank_vector=vector;
    __atomic_store_n(&vblank_count,0,__ATOMIC_RELAXED);
    /* Mask while clearing stale events and arming the per-pipe status bits. */
    de_mask=mmio_rw[IRONLAKE_DEIMR/4U]|event_mask;
    mmio_rw[IRONLAKE_DEIMR/4U]=de_mask;
    mmio_rw[IRONLAKE_DEIIR/4U]=event_mask;
    if (pipe_mask&1U) {
        uint32_t stat=mmio_rw[IRONLAKE_PIPE_A_STAT/4U];
        mmio_rw[IRONLAKE_PIPE_A_STAT/4U]=
            (stat&IRONLAKE_PIPESTAT_ENABLE_MASK)|
            IRONLAKE_PIPESTAT_VBLANK_ENABLE|
            IRONLAKE_PIPESTAT_VBLANK_STATUS;
    }
    if (pipe_mask&2U) {
        uint32_t stat=mmio_rw[IRONLAKE_PIPE_B_STAT/4U];
        mmio_rw[IRONLAKE_PIPE_B_STAT/4U]=
            (stat&IRONLAKE_PIPESTAT_ENABLE_MASK)|
            IRONLAKE_PIPESTAT_VBLANK_ENABLE|
            IRONLAKE_PIPESTAT_VBLANK_STATUS;
    }
    de_enable=mmio_rw[IRONLAKE_DEIER/4U];
    mmio_rw[IRONLAKE_DEIER/4U]=de_enable|IRONLAKE_DE_MASTER_IRQ|event_mask;
    __asm__ volatile ("" ::: "memory");
    mmio_rw[IRONLAKE_DEIMR/4U]=de_mask&~event_mask;
    status.vblank_pipe_mask=(uint8_t)pipe_mask;
    status.vblank_irq_enabled=1;
    spin_unlock(&gamma_lock);
    klog("ZEROOS: Ironlake vblank IRQ armed on pipe mask=%u via MSI vector=%u.",
         pipe_mask,(uint32_t)vector);
    return 1;
}

const struct intel_ironlake_status *intel_ironlake_status(void) {
    return &status;
}

int intel_ironlake_copy_hw_state(struct zeroos_display_hw_state *out) {
    if (!out)
        return -22; /* EINVAL */
    if (!status.detected)
        return -19; /* ENODEV */
    memset(out,0,sizeof(*out));
    out->version=ZEROOS_DISPLAY_HW_STATE_VERSION;
    out->size=(uint32_t)sizeof(*out);
    out->flags=ZEROOS_DISPLAY_HW_FLAG_MATCHED;
    if (status.mmio_mapped)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_MMIO_MAPPED;
    if (status.supported_variant)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_TARGET_VARIANT;
    if (status.vblank_irq_enabled)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_VBLANK_IRQ;
    if (status.pipe_a_enabled && status.plane_a_enabled)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_PIPE_A_ACTIVE;
    if (status.pipe_b_enabled && status.plane_b_enabled)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_PIPE_B_ACTIVE;
    if (status.ggtt_enabled)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_GGTT_ENABLED;
    if (status.ggtt_mapped)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_GGTT_MAPPED;
    if (status.plane_a_surface_pte&IRONLAKE_GTT_PTE_VALID)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_SURFACE_A_VALID;
    if (status.plane_b_surface_pte&IRONLAKE_GTT_PTE_VALID)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_SURFACE_B_VALID;
    if (status.plane_a_gtt_pages &&
        status.plane_a_gtt_pages==status.plane_a_gtt_valid_pages)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_SURFACE_A_MAPPED;
    if (status.plane_b_gtt_pages &&
        status.plane_b_gtt_pages==status.plane_b_gtt_valid_pages)
        out->flags|=ZEROOS_DISPLAY_HW_FLAG_SURFACE_B_MAPPED;
    out->pgetbl_ctl=status.pgetbl_ctl;
    out->ggtt_bytes=status.ggtt_bytes;
    out->plane_a_surface_pte=status.plane_a_surface_pte;
    out->plane_b_surface_pte=status.plane_b_surface_pte;
    out->plane_a_gtt_pages=status.plane_a_gtt_pages;
    out->plane_b_gtt_pages=status.plane_b_gtt_pages;
    out->plane_a_gtt_valid_pages=status.plane_a_gtt_valid_pages;
    out->plane_b_gtt_valid_pages=status.plane_b_gtt_valid_pages;
    out->plane_a_surface_phys=status.plane_a_surface_phys;
    out->plane_b_surface_phys=status.plane_b_surface_phys;
    out->pipe_a_conf=status.pipe_a_conf;
    out->pipe_a_src=status.pipe_a_src;
    out->pipe_a_width=status.pipe_a_width;
    out->pipe_a_height=status.pipe_a_height;
    out->pipe_a_htotal=status.pipe_a_htotal;
    out->pipe_a_vtotal=status.pipe_a_vtotal;
    out->plane_a_ctrl=status.plane_a_ctrl;
    out->plane_a_stride=status.plane_a_stride;
    out->plane_a_surface=status.plane_a_surface;
    out->pipe_b_conf=status.pipe_b_conf;
    out->pipe_b_src=status.pipe_b_src;
    out->pipe_b_width=status.pipe_b_width;
    out->pipe_b_height=status.pipe_b_height;
    out->pipe_b_htotal=status.pipe_b_htotal;
    out->pipe_b_vtotal=status.pipe_b_vtotal;
    out->plane_b_ctrl=status.plane_b_ctrl;
    out->plane_b_stride=status.plane_b_stride;
    out->plane_b_surface=status.plane_b_surface;
    return 0;
}

int intel_ironlake_probe(void) {
    struct pci_device *device=0;
    uint32_t i;
    if (probe_complete)
        return probe_result;
    probe_complete=1;
    spinlock_init(&vblank_wait_lock);
    wait_queue_init(&vblank_waiters);
    for (i=0; i<pci_device_count(); ++i) {
        struct pci_device *candidate=pci_device_at(i);
        if (candidate && candidate->class_code==0x03U &&
            candidate->vendor==IRONLAKE_VENDOR_ID &&
            candidate->device==IRONLAKE_DEVICE_ID) {
            device=candidate;
            break;
        }
    }
    if (!device)
        return 0;
    status.detected=1;
    matched_device=device;
    status.supported_variant=(uint8_t)ironlake_supported_variant();
    spinlock_init(&gamma_lock);
    klog("ZEROOS: Intel Ironlake display matched PCI %02x:%02x.%u subsystem=%04x:%04x rev=%02x target_variant=%u.",
         device->bus,device->slot,device->function,
         device->subsystem_vendor,device->subsystem_device,device->revision,
         status.supported_variant);

    /* BAR sizing of an active display controller is intentionally avoided.
     * The Gen5 driver maps only the documented first 512 KiB register window,
     * read-only, and only if firmware has already enabled memory decoding. */
    mmio=(volatile uint32_t *)pci_map_assigned_display_bar_readonly(
        device,0,IRONLAKE_MMIO_SPAN);
    if (!mmio) {
        klog("ZEROOS: Ironlake read-only MMIO unavailable; preserving firmware scanout, no modeset attempted.");
        probe_result=-1;
        return probe_result;
    }
    status.mmio_mapped=1;
    status.pipe_a_conf=mmio_read(IRONLAKE_PIPE_A_CONF);
    status.pipe_b_conf=mmio_read(IRONLAKE_PIPE_B_CONF);
    if (status.pipe_a_conf==0xffffffffU &&
        status.pipe_b_conf==0xffffffffU) {
        status.mmio_mapped=0;
        klog("ZEROOS: Ironlake BAR0 mapped but pipe registers read all-ones; refusing hardware gamma/modeset.");
        probe_result=-1;
        return probe_result;
    }
    status.pipe_a_src=mmio_read(IRONLAKE_PIPE_A_SRC);
    status.pipe_b_src=mmio_read(IRONLAKE_PIPE_B_SRC);
    status.pipe_a_width=encoded_dimension(status.pipe_a_src,16);
    status.pipe_a_height=encoded_dimension(status.pipe_a_src,0);
    status.pipe_b_width=encoded_dimension(status.pipe_b_src,16);
    status.pipe_b_height=encoded_dimension(status.pipe_b_src,0);
    status.pipe_a_htotal=encoded_dimension(mmio_read(IRONLAKE_PIPE_A_HTOTAL),16);
    status.pipe_a_vtotal=encoded_dimension(mmio_read(IRONLAKE_PIPE_A_VTOTAL),16);
    status.pipe_b_htotal=encoded_dimension(mmio_read(IRONLAKE_PIPE_B_HTOTAL),16);
    status.pipe_b_vtotal=encoded_dimension(mmio_read(IRONLAKE_PIPE_B_VTOTAL),16);
    status.plane_a_ctrl=mmio_read(IRONLAKE_PLANE_A_CTRL);
    status.plane_b_ctrl=mmio_read(IRONLAKE_PLANE_B_CTRL);
    status.plane_a_enabled=(status.plane_a_ctrl&IRONLAKE_PLANE_ENABLE)!=0;
    status.plane_b_enabled=(status.plane_b_ctrl&IRONLAKE_PLANE_ENABLE)!=0;
    status.plane_a_gamma_enabled=(status.plane_a_ctrl&IRONLAKE_PLANE_GAMMA)!=0;
    status.plane_b_gamma_enabled=(status.plane_b_ctrl&IRONLAKE_PLANE_GAMMA)!=0;
    status.plane_a_stride=mmio_read(IRONLAKE_PLANE_A_STRIDE);
    status.plane_b_stride=mmio_read(IRONLAKE_PLANE_B_STRIDE);
    status.plane_a_surface=mmio_read(IRONLAKE_PLANE_A_SURFACE);
    status.plane_b_surface=mmio_read(IRONLAKE_PLANE_B_SURFACE);
    status.pipe_a_enabled=(status.pipe_a_conf&IRONLAKE_PIPE_ENABLE)!=0;
    status.pipe_b_enabled=(status.pipe_b_conf&IRONLAKE_PIPE_ENABLE)!=0;
    ironlake_probe_ggtt();
    klog("ZEROOS: Ironlake pipeA=%u mode=%ux%u totals=%ux%u plane=%u stride=%08x surf=%08x; pipeB=%u mode=%ux%u totals=%ux%u plane=%u stride=%08x surf=%08x. Snapshot is read-only; vblank IRQ setup is separate; modeset not active.",
         status.pipe_a_enabled,status.pipe_a_width,status.pipe_a_height,
         status.pipe_a_htotal,status.pipe_a_vtotal,status.plane_a_enabled,
         status.plane_a_stride,status.plane_a_surface,status.pipe_b_enabled,
         status.pipe_b_width,status.pipe_b_height,status.pipe_b_htotal,
         status.pipe_b_vtotal,status.plane_b_enabled,status.plane_b_stride,
         status.plane_b_surface);
    klog("ZEROOS: Ironlake GGTT read-only: enabled=%u mapped=%u table=%u bytes PGETBL=%08x A=%u/%u PTE=%08x PA=%016llx B=%u/%u PTE=%08x PA=%016llx pages valid/needed.",
         status.ggtt_enabled,status.ggtt_mapped,status.ggtt_bytes,
         status.pgetbl_ctl,status.plane_a_gtt_valid_pages,
         status.plane_a_gtt_pages,status.plane_a_surface_pte,
         (unsigned long long)status.plane_a_surface_phys,
         status.plane_b_gtt_valid_pages,status.plane_b_gtt_pages,
         status.plane_b_surface_pte,
         (unsigned long long)status.plane_b_surface_phys);
    probe_result=1;
#ifndef ZEROOS_G560_DIAGNOSTIC
    (void)enable_vblank_interrupts();
#else
    klog("ZEROOS: diagnostic mode: vblank interrupt setup skipped; display probe remains read-only.");
#endif
    return probe_result;
}

int intel_ironlake_set_gamma(const uint16_t *lut, uint32_t entries) {
    uint32_t pipe_a_conf,pipe_b_conf,plane_a_ctrl,plane_b_ctrl;
    uint32_t i,active_a,active_b,applied=0;
    if (!lut || entries<IRONLAKE_LGC_PALETTE_ENTRIES)
        return -1;
    if (probe_result!=1 || !status.mmio_mapped ||
        !ironlake_supported_variant())
        return 0; /* exact G560 revision only; otherwise software fallback */

    spin_lock(&gamma_lock);
    if (!ensure_mmio_writable()) {
        spin_unlock(&gamma_lock);
        return 0;
    }

    /* Re-read live state; do not touch disabled pipes or unsupported 10/12-bit
     * gamma modes. Palette entries are written before enabling the plane LUT. */
    pipe_a_conf=mmio_rw[IRONLAKE_PIPE_A_CONF/4U];
    pipe_b_conf=mmio_rw[IRONLAKE_PIPE_B_CONF/4U];
    plane_a_ctrl=mmio_rw[IRONLAKE_PLANE_A_CTRL/4U];
    plane_b_ctrl=mmio_rw[IRONLAKE_PLANE_B_CTRL/4U];
    active_a=(pipe_a_conf&IRONLAKE_PIPE_ENABLE) &&
             (plane_a_ctrl&IRONLAKE_PLANE_ENABLE);
    active_b=(pipe_b_conf&IRONLAKE_PIPE_ENABLE) &&
             (plane_b_ctrl&IRONLAKE_PLANE_ENABLE);
    /* Do not mix hardware and software transforms across active outputs. If
     * any active pipe is not in the supported 8-bit LUT mode, leave all pipes
     * untouched and report software fallback. */
    if ((active_a && (pipe_a_conf&IRONLAKE_PIPE_GAMMA_MODE_MASK)!=0) ||
        (active_b && (pipe_b_conf&IRONLAKE_PIPE_GAMMA_MODE_MASK)!=0) ||
        (!active_a && !active_b)) {
        spin_unlock(&gamma_lock);
        return 0;
    }
    if (active_a) {
        for (i=0; i<IRONLAKE_LGC_PALETTE_ENTRIES; ++i) {
            uint32_t v=(uint32_t)(lut[i]&0xffU);
            mmio_rw[(IRONLAKE_LGC_PALETTE_A/4U)+i]=
                (v<<16)|(v<<8)|v;
        }
        __asm__ volatile ("" ::: "memory");
        mmio_rw[IRONLAKE_PLANE_A_CTRL/4U]=
            plane_a_ctrl|IRONLAKE_PLANE_GAMMA;
        applied=1;
    }
    if (active_b) {
        for (i=0; i<IRONLAKE_LGC_PALETTE_ENTRIES; ++i) {
            uint32_t v=(uint32_t)(lut[i]&0xffU);
            mmio_rw[(IRONLAKE_LGC_PALETTE_B/4U)+i]=
                (v<<16)|(v<<8)|v;
        }
        __asm__ volatile ("" ::: "memory");
        mmio_rw[IRONLAKE_PLANE_B_CTRL/4U]=
            plane_b_ctrl|IRONLAKE_PLANE_GAMMA;
        applied=1;
    }
    spin_unlock(&gamma_lock);
    return applied ? 1 : 0;
}

uint64_t intel_ironlake_vblank_count(void) {
    if (!status.vblank_irq_enabled)
        return 0;
    return __atomic_load_n(&vblank_count,__ATOMIC_RELAXED);
}

int intel_ironlake_wait_vblank(uint64_t after, uint64_t timeout_ticks,
                               uint64_t *observed_count) {
    uint64_t deadline=0;
    if (!observed_count || timeout_ticks>0x7fffffffffffffffULL)
        return -22; /* EINVAL */
    if (!status.vblank_irq_enabled)
        return -19; /* ENODEV */
    if (timeout_ticks)
        deadline=timer_ticks()+timeout_ticks;

    for (;;) {
        uint64_t current,flags;
        flags=spin_lock_irqsave(&vblank_wait_lock);
        current=__atomic_load_n(&vblank_count,__ATOMIC_RELAXED);
        if (current!=after) {
            spin_unlock_irqrestore(&vblank_wait_lock,flags);
            *observed_count=current;
            return 0;
        }
        if (timeout_ticks) {
            spin_unlock_irqrestore(&vblank_wait_lock,flags);
            if ((int64_t)(deadline-timer_ticks())<=0)
                return -110; /* ETIMEDOUT */
            if (task_sleep_ticks(1)!=0)
                return -4; /* EINTR */
            continue;
        }

        /* Hold the condition lock until the waiter is visible, otherwise an
         * MSI could arrive between the count check and queue publication. */
        {
            uint64_t queue_flags;
            if (wait_queue_prepare(&vblank_waiters,&queue_flags)!=0) {
                spin_unlock_irqrestore(&vblank_wait_lock,flags);
                return -16; /* EBUSY */
            }
            (void)queue_flags; /* restore the outer lock's original IF state */
        }
        spin_unlock(&vblank_wait_lock);
        if (wait_queue_commit(flags)!=0)
            return -4; /* EINTR */
    }
}
