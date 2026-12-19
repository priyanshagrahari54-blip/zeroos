#ifndef ZEROOS_DESKTOP_DISPLAY_H
#define ZEROOS_DESKTOP_DISPLAY_H

/* Display service: owns the scanout presentation path between compositor
 * output and the DISPLAY_INFO/DISPLAY_PRESENT kernel syscalls.
 *
 * Split of responsibilities (Stage 5A graphics service):
 *   kernel  — validates geometry/stride/bounds and streams pixels
 *             (display_core rules, fb lock, ENOENT on degraded boots)
 *   service — adopts the scanout geometry, gates every submission
 *             (degraded / paced / suspended / no-damage), accumulates
 *             damage into one bounded present per frame, and keeps
 *             the failure/suspension state machine
 *   compositor — decides WHAT is dirty and when a frame is due
 *
 * The service is freestanding and policy-only: the syscalls are reached
 * through injected ops so host tests exercise the exact production
 * gating logic, while the on-target shell binds the ops to the real
 * zeroos_display_info()/zeroos_display_present() wrappers. No polling:
 * callers present explicitly when damage exists. */

#include <zeroos/desktop/common.h>
#include <zeroos/syscall.h>

enum zd_display_state {
    ZD_DISPLAY_ATTACHING = 0,
    ZD_DISPLAY_LIVE = 1,      /* scanout present flag set; submits allowed */
    ZD_DISPLAY_DEGRADED = 2,  /* serial-only/info unavailable: refuses */
    ZD_DISPLAY_SUSPENDED = 3  /* failure limit hit: circuit open */
};

/* G560-LOCKED honest model. This display service targets ONLY the Lenovo G560:
 * a fixed 1366x768 WLED panel @ 60Hz (VGA + HDMI), Intel integrated graphics
 * (GMA 4500M) with NO hardware video decode. It is a SOFTWARE display pipeline
 * — there is no Vulkan/OpenGL/HW-decode/accel backend, and it never claims
 * 4K or high-refresh (the G560 panel is 60Hz). See
 * userspace/desktop/doc/gpu_vga_60hz_render_ahead_benefits.md. */
#define ZD_DISPLAY_G560_W          1366u   /* native panel width  */
#define ZD_DISPLAY_G560_H          768u    /* native panel height */
#define ZD_DISPLAY_G560_MAX_W      1920u   /* HDMI external caps at 1080p */
#define ZD_DISPLAY_G560_MAX_H      1080u
#define ZD_DISPLAY_MAX_HZ          60u     /* G560 hardware display rate */
#define ZD_DISPLAY_PRESENT_HZ      60u
#define ZD_DISPLAY_ECO_W           1280u   /* low-resource opt-in */
#define ZD_DISPLAY_ECO_H           720u
#define ZD_DISPLAY_ECO_HZ          30u

enum zd_display_backend {
    ZD_DISPLAY_BACKEND_SOFTWARE = 0   /* policy/service only; no HW claims */
};

struct zd_display_ops {
    /* Kernel DISPLAY_INFO wrapper: 0 or negative -ZD-style errno from the
     * syscall layer. Must fill info on success. */
    int (*query_info)(void *context, struct zeroos_display_info *info);
    /* Kernel DISPLAY_PRESENT wrapper: x/y/width/height in scanout pixels,
     * stride_bytes row pitch of the SOURCE, pixels = rect top-left. */
    int (*present)(void *context, uint32_t x, uint32_t y, uint32_t width,
                   uint32_t height, uint32_t stride_bytes,
                   const void *pixels);
    /* Monotonic pacing clock (scheduler ticks). */
    uint64_t (*ticks)(void *context);
    void *context;
};

struct zd_metrics; /* forward */

struct zd_display_stats {
    uint64_t frames_presented;
    uint64_t pixels_submitted;
    uint64_t presents_refused_degraded;
    uint64_t presents_refused_paced;
    uint64_t presents_refused_suspended;
    uint64_t presents_refused_empty;
    uint64_t present_failures;
    uint64_t damage_rects_accepted;
};

struct zd_display_service {
    struct zd_display_ops ops;
    struct zeroos_display_info info;
    enum zd_display_state state;
    uint32_t width;
    uint32_t height;
    uint64_t min_present_interval_ticks; /* 0 = unpaced */
    uint64_t last_present_tick;
    uint32_t has_presented;
    uint32_t consecutive_failures;
    uint32_t failure_limit;              /* suspend after N in a row */
    struct zd_rect pending_damage;       /* merged bounding box */
    uint32_t pending_valid;
    struct zd_display_stats stats;
    struct zd_metrics *metrics; /* optional part-L recorder */

    /* G560-LOCKED presentation model (honest, software). Default target is the
     * G560-native 1366x768@60; the refresh is capped at the G560's real 60Hz
     * and 4K is never claimed. See the macros above. */
    uint32_t target_w;          /* presentation target width  */
    uint32_t target_h;          /* presentation target height */
    uint32_t target_hz;         /* clamped to G560 60Hz (no high-refresh) */
    uint8_t  backend;           /* ZD_DISPLAY_BACKEND_SOFTWARE */
    uint8_t  power_mode;        /* always-full-power: default ON (no battery) */
    uint8_t  eco;               /* low-resource opt-in (forbidden while locked) */
    uint64_t clock_hz;          /* last fed CPU frequency (clock governor) */
    uint8_t  clock_tier;        /* 0..3 derived from clock_hz */
    uint32_t render_ahead_max;  /* derived from clock tier (1/2/4/8) */
    uint8_t  deep_color;        /* built-in 10-bit deep-color (SW-rendered) */
    uint8_t  hdr_capable;       /* always 0: 2010 G560 SDR panel */
    uint8_t  hw_decode;         /* always 0: G560 integrated has no HW decode */
    uint32_t max_w;             /* G560 max presentable width (HDMI 1080p) */
    uint32_t max_hz;            /* = ZD_DISPLAY_MAX_HZ (60) */
    uint64_t tick_rate_hz;      /* monotonic clock rate; 0 => pacing untouched */
};

/* ops must provide all three hooks. failure_limit 0 selects the default
 * (3). Returns -ZD_EINVAL on bad input. */
int zd_display_service_init(struct zd_display_service *service,
                            const struct zd_display_ops *ops,
                            uint32_t failure_limit);

/* Query and adopt scanout geometry. Valid info with the PRESENT flag
 * enters LIVE; valid info without it, or a query error, enters DEGRADED
 * (returns the query error or -ZD_ENOENT) — never a crash, never a
 * silent lie about hardware. Re-entering LIVE from SUSPENDED resets the
 * failure counters (explicit recovery, never automatic). Pending damage
 * is discarded: geometry may have changed, so callers re-damage after a
 * successful attach. */
int zd_display_service_attach(struct zd_display_service *service);

/* Record damage (physical, clipped to the scanout) for the next present.
 * Multiple calls merge into one bounding box. Returns -ZD_EINVAL only
 * when the service has no adopted geometry. */
int zd_display_service_damage(struct zd_display_service *service,
                              struct zd_rect rect);

/* Present accumulated damage from a full-frame pixel base.
 * 0                  — submitted (frame counted, pending cleared)
 * -ZD_EAGAIN         — paced, or nothing pending (no redundant submits)
 * -ZD_ENOENT         — degraded display (matches kernel contract)
 * -ZD_ESTATE         — suspended after repeated failures
 * other negative     — forwarded present failure (counted, may suspend)
 * now_tick comes from ops.ticks(); pass it through to keep time sources
 * single. */
void zd_display_service_set_metrics(struct zd_display_service *service,
                                   struct zd_metrics *metrics);

int zd_display_service_present(struct zd_display_service *service,
                               const void *frame_base,
                               uint32_t stride_bytes, uint64_t now_tick);

/* Present an explicit source rectangle instead of deriving the source pointer
 * from a full-frame base. zd_display_service_present() forces every caller to
 * hold a framebuffer-sized buffer; the session image is capped at 2 MB by
 * session.ld, so a 1024x768x32 frame (3 MB) cannot fit in it. That cap is why
 * the production desktop composited a 180x70 patch into the corner of an
 * otherwise untouched panel. This entry point lets a caller present the panel
 * a bounded strip at a time.
 *
 * rect is the destination in scanout pixels and must equal the pending damage;
 * pixels points at that rect's top-left in the source, whose row pitch is
 * stride_bytes. Same state machine, pacing and error contract as
 * zd_display_service_present(). */
int zd_display_service_present_rect(struct zd_display_service *service,
                                    struct zd_rect rect,
                                    uint32_t stride_bytes,
                                    const void *pixels, uint64_t now_tick);

/* ---- G560-LOCKED presentation model (honest, software) ----
 * These layer the G560-native target, refresh cap, power/clock policy and
 * honesty flags on top of the scanout service. They never change the present
 * gating contract above (which still owns degraded/paced/suspended state). */

/* Set the G560-honest presentation target. Rejects resolutions the G560 cannot
 * present (no 4K; HDMI external caps at 1080p) and clamps the refresh to the
 * G560's real 60Hz. Returns -ZD_EINVAL on an unsupported resolution. */
int zd_display_service_set_target(struct zd_display_service *service,
                                 uint32_t w, uint32_t h, uint32_t hz);

/* Always-full-power mode (default ON: no battery). Locking (on=1) clears eco and
 * restores the G560-native 1366x768@60 target; releasing (on=0) only lets an
 * explicit set_eco() opt into the low-resource mode. */
int zd_display_service_set_power_mode(struct zd_display_service *service,
                                     uint8_t on);

/* Low-resource / power mode (720p@30). Returns -ZD_EPERM while the always-full-
 * power lock is held. */
int zd_display_service_set_eco(struct zd_display_service *service, uint8_t on);

/* Feed the current CPU frequency (Hz) to the clock governor. Picks a clock tier
 * and scales render-ahead depth (LOW1/MED2/HIGH4/TURBO8); the refresh target
 * stays clamped to the G560 60Hz. A value of 0 is "no feed" (tier 0). */
int zd_display_service_set_clock_hz(struct zd_display_service *service,
                                  uint64_t hz);

/* G560 built-in deep-color (10-bit X2R10G10B10), software-rendered. The G560
 * 2010 panel is SDR, so hdr_capable stays 0 and the HDMI connector stays 8-bit;
 * this is a reported + SW-rendered capability, not a hardware scan-out claim. */
int zd_display_service_set_deep_color(struct zd_display_service *service,
                                     uint8_t on);

/* Set the monotonic clock rate (ticks/second) so set_target / clock governor can
 * translate the 60Hz cap into the service's pacing interval. tick_rate 0 leaves
 * any caller-set pacing untouched (default). */
int zd_display_service_set_tick_rate(struct zd_display_service *service,
                                    uint64_t ticks_per_sec);

/* HW video decode is never available on the G560's integrated graphics, so this
 * honestly returns 0 for every codec — the media stack must use SW / lower-res. */
uint8_t zd_display_service_hw_decode_supported(const struct zd_display_service *service,
                                             uint32_t codec);

#endif
