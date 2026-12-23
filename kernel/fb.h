#ifndef ZEROOS_FB_H
#define ZEROOS_FB_H

#include "syscall.h"

/*
 * Kernel display primitive (Stage 5, graphics split A).
 *
 * The kernel discovers and reserves the firmware framebuffer and exposes a
 * read-only geometry record through the DISPLAY_INFO syscall. All desktop
 * policy — compositor, shell, frame scheduling, DPI, layout — lives in
 * userspace; this module owns nothing but the raw scanout resource.
 *
 * Discovery is best-effort: a missing or unusable framebuffer degrades to
 * the serial console path and never fails the boot.
 *
 * struct zeroos_display_info and the ZEROOS_DISPLAY_* constants are the
 * ABI definition in kernel/syscall.h (gated against the public header by
 * abi_consistency.py); this header pulls them in for fb.c.
 */

/*
 * fb_init walks the Multiboot2 boot-info tags for the framebuffer
 * descriptor (type 8), reserves any overlapping managed RAM, maps the scan
 *out pages into the kernel's supervisor MMIO window and verifies the mapping
 * by readback. Returns 0 when a linear framebuffer is live, -1 when the
 * system is running degraded (serial-only). Never panics.
 *
 * Boot-context only: runs before interrupts are enabled, so the allocator
 * reservation may use the unslammed memory_lock path like memory_init.
 */
int fb_init(uint64_t multiboot_info);

/* Geometry snapshot for the DISPLAY_INFO syscall; flags tell callers
 * whether a linear scanout buffer exists (PRESENT) or the boot degraded. */
const struct zeroos_display_info *fb_display_info(void);

/* ---- Pixel-mapping (DISPLAY_PRESENT) primitives, Stage 5A ----
 *
 * fb_present_active() reports whether scanout writes can be accepted.
 * fb_write_pixels()/fb_read_pixel() are the only code allowed to touch
 * scanout memory after init: bounds-checked row reads/writes in the
 * framebuffer's native format, serialized by an internal lock so
 * concurrent syscalls stay memory-safe (the display service is the single
 * writer by desktop policy; the kernel only guarantees integrity).
 *
 * The fb_probe_* helpers implement the boot readback contract: a
 * deterministic 4x4 XRGB pattern at (0,0) that Ring-3 presents through the
 * real syscall and the kernel verifies through the real read path. */
#define FB_PRESENT_PROBE_W 4U
#define FB_PRESENT_PROBE_H 4U

int fb_present_active(void);

/* On-screen console mirror: draws serial text into the live framebuffer so a
 * machine without a serial cable can still read the boot/session log. No-op
 * until fb_init has acquired a scanout. */
void fb_console_write(const char *text);
int fb_write_pixels(uint32_t x, uint32_t y, uint32_t count,
                    const uint8_t *source);
int fb_read_pixel(uint32_t x, uint32_t y, uint32_t *xrgb_out);
uint32_t fb_probe_pixel(uint32_t x, uint32_t y);
int fb_fill_probe_native(uint8_t *destination, uint64_t capacity);
int fb_probe_verify(void);

/* ---- EDID / colour / power (G560-LOCKED, software pipeline) ----
 *
 * The G560 firmware framebuffer is discovered through Multiboot2 with no DDC
 * channel, so the "EDID" the kernel reports is synthesised from the real
 * framebuffer geometry the bootloader handed us (resolution, depth) — it is
 * honest about the panel we actually drive, never about hardware we lack.
 * DPMS gates scanout on the single built-in panel; gamma is handled by hardware
 * only when the exact Ironlake path accepts it, otherwise by userspace; the
 * software flip count is distinct from the hardware vblank event counter. */

#define FB_EDID_SIZE        128u
#define FB_GAMMA_ENTRIES    256u

/* connector ids (match the userspace zd_display_conn_type values) */
#define FB_CONN_BUILTIN 0u
#define FB_CONN_HDMI    1u
/* DPMS states (match zd_display_dpms values) */
#define FB_DPMS_ON      0u
#define FB_DPMS_STANDBY 1u
#define FB_DPMS_SUSPEND 2u
#define FB_DPMS_OFF     3u

/* Build the connector's 128-byte EDID into buffer (capacity>=128). On success
 * writes *len_out=128 and returns 0; returns -1 when no linear framebuffer is
 * live, the connector is unsupported, or capacity is short. */
int fb_edid(uint8_t connector, uint8_t *buffer, uint32_t capacity,
            uint32_t *len_out);

/* Set a connector's DPMS power state. The built-in panel leaving ON disables
 * scanout via fb_present_active; HDMI is unsupported and returns -1. */
int fb_set_dpms(uint8_t connector, uint8_t state);

/* Store a colour LUT (n entries of uint16 per channel, 0..65535). Extra
 * entries beyond FB_GAMMA_ENTRIES are ignored. Returns 1 when a hardware gamma
 * LUT owns the transform, 0 for software fallback, or a negative error. */
int fb_set_gamma(const uint16_t *lut, uint32_t entries);

/* Successful framebuffer present-call count; not hardware vblank. */
uint64_t fb_flip_count(void);
/* Real Ironlake display-pipe vblank interrupts, or 0 when unavailable. */
uint64_t fb_vblank_count(void);
/* Wait for a newer hardware vblank event; timeout is scheduler ticks, where
 * zero waits indefinitely. Returns the observed count or a negative errno. */
int fb_wait_vblank(uint64_t after, uint64_t timeout_ticks,
                   uint64_t *observed_count);
/* Read-only Intel Ironlake pipe/plane snapshot; -ENODEV when PCI 8086:0046 is
 * absent. This reports hardware state, not modesetting capability. */
int fb_display_hw_state(struct zeroos_display_hw_state *out);

/* Called by the DISPLAY_PRESENT handler after a successful scanout. */
void fb_notify_flip(void);

#endif
