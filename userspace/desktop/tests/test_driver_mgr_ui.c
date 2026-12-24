/* ZEROOS Driver Manager Pro UI Tests (1366x768 Option 1 Layout) */
#include <zeroos/desktop/driver_mgr_ui.h>
#include "test_harness.h"

/* Static framebuffer so tests stay zero-heap and fast. */
static uint32_t g_ui_fb[640U * 480U];

void zd_test_driver_mgr_ui_suite(void) {
    zd_test_current = "driver_mgr_ui";
    printf(" suite: driver_mgr_ui\n");

    struct zd_driver_mgr mgr;
    struct zd_drv_ui_state ui;
    zd_drv_mgr_init(&mgr);
    zd_drv_ui_init(&ui);

    struct zd_bitmap bm = {
        .pixels = g_ui_fb,
        .width = 640,
        .height = 480,
        .stride_px = 640
    };

    /* Render full Option 1 layout cleanly with zero faults */
    ZD_CHECK(zd_drv_ui_render(&bm, &mgr, &ui) == 0);
    ZD_CHECK(ui.render_count == 1U);
    ZD_CHECK(ui.pixels_painted == 640U * 480U);
    ZD_CHECK(g_ui_fb[0] != 0U); /* backdrop painted */

    /* Click TURBO profile pill (index 2) */
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, 96 + 2 * 116 + 20, 68, 1366, 768) == ZD_DRV_UI_ACT_PROFILE);
    ZD_CHECK(mgr.table.active_profile == ZDRV_PROF_TURBO_PERF);

    /* Click sidebar Network category (index 3) */
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, 40, 116 + 14 + 3 * 42 + 10, 1366, 768) == ZD_DRV_UI_ACT_CATEGORY);
    ZD_CHECK(mgr.filter_active == 1U && mgr.filter_class == ZDRV_CLS_NETWORK);

    /* Click right inspector Wi-Fi HT20 pill & Channel 11 */
    int32_t ins_x = 1366 - 278 - 12;
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, ins_x + 40, 116 + 310, 1366, 768) == ZD_DRV_UI_ACT_WIFI_HT20);
    ZD_CHECK(ui.wifi_ht40 == 0U && mgr.wifi_link_mbps_x10 == 722U);
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, ins_x + 18 + 2 * 84 + 20, 116 + 434, 1366, 768) == ZD_DRV_UI_ACT_WIFI_CHANNEL);
    ZD_CHECK(ui.wifi_channel == 11U);

    /* Display LUT / ZeroSpatial 3D / Sharp / Nits+ / Hz inspector toggles */
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, ins_x + 40, 116 + 540, 1366, 768) == ZD_DRV_UI_ACT_DISP_PRESET);
    ZD_CHECK(ui.disp_preset == 2U);
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, ins_x + 160, 116 + 540, 1366, 768) == ZD_DRV_UI_ACT_SPATIAL_MODE);
    ZD_CHECK(ui.spatial_mode == 3U);
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, ins_x + 200, 116 + 576, 1366, 768) == ZD_DRV_UI_ACT_HZ_TOGGLE);
    ZD_CHECK(ui.target_hz == 75U);
    ZD_CHECK(zd_drv_ui_click(&mgr, &ui, ins_x + 200, 116 + 576, 1366, 768) == ZD_DRV_UI_ACT_HZ_TOGGLE);
    ZD_CHECK(ui.target_hz == 90U);

    /* Verify every dedicated Multi-Tab Inspector view renders cleanly */
    static const uint8_t tabs[5] = {
        ZDRV_CLS_DISPLAY, ZDRV_CLS_AUDIO, ZDRV_CLS_STORAGE,
        ZDRV_CLS_THERMAL, ZDRV_CLS_MEDIA
    };
    for (int t = 0; t < 5; ++t) {
        ZD_CHECK(zd_drv_mgr_set_filter(&mgr, 1, tabs[t]) == 0);
        ZD_CHECK(zd_drv_ui_render(&bm, &mgr, &ui) == 0);
    }
}
