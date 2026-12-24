#include <assert.h>
#include <stdio.h>
#include "i915_ironlake_core.h"

int main(void) {
    /* 1. Native G560 1366x768 @ 60 Hz with 64B-aligned stride. */
    uint32_t stride_1366 = (1366U * 4U + 63U) & ~63U; /* 5504 */
    assert(ilk_mode_valid(1366U, 768U, 60U, stride_1366) == 1);
    assert(ilk_mode_valid(1366U, 768U, 60U, 1366U * 4U) == 0); /* not 64B aligned */
    assert(ilk_mode_valid(3840U, 2160U, 60U, 3840U * 4U) == 0); /* outside Gen5 */
    assert(ilk_mode_valid(1024U, 768U, 60U, 4096U) == 1);

    /* 2. Hardware cursor sign-bit encoding. */
    assert(ilk_cursor_pos_encode(10, 20) == ((20U << 16) | 10U));
    assert(ilk_cursor_pos_encode(-5, -12) ==
           (((ILK_CURSOR_POS_SIGN | 12U) << 16) | (ILK_CURSOR_POS_SIGN | 5U)));

    /* 3. Backlight PWM duty clamping. */
    assert(ilk_pwm_duty_encode(1000U, 0U) == 0U);
    assert(ilk_pwm_duty_encode(1000U, 50U) == 500U);
    assert(ilk_pwm_duty_encode(1000U, 150U) == 1000U);

    /* 4. 0% CPU Hardware Pipe Gamma LUT (Warm/Night Eye Protection). */
    assert(ilk_gamma_lut_entry(200U, 100U, 100U, 100U) ==
           ((200U << 16) | (200U << 8) | 200U));
    uint32_t warm = ilk_gamma_lut_entry(200U, 100U, 85U, 65U);
    assert(((warm >> 16) & 0xFFU) == 200U);
    assert(((warm >> 8) & 0xFFU) == 170U);
    assert((warm & 0xFFU) == 130U);

    /* 5. Honest Gen5 VCS/BSD H.264 macroblock throughput classifier. */
    assert(ilk_calc_mbs_per_sec(1280U, 720U, 60U) == 216000U);
    assert(ilk_calc_mbs_per_sec(1920U, 1080U, 30U) == 244800U);
    assert(ilk_calc_mbs_per_sec(1920U, 1080U, 60U) == 489600U);
    assert(ilk_classify_decode_headroom(1280U, 720U, 60U, ILK_CODEC_H264, 0) ==
           ILK_DECODE_HW_GUARANTEED);
    assert(ilk_classify_decode_headroom(1920U, 1080U, 30U, ILK_CODEC_H264, 0) ==
           ILK_DECODE_HW_GUARANTEED);
    /* 1080p60 H.264: single-channel 2 GB = unsupported; dual-channel = best-effort. */
    assert(ilk_classify_decode_headroom(1920U, 1080U, 60U, ILK_CODEC_H264, 0) ==
           ILK_DECODE_UNSUPPORTED_SW_ONLY);
    assert(ilk_classify_decode_headroom(1920U, 1080U, 60U, ILK_CODEC_H264, 1) ==
           ILK_DECODE_BORDERLINE_BEST_EFFORT);
    /* VP9 / AV1 / 4K always SW-only on Gen5. */
    assert(ilk_classify_decode_headroom(1280U, 720U, 60U, ILK_CODEC_VP9, 1) ==
           ILK_DECODE_UNSUPPORTED_SW_ONLY);
    assert(ilk_classify_decode_headroom(3840U, 2160U, 60U, ILK_CODEC_H264, 1) ==
           ILK_DECODE_UNSUPPORTED_SW_ONLY);

    /* 4 KB-aligned surface + 64 B-aligned stride encoder for async page-flip. */
    uint32_t sreg = 0U, streg = 0U;
    assert(ilk_dspsurf_encode(0x80100000ULL, 5504U, &sreg, &streg) == 0);
    assert(sreg == 0x80100000U && streg == 5504U);
    assert(ilk_dspsurf_encode(0x80100010ULL, 5504U, &sreg, &streg) == -1); /* unaligned */
    assert(ilk_dspsurf_encode(0x80100000ULL, 5464U, &sreg, &streg) == -1); /* bad stride */

    /* 6. Honest G560 panel PPI/nits/Hz + IPS-like 0% CPU Gamma LUT engine. */
    uint16_t ppi = ilk_calc_panel_ppi_x10(1366U, 768U, 156U); /* 15.6" panel */
    assert(ppi >= 1000U && ppi <= 1015U); /* 100.4 PPI (100+) */
    uint32_t lut[ILK_GAMMA_LUT_ENTRIES];
    assert(ilk_fill_lut_preset(lut, ILK_DISP_IPS_VIVID) == 0);
    assert(lut[0] == 0U); /* deep black floor */
    assert(((lut[200] >> 16) & 0xFFU) > ((lut[200] >> 0) & 0xFFU)); /* D65 removes TN blue tint */
    struct ilk_panel_spec pspec;
    ilk_g560_panel_spec(ILK_DISP_IPS_VIVID, &pspec);
    assert(pspec.ppi_x10 >= 1000U && pspec.est_nits_max == 200U && pspec.refresh_hz == 60U);
    assert(pspec.is_physical_ips == 0U && pspec.lut_ips_like_active == 1U);

    puts("i915-ironlake-core-test: PASS");
    return 0;
}
