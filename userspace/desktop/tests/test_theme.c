/* Design token + color math host tests. */
#include <string.h>
#include "test_harness.h"
#include <zeroos/desktop/theme.h>

void zd_test_theme_suite(void) {
    struct zd_theme light, dark;

    /* init + validation */
    ZD_CHECK_OK(zd_theme_init(&light, ZD_THEME_LIGHT));
    ZD_CHECK_OK(zd_theme_init(&dark, ZD_THEME_DARK));
    ZD_CHECK_ERR(zd_theme_init(0, ZD_THEME_LIGHT), 22);
    ZD_CHECK_ERR(zd_theme_init(&light, (enum zd_theme_scheme)9), 22);
    light = zd_theme_make(ZD_THEME_LIGHT);
    ZD_CHECK_EQ(light.scheme, ZD_THEME_LIGHT);

    /* approved palette is pinned (design/ui/README.md) */
    ZD_CHECK_EQ(light.accent, ZD_COLOR_ELECTRIC_BLUE);
    ZD_CHECK_EQ(light.accent_alt, ZD_COLOR_VIOLET);
    ZD_CHECK_EQ(light.success, ZD_COLOR_MINT);
    ZD_CHECK_EQ(light.error, ZD_COLOR_CORAL);
    ZD_CHECK_EQ(ZD_COLOR_ELECTRIC_BLUE, 0x3B82F6u);
    ZD_CHECK_EQ(ZD_COLOR_VIOLET, 0x8B5CF6u);

    /* surfaces: light is light, dark is dark */
    ZD_CHECK(light.text_primary != dark.text_primary);
    ZD_CHECK(ZD_XRGB_R(light.surface) > 200);
    ZD_CHECK(ZD_XRGB_R(dark.surface) < 60);

    /* geometry tokens from DESIGN_UI_UX.md */
    ZD_CHECK_EQ(light.radius_micro, 6);
    ZD_CHECK_EQ(light.radius_control, 10);
    ZD_CHECK_EQ(light.radius_card, 14);
    ZD_CHECK_EQ(light.radius_window, 18);
    ZD_CHECK_EQ(light.radius_hero, 24);
    ZD_CHECK_EQ(light.bar_height, 40);
    ZD_CHECK_EQ(light.space1, 4);
    ZD_CHECK_EQ(light.space6, 32);
    ZD_CHECK(light.capsule_h_idle < light.capsule_h_event);

    /* color math */
    ZD_CHECK_EQ(zd_color_blend(0x000000u, 0xFFFFFFu, 255), 0xFFFFFFu);
    ZD_CHECK_EQ(zd_color_blend(0x000000u, 0xFFFFFFu, 0), 0x000000u);
    ZD_CHECK_EQ(zd_color_blend(0xFFFFFFu, 0x000000u, 128), 0x7F7F7Fu);
    ZD_CHECK_EQ(zd_color_lerp(0x000000u, 0xFFFFFFu, 255), 0xFFFFFFu);
    ZD_CHECK_EQ(zd_color_lerp(0xFF0000u, 0x00FF00u, 0), 0xFF0000u);
    ZD_CHECK_EQ(zd_color_dim(0xFFFFFFu, 255), 0x000000u);
    ZD_CHECK_EQ(zd_color_dim(0x102030u, 0), 0x102030u);
}
