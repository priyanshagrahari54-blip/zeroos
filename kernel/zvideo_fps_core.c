#include "zvideo_fps_core.h"

static const struct zvideo_profile zvideo_profiles[ZVIDEO_TIER_COUNT] = {
    { ZVIDEO_TIER_360P30,  640U,  360U, 30U, 1U, 0U,   700U, "360p30"  },
    { ZVIDEO_TIER_480P30,  854U,  480U, 30U, 1U, 0U,  1200U, "480p30"  },
    { ZVIDEO_TIER_720P30, 1280U,  720U, 30U, 1U, 0U,  2500U, "720p30"  },
    { ZVIDEO_TIER_720P60, 1280U,  720U, 60U, 1U, 0U,  4000U, "720p60"  },
    { ZVIDEO_TIER_1080P30,1920U, 1080U, 30U, 1U, 0U,  4500U, "1080p30" },
    { ZVIDEO_TIER_1080P60,1920U, 1080U, 60U, 1U, 0U,  7500U, "1080p60" },
    { ZVIDEO_TIER_1440P60,2560U, 1440U, 60U, 0U, 0U, 16000U, "1440p60" },
    { ZVIDEO_TIER_2160P60,3840U, 2160U, 60U, 0U, 0U, 35000U, "4K60"    },
};

static const uint8_t zvideo_scale_ladder[5] = { 100U, 85U, 75U, 66U, 50U };

const struct zvideo_profile *zvideo_profile_get(enum zvideo_tier tier) {
    uint32_t idx = (uint32_t)tier;
    if (idx >= (uint32_t)ZVIDEO_TIER_COUNT)
        idx = (uint32_t)ZVIDEO_TIER_720P60;
    return &zvideo_profiles[idx];
}

enum zvideo_tier zvideo_select_yt_profile(const struct zvideo_select_input *in) {
    if (!in)
        return ZVIDEO_TIER_720P30;

    enum zvideo_tier cap = ZVIDEO_TIER_720P60;
    if (in->hw_cap == ZVIDEO_CAP_G560_IRONLAKE) {
        /* P6100 + Ironlake cannot SW-decode VP9/AV1 4K60 natively.
         * Default cap is 720p60 H.264 (guaranteed silicon headroom).
         * Opt-in `allow_1080p60_hw_attempt` tries H.264 1080p60 best-effort
         * with instant automatic step-down on drops >= 8% or decode > 16.6 ms. */
        if (in->allow_1080p60_hw_attempt && in->allow_60fps)
            cap = ZVIDEO_TIER_1080P60;
        else if (in->user_force_4k && in->net_kbps >= zvideo_profiles[ZVIDEO_TIER_2160P60].min_kbps)
            cap = ZVIDEO_TIER_1080P30; /* safe local cap even with 4K proxy */
        else if (in->allow_60fps)
            cap = ZVIDEO_TIER_720P60;
        else
            cap = ZVIDEO_TIER_1080P30;
    } else if (in->hw_cap == ZVIDEO_CAP_MID_SSE42_H264) {
        cap = in->allow_60fps ? ZVIDEO_TIER_1080P60 : ZVIDEO_TIER_1080P30;
    } else {
        cap = in->allow_60fps ? ZVIDEO_TIER_2160P60 : ZVIDEO_TIER_1080P30;
    }

    /* Do not waste bandwidth/CPU above panel height (unless forced 4K or
     * explicit opt-in 1080p60 H.264 unlock attempt). */
    if (!in->user_force_4k && !in->allow_1080p60_hw_attempt && in->panel_h > 0U) {
        while (cap > ZVIDEO_TIER_360P30 &&
               zvideo_profiles[cap].height > in->panel_h) {
            cap = (enum zvideo_tier)((uint32_t)cap - 1U);
        }
    }

    /* Enforce bandwidth ceiling with 15% safety headroom. */
    uint32_t usable_kbps = (in->net_kbps * 85U) / 100U;
    while (cap > ZVIDEO_TIER_360P30 &&
           zvideo_profiles[cap].min_kbps > usable_kbps) {
        cap = (enum zvideo_tier)((uint32_t)cap - 1U);
    }

    /* Step down if live drop rate or decode EMA exceeds budget. */
    if (in->drop_rate_pct >= 8U && cap > ZVIDEO_TIER_360P30)
        cap = (enum zvideo_tier)((uint32_t)cap - 1U);
    if (in->decode_ema_us > 0U) {
        uint8_t fps = zvideo_profiles[cap].fps;
        uint32_t budget_us = fps ? (1000000U / (uint32_t)fps) : 33333U;
        if (in->decode_ema_us > budget_us && cap > ZVIDEO_TIER_360P30)
            cap = (enum zvideo_tier)((uint32_t)cap - 1U);
    }
    return cap;
}

int zvideo_plan_scale(uint16_t src_w, uint16_t src_h,
                      uint16_t panel_w, uint16_t panel_h,
                      struct zvideo_scale_plan *out) {
    if (!out || !src_w || !src_h || !panel_w || !panel_h)
        return -1;

    uint64_t lhs = (uint64_t)src_w * (uint64_t)panel_h;
    uint64_t rhs = (uint64_t)src_h * (uint64_t)panel_w;
    uint16_t dw, dh;
    if (lhs >= rhs) {
        dw = panel_w;
        dh = (uint16_t)(((uint64_t)src_h * (uint64_t)panel_w) / (uint64_t)src_w);
        if (!dh) dh = 1U;
    } else {
        dh = panel_h;
        dw = (uint16_t)(((uint64_t)src_w * (uint64_t)panel_h) / (uint64_t)src_h);
        if (!dw) dw = 1U;
    }
    out->dst_x = (uint16_t)((panel_w - dw) / 2U);
    out->dst_y = (uint16_t)((panel_h - dh) / 2U);
    out->dst_w = dw;
    out->dst_h = dh;
    out->step_x_q16 = (uint32_t)(((uint64_t)src_w << 16) / (uint64_t)dw);
    out->step_y_q16 = (uint32_t)(((uint64_t)src_h << 16) / (uint64_t)dh);
    out->is_downscale = (uint8_t)((src_w > dw || src_h > dh) ? 1U : 0U);
    /* CAS-lite sharpening: light crispness on 720p->768p upscale, moderate on 4K->768p. */
    out->sharpen_q8 = out->is_downscale ? 48U : (dw > src_w ? 64U : 0U);
    out->reserved = 0U;
    return 0;
}

int zvideo_plan_scale_mode(uint16_t src_w, uint16_t src_h,
                           uint16_t panel_w, uint16_t panel_h,
                           uint8_t mode,
                           struct zvideo_scale_plan *out,
                           uint16_t *src_crop_x, uint16_t *src_crop_y,
                           uint16_t *src_crop_w, uint16_t *src_crop_h) {
    if (!out || !src_w || !src_h || !panel_w || !panel_h)
        return -1;
    if (src_crop_x) *src_crop_x = 0U;
    if (src_crop_y) *src_crop_y = 0U;
    if (src_crop_w) *src_crop_w = src_w;
    if (src_crop_h) *src_crop_h = src_h;

    if (mode == ZVIDEO_SCALE_FIT)
        return zvideo_plan_scale(src_w, src_h, panel_w, panel_h, out);

    if (mode == ZVIDEO_SCALE_STRETCH) {
        out->dst_x = 0U;
        out->dst_y = 0U;
        out->dst_w = panel_w;
        out->dst_h = panel_h;
        out->step_x_q16 = (uint32_t)(((uint64_t)src_w << 16) / (uint64_t)panel_w);
        out->step_y_q16 = (uint32_t)(((uint64_t)src_h << 16) / (uint64_t)panel_h);
        out->is_downscale = (uint8_t)((src_w > panel_w || src_h > panel_h) ? 1U : 0U);
        out->sharpen_q8 = out->is_downscale ? 40U : 48U;
        out->reserved = 0U;
        return 0;
    }

    /* ZVIDEO_SCALE_FILL: center-crop source to match panel AR -> zero bars & zero distortion. */
    uint64_t lhs = (uint64_t)src_w * (uint64_t)panel_h;
    uint64_t rhs = (uint64_t)src_h * (uint64_t)panel_w;
    uint16_t cw = src_w, ch = src_h;
    if (lhs > rhs) {
        cw = (uint16_t)(((uint64_t)src_h * (uint64_t)panel_w) / (uint64_t)panel_h);
        if (!cw) cw = 1U;
    } else if (rhs > lhs) {
        ch = (uint16_t)(((uint64_t)src_w * (uint64_t)panel_h) / (uint64_t)panel_w);
        if (!ch) ch = 1U;
    }
    if (src_crop_x) *src_crop_x = (uint16_t)((src_w - cw) / 2U);
    if (src_crop_y) *src_crop_y = (uint16_t)((src_h - ch) / 2U);
    if (src_crop_w) *src_crop_w = cw;
    if (src_crop_h) *src_crop_h = ch;
    out->dst_x = 0U;
    out->dst_y = 0U;
    out->dst_w = panel_w;
    out->dst_h = panel_h;
    out->step_x_q16 = (uint32_t)(((uint64_t)cw << 16) / (uint64_t)panel_w);
    out->step_y_q16 = (uint32_t)(((uint64_t)ch << 16) / (uint64_t)panel_h);
    out->is_downscale = (uint8_t)((cw > panel_w || ch > panel_h) ? 1U : 0U);
    out->sharpen_q8 = out->is_downscale ? 40U : 48U;
    out->reserved = 0U;
    return 0;
}

void zvideo_tbuf_init(struct zvideo_triple_buf *tb) {
    if (!tb)
        return;
    tb->display_idx = 0U;
    tb->ready_idx = 1U;
    tb->render_idx = 2U;
    tb->has_ready = 0U;
    tb->flips = 0U;
    tb->dropped_overwrites = 0U;
}

void zvideo_tbuf_publish(struct zvideo_triple_buf *tb) {
    if (!tb)
        return;
    if (tb->has_ready)
        tb->dropped_overwrites++;
    uint8_t tmp = tb->ready_idx;
    tb->ready_idx = tb->render_idx;
    tb->render_idx = tmp;
    tb->has_ready = 1U;
}

int zvideo_tbuf_present_next(struct zvideo_triple_buf *tb, uint8_t *slot_out) {
    if (!tb || !tb->has_ready)
        return 0;
    uint8_t tmp = tb->display_idx;
    tb->display_idx = tb->ready_idx;
    tb->ready_idx = tmp;
    tb->has_ready = 0U;
    tb->flips++;
    if (slot_out)
        *slot_out = tb->display_idx;
    return 1;
}

void zvideo_pace_init(struct zvideo_frame_pace *fp, uint8_t panel_hz,
                      uint8_t target_fps, uint64_t start_ns) {
    if (!fp)
        return;
    uint8_t hz = panel_hz ? panel_hz : 60U;
    uint8_t fps = target_fps ? target_fps : hz;
    fp->period_ns = 1000000000U / (uint32_t)hz;
    fp->budget_us = 1000000U / (uint32_t)fps;
    fp->next_vsync_ns = start_ns + fp->period_ns;
    fp->decode_ema_us = 0U;
    fp->blit_ema_us = 0U;
    fp->frames_presented = 0U;
    fp->frames_skipped = 0U;
    fp->early_b_skips = 0U;
}

int zvideo_pace_should_skip_bframe(const struct zvideo_frame_pace *fp) {
    if (!fp || !fp->budget_us)
        return 0;
    uint64_t est = (uint64_t)fp->decode_ema_us + (uint64_t)fp->blit_ema_us;
    uint64_t thresh = ((uint64_t)fp->budget_us * 90ULL) / 100ULL;
    return est > thresh ? 1 : 0;
}

void zvideo_pace_record_frame(struct zvideo_frame_pace *fp, uint32_t decode_us,
                              uint32_t blit_us, int skipped) {
    if (!fp)
        return;
    if (skipped) {
        fp->frames_skipped++;
        fp->early_b_skips++;
    } else {
        fp->frames_presented++;
    }
    /* Integer EMA: 3/4 old + 1/4 new (fast convergence, zero jitter). */
    if (!fp->decode_ema_us)
        fp->decode_ema_us = decode_us;
    else
        fp->decode_ema_us = (fp->decode_ema_us * 3U + decode_us) / 4U;
    if (!fp->blit_ema_us)
        fp->blit_ema_us = blit_us;
    else
        fp->blit_ema_us = (fp->blit_ema_us * 3U + blit_us) / 4U;
}

uint64_t zvideo_pace_next_deadline_ns(struct zvideo_frame_pace *fp,
                                      uint64_t now_ns) {
    if (!fp || !fp->period_ns)
        return now_ns;
    if (fp->next_vsync_ns <= now_ns) {
        uint64_t behind = now_ns - fp->next_vsync_ns;
        uint64_t steps = (behind / fp->period_ns) + 1ULL;
        fp->next_vsync_ns += steps * fp->period_ns;
    }
    uint64_t out = fp->next_vsync_ns;
    fp->next_vsync_ns += fp->period_ns;
    return out;
}

uint32_t zvideo_pace_effective_fps_x10(const struct zvideo_frame_pace *fp) {
    if (!fp)
        return 0U;
    uint32_t total = fp->decode_ema_us + fp->blit_ema_us;
    if (!total)
        return 0U;
    uint32_t fps_x10 = 10000000U / total;
    uint32_t cap_x10 = fp->budget_us ? (10000000U / fp->budget_us) : 600U;
    return fps_x10 > cap_x10 ? cap_x10 : fps_x10;
}

void zvideo_fps_gov_init(struct zvideo_fps_gov *gov, uint32_t dirty_threshold_pct) {
    if (!gov)
        return;
    gov->scale_idx = 0U;
    gov->over_budget_run = 0U;
    gov->under_budget_run = 0U;
    gov->direct_scanout = 0U;
    gov->dirty_threshold_pct = dirty_threshold_pct ? dirty_threshold_pct : 35U;
    gov->direct_scanout_frames = 0ULL;
    gov->partial_blit_frames = 0ULL;
    gov->full_blit_frames = 0ULL;
    gov->idle_suppressed_ticks = 0ULL;
}

struct zvideo_gov_decision zvideo_fps_gov_step(struct zvideo_fps_gov *gov,
                                               int is_static_idle,
                                               int video_fullscreen,
                                               uint32_t dirty_pct,
                                               uint32_t frame_time_us,
                                               uint32_t budget_us,
                                               uint8_t panel_hz) {
    struct zvideo_gov_decision d = {0};
    if (!gov) {
        d.render_scale_pct = 100U;
        d.target_fps = panel_hz ? panel_hz : 60U;
        return d;
    }
    if (is_static_idle) {
        gov->idle_suppressed_ticks++;
        gov->direct_scanout = 0U;
        d.target_fps = 0U; /* static desktop = 0 FPS, 0 CPU */
        d.render_scale_pct = zvideo_scale_ladder[gov->scale_idx];
        return d;
    }
    if (budget_us > 0U && frame_time_us > budget_us) {
        gov->under_budget_run = 0U;
        if (gov->over_budget_run < 255U)
            gov->over_budget_run++;
        if (gov->over_budget_run >= 8U && gov->scale_idx < 4U) {
            gov->scale_idx++;
            gov->over_budget_run = 0U;
        }
    } else if (budget_us > 0U && frame_time_us < (budget_us * 70U) / 100U) {
        gov->over_budget_run = 0U;
        if (gov->under_budget_run < 255U)
            gov->under_budget_run++;
        if (gov->under_budget_run >= 30U && gov->scale_idx > 0U) {
            gov->scale_idx--;
            gov->under_budget_run = 0U;
        }
    } else {
        gov->over_budget_run = 0U;
        gov->under_budget_run = 0U;
    }

    d.target_fps = panel_hz ? panel_hz : 60U;
    d.render_scale_pct = zvideo_scale_ladder[gov->scale_idx];
    if (video_fullscreen) {
        gov->direct_scanout = 1U;
        gov->direct_scanout_frames++;
        d.direct_scanout = 1U;
        d.partial_blit = 0U;
    } else if (dirty_pct <= gov->dirty_threshold_pct) {
        gov->direct_scanout = 0U;
        gov->partial_blit_frames++;
        d.direct_scanout = 0U;
        d.partial_blit = 1U;
    } else {
        gov->direct_scanout = 0U;
        gov->full_blit_frames++;
        d.direct_scanout = 0U;
        d.partial_blit = 0U;
    }
    return d;
}
