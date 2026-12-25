#ifndef ZEROOS_ZVIDEO_FPS_CORE_H
#define ZEROOS_ZVIDEO_FPS_CORE_H

#include "types.h"

/*
 * ZeroOS Adaptive Video Playback & FPS-Boost Core (Z-VideoFPS).
 *
 * Designed specifically for smooth 59/60 FPS YouTube & desktop rendering on
 * low-spec hardware (Lenovo G560: Pentium P6100 2C/2T, no AVX/VP9 HW decode,
 * Ironlake 8086:0046, 1366x768@59Hz, 2 GB RAM) while scaling cleanly to
 * modern 4K60 hardware-decode machines.
 *
 * Pure integer, zero heap, -mgeneral-regs-only compatible:
 *  1) Hardware-aware YouTube stream ladder selector (never wastes CPU/RAM
 *     decoding invisible 4K pixels on a 1366x768 panel without HW decode).
 *  2) Z-FramePace: 59/60 Hz VSync nanosecond deadline scheduler, triple-buffer
 *     flip ring, and early B-frame skip predictor for A/V sync lock.
 *  3) Z-Scale: aspect-preserving integer fit/letterbox rect, 16.16 step ratios,
 *     and CAS-lite edge-sharpen strength planner (4K->768p & 720p->768p).
 *  4) Z-FPS Boost Governor: fullscreen direct-scanout bypass, dirty-rect gate,
 *     0 FPS static-desktop idle suppression, and hysteresis render-scale ladder.
 */

enum zvideo_hw_cap {
    ZVIDEO_CAP_G560_IRONLAKE = 0, /* P6100 2C/2T, no VP9/AV1 HW decode, 2 GB RAM */
    ZVIDEO_CAP_MID_SSE42_H264,    /* Dual/Quad core + H.264 HW decode (1080p60) */
    ZVIDEO_CAP_MODERN_HWDEC_4K60  /* VP9/AV1/HEVC HW decode (native 4K60) */
};

enum zvideo_tier {
    ZVIDEO_TIER_360P30 = 0,
    ZVIDEO_TIER_480P30,
    ZVIDEO_TIER_720P30,
    ZVIDEO_TIER_720P60,
    ZVIDEO_TIER_1080P30,
    ZVIDEO_TIER_1080P60,
    ZVIDEO_TIER_1440P60,
    ZVIDEO_TIER_2160P60,
    ZVIDEO_TIER_COUNT
};

struct zvideo_profile {
    enum zvideo_tier tier;
    uint16_t width;
    uint16_t height;
    uint8_t fps;
    uint8_t prefers_h264;
    uint16_t reserved;
    uint32_t min_kbps;
    const char *label;
};

struct zvideo_select_input {
    enum zvideo_hw_cap hw_cap;
    uint16_t panel_w;
    uint16_t panel_h;
    uint8_t panel_hz;       /* e.g. 59 on G560, 60 standard */
    uint8_t allow_60fps;
    uint8_t user_force_4k;  /* 1 = user requested 4K source (proxy/downscale) */
    uint8_t allow_1080p60_hw_attempt; /* 1 = opt-in best-effort H.264 1080p60 */
    uint8_t drop_rate_pct;  /* 0..100 recent dropped frames */
    uint32_t net_kbps;      /* measured throughput */
    uint32_t decode_ema_us; /* measured avg decode time per frame */
};

struct zvideo_scale_plan {
    uint16_t dst_x;
    uint16_t dst_y;
    uint16_t dst_w;
    uint16_t dst_h;
    uint32_t step_x_q16;    /* src_w / dst_w in 16.16 fixed point */
    uint32_t step_y_q16;    /* src_h / dst_h in 16.16 fixed point */
    uint8_t sharpen_q8;     /* 0..255 CAS-lite edge sharpen factor */
    uint8_t is_downscale;
    uint16_t reserved;
};

struct zvideo_triple_buf {
    uint8_t display_idx;
    uint8_t ready_idx;
    uint8_t render_idx;
    uint8_t has_ready;
    uint32_t flips;
    uint32_t dropped_overwrites;
};

struct zvideo_frame_pace {
    uint32_t period_ns;      /* 1e9 / panel_hz */
    uint32_t budget_us;      /* 1e6 / target_fps */
    uint64_t next_vsync_ns;
    uint32_t decode_ema_us;
    uint32_t blit_ema_us;
    uint32_t frames_presented;
    uint32_t frames_skipped;
    uint32_t early_b_skips;
};

struct zvideo_fps_gov {
    uint8_t scale_idx;       /* 0=100%, 1=85%, 2=75%, 3=66%, 4=50% */
    uint8_t over_budget_run;
    uint8_t under_budget_run;
    uint8_t direct_scanout;
    uint32_t dirty_threshold_pct;
    uint64_t direct_scanout_frames;
    uint64_t partial_blit_frames;
    uint64_t full_blit_frames;
    uint64_t idle_suppressed_ticks;
};

struct zvideo_gov_decision {
    uint8_t target_fps;      /* 0 when static idle */
    uint8_t render_scale_pct;
    uint8_t direct_scanout;  /* 1 = bypass compositor blend */
    uint8_t partial_blit;    /* 1 = dirty-rect blit only */
};

/* Lookup metadata for any stream tier (clamped safely). */
const struct zvideo_profile *zvideo_profile_get(enum zvideo_tier tier);

/* Select optimal YouTube stream tier for hardware, panel, bandwidth & load. */
enum zvideo_tier zvideo_select_yt_profile(const struct zvideo_select_input *in);

/* Plan aspect-preserving fit/letterbox rect + 16.16 step ratios + CAS-lite. */
int zvideo_plan_scale(uint16_t src_w, uint16_t src_h,
                      uint16_t panel_w, uint16_t panel_h,
                      struct zvideo_scale_plan *out);

/* Scale mode selector: FIT (letterbox, zero distortion), FILL (center-crop,
 * no bars), or STRETCH (full-panel smooth bilinear). */
#define ZVIDEO_SCALE_FIT     0U
#define ZVIDEO_SCALE_FILL    1U
#define ZVIDEO_SCALE_STRETCH 2U

int zvideo_plan_scale_mode(uint16_t src_w, uint16_t src_h,
                           uint16_t panel_w, uint16_t panel_h,
                           uint8_t mode,
                           struct zvideo_scale_plan *out,
                           uint16_t *src_crop_x, uint16_t *src_crop_y,
                           uint16_t *src_crop_w, uint16_t *src_crop_h);

/* Zero-tearing triple-buffer flip ring. */
void zvideo_tbuf_init(struct zvideo_triple_buf *tb);
void zvideo_tbuf_publish(struct zvideo_triple_buf *tb);
int zvideo_tbuf_present_next(struct zvideo_triple_buf *tb, uint8_t *slot_out);

/* 59/60 Hz VSync frame pacer with early B-frame skip predictor. */
void zvideo_pace_init(struct zvideo_frame_pace *fp, uint8_t panel_hz,
                      uint8_t target_fps, uint64_t start_ns);
int zvideo_pace_should_skip_bframe(const struct zvideo_frame_pace *fp);
void zvideo_pace_record_frame(struct zvideo_frame_pace *fp, uint32_t decode_us,
                              uint32_t blit_us, int skipped);
uint64_t zvideo_pace_next_deadline_ns(struct zvideo_frame_pace *fp,
                                      uint64_t now_ns);
uint32_t zvideo_pace_effective_fps_x10(const struct zvideo_frame_pace *fp);

/* Z-FPS Boost Governor (direct scanout, dirty gate, 0 FPS idle, scale ladder). */
void zvideo_fps_gov_init(struct zvideo_fps_gov *gov, uint32_t dirty_threshold_pct);
struct zvideo_gov_decision zvideo_fps_gov_step(struct zvideo_fps_gov *gov,
                                               int is_static_idle,
                                               int video_fullscreen,
                                               uint32_t dirty_pct,
                                               uint32_t frame_time_us,
                                               uint32_t budget_us,
                                               uint8_t panel_hz);

#endif
