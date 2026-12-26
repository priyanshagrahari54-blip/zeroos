#ifndef ZEROOS_INTEL_IRONLAKE_H
#define ZEROOS_INTEL_IRONLAKE_H

#include "types.h"

struct zeroos_display_hw_state;

/* Hardware snapshot/status for Intel Arrandale/Ironlake graphics (8086:0046).
 * The initial register snapshot is read-only; exact-variant gamma/IRQ paths
 * perform bounded writes and are not physically validated. No KMS claim. */
struct intel_ironlake_status {
    uint8_t detected;
    uint8_t supported_variant;
    uint8_t mmio_mapped;
    uint8_t pipe_a_enabled;
    uint8_t pipe_b_enabled;
    uint8_t plane_a_enabled;
    uint8_t plane_b_enabled;
    uint8_t plane_a_gamma_enabled;
    uint8_t plane_b_gamma_enabled;
    uint8_t vblank_irq_enabled;
    uint8_t vblank_pipe_mask;
    uint8_t ggtt_mapped;
    uint8_t ggtt_enabled;
    uint32_t pgetbl_ctl;
    uint32_t ggtt_bytes;
    uint32_t plane_a_surface_pte;
    uint32_t plane_b_surface_pte;
    uint32_t plane_a_gtt_pages;
    uint32_t plane_b_gtt_pages;
    uint32_t plane_a_gtt_valid_pages;
    uint32_t plane_b_gtt_valid_pages;
    uint64_t plane_a_surface_phys;
    uint64_t plane_b_surface_phys;
    uint32_t pipe_a_conf;
    uint32_t pipe_b_conf;
    uint32_t pipe_a_src;
    uint32_t pipe_b_src;
    uint32_t pipe_a_width,pipe_a_height,pipe_a_htotal,pipe_a_vtotal;
    uint32_t pipe_b_width,pipe_b_height,pipe_b_htotal,pipe_b_vtotal;
    uint32_t plane_a_ctrl;
    uint32_t plane_b_ctrl;
    uint32_t plane_a_stride;
    uint32_t plane_b_stride;
    uint32_t plane_a_surface;
    uint32_t plane_b_surface;
};

/* Enumerate PCI, match 8086:0046, and read state through a read-only UC map.
 * On exact subsystem/revision with active pipes, also attempts bounded MSI
 * vblank setup. Returns 1 on match/read, 0 if absent, -1 if BAR access fails. */
int intel_ironlake_probe(void);
/* Program the Ironlake 8-bit palette only on the exact G560 PCI subsystem and
 * revision. Returns 1 when hardware owns gamma, 0 when callers must use
 * software, and -1 for invalid arguments. No modeset/connector changes. */
int intel_ironlake_set_gamma(const uint16_t *lut, uint32_t entries);
/* Sum of acknowledged enabled-pipe vblank events (not unique frames), or 0
 * when no exact-variant hardware IRQ path is armed. Not physically validated. */
uint64_t intel_ironlake_vblank_count(void);
/* Block until the event count differs from `after`, or timeout in scheduler
 * ticks (0 means forever). Returns the new count, or a negative errno. */
int intel_ironlake_wait_vblank(uint64_t after, uint64_t timeout_ticks,
                               uint64_t *observed_count);
int intel_ironlake_copy_hw_state(struct zeroos_display_hw_state *out);
const struct intel_ironlake_status *intel_ironlake_status(void);

#endif
