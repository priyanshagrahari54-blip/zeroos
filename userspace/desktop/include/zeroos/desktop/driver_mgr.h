/* ZEROOS Unified Driver Manager — Pro Customization & Optimization Surface.
 *
 * Single desktop control surface over kernel/zdrv_ctl_core.h where every
 * Lenovo G560 driver can be inspected, customized (nickname, color accent,
 * CPU core pin, IRQ coalescing, DMA ring depth, fan curve, thermal cap),
 * profile-switched (ECO/BALANCED/TURBO/MEDIA/GAMING), auto-healed, saved/
 * restored with checksum verification, and synced live to Control Center.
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
    uint8_t perf_score_pct;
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

/* One-click pro optimization profiles & detailed custom tuning. */
int zd_drv_mgr_apply_profile(struct zd_driver_mgr *mgr, enum zdrv_profile prof);
int zd_drv_mgr_customize(struct zd_driver_mgr *mgr, uint8_t id,
                         const struct zdrv_tuning *tuning);
int zd_drv_mgr_reset_driver(struct zd_driver_mgr *mgr, uint8_t id);
int zd_drv_mgr_report_error(struct zd_driver_mgr *mgr, uint8_t id, int transient);

/* Reboot-safe checksummed save/load of all user customizations. */
int zd_drv_mgr_save_blob(const struct zd_driver_mgr *mgr,
                         struct zdrv_profile_blob *out);
int zd_drv_mgr_load_blob(struct zd_driver_mgr *mgr,
                         const struct zdrv_profile_blob *in);

/* One-call Win11-style quick controls for major subsystems. */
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

/* Sync live driver health, active profile & controls into Control Center. */
int zd_drv_mgr_sync_control_center(const struct zd_driver_mgr *mgr,
                                   struct zd_control_center *cc);

#endif /* ZEROOS_DESKTOP_DRIVER_MGR_H */
