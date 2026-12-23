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
