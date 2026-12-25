#ifndef ZEROOS_ZWIN_EDGE_CORE_H
#define ZEROOS_ZWIN_EDGE_CORE_H

#include "types.h"
#include "z3d_core.h"

/* ============================================================================
 * ZeroOS Win-Edge Unified Core (53rd core — Low -> Mid -> High Level)
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 * Targets every real bottleneck where Windows 7 / 10 / 11 stall on constrained
 * x86-64 laptops (Lenovo G560 20042: Pentium P6100 2C/2T, 2 GB DDR3-1066,
 * Seagate ST9500325AS 5400 RPM HDD, Intel Ironlake 8086:0046 UMA iGPU):
 *
 *   LOW-LEVEL:
 *     1. zsched   — O(1) bitmask QoS latency-first scheduler + aging +
 *                   interactive deadline shield (zero background stutter).
 *     2. ziops    — C-LOOK HDD elevator + contiguous LBA merger (up to 256 KB)
 *                   to slash 5400 RPM seek thrashing.
 *
 *   MID-LEVEL:
 *     3. zcomp    — 64-bit fast dirty-tile compositor + zero-copy z3d_fb -> scanout
 *                   bridge (0 VRAM bytes written on static desktop!).
 *     4. zslab    — O(1) 64-slot bitmap slab allocator (zero fragmentation,
 *                   zero lock/heap contention, double-free fail-closed).
 *
 *   HIGH-LEVEL:
 *     5. zinstant — 2 GB DDR3 tiered memory trim cascade & zero-bloat
 *                   background job gatekeeper (honest reference baselines).
 * ============================================================================ */

/* ---- 1. zsched: O(1) Latency-First QoS Scheduler ---- */

#define ZSCHED_MAX_THREADS  64U
#define ZSCHED_NUM_CLASSES  4U

enum zsched_qos {
    ZSCHED_QOS_RT_AUDIO_INPUT = 0, /* Audio DSP, PS/2 touchpad, HID IRQ */
    ZSCHED_QOS_INTERACTIVE_UI = 1, /* Compositor, active window, Z3D */
    ZSCHED_QOS_NORMAL         = 2, /* User apps, browser workers */
    ZSCHED_QOS_BG_IDLE        = 3  /* Indexing, cache scrub, updates */
};

struct zsched_ctx {
    uint64_t ready_mask[ZSCHED_NUM_CLASSES];
    uint16_t wait_ticks[ZSCHED_MAX_THREADS];
    uint8_t  base_class[ZSCHED_MAX_THREADS];
    uint8_t  ui_deadline_active;
    uint8_t  age_threshold_ticks;
    uint16_t reserved;
    uint32_t picks_rt;
    uint32_t picks_ui;
    uint32_t picks_normal;
    uint32_t picks_bg;
    uint32_t bg_deferred;
};

void zsched_init(struct zsched_ctx *sc, uint8_t age_threshold_ticks);
int  zsched_enqueue(struct zsched_ctx *sc, uint8_t tid, enum zsched_qos qos);
int  zsched_dequeue(struct zsched_ctx *sc, uint8_t tid);
void zsched_set_ui_deadline(struct zsched_ctx *sc, uint8_t active);
void zsched_tick_age(struct zsched_ctx *sc);
/* Returns selected thread id 0..63, or -1 if none runnable / deferred. */
int  zsched_pick_next(struct zsched_ctx *sc);

/* ---- 2. ziops: C-LOOK HDD Elevator & Contiguous LBA Merger ---- */

#define ZIOPS_MAX_REQS      32U
#define ZIOPS_MAX_MERGE_SEC 512U /* 256 KB max merged AHCI burst */

struct ziops_req {
    uint64_t lba;
    uint32_t sectors;
    uint32_t tag;
    uint8_t  is_write;
    uint8_t  valid;
    uint16_t reserved;
};

struct ziops_queue {
    struct ziops_req slots[ZIOPS_MAX_REQS];
    uint64_t head_lba;
    uint64_t fifo_last_lba;
    uint64_t raw_seek_sectors;   /* Estimated FIFO head movement */
    uint64_t sched_seek_sectors; /* Actual C-LOOK head movement */
    uint32_t count;
    uint32_t merges;
    uint32_t served;
};

void ziops_init(struct ziops_queue *q, uint64_t start_lba);
/* Enqueues request; auto-merges contiguous same-direction LBA neighbors.
 * Returns 1 if merged, 0 if inserted in new slot, -1 if invalid/full. */
int  ziops_submit(struct ziops_queue *q, uint64_t lba, uint32_t sectors,
                  uint8_t is_write, uint32_t tag);
/* Dispatches next request in C-LOOK sweep order. Returns 0 on success, -1 empty. */
int  ziops_pop_next(struct ziops_queue *q, struct ziops_req *out);
/* Returns integer percent (0..100) of seek distance saved vs FIFO. */
uint32_t ziops_seek_saved_pct(const struct ziops_queue *q);

/* ---- 3. zcomp: Dirty-Tile Compositor & Zero-Copy z3d_fb Bridge ---- */

#define ZCOMP_GRID_W     8U
#define ZCOMP_GRID_H     8U
#define ZCOMP_MAX_TILES  (ZCOMP_GRID_W * ZCOMP_GRID_H)

struct zcomp_state {
    uint32_t tile_hashes[ZCOMP_MAX_TILES];
    uint8_t  primed;
    uint8_t  reserved[3];
    uint32_t tiles_dirty_last;
    uint32_t tiles_skipped_last;
    uint64_t bytes_copied_total;
    uint64_t bytes_saved_total;
};

void zcomp_init(struct zcomp_state *cs);
/* Hashes source XRGB8888 buffer in an 8x8 tile grid and copies ONLY changed
 * tiles into dst_fb using 64-bit dual-pixel writes. Static frames write 0 B! */
int  zcomp_present_dirty(struct zcomp_state *cs,
                         uint32_t *dst_fb, uint32_t dst_stride_px,
                         const uint32_t *src_fb, uint32_t src_stride_px,
                         uint32_t width, uint32_t height);
/* Directly blits a z3d_fb color surface into a clipped scanout region. */
int  zcomp_present_z3d_rect(uint32_t *scanout, uint32_t scan_stride_px,
                            uint32_t scan_w, uint32_t scan_h,
                            const struct z3d_fb *zfb,
                            int32_t dst_x, int32_t dst_y,
                            uint8_t use_colorkey, uint32_t colorkey_xrgb);

/* ---- 4. zslab: O(1) 64-Slot Bitmap Fixed-Block Allocator ---- */

#define ZSLAB_MAX_SLOTS 64U

struct zslab_pool {
    uint8_t *base;
    uint32_t block_size;
    uint32_t capacity;       /* 1..64 */
    uint64_t used_mask;
    uint32_t live_count;
    uint32_t peak_count;
    uint32_t alloc_ops;
    uint32_t free_ops;
    uint32_t bad_free_rejected;
};

int   zslab_init(struct zslab_pool *pool, void *backing_mem,
                 uint32_t block_size, uint32_t capacity);
void *zslab_alloc(struct zslab_pool *pool);
/* Returns 0 on valid free, -1 on NULL/out-of-bounds/unaligned/double-free. */
int   zslab_free(struct zslab_pool *pool, void *ptr);

/* ---- 5. zinstant: 2 GB RAM Tiered Trim & Background Gatekeeper ---- */

/* Reference idle RAM footprints (documented estimates, NOT runtime spoofs). */
#define ZWIN_REF_WIN7_IDLE_MB   480U
#define ZWIN_REF_WIN10_IDLE_MB  1150U
#define ZWIN_REF_WIN11_IDLE_MB  1650U
#define ZWIN_ZEROOS_IDLE_CAP_MB 192U

enum zinstant_mode {
    ZINSTANT_MODE_BALANCED = 0,
    ZINSTANT_MODE_GAMING,
    ZINSTANT_MODE_BATTERY_SAVER,
    ZINSTANT_MODE_LOW_MEM
};

struct zinstant_ctx {
    uint32_t total_ram_mb;
    uint32_t idle_cap_mb;
    uint32_t bg_tasks_blocked;
    uint32_t bg_tasks_allowed;
    uint32_t trim_passes;
    uint32_t kb_reclaimed_total;
    uint8_t  mode;
    uint8_t  active_3d;
    uint16_t reserved;
};

struct zinstant_trim_result {
    uint32_t kb_bg_trimmed;
    uint32_t kb_compressed;
    uint32_t kb_cache_dropped;
    uint32_t total_reclaimed_kb;
    uint8_t  reached_target;
    uint8_t  reserved[3];
};

void zinstant_init(struct zinstant_ctx *ctx, uint32_t total_ram_mb);
void zinstant_set_mode(struct zinstant_ctx *ctx, enum zinstant_mode mode,
                       uint8_t active_3d);
/* Returns 1 if background job (indexer/telemetry/updater) may run now, else 0. */
int  zinstant_bg_allowed(struct zinstant_ctx *ctx, uint32_t free_ram_mb,
                         uint8_t is_essential);
/* Runs deterministic 3-step trim cascade to reclaim memory without swapping. */
void zinstant_trim_cascade(struct zinstant_ctx *ctx,
                           uint32_t current_used_kb, uint32_t target_used_kb,
                           uint32_t bg_reclaimable_kb,
                           uint32_t cold_compressible_kb,
                           uint32_t cache_discardable_kb,
                           struct zinstant_trim_result *out);
/* Returns positive MB saved vs reference OS idle footprint (0 if higher). */
uint32_t zinstant_ram_saved_vs_mb(uint32_t zeroos_idle_mb, uint32_t ref_os_mb);

#endif /* ZEROOS_ZWIN_EDGE_CORE_H */
