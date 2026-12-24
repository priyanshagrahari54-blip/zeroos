/* ZEROOS Control Center & G560 Dashboard Tests (Section 23) */
#include <zeroos/desktop/control_center.h>
#include "test_harness.h"
#include <string.h>

void zd_test_control_center_suite(void) {
    zd_test_current = "control_center";
    printf(" suite: control_center\n");

    struct zd_control_center cc;
    zd_cc_init(&cc);

    /* Initial state */
    ZD_CHECK(cc.active_section == ZD_CC_SEC_PERFORMANCE);
    ZD_CHECK(cc.brightness_pct == 70);
    ZD_CHECK(cc.master_volume_pct == 50);

    /* Verify G560 Dashboard metrics */
    ZD_CHECK(cc.g560.ram_total_mb == 2048);
    ZD_CHECK(cc.g560.ram_used_mb <= 200); /* Low-memory target */
    ZD_CHECK(strcmp(cc.g560.display_resolution, "1366x768") == 0);
    ZD_CHECK(cc.g560.video_accel_available == 1);
    ZD_CHECK(cc.g560.drivers_ok == 1);

    /* Section switching */
    ZD_CHECK(zd_cc_select_section(&cc, ZD_CC_SEC_BATTERY) == 0);
    ZD_CHECK(cc.active_section == ZD_CC_SEC_BATTERY);
    ZD_CHECK(zd_cc_select_section(&cc, ZD_CC_SEC_FIREWALL) == 0);
    ZD_CHECK(cc.active_section == ZD_CC_SEC_FIREWALL);
    ZD_CHECK(cc.stats.section_switches == 2);

    /* Quick controls adjustment */
    ZD_CHECK(zd_cc_set_brightness(&cc, 85) == 0);
    ZD_CHECK(cc.brightness_pct == 85);

    ZD_CHECK(zd_cc_set_night_mode(&cc, 1) == 0);
    ZD_CHECK(cc.night_mode_enabled == 1);

    ZD_CHECK(zd_cc_set_volume(&cc, 75) == 0);
    ZD_CHECK(cc.master_volume_pct == 75);
    ZD_CHECK(cc.g560.audio_volume_pct == 75);

    /* Event-driven refresh */
    ZD_CHECK(zd_cc_refresh_g560(&cc) == 0);
    ZD_CHECK(cc.stats.telemetry_refreshes == 1);

    /* Win11 Quick-Settings Bluetooth earbuds & ZeroDecode-HD telemetry sync */
    ZD_CHECK(zd_cc_sync_bt_earbuds(&cc, 1, "Zero Buds Pro", 94U, 91U, 100U, 0, "BT_BUDS") == 0);
    ZD_CHECK(cc.g560.bluetooth_connected == 1U);
    ZD_CHECK(strcmp(cc.g560.bt_device_name, "Zero Buds Pro") == 0);
    ZD_CHECK(cc.g560.bt_left_pct == 94U && cc.g560.bt_right_pct == 91U && cc.g560.bt_case_pct == 100U);
    ZD_CHECK(strcmp(cc.g560.audio_route_label, "BT_BUDS") == 0);

    ZD_CHECK(zd_cc_sync_zdecode_hd(&cc, "BOX_4K", 1366U, 768U, 30U) == 0);
    ZD_CHECK(strcmp(cc.g560.zdecode_mode_label, "BOX_4K") == 0);
    ZD_CHECK(cc.g560.zdecode_out_w == 1366U && cc.g560.zdecode_out_h == 768U);
    ZD_CHECK(cc.g560.zdecode_fps == 30U);

    /* Wi-Fi 802.11n live speed telemetry sync */
    ZD_CHECK(zd_cc_sync_wifi_speed(&cc, 1, 722U, 7U, 32U, 0, 1) == 0);
    ZD_CHECK(cc.g560.wifi_connected == 1U && cc.g560.wifi_link_mbps_x10 == 722U);
    ZD_CHECK(cc.g560.wifi_mcs_index == 7U && cc.g560.wifi_ampdu_frames == 32U);
    ZD_CHECK(cc.g560.wifi_cam_low_latency == 1U);
}
