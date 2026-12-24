/* ZEROOS Unified Driver Manager Pro Tests */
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

    /* One-click optimization profiles */
    ZD_CHECK(zd_drv_mgr_apply_profile(&mgr, ZDRV_PROF_ECO_BATTERY) == 0);
    uint8_t eco = mgr.perf_score_pct;
    ZD_CHECK(zd_drv_mgr_apply_profile(&mgr, ZDRV_PROF_GAMING_LOWLAT) == 0);
    ZD_CHECK(mgr.perf_score_pct > eco);

    /* Custom per-driver tuning & persistence blob round-trip */
    struct zdrv_tuning t = {
        .priority = ZDRV_PRIO_REALTIME, .pinned_core = 1U,
        .tx_power_pct = 100U, .fan_curve_pct = 95U, .thermal_limit_c = 86U,
        .auto_recover = 1U, .irq_coalesce_us = 0U, .dma_ring_depth = 256U,
        .poll_budget = 128U, .accent_rgb = 0x0000D4FFU, .custom_label = "Gaming LAN"
    };
    ZD_CHECK(zd_drv_mgr_customize(&mgr, ZDRV_LAN_RTL810XE, &t) == 0);
    struct zdrv_profile_blob blob;
    ZD_CHECK(zd_drv_mgr_save_blob(&mgr, &blob) == 0);

    struct zd_driver_mgr mgr2;
    zd_drv_mgr_init(&mgr2);
    ZD_CHECK(zd_drv_mgr_load_blob(&mgr2, &blob) == 0);
    ZD_CHECK(strcmp(zdrv_find_by_id_const(&mgr2.table, ZDRV_LAN_RTL810XE)->tuning.custom_label,
                    "Gaming LAN") == 0);

    /* Watchdog auto-recover */
    ZD_CHECK(zd_drv_mgr_report_error(&mgr, ZDRV_LAN_RTL810XE, 1) == 1);

    /* Wi-Fi boost + fw gate + audio/thermal/touchpad/media sync */
    ZD_CHECK(zd_drv_mgr_set_wifi_boost(&mgr, 6U, 1, 1, 1500U, 7U, 32U) == 0);
    struct zdrv_control_op op = { ZDRV_WIFI_BCM4313, ZDRV_CMD_MARK_FW_READY, 0U, 0U, 1U };
    ZD_CHECK(zd_drv_mgr_exec(&mgr, &op) == 0);
    op.cmd = ZDRV_CMD_ENABLE;
    ZD_CHECK(zd_drv_mgr_exec(&mgr, &op) == 0);
    ZD_CHECK(zd_drv_mgr_set_audio(&mgr, 80U, 0, "BT_BUDS") == 0);
    ZD_CHECK(zd_drv_mgr_set_touchpad(&mgr, 1, 1, 1) == 0);
    ZD_CHECK(zd_drv_mgr_set_media_no_downscale(&mgr, 1) == 0);

    ZD_CHECK(zd_drv_mgr_sync_control_center(&mgr, &cc) == 0);
    ZD_CHECK(cc.g560.drivers_ok == 1U);
    ZD_CHECK(strcmp(cc.g560.perf_mode, "GAMING") == 0);
    ZD_CHECK(cc.g560.wifi_connected == 1U && cc.g560.wifi_link_mbps_x10 == 1500U);
    ZD_CHECK(cc.g560.audio_volume_pct == 80U);
    ZD_CHECK(strcmp(cc.g560.audio_route_label, "BT_BUDS") == 0);

    /* Reset single driver back to defaults safely */
    ZD_CHECK(zd_drv_mgr_reset_driver(&mgr, ZDRV_LAN_RTL810XE) == 0);
    ZD_CHECK(zdrv_find_by_id_const(&mgr.table, ZDRV_LAN_RTL810XE)->tuning.dma_ring_depth == 128U);
}
