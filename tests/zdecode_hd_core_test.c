#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zdecode_hd_core.h"

int main(void) {
    /* 1. Exact H.264 4x4 zig-zag inverse scan + integer dequantization. */
    int16_t zz[16];
    int16_t dq[16];
    memset(zz, 0, sizeof(zz));
    zz[0] = 1; /* DC (0,0) -> V[0][0] = 10 */
    zz[1] = 2; /* AC (0,1) -> raster 1, V[0][2] = 13 -> 26 */
    zz[4] = 3; /* AC (1,1) -> raster 5, V[0][1] = 16 -> 48 */
    assert(zdec_hd_dequant4x4(zz, 0U, dq) == 0);
    assert(dq[0] == 10 && dq[1] == 26 && dq[5] == 48);
    assert(zdec_hd_dequant4x4(zz, 24U, dq) == 0); /* << 4 */
    assert(dq[0] == 160 && dq[1] == 416 && dq[5] == 768);
    assert(zdec_hd_dequant4x4(zz, 52U, dq) == -1);

    /* 2. Anti-aliased single-pass box downscale 8x8 -> 4x4 (no staging buf). */
    uint8_t y[64], u[16], v[16];
    for (int i = 0; i < 64; ++i)
        y[i] = (i & 1) ? 235U : 16U; /* checkerboard averages smoothly! */
    memset(u, 128, sizeof(u));
    memset(v, 128, sizeof(v));
    struct zdec_yuv420_frame yf = { y, u, v, 8U, 4U, 8U, 8U };
    uint32_t fb[4 * 4];
    memset(fb, 0, sizeof(fb));
    assert(zdec_hd_yuv420_to_xrgb_box(&yf, fb, 4U, 0U, 0U, 4U, 4U,
                                      ZDEC_COLOR_BT709) == 0);
    uint32_t r = (fb[0] >> 16) & 0xFFU;
    /* Avg Y = (16+235)/2 = 125 -> mid-gray (~126), NOT black/white aliasing! */
    assert(r >= 115U && r <= 140U);

    /* 3. Zero-OOM 4K memory arena budgeter on G560 (128 MB media cap). */
    struct zdec_hd_mem_budget mb;
    assert(zdec_hd_budget_memory(3840U, 2160U, 1366U, 768U, 128U, &mb) == 0);
    assert(mb.direct_panel_downscale == 1U);
    assert(mb.fits_budget == 1U);
    assert(mb.dpb_slots >= 1U && mb.dpb_slots <= 3U);
    assert(mb.saved_bytes_vs_full_rgb > 25U * 1024U * 1024U); /* >25 MB saved! */

    /* 4. Lock-free 2-core SMP horizontal tile splitter (1080p & 4K). */
    struct zdec_hd_tile_strip strips[4];
    assert(zdec_hd_split_tiles(1080U, 2U, strips, 4U) == 2);
    assert(strips[0].mb_y_start == 0U && strips[0].mb_y_end == 34U);
    assert(strips[1].mb_y_start == 34U && strips[1].mb_y_end == 68U);
    assert(strips[1].px_y_end == 1080U);
    assert(zdec_hd_split_tiles(2160U, 2U, strips, 4U) == 2);
    assert(strips[0].mb_y_end == 68U && strips[1].mb_y_end == 135U);
    assert(strips[1].px_y_end == 2160U);

    /* 5. Audio-safe adaptive frame pacer & escalation/recovery hysteresis. */
    struct zdec_hd_pacer pacer;
    int drop = 0;
    zdec_hd_pace_init(&pacer, 60U);
    assert(pacer.audio_locked == 1U && pacer.quality_level == ZDEC_HD_Q_FULL);
    for (int i = 0; i < 12; ++i)
        (void)zdec_hd_pace_step(&pacer, 25000U, 0, 1, &drop);
    assert(pacer.quality_level >= ZDEC_HD_Q_DROP_B);
    assert(pacer.frames_dropped > 0U && pacer.escalations >= 3U);
    /* Keyframes NEVER dropped even in emergency survival mode. */
    (void)zdec_hd_pace_step(&pacer, 50000U, 1, 0, &drop);
    assert(drop == 0);
    /* Recovery when headroom returns. */
    uint8_t peak_q = pacer.quality_level;
    for (int i = 0; i < 15; ++i)
        (void)zdec_hd_pace_step(&pacer, 5000U, 0, 0, &drop);
    assert(pacer.quality_level < peak_q && pacer.recoveries >= 1U);

    /* 6. Honest stream router across DRM, YouTube 1080p60, 4K, and modern HW. */
    struct zdec_hd_stream_req req;
    struct zdec_hd_stream_plan plan;
    memset(&req, 0, sizeof(req));
    req.panel_w = 1366U; req.panel_h = 768U; req.avail_ram_mb = 1915U;

    /* Netflix DRM -> ALWAYS refused (zero bypass!). */
    req.src_w = 1920U; req.src_h = 1080U; req.src_fps = 60U;
    req.codec = ZDEC_HD_CODEC_H264; req.has_drm = 1U;
    req.hw_class = ZDEC_HD_HW_G560_IRONLAKE;
    assert(zdec_hd_plan_stream(&req, &plan) == -1);
    assert(plan.mode == ZDEC_HD_MODE_REFUSED_DRM && plan.target_fps == 0U);

    /* G560 open YouTube 1080p60 H.264 -> tiled best-effort + fused blit. */
    req.has_drm = 0U;
    assert(zdec_hd_plan_stream(&req, &plan) == 0);
    assert(plan.mode == ZDEC_HD_MODE_BEST_EFFORT_TILE);
    assert(plan.tile_cores == 2U && plan.target_fps == 60U);
    assert(plan.full_rate_honest == 0U);

    /* G560 open 4K60 H.264 -> zero-OOM box downscale to 1366x768. */
    req.src_w = 3840U; req.src_h = 2160U; req.src_fps = 60U;
    assert(zdec_hd_plan_stream(&req, &plan) == 0);
    assert(plan.mode == ZDEC_HD_MODE_NATIVE_DOWNSCALE);
    assert(plan.use_box_downscale == 1U);
    assert(plan.out_w == 1366U && plan.out_h == 768U);
    assert(plan.full_rate_honest == 0U);

    /* G560 open 4K60 H.264 with user disable_downscale=1 keeps native 3840x2160. */
    req.disable_downscale = 1U;
    assert(zdec_hd_plan_stream(&req, &plan) == 0);
    assert(plan.mode == ZDEC_HD_MODE_BEST_EFFORT_TILE);
    assert(plan.use_box_downscale == 0U);
    assert(plan.out_w == 3840U && plan.out_h == 2160U);
    assert(plan.full_rate_honest == 0U);
    req.disable_downscale = 0U;

    /* G560 VP9 -> honestly flags recommend_h264=1. */
    req.src_w = 1920U; req.src_h = 1080U; req.codec = ZDEC_HD_CODEC_VP9;
    assert(zdec_hd_plan_stream(&req, &plan) == 0);
    assert(plan.mode == ZDEC_HD_MODE_SW_ADAPTIVE && plan.recommend_h264 == 1U);

    /* Modern HW-decode x86-64 -> full native 4K60 smooth. */
    req.src_w = 3840U; req.src_h = 2160U; req.src_fps = 60U;
    req.codec = ZDEC_HD_CODEC_AV1; req.hw_class = ZDEC_HD_HW_MODERN_4K60;
    assert(zdec_hd_plan_stream(&req, &plan) == 0);
    assert(plan.mode == ZDEC_HD_MODE_HW_SMOOTH && plan.full_rate_honest == 1U);

    puts("zdecode-hd-core-test: PASS");
    return 0;
}
