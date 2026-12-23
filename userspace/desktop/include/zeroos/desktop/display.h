#ifndef ZEROOS_DESKTOP_DISPLAY_H
#define ZEROOS_DESKTOP_DISPLAY_H

/* ZEROOS userspace display service and compositor policy.
 *
 * Hardware target: Lenovo G560 with reported Intel PCI function 8086:0046,
 * subsystem 17AA:3920, revision 02. The kernel currently preserves firmware
 * scanout, exposes the linear framebuffer, provides a bounded Ironlake pipe/
 * plane snapshot, and has exact-variant gamma/vblank code. It does NOT yet
 * provide KMS modesetting, GPU command submission, accelerated blending, or
 * scanout page flips. Hardware writes have not been validated on a physical
 * G560. The boot framebuffer is 1024x768x32 in this build; policy constants
 * below are not discovered panel modes or hardware capabilities. See
 * docs/ZEROOS_MASTER/DISPLAY_G560_LOCKED.md.
 *
 * This module implements a host-testable software compositor/service on top of
 * injected kernel operations. Its BO/context/command/fence/page-flip fields
 * are policy-model data only; they do not allocate GPU memory or submit GPU
 * work. Callers decide damage and explicitly request presentation. */

#include <zeroos/desktop/common.h>
#include <zeroos/syscall.h>
#include <zeroos/desktop/metrics.h>

/* ---------------- G560-LOCKED constants (honest) ---------------- */

#define ZD_DISPLAY_G560_W          1366u   /* legacy userspace target */
#define ZD_DISPLAY_G560_H          768u
#define ZD_DISPLAY_G560_MAX_W      1920u   /* policy limit, not detected */
#define ZD_DISPLAY_G560_MAX_H      1080u
#define ZD_DISPLAY_MAX_HZ          60u     /* policy pacing cap */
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
#define ZD_DISPLAY_OPT_COMPRESS      (1u << 2)
/* Reserved legacy knobs: currently ignored; no HW page flip or RLE encoder. */
#define ZD_DISPLAY_OPT_PAGE_FLIP     (1u << 3)
#define ZD_DISPLAY_OPT_RENDER_AHEAD  (1u << 4)  /* bounded queue, 0 missed vsync */
#define ZD_DISPLAY_OPT_MAILBOX       (1u << 5)  /* show newest frame immediately */
#define ZD_DISPLAY_OPT_LOW_LATENCY   (1u << 6)  /* interactive lowest-latency path */
#define ZD_DISPLAY_OPT_VBLANK_ALIGN  (1u << 7)  /* bounded wait before software copy */
#define ZD_DISPLAY_VBLANK_WAIT_TICKS 20U

/* Performance profiles. BALANCED is the default G560 policy; MAX keeps full
 * power, bounds in-flight work, and uses newest-frame-per-vsync coalescing to
 * reduce queue latency and redundant submits. This is software policy, not a
 * claim of CPU frequency or panel hardware control. Both stay inside the
 * G560-LOCKED contract: 60Hz cap, no 4K, software-only, hw_decode=0, hdr=0. */
enum zd_display_perf_profile {
    ZD_DISPLAY_PERF_BALANCED = 0,
    ZD_DISPLAY_PERF_MAX
};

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
    /* Optional real-backend hooks. When NULL the driver degrades gracefully
     * (like `now`): EDID is synthesized, gamma/dpms are applied in software,
     * and flip-counting is tracked in the service. On-target they bind to the
     * real kernel framebuffer (fb_edid / fb_set_dpms / fb_set_gamma / flip). */
    int (*edid)(void *context, uint8_t connector, uint8_t *buf, uint32_t cap,
                uint32_t *len);
    int (*set_dpms)(void *context, uint8_t connector, uint8_t state);
    int (*set_gamma)(void *context, const uint16_t *lut, uint32_t entries);
    uint64_t (*flip_count)(void *context); /* successful present syscalls */
    uint64_t (*vblank_count)(void *context); /* real hardware IRQ counter; 0 if absent */
    int64_t (*wait_vblank)(void *context, uint64_t after,
                           uint64_t timeout_ticks); /* -errno / event count */
    int64_t (*hardware_state)(void *context,
                              struct zeroos_display_hw_state *out);
    void *context;
};

struct zd_display_connector_state {
    uint8_t type;
    uint8_t connected;
    uint8_t supports_deep_color;  /* built-in = 1, HDMI = 0 */
    uint8_t deep_color;           /* currently enabled */
    uint32_t bpp;
};

/* ---------------- EDID / modes / connectors (real parsing) ---------------- */

#define ZD_DISPLAY_EDID_SIZE        128u
#define ZD_DISPLAY_MAX_TIMINGS      16u
#define ZD_DISPLAY_MAX_MODES        16u
#define ZD_DISPLAY_MAX_CONNECTORS   2u
#define ZD_DISPLAY_GAMMA_ENTRIES    256u

struct zd_display_timing {
    uint32_t width, height, hz;
    uint8_t  preferred;
};

/* Parsed EDID-shaped data from the injected connector hook. The kernel's
 * current G560 blob is synthesized from boot framebuffer geometry, so this
 * structure is not by itself proof of a panel's real mode capabilities. */
struct zd_display_edid {
    uint8_t  valid;
    char     vendor[4];          /* PNP ID, NUL-terminated */
    uint16_t product;
    uint32_t serial;
    uint16_t week, year;         /* year = calendar year (e.g. 2010) */
    uint8_t  version, revision;
    uint8_t  is_digital;
    uint32_t max_clock_10mhz;    /* max TMDS clock, 10 MHz units */
    uint32_t native_w, native_h; /* panel native resolution */
    uint32_t timing_count;
    struct zd_display_timing timings[ZD_DISPLAY_MAX_TIMINGS];
    uint32_t preferred_index;
};

/* Parse a 128-byte EDID blob into out. Returns 0 on success, -ZD_EINVAL on a
 * malformed header or truncated blob. Pure / deterministic — safe in tests. */
int zd_display_edid_parse(const uint8_t *edid, uint32_t len,
                          struct zd_display_edid *out);

struct zd_display_mode {
    uint32_t width, height, hz, bpp;
    uint8_t  preferred;
};

/* A userspace connector-policy record with parsed EDID-shaped data and a
 * policy-clipped mode list. These limits are not kernel KMS modes or verified
 * physical connector capabilities. */
struct zd_display_connector_info {
    uint8_t  type;             /* ZD_DISPLAY_CONN_* */
    uint8_t  connected;
    struct zd_display_edid edid;
    uint32_t mode_count;
    struct zd_display_mode modes[ZD_DISPLAY_MAX_MODES];
    uint32_t max_w, max_h;     /* G560-LOCKED scanout cap for this connector */
    uint8_t  dpms;             /* ZD_DPMS_* current power state */
};

/* ---------------- planes + transforms + colour ---------------- */

enum zd_display_transform {
    ZD_TRANSFORM_NONE = 0,
    ZD_TRANSFORM_ROT_90,
    ZD_TRANSFORM_ROT_180,
    ZD_TRANSFORM_ROT_270
};

enum zd_display_plane_type {
    ZD_PLANE_PRIMARY = 0,
    ZD_PLANE_OVERLAY,
    ZD_PLANE_CURSOR
};

enum zd_display_dpms {
    ZD_DPMS_ON = 0,
    ZD_DPMS_STANDBY,
    ZD_DPMS_SUSPEND,
    ZD_DPMS_OFF
};

#define ZD_DISPLAY_MAX_PLANES 4u

/* A composited plane. Source is XRGB8888 unless pixel_format says otherwise.
 * transform rotates the source within dst; scale is an integer SW up-scale;
 * alpha is global plane opacity (0 = transparent, 255 = opaque). Planes are
 * composited in z-order PRIMARY < OVERLAY < CURSOR. */
struct zd_display_plane {
    uint8_t  type;
    uint8_t  enabled;
    int32_t  dst_x, dst_y, dst_w, dst_h;
    uint32_t src_w, src_h;
    uint32_t stride_bytes;
    const void *pixels;
    uint8_t  transform;
    uint8_t  scale;        /* integer scale 1..4 (software) */
    uint8_t  alpha;        /* global plane alpha 0..255 */
    uint8_t  pixel_format; /* ZEROOS_DISPLAY_FORMAT_* */
};

/* Pure compositor: blend the enabled planes (in z-order) into out, an XRGB8888
 * buffer of dst_w*dst_h pixels. Applies per-plane transform/scale/alpha and the
 * supplied gamma LUT (identity when gamma_entries == 0). Used by both the
 * plane-present path and the unit tests. */
int zd_display_compose(const struct zd_display_plane *planes, uint32_t count,
                       uint32_t dst_w, uint32_t dst_h,
                       const uint16_t *gamma_lut, uint32_t gamma_entries,
                       uint32_t *out);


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
    uint64_t bytes_moved;             /* bytes passed to the software backend */
    uint64_t vblank_aligned_presents;
    uint64_t vblank_wait_fallbacks;
    uint64_t bo_bytes_used;
    uint64_t clock_governor_runs;
    uint64_t clock_governor_adjustments;
    uint64_t flips;                 /* vsync-grid displayed frames */
    uint64_t frames_composited;     /* plane composites performed */
    uint64_t connectors_scanned;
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

    /* discovered connectors + G560-clipped EDID-derived mode lists */
    struct zd_display_connector_info connectors[ZD_DISPLAY_MAX_CONNECTORS];
    uint32_t connector_count;

    /* plane stack (composited at present time) */
    struct zd_display_plane planes[ZD_DISPLAY_MAX_PLANES];
    uint8_t  plane_count;

    /* Gamma uses the software compositor unless the backend explicitly
     * returns >0 to confirm a hardware LUT was programmed. */
    uint16_t gamma_lut[ZD_DISPLAY_GAMMA_ENTRIES];
    uint8_t  gamma_set;
    uint8_t  gamma_hardware;

    /* vsync flip accounting */
    uint64_t flip_count;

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
    uint8_t  low_latency;    /* interactive lowest-latency present path */
    uint64_t tick_rate_hz;   /* 0 => pacing untouched */
    uint64_t min_present_interval_ticks;
    uint64_t last_present_tick;
    uint64_t last_vblank_count;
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

/* Reconcile connector-policy records using the injected EDID hook when
 * available, otherwise the framebuffer-geometry-derived synthetic blob. The
 * result is not physical hotplug or KMS enumeration. */
int zd_display_service_scan_connectors(struct zd_display_service *service);
int zd_display_service_connector_count(const struct zd_display_service *service);
int zd_display_service_connector_info(struct zd_display_service *service,
                                      uint8_t index,
                                      struct zd_display_connector_info *out);

/* Set the userspace service's requested mode policy (w x h x bpp). This does
 * not program a hardware scanout mode; accepted values are not proof of support. */
int zd_display_service_set_mode(struct zd_display_service *service, uint32_t w,
                               uint32_t h, uint32_t bpp);

/* Reset the userspace service state and re-run its geometry probe. This does
 * not reset or re-enable the GPU; it only clears the software failure circuit. */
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

/* Plane-present: composite the enabled plane stack (primary/overlay/cursor, in
 * z-order) with transform/scale/alpha/gamma into the scanout and submit it.
 * Returns the same -ZD_E* contract as present(); the primary plane is taken
 * from the registered ZD_PLANE_PRIMARY (falling back to a whole-frame blit). */
int zd_display_service_present_planes(struct zd_display_service *service,
                                      void *out_frame, uint32_t stride,
                                      uint64_t now_tick);

/* Plane management (registered planes are composited by present_planes). */
int zd_display_service_plane_set(struct zd_display_service *service,
                                 const struct zd_display_plane *plane);
int zd_display_service_plane_disable(struct zd_display_service *service,
                                    uint8_t type);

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
int zd_display_service_set_low_latency(struct zd_display_service *service, uint8_t on);
int zd_display_service_set_performance_profile(struct zd_display_service *service,
                                              uint8_t profile);
int zd_display_service_set_tick_rate(struct zd_display_service *service,
                                    uint64_t ticks_per_sec);
int zd_display_service_set_pressure(struct zd_display_service *service, uint8_t level);
int zd_display_service_set_deep_color(struct zd_display_service *service, uint8_t on);

int zd_display_service_set_dpms(struct zd_display_service *service, uint8_t conn,
                               uint8_t state);
int zd_display_service_set_gamma(struct zd_display_service *service,
                                const uint16_t *lut, uint32_t entries);
uint64_t zd_display_service_flip_count(const struct zd_display_service *service);
uint64_t zd_display_service_vblank_count(const struct zd_display_service *service);
/* Wait for a newer real hardware vblank event, or return -ZD_ENODEV when the
 * backend has no blocking vblank operation. timeout_ticks=0 means forever. */
int64_t zd_display_service_wait_vblank(const struct zd_display_service *service,
                                       uint64_t after,
                                       uint64_t timeout_ticks);
/* Query the read-only Intel pipe/plane snapshot; -ZD_ENODEV when not injected. */
int64_t zd_display_service_hardware_state(
    const struct zd_display_service *service,
    struct zeroos_display_hw_state *out);

uint8_t zd_display_service_supports_deep_color(const struct zd_display_service *service,
                                              uint8_t conn);
uint8_t zd_display_service_hw_decode_supported(const struct zd_display_service *service,
                                              uint32_t codec);

void zd_display_service_set_metrics(struct zd_display_service *service,
                                   struct zd_metrics *metrics);
int zd_display_service_metrics(struct zd_display_service *service,
                              struct zd_display_stats *out);

#endif /* ZEROOS_DESKTOP_DISPLAY_H */
