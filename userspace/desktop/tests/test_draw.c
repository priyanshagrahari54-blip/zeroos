/* Software raster toolkit host tests: pixel-level checks on small bitmaps. */
#include <string.h>
#include "test_harness.h"
#include <zeroos/desktop/draw.h>
#include <zeroos/desktop/paint.h>
#include <zeroos/desktop/theme.h>
#include <zeroos/desktop/font_atlas.h>

static uint32_t buf[64 * 64];

static struct zd_bitmap small_bm(void) {
    struct zd_bitmap bm;
    memset(buf, 0, sizeof(buf));
    bm.pixels = buf;
    bm.width = 64;
    bm.height = 64;
    bm.stride_px = 64;
    return bm;
}

static uint32_t at(struct zd_bitmap *bm, int32_t x, int32_t y) {
    return bm->pixels[(size_t)y * (size_t)bm->stride_px + (size_t)x];
}

static void test_wallpaper_styles_clip(void) {
    struct zd_bitmap bm = small_bm();
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    int32_t i;

    /* every animated style paints only inside the clip rect */
    for (i = 0; i < 5; ++i) {
        bm = small_bm();
        zd_wallpaper_paint_rect(&bm, &t, (uint32_t)i, 40, 7,
                                (struct zd_rect){ 16, 16, 32, 32 });
        ZD_CHECK_EQ(at(&bm, 0, 0), 0u);
        ZD_CHECK_EQ(at(&bm, 63, 63), 0u);
        ZD_CHECK(at(&bm, 20, 20) != 0u);
    }

    /* the full painter covers the whole bitmap */
    bm = small_bm();
    zd_wallpaper_paint(&bm, &t, 2, 10, 3);
    ZD_CHECK(at(&bm, 0, 0) != 0u);
    ZD_CHECK(at(&bm, 63, 63) != 0u);

    /* stateless bounded phase + style count */
    ZD_CHECK_EQ(zd_wallpaper_phase(0), 0u);
    ZD_CHECK_EQ(zd_wallpaper_phase(125000000ULL * 300u), 44u);
    ZD_CHECK_EQ(zd_wallpaper_styles(), 5u);
}

static void test_font_respects_active_clip(void) {
    static const uint8_t alpha[16] = {
        255, 255, 255, 255,
        255, 255, 255, 255,
        255, 255, 255, 255,
        255, 255, 255, 255
    };
    static const uint32_t cps[1] = { 'A' };
    static const struct zd_font_glyph glyphs[1] = {
        { 0, 4, 4, 4, 0, 0 }
    };
    static const struct zd_font_atlas atlas = {
        alpha, 4, 0, 1, cps, glyphs
    };
    struct zd_bitmap bm = small_bm();

    zd_draw_clear(&bm, 0x112233u);
    zd_draw_clip(&bm, (struct zd_rect){ 16, 16, 16, 16 });

    /* A wholly out-of-clip glyph must not touch the bitmap. */
    zd_font_draw(&bm, 0, 16, "A", 0xFFFFFFu, &atlas);
    for (int32_t y = 16; y < 20; ++y)
        for (int32_t x = 0; x < 4; ++x)
            ZD_CHECK_EQ(at(&bm, x, y), 0x112233u);

    /* An intersecting glyph may paint only its clipped-in columns. */
    zd_font_draw(&bm, 14, 16, "A", 0xFFFFFFu, &atlas);
    for (int32_t y = 16; y < 20; ++y) {
        ZD_CHECK_EQ(at(&bm, 14, y), 0x112233u);
        ZD_CHECK_EQ(at(&bm, 15, y), 0x112233u);
        ZD_CHECK_EQ(at(&bm, 16, y), 0xFFFFFFu);
        ZD_CHECK_EQ(at(&bm, 17, y), 0xFFFFFFu);
        ZD_CHECK_EQ(at(&bm, 18, y), 0x112233u);
    }
    zd_draw_clip_off();
}

void zd_test_draw_suite(void) {
    struct zd_bitmap bm = small_bm();
    struct zd_rect r;

    /* clear + pixel */
    zd_draw_clear(&bm, 0x112233u);
    ZD_CHECK_EQ(at(&bm, 0, 0), 0x112233u);
    ZD_CHECK_EQ(at(&bm, 63, 63), 0x112233u);
    zd_draw_pixel(&bm, 5, 7, 0xFF0000u);
    ZD_CHECK_EQ(at(&bm, 5, 7), 0xFF0000u);

    /* fill rect clips to bounds */
    zd_draw_fill_rect(&bm, (struct zd_rect){ -10, -10, 20, 20 }, 0x00FF00u);
    ZD_CHECK_EQ(at(&bm, 0, 0), 0x00FF00u);
    ZD_CHECK_EQ(at(&bm, 9, 9), 0x00FF00u);
    ZD_CHECK_EQ(at(&bm, 10, 10), 0x112233u);

    /* blend rect at 50% */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_blend_rect(&bm, (struct zd_rect){ 0, 0, 8, 8 }, 0xFFFFFFu, 128);
    ZD_CHECK_EQ(at(&bm, 4, 4), 0x808080u);

    /* rounded rect: center solid, far corner untouched */
    zd_draw_clear(&bm, 0x000000u);
    r = (struct zd_rect){ 10, 10, 20, 20 };
    zd_draw_fill_round_rect(&bm, r, 8, 0x3B82F6u);
    ZD_CHECK_EQ(at(&bm, 20, 20), 0x3B82F6u);
    ZD_CHECK_EQ(at(&bm, 10, 10), 0x000000u); /* rounded corner cut */
    ZD_CHECK_EQ(at(&bm, 29, 29), 0x000000u);

    /* pill: corners rounded with radius h/2 */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_fill_pill(&bm, (struct zd_rect){ 10, 24, 40, 16 }, 0x8B5CF6u);
    ZD_CHECK_EQ(at(&bm, 30, 32), 0x8B5CF6u);
    ZD_CHECK(at(&bm, 10, 24) == 0x000000u);

    /* gradient endpoints */
    zd_draw_clear(&bm, 0x000000u);
    r = (struct zd_rect){ 0, 0, 32, 8 };
    zd_draw_gradient_round_rect(&bm, r, 0, 0x000000u, 0xFFFFFFu, 0, 255);
    ZD_CHECK(at(&bm, 0, 4) < 0x101010u);
    ZD_CHECK(at(&bm, 31, 4) > 0xF0F0F0u);

    /* circle center + outside */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_fill_circle(&bm, 32, 32, 10, 0x10B981u);
    ZD_CHECK_EQ(at(&bm, 32, 32), 0x10B981u);
    ZD_CHECK_EQ(at(&bm, 32, 45), 0x000000u);

    /* ring has a hole */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_ring(&bm, 32, 32, 10, 3, 0xFFFFFFu);
    ZD_CHECK(at(&bm, 32, 32) == 0x000000u);
    ZD_CHECK_EQ(at(&bm, 32, 23), 0xFFFFFFu); /* solid band, off the AA edge */

    /* triangle fills between vertices */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_fill_triangle(&bm, 10, 50, 50, 50, 30, 10, 0xEF4444u);
    ZD_CHECK_EQ(at(&bm, 30, 40), 0xEF4444u);
    ZD_CHECK_EQ(at(&bm, 5, 5), 0x000000u);

    /* text: draws something and width scales */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_text(&bm, 2, 2, "Az09", 0xFFFFFFu, 1);
    ZD_CHECK(at(&bm, 2, 2) != 0x000000u || at(&bm, 3, 3) != 0x000000u ||
             at(&bm, 4, 4) != 0x000000u);
    ZD_CHECK_EQ(zd_draw_text_width("ZERO", 1), 28);
    ZD_CHECK_EQ(zd_draw_text_width("ZERO", 2), 56);
    ZD_CHECK_EQ(zd_draw_text_width("", 3), 0);

    /* icons and tiles cover their center */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_icon_tile(&bm, (struct zd_rect){ 8, 8, 32, 32 }, 0x3B82F6u,
                      ZD_ICON_HOME, 0xFFFFFFu);
    ZD_CHECK(at(&bm, 24, 24) != 0x000000u); /* tile painted at center */
    ZD_CHECK_EQ(at(&bm, 9, 9), 0x000000u);  /* squircle corner cut */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_icon(&bm, 32, 32, 20, ZD_ICON_HOME, 0xFFFFFFu);
    ZD_CHECK_EQ(at(&bm, 32, 32), 0xFFFFFFu);

    /* shadow darkens under a card without touching far pixels */
    zd_draw_clear(&bm, 0xFFFFFFu);
    zd_draw_soft_shadow(&bm, (struct zd_rect){ 20, 20, 20, 20 }, 8, 8, 200);
    ZD_CHECK(at(&bm, 21, 32) != 0xFFFFFFu);
    ZD_CHECK_EQ(at(&bm, 63, 0), 0xFFFFFFu);

    /* --- clip region (damage-driven strip painting) --- */

    /* only the clip window may change */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_clip(&bm, (struct zd_rect){ 8, 8, 4, 4 });
    zd_draw_fill_rect(&bm, (struct zd_rect){ 0, 0, 64, 64 }, 0xFFFFFFu);
    zd_draw_clip_off();
    for (int32_t y = 0; y < 64; ++y)
        for (int32_t x = 0; x < 64; ++x) {
            uint32_t want = (x >= 8 && x < 12 && y >= 8 && y < 12)
                                ? 0xFFFFFFu : 0x000000u;
            ZD_CHECK_EQ(at(&bm, x, y), want);
        }

    /* active bounds tracks the clip and its removal */
    {
        struct zd_rect b;
        zd_draw_clip(&bm, (struct zd_rect){ 4, 6, 10, 12 });
        b = zd_draw_active_bounds(&bm);
        ZD_CHECK_EQ(b.x, 4);
        ZD_CHECK_EQ(b.y, 6);
        ZD_CHECK_EQ(b.w, 10);
        ZD_CHECK_EQ(b.h, 12);
        zd_draw_clip_off();
        b = zd_draw_active_bounds(&bm);
        ZD_CHECK_EQ(b.w, 64);
        ZD_CHECK_EQ(b.h, 64);
    }

    /* gradient + glow respect the clip too (strip painting safety) */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_clip(&bm, (struct zd_rect){ 2, 2, 8, 8 });
    zd_draw_gradient_round_rect(&bm, (struct zd_rect){ 0, 0, 64, 64 },
                                4, 0xFF0000u, 0x0000FFu, 1, 255);
    zd_draw_radial_glow(&bm, 12, 12, 20, 0x00FF00u, 120);
    zd_draw_clip_off();
    ZD_CHECK_EQ(at(&bm, 0, 0), 0x000000u);
    ZD_CHECK_EQ(at(&bm, 63, 63), 0x000000u);
    ZD_CHECK_EQ(at(&bm, 12, 12), 0x000000u);
    ZD_CHECK(at(&bm, 5, 5) != 0x000000u);

    /* radius-0 rounded rect is a plain rect (fast path parity) */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_fill_round_rect(&bm, (struct zd_rect){ 10, 10, 12, 12 }, 0,
                            0x123456u);
    ZD_CHECK_EQ(at(&bm, 10, 10), 0x123456u);
    ZD_CHECK_EQ(at(&bm, 21, 21), 0x123456u);
    ZD_CHECK_EQ(at(&bm, 9, 10), 0x000000u);
    ZD_CHECK_EQ(at(&bm, 22, 21), 0x000000u);

    /* solid-core fast path: interior and edge midpoints solid */
    zd_draw_clear(&bm, 0x000000u);
    zd_draw_fill_round_rect(&bm, (struct zd_rect){ 8, 8, 24, 24 }, 6,
                            0x3B82F6u);
    ZD_CHECK_EQ(at(&bm, 20, 20), 0x3B82F6u);
    ZD_CHECK_EQ(at(&bm, 20, 9), 0x3B82F6u);
    ZD_CHECK_EQ(at(&bm, 8, 20), 0x3B82F6u);
    ZD_RUN(test_font_respects_active_clip);
    ZD_RUN(test_wallpaper_styles_clip);
}
