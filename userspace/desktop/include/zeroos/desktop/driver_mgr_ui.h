/* ZEROOS Driver Manager Pro — Native Desktop UI Renderer (Option 1 Layout).
 *
 * Implements the approved dark glassmorphic slate-charcoal Fluent layout
 * with cyan/emerald accents for 1366x768 (exact Lenovo G560 panel):
 *  - Top bar: 5 one-click profile pills, live Perf Score ring, Save/Reset
 *  - Left sidebar: All + 10 hardware category filters
 *  - Main panel: Verified G560 driver cards, status badges, health bars,
 *    and expanded per-driver tuning sliders for the selected driver
 *  - Right inspector: Broadcom BCM4313 802.11n gauge, HT20/HT40, CAM toggle,
 *    and Channel 1/6/11 selector
 *
 * Zero heap allocation, freestanding C11, Q8 fixed-point via draw.h.
 */
#ifndef ZEROOS_DESKTOP_DRIVER_MGR_UI_H
#define ZEROOS_DESKTOP_DRIVER_MGR_UI_H

#include <stdint.h>
#include <zeroos/desktop/compositor.h>
#include <zeroos/desktop/driver_mgr.h>

enum zd_drv_ui_action {
    ZD_DRV_UI_ACT_NONE = 0,
    ZD_DRV_UI_ACT_PROFILE,
    ZD_DRV_UI_ACT_CATEGORY,
    ZD_DRV_UI_ACT_SELECT_DRIVER,
    ZD_DRV_UI_ACT_SAVE_BLOB,
    ZD_DRV_UI_ACT_RESET_DEFAULTS,
    ZD_DRV_UI_ACT_WIFI_HT20,
    ZD_DRV_UI_ACT_WIFI_HT40,
    ZD_DRV_UI_ACT_WIFI_CAM_TOGGLE,
    ZD_DRV_UI_ACT_WIFI_CHANNEL,
    ZD_DRV_UI_ACT_APPLY_OK,
    ZD_DRV_UI_ACT_DISP_PRESET,
    ZD_DRV_UI_ACT_SPATIAL_MODE,
    ZD_DRV_UI_ACT_SUBPX_TOGGLE,
    ZD_DRV_UI_ACT_NITS_TOGGLE,
    ZD_DRV_UI_ACT_HZ_TOGGLE
};

struct zd_drv_ui_state {
    uint8_t wifi_channel;     /* 1, 6, or 11 */
    uint8_t wifi_ht40;        /* 0 = HT20, 1 = HT40 */
    uint8_t wifi_cam;         /* 0/1 low-latency CAM */
    int8_t wifi_rssi_dbm;     /* e.g. -48 */
    uint8_t disp_preset;      /* enum ilk_display_preset (0..4) */
    uint8_t spatial_mode;     /* enum zspatial_mode (0..4) */
    uint8_t subpx_sharp_on;   /* 0/1 ZeroSubpixel-Sharp */
    uint8_t nits_boost_on;    /* 0/1 ZeroBoost-Nits */
    uint8_t target_hz;        /* 60 safe or 70 opt-in reduced-blanking */
    uint8_t reserved[3];
    uint32_t pixels_painted;  /* diagnostic counter */
    uint32_t render_count;
};

void zd_drv_ui_init(struct zd_drv_ui_state *ui);

/* Render the full Option 1 Driver Manager Pro UI into any XRGB8888 bitmap. */
int zd_drv_ui_render(struct zd_bitmap *bm, const struct zd_driver_mgr *mgr,
                     struct zd_drv_ui_state *ui);

/* Handle a mouse click at (x, y) and apply the corresponding control action. */
enum zd_drv_ui_action zd_drv_ui_click(struct zd_driver_mgr *mgr,
                                      struct zd_drv_ui_state *ui,
                                      int32_t x, int32_t y,
                                      int32_t view_w, int32_t view_h);

#endif /* ZEROOS_DESKTOP_DRIVER_MGR_UI_H */
