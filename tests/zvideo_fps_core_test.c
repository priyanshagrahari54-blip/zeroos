#include <assert.h>
#include <stdio.h>
#include "zvideo_fps_core.h"

int main(void) {
    /* 1. Hardware-aware YouTube stream ladder (G560 P6100 vs modern 4K60 HW). */
    struct zvideo_select_input g560 = {
        .hw_cap = ZVIDEO_CAP_G560_IRONLAKE,
        .panel_w = 1366U, .panel_h = 768U, .panel_hz = 59U,
        .allow_60fps = 1U, .user_force_4k = 0U, .drop_rate_pct = 0U,
        .net_kbps = 25000U, .decode_ema_us = 8000U
    };
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_720P60);

    g560.net_kbps = 2000U; /* slow Wi-Fi -> drops cleanly to 480p30 */
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_480P30);

    g560.net_kbps = 50000U;
    g560.drop_rate_pct = 12U; /* frame drops -> steps down one tier */
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_720P30);

    g560.drop_rate_pct = 0U;
    g560.user_force_4k = 1U; /* proxy 4K capped safely to 1080p30 on P6100 */
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_1080P30);

    /* Best-effort opt-in 1080p60 H.264 attempt on G560 + instant auto-fallback. */
    g560.user_force_4k = 0U;
    g560.allow_1080p60_hw_attempt = 1U;
    g560.net_kbps = 15000U;
    g560.decode_ema_us = 12000U;
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_1080P60);
    g560.drop_rate_pct = 10U; /* live drops -> automatic step-down to 1080p30 */
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_1080P30);
    g560.drop_rate_pct = 0U;
    g560.decode_ema_us = 19000U; /* over 16.6ms budget -> automatic step-down */
    assert(zvideo_select_yt_profile(&g560) == ZVIDEO_TIER_1080P30);

    struct zvideo_select_input modern = {
        .hw_cap = ZVIDEO_CAP_MODERN_HWDEC_4K60,
        .panel_w = 3840U, .panel_h = 2160U, .panel_hz = 60U,
        .allow_60fps = 1U, .user_force_4k = 0U, .drop_rate_pct = 0U,
        .net_kbps = 60000U, .decode_ema_us = 6000U
    };
    assert(zvideo_select_yt_profile(&modern) == ZVIDEO_TIER_2160P60);

    /* 2. Z-Scale aspect-preserving planner (4K->1366x768 & 720p->1366x768). */
    struct zvideo_scale_plan sp;
    assert(zvideo_plan_scale(3840U, 2160U, 1366U, 768U, &sp) == 0);
    assert(sp.dst_w == 1365U && sp.dst_h == 768U && sp.dst_x == 0U && sp.is_downscale == 1U);
    assert(sp.sharpen_q8 == 48U);
    assert(zvideo_plan_scale(1280U, 720U, 1366U, 768U, &sp) == 0);
    assert(sp.dst_h == 768U && sp.is_downscale == 0U && sp.sharpen_q8 == 64U);
    assert(zvideo_plan_scale(0U, 720U, 1366U, 768U, &sp) == -1);

    /* 3. Zero-tearing triple-buffer flip ring. */
    struct zvideo_triple_buf tb;
    uint8_t slot = 99U;
    zvideo_tbuf_init(&tb);
    assert(zvideo_tbuf_present_next(&tb, &slot) == 0);
    zvideo_tbuf_publish(&tb);
    assert(tb.has_ready == 1U && tb.dropped_overwrites == 0U);
    zvideo_tbuf_publish(&tb); /* overwrites unread frame cleanly */
    assert(tb.dropped_overwrites == 1U);
    assert(zvideo_tbuf_present_next(&tb, &slot) == 1 && tb.flips == 1U);

    /* 4. Z-FramePace 59 Hz VSync deadline & early B-frame skip predictor. */
    struct zvideo_frame_pace fp;
    zvideo_pace_init(&fp, 59U, 59U, 1000000ULL);
    assert(fp.period_ns == 16949152U);
    zvideo_pace_record_frame(&fp, 9000U, 2000U, 0);
    assert(zvideo_pace_should_skip_bframe(&fp) == 0);
    for (int i = 0; i < 6; ++i)
        zvideo_pace_record_frame(&fp, 15000U, 3000U, 0);
    assert(zvideo_pace_should_skip_bframe(&fp) == 1);
    assert(zvideo_pace_effective_fps_x10(&fp) <= 590U);
    uint64_t d1 = zvideo_pace_next_deadline_ns(&fp, 1000000ULL);
    assert(d1 == 1000000ULL + fp.period_ns);

    /* 5. Z-FPS Boost Governor (idle 0 FPS, direct scanout, dirty gate, scale ladder). */
    struct zvideo_fps_gov gov;
    zvideo_fps_gov_init(&gov, 35U);
    struct zvideo_gov_decision d = zvideo_fps_gov_step(&gov, 1, 0, 0U, 0U, 16666U, 59U);
    assert(d.target_fps == 0U && gov.idle_suppressed_ticks == 1ULL);
    d = zvideo_fps_gov_step(&gov, 0, 1, 100U, 10000U, 16666U, 59U);
    assert(d.direct_scanout == 1U && d.target_fps == 59U && gov.direct_scanout_frames == 1ULL);
    d = zvideo_fps_gov_step(&gov, 0, 0, 18U, 10000U, 16666U, 59U);
    assert(d.partial_blit == 1U && gov.partial_blit_frames == 1ULL);
    /* Sustained over-budget frames step render scale down 100% -> 85%. */
    for (int i = 0; i < 8; ++i)
        d = zvideo_fps_gov_step(&gov, 0, 0, 50U, 22000U, 16666U, 59U);
    assert(d.render_scale_pct == 85U);
    /* Sustained fast frames step render scale back up 85% -> 100%. */
    for (int i = 0; i < 30; ++i)
        d = zvideo_fps_gov_step(&gov, 0, 0, 50U, 8000U, 16666U, 59U);
    assert(d.render_scale_pct == 100U);

    /* Scale modes: FIT (letterbox), FILL (center-crop, no bars), STRETCH (full panel). */
    struct zvideo_scale_plan spm;
    uint16_t cx = 0U, cy = 0U, cw = 0U, ch = 0U;
    assert(zvideo_plan_scale_mode(640U, 480U, 1366U, 768U, ZVIDEO_SCALE_FIT, &spm, &cx, &cy, &cw, &ch) == 0);
    assert(spm.dst_x > 0U && spm.dst_h == 768U);
    assert(zvideo_plan_scale_mode(640U, 480U, 1366U, 768U, ZVIDEO_SCALE_FILL, &spm, &cx, &cy, &cw, &ch) == 0);
    assert(spm.dst_x == 0U && spm.dst_w == 1366U && spm.dst_h == 768U && cy > 0U && ch < 480U);
    assert(zvideo_plan_scale_mode(640U, 480U, 1366U, 768U, ZVIDEO_SCALE_STRETCH, &spm, &cx, &cy, &cw, &ch) == 0);
    assert(spm.dst_x == 0U && spm.dst_w == 1366U && spm.dst_h == 768U && cw == 640U && ch == 480U);

    puts("zvideo-fps-core-test: PASS");
    return 0;
}
