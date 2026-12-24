/* ZEROOS Unified Driver Manager Tests */
#include <zeroos/desktop/driver_mgr.h>
#include "test_harness.h"
#include <string.h>

void zd_test_driver_mgr_suite(void) {
    zd_test_current = "driver_mgr";
    printf(" suite: driver_mgr\n");

    struct zd_driver_mgr mgr;
    struct zd_control_center cc;
    zd_drv_mgr_init(&mgr);
    zd_cc_init(&cc);

    ZD_CHECK(mgr.table.count == ZDRV_ID_COUNT);
    ZD_CHECK(zd_drv_mgr_select(&mgr, ZDRV_WIFI_BCM4313) == 0);
    ZD_CHECK(zd_drv_mgr_set_filter(&mgr, 1, ZDRV_CLS_NETWORK) == 0);

    /* Wi-Fi boost config (honestly stays disconnected until fw ready) */
    ZD_CHECK(zd_drv_mgr_set_wifi_boost(&mgr, 6U, 1, 1, 1500U, 7U, 32U) == 0);
    ZD_CHECK(zd_drv_mgr_sync_control_center(&mgr, &cc) == 0);
    ZD_CHECK(cc.g560.wifi_connected == 0U);
    ZD_CHECK(cc.g560.wifi_ht40_active == 1U && cc.g560.wifi_cam_low_latency == 1U);

    /* Once fw verified + enabled, Wi-Fi link speed syncs live into CC */
    struct zdrv_control_op op = { ZDRV_WIFI_BCM4313, ZDRV_CMD_MARK_FW_READY, 0U, 0U, 1U };
    ZD_CHECK(zd_drv_mgr_exec(&mgr, &op) == 0);
    op.cmd = ZDRV_CMD_ENABLE;
    ZD_CHECK(zd_drv_mgr_exec(&mgr, &op) == 0);

    /* Audio, thermal, touchpad, media controls */
    ZD_CHECK(zd_drv_mgr_set_audio(&mgr, 80U, 0, "BT_BUDS") == 0);
    ZD_CHECK(zd_drv_mgr_set_thermal(&mgr, ZDRV_PWR_PERF_CAM, "PERF") == 0);
    ZD_CHECK(zd_drv_mgr_set_touchpad(&mgr, 1, 1, 1) == 0);
    ZD_CHECK(zd_drv_mgr_set_media_no_downscale(&mgr, 1) == 0);

    ZD_CHECK(zd_drv_mgr_sync_control_center(&mgr, &cc) == 0);
    ZD_CHECK(cc.g560.drivers_ok == 1U);
    ZD_CHECK(cc.g560.wifi_connected == 1U && cc.g560.wifi_link_mbps_x10 == 1500U);
    ZD_CHECK(cc.g560.audio_volume_pct == 80U);
    ZD_CHECK(strcmp(cc.g560.audio_route_label, "BT_BUDS") == 0);
    ZD_CHECK(strcmp(cc.g560.thermal_mode, "PERF") == 0);

    /* DRM remains fail-closed even via desktop manager */
    op = (struct zdrv_control_op){ ZDRV_DRM_ZCDM, ZDRV_CMD_ENABLE, 0U, 0U, 1U };
    ZD_CHECK(zd_drv_mgr_exec(&mgr, &op) == -2);
}
