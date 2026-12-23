#ifndef ZEROOS_I915_IRONLAKE_CORE_H
#define ZEROOS_I915_IRONLAKE_CORE_H

#include "types.h"

/*
 * Intel HD Graphics (Ironlake / Gen5, Arrandale 8086:0046) Logic Core.
 *
 * Pure freestanding, integer-only register encoding & validation helpers:
 *  - Native 1366x768 LVDS panel & external mode/stride validation
 *  - Hardware cursor plane (CURACNTR/CURAPOS) sign-bit coordinate encoder
 *  - Backlight PWM (BLC_PWM_PCH_CTL2) safe clamped duty-cycle encoder
 *  - Hardware Pipe-A 256-entry Gamma LUT eye-protection (0% CPU warm tint!)
 */

/* Ironlake PCH/Pipe-A register offsets (BAR0 MMIO, strictly UC mapped). */
#define ILK_PIPEACONF       0x70008U
#define ILK_DSPACNTR        0x70180U
#define ILK_DSPASTRIDE      0x70188U
#define ILK_DSPASURF        0x7019CU
#define ILK_CURACNTR        0x70080U
#define ILK_CURABASE        0x70084U
#define ILK_CURAPOS         0x70088U
#define ILK_LGC_PALETTE_A   0x4A000U
#define ILK_BLC_PWM_CTL2    0xC8254U
#define ILK_BLC_PWM_CTL     0xC8250U

/* Cursor plane mode bits. */
#define ILK_CURSOR_MODE_DISABLE  0x00U
#define ILK_CURSOR_MODE_64_ARGB  0x27U /* 64x64 32-bit ARGB */
#define ILK_CURSOR_POS_SIGN      (1U << 15)
#define ILK_CURSOR_POS_Y_SHIFT   16U

/* Pipe gamma LUT has 256 entries per pipe. */
#define ILK_GAMMA_LUT_ENTRIES    256U

/* Maximum safe display mode accepted for Ironlake Gen5 / HDMI 1.3a envelope. */
#define ILK_MAX_WIDTH            2048U
#define ILK_MAX_HEIGHT           1536U

/* Ironlake Gen5 VCS / BSD (BitStream Decoder) ring offsets (BAR0 MMIO). */
#define ILK_VCS_RING_BASE        0x04000U
#define ILK_VCS_RING_TAIL        0x04030U
#define ILK_VCS_RING_HEAD        0x04034U
#define ILK_VCS_RING_START       0x04038U
#define ILK_VCS_RING_CTL         0x0403CU

/* Macroblock/s limits for Ironlake H.264/MPEG-2/VC-1 BSD engine (no VP9/AV1). */
#define ILK_VCS_H264_NOMINAL_MBS_SEC 245760U /* 1920x1088@30 (Level 4.1 spec) */
#define ILK_VCS_H264_UNLOCK_MBS_SEC  491520U /* 1920x1088@60 best-effort ceiling */

enum ilk_video_codec {
    ILK_CODEC_UNKNOWN = 0,
    ILK_CODEC_MPEG2   = 1,
    ILK_CODEC_VC1     = 2,
    ILK_CODEC_H264    = 3,
    ILK_CODEC_VP9     = 4, /* No HW decode on Gen5 */
    ILK_CODEC_AV1     = 5  /* No HW decode on Gen5 */
};

enum ilk_decode_tier {
    ILK_DECODE_UNSUPPORTED_SW_ONLY = 0,
    ILK_DECODE_BORDERLINE_BEST_EFFORT,
    ILK_DECODE_HW_GUARANTEED
};

/* Validate display dimensions & refresh rate (honest Ironlake envelope). */
int ilk_mode_valid(uint32_t width, uint32_t height, uint32_t refresh_hz,
                   uint32_t stride_bytes);

/* Encode signed cursor coordinates into ILK_CURAPOS format. */
uint32_t ilk_cursor_pos_encode(int32_t x, int32_t y);

/* Compute safe PWM duty cycle (0..max_period) from clamped 0..100% brightness. */
uint16_t ilk_pwm_duty_encode(uint16_t max_period, uint32_t brightness_pct);

/* Compute 24-bit 0x00RRGGBB pipe Gamma LUT entry with integer scaling
 * (r_pct/g_pct/b_pct clamped to 0..100, e.g. Warm/Night = 100/86/68). */
uint32_t ilk_gamma_lut_entry(uint32_t index, uint32_t r_pct,
                             uint32_t g_pct, uint32_t b_pct);

/* Compute video macroblocks/sec (ceil(w/16) * ceil(h/16) * fps) without FP. */
uint32_t ilk_calc_mbs_per_sec(uint32_t width, uint32_t height, uint32_t fps);

/* Honest Ironlake Gen5 VCS/BSD decode headroom classifier (no fake claims). */
enum ilk_decode_tier ilk_classify_decode_headroom(uint32_t width,
                                                  uint32_t height,
                                                  uint32_t fps,
                                                  enum ilk_video_codec codec,
                                                  int dual_channel_ram);

/* Encode 4 KB-aligned surface physical address for ILK_DSPASURF (0x7019C). */
int ilk_dspsurf_encode(uint64_t surf_phys, uint32_t stride_bytes,
                       uint32_t *surf_reg_out, uint32_t *stride_reg_out);

#endif
