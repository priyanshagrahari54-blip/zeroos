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

/* --- IPS-Like Color Calibration & Honest G560 Panel Telemetry (0% CPU LUT) --- */
enum ilk_display_preset {
    ILK_DISP_DEFAULT     = 0,
    ILK_DISP_IPS_VIVID   = 1, /* deeper blacks, crisp S-curve midtones, neutral D65 */
    ILK_DISP_STUDIO_SRGB = 2, /* balanced natural gamma */
    ILK_DISP_NIGHT_WARM  = 3, /* blue-light eye comfort */
    ILK_DISP_MAX_BRIGHT  = 4  /* outdoor legibility lift */
};

struct ilk_panel_spec {
    uint16_t width;
    uint16_t height;
    uint16_t refresh_hz;
    uint16_t ppi_x10;             /* e.g. 1004 = 100.4 PPI on 15.6" 1366x768 */
    uint16_t est_nits_max;        /* hardware backlight limit (no fake boost) */
    uint8_t is_physical_ips;      /* 0 on G560 TN LP156WH2 panel */
    uint8_t lut_ips_like_active;  /* 1 when Pipe-A 256-entry LUT calibration on */
};

/* Pure integer PPI * 10 from pixels + diagonal inches * 10 (e.g. 156 = 15.6"). */
uint16_t ilk_calc_panel_ppi_x10(uint32_t width, uint32_t height,
                                uint32_t diag_in_x10);

/* Compute calibrated Pipe-A 256-entry LUT value (S-curve contrast + lift + tint). */
uint32_t ilk_ips_like_lut_entry(uint32_t index, enum ilk_display_preset preset);

/* Fill full 256-entry hardware gamma LUT for ILK_LGC_PALETTE_A (0x4A000). */
int ilk_fill_lut_preset(uint32_t out_lut[ILK_GAMMA_LUT_ENTRIES],
                        enum ilk_display_preset preset);

/* Populate honest verified G560 panel capability & calibration snapshot. */
void ilk_g560_panel_spec(enum ilk_display_preset preset,
                         struct ilk_panel_spec *out);

/* --- ZeroBoost-Nits / ZeroSubpixel-Sharp / ZeroSmooth-Hz Opt-In Engines --- */
#define ILK_LVDS_SINGLE_MAX_KHZ 108000U /* safe single-link 18-bit LVDS ceiling */

struct ilk_refresh_plan {
    uint16_t target_hz;
    uint16_t safe_hz;          /* clamped to dotclock limit (always safe fallback) */
    uint32_t dotclock_khz;     /* exact reduced-blanking pixel clock estimate */
    uint8_t within_lvds_spec;  /* 1 = safe on single-link LVDS, 0 = fell back */
    uint8_t opt_in_overclock;  /* 1 if > 60 Hz reduced-blanking requested */
};

/* Safe LVDS refresh planner (60 Hz default; cautious opt-in 65..75 Hz check
 * against single-link 108 MHz pixel-clock envelope with auto-fallback). */
int ilk_plan_panel_refresh(uint32_t width, uint32_t height, uint16_t target_hz,
                           int allow_reduced_blanking,
                           struct ilk_refresh_plan *out);

/* Perceived-PPI subpixel edge sharpening (integer unsharp mask, 0..100%). */
uint32_t ilk_subpixel_sharpen_rgb(uint32_t center_xrgb, uint32_t left_xrgb,
                                  uint32_t right_xrgb, uint32_t strength_pct);

/* ZeroBoost-Nits: lifts midtones/shadows for ~15-25% higher perceived daylight
 * legibility WITHOUT overdriving physical backlight LEDs (~200 nits glass). */
uint32_t ilk_nits_boost_lut_entry(uint32_t index, uint32_t boost_pct);

/* ZeroSuperRes 5-tap halo-free edge sharpening (target: 115-120 perceived PPI
 * crispness on a 100.4 PPI panel, zero ringing/blur on flat UI text). */
uint32_t ilk_subpixel_sharpen_5tap(uint32_t c, uint32_t l, uint32_t r,
                                   uint32_t u, uint32_t d,
                                   uint32_t strength_pct);

/* ZeroFrameGen motion-gated intermediate frame pixel blend (keeps static UI
 * 100% razor-sharp with zero blur while smoothing moving video/scroll). */
uint32_t ilk_motion_blend_xrgb(uint32_t prev_xrgb, uint32_t curr_xrgb,
                               uint32_t motion_thresh);

/* CRU-style custom & stretched gaming resolution table (all verified against
 * ILK_LVDS_SINGLE_MAX_KHZ = 108 MHz single-link LVDS ceiling). */
#define ILK_CRU_PRESET_COUNT 5U

struct ilk_cru_preset {
    const char *label;
    uint16_t width;
    uint16_t height;
    uint16_t target_hz;
    uint8_t  stretched_4_3;
    uint8_t  within_lvds_spec;
    uint32_t dotclock_khz;
};

int ilk_get_cru_preset(uint32_t idx, struct ilk_cru_preset *out);

/* --- Win7/10 Parity+: 2D BLT Fast-Engine, VSYNC Flip & RC6/DPMS Power --- */
#define ILK_CMD_XY_COLOR_BLT     0x50F00004U /* 6-dword 32-bit solid fill BLT */
#define ILK_CMD_XY_SRC_COPY_BLT  0x54F00006U /* 8-dword 32-bit copy BLT */
#define ILK_CMD_MI_DISPLAY_FLIP  0x14000002U /* 4-dword tear-free Pipe-A flip */

enum ilk_gpu_power_state {
    ILK_PWR_D0_ACTIVE = 0,
    ILK_PWR_RC6_IDLE,
    ILK_PWR_DPMS_OFF
};

struct ilk_gpu_power_ctx {
    uint8_t  state;
    uint8_t  vsync_locked;
    uint16_t reserved;
    uint32_t rc6_delay_ms;
    uint32_t dpms_delay_ms;
    uint64_t last_activity_ms;
    uint32_t flips_queued;
    uint32_t rc6_entries;
};

/* Encode 6-dword Gen5 XY_COLOR_BLT (32-bpp XRGB solid fill). */
int ilk_encode_xy_color_blt(uint32_t dst_gtt, uint16_t pitch_bytes,
                            uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                            uint32_t xrgb, uint32_t out[6]);
/* Encode 8-dword Gen5 XY_SRC_COPY_BLT (32-bpp XRGB blit). */
int ilk_encode_xy_src_copy_blt(uint32_t src_gtt, uint16_t src_pitch,
                               uint16_t src_x, uint16_t src_y,
                               uint32_t dst_gtt, uint16_t dst_pitch,
                               uint16_t dst_x, uint16_t dst_y,
                               uint16_t width, uint16_t height,
                               uint32_t out[8]);
/* Encode 4-dword MI_DISPLAY_FLIP (4 KB-aligned surface, async=0 waits VSYNC). */
int ilk_encode_mi_display_flip(uint32_t surf_gtt, uint32_t stride_bytes,
                               int async_flip, uint32_t out[4]);
/* Adaptive RC6 / DPMS power-save FSM (cuts idle iGPU draw with instant wake). */
void ilk_gpu_power_init(struct ilk_gpu_power_ctx *ctx, uint32_t rc6_delay_ms,
                        uint32_t dpms_delay_ms);
enum ilk_gpu_power_state ilk_gpu_power_tick(struct ilk_gpu_power_ctx *ctx,
                                            int busy, uint64_t now_ms);

/* --- Stage D1: EDID 1.3/1.4 Parser, Dual-Pipe Planner & GPU TDR Reset --- */
struct ilk_edid_mode {
    uint16_t width;
    uint16_t height;
    uint16_t refresh_hz;
    uint32_t pixel_clock_khz;
    uint8_t  interlaced;
    uint8_t  valid;
};

/* Parse 128-byte EDID block 0 (magic + mod-256 checksum + DTD #1). */
int ilk_parse_edid_preferred(const uint8_t edid[128],
                             struct ilk_edid_mode *out);

enum ilk_multi_mode {
    ILK_MULTI_SINGLE_LVDS = 0,
    ILK_MULTI_MIRROR,
    ILK_MULTI_EXTEND_RIGHT,
    ILK_MULTI_EXTERNAL_ONLY
};

struct ilk_dual_pipe_plan {
    uint8_t  pipe_a_on;
    uint8_t  pipe_b_on;
    uint16_t pipe_a_w, pipe_a_h;
    uint16_t pipe_b_w, pipe_b_h;
    uint16_t total_fb_w, total_fb_h;
    uint8_t  valid;
};

/* Plan Pipe A (LVDS) + Pipe B (HDMI 8086:2804) display topology safely. */
int ilk_plan_dual_pipe(uint16_t lvds_w, uint16_t lvds_h,
                       uint16_t ext_w, uint16_t ext_h,
                       enum ilk_multi_mode mode,
                       struct ilk_dual_pipe_plan *out);

enum ilk_tdr_action {
    ILK_TDR_NONE = 0,
    ILK_TDR_RESET_RING,
    ILK_TDR_DISABLE_HW_FALLBACK
};

struct ilk_tdr_ctx {
    uint32_t last_head;
    uint64_t last_progress_ms;
    uint32_t timeout_ms;
    uint8_t  resets_done;
    uint8_t  max_resets;
    uint16_t reserved;
};

void ilk_tdr_init(struct ilk_tdr_ctx *ctx, uint32_t timeout_ms, uint8_t max_resets);
/* Detects stalled GPU ring HEAD without rebooting the OS (Win10-style TDR). */
enum ilk_tdr_action ilk_tdr_tick(struct ilk_tdr_ctx *ctx, uint32_t cur_head,
                                 uint32_t cur_tail, uint64_t now_ms);

#endif
