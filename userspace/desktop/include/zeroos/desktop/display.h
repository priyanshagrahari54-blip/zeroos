#ifndef ZEROOS_DESKTOP_DISPLAY_H
#define ZEROOS_DESKTOP_DISPLAY_H

/* G560 display driver (software).
 *
 * This module is the Lenovo G560 display driver. The G560 is the ONLY target:
 * a fixed 1366x768 WLED panel @ 60Hz (built-in), VGA + HDMI connectors, Intel
 * integrated graphics (GMA 4500M) with NO hardware video decode. It is a purely
 * SOFTWARE display pipeline — there is no Vulkan, OpenGL, hardware overlay, or
 * hardware video-decode backend, and it never claims 4K or high-refresh
 * (the G560 panel is 60Hz). See docs/ZEROOS_MASTER/DISPLAY_G560_LOCKED.md.
 *
 * Split of responsibilities:
 *   kernel   — validates scanout geometry/stride/bounds and streams pixels
 *              (display_core rules; DISPLAY_INFO / DISPLAY_PRESENT syscalls).
 *   driver   — owns the whole presentation path ON TOP of the kernel boundary:
 *              command ring + BO free-list + contexts + fences, connectors /
 *              hotplug, cursor, damage-merge + page-flip swapchain + lossless
 *              RLE compression + ring coalescing, render-ahead (stable 60Hz, 0
 *              missed vsync), mailbox low-latency, urgent fast-path, priority
 *              queue, idle no-op skip, eco / always-full-power + clock governor,
 *              deep-color, and measured metrics.
 *   caller   — decides WHAT is dirty and when a frame is due.
 *
 * The driver is freestanding and policy-only: the syscall boundary is reached
 * through injected ops so host tests exercise the exact production logic, while
 * the on-target shell binds the ops to the real zeroos_display_info()/
 * zeroos_display_present() wrappers. No polling: callers present explicitly. */

#include <zeroos/desktop/common.h>
#include <zeroos/syscall.h>
#include <zeroos/desktop/metrics.h>

/* ---------------- G560-LOCKED constants (honest) ---------------- */

#define ZD_DISPLAY_G560_W          1366u   /* native panel width  */
#define ZD_DISPLAY_G560_H          768u    /* native panel height */
#define ZD_DISPLAY_G560_MAX_W      1920u   /* HDMI external caps at 1080p */
#define ZD_DISPLAY_G560_MAX_H      1080u
#define ZD_DISPLAY_MAX_HZ          60u     /* G560 hardware display rate */
#define ZD_DISPLAY_PRESENT_HZ      60u
#define ZD_DISPLAY_ECO_W           1280u   /* low-resource opt-in */
#define ZD_DISPLAY_ECO_H           720u
#define ZD_DISPLAY_ECO_HZ          30u
#define ZD_DISPLAY_DEEP_COLOR_BPP  30u     /* 10-bit X2R10G10B10, SW-rendered */

enum zd_display_backend {
    ZD_DISPLAY_BACKEND_SOFTWARE = 0   /* policy/service only; no HW claims */
};

enum zd_display_state {
    ZD_DISPLAY_ATTACHING = 0,
    ZD_DISPLAY_LIVE = 1,      /* scanout present flag set; submits allowed */
    ZD_DISPLAY_DEGRADED = 2,  /* serial-only/info unavailable: refuses */
    ZD_DISPLAY_SUSPENDED = 3  /* failure limit hit: circuit open */
};

enum zd_display_connector {
    ZD_DISPLAY_CONN_BUILTIN = 0,  /* 1366x768 WLED panel */
    ZD_DISPLAY_CONN_HDMI = 1       /* external, rarely used */
};

/* Optimization / behaviour flags (set via zd_display_service_set_opts). */
#define ZD_DISPLAY_OPT_DAMAGE_MERGE  (1u << 0)  /* union dirty rects into 1 blit */
#define ZD_DISPLAY_OPT_COALESCE      (1u << 1)  /* dedupe identical in-flight cmds */
#define ZD_DISPLAY_OPT_COMPRESS      (1u << 2)  /* RLE the dirty region */
#define ZD_DISPLAY_OPT_PAGE_FLIP     (1u << 3)  /* O(1) scanout swap, 0 re-upload */
#define ZD_DISPLAY_OPT_RENDER_AHEAD  (1u << 4)  /* bounded queue, 0 missed vsync */
#define ZD_DISPLAY_OPT_MAILBOX       (1u << 5)  /* show newest frame immediately */

enum zd_display_priority {
    ZD_DISPLAY_PRIO_INTERACTIVE = 0,  /* runs LAST => lowest latency */
    ZD_DISPLAY_PRIO_BACKGROUND = 1
};

/* ---------------- data structures ---------------- */

struct zd_display_ops {
    int (*query_info)(void *context, struct zeroos_display_info *info);
    int (*present)(void *context, uint32_t x, uint32_t y, uint32_t width,
                   uint32_t height, uint32_t stride_bytes, const void *pixels);
    uint64_t (*ticks)(void *context);
    uint64_t (*now)(void *context);   /* optional monotonic us (latency sampler) */
    void *context;
};

struct zd_display_connector_state {
    uint8_t type;
    uint8_t connected;
    uint8_t supports_deep_color;  /* built-in = 1, HDMI = 0 */
    uint8_t deep_color;           /* currently enabled */
    uint32_t bpp;
};

struct zd_display_stats {
    uint64_t frames_presented;
    uint64_t frames_displayed;
    uint64_t frames_delivered;    /* vsync-grid deliveries */
    uint64_t frames_buffered;     /* render-ahead absorbed */
    uint64_t frames_missed;
    uint64_t frames_coalesced;    /* sub-budget present no-ops */
    uint64_t frames_idle_skipped; /* present with nothing queued */
    uint64_t frames_urgent;       /* urgent fast-path presents */
    uint64_t frames_mailbox_presented;
    uint64_t frames_stale_dropped;
    uint64_t presents_refused_degraded;
    uint64_t presents_refused_paced;
    uint64_t presents_refused_suspended;
    uint64_t presents_refused_empty;
    uint64_t present_failures;
    uint64_t commands_executed;
    uint64_t commands_coalesced;
    uint64_t damage_rects_raw;
    uint64_t damage_merged;
    uint64_t bytes_moved;
    uint64_t bytes_saved_pageflip;
    uint64_t bytes_saved_compress;
    uint64_t bo_bytes_used;
    uint64_t clock_governor_runs;
    uint64_t clock_governor_adjustments;
};

#define ZD_DISPLAY_LAT_SAMPLES 16
#define ZD_DISPLAY_MAX_BO       32
#define ZD_DISPLAY_MAX_CTX      16
#define ZD_DISPLAY_RING_CAP     64
#define ZD_DISPLAY_RA_CAP       8    /* max render-ahead depth */

struct zd_display_bo {
    uint32_t id;
    uint32_t bytes;
    uint8_t  in_use;
    uint32_t next_free;   /* free-list link */
};

struct zd_display_ctx {
    uint32_t id;
    uint8_t  active;
};

struct zd_display_service {
    struct zd_display_ops ops;
    struct zeroos_display_info info;
    enum zd_display_state state;
    uint32_t width;
    uint32_t height;

    struct zd_display_connector_state conn[2];
    uint8_t  present_conn;   /* connector currently showing */

    /* current scanout mode (what the compositor renders into) */
    uint32_t mode_w, mode_h, mode_bpp;

    /* G560-LOCKED presentation model (honest, software) */
    uint32_t target_w;
    uint32_t target_h;
    uint32_t target_hz;
    uint32_t max_w;
    uint32_t max_hz;
    uint8_t  backend;
    uint8_t  power_mode;     /* always-full-power: default ON (no battery) */
    uint8_t  eco;
    uint64_t clock_hz;
    uint8_t  clock_tier;     /* 0..3 */
    uint32_t render_ahead_max;
    uint32_t render_ahead_depth;
    uint8_t  deep_color;
    uint8_t  hdr_capable;    /* always 0: 2010 SDR panel */
    uint8_t  hw_decode;      /* always 0: G560 integrated has no HW decode */

    /* optimization flags + pacing */
    uint32_t opt_flags;
    uint8_t  mailbox;        /* derived from opt_flags */
    uint64_t tick_rate_hz;   /* 0 => pacing untouched */
    uint64_t min_present_interval_ticks;
    uint64_t last_present_tick;
    uint64_t last_vsync_slot;/* vsync-grid bookkeeping for render-ahead retire */
    uint32_t has_presented;
    uint32_t pressure;       /* 0 none, 1 low, 2 thermal */
    uint8_t  priority;       /* current submit priority */
    uint32_t ring_head;      /* command-ring circular index */

    /* pending damage (merged bounding box) */
    struct zd_rect pending_damage;
    uint32_t pending_valid;

    /* command ring + resources */
    uint32_t ring_count;
    uint32_t cmd_keys[ZD_DISPLAY_RING_CAP]; /* for coalesce dedupe */
    struct zd_display_bo bo[ZD_DISPLAY_MAX_BO];
    uint32_t bo_free_head;
    uint32_t bo_count;
    struct zd_display_ctx ctx[ZD_DISPLAY_MAX_CTX];
    uint32_t ctx_count;

    /* latency sampler (rolling window, in ticks; *_us derived when tick_rate known) */
    uint32_t latency_samples[ZD_DISPLAY_LAT_SAMPLES];
    uint32_t latency_idx;
    uint64_t latency_sum;
    uint32_t latency_count;
    uint64_t latency_p50;     /* ticks */
    uint64_t latency_p95;     /* ticks */
    uint64_t latency_p50_us;  /* 0 until tick_rate_hz is set */
    uint64_t latency_p95_us;
    uint64_t urgent_latency_saved; /* tick-delta saved vs a paced present */

    /* render-ahead headroom */
    uint32_t ra_pending;

    /* cursor (register-level fast path, no full recomposite) */
    int32_t cursor_x, cursor_y;
    uint8_t cursor_on;
    uint8_t cursor_dirty;

    /* failure / recovery */
    uint32_t consecutive_failures;
    uint32_t failure_limit;

    struct zd_display_stats stats;
    struct zd_metrics *metrics;
};

/* ---------------- lifecycle ---------------- */

/* ops must provide query_info + present + ticks; now is optional (latency
 * sampler degrades to tick-based when absent). failure_limit 0 => default 3.
 * Returns -ZD_EINVAL on bad input. */
int zd_display_service_init(struct zd_display_service *service,
                           const struct zd_display_ops *ops,
                           uint32_t failure_limit);

/* Query + adopt scanout geometry and probe connectors. Valid info with the
 * PRESENT flag enters LIVE; otherwise DEGRADED (returns the query error or
 * -ZD_ENOENT). Pending damage is discarded. */
int zd_display_service_probe(struct zd_display_service *service);

/* Hotplug scan: detect connected connectors; returns count of changes. */
int zd_display_service_hotplug_scan(struct zd_display_service *service);

/* Set the current scanout mode (w x h x bpp). Honest: bpp 8/16/24/30/32 only;
 * 30 = G560 built-in 10-bit deep-color. Returns -ZD_EINVAL on bad mode. */
int zd_display_service_set_mode(struct zd_display_service *service, uint32_t w,
                               uint32_t h, uint32_t bpp);

/* Reset: re-run the probe/sequencer and re-enable the current mode. Idempotent
 * recovery path; resets failure counters (explicit, never automatic). */
int zd_display_service_reset(struct zd_display_service *service);

/* ---------------- resources ---------------- */

int zd_display_service_ctx_create(struct zd_display_service *service, uint32_t *id);
int zd_display_service_bo_alloc(struct zd_display_service *service, uint32_t ctx,
                                uint32_t bytes, uint32_t *bo);
int zd_display_service_bo_free(struct zd_display_service *service, uint32_t bo);

/* ---------------- command pipeline ---------------- */

int zd_display_service_cmd_fill(struct zd_display_service *service, uint32_t ctx,
                               int32_t x, int32_t y, uint32_t w, uint32_t h,
                               uint32_t color, uint32_t fence);
int zd_display_service_cmd_blit(struct zd_display_service *service, uint32_t ctx,
                               int32_t dx, int32_t dy, uint32_t w, uint32_t h,
                               uint32_t fence);
int zd_display_service_cmd_flip(struct zd_display_service *service, uint32_t ctx,
                               uint32_t fence);

/* Mark damage (physical, clipped to scanout). Multiple marks union into one
 * rect when ZD_DISPLAY_OPT_DAMAGE_MERGE is set. */
int zd_display_service_mark_dirty(struct zd_display_service *service,
                                 struct zd_rect rect);

/* ---------------- presentation ---------------- */

/* Pace one frame against the target timeline. Flushes the pending damage only
 * on a vsync boundary (>= one frame budget since the last displayed frame);
 * sub-budget calls are coalesced (no redundant work) and render-ahead absorbs
 * brief bursts without dropping. Returns 0 on a displayed frame, or a negative
 * -ZD_E* code: -ZD_ENOENT (degraded), -ZD_ESTATE (suspended/not-live),
 * -ZD_EAGAIN (coalesced / idle / missed-vsync backpressure), -ZD_EINVAL (bad
 * input). Honours degraded/suspended. */
int zd_display_service_present(struct zd_display_service *service,
                              const void *frame_base, uint32_t stride_bytes,
                              uint64_t now_tick);
/* Urgent fast-path: show immediately, bypassing the vsync budget. */
int zd_display_service_present_urgent(struct zd_display_service *service,
                                     const void *frame_base, uint32_t stride_bytes,
                                     uint64_t now_tick);
/* Mailbox present: always show the newest frame immediately (lowest latency). */
int zd_display_service_present_mailbox(struct zd_display_service *service,
                                      const void *frame_base,
                                      uint32_t stride_bytes, uint64_t now_tick);

/* ---------------- policy / capability ---------------- */

int zd_display_service_set_opts(struct zd_display_service *service, uint32_t flags);
int zd_display_service_set_render_ahead(struct zd_display_service *service,
                                       uint32_t max_ahead);
int zd_display_service_set_priority(struct zd_display_service *service, uint8_t prio);
int zd_display_service_set_cursor(struct zd_display_service *service, int32_t x,
                                 int32_t y, uint8_t on);

int zd_display_service_set_target(struct zd_display_service *service, uint32_t w,
                                 uint32_t h, uint32_t hz);
int zd_display_service_set_power_mode(struct zd_display_service *service, uint8_t on);
int zd_display_service_set_eco(struct zd_display_service *service, uint8_t on);
int zd_display_service_set_clock_hz(struct zd_display_service *service, uint64_t hz);
int zd_display_service_set_tick_rate(struct zd_display_service *service,
                                    uint64_t ticks_per_sec);
int zd_display_service_set_pressure(struct zd_display_service *service, uint8_t level);
int zd_display_service_set_deep_color(struct zd_display_service *service, uint8_t on);

uint8_t zd_display_service_supports_deep_color(const struct zd_display_service *service,
                                              uint8_t conn);
uint8_t zd_display_service_hw_decode_supported(const struct zd_display_service *service,
                                              uint32_t codec);

void zd_display_service_set_metrics(struct zd_display_service *service,
                                   struct zd_metrics *metrics);
int zd_display_service_metrics(struct zd_display_service *service,
                              struct zd_display_stats *out);

#endif /* ZEROOS_DESKTOP_DISPLAY_H */
