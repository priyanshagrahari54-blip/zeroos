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
