#ifndef ZEROOS_ZDRV_MATURE_CORE_H
#define ZEROOS_ZDRV_MATURE_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS 63rd Core — Mature Production Hardening & Next-Gen Driver Primitives
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 * Hardens every G560 driver subsystem for stability, zero-stutter, and speed:
 *
 *   1. Dynamic Thermal/Power/Acoustic Governor (P6100 + EC0 RO safe):
 *      hysteresis + slope prediction, hard throttle @88C, emergency @95C.
 *   2. Zero-Copy Scatter-Gather DMA Coalescer (AHCI/EHCI/RTL810xE/i915):
 *      merges physically contiguous pages into minimal DMA descriptors.
 *   3. Lock-Free SPSC Event/IRQ Queue (keyboard/touchpad/audio/NIC DPC):
 *      power-of-2 ring with single-call batch drain, zero locks.
 *   4. Token-Bucket Fair QoS Shaper (audio/input/DNS vs bulk downloads):
 *      guarantees zero audio/cursor stutter under 100% network/HDD load.
 *   5. Adaptive Frame-Pacing / Jitter Smoother (60 Hz Ironlake scanout):
 *      integer EMA frame-time predictor + late-frame drop/vsync flag.
 *   6. SWAR-64 Branchless 50/50 Dual-Pixel Alpha Blend (Aero/Win11 glass):
 *      blends 2x 32-bit XRGB pixels per 64-bit op, zero FP/SIMD.
 *   7. Driver Watchdog + Exponential Backoff Quarantine FSM:
 *      auto-restarts wedged drivers (100ms..5s), isolates crash loops.
 * ============================================================================ */

/* ---- 1. Thermal / Power / Acoustic Governor ---- */

enum zgov_level {
    ZGOV_QUIET      = 0,
    ZGOV_BALANCED   = 1,
    ZGOV_PERF       = 2,
    ZGOV_THROTTLE   = 3,
    ZGOV_EMERGENCY  = 4
};

struct zgov_state {
    uint8_t  last_temp_c;
    uint8_t  level;
    uint8_t  fan_target_pct;  /* Advisory only — EC0 writes remain disabled */
    uint8_t  max_mult_cap;    /* P6100 multiplier cap (7..15) */
    uint32_t throttle_events;
};

void zgov_init(struct zgov_state *g);
uint8_t zgov_step(struct zgov_state *g, uint8_t temp_c, uint8_t load_pct,
                  int on_ac);

/* ---- 2. Zero-Copy Scatter-Gather DMA Coalescer ---- */

struct zsg_entry {
    uint64_t phys_addr;
    uint32_t byte_len;
    uint32_t flags;
};

uint32_t zsg_coalesce(const uint64_t *phys_pages, uint32_t page_count,
                      uint32_t page_bytes, uint32_t max_seg_bytes,
                      struct zsg_entry *out_segs, uint32_t max_segs);

/* ---- 3. Lock-Free SPSC Event/IRQ Queue ---- */

#define ZSPSC_CAP 64U /* Power of 2 */

struct zspsc_q {
    uint64_t ring[ZSPSC_CAP];
    uint32_t head;
    uint32_t tail;
    uint32_t dropped;
};

void     zspsc_init(struct zspsc_q *q);
int      zspsc_push(struct zspsc_q *q, uint64_t ev);
int      zspsc_pop(struct zspsc_q *q, uint64_t *out_ev);
uint32_t zspsc_drain(struct zspsc_q *q, uint64_t *out_evs, uint32_t max_n);

/* ---- 4. Token-Bucket Fair QoS Shaper ---- */

struct zqos_bucket {
    uint32_t tokens;
    uint32_t burst_max;
    uint32_t refill_per_ms;
    uint64_t last_ms;
    uint32_t passed;
    uint32_t shaped;
};

void zqos_init(struct zqos_bucket *b, uint32_t burst_max, uint32_t refill_per_ms,
               uint64_t now_ms);
int  zqos_allow(struct zqos_bucket *b, uint32_t cost, uint64_t now_ms);

/* ---- 5. Adaptive Frame-Pacing / Jitter Smoother ---- */

struct zpace_ctx {
    uint32_t target_us;     /* 16666 us for 60 Hz */
    uint32_t ema_frame_us;
    uint32_t late_frames;
    uint32_t ontime_frames;
    uint8_t  suggest_drop;  /* 1 = skip heavy post-fx next frame */
    uint8_t  pad[3];
};

void zpace_init(struct zpace_ctx *p, uint32_t target_us);
int  zpace_step(struct zpace_ctx *p, uint32_t actual_us);

/* ---- 6. SWAR-64 Branchless 50/50 Dual-Pixel XRGB Blend ---- */

void zblend_xrgb50_fast64(uint32_t *dst, const uint32_t *src, uint32_t pixels);

/* ---- 7. Driver Watchdog + Exponential Backoff Quarantine FSM ---- */

#define ZWDT_MAX_CRASHES 5U

enum zwdt_action {
    ZWDT_OK          = 0,
    ZWDT_RESTART     = 1,
    ZWDT_QUARANTINED = 2
};

struct zwdt_drv {
    uint32_t crashes;
    uint32_t backoff_ms;
    uint64_t retry_after_ms;
    uint8_t  quarantined;
    uint8_t  pad[3];
};

void     zwdt_init(struct zwdt_drv *w);
uint8_t  zwdt_record_fault(struct zwdt_drv *w, uint64_t now_ms);
void     zwdt_mark_healthy(struct zwdt_drv *w);

#endif /* ZEROOS_ZDRV_MATURE_CORE_H */
