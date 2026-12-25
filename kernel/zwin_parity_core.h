#ifndef ZEROOS_ZWIN_PARITY_CORE_H
#define ZEROOS_ZWIN_PARITY_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS 57th Core — Remaining Win 7 / Win 10 / Win 11 Driver & UX Parity Gaps
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 *
 *   1. Night Light / Color Temperature (2700K..9000K) + Brightness/Contrast
 *      256-entry RGB gamma LUT (feeds Ironlake LGC_PALETTE).
 *   2. Per-App Audio Session Manager with Communications Auto-Ducking (-80%),
 *      master mute, and peak VU metering (Win 7/10/11 Sound Mixer).
 *   3. Plug-and-Play USB Class Classifier (UVC Webcam, UAC1 Headset/DAC,
 *      Printer) + 12-byte UVC payload header parser.
 *   4. Smart Battery / AC Power & Lid-Close Policy + Battery Saver (<=20%)
 *      & Critical S3 (<=5%) FSM.
 *   5. Win 11 Snap Layout geometry planner (halves/quads/thirds/max) &
 *      per-monitor DPI scaler (100%..200%).
 *   6. Driver Fault Minidump Ring + Bounded Exponential-Backoff Auto-Restart
 *      (zero boot/crash loops).
 * ============================================================================ */

/* ---- 1. Night Light / Gamma Ramp ---- */

struct zcolor_lut_rgb {
    uint8_t r[256];
    uint8_t g[256];
    uint8_t b[256];
};

/* temp_k: 2700 (warm night) .. 6500 (neutral) .. 9000 (cool).
 * brightness_pct: 10..100, night_strength_pct: 0..100. */
void zcolor_build_gamma_lut(uint16_t temp_k, uint8_t brightness_pct,
                            uint8_t night_strength_pct,
                            struct zcolor_lut_rgb *out);

/* ---- 2. Per-App Audio Session Manager + Call Auto-Ducking ---- */

#define ZAUD_MAX_SESSIONS 16U

enum zaud_role {
    ZAUD_ROLE_MEDIA = 0,
    ZAUD_ROLE_GAME,
    ZAUD_ROLE_SYSTEM,
    ZAUD_ROLE_COMM_CALL
};

struct zaud_session {
    uint8_t  active;
    uint8_t  role;
    uint8_t  muted;
    uint8_t  reserved;
    uint16_t app_vol_q8;   /* 0..256 */
    uint16_t peak_abs;     /* 0..32767 VU hold */
    uint32_t app_id;
};

struct zaud_mgr {
    struct zaud_session sess[ZAUD_MAX_SESSIONS];
    uint16_t master_vol_q8;
    uint8_t  master_mute;
    uint8_t  duck_active;
    uint8_t  duck_pct;     /* default 80 = lower media to 20% during call */
    uint8_t  reserved[3];
};

void zaud_mgr_init(struct zaud_mgr *m);
int  zaud_mgr_open(struct zaud_mgr *m, uint32_t app_id, enum zaud_role role,
                   uint16_t vol_q8);
int  zaud_mgr_close(struct zaud_mgr *m, int slot);
void zaud_mgr_set_comm_active(struct zaud_mgr *m, int active);
/* Effective Q8 gain after master vol, mute, and call auto-ducking. */
uint16_t zaud_mgr_effective_vol_q8(const struct zaud_mgr *m, int slot);
void zaud_mgr_update_peak(struct zaud_mgr *m, int slot, int16_t sample);

/* ---- 3. USB PnP Class Classifier (UVC / UAC / Printer) + UVC Header ---- */

enum zusb_pnp_class {
    ZUSB_PNP_UNKNOWN = 0,
    ZUSB_PNP_UVC_CONTROL,
    ZUSB_PNP_UVC_STREAM,
    ZUSB_PNP_UAC_CONTROL,
    ZUSB_PNP_UAC_STREAM,
    ZUSB_PNP_PRINTER
};

struct zuvc_hdr {
    uint8_t  hdr_len;
    uint8_t  fid;
    uint8_t  eof;
    uint8_t  err;
    uint8_t  has_pts;
    uint8_t  has_scr;
    uint16_t reserved;
    uint32_t pts;
};

enum zusb_pnp_class zusb_classify_pnp_iface(uint8_t cls, uint8_t sub, uint8_t proto);
int zuvc_parse_payload_hdr(const uint8_t *buf, uint32_t len, struct zuvc_hdr *out);

/* ---- 4. Smart Battery / AC Power / Lid-Close Policy ---- */

enum zlid_policy {
    ZLID_DO_NOTHING = 0,
    ZLID_DISPLAY_OFF,
    ZLID_SLEEP_S3
};

enum zpower_action {
    ZPWR_ACT_NORMAL = 0,
    ZPWR_ACT_BATTERY_SAVER,
    ZPWR_ACT_CRITICAL_S3,
    ZPWR_ACT_DISPLAY_OFF
};

struct zpower_status {
    uint8_t  soc_pct;          /* 0..100 */
    uint8_t  saver_on;
    uint8_t  action;           /* enum zpower_action */
    uint8_t  charge_cap_pct;   /* 60, 80, or 100 */
    uint32_t eta_minutes;      /* 0 when on AC or idle draw */
};

void zpower_eval(uint32_t rem_mah, uint32_t full_mah, uint32_t draw_ma,
                 int ac_online, int lid_closed, enum zlid_policy lid_pol,
                 uint8_t conservation_cap_pct, struct zpower_status *out);

/* ---- 5. Win 11 Snap Layouts & Per-Monitor DPI Scaling ---- */

enum zsnap_zone {
    ZSNAP_MAXIMIZE = 0,
    ZSNAP_LEFT_HALF,
    ZSNAP_RIGHT_HALF,
    ZSNAP_TOP_LEFT,
    ZSNAP_TOP_RIGHT,
    ZSNAP_BOTTOM_LEFT,
    ZSNAP_BOTTOM_RIGHT,
    ZSNAP_LEFT_THIRD,
    ZSNAP_CENTER_THIRD,
    ZSNAP_RIGHT_THIRD
};

struct zrect_i32 {
    int32_t x, y, w, h;
};

int zwin_compute_snap_rect(int32_t scr_w, int32_t scr_h, int32_t taskbar_h,
                           int32_t gap_px, enum zsnap_zone zone,
                           struct zrect_i32 *out);
int32_t zwin_scale_dpi(int32_t px_logical, uint16_t dpi_pct);

/* ---- 6. Driver Fault Minidump Ring & Restart Backoff ---- */

#define ZDRV_DUMP_CAP 8U
#define ZDRV_MAX_RESTARTS 5U

struct zdrv_fault_rec {
    uint16_t drv_id;
    uint16_t fault_code;
    uint32_t arg0;
    uint64_t uptime_ms;
};

struct zdrv_watchdog {
    struct zdrv_fault_rec ring[ZDRV_DUMP_CAP];
    uint8_t  head;
    uint8_t  count;
    uint8_t  restarts;
    uint8_t  disabled;
    uint32_t next_backoff_ms;
};

void zdrv_wd_init(struct zdrv_watchdog *wd);
/* Logs fault and returns restart delay in ms, or -1 if max restarts reached
 * (fail-closed disable to prevent crash loops). */
int zdrv_wd_record_fault(struct zdrv_watchdog *wd, uint16_t drv_id,
                         uint16_t fault_code, uint32_t arg0, uint64_t uptime_ms);

#endif /* ZEROOS_ZWIN_PARITY_CORE_H */
