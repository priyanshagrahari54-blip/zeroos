/* ZEROOS Unified Driver Manager (Windows 11 Device Manager + Control Panel).
 *
 * Single desktop control surface over kernel/zdrv_ctl_core.h where every
 * Lenovo G560 hardware driver can be inspected, filtered by category,
 * enabled/disabled/reset, tuned (Wi-Fi speed boost, audio route/volume,
 * thermal/fan, touchpad gestures, ZeroDecode-HD no-downscale), and synced
 * straight into Control Center.
 * Zero heap allocation, freestanding C11, fully host-testable.
 */
#ifndef ZEROOS_DESKTOP_DRIVER_MGR_H
#define ZEROOS_DESKTOP_DRIVER_MGR_H

#include <stdint.h>
#include <zeroos/desktop/control_center.h>
#include "zdrv_ctl_core.h"

struct zd_driver_mgr {
    struct zdrv_table table;
    uint8_t selected_id;
    uint8_t filter_active;
    uint8_t filter_class;
    uint8_t reserved;
    uint16_t wifi_link_mbps_x10;
    uint8_t wifi_mcs_index;
    uint8_t wifi_ampdu_frames;
    char audio_route_label[16];
    char thermal_mode_label[16];
};

void zd_drv_mgr_init(struct zd_driver_mgr *mgr);
int zd_drv_mgr_select(struct zd_driver_mgr *mgr, uint8_t id);
int zd_drv_mgr_set_filter(struct zd_driver_mgr *mgr, int enable, uint8_t cls);
int zd_drv_mgr_exec(struct zd_driver_mgr *mgr, const struct zdrv_control_op *op);

/* One-call Win11-style quick controls for every major subsystem. */
int zd_drv_mgr_set_wifi_boost(struct zd_driver_mgr *mgr, uint8_t channel,
                              int ht40, int cam_active, uint16_t link_mbps_x10,
                              uint8_t mcs_index, uint8_t ampdu_frames);
int zd_drv_mgr_set_audio(struct zd_driver_mgr *mgr, uint8_t volume_pct,
                         int muted, const char *route_label);
int zd_drv_mgr_set_thermal(struct zd_driver_mgr *mgr, enum zdrv_power_mode mode,
                           const char *label);
int zd_drv_mgr_set_touchpad(struct zd_driver_mgr *mgr, int tap,
                            int scroll_2f, int palm_reject);
int zd_drv_mgr_set_media_no_downscale(struct zd_driver_mgr *mgr, int enable);

/* Sync live driver health & controls into Control Center dashboard. */
int zd_drv_mgr_sync_control_center(const struct zd_driver_mgr *mgr,
                                   struct zd_control_center *cc);

#endif /* ZEROOS_DESKTOP_DRIVER_MGR_H */
