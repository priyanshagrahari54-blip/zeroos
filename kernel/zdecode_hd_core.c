#include "zdecode_hd_core.h"

/* ITU-T H.264 Table 8-13: 4x4 zig-zag scan -> raster index (r*4 + c). */
const uint8_t zdec_hd_zigzag_4x4[16] = {
    0U,  1U,  4U,  8U,
    5U,  2U,  3U,  6U,
    9U,  12U, 13U, 10U,
    7U,  11U, 14U, 15U
};

/* ITU-T H.264 8.5.12.1 4x4 dequantization matrix V[qp % 6][pos_class].
 * pos_class: 0 = (even,even), 1 = (odd,odd), 2 = mixed. */
static const uint8_t g_h264_v4[6][3] = {
    { 10U, 16U, 13U },
    { 11U, 18U, 14U },
    { 13U, 20U, 16U },
    { 14U, 23U, 18U },
    { 16U, 25U, 20U },
    { 18U, 29U, 23U }
};

static inline uint8_t hd_clamp_u8(int32_t v) {
    if (v < 0) return 0U;
    if (v > 255) return 255U;
    return (uint8_t)v;
}

static inline int16_t hd_clamp_i16(int32_t v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return (int16_t)v;
}

/* --- 1. Exact H.264 4x4 zig-zag + integer dequantization --- */

int zdec_hd_dequant4x4(const int16_t coeffs_zz[16], uint8_t qp,
                       int16_t out_raster[16]) {
    if (!coeffs_zz || !out_raster || qp > 51U)
        return -1;
    uint8_t q_m = (uint8_t)(qp % 6U);
    uint8_t q_p = (uint8_t)(qp / 6U);
    for (uint8_t i = 0U; i < 16U; ++i) {
        uint8_t pos = zdec_hd_zigzag_4x4[i];
        uint8_t r = (uint8_t)(pos >> 2);
        uint8_t c = (uint8_t)(pos & 3U);
        uint8_t cls;
        if (((r | c) & 1U) == 0U)
            cls = 0U;
        else if ((r & c & 1U) != 0U)
            cls = 1U;
        else
            cls = 2U;
        int32_t scale = (int32_t)g_h264_v4[q_m][cls] << q_p;
        out_raster[pos] = hd_clamp_i16((int32_t)coeffs_zz[i] * scale);
    }
    return 0;
}

/* --- 2. Single-pass anti-aliased box-filter YUV420 -> XRGB8888 --- */

static inline uint8_t hd_bilerp(const uint8_t *plane, uint32_t stride,
                                uint32_t w, uint32_t h,
                                int32_t x_q8, int32_t y_q8) {
    if (x_q8 < 0) x_q8 = 0;
    if (y_q8 < 0) y_q8 = 0;
    int32_t mx = ((int32_t)w - 1) << 8;
    int32_t my = ((int32_t)h - 1) << 8;
    if (x_q8 > mx) x_q8 = mx;
    if (y_q8 > my) y_q8 = my;
    uint32_t x0 = (uint32_t)(x_q8 >> 8), y0 = (uint32_t)(y_q8 >> 8);
    uint32_t x1 = (x0 + 1U < w) ? (x0 + 1U) : x0;
    uint32_t y1 = (y0 + 1U < h) ? (y0 + 1U) : y0;
    uint32_t fx = (uint32_t)(x_q8 & 0xFF), fy = (uint32_t)(y_q8 & 0xFF);
    uint32_t ix = 256U - fx, iy = 256U - fy;
    const uint8_t *r0 = plane + y0 * stride;
    const uint8_t *r1 = plane + y1 * stride;
    uint32_t top = (uint32_t)r0[x0] * ix + (uint32_t)r0[x1] * fx;
    uint32_t bot = (uint32_t)r1[x0] * ix + (uint32_t)r1[x1] * fx;
    return (uint8_t)((top * iy + bot * fy + 32768U) >> 16);
}

int zdec_hd_yuv420_to_xrgb_box(const struct zdec_yuv420_frame *src,
                               uint32_t *dst_fb, uint32_t dst_stride_px,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t dst_w, uint16_t dst_h,
                               uint8_t color_matrix) {
    if (!src || !src->y || !src->u || !src->v || !dst_fb)
        return -1;
    if (!src->width || !src->height || !dst_w || !dst_h)
        return -1;
    if (dst_stride_px < (uint32_t)dst_x + (uint32_t)dst_w)
        return -1;

    const int32_t c_y  = 1192;
    const int32_t c_rv = (color_matrix == ZDEC_COLOR_BT709) ? 1836 : 1634;
    const int32_t c_gu = (color_matrix == ZDEC_COLOR_BT709) ?  218 :  400;
    const int32_t c_gv = (color_matrix == ZDEC_COLOR_BT709) ?  546 :  833;
    const int32_t c_bu = (color_matrix == ZDEC_COLOR_BT709) ? 2166 : 2066;

    uint32_t uv_w = (uint32_t)(src->width + 1U) >> 1;
    uint32_t uv_h = (uint32_t)(src->height + 1U) >> 1;
    if (src->y_stride < src->width || src->uv_stride < uv_w)
        return -1;

    /* Upscale / stretch path: smooth 2x2 bilinear prevents blocky tearing. */
    if (dst_w > src->width || dst_h > src->height) {
        for (uint16_t dy = 0U; dy < dst_h; ++dy) {
            int32_t sy_q8 = (int32_t)((((int64_t)dy * 2 + 1) * ((int64_t)src->height << 8)) /
                                      ((int64_t)dst_h * 2)) - 128;
            int32_t cy_q8 = ((sy_q8 + 128) >> 1) - 128;
            uint32_t *out_row = dst_fb + ((uint32_t)dst_y + dy) * dst_stride_px + dst_x;
            for (uint16_t dx = 0U; dx < dst_w; ++dx) {
                int32_t sx_q8 = (int32_t)((((int64_t)dx * 2 + 1) * ((int64_t)src->width << 8)) /
                                          ((int64_t)dst_w * 2)) - 128;
                int32_t cx_q8 = ((sx_q8 + 128) >> 1) - 128;
                int32_t y_adj = (int32_t)hd_bilerp(src->y, src->y_stride, src->width, src->height, sx_q8, sy_q8) - 16;
                if (y_adj <= 0) { out_row[dx] = 0U; continue; }
                int32_t u_adj = (int32_t)hd_bilerp(src->u, src->uv_stride, uv_w, uv_h, cx_q8, cy_q8) - 128;
                int32_t v_adj = (int32_t)hd_bilerp(src->v, src->uv_stride, uv_w, uv_h, cx_q8, cy_q8) - 128;
                int32_t y_term = c_y * y_adj;
                uint32_t r = hd_clamp_u8((y_term + c_rv * v_adj + 512) >> 10);
                uint32_t g = hd_clamp_u8((y_term - c_gu * u_adj - c_gv * v_adj + 512) >> 10);
                uint32_t b = hd_clamp_u8((y_term + c_bu * u_adj + 512) >> 10);
                out_row[dx] = (r << 16) | (g << 8) | b;
            }
        }
        return 0;
    }

    for (uint16_t dy = 0U; dy < dst_h; ++dy) {
        uint32_t sy0 = (uint32_t)(((uint64_t)dy * src->height) / dst_h);
        uint32_t sy1 = (uint32_t)(((uint64_t)(dy + 1U) * src->height + dst_h - 1U) / dst_h);
        if (sy0 >= src->height) sy0 = src->height - 1U;
        if (sy1 <= sy0) sy1 = sy0 + 1U;
        if (sy1 > src->height) sy1 = src->height;
        if (sy1 - sy0 > 4U) sy1 = sy0 + 4U; /* bound inner loop for cache speed */

        uint32_t cy0 = sy0 >> 1;
        uint32_t cy1 = (sy1 + 1U) >> 1;
        if (cy0 >= uv_h) cy0 = uv_h - 1U;
        if (cy1 <= cy0) cy1 = cy0 + 1U;
        if (cy1 > uv_h) cy1 = uv_h;

        uint32_t *out_row = dst_fb + ((uint32_t)dst_y + dy) * dst_stride_px + dst_x;

        for (uint16_t dx = 0U; dx < dst_w; ++dx) {
            uint32_t sx0 = (uint32_t)(((uint64_t)dx * src->width) / dst_w);
            uint32_t sx1 = (uint32_t)(((uint64_t)(dx + 1U) * src->width + dst_w - 1U) / dst_w);
            if (sx0 >= src->width) sx0 = src->width - 1U;
            if (sx1 <= sx0) sx1 = sx0 + 1U;
            if (sx1 > src->width) sx1 = src->width;
            if (sx1 - sx0 > 4U) sx1 = sx0 + 4U;

            uint32_t y_sum = 0U;
            uint32_t y_cnt = 0U;
            for (uint32_t sy = sy0; sy < sy1; ++sy) {
                const uint8_t *yr = src->y + sy * src->y_stride;
                for (uint32_t sx = sx0; sx < sx1; ++sx) {
                    y_sum += yr[sx];
                    y_cnt++;
                }
            }

            uint32_t cx0 = sx0 >> 1;
            uint32_t cx1 = (sx1 + 1U) >> 1;
            if (cx0 >= uv_w) cx0 = uv_w - 1U;
            if (cx1 <= cx0) cx1 = cx0 + 1U;
            if (cx1 > uv_w) cx1 = uv_w;

            uint32_t u_sum = 0U;
            uint32_t v_sum = 0U;
            uint32_t c_cnt = 0U;
            for (uint32_t cy = cy0; cy < cy1; ++cy) {
                const uint8_t *ur = src->u + cy * src->uv_stride;
                const uint8_t *vr = src->v + cy * src->uv_stride;
                for (uint32_t cx = cx0; cx < cx1; ++cx) {
                    u_sum += ur[cx];
                    v_sum += vr[cx];
                    c_cnt++;
                }
            }

            int32_t y_adj = (int32_t)(y_sum / y_cnt) - 16;
            if (y_adj <= 0) { out_row[dx] = 0U; continue; }
            int32_t u_adj = (int32_t)(u_sum / c_cnt) - 128;
            int32_t v_adj = (int32_t)(v_sum / c_cnt) - 128;

            int32_t y_term = c_y * y_adj;
            uint32_t r = hd_clamp_u8((y_term + c_rv * v_adj + 512) >> 10);
            uint32_t g = hd_clamp_u8((y_term - c_gu * u_adj - c_gv * v_adj + 512) >> 10);
            uint32_t b = hd_clamp_u8((y_term + c_bu * u_adj + 512) >> 10);
            out_row[dx] = (r << 16) | (g << 8) | b;
        }
    }
    return 0;
}

/* --- 3. Zero-OOM 4K/1080p DPB & memory arena budgeter --- */

int zdec_hd_budget_memory(uint16_t src_w, uint16_t src_h,
                          uint16_t panel_w, uint16_t panel_h,
                          uint16_t media_cap_mb,
                          struct zdec_hd_mem_budget *out) {
    if (!out || !src_w || !src_h || !panel_w || !panel_h || !media_cap_mb)
        return -1;
    uint64_t pixels = (uint64_t)src_w * (uint64_t)src_h;
    uint64_t yuv_bytes = (pixels * 3ULL) >> 1;
    uint64_t full_rgb = pixels * 4ULL;
    uint64_t panel_rgb = (uint64_t)panel_w * (uint64_t)panel_h * 4ULL;
    uint64_t cap_bytes = (uint64_t)media_cap_mb * 1024ULL * 1024ULL;
    /* Reserve 4 MB for bitstream ring + slice metadata. */
    uint64_t overhead = 4ULL * 1024ULL * 1024ULL;

    uint8_t direct = (src_w > panel_w || src_h > panel_h) ? 1U : 0U;
    uint64_t active_rgb = direct ? panel_rgb : full_rgb;

    uint8_t slots = 3U;
    while (slots > 1U && (yuv_bytes * slots + active_rgb + overhead > cap_bytes))
        slots--;

    uint64_t total = yuv_bytes * slots + active_rgb + overhead;
    if (total > cap_bytes && !direct) {
        direct = 1U;
        active_rgb = panel_rgb;
        total = yuv_bytes * slots + active_rgb + overhead;
    }

    out->single_yuv_bytes = (uint32_t)yuv_bytes;
    out->full_rgb_bytes = (uint32_t)full_rgb;
    out->panel_rgb_bytes = (uint32_t)panel_rgb;
    out->total_arena_bytes = (uint32_t)total;
    out->saved_bytes_vs_full_rgb = (full_rgb > active_rgb)
                                 ? (uint32_t)(full_rgb - active_rgb) : 0U;
    out->dpb_slots = slots;
    out->direct_panel_downscale = direct;
    out->fits_budget = (total <= cap_bytes) ? 1U : 0U;
    out->reserved = 0U;
    return 0;
}

/* --- 4. Lock-free SMP horizontal macroblock-row tile splitter --- */

int zdec_hd_split_tiles(uint16_t height, uint8_t num_cores,
                        struct zdec_hd_tile_strip *out_strips,
                        uint8_t max_strips) {
    if (!height || !num_cores || !out_strips || !max_strips)
        return -1;
    uint16_t total_mbs = (uint16_t)((height + 15U) >> 4);
    uint8_t n = num_cores;
    if (n > max_strips) n = max_strips;
    if (n > total_mbs) n = (uint8_t)total_mbs;
    if (n == 0U) n = 1U;

    uint16_t base = (uint16_t)(total_mbs / n);
    uint16_t rem = (uint16_t)(total_mbs % n);
    uint16_t cur = 0U;
    for (uint8_t i = 0U; i < n; ++i) {
        uint16_t rows = (uint16_t)(base + (i < rem ? 1U : 0U));
        uint16_t end = (uint16_t)(cur + rows);
        uint16_t py0 = (uint16_t)(cur * 16U);
        uint16_t py1 = (uint16_t)(end * 16U);
        if (py1 > height) py1 = height;
        out_strips[i].mb_y_start = cur;
        out_strips[i].mb_y_end = end;
        out_strips[i].px_y_start = py0;
        out_strips[i].px_y_end = py1;
        cur = end;
    }
    return (int)n;
}

/* --- 5. Audio-safe adaptive frame pacer & quality ladder --- */

void zdec_hd_pace_init(struct zdec_hd_pacer *p, uint8_t target_fps) {
    if (!p)
        return;
    if (!target_fps) target_fps = 30U;
    p->budget_us = 1000000U / (uint32_t)target_fps;
    p->ema_frame_us = p->budget_us >> 1;
    p->quality_level = ZDEC_HD_Q_FULL;
    p->over_streak = 0U;
    p->under_streak = 0U;
    p->audio_locked = 1U;
    p->frames_kept = 0U;
    p->frames_dropped = 0U;
    p->escalations = 0U;
    p->recoveries = 0U;
}

uint8_t zdec_hd_pace_step(struct zdec_hd_pacer *p, uint32_t frame_us,
                          int is_keyframe, int is_bframe, int *drop_out) {
    if (drop_out) *drop_out = 0;
    if (!p)
        return ZDEC_HD_Q_FULL;

    /* Integer EMA: 3/4 old + 1/4 new. */
    p->ema_frame_us = ((p->ema_frame_us * 3U) + frame_us) >> 2;

    if (frame_us > p->budget_us) {
        p->over_streak++;
        p->under_streak = 0U;
        if (p->over_streak >= 3U && p->quality_level < ZDEC_HD_Q_MAX) {
            p->quality_level++;
            p->over_streak = 0U;
            p->escalations++;
        }
    } else if (frame_us < (p->budget_us * 7U) / 10U) {
        p->under_streak++;
        p->over_streak = 0U;
        if (p->under_streak >= 12U && p->quality_level > ZDEC_HD_Q_FULL) {
            p->quality_level--;
            p->under_streak = 0U;
            p->recoveries++;
        }
    } else {
        p->over_streak = 0U;
        p->under_streak = 0U;
    }

    int drop = 0;
    if (!is_keyframe) {
        if (p->quality_level >= ZDEC_HD_Q_KEYFRAME_ONLY)
            drop = 1;
        else if (p->quality_level >= ZDEC_HD_Q_DROP_B && is_bframe)
            drop = 1;
    }
    if (drop)
        p->frames_dropped++;
    else
        p->frames_kept++;
    if (drop_out)
        *drop_out = drop;
    return p->quality_level;
}

/* --- 6. Honest stream capability & execution planner --- */

int zdec_hd_plan_stream(const struct zdec_hd_stream_req *req,
                        struct zdec_hd_stream_plan *out) {
    if (!req || !out || !req->src_w || !req->src_h || !req->panel_w || !req->panel_h)
        return -1;

    uint16_t cap_mb = req->avail_ram_mb >= 512U ? 128U :
                      (req->avail_ram_mb >= 256U ? 64U : 32U);
    if (zdec_hd_budget_memory(req->src_w, req->src_h, req->panel_w,
                              req->panel_h, cap_mb, &out->mem) != 0)
        return -1;

    out->reserved = 0U;
    out->out_w = out->mem.direct_panel_downscale ? req->panel_w : req->src_w;
    out->out_h = out->mem.direct_panel_downscale ? req->panel_h : req->src_h;
    out->use_box_downscale = out->mem.direct_panel_downscale;
    out->recommend_h264 = 0U;
    out->full_rate_honest = 0U;

    /* Legal DRM gate: Netflix Widevine L1 / PlayReady / HDCP is NEVER bypassed. */
    if (req->has_drm) {
        out->mode = ZDEC_HD_MODE_REFUSED_DRM;
        out->target_fps = 0U;
        out->tile_cores = 1U;
        return -1;
    }

    uint8_t fps = req->src_fps ? req->src_fps : 30U;

    /* Modern x86-64 hardware decode target: native 1080p60 & 4K60 full rate. */
    if (req->hw_class == ZDEC_HD_HW_MODERN_4K60) {
        out->mode = ZDEC_HD_MODE_HW_SMOOTH;
        out->target_fps = fps;
        out->tile_cores = 4U;
        out->full_rate_honest = 1U;
        return 0;
    }

    /* Lenovo G560 (Pentium P6100 2C/2T, Ironlake Gen5 8086:0046). */
    out->tile_cores = 2U;
    uint32_t pixels = (uint32_t)req->src_w * (uint32_t)req->src_h;
    int is_h264_hw_family = (req->codec == ZDEC_HD_CODEC_H264 ||
                             req->codec == ZDEC_HD_CODEC_MPEG2 ||
                             req->codec == ZDEC_HD_CODEC_VC1);

    if (!is_h264_hw_family) {
        /* No VP9/AV1 hardware decode on Ironlake Gen5. */
        out->recommend_h264 = 1U;
        if (pixels > 1920U * 1088U) {
            out->mode = ZDEC_HD_MODE_NATIVE_DOWNSCALE;
            out->target_fps = 24U;
        } else {
            out->mode = ZDEC_HD_MODE_SW_ADAPTIVE;
            out->target_fps = fps > 30U ? 30U : fps;
        }
        return 0;
    }

    /* 720p60 / 1080p30 H.264: within Ironlake VCS/BSD Level 4.1 envelope. */
    if ((pixels <= 1280U * 720U && fps <= 60U) ||
        (pixels <= 1920U * 1088U && fps <= 30U)) {
        out->mode = ZDEC_HD_MODE_HW_SMOOTH;
        out->target_fps = fps;
        out->full_rate_honest = 1U;
        return 0;
    }

    /* 1080p60 H.264: tiled 2-core + zero-copy fused blit + adaptive pacer. */
    if (pixels <= 1920U * 1088U) {
        out->mode = ZDEC_HD_MODE_BEST_EFFORT_TILE;
        out->target_fps = 60U;
        out->full_rate_honest = (req->hw_class == ZDEC_HD_HW_G560_DUALCH) ? 1U : 0U;
        return 0;
    }

    /* 4K open H.264 on G560: zero-OOM box downscale unless user disables it. */
    out->mode = req->disable_downscale ? ZDEC_HD_MODE_BEST_EFFORT_TILE
                                       : ZDEC_HD_MODE_NATIVE_DOWNSCALE;
    out->target_fps = fps > 30U ? 30U : fps;
    out->use_box_downscale = (uint8_t)(req->disable_downscale ? 0U : 1U);
    out->out_w = req->disable_downscale ? req->src_w : req->panel_w;
    out->out_h = req->disable_downscale ? req->src_h : req->panel_h;
    out->full_rate_honest = 0U; /* honest: P6100 cannot guarantee native 4K60 */
    return 0;
}
