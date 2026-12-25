#include "i915_ironlake_core.h"

static uint32_t clamp_pct(uint32_t v) {
    return v > 100U ? 100U : v;
}

int ilk_mode_valid(uint32_t width, uint32_t height, uint32_t refresh_hz,
                   uint32_t stride_bytes) {
    if (width == 0U || height == 0U || refresh_hz == 0U)
        return 0;
    if (width > ILK_MAX_WIDTH || height > ILK_MAX_HEIGHT)
        return 0;
    if (refresh_hz < 24U || refresh_hz > 120U)
        return 0;
    uint64_t min_stride = (uint64_t)width * 4ULL; /* XRGB8888 native */
    if ((uint64_t)stride_bytes < min_stride)
        return 0;
    /* Ironlake display plane stride must be 64-byte aligned. */
    if ((stride_bytes & 63U) != 0U)
        return 0;
    return 1;
}

uint32_t ilk_cursor_pos_encode(int32_t x, int32_t y) {
    uint32_t ex = 0U;
    uint32_t ey = 0U;
    if (x < 0) {
        int32_t ax = -x;
        if (ax > 0x7FFF)
            ax = 0x7FFF;
        ex = ILK_CURSOR_POS_SIGN | (uint32_t)ax;
    } else {
        ex = (uint32_t)(x > 0x7FFF ? 0x7FFF : x);
    }
    if (y < 0) {
        int32_t ay = -y;
        if (ay > 0x7FFF)
            ay = 0x7FFF;
        ey = ILK_CURSOR_POS_SIGN | (uint32_t)ay;
    } else {
        ey = (uint32_t)(y > 0x7FFF ? 0x7FFF : y);
    }
    return (ey << ILK_CURSOR_POS_Y_SHIFT) | ex;
}

uint16_t ilk_pwm_duty_encode(uint16_t max_period, uint32_t brightness_pct) {
    if (max_period == 0U)
        return 0U;
    uint32_t pct = clamp_pct(brightness_pct);
    return (uint16_t)(((uint32_t)max_period * pct) / 100U);
}

uint32_t ilk_gamma_lut_entry(uint32_t index, uint32_t r_pct,
                             uint32_t g_pct, uint32_t b_pct) {
    if (index >= ILK_GAMMA_LUT_ENTRIES)
        index = ILK_GAMMA_LUT_ENTRIES - 1U;
    uint32_t r = (index * clamp_pct(r_pct)) / 100U;
    uint32_t g = (index * clamp_pct(g_pct)) / 100U;
    uint32_t b = (index * clamp_pct(b_pct)) / 100U;
    return (r << 16) | (g << 8) | b;
}

uint32_t ilk_calc_mbs_per_sec(uint32_t width, uint32_t height, uint32_t fps) {
    if (!width || !height || !fps)
        return 0U;
    uint32_t mb_w = (width + 15U) / 16U;
    uint32_t mb_h = (height + 15U) / 16U;
    uint64_t total = (uint64_t)mb_w * (uint64_t)mb_h * (uint64_t)fps;
    return total > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)total;
}

enum ilk_decode_tier ilk_classify_decode_headroom(uint32_t width,
                                                  uint32_t height,
                                                  uint32_t fps,
                                                  enum ilk_video_codec codec,
                                                  int dual_channel_ram) {
    if (codec != ILK_CODEC_MPEG2 && codec != ILK_CODEC_VC1 &&
        codec != ILK_CODEC_H264)
        return ILK_DECODE_UNSUPPORTED_SW_ONLY; /* VP9/AV1 have no Gen5 silicon */
    if (width > ILK_MAX_WIDTH || height > ILK_MAX_HEIGHT)
        return ILK_DECODE_UNSUPPORTED_SW_ONLY; /* 4K exceeds Gen5 MFX/BSD */
    uint32_t mbs = ilk_calc_mbs_per_sec(width, height, fps);
    if (!mbs)
        return ILK_DECODE_UNSUPPORTED_SW_ONLY;
    if (mbs <= ILK_VCS_H264_NOMINAL_MBS_SEC)
        return ILK_DECODE_HW_GUARANTEED; /* e.g. 720p60, 1080p30 H.264 */
    if (dual_channel_ram && codec == ILK_CODEC_H264 &&
        mbs <= ILK_VCS_H264_UNLOCK_MBS_SEC)
        return ILK_DECODE_BORDERLINE_BEST_EFFORT; /* 1080p60 H.264 attempt */
    return ILK_DECODE_UNSUPPORTED_SW_ONLY;
}

int ilk_dspsurf_encode(uint64_t surf_phys, uint32_t stride_bytes,
                       uint32_t *surf_reg_out, uint32_t *stride_reg_out) {
    if (!surf_phys || !surf_reg_out || !stride_reg_out)
        return -1;
    if ((surf_phys & 0xFFFULL) != 0ULL) /* 4 KB page alignment required */
        return -1;
    if (surf_phys > 0xFFFFFFFFULL)      /* Gen5 DSPASURF is 32-bit GTT offset */
        return -1;
    if (!stride_bytes || (stride_bytes & 63U) != 0U) /* 64 B stride alignment */
        return -1;
    *surf_reg_out = (uint32_t)(surf_phys & 0xFFFFF000U);
    *stride_reg_out = stride_bytes;
    return 0;
}

static uint32_t ilk_isqrt_u64(uint64_t n) {
    uint64_t x = n;
    uint64_t y = (x + 1ULL) >> 1;
    if (n == 0ULL)
        return 0U;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return (uint32_t)x;
}

uint16_t ilk_calc_panel_ppi_x10(uint32_t width, uint32_t height,
                                uint32_t diag_in_x10) {
    if (!width || !height || !diag_in_x10)
        return 0U;
    uint64_t diag_px2 = (uint64_t)width * (uint64_t)width +
                        (uint64_t)height * (uint64_t)height;
    /* Multiply by 100 before sqrt so result keeps x10 precision. */
    uint32_t diag_px_x10 = ilk_isqrt_u64(diag_px2 * 100ULL);
    uint32_t ppi_x10 = (diag_px_x10 * 10U) / diag_in_x10;
    return (ppi_x10 > 65535U) ? 65535U : (uint16_t)ppi_x10;
}

static inline uint32_t ilk_s_curve_q8(uint32_t idx, int32_t c_q8,
                                      int32_t k_q8, int32_t lift,
                                      int32_t scale_q8) {
    /* Division-free Q8 integer cubic S-curve around midtone 128. */
    int32_t d = (int32_t)idx - 128; /* -128..127 */
    int32_t y = 128 + ((d * c_q8) >> 8);
    int32_t s = (d * d) >> 7;
    int32_t bump = (s * k_q8) >> 10;
    y += (d > 0) ? bump : -bump;
    y += lift;
    if (y < 0) y = 0;
    else if (y > 255) y = 255;
    uint32_t out = (uint32_t)((y * scale_q8) >> 8);
    return out > 255U ? 255U : out;
}

static void ilk_preset_params(enum ilk_display_preset preset,
                              uint32_t *contrast, int32_t *lift,
                              uint32_t *r_pct, uint32_t *g_pct, uint32_t *b_pct) {
    *contrast = 100U; *lift = 0; *r_pct = 100U; *g_pct = 100U; *b_pct = 100U;
    switch (preset) {
    case ILK_DISP_IPS_VIVID:
        /* Deeper TN blacks, neutral D65 white balance (reduces blue cast). */
        *contrast = 118U; *lift = -3; *r_pct = 100U; *g_pct = 98U; *b_pct = 94U;
        break;
    case ILK_DISP_STUDIO_SRGB:
        *contrast = 106U; *lift = 0; *r_pct = 100U; *g_pct = 99U; *b_pct = 97U;
        break;
    case ILK_DISP_NIGHT_WARM:
        *contrast = 100U; *lift = 0; *r_pct = 100U; *g_pct = 86U; *b_pct = 66U;
        break;
    case ILK_DISP_MAX_BRIGHT:
        *contrast = 108U; *lift = 10; *r_pct = 100U; *g_pct = 100U; *b_pct = 98U;
        break;
    case ILK_DISP_DEFAULT:
    default:
        break;
    }
}

uint32_t ilk_ips_like_lut_entry(uint32_t index, enum ilk_display_preset preset) {
    if (index >= ILK_GAMMA_LUT_ENTRIES)
        index = ILK_GAMMA_LUT_ENTRIES - 1U;
    uint32_t contrast, r_pct, g_pct, b_pct;
    int32_t lift;
    ilk_preset_params(preset, &contrast, &lift, &r_pct, &g_pct, &b_pct);
    int32_t c_q8 = (int32_t)((contrast * 256U) / 100U);
    int32_t k_q8 = (int32_t)(((int32_t)contrast - 100) * 256) / 100;
    uint32_t r = ilk_s_curve_q8(index, c_q8, k_q8, lift, (int32_t)((r_pct * 256U) / 100U));
    uint32_t g = ilk_s_curve_q8(index, c_q8, k_q8, lift, (int32_t)((g_pct * 256U) / 100U));
    uint32_t b = ilk_s_curve_q8(index, c_q8, k_q8, lift, (int32_t)((b_pct * 256U) / 100U));
    return (r << 16) | (g << 8) | b;
}

int ilk_fill_lut_preset(uint32_t out_lut[ILK_GAMMA_LUT_ENTRIES],
                        enum ilk_display_preset preset) {
    if (!out_lut)
        return -1;
    uint32_t contrast, r_pct, g_pct, b_pct;
    int32_t lift;
    ilk_preset_params(preset, &contrast, &lift, &r_pct, &g_pct, &b_pct);
    /* Fast identity path when neutral preset is selected. */
    if (preset == ILK_DISP_DEFAULT) {
        for (uint32_t i = 0; i < ILK_GAMMA_LUT_ENTRIES; ++i)
            out_lut[i] = (i << 16) | (i << 8) | i;
        return 0;
    }
    /* Hoist preset Q8 gains once per 256-entry LUT (zero idiv inside loop!). */
    int32_t c_q8 = (int32_t)((contrast * 256U) / 100U);
    int32_t k_q8 = (int32_t)(((int32_t)contrast - 100) * 256) / 100;
    int32_t r_q8 = (int32_t)((r_pct * 256U) / 100U);
    int32_t g_q8 = (int32_t)((g_pct * 256U) / 100U);
    int32_t b_q8 = (int32_t)((b_pct * 256U) / 100U);
    for (uint32_t i = 0; i < ILK_GAMMA_LUT_ENTRIES; ++i) {
        int32_t d = (int32_t)i - 128;
        int32_t y = 128 + ((d * c_q8) >> 8);
        int32_t bump = (((d * d) >> 7) * k_q8) >> 10;
        y += (d > 0) ? bump : -bump;
        y += lift;
        if (y < 0) y = 0;
        else if (y > 255) y = 255;
        uint32_t r = (uint32_t)((y * r_q8) >> 8);
        uint32_t g = (uint32_t)((y * g_q8) >> 8);
        uint32_t b = (uint32_t)((y * b_q8) >> 8);
        if (r > 255U) r = 255U;
        if (g > 255U) g = 255U;
        if (b > 255U) b = 255U;
        out_lut[i] = (r << 16) | (g << 8) | b;
    }
    return 0;
}

void ilk_g560_panel_spec(enum ilk_display_preset preset,
                         struct ilk_panel_spec *out) {
    if (!out)
        return;
    out->width = 1366U;
    out->height = 768U;
    out->refresh_hz = 60U; /* verified EDID ~59.4 Hz / 60 Hz envelope */
    out->ppi_x10 = ilk_calc_panel_ppi_x10(1366U, 768U, 156U); /* 100.4 PPI */
    out->est_nits_max = 200U; /* honest hardware backlight limit */
    out->is_physical_ips = 0U; /* physical LP156WH2 is TN */
    out->lut_ips_like_active = (preset != ILK_DISP_DEFAULT) ? 1U : 0U;
}

int ilk_plan_panel_refresh(uint32_t width, uint32_t height, uint16_t target_hz,
                           int allow_reduced_blanking,
                           struct ilk_refresh_plan *out) {
    if (!out || !width || !height || target_hz < 30U || target_hz > 120U)
        return -1;
    /* Reduced blanking adds ~8% H/V overhead vs ~18% CVT standard blanking. */
    uint32_t htotal = allow_reduced_blanking ? (width + 80U) : (width + 160U);
    uint32_t vtotal = allow_reduced_blanking ? (height + 24U) : (height + 38U);
    uint64_t khz = ((uint64_t)htotal * (uint64_t)vtotal * (uint64_t)target_hz) / 1000ULL;

    out->target_hz = target_hz;
    out->dotclock_khz = (khz > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)khz;
    out->opt_in_overclock = (target_hz > 60U) ? 1U : 0U;

    if (khz <= ILK_LVDS_SINGLE_MAX_KHZ && (target_hz <= 60U || allow_reduced_blanking)) {
        out->safe_hz = target_hz;
        out->within_lvds_spec = 1U;
    } else {
        out->safe_hz = 60U; /* safe fallback — never risk panel damage */
        out->within_lvds_spec = 0U;
    }
    return 0;
}

static uint32_t ilk_sharp_chan(int32_t c, int32_t l, int32_t r, uint32_t str) {
    int32_t avg = (l + r) >> 1;
    int32_t out = c + ((c - avg) * (int32_t)str) / 100;
    if (out < 0) out = 0;
    if (out > 255) out = 255;
    return (uint32_t)out;
}

uint32_t ilk_subpixel_sharpen_rgb(uint32_t center_xrgb, uint32_t left_xrgb,
                                  uint32_t right_xrgb, uint32_t strength_pct) {
    uint32_t s = clamp_pct(strength_pct);
    if (!s)
        return center_xrgb & 0x00FFFFFFU;
    uint32_t r = ilk_sharp_chan((int32_t)((center_xrgb >> 16) & 0xFFU),
                                (int32_t)((left_xrgb >> 16) & 0xFFU),
                                (int32_t)((right_xrgb >> 16) & 0xFFU), s);
    uint32_t g = ilk_sharp_chan((int32_t)((center_xrgb >> 8) & 0xFFU),
                                (int32_t)((left_xrgb >> 8) & 0xFFU),
                                (int32_t)((right_xrgb >> 8) & 0xFFU), s);
    uint32_t b = ilk_sharp_chan((int32_t)(center_xrgb & 0xFFU),
                                (int32_t)(left_xrgb & 0xFFU),
                                (int32_t)(right_xrgb & 0xFFU), s);
    return (r << 16) | (g << 8) | b;
}

uint32_t ilk_nits_boost_lut_entry(uint32_t index, uint32_t boost_pct) {
    if (index >= ILK_GAMMA_LUT_ENTRIES)
        index = ILK_GAMMA_LUT_ENTRIES - 1U;
    uint32_t b = clamp_pct(boost_pct);
    /* Parabolic midtone/shadow lift: 0 stays 0, 255 stays 255, mids pop bright. */
    uint32_t lift = (index * (255U - index) * b) / (255U * 140U);
    uint32_t v = index + lift;
    if (v > 255U) v = 255U;
    return (v << 16) | (v << 8) | v;
}

static uint32_t ilk_sharp5_chan(int32_t c, int32_t l, int32_t r,
                                int32_t u, int32_t d, uint32_t str) {
    /* Soft-clamped 5-tap unsharp mask: zero halo overshoot past local min/max. */
    int32_t lo = c, hi = c;
    if (l < lo) lo = l;
    if (l > hi) hi = l;
    if (r < lo) lo = r;
    if (r > hi) hi = r;
    if (u < lo) lo = u;
    if (u > hi) hi = u;
    if (d < lo) lo = d;
    if (d > hi) hi = d;

    int32_t avg = (l + r + u + d) >> 2;
    int32_t out = c + ((c - avg) * (int32_t)str) / 100;
    if (out < lo) out = lo;
    if (out > hi) out = hi;
    return (uint32_t)(out < 0 ? 0 : (out > 255 ? 255 : out));
}

uint32_t ilk_subpixel_sharpen_5tap(uint32_t c, uint32_t l, uint32_t r,
                                   uint32_t u, uint32_t d,
                                   uint32_t strength_pct) {
    uint32_t s = clamp_pct(strength_pct);
    if (!s)
        return c & 0x00FFFFFFU;
    uint32_t cr = ilk_sharp5_chan((int32_t)((c >> 16) & 0xFFU),
                                  (int32_t)((l >> 16) & 0xFFU),
                                  (int32_t)((r >> 16) & 0xFFU),
                                  (int32_t)((u >> 16) & 0xFFU),
                                  (int32_t)((d >> 16) & 0xFFU), s);
    uint32_t cg = ilk_sharp5_chan((int32_t)((c >> 8) & 0xFFU),
                                  (int32_t)((l >> 8) & 0xFFU),
                                  (int32_t)((r >> 8) & 0xFFU),
                                  (int32_t)((u >> 8) & 0xFFU),
                                  (int32_t)((d >> 8) & 0xFFU), s);
    uint32_t cb = ilk_sharp5_chan((int32_t)(c & 0xFFU),
                                  (int32_t)(l & 0xFFU),
                                  (int32_t)(r & 0xFFU),
                                  (int32_t)(u & 0xFFU),
                                  (int32_t)(d & 0xFFU), s);
    return (cr << 16) | (cg << 8) | cb;
}

static uint32_t ilk_abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

uint32_t ilk_motion_blend_xrgb(uint32_t prev_xrgb, uint32_t curr_xrgb,
                               uint32_t motion_thresh) {
    uint32_t p = prev_xrgb & 0x00FFFFFFU;
    uint32_t c = curr_xrgb & 0x00FFFFFFU;
    uint32_t pr = (p >> 16), cr = (c >> 16);
    uint32_t pg = (p >> 8) & 0xFFU, cg = (c >> 8) & 0xFFU;
    uint32_t pb = p & 0xFFU, cb = c & 0xFFU;
    uint32_t diff = ilk_abs_diff(pr, cr) + ilk_abs_diff(pg, cg) + ilk_abs_diff(pb, cb);
    /* Static pixels or huge scene cuts return exact current frame (zero blur!). */
    if (diff <= motion_thresh || diff >= 240U)
        return c;
    /* Bit-exact branchless SWAR per-channel average: (a&b) + (((a^b)&0xFEFEFE)>>1). */
    return (p & c) + (((p ^ c) & 0x00FEFEFEU) >> 1);
}

int ilk_get_cru_preset(uint32_t idx, struct ilk_cru_preset *out) {
    static const struct {
        const char *label;
        uint16_t w, h, hz;
        uint8_t stretched;
    } presets[ILK_CRU_PRESET_COUNT] = {
        { "1366x768@60 Native",    1366U, 768U, 60U, 0U },
        { "1366x768@75* RB2",      1366U, 768U, 75U, 0U },
        { "1024x768@75* 4:3 Str",  1024U, 768U, 75U, 1U },
        { "800x600@75* 4:3 Str",    800U, 600U, 75U, 1U },
        { "1280x720@60 HD Perf",   1280U, 720U, 60U, 0U },
    };
    if (!out || idx >= ILK_CRU_PRESET_COUNT)
        return -1;
    struct ilk_refresh_plan plan;
    if (ilk_plan_panel_refresh(presets[idx].w, presets[idx].h,
                               presets[idx].hz, presets[idx].hz > 60U,
                               &plan) != 0)
        return -2;
    out->label = presets[idx].label;
    out->width = presets[idx].w;
    out->height = presets[idx].h;
    out->target_hz = plan.safe_hz;
    out->stretched_4_3 = presets[idx].stretched;
    out->within_lvds_spec = plan.within_lvds_spec;
    out->dotclock_khz = plan.dotclock_khz;
    return 0;
}

int ilk_encode_xy_color_blt(uint32_t dst_gtt, uint16_t pitch_bytes,
                            uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                            uint32_t xrgb, uint32_t out[6])
{
    if (!out || (dst_gtt & 0x3FU) != 0U || pitch_bytes == 0U ||
        (pitch_bytes & 3U) != 0U || x2 <= x1 || y2 <= y1) {
        return -1;
    }
    out[0] = ILK_CMD_XY_COLOR_BLT;
    out[1] = (3U << 24) | (0xF0U << 16) | (uint32_t)pitch_bytes; /* 32-bpp, PATCOPY */
    out[2] = ((uint32_t)y1 << 16) | (uint32_t)x1;
    out[3] = ((uint32_t)y2 << 16) | (uint32_t)x2;
    out[4] = dst_gtt;
    out[5] = xrgb;
    return 6;
}

int ilk_encode_xy_src_copy_blt(uint32_t src_gtt, uint16_t src_pitch,
                               uint16_t src_x, uint16_t src_y,
                               uint32_t dst_gtt, uint16_t dst_pitch,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t width, uint16_t height,
                               uint32_t out[8])
{
    if (!out || (src_gtt & 0x3FU) != 0U || (dst_gtt & 0x3FU) != 0U ||
        src_pitch == 0U || dst_pitch == 0U || (src_pitch & 3U) != 0U ||
        (dst_pitch & 3U) != 0U || width == 0U || height == 0U) {
        return -1;
    }
    out[0] = ILK_CMD_XY_SRC_COPY_BLT;
    out[1] = (3U << 24) | (0xCCU << 16) | (uint32_t)dst_pitch; /* 32-bpp, SRCCOPY */
    out[2] = ((uint32_t)dst_y << 16) | (uint32_t)dst_x;
    out[3] = ((uint32_t)(dst_y + height) << 16) | (uint32_t)(dst_x + width);
    out[4] = dst_gtt;
    out[5] = ((uint32_t)src_y << 16) | (uint32_t)src_x;
    out[6] = (uint32_t)src_pitch;
    out[7] = src_gtt;
    return 8;
}

int ilk_encode_mi_display_flip(uint32_t surf_gtt, uint32_t stride_bytes,
                               int async_flip, uint32_t out[4])
{
    if (!out || (surf_gtt & 0xFFFU) != 0U || stride_bytes == 0U ||
        (stride_bytes & 0x3FU) != 0U) {
        return -1;
    }
    out[0] = ILK_CMD_MI_DISPLAY_FLIP | (async_flip ? 1U : 0U);
    out[1] = stride_bytes;
    out[2] = surf_gtt;
    out[3] = 0U; /* Pipe A, linear surface, reserved=0 */
    return 4;
}

void ilk_gpu_power_init(struct ilk_gpu_power_ctx *ctx, uint32_t rc6_delay_ms,
                        uint32_t dpms_delay_ms)
{
    if (!ctx) {
        return;
    }
    ctx->state = (uint8_t)ILK_PWR_D0_ACTIVE;
    ctx->vsync_locked = 1U;
    ctx->reserved = 0U;
    ctx->rc6_delay_ms = (rc6_delay_ms == 0U) ? 50U : rc6_delay_ms;
    ctx->dpms_delay_ms = (dpms_delay_ms < ctx->rc6_delay_ms)
                             ? (ctx->rc6_delay_ms * 100U)
                             : dpms_delay_ms;
    ctx->last_activity_ms = 0ULL;
    ctx->flips_queued = 0U;
    ctx->rc6_entries = 0U;
}

enum ilk_gpu_power_state ilk_gpu_power_tick(struct ilk_gpu_power_ctx *ctx,
                                            int busy, uint64_t now_ms)
{
    uint64_t idle_ms;
    if (!ctx) {
        return ILK_PWR_D0_ACTIVE;
    }
    if (busy) {
        ctx->state = (uint8_t)ILK_PWR_D0_ACTIVE;
        ctx->last_activity_ms = now_ms;
        return ILK_PWR_D0_ACTIVE;
    }
    idle_ms = (now_ms >= ctx->last_activity_ms)
                  ? (now_ms - ctx->last_activity_ms)
                  : 0ULL;
    if (idle_ms >= (uint64_t)ctx->dpms_delay_ms) {
        ctx->state = (uint8_t)ILK_PWR_DPMS_OFF;
    } else if (idle_ms >= (uint64_t)ctx->rc6_delay_ms) {
        if (ctx->state == (uint8_t)ILK_PWR_D0_ACTIVE) {
            ctx->rc6_entries++;
        }
        ctx->state = (uint8_t)ILK_PWR_RC6_IDLE;
    }
    return (enum ilk_gpu_power_state)ctx->state;
}

int ilk_parse_edid_preferred(const uint8_t edid[128],
                             struct ilk_edid_mode *out)
{
    uint32_t sum = 0U;
    uint32_t i;
    static const uint8_t magic[8] = {
        0x00U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x00U
    };
    if (!edid || !out) {
        return -1;
    }
    out->width = 0U;
    out->height = 0U;
    out->refresh_hz = 0U;
    out->pixel_clock_khz = 0U;
    out->interlaced = 0U;
    out->valid = 0U;

    for (i = 0U; i < 8U; ++i) {
        if (edid[i] != magic[i]) {
            return -1;
        }
    }
    for (i = 0U; i < 128U; ++i) {
        sum += edid[i];
    }
    if ((sum & 0xFFU) != 0U) {
        return -1;
    }

    /* Detailed Timing Descriptor #1 starts at byte 54. */
    {
        uint32_t pclk_10khz = (uint32_t)edid[54] | ((uint32_t)edid[55] << 8);
        uint32_t h_active = (uint32_t)edid[56] | (((uint32_t)edid[58] & 0xF0U) << 4);
        uint32_t h_blank  = (uint32_t)edid[57] | (((uint32_t)edid[58] & 0x0FU) << 8);
        uint32_t v_active = (uint32_t)edid[59] | (((uint32_t)edid[61] & 0xF0U) << 4);
        uint32_t v_blank  = (uint32_t)edid[60] | (((uint32_t)edid[61] & 0x0FU) << 8);
        uint32_t h_total = h_active + h_blank;
        uint32_t v_total = v_active + v_blank;
        uint64_t denom;
        if (pclk_10khz == 0U || h_active == 0U || v_active == 0U ||
            h_total == 0U || v_total == 0U) {
            return -1;
        }
        denom = (uint64_t)h_total * (uint64_t)v_total;
        out->width = (uint16_t)h_active;
        out->height = (uint16_t)v_active;
        out->pixel_clock_khz = pclk_10khz * 10U;
        out->refresh_hz = (uint16_t)(((uint64_t)pclk_10khz * 10000ULL + denom / 2ULL) / denom);
        out->interlaced = (edid[71] & 0x80U) ? 1U : 0U;
        out->valid = 1U;
    }
    return 0;
}

int ilk_plan_dual_pipe(uint16_t lvds_w, uint16_t lvds_h,
                       uint16_t ext_w, uint16_t ext_h,
                       enum ilk_multi_mode mode,
                       struct ilk_dual_pipe_plan *out)
{
    if (!out || lvds_w == 0U || lvds_h == 0U ||
        lvds_w > ILK_MAX_WIDTH || lvds_h > ILK_MAX_HEIGHT) {
        return -1;
    }
    out->pipe_a_on = 0U;
    out->pipe_b_on = 0U;
    out->pipe_a_w = 0U; out->pipe_a_h = 0U;
    out->pipe_b_w = 0U; out->pipe_b_h = 0U;
    out->total_fb_w = 0U; out->total_fb_h = 0U;
    out->valid = 0U;

    if (mode == ILK_MULTI_SINGLE_LVDS || ext_w == 0U || ext_h == 0U) {
        out->pipe_a_on = 1U;
        out->pipe_a_w = lvds_w; out->pipe_a_h = lvds_h;
        out->total_fb_w = lvds_w; out->total_fb_h = lvds_h;
        out->valid = 1U;
        return 0;
    }
    if (ext_w > ILK_MAX_WIDTH || ext_h > ILK_MAX_HEIGHT) {
        return -1;
    }
    switch (mode) {
    case ILK_MULTI_MIRROR:
        out->pipe_a_on = 1U;
        out->pipe_b_on = 1U;
        out->pipe_a_w = lvds_w; out->pipe_a_h = lvds_h;
        out->pipe_b_w = ext_w;  out->pipe_b_h = ext_h;
        out->total_fb_w = (lvds_w >= ext_w) ? lvds_w : ext_w;
        out->total_fb_h = (lvds_h >= ext_h) ? lvds_h : ext_h;
        out->valid = 1U;
        return 0;
    case ILK_MULTI_EXTEND_RIGHT:
        if ((uint32_t)lvds_w + (uint32_t)ext_w > 4096U) {
            return -1; /* Exceeds Ironlake 4K linear stride envelope */
        }
        out->pipe_a_on = 1U;
        out->pipe_b_on = 1U;
        out->pipe_a_w = lvds_w; out->pipe_a_h = lvds_h;
        out->pipe_b_w = ext_w;  out->pipe_b_h = ext_h;
        out->total_fb_w = (uint16_t)(lvds_w + ext_w);
        out->total_fb_h = (lvds_h >= ext_h) ? lvds_h : ext_h;
        out->valid = 1U;
        return 0;
    case ILK_MULTI_EXTERNAL_ONLY:
        out->pipe_b_on = 1U;
        out->pipe_b_w = ext_w; out->pipe_b_h = ext_h;
        out->total_fb_w = ext_w; out->total_fb_h = ext_h;
        out->valid = 1U;
        return 0;
    default:
        return -1;
    }
}

void ilk_tdr_init(struct ilk_tdr_ctx *ctx, uint32_t timeout_ms, uint8_t max_resets)
{
    if (!ctx) {
        return;
    }
    ctx->last_head = 0U;
    ctx->last_progress_ms = 0ULL;
    ctx->timeout_ms = (timeout_ms == 0U) ? 2000U : timeout_ms;
    ctx->resets_done = 0U;
    ctx->max_resets = (max_resets == 0U) ? 3U : max_resets;
    ctx->reserved = 0U;
}

enum ilk_tdr_action ilk_tdr_tick(struct ilk_tdr_ctx *ctx, uint32_t cur_head,
                                 uint32_t cur_tail, uint64_t now_ms)
{
    if (!ctx) {
        return ILK_TDR_NONE;
    }
    /* Ring empty or making forward progress -> healthy. */
    if (cur_head == cur_tail || cur_head != ctx->last_head) {
        ctx->last_head = cur_head;
        ctx->last_progress_ms = now_ms;
        return ILK_TDR_NONE;
    }
    if (now_ms >= ctx->last_progress_ms &&
        (now_ms - ctx->last_progress_ms) >= (uint64_t)ctx->timeout_ms) {
        if (ctx->resets_done < ctx->max_resets) {
            ctx->resets_done++;
            ctx->last_progress_ms = now_ms;
            return ILK_TDR_RESET_RING;
        }
        return ILK_TDR_DISABLE_HW_FALLBACK;
    }
    return ILK_TDR_NONE;
}
