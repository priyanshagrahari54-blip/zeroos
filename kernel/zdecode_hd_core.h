#ifndef ZEROOS_ZDECODE_HD_CORE_H
#define ZEROOS_ZDECODE_HD_CORE_H

#include "types.h"
#include "zdecode_ll_core.h"

/*
 * ZeroOS ZeroDecode-HD Engine (zdecode_hd_core).
 *
 * Pure freestanding, -mgeneral-regs-only, integer-only, zero-heap engine
 * extending zdecode_ll_core for smooth 1080p60 & zero-OOM 4K open-codec
 * playback across Lenovo G560 (20042) and modern x86-64 hardware.
 *
 * Strict honesty & legal invariants:
 *  - NEVER bypasses DRM (Widevine L1 / PlayReady / HDCP required for Netflix).
 *  - NEVER fakes full-rate 4K60 on a 2010 Pentium P6100 (2C/2T, 2 GB RAM,
 *    no AVX/VP9/AV1 HW decode). Uses native-panel single-pass box downscaling,
 *    DPB budgeting, 2-core tile splitting, and audio-safe frame pacing so open
 *    4K/1080p60 files play cleanly without OOM, crashes, or audio glitches.
 */

#define ZDEC_HD_CODEC_H264  0U
#define ZDEC_HD_CODEC_VP9   1U
#define ZDEC_HD_CODEC_AV1   2U
#define ZDEC_HD_CODEC_MPEG2 3U
#define ZDEC_HD_CODEC_VC1   4U

#define ZDEC_HD_HW_G560_IRONLAKE 0U /* P6100 2C/2T, 2 GB SC DDR3-1066, no VP9/AV1 */
#define ZDEC_HD_HW_G560_DUALCH   1U /* P6100 + dual-channel RAM (borderline 1080p60) */
#define ZDEC_HD_HW_MODERN_4K60   2U /* Modern AVX2 + VP9/AV1/H.264 HW decode */

/* Playback execution mode returned by zdec_hd_plan_stream(). */
#define ZDEC_HD_MODE_REFUSED_DRM       0U /* Legal DRM gate — NEVER bypassed */
#define ZDEC_HD_MODE_HW_SMOOTH         1U /* Real-time smooth on target silicon */
#define ZDEC_HD_MODE_BEST_EFFORT_TILE  2U /* 2-core tiled + fused blit + pacer */
#define ZDEC_HD_MODE_NATIVE_DOWNSCALE  3U /* 4K->panel box downscale + DPB cap */
#define ZDEC_HD_MODE_SW_ADAPTIVE       4U /* Software fallback (prefer H.264) */

/* Audio-safe adaptive quality escalation ladder (0 = best, 5 = survival). */
#define ZDEC_HD_Q_FULL             0U
#define ZDEC_HD_Q_SKIP_DEBLOCK     1U
#define ZDEC_HD_Q_FAST_CHROMA      2U
#define ZDEC_HD_Q_DROP_B           3U
#define ZDEC_HD_Q_DOWNSCALE_NATIVE 4U
#define ZDEC_HD_Q_KEYFRAME_ONLY    5U
#define ZDEC_HD_Q_MAX              5U

/* Exact ITU-T H.264 4x4 zig-zag scan table (raster index for scan index i). */
extern const uint8_t zdec_hd_zigzag_4x4[16];

struct zdec_hd_tile_strip {
    uint16_t mb_y_start;
    uint16_t mb_y_end;     /* exclusive */
    uint16_t px_y_start;
    uint16_t px_y_end;     /* clamped to height */
};

struct zdec_hd_mem_budget {
    uint32_t single_yuv_bytes;
    uint32_t full_rgb_bytes;
    uint32_t panel_rgb_bytes;
    uint32_t total_arena_bytes;
    uint32_t saved_bytes_vs_full_rgb;
    uint8_t dpb_slots;                /* 1..3 */
    uint8_t direct_panel_downscale;   /* 1 = skip full 4K/1080p RGB staging */
    uint8_t fits_budget;              /* 1 = fits within media RAM cap */
    uint8_t reserved;
};

struct zdec_hd_pacer {
    uint32_t budget_us;       /* e.g. 16667 for 60 fps, 33333 for 30 fps */
    uint32_t ema_frame_us;
    uint8_t quality_level;    /* ZDEC_HD_Q_* */
    uint8_t over_streak;
    uint8_t under_streak;
    uint8_t audio_locked;     /* always 1: video yields to audio */
    uint32_t frames_kept;
    uint32_t frames_dropped;
    uint32_t escalations;
    uint32_t recoveries;
};

struct zdec_hd_stream_req {
    uint16_t src_w;
    uint16_t src_h;
    uint8_t src_fps;
    uint8_t codec;            /* ZDEC_HD_CODEC_* */
    uint8_t has_drm;          /* 1 = Widevine/PlayReady protected */
    uint8_t hw_class;         /* ZDEC_HD_HW_* */
    uint16_t panel_w;
    uint16_t panel_h;
    uint16_t avail_ram_mb;
    uint8_t disable_downscale;/* 1 = keep native src_w x src_h (never shrink!) */
    uint8_t reserved;
};

struct zdec_hd_stream_plan {
    uint8_t mode;             /* ZDEC_HD_MODE_* */
    uint8_t target_fps;       /* 0 if DRM refused */
    uint8_t tile_cores;       /* 1..8 balanced horizontal strips */
    uint8_t recommend_h264;   /* 1 = switch VP9/AV1 to H.264 if offered */
    uint8_t use_box_downscale;/* 1 = single-pass anti-aliased box filter */
    uint8_t full_rate_honest; /* 1 = expected full-rate on this silicon */
    uint16_t out_w;
    uint16_t out_h;
    uint8_t out_of_ram_risk;  /* 1 = native resolution exceeds safe media RAM cap */
    uint8_t reserved;
    struct zdec_hd_mem_budget mem;
};

/* 1. Exact H.264 4x4 zig-zag inverse scan + integer dequantization (no FP). */
int zdec_hd_dequant4x4(const int16_t coeffs_zz[16], uint8_t qp,
                       int16_t out_raster[16]);

/* 2. Single-pass anti-aliased box-filter YUV420 -> XRGB8888 downscaler.
 *    Streams 4K/1080p straight into panel framebuffer (zero 33 MB RGB buf!). */
int zdec_hd_yuv420_to_xrgb_box(const struct zdec_yuv420_frame *src,
                               uint32_t *dst_fb, uint32_t dst_stride_px,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t dst_w, uint16_t dst_h,
                               uint8_t color_matrix);

/* 3. Zero-OOM 4K/1080p DPB & arena memory budgeter. */
int zdec_hd_budget_memory(uint16_t src_w, uint16_t src_h,
                          uint16_t panel_w, uint16_t panel_h,
                          uint16_t media_cap_mb,
                          struct zdec_hd_mem_budget *out);

/* 4. Lock-free SMP horizontal macroblock-row strip partitioner (2C/2T P6100). */
int zdec_hd_split_tiles(uint16_t height, uint8_t num_cores,
                        struct zdec_hd_tile_strip *out_strips,
                        uint8_t max_strips);

/* 5. Audio-safe adaptive frame pacer & quality ladder. */
void zdec_hd_pace_init(struct zdec_hd_pacer *p, uint8_t target_fps);
uint8_t zdec_hd_pace_step(struct zdec_hd_pacer *p, uint32_t frame_us,
                          int is_keyframe, int is_bframe, int *drop_out);

/* 6. Honest stream capability & execution planner (refuses DRM bypass). */
int zdec_hd_plan_stream(const struct zdec_hd_stream_req *req,
                        struct zdec_hd_stream_plan *out);

#endif
