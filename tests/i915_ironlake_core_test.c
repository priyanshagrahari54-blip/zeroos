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

    /* 7. ZeroSmooth-Hz, ZeroSubpixel-Sharp & ZeroBoost-Nits engines. */
    struct ilk_refresh_plan rp;
    assert(ilk_plan_panel_refresh(1366U, 768U, 60U, 0, &rp) == 0);
    assert(rp.safe_hz == 60U && rp.within_lvds_spec == 1U);
    assert(ilk_plan_panel_refresh(1366U, 768U, 70U, 1, &rp) == 0);
    assert(rp.safe_hz == 70U && rp.within_lvds_spec == 1U && rp.opt_in_overclock == 1U);
    assert(ilk_plan_panel_refresh(1366U, 768U, 120U, 1, &rp) == 0);
    assert(rp.safe_hz == 60U && rp.within_lvds_spec == 0U); /* unsafe -> fallback 60 Hz */

    uint32_t sh = ilk_subpixel_sharpen_rgb(0x00808080U, 0x00404040U, 0x00404040U, 50U);
    assert(((sh >> 16) & 0xFFU) > 0x80U); /* crisp edge boost */
    uint32_t nb = ilk_nits_boost_lut_entry(128U, 80U);
    assert(((nb >> 16) & 0xFFU) > 128U);  /* perceived midtone brightness lift */
    assert(ilk_nits_boost_lut_entry(0U, 100U) == 0U);

    /* 8. Opt-in 90 Hz CVT-RB2 envelope check + 5-tap halo-free sharpen + motion blend. */
    assert(ilk_plan_panel_refresh(1366U, 768U, 90U, 1, &rp) == 0);
    assert(rp.safe_hz == 90U && rp.within_lvds_spec == 1U && rp.opt_in_overclock == 1U);
    assert(ilk_subpixel_sharpen_5tap(0x00808080U, 0x00606060U, 0x00909090U,
                                     0x00606060U, 0x00909090U, 60U) <= 0x00909090U);
    /* Static pixel returns exact crisp curr_xrgb (zero blur!). */
    assert(ilk_motion_blend_xrgb(0x00404040U, 0x00424242U, 12U) == 0x00424242U);
    /* Moving pixel blends smoothly. */
    assert(ilk_motion_blend_xrgb(0x00404040U, 0x00606060U, 12U) == 0x00505050U);

    /* 9. CRU-style custom & stretched gaming resolutions (all LVDS-checked). */
    struct ilk_cru_preset cru;
    for (uint32_t i = 0; i < ILK_CRU_PRESET_COUNT; ++i) {
        assert(ilk_get_cru_preset(i, &cru) == 0);
        assert(cru.within_lvds_spec == 1U && cru.dotclock_khz <= ILK_LVDS_SINGLE_MAX_KHZ);
    }
    assert(ilk_get_cru_preset(2U, &cru) == 0 && cru.width == 1024U && cru.stretched_4_3 == 1U);
    assert(ilk_get_cru_preset(ILK_CRU_PRESET_COUNT, &cru) == -1);

    /* 10. 2D BLT packets, tear-free MI_DISPLAY_FLIP & RC6/DPMS power FSM. */
    uint32_t blt6[6], blt8[8], flip4[4];
    assert(ilk_encode_xy_color_blt(0x00100000U, 5504U, 0U, 0U, 100U, 50U, 0x00112233U, blt6) == 6);
    assert(blt6[0] == ILK_CMD_XY_COLOR_BLT && blt6[5] == 0x00112233U);
    assert(ilk_encode_xy_color_blt(0x00100004U, 5504U, 0U, 0U, 10U, 10U, 0U, blt6) == -1);
    assert(ilk_encode_xy_src_copy_blt(0x00200000U, 5504U, 10U, 10U, 0x00100000U, 5504U, 0U, 0U, 64U, 64U, blt8) == 8);
    assert(blt8[0] == ILK_CMD_XY_SRC_COPY_BLT && blt8[7] == 0x00200000U);
    assert(ilk_encode_mi_display_flip(0x00300000U, 5504U, 0, flip4) == 4);
    assert(flip4[0] == ILK_CMD_MI_DISPLAY_FLIP && flip4[2] == 0x00300000U);
    assert(ilk_encode_mi_display_flip(0x00300040U, 5504U, 0, flip4) == -1);

    struct ilk_gpu_power_ctx pwr;
    ilk_gpu_power_init(&pwr, 50U, 5000U);
    assert(ilk_gpu_power_tick(&pwr, 1, 100U) == ILK_PWR_D0_ACTIVE);
    assert(ilk_gpu_power_tick(&pwr, 0, 149U) == ILK_PWR_D0_ACTIVE);
    assert(ilk_gpu_power_tick(&pwr, 0, 150U) == ILK_PWR_RC6_IDLE);
    assert(ilk_gpu_power_tick(&pwr, 0, 5200U) == ILK_PWR_DPMS_OFF);
    assert(ilk_gpu_power_tick(&pwr, 1, 5201U) == ILK_PWR_D0_ACTIVE);
    assert(pwr.rc6_entries == 1U);

    /* 11. Stage D1: EDID 1.3/1.4 parser, dual-pipe planner & GPU TDR reset. */
    uint8_t edid[128] = {0};
    edid[0] = 0x00U; edid[1] = 0xFFU; edid[2] = 0xFFU; edid[3] = 0xFFU;
    edid[4] = 0xFFU; edid[5] = 0xFFU; edid[6] = 0xFFU; edid[7] = 0x00U;
    /* 1366x768 @ ~60 Hz (pclk=7230 * 10kHz = 72.3 MHz, Htot=1526, Vtot=790) */
    edid[54] = 0x3EU; edid[55] = 0x1CU; /* 7230 = 0x1C3E */
    edid[56] = 0x56U; edid[57] = 0xA0U; edid[58] = 0x50U; /* Hact=1366 (0x556), Hblk=160 (0x0A0) */
    edid[59] = 0x00U; edid[60] = 0x16U; edid[61] = 0x30U; /* Vact=768 (0x300), Vblk=22 (0x016) */
    uint32_t s = 0U;
    for (uint32_t i = 0; i < 127U; ++i) s += edid[i];
    edid[127] = (uint8_t)((256U - (s & 0xFFU)) & 0xFFU);
    struct ilk_edid_mode em;
    assert(ilk_parse_edid_preferred(edid, &em) == 0);
    assert(em.valid == 1U && em.width == 1366U && em.height == 768U && em.refresh_hz == 60U);
    edid[127] ^= 0x01U; /* bad checksum must fail closed */
    assert(ilk_parse_edid_preferred(edid, &em) == -1);

    struct ilk_dual_pipe_plan dp;
    assert(ilk_plan_dual_pipe(1366U, 768U, 1920U, 1080U, ILK_MULTI_EXTEND_RIGHT, &dp) == 0);
    assert(dp.pipe_a_on == 1U && dp.pipe_b_on == 1U && dp.total_fb_w == 3286U && dp.total_fb_h == 1080U);
    assert(ilk_plan_dual_pipe(1366U, 768U, 1920U, 1080U, ILK_MULTI_MIRROR, &dp) == 0);
    assert(dp.total_fb_w == 1920U && dp.total_fb_h == 1080U);

    struct ilk_tdr_ctx tdr;
    ilk_tdr_init(&tdr, 2000U, 2U);
    assert(ilk_tdr_tick(&tdr, 0x10U, 0x40U, 1000U) == ILK_TDR_NONE);
    assert(ilk_tdr_tick(&tdr, 0x10U, 0x40U, 3000U) == ILK_TDR_RESET_RING);
    assert(ilk_tdr_tick(&tdr, 0x10U, 0x40U, 5000U) == ILK_TDR_RESET_RING);
    assert(ilk_tdr_tick(&tdr, 0x10U, 0x40U, 7000U) == ILK_TDR_DISABLE_HW_FALLBACK);

    puts("i915-ironlake-core-test: PASS");
    return 0;
}
