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

/* Section AF (reboot during active GPU/scanout work): the STOP_DISPLAY phase
 * calls this so no present can still be writing scanout memory while the
 * power plan is issued. Once stopped, every present fails closed. */
void fb_stop_presentation(void);
int fb_presentation_stopped(void);
/* In-flight scanout present accounting (section AF evidence). */
void fb_present_enter(void);
void fb_present_leave(void);
uint32_t fb_presents_in_flight(void);

/* Section P (GPU command gating): bracket one DISPLAY_PRESENT command in the
 * GPU core (one command in flight; -ZEROOS_EIO while hung), advance the hang
 * watchdog from the monitor loop, and perform the kernel-authorised reset
 * that recovers the display service from a hung core. */
int fb_present_command_begin(void);
void fb_present_command_end(int success);
void fb_present_command_tick(void);
int fb_present_command_reset(void);
int fb_present_command_hung(void);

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

#endif
