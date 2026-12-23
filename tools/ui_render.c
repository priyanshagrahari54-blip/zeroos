/* ui_render — paints ZEROOS shell screens with the real theme/draw/paint
 * stack and writes PPM frames (converted to PNG by tools/ppm2png.py).
 *
 * This is the designer+developer bridge: every pixel comes from the same
 * code the Ring-3 shell will use, so the approved mockups (design/ui) are
 * expressed as implementation, not pictures.  Host tool: libc allowed.
 *
 * Usage: ui_render <out-dir>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <zeroos/desktop/paint.h>
#include <zeroos/desktop/font_atlas.h>

#ifndef ZD_MIN
#define ZD_MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#define W 1280
#define H 720

static struct zd_bitmap make_bm(int w, int h) {
    struct zd_bitmap bm;
    bm.pixels = calloc((size_t)w * h, sizeof(uint32_t));
    bm.width = w;
    bm.height = h;
    bm.stride_px = w;
    if (!bm.pixels) {
        fprintf(stderr, "ui_render: out of memory\n");
        exit(1);
    }
    return bm;
}

static void write_ppm(const char *path, struct zd_bitmap *bm) {
    FILE *f = fopen(path, "wb");
    int x, y;
    if (!f) {
        fprintf(stderr, "ui_render: cannot write %s\n", path);
        exit(1);
    }
    fprintf(f, "P6\n%d %d\n255\n", bm->width, bm->height);
    for (y = 0; y < bm->height; ++y) {
        for (x = 0; x < bm->width; ++x) {
            uint32_t p = bm->pixels[(size_t)y * bm->stride_px + x];
            unsigned char rgb[3] = {
                (unsigned char)ZD_XRGB_R(p),
                (unsigned char)ZD_XRGB_G(p),
                (unsigned char)ZD_XRGB_B(p)
            };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static const struct zd_font_atlas *atlas_for(int scale) {
    switch (scale) {
    case 2:  return &zd_font_bold16;
    case 3:
    case 4:  return &zd_font_bold28;
    default: return &zd_font_reg11;
    }
}

static void textf(struct zd_bitmap *bm, int32_t x, int32_t y, uint32_t color,
                  int scale, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    zd_font_draw(bm, x, y, buf, color, atlas_for(scale));
}

/* zd_draw_text signature-compatible shim over the AA font atlas. */
static void dtext(struct zd_bitmap *bm, int32_t x, int32_t y, const char *s,
                  uint32_t color, int scale) {
    zd_font_draw(bm, x, y, s, color, atlas_for(scale));
}

/* ------------------------------------------------------------- widgets */

static void waveform(struct zd_bitmap *bm, int32_t x, int32_t y,
                     int32_t w, int32_t h, uint32_t color) {
    int32_t i;
    for (i = 0; i < w / 5; ++i) {
        int32_t bh = 4 + ((i * 7 + i * i) % (h - 4));
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ x + i * 5, y + (h - bh) / 2, 3, bh }, 1, color);
    }
}


/* ---- rich lighting kit (photo-grade depth) ---- */
static void bloom(struct zd_bitmap *bm, int32_t x, int32_t y, int32_t r,
                  uint32_t color, uint8_t alpha) {
    zd_draw_blend_circle(bm, x, y, r, color, (uint8_t)(alpha / 3));
    zd_draw_blend_circle(bm, x, y, r * 2 / 3, color, (uint8_t)(alpha / 2));
    zd_draw_blend_circle(bm, x, y, r / 2, color, alpha);
}

static void card_glow(struct zd_bitmap *bm, struct zd_rect r, int32_t rad,
                      uint32_t color) {
    zd_draw_blend_round_rect(bm, (struct zd_rect){ r.x - 10, r.y + 12,
        r.w + 20, r.h }, rad + 10, color, 22);
    zd_draw_blend_round_rect(bm, (struct zd_rect){ r.x - 5, r.y + 7,
        r.w + 10, r.h }, rad + 5, color, 34);
    zd_draw_soft_shadow(bm, r, rad, 7, 42);
}

static void glass_deep(struct zd_bitmap *bm, struct zd_rect r, int32_t rad,
                       uint32_t base, int light) {
    zd_draw_gradient_round_rect(bm, r, rad,
        zd_color_lerp(base, 0xFFFFFF, light ? 22 : 10),
        zd_color_lerp(base, 0x000000, light ? 4 : 30), 0, 216);
    zd_draw_stroke_round_rect(bm, r, rad, 1,
        zd_color_lerp(base, 0xFFFFFF, light ? 55 : 22));
    zd_draw_fill_round_rect(bm, (struct zd_rect){ r.x + rad / 2, r.y + 1,
        r.w - rad, 2 }, 1, zd_color_lerp(base, 0xFFFFFF, light ? 75 : 30));
    /* bottom inner depth line */
    zd_draw_fill_round_rect(bm, (struct zd_rect){ r.x + rad / 2,
        r.y + r.h - 3, r.w - rad, 2 }, 1,
        zd_color_lerp(base, 0x000000, light ? 30 : 10));
}

static void grad3(struct zd_bitmap *bm, struct zd_rect r, int32_t rad,
                  uint32_t a, uint32_t b, uint32_t c) {
    zd_draw_gradient_round_rect(bm, r, rad, a, b, 1, 255);
    zd_draw_gradient_round_rect(bm, r, rad, c, b, 1, 88);
}

static void cursor_arrow(struct zd_bitmap *bm, int32_t x, int32_t y,
                         uint32_t glow) {
    zd_draw_blend_circle(bm, x + 8, y + 10, 13, glow, 55);
    zd_draw_fill_triangle(bm, x, y, x, y + 25, x + 18, y + 18,
                          ZD_COLOR_WHITE);
    zd_draw_fill_triangle(bm, x + 3, y + 5, x + 3, y + 19, x + 13, y + 15,
                          ZD_XRGB(0x0F, 0x17, 0x2A));
}

static void ux_tooltip(struct zd_bitmap *bm, int32_t x, int32_t y,
                       const char *label) {
    int32_t w = (int32_t)(16 + strlen(label) * 7);
    struct zd_rect r = { x - w / 2, y - 34, w, 26 };
    zd_draw_soft_shadow(bm, r, 8, 3, 60);
    zd_draw_fill_round_rect(bm, r, 9, ZD_XRGB(0x0F, 0x17, 0x2A));
    dtext(bm, r.x + 8, r.y + 7, label, ZD_COLOR_WHITE, 1);
    zd_draw_fill_triangle(bm, x - 5, y - 10, x + 5, y - 10, x, y - 2,
                          ZD_XRGB(0x0F, 0x17, 0x2A));
}

static void ux_focus_ring(struct zd_bitmap *bm, struct zd_rect r,
                          uint32_t color) {
    zd_draw_stroke_round_rect(bm, (struct zd_rect){ r.x - 3, r.y - 3,
        r.w + 6, r.h + 6 }, 15, 1, zd_color_blend(color, 0xFFFFFF, 0x90));
    zd_draw_stroke_round_rect(bm, r, 12, 2, color);
}

static void ux_scrollbar(struct zd_bitmap *bm, int32_t x, int32_t y,
                         int32_t h, uint32_t color) {
    zd_draw_fill_round_rect(bm, (struct zd_rect){ x, y, 4, h }, 2,
        zd_color_blend(color, 0xFFFFFF, 170));
    zd_draw_fill_round_rect(bm, (struct zd_rect){ x, y + h / 5, 4, h / 3 },
        2, color);
}

static void ux_touch(struct zd_bitmap *bm, int32_t x, int32_t y,
                     uint32_t color) {
    zd_draw_blend_circle(bm, x, y, 27, color, 36);
    zd_draw_blend_circle(bm, x, y, 15, color, 72);
    zd_draw_fill_circle(bm, x, y, 6, ZD_COLOR_WHITE);
}

static void screen_desktop(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 12);
    bloom(&bm, 180, 140, 240, ZD_COLOR_VIOLET, 70);
    bloom(&bm, 1100, 180, 220, ZD_COLOR_SKY, 65);
    bloom(&bm, 640, 640, 260, ZD_COLOR_CORAL, 45);
    bloom(&bm, 1020, 520, 200, ZD_XRGB(0xFB, 0xBF, 0x73), 40);

    /* top hero band with editorial title + Dynamic Capsule */
    {
        struct zd_rect band = { 24, 18, W - 48, 150 };
        card_glow(&bm, band, 20, ZD_COLOR_VIOLET);
        glass_deep(&bm, band, 20, ZD_XRGB(0x79, 0xB8, 0xFF), 0);
        grad3(&bm, band, 20, ZD_XRGB(0x8B, 0x5C, 0xF6),
              ZD_XRGB(0x3B, 0x82, 0xF6), ZD_XRGB(0xF4, 0x72, 0xB6));
        zd_draw_blend_round_rect(&bm, band, 20, ZD_COLOR_WHITE, 26);
        dtext(&bm, band.x + 22, band.y + 14, "ZEROOS", ZD_COLOR_WHITE, 2);
        dtext(&bm, W / 2 - 127, band.y + 85, "Aurora Skies",
              ZD_XRGB(0x2A, 0x1E, 0x66), 4);
        dtext(&bm, W / 2 - 130, band.y + 82, "Aurora Skies",
              ZD_COLOR_WHITE, 4);
        {
            struct zd_rect cap = { W / 2 - 120, band.y + 12, 240, 40 };
            zd_draw_soft_shadow(&bm, cap, 20, 4, 80);
            zd_draw_fill_round_rect(&bm, cap, 20, ZD_XRGB(0x0B, 0x0F, 0x1A));
            waveform(&bm, cap.x + 16, cap.y + 10, 56, 20, ZD_COLOR_SKY);
            dtext(&bm, cap.x + 84, cap.y + 14, "Aurora Skies",
                  ZD_COLOR_WHITE, 1);
        }
        zd_draw_blend_circle(&bm, band.x + band.w - 54, band.y + 48, 20,
                             ZD_COLOR_SKY, 130);
        zd_draw_fill_circle(&bm, band.x + band.w - 54, band.y + 48, 10,
                            ZD_COLOR_WHITE);
        zd_draw_blend_circle(&bm, band.x + band.w - 26, band.y + 88, 7,
                             ZD_COLOR_VIOLET, 130);
    }

    /* weather widget */
    {
        struct zd_rect r = { 24, 184, 252, 168 };
        zd_paint_glass(&bm, r, &t, t.radius_card);
        dtext(&bm, r.x + 18, r.y + 14, "San Francisco", t.text_secondary, 1);
        textf(&bm, r.x + 18, r.y + 42, t.text_primary, 4, "18\u00b0");
        dtext(&bm, r.x + 18, r.y + 122, "Partly cloudy", t.text_primary, 1);
        zd_paint_sun_cloud(&bm, r.x + 186, r.y + 88, 72);
    }

    /* calendar widget */
    {
        struct zd_rect r = { 24, 364, 252, 252 };
        zd_paint_glass(&bm, r, &t, t.radius_card);
        dtext(&bm, r.x + 18, r.y + 14, "April 2025", t.text_primary, 2);
        dtext(&bm, r.x + 18, r.y + 48,
              "M   T   W   T   F   S   S", t.text_muted, 1);
        for (i = 0; i < 30; ++i) {
            int32_t col = (i + 1) % 7, row = (i + 1) / 7;
            int32_t cx = r.x + 28 + col * 32, cy = r.y + 82 + row * 34;
            if (i + 1 == 24) {
                zd_draw_blend_circle(&bm, cx, cy - 5, 15,
                                     ZD_COLOR_MINT, 90);
                zd_draw_ring(&bm, cx, cy - 5, 13, 3, ZD_COLOR_MINT);
            }
            {
                char d4[4];
                if (i + 1 < 10) {
                    d4[0] = (char)('0' + i + 1);
                    d4[1] = 0;
                } else {
                    d4[0] = (char)('0' + (i + 1) / 10);
                    d4[1] = (char)('0' + (i + 1) % 10);
                    d4[2] = 0;
                }
                dtext(&bm, cx - (i + 1 < 10 ? 4 : 8), cy - 10, d4,
                      i + 1 == 24 ? t.accent : t.text_secondary, 1);
            }
        }
    }

    /* music window */
    {
        struct zd_rect win = { 292, 184, 560, 436 };
        zd_paint_window(&bm, win, &t, "Music", ZD_ICON_MUSIC,
                        ZD_COLOR_CORAL);
        zd_draw_gradient_round_rect(&bm,
            (struct zd_rect){ win.x + 20, win.y + 64, 110, 110 },
            t.radius_card, ZD_COLOR_SKY, ZD_COLOR_CORAL, 1, 255);
        dtext(&bm, win.x + 152, win.y + 72, "Aurora Skies", t.text_primary, 2);
        dtext(&bm, win.x + 152, win.y + 102,
              "Nova Lune - Silk Horizon", t.text_secondary, 1);
        zd_paint_hero_waves(&bm,
            (struct zd_rect){ win.x + 20, win.y + 188, win.w - 40, 58 },
            ZD_COLOR_VIOLET, ZD_COLOR_SKY, ZD_COLOR_CORAL);
        /* progress */
        dtext(&bm, win.x + 20, win.y + 256, "1:42", t.text_secondary, 1);
        zd_paint_slider(&bm,
            (struct zd_rect){ win.x + 62, win.y + 258, 330, 10 },
            &t, 122, ZD_COLOR_VIOLET);
        dtext(&bm, win.x + 408, win.y + 256, "3:58", t.text_secondary, 1);
        zd_draw_fill_triangle(&bm, win.x + 462, win.y + 252,
            win.x + 462, win.y + 268, win.x + 476, win.y + 260,
            t.text_primary);
        zd_draw_fill_triangle(&bm, win.x + 492, win.y + 252,
            win.x + 492, win.y + 268, win.x + 506, win.y + 260,
            t.text_primary);
        /* playlist */
        {
            static const char *names[4] = {
                "01  Aurora Skies", "02  Glass Tide",
                "03  Velvet Orbit", "04  Neon Drift"
            };
            static const char *times[4] = {
                "3:58", "4:12", "3:27", "5:03"
            };
            static const uint32_t tc[4] = {
                ZD_COLOR_SKY, ZD_COLOR_VIOLET, ZD_COLOR_CORAL,
                ZD_COLOR_MINT
            };
            for (i = 0; i < 4; ++i) {
                int32_t ry = win.y + 284 + i * 34;
                if (i == 0)
                    zd_draw_fill_round_rect(&bm,
                        (struct zd_rect){ win.x + 10, ry, win.w - 20, 32 },
                        8, zd_color_lerp(t.accent, t.surface, 86));
                zd_draw_gradient_round_rect(&bm,
                    (struct zd_rect){ win.x + 20, ry + 5, 26, 22 }, 6,
                    tc[i], zd_color_lerp(tc[i], 0xFFFFFF, 60), 1, 255);
                dtext(&bm, win.x + 58, ry + 10, names[i],
                      i == 0 ? t.accent : t.text_primary, 1);
                dtext(&bm, win.x + win.w - 58, ry + 10, times[i],
                      t.text_secondary, 1);
            }
        }
    }

    /* files window: 3D folders grid */
    {
        struct zd_rect win = { 868, 184, 388, 252 };
        static const char *labels[6] = {
            "Projects", "Design", "Music", "Photos", "Documents", "Downloads"
        };
        static const uint32_t fc[6] = {
            ZD_COLOR_MINT, ZD_COLOR_SKY, ZD_COLOR_VIOLET,
            ZD_COLOR_CORAL, ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_ELECTRIC_BLUE
        };
        zd_paint_window(&bm, win, &t, "Files", ZD_ICON_FOLDER,
                        ZD_COLOR_ELECTRIC_BLUE);
        for (i = 0; i < 6; ++i) {
            int32_t fx = win.x + 26 + (i % 3) * 118;
            int32_t fy = win.y + 62 + (i / 3) * 96;
            zd_draw_folder3d(&bm,
                (struct zd_rect){ fx, fy, 78, 58 }, fc[i]);
            dtext(&bm, fx - 2, fy + 66, labels[i], t.text_secondary, 1);
        }
    }

    /* notes glass */
    {
        struct zd_rect r = { 868, 452, 388, 168 };
        zd_paint_glass(&bm, r, &t, t.radius_card);
        dtext(&bm, r.x + 18, r.y + 16, "Notes", t.text_muted, 1);
    }

    /* dock */
    {
        struct zd_rect dock = { 240, 636, 800, 68 };
        zd_draw_soft_shadow(&bm, dock, 24, 8, 60);
        zd_draw_blend_round_rect(&bm, dock, 22, ZD_COLOR_WHITE, 225);
        zd_draw_stroke_round_rect(&bm, dock, 22, 1, t.hairline);
        for (i = 0; i < 8; ++i) {
            static const enum zd_brand_icon br[8] = {
                ZD_BRAND_SPOTIFY, ZD_BRAND_DISCORD, ZD_BRAND_CHROME,
                ZD_BRAND_FIGMA, ZD_BRAND_SLACK, ZD_BRAND_TELEGRAM,
                ZD_BRAND_YOUTUBE, ZD_BRAND_GITHUB
            };
            static const uint32_t dbg[8] = {
                0xFF1DB954, 0xFF5865F2, ZD_COLOR_WHITE, ZD_COLOR_VIOLET,
                ZD_XRGB(0x4A, 0x15, 0x4B), 0xFF2AABEE, ZD_COLOR_CORAL,
                ZD_XRGB(0x24, 0x29, 0x2E)
            };
            zd_paint_app_tile_brand(&bm,
                (struct zd_rect){ dock.x + 12 + i * 48, dock.y + 10, 40, 40 },
                dbg[i], dbg[i], br[i],
                i == 2 ? 0xFF4285F4 : ZD_COLOR_WHITE);
        }
        zd_paint_search_pill(&bm,
            (struct zd_rect){ dock.x + 408, dock.y + 14, 176, 40 }, &t,
            "Search anything...");
        zd_paint_chip(&bm,
            (struct zd_rect){ dock.x + 594, dock.y + 18, 68, 32 }, &t,
            "Wi-Fi", 1);
        zd_paint_chip(&bm,
            (struct zd_rect){ dock.x + 670, dock.y + 18, 52, 32 }, &t,
            "87%", 1);
        dtext(&bm, dock.x + 734, dock.y + 24, "10:24", t.text_primary, 2);
    }

    /* glow orb accent */
    zd_draw_blend_circle(&bm, 300, 588, 14, ZD_COLOR_VIOLET, 130);
    zd_draw_fill_circle(&bm, 300, 588, 7, ZD_COLOR_WHITE);

    /* UX: dock hover + tooltip + cursor */
    ux_tooltip(&bm, 276, 622, "Spotify");
    cursor_arrow(&bm, 292, 646, t.accent);

    snprintf(path, sizeof(path), "%s/01-desktop-hero.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_control_center(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    struct zd_rect panel = { 788, 18, 472, 684 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 41);
    bloom(&bm, 240, 200, 280, ZD_COLOR_VIOLET, 80);
    bloom(&bm, 620, 520, 240, ZD_COLOR_SKY, 60);
    bloom(&bm, 300, 620, 200, ZD_COLOR_CORAL, 50);
    card_glow(&bm, panel, 24, ZD_COLOR_VIOLET);
    glass_deep(&bm, panel, 24, ZD_COLOR_WHITE, 1);

    /* now playing dark card */
    {
        struct zd_rect np = { panel.x + 18, panel.y + 18, panel.w - 36, 132 };
        card_glow(&bm, np, 18, ZD_COLOR_VIOLET);
        zd_draw_gradient_round_rect(&bm, np, 18, ZD_XRGB(0x1A, 0x22, 0x38),
            ZD_XRGB(0x0D, 0x12, 0x20), 0, 255);
        zd_draw_gradient_round_rect(&bm,
            (struct zd_rect){ np.x + 14, np.y + 14, 104, 104 }, 14,
            ZD_XRGB(0x3B, 0x2E, 0x78), ZD_XRGB(0x1E, 0x29, 0x3B), 1, 255);
        zd_icon_draw(&bm, np.x + 66, np.y + 52, 18, ZD_ICON_SPARKLE,
                     ZD_COLOR_WHITE);
        zd_icon_draw(&bm, np.x + 52, np.y + 78, 12, ZD_ICON_SPARKLE,
                     ZD_COLOR_WHITE);
        dtext(&bm, np.x + 134, np.y + 16, "Ethereal Drift", ZD_COLOR_WHITE, 2);
        dtext(&bm, np.x + 134, np.y + 42, "Solaris", t.text_muted, 1);
        waveform(&bm, np.x + 134, np.y + 62, 170, 26, ZD_COLOR_CORAL);
        waveform(&bm, np.x + 220, np.y + 62, 96, 26, ZD_COLOR_VIOLET);
        dtext(&bm, np.x + 330, np.y + 62, "1:24 / 3:58", t.text_muted, 1);
        zd_icon_draw(&bm, np.x + 28, np.y + 108, 14, ZD_ICON_CHART,
                     ZD_COLOR_WHITE);
        zd_draw_fill_circle(&bm, np.x + 62, np.y + 106, 16,
                            zd_color_lerp(t.accent, 0xFFFFFF, 60));
        zd_draw_fill_round_rect(&bm,
            (struct zd_rect){ np.x + 56, np.y + 100, 4, 12 }, 1,
            ZD_XRGB(0x14, 0x1B, 0x2E));
        zd_draw_fill_round_rect(&bm,
            (struct zd_rect){ np.x + 64, np.y + 100, 4, 12 }, 1,
            ZD_XRGB(0x14, 0x1B, 0x2E));
        zd_draw_fill_triangle(&bm, np.x + 92, np.y + 98, np.x + 92,
            np.y + 114, np.x + 106, np.y + 106, ZD_COLOR_WHITE);
        dtext(&bm, np.x + np.w - 34, np.y + 16, "...", t.text_muted, 1);
    }

    /* toggle tiles 2x3 */
    {
        static const char *labels[6] = {
            "Wi-Fi", "Bluetooth", "Do Not Disturb",
            "Night Light", "Focus", "Airplane Mode"
        };
        static const uint32_t cols[6] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_SKY, ZD_COLOR_VIOLET,
            ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL, ZD_COLOR_SKY
        };
        static const enum zd_draw_icon ico[6] = {
            ZD_ICON_WIFI, ZD_ICON_SPARKLE, ZD_ICON_LOCK,
            ZD_ICON_CLOUD_SUN, ZD_ICON_CHECK, ZD_ICON_DOWNLOAD
        };
        for (i = 0; i < 6; ++i) {
            int32_t tx = panel.x + 18 + (i % 2) * 222;
            int32_t ty = panel.y + 164 + (i / 2) * 78;
            zd_draw_fill_round_rect(&bm,
                (struct zd_rect){ tx, ty, 212, 68 }, 16,
                zd_color_lerp(cols[i], 0xFFFFFF, 84));
            zd_paint_app_tile_icon(&bm,
                (struct zd_rect){ tx + 12, ty + 16, 36, 36 },
                cols[i], zd_color_lerp(cols[i], 0xFFFFFF, 62), ico[i]);
            dtext(&bm, tx + 60, ty + 26, labels[i], t.text_primary, 1);
            zd_paint_toggle(&bm, tx + 152, ty + 24, &t,
                            (i == 0 || i == 1 || i == 2 || i == 4),
                            cols[i]);
        }
    }

    /* brightness / volume sliders */
    {
        int32_t sy = panel.y + 398;
        zd_icon_draw(&bm, panel.x + 34, sy + 10, 15, ZD_ICON_CLOUD_SUN,
                     t.text_primary);
        dtext(&bm, panel.x + 56, sy + 5, "Brightness", t.text_primary, 1);
        zd_paint_slider(&bm,
            (struct zd_rect){ panel.x + 170, sy + 6, 190, 10 }, &t, 195,
            ZD_COLOR_ELECTRIC_BLUE);
        dtext(&bm, panel.x + 384, sy + 5, "76%", t.text_secondary, 1);
        sy += 44;
        zd_icon_draw(&bm, panel.x + 34, sy + 10, 15, ZD_ICON_MUSIC,
                     t.text_primary);
        dtext(&bm, panel.x + 56, sy + 5, "Volume", t.text_primary, 1);
        zd_paint_slider(&bm,
            (struct zd_rect){ panel.x + 170, sy + 6, 190, 10 }, &t, 164,
            ZD_COLOR_VIOLET);
        dtext(&bm, panel.x + 384, sy + 5, "64%", t.text_secondary, 1);
    }

    /* battery + performance */
    {
        struct zd_rect b = { panel.x + 18, panel.y + 490, panel.w - 36, 84 };
        zd_draw_fill_round_rect(&bm, b, 16, zd_color_lerp(t.surface,
            ZD_COLOR_WHITE, 60));
        zd_draw_stroke_round_rect(&bm, b, 16, 1, t.hairline);
        zd_paint_ring(&bm, b.x + 48, b.y + 42, 28, 9, 209,
                      ZD_COLOR_MINT, ZD_COLOR_WHITE);
        dtext(&bm, b.x + 28, b.y + 36, "82%", t.text_primary, 1);
        dtext(&bm, b.x + 108, b.y + 10, "Performance", t.text_primary, 1);
        dtext(&bm, b.x + 108, b.y + 32, "CPU 18%   RAM 32%",
              t.text_secondary, 1);
        zd_paint_sparkline(&bm, (struct zd_rect){ b.x + 108, b.y + 52,
            170, 22 }, ZD_COLOR_VIOLET, 27);
    }

    /* notifications */
    {
        int32_t ny = panel.y + 568;
        dtext(&bm, panel.x + 18, ny, "Notifications", t.text_primary, 1);
        dtext(&bm, panel.x + 118, ny, "3", t.text_muted, 1);
        dtext(&bm, panel.x + panel.w - 92, ny, "Clear all", t.accent, 1);
        {
            static const char *apps[2] = { "Messages", "Calendar" };
            static const char *bodies[2] = {
                "New message from Maya: Are we still on for 4?",
                "Design review starts in 5 minutes."
            };
            static const char *acts[2] = {
                "View message", "Join meeting"
            };
            static const uint32_t ac[2] = {
                ZD_COLOR_CORAL, ZD_COLOR_ELECTRIC_BLUE
            };
            for (i = 0; i < 2; ++i) {
                int32_t ry = ny + 18 + i * 33;
                zd_draw_fill_round_rect(&bm,
                    (struct zd_rect){ panel.x + 18, ry, panel.w - 36, 30 },
                    10, ZD_COLOR_WHITE);
                zd_paint_app_tile_icon(&bm,
                    (struct zd_rect){ panel.x + 24, ry + 5, 24, 24 },
                    ac[i], ZD_COLOR_WHITE,
                    i == 0 ? ZD_ICON_ENVELOPE : ZD_ICON_CALENDAR);
                dtext(&bm, panel.x + 56, ry + 1, apps[i], t.text_primary, 1);
                dtext(&bm, panel.x + 56, ry + 15, bodies[i],
                      t.text_muted, 1);
                zd_paint_pill_button(&bm,
                    (struct zd_rect){ panel.x + panel.w - 126, ry + 3,
                        104, 24 }, &t, acts[i], 0);
            }
        }
    }

    /* all settings */
    zd_paint_pill_button(&bm,
        (struct zd_rect){ panel.x + 18, panel.y + 652, panel.w - 36, 32 },
        &t, "All Settings", 1);

    /* UX: hover ring + cursor */
    zd_draw_stroke_round_rect(&bm,
        (struct zd_rect){ panel.x + 18, panel.y + 164, 212, 68 }, 16, 2,
        zd_color_blend(t.accent, 0xFFFFFF, 0x60));
    cursor_arrow(&bm, panel.x + 172, panel.y + 196, t.accent);

    snprintf(path, sizeof(path), "%s/04-control-center.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_lock(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    char path[512];
    int i;

    /* full-bleed silk waves */
    zd_paint_wallpaper(&bm, &t, 21);
    bloom(&bm, 240, 180, 300, ZD_COLOR_VIOLET, 90);
    bloom(&bm, 1060, 260, 280, ZD_COLOR_SKY, 85);
    bloom(&bm, 420, 560, 260, ZD_COLOR_CORAL, 60);
    bloom(&bm, 950, 620, 240, ZD_XRGB(0xFB, 0xBF, 0x73), 55);
    zd_paint_hero_waves(&bm, (struct zd_rect){ 0, 0, W, H },
        ZD_COLOR_VIOLET, ZD_COLOR_SKY, ZD_COLOR_CORAL);

    /* top-right status */
    {
        int32_t sx = W - 220;
        zd_icon_draw(&bm, sx, 30, 13, ZD_ICON_WIFI, ZD_COLOR_WHITE);
        zd_icon_draw(&bm, sx + 30, 30, 13, ZD_ICON_BATTERY, ZD_COLOR_WHITE);
        dtext(&bm, sx + 52, 24, "87%", ZD_COLOR_WHITE, 1);
        dtext(&bm, sx + 100, 22, "10:24", ZD_COLOR_WHITE, 2);
    }

    /* date + giant clock */
    bloom(&bm, W / 2, 130, 190, ZD_COLOR_WHITE, 40);
    dtext(&bm, W / 2 - 110, 52, "Thursday, April 24", ZD_COLOR_WHITE, 2);
    {
        const char *clock = "10:24";
        int32_t cw = (int32_t)(strlen(clock) * 44) / 2;
        zd_font_draw(&bm, W / 2 - cw, 84, clock, ZD_COLOR_WHITE,
                     &zd_font_digits72);
    }

    /* weather pill */
    {
        struct zd_rect pill = { W / 2 - 172, 232, 344, 56 };
        zd_draw_soft_shadow(&bm, pill, 20, 5, 60);
        zd_draw_blend_round_rect(&bm, pill, 22, ZD_COLOR_WHITE, 70);
        zd_paint_sun_cloud(&bm, pill.x + 52, pill.y + 28, 44);
        dtext(&bm, pill.x + 108, pill.y + 21,
              "2\u00b0C  \u00b7  Partly Cloudy", ZD_COLOR_WHITE, 2);
    }

    /* notification cards */
    {
        static const char *apps[2] = { "Calendar", "Messages" };
        static const char *bodies[2] = {
            "Team Sync starts in 10 minutes",
            "Maya: Are we still on for 4?"
        };
        static const char *times[2] = { "now", "2m ago" };
        static const uint32_t ic[2] = {
            ZD_COLOR_CORAL, ZD_COLOR_MINT
        };
        for (i = 0; i < 2; ++i) {
            struct zd_rect c = { W / 2 - 316, 318 + i * 88, 632, 74 };
            zd_draw_soft_shadow(&bm, c, 18, 6, 55);
            zd_draw_blend_round_rect(&bm, c, 20, ZD_COLOR_WHITE, 62);
            zd_paint_app_tile_icon(&bm,
                (struct zd_rect){ c.x + 16, c.y + 13, 46, 46 },
                ic[i], ZD_COLOR_WHITE,
                i == 0 ? ZD_ICON_CALENDAR : ZD_ICON_ENVELOPE);
            dtext(&bm, c.x + 78, c.y + 18, apps[i], ZD_COLOR_WHITE, 2);
            dtext(&bm, c.x + 208, c.y + 21, bodies[i], ZD_COLOR_WHITE, 1);
            dtext(&bm, c.x + c.w - 88, c.y + 21, times[i], ZD_COLOR_WHITE, 1);
        }
    }

    /* Dynamic Capsule: Focus */
    {
        struct zd_rect cap = { W / 2 - 150, 566, 300, 56 };
        bloom(&bm, W / 2, 594, 120, ZD_COLOR_VIOLET, 90);
        zd_draw_soft_shadow(&bm, cap, 26, 6, 80);
        zd_draw_fill_round_rect(&bm, cap, 28, ZD_XRGB(0x0B, 0x0F, 0x1A));
        waveform(&bm, cap.x + 22, cap.y + 14, 76, 28, ZD_COLOR_SKY);
        waveform(&bm, cap.x + 66, cap.y + 14, 40, 28, ZD_COLOR_CORAL);
        dtext(&bm, cap.x + 122, cap.y + 18, "Focus  \u00b7  24:12",
              ZD_COLOR_WHITE, 2);
    }

    /* swipe hint */
    zd_draw_fill_triangle(&bm, W / 2 - 14, 646, W / 2 + 14, 646, W / 2, 632,
                          ZD_COLOR_WHITE);
    dtext(&bm, W / 2 - 78, 656, "Swipe up to unlock", ZD_COLOR_WHITE, 1);

    /* user chip */
    {
        struct zd_rect u = { W / 2 - 130, 672, 260, 40 };
        zd_draw_blend_round_rect(&bm, u, 20, ZD_COLOR_WHITE, 55);
        zd_draw_fill_circle(&bm, u.x + 24, u.y + 20, 15, ZD_COLOR_WHITE);
        dtext(&bm, u.x + 14, u.y + 13, "AE", t.accent, 1);
        dtext(&bm, u.x + 50, u.y + 13, "Alex Ender  \u00b7  Sign In",
              ZD_COLOR_WHITE, 1);
    }

    snprintf(path, sizeof(path), "%s/07-lock-screen.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_launcher(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    struct zd_rect panel = { 150, 36, 980, 648 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 202);
    bloom(&bm, 220, 160, 260, ZD_COLOR_ELECTRIC_BLUE, 80);
    bloom(&bm, 1060, 520, 260, ZD_COLOR_VIOLET, 80);
    bloom(&bm, 640, 360, 300, ZD_COLOR_SKY, 40);
    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 0, 0, W, H }, 0,
                             ZD_XRGB(0x02, 0x06, 0x17), 92);
    card_glow(&bm, panel, 26, ZD_COLOR_ELECTRIC_BLUE);
    glass_deep(&bm, panel, 24, ZD_XRGB(0x10, 0x17, 0x2B), 0);
    zd_draw_stroke_round_rect(&bm, panel, 24, 1, ZD_XRGB(0x33, 0x41, 0x60));

    /* search with neon glow ring */
    {
        struct zd_rect q = { panel.x + 40, panel.y + 30, panel.w - 80, 54 };
        zd_draw_stroke_round_rect(&bm, (struct zd_rect){ q.x - 7, q.y - 7,
            q.w + 14, q.h + 14 }, 33, 4,
            zd_color_blend(0x60A5FA, 0x22D3EE, 130));
        zd_draw_stroke_round_rect(&bm, q, 27, 2, ZD_XRGB(0x60, 0xA5, 0xFA));
        ux_focus_ring(&bm, (struct zd_rect){ q.x + 2, q.y + 2, q.w - 4,
            q.h - 4 }, ZD_COLOR_ELECTRIC_BLUE);
        zd_icon_draw(&bm, q.x + 30, q.y + 27, 18, ZD_ICON_SEARCH,
                     ZD_XRGB(0x93, 0xC5, 0xFD));
        dtext(&bm, q.x + 58, q.y + 20, "Search apps, files, web...",
              ZD_XRGB(0x93, 0xC5, 0xFD), 1);
    }

    /* filter chips with icons */
    {
        static const char *labels[6] = {
            "All", "Apps", "Files", "Web", "AI", "Settings"
        };
        static const uint32_t cols[6] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET, ZD_COLOR_MINT,
            ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL, ZD_COLOR_SKY
        };
        for (i = 0; i < 6; ++i) {
            struct zd_rect c = { panel.x + 40 + i * 152, panel.y + 106,
                                 142, 38 };
            if (i == 0)
                zd_draw_fill_round_rect(&bm, c, 19, cols[i]);
            else {
                zd_draw_fill_round_rect(&bm, c, 19,
                    zd_color_lerp(cols[i], 0x0B1120, 80));
                zd_draw_stroke_round_rect(&bm, c, 19, 1,
                    zd_color_lerp(cols[i], 0xFFFFFF, 40));
            }
            zd_icon_draw(&bm, c.x + 26, c.y + 19, 13,
                i == 0 ? ZD_ICON_HOME : i == 1 ? ZD_ICON_CHIP :
                i == 2 ? ZD_ICON_FOLDER : i == 3 ? ZD_ICON_SEARCH :
                i == 4 ? ZD_ICON_SPARKLE : ZD_ICON_GEAR,
                i == 0 ? ZD_COLOR_WHITE :
                zd_color_lerp(cols[i], 0xFFFFFF, 70));
            dtext(&bm, c.x + 48, c.y + 13, labels[i],
                  i == 0 ? ZD_COLOR_WHITE :
                  zd_color_lerp(cols[i], 0xFFFFFF, 70), 1);
        }
    }

    /* app grid 3x6 */
    {
        static const char *labels[18] = {
            "Chrome", "Spotify", "Discord", "Figma", "Slack", "Drive",
            "YouTube", "Telegram", "GitHub", "Terminal", "Mail", "Calendar",
            "Photos", "Settings", "Notion", "VS Code", "Creative Cloud",
            "Cursor"
        };
        for (i = 0; i < 18; ++i) {
            int32_t tx = panel.x + 52 + (i % 6) * 152;
            int32_t ty = panel.y + 156 + (i / 6) * 122;
            struct zd_rect tile = { tx, ty, 72, 72 };
            int hover = (i == 9);
            if (hover) {
                zd_draw_blend_circle(&bm, tx + 36, ty + 36, 52,
                                     ZD_COLOR_ELECTRIC_BLUE, 90);
                tile.x -= 3;
                tile.y -= 3;
                tile.w = 78;
                tile.h = 78;
            }
            switch (i) {
            case 0: zd_paint_app_tile_brand(&bm, tile, ZD_COLOR_WHITE, ZD_COLOR_WHITE, ZD_BRAND_CHROME, 0xFF4285F4); break;
            case 1: zd_paint_app_tile_brand(&bm, tile, 0xFF1DB954, 0xFF1DB954, ZD_BRAND_SPOTIFY, ZD_COLOR_WHITE); break;
            case 2: zd_paint_app_tile_brand(&bm, tile, 0xFF5865F2, 0xFF5865F2, ZD_BRAND_DISCORD, ZD_COLOR_WHITE); break;
            case 3: zd_paint_app_tile_brand(&bm, tile,
                        ZD_XRGB(0x1E, 0x1E, 0x1E), ZD_XRGB(0x1E, 0x1E, 0x1E),
                        ZD_BRAND_FIGMA, ZD_COLOR_WHITE); break;
            case 4: zd_paint_app_tile_brand(&bm, tile,
                        ZD_XRGB(0x4A, 0x15, 0x4B), ZD_XRGB(0x4A, 0x15, 0x4B),
                        ZD_BRAND_SLACK, ZD_COLOR_WHITE); break;
            case 5: zd_paint_app_tile_brand(&bm, tile, ZD_COLOR_WHITE, ZD_COLOR_WHITE, ZD_BRAND_GOOGLE_DRIVE, ZD_COLOR_MINT); break;
            case 6: zd_paint_app_tile_brand(&bm, tile, ZD_COLOR_CORAL, ZD_COLOR_CORAL, ZD_BRAND_YOUTUBE, ZD_COLOR_WHITE);
                    break;
            case 7: zd_paint_app_tile_brand(&bm, tile, 0xFF2AABEE, 0xFF2AABEE, ZD_BRAND_TELEGRAM, ZD_COLOR_WHITE);
                    break;
            case 8: zd_paint_app_tile_brand(&bm, tile,
                        ZD_XRGB(0x24, 0x29, 0x2E), ZD_XRGB(0x24, 0x29, 0x2E),
                        ZD_BRAND_GITHUB, ZD_COLOR_WHITE); break;
            case 9: zd_paint_app_tile_icon(&bm, tile,
                        ZD_XRGB(0x11, 0x18, 0x27),
                        ZD_XRGB(0x37, 0x41, 0x51), ZD_ICON_TERMINAL); break;
            case 10: zd_paint_app_tile_icon(&bm, tile,
                        ZD_COLOR_ELECTRIC_BLUE,
                        zd_color_lerp(ZD_COLOR_ELECTRIC_BLUE, 0xFFFFFF, 55),
                        ZD_ICON_ENVELOPE); break;
            case 11: zd_paint_app_tile_icon(&bm, tile,
                        ZD_COLOR_SKY,
                        zd_color_lerp(ZD_COLOR_SKY, 0xFFFFFF, 55),
                        ZD_ICON_CALENDAR); break;
            case 12: zd_paint_app_tile_icon(&bm, tile,
                        ZD_COLOR_CORAL,
                        zd_color_lerp(ZD_COLOR_CORAL, 0xFFFFFF, 55),
                        ZD_ICON_IMAGE); break;
            case 13: zd_paint_app_tile_icon(&bm, tile,
                        ZD_XRGB(0x64, 0x74, 0x8B),
                        ZD_XRGB(0x94, 0xA3, 0xB8), ZD_ICON_GEAR); break;
            case 14: zd_paint_app_tile_icon(&bm, tile,
                        ZD_XRGB(0x1E, 0x29, 0x3B), ZD_COLOR_WHITE,
                        ZD_ICON_CHART); break;
            case 15: zd_paint_app_tile_icon(&bm, tile,
                        ZD_COLOR_ELECTRIC_BLUE,
                        zd_color_lerp(ZD_COLOR_ELECTRIC_BLUE, 0xFFFFFF, 55),
                        ZD_ICON_CHIP); break;
            default: zd_paint_app_tile_icon(&bm, tile,
                        ZD_COLOR_VIOLET,
                        zd_color_lerp(ZD_COLOR_VIOLET, 0xFFFFFF, 55),
                        ZD_ICON_SPARKLE); break;
            }
            if (hover) {
                zd_draw_stroke_round_rect(&bm, tile, 22, 2,
                    ZD_COLOR_ELECTRIC_BLUE);
                ux_tooltip(&bm, tx + 36, ty - 12, "Open Terminal");
            }
            {
                int32_t lw = (int32_t)(strlen(labels[i]) * 7) / 2;
                dtext(&bm, tx + 36 - lw, ty + 84, labels[i],
                      hover ? ZD_COLOR_WHITE : t.text_secondary, 1);
            }
        }
    }

    /* suggestion cards with accent stripes */
    {
        static const char *titles[3] = {
            "Continue: Project Aurora", "Recent: Design sync",
            "Suggested: Focus mode"
        };
        static const char *subs[3] = {
            "You were working on this yesterday",
            "Last opened 2 hours ago",
            "Boost your productivity"
        };
        static const uint32_t st[3] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET, ZD_COLOR_MINT
        };
        for (i = 0; i < 3; ++i) {
            struct zd_rect c = { panel.x + 40 + i * 304, panel.y + 524,
                                 292, 78 };
            zd_draw_fill_round_rect(&bm, c, 14, ZD_XRGB(0x17, 0x20, 0x36));
            zd_draw_stroke_round_rect(&bm, c, 14, 1, ZD_XRGB(0x33, 0x41, 0x60));
            zd_draw_fill_round_rect(&bm,
                (struct zd_rect){ c.x, c.y + 10, 5, 58 }, 2, st[i]);
            zd_paint_app_tile_icon(&bm,
                (struct zd_rect){ c.x + 18, c.y + 17, 40, 40 },
                zd_color_lerp(st[i], 0x0B1120, 55),
                zd_color_lerp(st[i], 0xFFFFFF, 70),
                i == 0 ? ZD_ICON_FOLDER : i == 1 ? ZD_ICON_CHART :
                ZD_ICON_SPARKLE);
            dtext(&bm, c.x + 70, c.y + 18, titles[i], ZD_COLOR_WHITE, 1);
            dtext(&bm, c.x + 70, c.y + 42, subs[i], t.text_muted, 1);
            zd_icon_draw(&bm, c.x + c.w - 22, c.y + 39, 12,
                         ZD_ICON_PLAY, t.text_muted);
        }
    }

    /* status strip */
    {
        int32_t sy = panel.y + 602;
        zd_draw_fill_circle(&bm, panel.x + 52, sy + 8, 8, t.accent);
        zd_draw_fill_circle(&bm, panel.x + 52, sy + 8, 3, ZD_COLOR_WHITE);
        dtext(&bm, panel.x + 70, sy + 2, "ZEROOS   12 apps", 
              t.text_secondary, 1);
        zd_draw_fill_circle(&bm, panel.x + 224, sy + 7, 4, ZD_COLOR_MINT);
        dtext(&bm, panel.x + 236, sy + 2, "Ready", t.text_muted, 1);
        dtext(&bm, panel.x + panel.w - 92, sy + 2, "10:24 AM",
              t.text_secondary, 1);
    }

    /* UX: cursor on hovered tile */
    cursor_arrow(&bm, panel.x + 52 + 3 * 152 + 62,
                 panel.y + 156 + 122 + 62, t.accent);

    snprintf(path, sizeof(path), "%s/02-launcher-search.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_theme_studio(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 303);
    bloom(&bm, 240, 200, 260, ZD_COLOR_SKY, 70);
    bloom(&bm, 1040, 480, 260, ZD_COLOR_VIOLET, 75);
    bloom(&bm, 640, 680, 220, ZD_COLOR_CORAL, 45);
    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 0, 0, W, H }, 0,
                             ZD_XRGB(0x04, 0x0A, 0x14), 110);

    /* floating prism shards + orbs (custom art) */
    {
        zd_draw_fill_triangle(&bm, 1180, 60, 1240, 90, 1195, 130,
            zd_color_lerp(t.accent, 0xFFFFFF, 30));
        zd_draw_fill_triangle(&bm, 60, 520, 110, 560, 70, 610,
            zd_color_lerp(t.accent_alt, 0xFFFFFF, 25));
        zd_draw_fill_triangle(&bm, 620, 20, 660, 36, 630, 66,
            ZD_COLOR_SKY);
        zd_draw_blend_circle(&bm, 60, 300, 16, ZD_COLOR_SKY, 110);
        zd_draw_blend_circle(&bm, 1230, 380, 12, ZD_COLOR_VIOLET, 110);
        zd_draw_blend_circle(&bm, 320, 680, 10, ZD_COLOR_CORAL, 110);
    }

    /* breadcrumb + prism gem */
    {
        zd_draw_fill_triangle(&bm, 42, 26, 62, 38, 42, 52, t.accent);
        zd_draw_fill_triangle(&bm, 62, 38, 42, 52, 62, 64, t.accent_alt);
        dtext(&bm, 78, 34, "Personalization / Theme Studio",
              t.text_secondary, 1);
    }

    /* live preview slab */
    {
        struct zd_rect pv = { 40, 84, 620, 576 };
        zd_draw_soft_shadow(&bm, pv, 24, 10, 90);
        zd_draw_blend_round_rect(&bm, pv, 22,
            zd_color_lerp(t.surface_glass, 0x000000, 30), 210);
        zd_draw_stroke_round_rect(&bm, pv, 22, 1, ZD_XRGB(0x33, 0x41, 0x60));
        dtext(&bm, pv.x + 24, pv.y + 20, "Live Preview", ZD_COLOR_WHITE, 2);
        zd_icon_draw(&bm, pv.x + pv.w - 34, pv.y + 32, 15, ZD_ICON_CHART,
                     t.text_muted);
        /* mini desktop */
        {
            struct zd_rect mini = { pv.x + 40, pv.y + 76, pv.w - 80, 380 };
            zd_draw_soft_shadow(&bm, mini, 18, 6, 80);
            zd_draw_fill_round_rect(&bm, mini, 18, ZD_XRGB(0x0B, 0x12, 0x20));
            zd_paint_hero_waves(&bm, mini, ZD_COLOR_SKY, ZD_COLOR_VIOLET,
                                ZD_COLOR_CORAL);
            /* mini notes window */
            {
                struct zd_rect nw = { mini.x + 150, mini.y + 70, 220, 150 };
                zd_draw_blend_round_rect(&bm, nw, 12,
                    ZD_COLOR_WHITE, 60);
                zd_draw_stroke_round_rect(&bm, nw, 12, 1,
                    ZD_COLOR_WHITE);
                zd_draw_fill_circle(&bm, nw.x + 14, nw.y + 12, 4,
                                    ZD_COLOR_CORAL);
                zd_draw_fill_circle(&bm, nw.x + 28, nw.y + 12, 4,
                                    ZD_XRGB(0xFB, 0xBF, 0x73));
                zd_draw_fill_circle(&bm, nw.x + 42, nw.y + 12, 4,
                                    ZD_COLOR_MINT);
                dtext(&bm, nw.x + 58, nw.y + 7, "Notes", ZD_COLOR_WHITE, 1);
                for (i = 0; i < 5; ++i)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ nw.x + 16,
                        nw.y + 36 + i * 20, (i % 2 ? 150 : 188), 8 }, 4,
                        zd_color_lerp(ZD_COLOR_WHITE, 0x000000, 45));
            }
            /* mini dock */
            {
                struct zd_rect md = { mini.x + 140, mini.y + 300, 240, 52 };
                zd_draw_blend_round_rect(&bm, md, 18, ZD_COLOR_WHITE, 70);
                for (i = 0; i < 5; ++i)
                    zd_paint_app_tile_icon(&bm, (struct zd_rect){ md.x + 14 +
                        i * 46, md.y + 8, 36, 36 },
                        i == 1 ? ZD_COLOR_ELECTRIC_BLUE :
                        i == 2 ? ZD_COLOR_MINT : i == 3 ? ZD_COLOR_VIOLET :
                        i == 4 ? ZD_COLOR_CORAL : ZD_COLOR_SKY,
                        ZD_COLOR_WHITE,
                        i == 0 ? ZD_ICON_FOLDER : i == 1 ? ZD_ICON_HOME :
                        i == 2 ? ZD_ICON_ENVELOPE : i == 3 ? ZD_ICON_GEAR :
                        ZD_ICON_MUSIC);
            }
        }
        /* live chip */
        {
            struct zd_rect chip = { pv.x + pv.w - 272, pv.y + pv.h - 52,
                                    244, 32 };
            zd_draw_fill_round_rect(&bm, chip, 16, ZD_XRGB(0x0D, 0x13, 0x22));
            zd_draw_fill_circle(&bm, chip.x + 18, chip.y + 16, 5,
                                ZD_COLOR_MINT);
            dtext(&bm, chip.x + 32, chip.y + 10,
                  "Updating in real time - 24fps", t.text_secondary, 1);
        }
    }

    /* prism studio panel */
    {
        struct zd_rect sp = { 700, 60, 540, 620 };
        zd_draw_soft_shadow(&bm, sp, 24, 10, 100);
        zd_draw_blend_round_rect(&bm, sp, 22, ZD_XRGB(0x11, 0x18, 0x2C), 232);
        zd_draw_stroke_round_rect(&bm, sp, 22, 1, ZD_XRGB(0x33, 0x41, 0x60));
        zd_draw_fill_triangle(&bm, sp.x + 26, sp.y + 18, sp.x + 50,
            sp.y + 32, sp.x + 26, sp.y + 48, t.accent);
        zd_draw_fill_triangle(&bm, sp.x + 50, sp.y + 32, sp.x + 26,
            sp.y + 48, sp.x + 50, sp.y + 62, t.accent_alt);
        dtext(&bm, sp.x + 66, sp.y + 22, "Prism Studio", ZD_COLOR_WHITE, 2);

        /* accent orbs */
        dtext(&bm, sp.x + 26, sp.y + 82, "Accent Color", t.text_secondary, 1);
        {
            static const uint32_t oc[5] = {
                ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET, ZD_COLOR_CORAL,
                ZD_COLOR_MINT, ZD_XRGB(0xFB, 0xBF, 0x73)
            };
            for (i = 0; i < 5; ++i) {
                int32_t cx = sp.x + 58 + i * 92, cy = sp.y + 138;
                zd_draw_blend_circle(&bm, cx, cy, 30, oc[i], 110);
                zd_draw_fill_circle(&bm, cx, cy, 21, oc[i]);
                zd_draw_blend_circle(&bm, cx - 7, cy - 8, 7, ZD_COLOR_WHITE,
                                     130);
                if (i == 2) {
                    zd_draw_ring(&bm, cx, cy, 27, 3, ZD_COLOR_WHITE);
                    zd_draw_fill_circle(&bm, cx + 20, cy - 20, 10,
                                        ZD_COLOR_WHITE);
                    zd_icon_draw(&bm, cx + 20, cy - 20, 9, ZD_ICON_CHECK,
                                 oc[i]);
                }
            }
        }

        /* silk swatches */
        dtext(&bm, sp.x + 26, sp.y + 190, "Animated Wallpaper",
              t.text_secondary, 1);
        zd_paint_chip(&bm, (struct zd_rect){ sp.x + 396, sp.y + 184,
            116, 26 }, &t, "ANIMATED", 1);
        {
            static const char *names[4] = {
                "Aurora Drift", "Wave Lines", "Geo Grid", "Mesh Drift"
            };
            for (i = 0; i < 4; ++i) {
                struct zd_rect sw = { sp.x + 26 + i * 124, sp.y + 214,
                                      112, 72 };
                zd_wallpaper_paint_rect(&bm, &t, (uint32_t)i, 48, 7, sw);
                zd_draw_stroke_round_rect(&bm, sw, 12, 1, t.hairline);
                if (i == 0)
                    zd_draw_stroke_round_rect(&bm,
                        (struct zd_rect){ sw.x - 3, sw.y - 3, sw.w + 6,
                            sw.h + 6 }, 14, 2, ZD_COLOR_WHITE);
                dtext(&bm, sw.x + 4, sw.y + sw.h + 4, names[i],
                      i == 0 ? ZD_COLOR_WHITE : t.text_muted, 1);
            }
        }

        /* surface sliders */
        dtext(&bm, sp.x + 26, sp.y + 312, "Surface Properties",
              t.text_secondary, 1);
        {
            static const char *lab[3] = { "Radius", "Frost", "Depth" };
            static const char *val[3] = { "18", "24", "12" };
            static const uint32_t lc[3] = {
                ZD_COLOR_MINT, ZD_COLOR_SKY, ZD_XRGB(0xFB, 0xBF, 0x73)
            };
            for (i = 0; i < 3; ++i) {
                int32_t ly = sp.y + 348 + i * 42;
                dtext(&bm, sp.x + 26, ly, lab[i], t.text_secondary, 1);
                zd_paint_slider(&bm,
                    (struct zd_rect){ sp.x + 130, ly + 2, 280, 10 },
                    &t, 150 + i * 20, lc[i]);
                zd_paint_chip(&bm,
                    (struct zd_rect){ sp.x + 434, ly - 6, 56, 26 }, &t,
                    val[i], 1);
            }
        }

        /* appearance toggle */
        dtext(&bm, sp.x + 26, sp.y + 482, "Appearance Mode",
              t.text_secondary, 1);
        {
            struct zd_rect tog = { sp.x + 26, sp.y + 508, 488, 52 };
            zd_draw_fill_round_rect(&bm, tog, 26, ZD_XRGB(0x0D, 0x13, 0x22));
            zd_draw_gradient_round_rect(&bm,
                (struct zd_rect){ tog.x, tog.y, tog.w / 2, tog.h }, 26,
                ZD_XRGB(0xFB, 0xBF, 0x73), ZD_XRGB(0xFD, 0xE6, 0x8A), 0,
                255);
            zd_draw_fill_circle(&bm, tog.x + 34, tog.y + 26, 9,
                                ZD_COLOR_WHITE);
            dtext(&bm, tog.x + 54, tog.y + 18, "Light", 0xFF3F3F2E, 2);
            dtext(&bm, tog.x + tog.w / 2 + 34, tog.y + 18, "Dark",
                  t.text_secondary, 2);
            zd_draw_ring(&bm, tog.x + tog.w - 44, tog.y + 26, 10, 3,
                         t.text_secondary);
            zd_draw_fill_circle(&bm, tog.x + tog.w - 39, tog.y + 21, 8,
                ZD_XRGB(0x0D, 0x13, 0x22));
        }

        /* buttons */
        zd_paint_pill_button(&bm,
            (struct zd_rect){ sp.x + 26, sp.y + 556, 240, 46 }, &t,
            "Apply everywhere", 1);
        zd_paint_pill_button(&bm,
            (struct zd_rect){ sp.x + 282, sp.y + 556, 232, 46 }, &t,
            "Save preset", 0);
    }

    /* UX: cursor on selected orb */
    cursor_arrow(&bm, 852, 182, t.accent);

    snprintf(path, sizeof(path), "%s/03-theme-studio.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_task_view(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    struct zd_rect win = { 30, 18, 1220, 664 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 54);
    bloom(&bm, 200, 160, 260, ZD_COLOR_SKY, 75);
    bloom(&bm, 1080, 240, 240, ZD_COLOR_VIOLET, 70);
    bloom(&bm, 640, 660, 240, ZD_COLOR_CORAL, 45);
    card_glow(&bm, win, 26, ZD_COLOR_VIOLET);
    glass_deep(&bm, win, 22, ZD_COLOR_WHITE, 1);
    zd_draw_stroke_round_rect(&bm, win, 22, 1, t.hairline);

    /* dots + tab pills */
    {
        zd_draw_fill_circle(&bm, win.x + 24, win.y + 24, 6, ZD_COLOR_CORAL);
        zd_draw_fill_circle(&bm, win.x + 46, win.y + 24, 6,
                            ZD_XRGB(0xFB, 0xBF, 0x73));
        zd_draw_fill_circle(&bm, win.x + 68, win.y + 24, 6, ZD_COLOR_MINT);
        {
            static const char *tabs[3] = { "Terminal", "Build", "Logs" };
            for (i = 0; i < 3; ++i) {
                struct zd_rect tab = { win.x + 160 + i * 180, win.y + 8,
                                       168, 44 };
                if (i == 0) {
                    zd_draw_soft_shadow(&bm, tab, 10, 3, 30);
                    zd_draw_fill_round_rect(&bm, tab, 14, ZD_COLOR_WHITE);
                    zd_draw_fill_round_rect(&bm,
                        (struct zd_rect){ tab.x + 20, tab.y + 40,
                            tab.w - 40, 3 }, 2, ZD_COLOR_VIOLET);
                }
                zd_icon_draw(&bm, tab.x + 34, tab.y + 22, 13,
                    i == 0 ? ZD_ICON_TERMINAL : i == 1 ? ZD_ICON_CHIP :
                    ZD_ICON_FOLDER,
                    i == 0 ? t.accent : t.text_muted);
                dtext(&bm, tab.x + 54, tab.y + 15, tabs[i],
                      i == 0 ? t.accent : t.text_secondary, 1);
            }
        }
        zd_icon_draw(&bm, win.x + win.w - 32, win.y + 28, 15, ZD_ICON_CHART,
                     t.text_secondary);
    }

    /* project sidebar */
    {
        struct zd_rect sb = { win.x + 16, win.y + 68, 228, win.h - 108 };
        zd_draw_fill_round_rect(&bm, sb, 16,
            zd_color_lerp(t.surface, ZD_COLOR_WHITE, 40));
        dtext(&bm, sb.x + 14, sb.y + 12, "PROJECT", t.text_muted, 1);
        zd_icon_draw(&bm, sb.x + sb.w - 22, sb.y + 16, 11, ZD_ICON_CHECK,
                     t.accent);
        {
            static const char *items[10] = {
                "zeroos-kernel", "arch", "x86_64", "drivers",
                "kernel", "session.zig", "terminal.zig",
                "Makefile", "README.md", "build.zig"
            };
            for (i = 0; i < 10; ++i) {
                int32_t iy = sb.y + 38 + i * 26;
                if (i == 5)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ sb.x + 6,
                        iy - 4, sb.w - 12, 24 }, 8,
                        zd_color_lerp(t.accent, ZD_COLOR_WHITE, 78));
                zd_draw_folder3d(&bm,
                    (struct zd_rect){ sb.x + 14 + (i > 0 ? 10 : 0), iy,
                        18, 13 },
                    i == 5 ? t.accent :
                    zd_color_lerp(t.accent, ZD_COLOR_WHITE, 40));
                dtext(&bm, sb.x + 42 + (i > 0 ? 10 : 0), iy, items[i],
                      i == 5 ? t.accent : t.text_secondary, 1);
                if (i == 1 || i == 4 || i == 0)
                    zd_draw_fill_circle(&bm, sb.x + sb.w - 18, iy + 6, 4,
                        i == 4 ? ZD_COLOR_MINT : t.success);
            }
        }
        dtext(&bm, sb.x + 14, sb.y + 316, "SESSIONS", t.text_muted, 1);
        {
            static const char *sess[3] = {
                "kernel-build", "driver-test", "release-build"
            };
            for (i = 0; i < 3; ++i) {
                int32_t iy = sb.y + 342 + i * 28;
                zd_draw_fill_circle(&bm, sb.x + 22, iy + 8, 5,
                    i == 0 ? ZD_COLOR_MINT :
                    zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 50));
                dtext(&bm, sb.x + 38, iy + 2, sess[i], t.text_secondary, 1);
                if (i == 0)
                    zd_paint_chip(&bm, (struct zd_rect){ sb.x + sb.w - 82,
                        iy - 4, 66, 22 }, &t, "ACTIVE", 1);
            }
        }
        zd_paint_pill_button(&bm, (struct zd_rect){ sb.x + 12,
            sb.y + sb.h - 52, sb.w - 24, 40 }, &t, "New Session", 1);
    }

    /* terminal card */
    {
        struct zd_rect tm = { win.x + 258, win.y + 68, 620, win.h - 108 };
        card_glow(&bm, tm, 16, ZD_COLOR_MINT);
        zd_draw_gradient_round_rect(&bm, tm, 16, ZD_XRGB(0x16, 0x1F, 0x34),
            ZD_XRGB(0x0B, 0x11, 0x1E), 0, 255);
        zd_paint_pill_button(&bm, (struct zd_rect){ tm.x + tm.w - 118,
            tm.y + 12, 100, 30 }, &t, "CLEAR", 0);
        {
            static const char *lines[9] = {
                "ae@zeroos:~/kernel $",
                "make session-font-check",
                "> make session-font-check",
                "Checking session font configuration...  [PASS]",
                "Verifying font files...  [PASS]",
                "Validating glyph coverage (1285 glyphs)...  [PASS]",
                "Testing font rendering pipeline...  [PASS]",
                "Comparing against baseline...  [PASS]",
                "All 5 checks passed."
            };
            int32_t ly = tm.y + 22;
            for (i = 0; i < 9; ++i) {
                uint32_t col = i == 0 || i == 2 ? ZD_COLOR_MINT :
                    i == 8 ? ZD_COLOR_SKY :
                    i == 1 ? ZD_COLOR_WHITE : ZD_COLOR_MINT;
                if (i == 1 || i == 2) {
                    ly += 6;
                    col = i == 1 ? ZD_COLOR_WHITE : ZD_COLOR_MINT;
                }
                if (i >= 3 && i <= 7)
                    zd_icon_draw(&bm, tm.x + 26, ly + 7, 10, ZD_ICON_CHECK,
                                 ZD_COLOR_MINT);
                dtext(&bm, tm.x + (i >= 3 && i <= 7 ? 44 : 16), ly,
                      lines[i], col, 1);
                ly += 28;
            }
            dtext(&bm, tm.x + 16, ly + 6, "Session font is ready for use.",
                  ZD_COLOR_SKY, 1);
            dtext(&bm, tm.x + 16, ly + 32, "Build artifacts up to date.",
                  ZD_COLOR_SKY, 1);
            dtext(&bm, tm.x + 16, ly + 66, "ae@zeroos:~/kernel $",
                  ZD_COLOR_MINT, 1);
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ tm.x + 172,
                ly + 62, 8, 16 }, 1, ZD_COLOR_WHITE);
        }
    }

    /* system panel */
    {
        struct zd_rect sp = { win.x + 892, win.y + 68, 312, win.h - 108 };
        zd_draw_fill_round_rect(&bm, sp, 16,
            zd_color_lerp(t.surface, ZD_COLOR_WHITE, 40));
        zd_icon_draw(&bm, sp.x + 26, sp.y + 24, 15, ZD_ICON_CHART, t.accent);
        dtext(&bm, sp.x + 48, sp.y + 18, "System", t.text_primary, 2);
        {
            static const char *lab[3] = { "CPU", "Memory", "Disk" };
            static const char *val[3] = { "18%", "54%", "41%" };
            static const uint32_t col[3] = {
                ZD_COLOR_MINT, ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET
            };
            for (i = 0; i < 3; ++i) {
                int32_t ry = sp.y + 58 + i * 84;
                dtext(&bm, sp.x + 20, ry, lab[i], t.text_primary, 1);
                dtext(&bm, sp.x + sp.w - 58, ry, val[i], col[i], 2);
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ sp.x + 20,
                    ry + 26, sp.w - 40, 8 }, 4,
                    zd_color_lerp(col[i], ZD_COLOR_WHITE, 80));
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ sp.x + 20,
                    ry + 26, (sp.w - 40) * (20 + i * 17) / 60, 8 }, 4,
                    col[i]);
                zd_paint_sparkline(&bm, (struct zd_rect){ sp.x + 20,
                    ry + 44, sp.w - 40, 22 }, col[i], 31 + i * 7);
            }
        }
        dtext(&bm, sp.x + 20, sp.y + 318, "Quick Actions", t.text_primary, 1);
        {
            static const char *qa[4] = {
                "Clean Build Cache", "Run Font Check",
                "Build Kernel", "View Logs"
            };
            static const char *kb[4] = { "K", "F", "B", "L" };
            for (i = 0; i < 4; ++i) {
                int32_t ry = sp.y + 344 + i * 30;
                dtext(&bm, sp.x + 20, ry, qa[i], t.text_secondary, 1);
                zd_paint_chip(&bm, (struct zd_rect){ sp.x + sp.w - 52,
                    ry - 8, 34, 22 }, &t, kb[i], 0);
            }
        }
        zd_draw_fill_circle(&bm, sp.x + 24, sp.y + sp.h - 20, 5,
                            ZD_COLOR_MINT);
        dtext(&bm, sp.x + 38, sp.y + sp.h - 26,
              "System Monitor Active", t.text_secondary, 1);
    }

    /* bottom status chips */
    {
        int32_t by = win.y + win.h - 44;
        zd_paint_chip(&bm, (struct zd_rect){ win.x + 258, by, 92, 30 }, &t,
                      "main", 1);
        zd_paint_chip(&bm, (struct zd_rect){ win.x + 362, by, 92, 30 }, &t,
                      "UTF-8", 0);
        zd_paint_chip(&bm, (struct zd_rect){ win.x + 466, by, 130, 30 }, &t,
                      "Ln 23, Col 1", 0);
        dtext(&bm, win.x + win.w - 240, by + 8, "zeroOS Terminal 1.0.0",
              t.text_secondary, 1);
    }

    /* UX: terminal caret cursor + tooltip */
    cursor_arrow(&bm, win.x + 700, win.y + 606, t.accent);

    snprintf(path, sizeof(path), "%s/05-task-view.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_perf_terminal(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 66);
    bloom(&bm, 260, 200, 280, ZD_COLOR_VIOLET, 70);
    bloom(&bm, 1020, 420, 280, ZD_COLOR_SKY, 65);
    bloom(&bm, 640, 660, 240, ZD_COLOR_MINT, 40);
    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 0, 0, W, H }, 0,
                             ZD_XRGB(0x04, 0x08, 0x12), 168);

    /* left icon rail */
    {
        struct zd_rect rail = { 0, 0, 108, H - 64 };
        zd_draw_blend_round_rect(&bm, rail, 0, ZD_XRGB(0x08, 0x0D, 0x18), 230);
        zd_draw_fill_triangle(&bm, 54, 18, 72, 44, 54, 66, t.accent);
        zd_draw_fill_triangle(&bm, 72, 44, 54, 66, 36, 44, t.accent_alt);
        {
            static const char *nav[7] = {
                "Performance", "Sensors", "Processes", "Games",
                "Network", "Storage", "Settings"
            };
            for (i = 0; i < 7; ++i) {
                int32_t ny = 110 + i * 72;
                if (i == 0) {
                    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 10,
                        ny - 12, 88, 56 }, 12, t.accent, 40);
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ 10,
                        ny - 12, 4, 56 }, 2, t.accent);
                }
                zd_icon_draw(&bm, 54, ny + 6, 16,
                    i == 0 ? ZD_ICON_CHART : i == 1 ? ZD_ICON_CHIP :
                    i == 2 ? ZD_ICON_HOME : i == 3 ? ZD_ICON_PLAY :
                    i == 4 ? ZD_ICON_WIFI : i == 5 ? ZD_ICON_FOLDER :
                    ZD_ICON_GEAR,
                    i == 0 ? t.accent : ZD_XRGB(0x94, 0xA3, 0xB8));
                {
                    int32_t lw = (int32_t)(strlen(nav[i]) * 7) / 2;
                    dtext(&bm, 54 - lw, ny + 28, nav[i],
                          i == 0 ? t.accent : ZD_XRGB(0x94, 0xA3, 0xB8), 1);
                }
            }
        }
    }

    /* top status */
    dtext(&bm, W - 250, 18, "Mon, Apr 28   14:37", t.text_secondary, 1);
    zd_icon_draw(&bm, W - 300, 26, 15, ZD_ICON_SEARCH, t.text_secondary);
    zd_icon_draw(&bm, W - 344, 26, 15, ZD_ICON_ENVELOPE, t.text_secondary);
    zd_draw_fill_circle(&bm, W - 337, 18, 4, ZD_COLOR_MINT);

    /* 4 stat cards */
    {
        static const char *titles[4] = {
            "CPU", "Memory", "Network", "GPU"
        };
        static const char *subs[4] = {
            "32 cores", "32 GB", "1 Gbps", "RTX 4080"
        };
        for (i = 0; i < 4; ++i) {
            struct zd_rect c = { 132 + i * 284, 52, 264, 178 };
            card_glow(&bm, c, 18, i % 2 ? ZD_COLOR_VIOLET : ZD_COLOR_SKY);
            zd_draw_gradient_round_rect(&bm, c, 18,
                ZD_XRGB(0x12, 0x1B, 0x2C), ZD_XRGB(0x0A, 0x10, 0x1C), 0,
                238);
            zd_draw_stroke_round_rect(&bm, c, 18, 1,
                ZD_XRGB(0x2A, 0x36, 0x4E));
            zd_icon_draw(&bm, c.x + 32, c.y + 30, 16,
                i == 0 ? ZD_ICON_CHIP : i == 1 ? ZD_ICON_HOME :
                i == 2 ? ZD_ICON_WIFI : ZD_ICON_CHART,
                i == 3 ? ZD_COLOR_MINT : t.accent);
            dtext(&bm, c.x + 58, c.y + 22, titles[i], ZD_COLOR_WHITE, 2);
            dtext(&bm, c.x + c.w - 88, c.y + 26, subs[i], t.text_muted, 1);
            if (i == 0) {
                dtext(&bm, c.x + 24, c.y + 62, "18%", ZD_COLOR_WHITE, 4);
                dtext(&bm, c.x + 24, c.y + 118, "3.6 GHz", t.text_muted, 1);
                zd_paint_sparkline(&bm,
                    (struct zd_rect){ c.x + 120, c.y + 70, 128, 44 },
                    ZD_COLOR_SKY, 27);
                dtext(&bm, c.x + 24, c.y + 146,
                      "Low load - Stable", t.text_secondary, 1);
            } else if (i == 1) {
                zd_paint_ring(&bm, c.x + 76, c.y + 108, 40, 12, 138,
                              ZD_COLOR_VIOLET, ZD_XRGB(0x22, 0x2C, 0x42));
                dtext(&bm, c.x + 52, c.y + 100, "54%", ZD_COLOR_WHITE, 2);
                dtext(&bm, c.x + 142, c.y + 66, "17.3 GB",
                      ZD_COLOR_WHITE, 1);
                dtext(&bm, c.x + 142, c.y + 86, "in use", t.text_muted, 1);
                dtext(&bm, c.x + 142, c.y + 112, "14.7 GB",
                      ZD_COLOR_WHITE, 1);
                dtext(&bm, c.x + 142, c.y + 132, "available",
                      t.text_muted, 1);
            } else if (i == 2) {
                dtext(&bm, c.x + 24, c.y + 66, "312 Mbps",
                      ZD_COLOR_WHITE, 2);
                dtext(&bm, c.x + 160, c.y + 66, "96 Mbps",
                      ZD_COLOR_WHITE, 2);
                waveform(&bm, c.x + 24, c.y + 100, 216, 36,
                         ZD_COLOR_SKY);
                waveform(&bm, c.x + 120, c.y + 100, 120, 36,
                         ZD_COLOR_VIOLET);
                dtext(&bm, c.x + 24, c.y + 146,
                      "Latency 12 ms - Jitter 1 ms", t.text_secondary, 1);
            } else {
                dtext(&bm, c.x + 24, c.y + 62, "41%", ZD_COLOR_WHITE, 4);
                dtext(&bm, c.x + 24, c.y + 118, "2.1 GHz", t.text_muted, 1);
                zd_paint_sparkline(&bm,
                    (struct zd_rect){ c.x + 120, c.y + 70, 128, 44 },
                    ZD_COLOR_MINT, 42);
                dtext(&bm, c.x + 24, c.y + 146,
                      "VRAM  6.1 / 16 GB", t.text_secondary, 1);
            }
        }
    }

    /* frame time chart */
    {
        struct zd_rect g = { 132, 236, 972, 400 };
        card_glow(&bm, g, 18, ZD_COLOR_ELECTRIC_BLUE);
        zd_draw_gradient_round_rect(&bm, g, 18, ZD_XRGB(0x12, 0x1B, 0x2C),
            ZD_XRGB(0x0A, 0x10, 0x1C), 0, 238);
        zd_draw_stroke_round_rect(&bm, g, 18, 1, ZD_XRGB(0x2A, 0x36, 0x4E));
        zd_icon_draw(&bm, g.x + 32, g.y + 30, 16, ZD_ICON_CHART,
                     ZD_COLOR_MINT);
        dtext(&bm, g.x + 58, g.y + 22, "Frame time", ZD_COLOR_WHITE, 2);
        dtext(&bm, g.x + g.w - 250, g.y + 26, "16.7 ms (60 FPS)",
              t.text_secondary, 1);
        zd_paint_chip(&bm, (struct zd_rect){ g.x + g.w - 88, g.y + 16,
            72, 28 }, &t, "Live", 1);
        dtext(&bm, g.x + 24, g.y + 62, "Frame time (ms)", t.text_muted, 1);
        /* gridlines */
        for (i = 0; i < 5; ++i) {
            int32_t gy = g.y + 92 + i * 56;
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ g.x + 70, gy,
                g.w - 100, 1 }, 0,
                zd_color_lerp(ZD_XRGB(0x2A, 0x36, 0x4E), 0xFFFFFF, 12));
            {
                static const char *yl[5] = {
                    "50", "33", "16.7", "8", "0"
                };
                dtext(&bm, g.x + 30, gy - 6, yl[i], t.text_muted, 1);
            }
        }
        /* layered area chart (3 stacked sparklines) */
        zd_paint_sparkline(&bm, (struct zd_rect){ g.x + 74, g.y + 172,
            g.w - 110, 148 }, ZD_COLOR_VIOLET, 88);
        zd_paint_sparkline(&bm, (struct zd_rect){ g.x + 74, g.y + 216,
            g.w - 110, 104 }, ZD_COLOR_SKY, 51);
        zd_paint_sparkline(&bm, (struct zd_rect){ g.x + 74, g.y + 252,
            g.w - 110, 68 }, ZD_XRGB(0xE2, 0xE8, 0xF0), 33);
        {
            static const char *xl[6] = {
                "60s", "50s", "40s", "30s", "20s", "Now"
            };
            for (i = 0; i < 6; ++i)
                dtext(&bm, g.x + 74 + i * 168, g.y + 330, xl[i],
                      t.text_muted, 1);
        }
        /* legend chips */
        {
            static const char *lg[4] = {
                "Total frame  12.8 ms", "CPU time  6.1 ms",
                "GPU time  9.4 ms", "Render queue  2.3 ms"
            };
            static const uint32_t lc[4] = {
                ZD_COLOR_VIOLET, ZD_COLOR_SKY, ZD_COLOR_ELECTRIC_BLUE,
                ZD_XRGB(0xE2, 0xE8, 0xF0)
            };
            for (i = 0; i < 4; ++i) {
                struct zd_rect c = { g.x + 24 + i * 236, g.y + 354,
                                     224, 32 };
                zd_draw_fill_round_rect(&bm, c, 16,
                    ZD_XRGB(0x15, 0x1E, 0x2E));
                zd_draw_fill_circle(&bm, c.x + 18, c.y + 16, 5, lc[i]);
                dtext(&bm, c.x + 32, c.y + 10, lg[i], t.text_secondary, 1);
            }
        }
    }

    /* right column: temperature + power + console */
    {
        struct zd_rect tp = { 1124, 236, 156, 128 };
        zd_draw_blend_round_rect(&bm, tp, 16, ZD_XRGB(0x0D, 0x14, 0x22), 225);
        zd_draw_stroke_round_rect(&bm, tp, 16, 1, ZD_XRGB(0x2A, 0x36, 0x4E));
        dtext(&bm, tp.x + 14, tp.y + 12, "Temp", ZD_COLOR_WHITE, 2);
        zd_paint_ring(&bm, tp.x + 78, tp.y + 78, 34, 10, 200,
                      ZD_COLOR_MINT, ZD_XRGB(0x22, 0x2C, 0x42));
        dtext(&bm, tp.x + 54, tp.y + 70, "62C", ZD_COLOR_WHITE, 2);

        struct zd_rect pw = { 1124, 380, 156, 122 };
        zd_draw_blend_round_rect(&bm, pw, 16, ZD_XRGB(0x0D, 0x14, 0x22), 225);
        zd_draw_stroke_round_rect(&bm, pw, 16, 1, ZD_XRGB(0x2A, 0x36, 0x4E));
        dtext(&bm, pw.x + 14, pw.y + 12, "Power", ZD_COLOR_WHITE, 1);
        dtext(&bm, pw.x + 14, pw.y + 38, "287 W", ZD_COLOR_WHITE, 2);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ pw.x + 14,
            pw.y + 76, 128, 10 }, 5, ZD_XRGB(0x22, 0x2C, 0x42));
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ pw.x + 14,
            pw.y + 76, 88, 10 }, 5, ZD_COLOR_MINT);
        dtext(&bm, pw.x + 14, pw.y + 96, "68% of 420 W", t.text_muted, 1);

        struct zd_rect cs = { 1124, 518, 156, 118 };
        zd_draw_blend_round_rect(&bm, cs, 16, ZD_XRGB(0x08, 0x0D, 0x16), 235);
        zd_draw_stroke_round_rect(&bm, cs, 16, 1, ZD_XRGB(0x2A, 0x36, 0x4E));
        dtext(&bm, cs.x + 12, cs.y + 10, "Console", ZD_COLOR_WHITE, 1);
        dtext(&bm, cs.x + 12, cs.y + 34, "> capture mode", ZD_COLOR_MINT, 1);
        dtext(&bm, cs.x + 12, cs.y + 54, "video 1440 @ 60",
              ZD_COLOR_MINT, 1);
        dtext(&bm, cs.x + 12, cs.y + 74, "recording started.",
              ZD_COLOR_MINT, 1);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ cs.x + 12,
            cs.y + 92, 7, 13 }, 1, ZD_COLOR_MINT);
    }

    /* bottom bar: presets + recording */
    {
        struct zd_rect bar = { 132, H - 56, W - 152, 42 };
        zd_draw_blend_round_rect(&bm, bar, 18, ZD_XRGB(0x0D, 0x14, 0x22), 235);
        dtext(&bm, bar.x + 20, bar.y + 14, "Performance Preset",
              t.text_secondary, 1);
        {
            static const char *pr[3] = { "Eco", "Balanced", "Turbo" };
            for (i = 0; i < 3; ++i) {
                struct zd_rect s = { bar.x + 190 + i * 118, bar.y + 5,
                                     110, 32 };
                if (i == 1) {
                    zd_draw_fill_round_rect(&bm, s, 16,
                        zd_color_lerp(t.accent, 0x000000, 45));
                    zd_draw_stroke_round_rect(&bm, s, 16, 1, t.accent);
                }
                dtext(&bm, s.x + 22, s.y + 10, pr[i],
                      i == 1 ? ZD_COLOR_WHITE : t.text_secondary, 1);
            }
        }
        {
            struct zd_rect rec = { bar.x + 556, bar.y + 5, 232, 32 };
            zd_draw_stroke_round_rect(&bm, rec, 16, 1, ZD_COLOR_MINT);
            zd_draw_fill_circle(&bm, rec.x + 22, rec.y + 16, 6,
                                ZD_COLOR_MINT);
            dtext(&bm, rec.x + 38, rec.y + 10, "Recording  00:12:36",
                  ZD_COLOR_MINT, 1);
        }
        zd_icon_draw(&bm, bar.x + 790, bar.y + 21, 15, ZD_ICON_IMAGE,
                     t.text_secondary);
        zd_icon_draw(&bm, bar.x + 840, bar.y + 21, 15, ZD_ICON_CHART,
                     t.text_secondary);
        dtext(&bm, bar.x + bar.w - 130, bar.y + 14, "Overlay",
              t.text_secondary, 1);
    }

    /* UX: cursor + hovered preset */
    cursor_arrow(&bm, 700, H - 44, t.accent);

    snprintf(path, sizeof(path), "%s/06-performance-terminal.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_browser(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    struct zd_rect win = { 84, 26, 1112, 668 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 88);
    bloom(&bm, 220, 200, 260, ZD_COLOR_SKY, 80);
    bloom(&bm, 1080, 260, 240, ZD_COLOR_MINT, 65);
    bloom(&bm, 640, 660, 260, ZD_COLOR_VIOLET, 55);
    card_glow(&bm, win, 24, ZD_COLOR_SKY);
    glass_deep(&bm, win, 18, ZD_COLOR_WHITE, 1);

    /* title row: dots + Nova wordmark + tab pills */
    {
        zd_draw_fill_circle(&bm, win.x + 22, win.y + 26, 6, ZD_COLOR_CORAL);
        zd_draw_fill_circle(&bm, win.x + 44, win.y + 26, 6,
                            ZD_XRGB(0xFB, 0xBF, 0x73));
        zd_draw_fill_circle(&bm, win.x + 66, win.y + 26, 6, ZD_COLOR_MINT);
        /* prism logo */
        zd_draw_fill_triangle(&bm, win.x + 96, win.y + 14, win.x + 118,
            win.y + 28, win.x + 96, win.y + 42, t.accent);
        zd_draw_fill_triangle(&bm, win.x + 118, win.y + 28, win.x + 96,
            win.y + 42, win.x + 118, win.y + 52, t.accent_alt);
        dtext(&bm, win.x + 132, win.y + 18, "Nova", t.text_primary, 2);
        {
            static const char *tabs[4] = {
                "Nova Search", "Design System", "Inspiration", "Loading..."
            };
            for (i = 0; i < 4; ++i) {
                struct zd_rect tab = { win.x + 220 + i * 200, win.y + 8,
                                       192, 40 };
                if (i == 0)
                    zd_draw_fill_round_rect(&bm, tab, 12, ZD_COLOR_WHITE);
                else if (i == 3)
                    zd_draw_fill_round_rect(&bm, tab, 12,
                        zd_color_lerp(t.surface, ZD_COLOR_WHITE, 40));
                if (i == 3)
                    zd_paint_ring(&bm, tab.x + 20, tab.y + 20, 9, 3,
                                  170, t.accent, t.hairline);
                else
                    zd_draw_fill_circle(&bm, tab.x + 20, tab.y + 20, 5,
                        i == 0 ? t.accent :
                        zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 40));
                dtext(&bm, tab.x + 38, tab.y + 13, tabs[i],
                      i == 0 ? t.text_primary : t.text_secondary, 1);
                dtext(&bm, tab.x + 172, tab.y + 13, "x", t.text_muted, 1);
            }
        }
        dtext(&bm, win.x + 1024, win.y + 13, "+", t.text_secondary, 2);
    }

    /* url row */
    {
        int32_t uy = win.y + 58;
        dtext(&bm, win.x + 30, uy + 8, "\u2190", t.text_secondary, 1);
        dtext(&bm, win.x + 62, uy + 8, "\u2192", t.text_secondary, 1);
        zd_icon_draw(&bm, win.x + 100, uy + 14, 13, ZD_ICON_DOWNLOAD,
                     t.text_secondary);
        {
            struct zd_rect url = { win.x + 126, uy, 560, 30 };
            zd_draw_fill_round_rect(&bm, url, 15,
                zd_color_lerp(t.surface, ZD_COLOR_WHITE, 30));
            zd_icon_draw(&bm, url.x + 20, url.y + 15, 11, ZD_ICON_LOCK,
                         t.text_secondary);
            dtext(&bm, url.x + 40, url.y + 9, "nova.search",
                  t.text_secondary, 1);
        }
        zd_icon_draw(&bm, win.x + 1000, uy + 14, 13, ZD_ICON_SPARKLE,
                     t.accent);
        zd_icon_draw(&bm, win.x + 1032, uy + 14, 13, ZD_ICON_CHECK,
                     t.text_secondary);
        zd_icon_draw(&bm, win.x + 1064, uy + 14, 13, ZD_ICON_GEAR,
                     t.text_secondary);
    }

    /* sidebar */
    {
        struct zd_rect sb = { win.x + 12, win.y + 100, 208, win.h - 116 };
        zd_draw_fill_round_rect(&bm, sb, 14,
            zd_color_lerp(t.surface, ZD_COLOR_WHITE, 50));
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ sb.x + 8, sb.y + 10,
            sb.w - 16, 36 }, 10, zd_color_lerp(t.accent, ZD_COLOR_WHITE, 84));
        zd_icon_draw(&bm, sb.x + 30, sb.y + 28, 13, ZD_ICON_SPARKLE, t.accent);
        dtext(&bm, sb.x + 50, sb.y + 21, "Bookmarks", t.accent, 1);
        zd_icon_draw(&bm, sb.x + 30, sb.y + 72, 13, ZD_ICON_DOWNLOAD,
                     t.text_secondary);
        dtext(&bm, sb.x + 50, sb.y + 65, "Downloads", t.text_secondary, 1);
        dtext(&bm, sb.x + 18, sb.y + 118, "Bookmark Folders",
              t.text_muted, 1);
        {
            static const char *names[5] = {
                "Work", "Design", "Travel", "Reading List", "Archive"
            };
            static const char *cnt[5] = {
                "12", "28", "14", "20", "36"
            };
            static const uint32_t fc[5] = {
                ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET, ZD_COLOR_MINT,
                ZD_XRGB(0xFB, 0xBF, 0x73), ZD_XRGB(0x94, 0xA3, 0xB8)
            };
            for (i = 0; i < 5; ++i) {
                int32_t iy = sb.y + 148 + i * 44;
                zd_draw_folder3d(&bm, (struct zd_rect){ sb.x + 20, iy,
                    32, 22 }, fc[i]);
                dtext(&bm, sb.x + 66, iy + 4, names[i], t.text_secondary, 1);
                dtext(&bm, sb.x + sb.w - 44, iy + 4, cnt[i],
                      t.text_muted, 1);
            }
        }
        zd_paint_pill_button(&bm, (struct zd_rect){ sb.x + 14,
            sb.y + sb.h - 56, sb.w - 28, 40 }, &t, "+ New Folder", 0);
    }

    /* hero */
    {
        int32_t hx = win.x + 240;
        bloom(&bm, hx + 344, win.y + 162, 90, ZD_COLOR_VIOLET, 80);
        grad3(&bm, (struct zd_rect){ hx + 300,
            win.y + 118, 88, 88 }, 22, ZD_COLOR_SKY, ZD_COLOR_CORAL,
              ZD_COLOR_VIOLET);
        zd_draw_blend_round_rect(&bm, (struct zd_rect){ hx + 304,
            win.y + 122, 80, 40 }, 18, 0xFFFFFF, 34);
        zd_draw_stroke_round_rect(&bm, (struct zd_rect){ hx + 300,
            win.y + 118, 88, 88 }, 22, 1, 0x46FFFFFF);
        zd_draw_fill_triangle(&bm, hx + 322, win.y + 178, hx + 366,
            win.y + 178, hx + 344, win.y + 140, ZD_COLOR_WHITE);
        dtext(&bm, hx + 176, win.y + 222, "Nova Search", t.text_primary, 4);
        dtext(&bm, hx + 118, win.y + 268,
              "Search without limits. Find with clarity.",
              t.text_secondary, 1);
        {
            struct zd_rect q = { hx + 30, win.y + 300, 500, 52 };
            zd_draw_soft_shadow(&bm, q, 14, 4, 30);
            zd_draw_fill_round_rect(&bm, q, 26, ZD_COLOR_WHITE);
            zd_draw_stroke_round_rect(&bm, q, 26, 1, t.hairline);
            zd_icon_draw(&bm, q.x + 28, q.y + 26, 15, ZD_ICON_SEARCH,
                         t.text_secondary);
            dtext(&bm, q.x + 56, q.y + 19, "Search anything...",
                  t.text_muted, 1);
            zd_paint_pill_button(&bm, (struct zd_rect){ q.x + q.w + 12,
                q.y + 2, 130, 48 }, &t, "Search", 1);
        }
        /* chips */
        {
            static const char *cats[6] = {
                "All", "Images", "Videos", "Articles", "Products", "News"
            };
            int32_t cx = hx + 30;
            for (i = 0; i < 6; ++i) {
                struct zd_rect c = { cx, win.y + 372, 96, 32 };
                zd_paint_chip(&bm, c, &t, cats[i], i == 0);
                if (i > 0)
                    zd_draw_stroke_round_rect(&bm, c, 16, 1,
                        zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 55));
                cx += 104;
            }
        }
    }

    /* 3 content cards */
    {
        static const char *titles[3] = {
            "Minimal Interfaces", "Designing Fluid Motion",
            "Aura Pro X1 Headphones"
        };
        static const char *bodies[3] = {
            "Simplicity creates meaningful digital design.",
            "Motion and light shape human experiences.",
            "Immersive sound. Effortless style."
        };
        static const char *metas[3] = {
            "Nova Journal  \u00b7  5 min read",
            "Nova Creators  \u00b7  12 min",
            "Nova Store  \u00b7  From $299"
        };
        static const char *tags[3] = { "Article", "Video", "Product" };
        for (i = 0; i < 3; ++i) {
            struct zd_rect c = { win.x + 240 + i * 288, win.y + 424,
                                 272, 222 };
            card_glow(&bm, c, 14, i == 1 ? ZD_COLOR_CORAL :
                i == 2 ? ZD_COLOR_MINT : ZD_COLOR_VIOLET);
            glass_deep(&bm, c, 14, ZD_COLOR_WHITE, 1);
            zd_paint_hero_waves(&bm, (struct zd_rect){ c.x + 10, c.y + 10,
                c.w - 20, 92 }, ZD_COLOR_SKY,
                i == 1 ? ZD_COLOR_CORAL : ZD_COLOR_VIOLET,
                i == 2 ? ZD_COLOR_MINT : ZD_COLOR_CORAL);
            zd_paint_chip(&bm, (struct zd_rect){ c.x + 18, c.y + 68,
                88, 26 }, &t, tags[i], 1);
            dtext(&bm, c.x + 16, c.y + 118, titles[i], t.text_primary, 1);
            dtext(&bm, c.x + 16, c.y + 142, bodies[i], t.text_muted, 1);
            zd_draw_fill_circle(&bm, c.x + 26, c.y + 186, 9, t.accent);
            dtext(&bm, c.x + 44, c.y + 180, metas[i], t.text_secondary, 1);
            zd_icon_draw(&bm, c.x + c.w - 24, c.y + 186, 12,
                         ZD_ICON_FOLDER, t.text_muted);
        }
    }

    /* right tool palette */
    {
        struct zd_rect tp = { win.x + win.w - 64, win.y + 160, 46, 250 };
        zd_draw_soft_shadow(&bm, tp, 14, 4, 35);
        zd_draw_fill_round_rect(&bm, tp, 16, ZD_COLOR_WHITE);
        zd_draw_stroke_round_rect(&bm, tp, 16, 1, t.hairline);
        for (i = 0; i < 5; ++i) {
            int32_t iy = tp.y + 12 + i * 48;
            if (i == 0)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ tp.x + 6,
                    iy, 34, 38 }, 12, t.accent);
            zd_icon_draw(&bm, tp.x + 23, iy + 19, 14,
                i == 0 ? ZD_ICON_SPARKLE : i == 1 ? ZD_ICON_CHART :
                i == 2 ? ZD_ICON_FOLDER : i == 3 ? ZD_ICON_IMAGE :
                ZD_ICON_HOME,
                i == 0 ? ZD_COLOR_WHITE : t.text_secondary);
        }
    }

    /* UX: hovered card + cursor on Search */
    zd_draw_stroke_round_rect(&bm, (struct zd_rect){ win.x + 528,
        win.y + 424, 272, 222 }, 14, 2,
        zd_color_blend(t.accent, 0xFFFFFF, 0x70));
    cursor_arrow(&bm, win.x + 840, win.y + 330, t.accent);

    snprintf(path, sizeof(path), "%s/08-browser.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_settings(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    struct zd_rect win = { 210, 74, 860, 572 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 13);
    bloom(&bm, 220, 180, 280, ZD_COLOR_VIOLET, 85);
    bloom(&bm, 1080, 220, 260, ZD_COLOR_SKY, 75);
    bloom(&bm, 640, 640, 280, ZD_COLOR_MINT, 55);
    card_glow(&bm, win, 24, ZD_COLOR_VIOLET);
    glass_deep(&bm, win, 20, ZD_COLOR_WHITE, 1);
    zd_draw_fill_circle(&bm, win.x + 22, win.y + 26, 6, ZD_COLOR_CORAL);
    zd_draw_fill_circle(&bm, win.x + 44, win.y + 26, 6,
                        ZD_XRGB(0xFB, 0xBF, 0x73));
    zd_draw_fill_circle(&bm, win.x + 66, win.y + 26, 6, ZD_COLOR_MINT);
    dtext(&bm, win.x + 150, win.y + 16, "Settings", t.text_primary, 4);

    /* sidebar */
    {
        struct zd_rect sb = { win.x + 10, win.y + 58, 210, win.h - 72 };
        zd_draw_fill_round_rect(&bm, sb, 14,
            zd_color_lerp(t.surface, ZD_COLOR_WHITE, 50));
        zd_paint_search_pill(&bm, (struct zd_rect){ sb.x + 12, sb.y + 12,
            sb.w - 24, 32 }, &t, "Search settings");
        {
            static const char *nav[10] = {
                "System", "Personalization", "Network", "Bluetooth",
                "Accounts", "Privacy", "Security", "Updates",
                "Accessibility", "About"
            };
            for (i = 0; i < 10; ++i) {
                int32_t iy = sb.y + 60 + i * 40;
                if (i == 0)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ sb.x + 8,
                        iy, sb.w - 16, 32 }, 10,
                        zd_color_lerp(t.success, ZD_COLOR_WHITE, 86));
                zd_icon_draw(&bm, sb.x + 28, iy + 16, 13,
                    i == 2 ? ZD_ICON_WIFI : i == 3 ? ZD_ICON_SPARKLE :
                    i == 5 ? ZD_ICON_LOCK : i == 6 ? ZD_ICON_CHECK :
                    i == 7 ? ZD_ICON_DOWNLOAD : i == 8 ? ZD_ICON_HOME :
                    i == 9 ? ZD_ICON_CHIP : ZD_ICON_GEAR,
                    i == 0 ? t.success : t.text_secondary);
                dtext(&bm, sb.x + 48, iy + 9, nav[i],
                      i == 0 ? t.success : t.text_secondary, 1);
            }
        }
        ux_scrollbar(&bm, sb.x + sb.w - 8, sb.y + 64, 292, t.accent);
    }

    /* profile row */
    {
        struct zd_rect pr = { win.x + 236, win.y + 58, win.w - 252, 84 };
        zd_draw_fill_circle(&bm, pr.x + 42, pr.y + 42, 30,
            zd_color_lerp(t.accent, ZD_COLOR_WHITE, 78));
        zd_draw_fill_circle(&bm, pr.x + 42, pr.y + 34, 11, t.accent);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ pr.x + 22,
            pr.y + 48, 40, 20 }, 10, t.accent);
        dtext(&bm, pr.x + 88, pr.y + 22, "Alex R.", t.text_primary, 4);
        dtext(&bm, pr.x + 88, pr.y + 58, "ZEROOS  \u00b7  ZeroBook 14",
              t.text_secondary, 1);
        zd_paint_ring(&bm, pr.x + pr.w - 48, pr.y + 42, 28, 8, 209,
                      ZD_COLOR_MINT, ZD_COLOR_WHITE);
        dtext(&bm, pr.x + pr.w - 66, pr.y + 36, "82%", t.text_primary, 1);
    }

    /* 3x3 tinted card grid */
    {
        static const char *names[9] = {
            "Wi-Fi", "Bluetooth", "Display", "Sound", "Storage",
            "Battery", "Workspaces", "Focus", "Updates"
        };
        static const char *subs[9] = {
            "Connected", "On", "65%", "Speakers", "82% Remaining",
            "212 GB used", "2 Active", "Schedule", "Available"
        };
        static const uint32_t cols[9] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_SKY, ZD_COLOR_MINT,
            ZD_COLOR_CORAL, ZD_COLOR_MINT, ZD_XRGB(0xFB, 0xBF, 0x73),
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_CORAL, ZD_COLOR_VIOLET
        };
        static const uint32_t tints[9] = {
            0xFFDBEAFE, 0xFFE0E7FF, 0xFFCCFBF1, 0xFFFECACA, 0xFFCCFBF1,
            0xFFFEF3C7, 0xFFDBEAFE, 0xFFFECACA, 0xFFEDE9FE
        };
        for (i = 0; i < 9; ++i) {
            int32_t gx = win.x + 236 + (i % 3) * 212;
            int32_t gy = win.y + 158 + (i / 3) * 124;
            card_glow(&bm, (struct zd_rect){ gx, gy, 198, 112 }, 14,
                cols[i]);
            zd_draw_gradient_round_rect(&bm,
                (struct zd_rect){ gx, gy, 198, 112 }, 14,
                zd_color_lerp(tints[i], 0xFFFFFF, 35),
                zd_color_lerp(tints[i], cols[i], 18), 0, 255);
            zd_paint_app_tile_icon(&bm, (struct zd_rect){ gx + 12,
                gy + 10, 34, 34 }, cols[i],
                zd_color_lerp(cols[i], 0xFFFFFF, 65),
                i == 0 ? ZD_ICON_WIFI : i == 1 ? ZD_ICON_SPARKLE :
                i == 2 ? ZD_ICON_IMAGE : i == 3 ? ZD_ICON_MUSIC :
                i == 4 ? ZD_ICON_FOLDER : i == 5 ? ZD_ICON_BATTERY :
                i == 6 ? ZD_ICON_HOME : i == 7 ? ZD_ICON_CHECK :
                ZD_ICON_DOWNLOAD);
            dtext(&bm, gx + 56, gy + 12, names[i], t.text_primary, 1);
            dtext(&bm, gx + 56, gy + 30, subs[i], t.text_muted, 1);
            dtext(&bm, gx + 182, gy + 10, ":", t.text_muted, 1);
            /* mini widget per card */
            if (i == 0 || i == 1)
                zd_paint_toggle(&bm, gx + 128, gy + 70, &t, 1, cols[i]);
            else if (i == 2 || i == 3)
                zd_paint_slider(&bm, (struct zd_rect){ gx + 16, gy + 76,
                    166, 9 }, &t, i == 2 ? 166 : 140, cols[i]);
            else if (i == 4 || i == 5) {
                zd_paint_ring(&bm, gx + 34, gy + 80, 18, 6,
                              i == 4 ? 209 : 128, cols[i], ZD_COLOR_WHITE);
            } else if (i == 6) {
                zd_icon_draw(&bm, gx + 30, gy + 82, 15, ZD_ICON_IMAGE,
                             t.text_secondary);
                dtext(&bm, gx + 52, gy + 76, "2", t.text_secondary, 1);
                zd_icon_draw(&bm, gx + 74, gy + 82, 15, ZD_ICON_IMAGE,
                             t.text_secondary);
            } else if (i == 7)
                zd_paint_chip(&bm, (struct zd_rect){ gx + 14, gy + 68,
                    62, 26 }, &t, "Work", 1);
            else
                zd_paint_pill_button(&bm, (struct zd_rect){ gx + 14,
                    gy + 66, 110, 30 }, &t, "Restart", 1);
        }
    }

    /* UX: hover ring on first card + cursor */
    zd_draw_stroke_round_rect(&bm, (struct zd_rect){ win.x + 236,
        win.y + 158, 198, 112 }, 14, 2,
        zd_color_blend(t.accent, 0xFFFFFF, 0x50));
    cursor_arrow(&bm, win.x + 370, win.y + 230, t.accent);

    snprintf(path, sizeof(path), "%s/09-settings-home.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_file_manager(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    struct zd_rect win = { 72, 28, 1136, 664 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 87);
    bloom(&bm, 240, 180, 280, ZD_COLOR_ELECTRIC_BLUE, 85);
    bloom(&bm, 1080, 240, 260, ZD_COLOR_SKY, 75);
    bloom(&bm, 620, 640, 280, ZD_COLOR_VIOLET, 60);
    card_glow(&bm, win, 24, ZD_COLOR_ELECTRIC_BLUE);
    glass_deep(&bm, win, 18, ZD_COLOR_WHITE, 1);
    zd_draw_fill_circle(&bm, win.x + 22, win.y + 24, 6, ZD_COLOR_CORAL);
    zd_draw_fill_circle(&bm, win.x + 44, win.y + 24, 6,
                        ZD_XRGB(0xFB, 0xBF, 0x73));
    zd_draw_fill_circle(&bm, win.x + 66, win.y + 24, 6, ZD_COLOR_MINT);
    dtext(&bm, win.x + 92, win.y + 15, "AuraOS Explorer", t.text_primary, 2);

    /* toolbar */
    {
        int32_t uy = win.y + 12;
        dtext(&bm, win.x + 300, uy + 12, "\u2190", t.text_secondary, 1);
        dtext(&bm, win.x + 330, uy + 12, "\u2192", t.text_secondary, 1);
        zd_icon_draw(&bm, win.x + 372, uy + 18, 12, ZD_ICON_HOME,
                     t.text_secondary);
        dtext(&bm, win.x + 392, uy + 11, "AuraOS  \u203a  Documents  \u203a",
              t.text_secondary, 1);
        zd_paint_chip(&bm, (struct zd_rect){ win.x + 566, uy + 4, 88, 28 },
                      &t, "Projects", 1);
        zd_paint_search_pill(&bm, (struct zd_rect){ win.x + 690, uy + 2,
            220, 32 }, &t, "Search files, tags...");
        zd_icon_draw(&bm, win.x + 936, uy + 18, 13, ZD_ICON_CHART,
                     t.text_secondary);
        zd_icon_draw(&bm, win.x + 966, uy + 18, 13, ZD_ICON_IMAGE,
                     t.text_secondary);
        zd_paint_pill_button(&bm, (struct zd_rect){ win.x + 996, uy - 2,
            124, 38 }, &t, "+ New Item", 1);
    }

    /* sidebar */
    {
        struct zd_rect sb = { win.x + 12, win.y + 58, 224, win.h - 74 };
        zd_draw_fill_round_rect(&bm, sb, 14,
            zd_color_lerp(t.surface, ZD_COLOR_WHITE, 50));
        {
            static const char *nav[6] = {
                "Home", "Documents", "Pictures", "Music", "Videos",
                "Downloads"
            };
            for (i = 0; i < 6; ++i) {
                int32_t iy = sb.y + 14 + i * 40;
                if (i == 0)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ sb.x + 8,
                        iy, sb.w - 16, 32 }, 10,
                        zd_color_lerp(t.accent, ZD_COLOR_WHITE, 84));
                zd_icon_draw(&bm, sb.x + 28, iy + 16, 13,
                    i == 0 ? ZD_ICON_HOME : i == 1 ? ZD_ICON_FOLDER :
                    i == 2 ? ZD_ICON_IMAGE : i == 3 ? ZD_ICON_MUSIC :
                    i == 4 ? ZD_ICON_PLAY : ZD_ICON_DOWNLOAD,
                    i == 0 ? t.accent : t.text_secondary);
                dtext(&bm, sb.x + 48, iy + 9, nav[i],
                      i == 0 ? t.accent : t.text_secondary, 1);
            }
        }
        dtext(&bm, sb.x + 16, sb.y + 262, "Cloud", t.text_muted, 1);
        zd_icon_draw(&bm, sb.x + 28, sb.y + 296, 13, ZD_ICON_CLOUD_SUN,
                     t.text_secondary);
        dtext(&bm, sb.x + 48, sb.y + 289, "AuraDrive", t.text_secondary, 1);
        dtext(&bm, sb.x + 16, sb.y + 330, "Projects", t.text_muted, 1);
        {
            static const char *nav2[5] = {
                "Active Projects", "Shared with Me", "Starred", "Recent",
                "Trash"
            };
            for (i = 0; i < 5; ++i) {
                int32_t iy = sb.y + 356 + i * 36;
                zd_icon_draw(&bm, sb.x + 28, iy + 14, 12,
                    i == 0 ? ZD_ICON_CHART : i == 1 ? ZD_ICON_HOME :
                    i == 2 ? ZD_ICON_SPARKLE : i == 3 ? ZD_ICON_CALENDAR :
                    ZD_ICON_FOLDER,
                    t.text_secondary);
                dtext(&bm, sb.x + 48, iy + 8, nav2[i], t.text_secondary, 1);
            }
        }
        {
            struct zd_rect uc = { sb.x + 8, sb.y + sb.h - 58, sb.w - 16, 48 };
            zd_draw_fill_round_rect(&bm, uc, 12,
                zd_color_lerp(t.accent, ZD_COLOR_WHITE, 92));
            zd_draw_fill_circle(&bm, uc.x + 26, uc.y + 24, 15, t.accent);
            dtext(&bm, uc.x + 50, uc.y + 8, "AuraOS", t.text_primary, 1);
            dtext(&bm, uc.x + 50, uc.y + 26, "A brighter tomorrow",
                  t.text_muted, 1);
        }
    }

    /* main: projects header */
    {
        int32_t mx = win.x + 252;
        dtext(&bm, mx, win.y + 62, "Projects", t.text_primary, 4);
        dtext(&bm, mx, win.y + 108, "6 folders  \u00b7  4 recent files",
              t.text_secondary, 1);
        zd_paint_chip(&bm, (struct zd_rect){ mx + 500, win.y + 62, 116, 30 },
                      &t, "Sort: Name", 0);
        zd_paint_chip(&bm, (struct zd_rect){ mx + 630, win.y + 62, 44, 30 },
                      &t, "grid", 1);
    }

    /* folder cards 3x2 */
    {
        static const char *names[6] = {
            "AuraOS UI Kit", "Website Revamp", "Mobile App",
            "Brand Assets", "Research", "Client Work"
        };
        static const uint32_t fc[6] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_MINT, ZD_COLOR_CORAL,
            ZD_COLOR_CORAL, ZD_COLOR_VIOLET, ZD_XRGB(0x94, 0xA3, 0xB8)
        };
        for (i = 0; i < 6; ++i) {
            int32_t gx = win.x + 252 + (i % 3) * 220;
            int32_t gy = win.y + 132 + (i / 3) * 172;
            struct zd_rect c = { gx, gy, 206, 158 };
            if (i == 0) {
                card_glow(&bm, c, 14, t.accent);
                zd_draw_gradient_round_rect(&bm, c, 14,
                    zd_color_lerp(t.accent, ZD_COLOR_WHITE, 95),
                    zd_color_lerp(t.accent, ZD_COLOR_WHITE, 84), 0, 255);
                zd_draw_stroke_round_rect(&bm, c, 14, 2, t.accent);
            } else {
                card_glow(&bm, c, 14, fc[i]);
                glass_deep(&bm, c, 14, ZD_COLOR_WHITE, 1);
            }
            zd_draw_folder3d(&bm, (struct zd_rect){ gx + 53, gy + 18,
                100, 72 }, fc[i]);
            dtext(&bm, gx + 24, gy + 104, names[i], t.text_primary, 1);
            dtext(&bm, gx + 24, gy + 126, "124 items   1.8 GB",
                  t.text_muted, 1);
            dtext(&bm, gx + 182, gy + 12, ":", t.text_muted, 1);
        }
    }

    /* recent files */
    {
        int32_t mx = win.x + 252;
        int32_t ry = win.y + 486;
        dtext(&bm, mx, ry, "Recent Files", t.text_primary, 2);
        dtext(&bm, mx + 520, ry + 4, "See All  \u2192", t.accent, 1);
        {
            static const char *names[4] = {
                "DesignSync.fig", "ProjectOverview.pdf",
                "LaunchScreen_V2.png", "LaunchDeck.key"
            };
            static const char *types[4] = { "FIG", "PDF", "PNG", "KEY" };
            static const uint32_t tc[4] = {
                ZD_COLOR_VIOLET, ZD_COLOR_CORAL, ZD_COLOR_ELECTRIC_BLUE,
                ZD_XRGB(0x33, 0x3F, 0x52)
            };
            for (i = 0; i < 4; ++i) {
                int32_t gx = mx + i * 168;
                zd_draw_soft_shadow(&bm, (struct zd_rect){ gx, ry + 34,
                    156, 92 }, 8, 3, 24);
                zd_paint_hero_waves(&bm, (struct zd_rect){ gx, ry + 34,
                    156, 92 }, tc[i],
                    zd_color_lerp(tc[i], 0xFFFFFF, 55),
                    zd_color_lerp(tc[i], 0x000000, 25));
                zd_paint_app_tile_icon(&bm, (struct zd_rect){ gx + 10,
                    ry + 96, 26, 26 }, tc[i], ZD_COLOR_WHITE, ZD_ICON_IMAGE);
                dtext(&bm, gx, ry + 134, names[i], t.text_primary, 1);
                zd_paint_chip(&bm, (struct zd_rect){ gx, ry + 154, 48, 22 },
                              &t, types[i], 0);
                dtext(&bm, gx + 58, ry + 158, "12 mins ago",
                      t.text_muted, 1);
            }
        }
    }

    /* details panel */
    {
        struct zd_rect dp = { win.x + 872, win.y + 58, 248, win.h - 74 };
        zd_draw_fill_round_rect(&bm, dp, 14,
            zd_color_lerp(t.surface, ZD_COLOR_WHITE, 50));
        dtext(&bm, dp.x + dp.w - 30, dp.y + 12, ":", t.text_muted, 1);
        zd_draw_folder3d(&bm, (struct zd_rect){ dp.x + 54, dp.y + 30,
            140, 100 }, ZD_COLOR_ELECTRIC_BLUE);
        dtext(&bm, dp.x + 16, dp.y + 148, "AuraOS UI Kit", t.text_primary, 2);
        dtext(&bm, dp.x + 16, dp.y + 178, "Folder", t.text_muted, 1);
        {
            static const char *k[3] = { "Size", "Items", "Modified" };
            static const char *v[3] = {
                "1.8 GB", "124 items", "Mar 14, 2025"
            };
            for (i = 0; i < 3; ++i) {
                dtext(&bm, dp.x + 16, dp.y + 208 + i * 28, k[i],
                      t.text_muted, 1);
                dtext(&bm, dp.x + 92, dp.y + 208 + i * 28, v[i],
                      t.text_secondary, 1);
            }
        }
        dtext(&bm, dp.x + 16, dp.y + 308, "Tags", t.text_primary, 1);
        zd_paint_chip(&bm, (struct zd_rect){ dp.x + 16, dp.y + 332, 58, 26 },
                      &t, "#wip", 0);
        zd_paint_chip(&bm, (struct zd_rect){ dp.x + 82, dp.y + 332, 74, 26 },
                      &t, "#design", 1);
        zd_paint_chip(&bm, (struct zd_rect){ dp.x + 16, dp.y + 364, 88, 26 },
                      &t, "#auroraOS", 0);
        zd_paint_chip(&bm, (struct zd_rect){ dp.x + 112, dp.y + 364, 62, 26 },
                      &t, "#v1.0", 0);
        dtext(&bm, dp.x + 16, dp.y + 412, "Activity", t.text_primary, 1);
        {
            static const char *acts[3] = {
                "Sophie K. updated 3 files", "Mark D. added a comment",
                "You shared this folder"
            };
            static const char *times[3] = {
                "12 mins ago", "2 hours ago", "1 day ago"
            };
            for (i = 0; i < 3; ++i) {
                int32_t ay = dp.y + 440 + i * 52;
                zd_draw_fill_circle(&bm, dp.x + 30, ay + 12, 13,
                    zd_color_lerp(t.accent, ZD_COLOR_WHITE, 60 + i * 12));
                dtext(&bm, dp.x + 54, ay + 2, acts[i], t.text_secondary, 1);
                dtext(&bm, dp.x + 54, ay + 22, times[i], t.text_muted, 1);
            }
        }
    }

    /* UX: selected card cursor */
    cursor_arrow(&bm, win.x + 320, win.y + 220, t.accent);

    snprintf(path, sizeof(path), "%s/10-file-manager.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_desktop_dark(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 93);
    bloom(&bm, 220, 200, 280, ZD_COLOR_VIOLET, 80);
    bloom(&bm, 1060, 300, 280, ZD_COLOR_SKY, 75);
    bloom(&bm, 640, 620, 260, ZD_COLOR_CORAL, 50);

    /* Dynamic Capsule */
    {
        struct zd_rect cap = { W / 2 - 120, 42, 240, 52 };
        zd_draw_soft_shadow(&bm, cap, 24, 6, 90);
        zd_draw_fill_round_rect(&bm, cap, 26, ZD_XRGB(0x0B, 0x0F, 0x1A));
        dtext(&bm, cap.x + 62, cap.y + 10, "Dynamic Capsule",
              ZD_COLOR_WHITE, 1);
        waveform(&bm, cap.x + 56, cap.y + 28, 130, 18, ZD_COLOR_MINT);
    }

    /* system widget */
    {
        struct zd_rect sw = { 84, 142, 272, 132 };
        card_glow(&bm, sw, t.radius_card, ZD_COLOR_SKY);
        glass_deep(&bm, sw, t.radius_card, ZD_XRGB(0x14, 0x1B, 0x2E), 0);
        dtext(&bm, sw.x + 16, sw.y + 12, "System", t.text_primary, 2);
        zd_icon_draw(&bm, sw.x + sw.w - 26, sw.y + 22, 13, ZD_ICON_CHART,
                     t.text_muted);
        dtext(&bm, sw.x + 16, sw.y + 46, "CPU", t.text_muted, 1);
        dtext(&bm, sw.x + 16, sw.y + 62, "18%", t.text_primary, 2);
        dtext(&bm, sw.x + 148, sw.y + 46, "Memory", t.text_muted, 1);
        dtext(&bm, sw.x + 148, sw.y + 62, "54%", t.text_primary, 2);
        dtext(&bm, sw.x + 16, sw.y + 92, "Disk", t.text_muted, 1);
        dtext(&bm, sw.x + 58, sw.y + 92, "41%", t.text_primary, 1);
        for (i = 0; i < 7; ++i) {
            int32_t bh = 8 + ((i * 11 + i * i) % 26);
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ sw.x + 116 + i * 9,
                sw.y + 112 - bh, 5, bh }, 2,
                i % 3 == 0 ? ZD_COLOR_MINT : i % 3 == 1 ? ZD_COLOR_SKY :
                ZD_COLOR_CORAL);
        }
        for (i = 0; i < 7; ++i) {
            int32_t bh = 8 + ((i * 13 + i * i * 3) % 26);
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ sw.x + 208 + i * 9,
                sw.y + 112 - bh, 5, bh }, 2,
                i % 2 ? ZD_COLOR_CORAL : ZD_COLOR_VIOLET);
        }
    }

    /* calendar widget */
    {
        struct zd_rect cw = { 84, 292, 272, 288 };
        zd_paint_glass(&bm, cw, &t, t.radius_card);
        dtext(&bm, cw.x + 16, cw.y + 14, "April 2025", t.text_primary, 2);
        dtext(&bm, cw.x + cw.w - 32, cw.y + 18, ":", t.text_muted, 1);
        dtext(&bm, cw.x + 16, cw.y + 48,
              "Su   Mo   Tu   We   Th   Fr   Sa", t.text_muted, 1);
        for (i = 0; i < 30; ++i) {
            int32_t col = (i + 1) % 7, row = (i + 1) / 7;
            int32_t cx = cw.x + 26 + col * 36, cy = cw.y + 84 + row * 36;
            if (i + 1 == 21) {
                zd_draw_blend_circle(&bm, cx, cy - 4, 15,
                                     ZD_COLOR_MINT, 110);
                zd_draw_ring(&bm, cx, cy - 4, 13, 3, ZD_COLOR_MINT);
            }
            {
                char d4[4];
                if (i + 1 < 10) {
                    d4[0] = (char)('0' + i + 1);
                    d4[1] = 0;
                } else {
                    d4[0] = (char)('0' + (i + 1) / 10);
                    d4[1] = (char)('0' + (i + 1) % 10);
                    d4[2] = 0;
                }
                dtext(&bm, cx - (i + 1 < 10 ? 4 : 8), cy - 10, d4,
                      i + 1 == 21 ? ZD_COLOR_MINT : t.text_secondary, 1);
            }
        }
    }

    /* music window */
    {
        struct zd_rect win = { 396, 138, 482, 456 };
        card_glow(&bm, win, t.radius_card, ZD_COLOR_CORAL);
        glass_deep(&bm, win, t.radius_card, ZD_XRGB(0x14, 0x1B, 0x2E), 0);
        zd_draw_fill_circle(&bm, win.x + 18, win.y + 18, 6, ZD_COLOR_CORAL);
        zd_draw_fill_circle(&bm, win.x + 38, win.y + 18, 6,
                            ZD_XRGB(0xFB, 0xBF, 0x73));
        zd_draw_fill_circle(&bm, win.x + 58, win.y + 18, 6, ZD_COLOR_MINT);
        zd_draw_gradient_round_rect(&bm, (struct zd_rect){ win.x + 20,
            win.y + 46, 92, 92 }, 16, ZD_COLOR_MINT, ZD_COLOR_VIOLET, 1,
            255);
        dtext(&bm, win.x + 128, win.y + 58, "Aurora Skies", t.text_primary, 4);
        dtext(&bm, win.x + 128, win.y + 98, "Neon Horizon - 2026",
              t.text_secondary, 1);
        zd_paint_pill_button(&bm, (struct zd_rect){ win.x + win.w - 62,
            win.y + 52, 44, 44 }, &t, ">", 1);
        waveform(&bm, win.x + 20, win.y + 158, 442, 56, ZD_COLOR_SKY);
        waveform(&bm, win.x + 150, win.y + 158, 312, 56, ZD_COLOR_CORAL);
        waveform(&bm, win.x + 280, win.y + 158, 182, 56,
                 ZD_XRGB(0xFB, 0xBF, 0x73));
        dtext(&bm, win.x + 20, win.y + 232, "1:24", t.text_secondary, 1);
        zd_paint_slider(&bm, (struct zd_rect){ win.x + 62, win.y + 234,
            330, 10 }, &t, 122, ZD_COLOR_MINT);
        dtext(&bm, win.x + 412, win.y + 232, "3:47", t.text_secondary, 1);
        /* transport */
        zd_draw_fill_triangle(&bm, win.x + 172, win.y + 262, win.x + 172,
            win.y + 286, win.x + 190, win.y + 274, t.text_secondary);
        zd_paint_pill_button(&bm, (struct zd_rect){ win.x + 210,
            win.y + 254, 58, 40 }, &t, ">", 1);
        zd_draw_fill_triangle(&bm, win.x + 288, win.y + 262, win.x + 288,
            win.y + 286, win.x + 306, win.y + 274, t.text_secondary);
        zd_icon_draw(&bm, win.x + 340, win.y + 274, 15, ZD_ICON_SPARKLE,
                     t.text_secondary);
        /* playlist */
        {
            static const char *names[3] = {
                "Midnight Drive", "Glass Cities", "Slow Orbit"
            };
            for (i = 0; i < 3; ++i) {
                int32_t ry = win.y + 312 + i * 44;
                if (i == 0)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 14,
                        ry, win.w - 28, 38 }, 12,
                        zd_color_lerp(t.success, 0x000000, 72));
                zd_draw_fill_circle(&bm, win.x + 32, ry + 19, 6,
                    i == 0 ? ZD_COLOR_MINT : ZD_COLOR_VIOLET);
                dtext(&bm, win.x + 52, ry + 12, names[i],
                      i == 0 ? ZD_COLOR_MINT : t.text_secondary, 1);
                dtext(&bm, win.x + win.w - 44, ry + 10, ":",
                      t.text_muted, 1);
            }
        }
    }

    /* notes window */
    {
        struct zd_rect win = { 912, 138, 280, 456 };
        card_glow(&bm, win, t.radius_card, ZD_COLOR_VIOLET);
        glass_deep(&bm, win, t.radius_card, ZD_XRGB(0x14, 0x1B, 0x2E), 0);
        zd_draw_fill_circle(&bm, win.x + 18, win.y + 18, 6, ZD_COLOR_CORAL);
        zd_draw_fill_circle(&bm, win.x + 38, win.y + 18, 6,
                            ZD_XRGB(0xFB, 0xBF, 0x73));
        zd_draw_fill_circle(&bm, win.x + 58, win.y + 18, 6, ZD_COLOR_MINT);
        {
            static const char *items[4] = {
                "Design review", "Sprint notes", "Ideas", "Reading list"
            };
            for (i = 0; i < 4; ++i) {
                int32_t iy = win.y + 54 + i * 84;
                zd_draw_fill_circle(&bm, win.x + 24, iy + 8, 5,
                    i == 0 ? ZD_COLOR_VIOLET :
                    zd_color_lerp(t.text_muted, t.surface, 40));
                dtext(&bm, win.x + 42, iy, items[i],
                      i == 0 ? ZD_COLOR_VIOLET : t.text_secondary, 1);
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 20,
                    iy + 28, 180, 8 }, 4,
                    zd_color_lerp(t.text_muted, t.surface, i == 0 ? 20 : 55));
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 20,
                    iy + 46, 130, 8 }, 4,
                    zd_color_lerp(t.text_muted, t.surface, 55));
                if (i == 0)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 20,
                        iy + 28, 100, 8 }, 4, ZD_COLOR_VIOLET);
            }
        }
        zd_paint_pill_button(&bm, (struct zd_rect){ win.x + 20,
            win.y + win.h - 58, win.w - 40, 42 }, &t, "Ask ZERO AI", 1);
    }

    /* dock */
    {
        struct zd_rect dock = { 240, 636, 800, 68 };
        zd_draw_soft_shadow(&bm, dock, 24, 8, 70);
        zd_draw_blend_round_rect(&bm, dock, 22, ZD_XRGB(0x11, 0x18, 0x2C),
                                 235);
        zd_draw_stroke_round_rect(&bm, dock, 22, 1, ZD_XRGB(0x33, 0x41, 0x60));
        for (i = 0; i < 5; ++i) {
            static const uint32_t dc[5] = {
                ZD_COLOR_VIOLET, ZD_COLOR_SKY, ZD_COLOR_ELECTRIC_BLUE,
                ZD_XRGB(0x33, 0x3F, 0x52), ZD_COLOR_CORAL
            };
            zd_paint_app_tile_icon(&bm, (struct zd_rect){ dock.x + 12 +
                i * 48, dock.y + 10, 40, 40 },
                dc[i], zd_color_lerp(dc[i], 0xFFFFFF, 62),
                i == 0 ? ZD_ICON_SPARKLE : i == 1 ? ZD_ICON_FOLDER :
                i == 2 ? ZD_ICON_IMAGE : i == 3 ? ZD_ICON_PLAY :
                ZD_ICON_MUSIC);
        }
        zd_paint_search_pill(&bm, (struct zd_rect){ dock.x + 262,
            dock.y + 14, 200, 40 }, &t, "Search...");
        zd_paint_chip(&bm, (struct zd_rect){ dock.x + 474, dock.y + 18,
            130, 32 }, &t, "Aurora Skies", 1);
        zd_paint_pill_button(&bm, (struct zd_rect){ dock.x + 616,
            dock.y + 18, 44, 32 }, &t, ">", 1);
        zd_icon_draw(&bm, dock.x + 684, dock.y + 34, 14, ZD_ICON_WIFI,
                     t.text_secondary);
        dtext(&bm, dock.x + 712, dock.y + 26, "10:24", t.text_primary, 2);
    }

    /* UX: cursor + tooltip */
    ux_tooltip(&bm, 520, 622, "Midnight Drive");
    cursor_arrow(&bm, 640, 420, t.accent);

    snprintf(path, sizeof(path), "%s/11-desktop-dark.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_tablet(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 31);
    bloom(&bm, 220, 160, 280, ZD_COLOR_VIOLET, 85);
    bloom(&bm, 1060, 220, 260, ZD_COLOR_SKY, 80);
    bloom(&bm, 640, 640, 280, ZD_XRGB(0xFB, 0xBF, 0x73), 50);

    /* focus capsule */
    {
        struct zd_rect cap = { W / 2 - 100, 24, 200, 48 };
        zd_draw_soft_shadow(&bm, cap, 22, 5, 80);
        zd_draw_fill_round_rect(&bm, cap, 24, ZD_XRGB(0x0B, 0x0F, 0x1A));
        zd_draw_fill_circle(&bm, cap.x + 30, cap.y + 24, 13, ZD_COLOR_WHITE);
        zd_icon_draw(&bm, cap.x + 30, cap.y + 24, 11, ZD_ICON_CHECK,
                     ZD_XRGB(0x0B, 0x0F, 0x1A));
        dtext(&bm, cap.x + 56, cap.y + 16, "Focus 24:12", ZD_COLOR_WHITE, 2);
    }

    /* notes window */
    {
        struct zd_rect win = { 40, 96, 580, 500 };
        card_glow(&bm, win, 22, ZD_COLOR_VIOLET);
        glass_deep(&bm, win, 20, ZD_COLOR_WHITE, 1);
        {
            static const uint32_t dots[4] = {
                ZD_COLOR_MINT, ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL,
                ZD_COLOR_ELECTRIC_BLUE
            };
            for (i = 0; i < 4; ++i)
                zd_draw_fill_circle(&bm, win.x + win.w - 30 - i * 24,
                    win.y + 24, 7, dots[i]);
        }
        dtext(&bm, win.x + 24, win.y + 18, "Notes", t.text_primary, 4);
        /* toolbar buttons */
        {
            static const uint32_t tb[5] = {
                ZD_COLOR_VIOLET, ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL,
                ZD_COLOR_CORAL, ZD_COLOR_ELECTRIC_BLUE
            };
            for (i = 0; i < 5; ++i) {
                struct zd_rect b = { win.x + 24 + i * 106, win.y + 82,
                                     96, 44 };
                zd_draw_fill_round_rect(&bm, b, 18,
                    zd_color_lerp(tb[i], ZD_COLOR_WHITE, 78));
                zd_icon_draw(&bm, b.x + 48, b.y + 22, 15,
                    i == 0 ? ZD_ICON_SPARKLE : i == 1 ? ZD_ICON_CHECK :
                    i == 2 ? ZD_ICON_FOLDER : i == 3 ? ZD_ICON_SEARCH :
                    ZD_ICON_LOCK,
                    zd_color_lerp(tb[i], 0x000000, 35));
            }
        }
        /* sketch: loops + flowing pen curve + arrowhead */
        {
            int32_t sx = win.x + 90, sy = win.y + 180;
            int32_t j;
            for (i = 0; i < 3; ++i)
                zd_draw_ring(&bm, sx + i * 26, sy + i * 22, 42 - i * 6, 3,
                             ZD_COLOR_VIOLET);
            /* long swoosh: parametric-ish curve via step chain */
            for (j = 0; j <= 60; ++j) {
                int32_t px = sx + 60 + j * 5;
                int32_t py = sy + 84 - (j * j) / 42;
                zd_draw_fill_circle(&bm, px, py, 2, ZD_COLOR_VIOLET);
            }
            /* return swoosh under */
            for (j = 0; j <= 44; ++j) {
                int32_t px = sx + 70 + j * 6;
                int32_t py = sy + 96 - (j * j) / 60;
                zd_draw_fill_circle(&bm, px, py, 2, ZD_COLOR_VIOLET);
            }
            /* arrowhead at the tip */
            zd_draw_fill_triangle(&bm, sx + 360, sy + 6, sx + 336, sy + 4,
                sx + 352, sy + 28, ZD_COLOR_VIOLET);
        }
        for (i = 0; i < 5; ++i)
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 60,
                win.y + 340 + i * 26, i == 4 ? 300 : 470, 12 }, 6,
                zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 45));
    }

    /* reader window */
    {
        struct zd_rect win = { 650, 96, 590, 500 };
        card_glow(&bm, win, 22, ZD_COLOR_SKY);
        glass_deep(&bm, win, 20, ZD_COLOR_WHITE, 1);
        {
            static const uint32_t dots[4] = {
                ZD_COLOR_MINT, ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL,
                ZD_COLOR_ELECTRIC_BLUE
            };
            for (i = 0; i < 4; ++i)
                zd_draw_fill_circle(&bm, win.x + win.w - 30 - i * 24,
                    win.y + 24, 7, dots[i]);
        }
        dtext(&bm, win.x + 24, win.y + 18, "Reader", t.text_primary, 4);
        /* page thumbnails */
        {
            struct zd_rect strip = { win.x + 16, win.y + 82, win.w - 32, 96 };
            zd_draw_fill_round_rect(&bm, strip, 14,
                zd_color_lerp(t.surface, ZD_COLOR_WHITE, 40));
            for (i = 0; i < 6; ++i) {
                struct zd_rect pg = { strip.x + 14 + i * 92, strip.y + 12,
                                      80, 72 };
                if (i == 3)
                    zd_draw_stroke_round_rect(&bm,
                        (struct zd_rect){ pg.x - 3, pg.y - 3, pg.w + 6,
                            pg.h + 6 }, 8, 2, t.accent);
                zd_draw_fill_round_rect(&bm, pg, 6, ZD_COLOR_WHITE);
                for (int j = 0; j < 4; ++j)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ pg.x + 10,
                        pg.y + 12 + j * 14, 60, 6 }, 3,
                        zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 55));
            }
        }
        dtext(&bm, win.x + 36, win.y + 208, "Chapter 3 - ZERO Material",
              t.text_primary, 2);
        for (i = 0; i < 5; ++i) {
            if (i == 2)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 36,
                    win.y + 252 + i * 30, 380, 12 }, 6, ZD_COLOR_VIOLET);
            else
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 36,
                    win.y + 252 + i * 30, i == 4 ? 220 : 470, 12 }, 6,
                    zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 45));
        }
    }

    /* dock */
    {
        struct zd_rect dock = { 170, 620, 940, 72 };
        zd_draw_soft_shadow(&bm, dock, 26, 8, 50);
        zd_draw_blend_round_rect(&bm, dock, 26, ZD_COLOR_WHITE, 235);
        dtext(&bm, dock.x + 28, dock.y + 28, "Search", t.text_muted, 1);
        for (i = 0; i < 7; ++i) {
            static const uint32_t dc[7] = {
                ZD_COLOR_MINT, ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL,
                ZD_COLOR_VIOLET, ZD_COLOR_CORAL, ZD_COLOR_ELECTRIC_BLUE,
                ZD_XRGB(0xFB, 0xBF, 0x73)
            };
            zd_paint_app_tile_icon(&bm, (struct zd_rect){ dock.x + 150 +
                i * 72, dock.y + 10, 52, 52 },
                dc[i], ZD_COLOR_WHITE,
                i == 0 ? ZD_ICON_HOME : i == 1 ? ZD_ICON_FOLDER :
                i == 2 ? ZD_ICON_SEARCH : i == 3 ? ZD_ICON_SPARKLE :
                i == 4 ? ZD_ICON_SPARKLE : i == 5 ? ZD_ICON_DOWNLOAD :
                ZD_ICON_GEAR);
        }
    }
    /* home indicator */
    zd_draw_fill_round_rect(&bm, (struct zd_rect){ W / 2 - 70, 702, 140,
        6 }, 3, ZD_XRGB(0x1E, 0x29, 0x3B));

    /* UX: touch ripple */
    ux_touch(&bm, 940, 320, t.accent);

    snprintf(path, sizeof(path), "%s/12-tablet-mode.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_game(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    char path[512];
    int i;

    /* deep space scene */
    zd_paint_wallpaper(&bm, &t, 77);
    bloom(&bm, 300, 240, 300, ZD_COLOR_VIOLET, 75);
    bloom(&bm, 1000, 400, 300, ZD_COLOR_SKY, 70);
    bloom(&bm, 640, 620, 260, ZD_COLOR_MINT, 45);
    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 0, 0, W, H }, 0,
                             ZD_XRGB(0x04, 0x06, 0x12), 120);
    zd_draw_blend_circle(&bm, 340, 300, 120, ZD_COLOR_VIOLET, 40);
    zd_draw_blend_circle(&bm, 950, 420, 150, ZD_COLOR_SKY, 32);
    zd_draw_blend_circle(&bm, 640, 200, 60, ZD_COLOR_MINT, 36);

    /* particle streams (3 diagonal trails) */
    {
        static const uint32_t pc[3] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_MINT, ZD_COLOR_CORAL
        };
        int32_t j;
        for (i = 0; i < 3; ++i) {
            for (j = 0; j < 34; ++j) {
                int32_t px = 220 + j * 30 + i * 26;
                int32_t py = 500 - j * 12 + i * 46;
                if (px < W - 20 && py > 90)
                    zd_draw_blend_circle(&bm, px, py, 3 + (j % 3),
                        pc[i], 190);
            }
        }
    }

    /* game mode HUD card */
    {
        struct zd_rect hud = { 30, 26, 320, 356 };
        card_glow(&bm, hud, 18, ZD_COLOR_MINT);
        zd_draw_gradient_round_rect(&bm, hud, 18, ZD_XRGB(0x10, 0x1A, 0x2A),
            ZD_XRGB(0x08, 0x0E, 0x1A), 0, 238);
        zd_draw_stroke_round_rect(&bm, hud, 18, 1,
            zd_color_lerp(t.success, 0x000000, 55));
        zd_icon_draw(&bm, hud.x + 34, hud.y + 30, 16, ZD_ICON_PLAY,
                     t.success);
        dtext(&bm, hud.x + 58, hud.y + 22, "Game Mode", ZD_COLOR_WHITE, 2);
        dtext(&bm, hud.x + hud.w - 34, hud.y + 22, ":", t.text_muted, 1);
        textf(&bm, hud.x + 22, hud.y + 58, t.success, 4, "144");
        dtext(&bm, hud.x + 148, hud.y + 72, "FPS", ZD_COLOR_WHITE, 2);
        dtext(&bm, hud.x + 202, hud.y + 76, "+12", t.success, 1);
        /* temps */
        zd_icon_draw(&bm, hud.x + 38, hud.y + 148, 15, ZD_ICON_CHIP,
                     t.text_secondary);
        dtext(&bm, hud.x + 60, hud.y + 132, "CPU", t.text_muted, 1);
        dtext(&bm, hud.x + 60, hud.y + 150, "62C", ZD_COLOR_WHITE, 2);
        zd_icon_draw(&bm, hud.x + 176, hud.y + 148, 15, ZD_ICON_CHIP,
                     t.text_secondary);
        dtext(&bm, hud.x + 198, hud.y + 132, "GPU", t.text_muted, 1);
        dtext(&bm, hud.x + 198, hud.y + 150, "71C", ZD_COLOR_WHITE, 2);
        dtext(&bm, hud.x + 22, hud.y + 192, "8.2 ms", ZD_COLOR_WHITE, 2);
        dtext(&bm, hud.x + 108, hud.y + 198, "frame time", t.text_muted, 1);
        /* histogram */
        for (i = 0; i < 20; ++i) {
            int32_t bh = 10 + ((i * 17 + i * i * 5) % 52);
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ hud.x + 22 +
                i * 14, hud.y + 300 - bh, 8, bh }, 3,
                i == 15 ? ZD_COLOR_WHITE :
                zd_color_lerp(t.success, 0x001122, 25));
        }
    }

    /* REC pill */
    {
        struct zd_rect rec = { W / 2 - 170, 28, 340, 48 };
        zd_draw_blend_round_rect(&bm, rec, 24, ZD_XRGB(0x10, 0x14, 0x22),
                                 225);
        zd_draw_stroke_round_rect(&bm, rec, 24, 1,
            zd_color_lerp(ZD_COLOR_CORAL, 0x000000, 45));
        zd_draw_fill_circle(&bm, rec.x + 32, rec.y + 24, 8, ZD_COLOR_CORAL);
        dtext(&bm, rec.x + 50, rec.y + 17, "REC", ZD_COLOR_CORAL, 2);
        dtext(&bm, rec.x + 118, rec.y + 17, "00:42", ZD_COLOR_WHITE, 2);
        dtext(&bm, rec.x + 218, rec.y + 17, "|", t.text_muted, 2);
        dtext(&bm, rec.x + 244, rec.y + 19, "1080p60", t.text_secondary, 1);
    }

    /* controller pill */
    {
        struct zd_rect cp = { W - 400, 28, 372, 48 };
        zd_draw_blend_round_rect(&bm, cp, 24, ZD_XRGB(0x10, 0x14, 0x22),
                                 225);
        zd_draw_stroke_round_rect(&bm, cp, 24, 1,
            zd_color_lerp(t.success, 0x000000, 45));
        zd_icon_draw(&bm, cp.x + 32, cp.y + 24, 15, ZD_ICON_PLAY,
                     ZD_COLOR_WHITE);
        dtext(&bm, cp.x + 56, cp.y + 17, "Controller  -  76% battery",
              ZD_COLOR_WHITE, 1);
        zd_icon_draw(&bm, cp.x + 308, cp.y + 24, 14, ZD_ICON_BATTERY,
                     t.text_secondary);
        zd_draw_fill_circle(&bm, cp.x + 344, cp.y + 24, 13, t.success);
        zd_icon_draw(&bm, cp.x + 344, cp.y + 24, 10, ZD_ICON_CHECK,
                     ZD_COLOR_WHITE);
    }

    /* bottom bar */
    {
        struct zd_rect bar = { 200, 636, 880, 72 };
        card_glow(&bm, bar, 26, ZD_COLOR_ELECTRIC_BLUE);
        zd_draw_blend_round_rect(&bm, bar, 26, ZD_XRGB(0x10, 0x16, 0x26),
                                 230);
        zd_draw_stroke_round_rect(&bm, bar, 26, 1, ZD_XRGB(0x33, 0x41, 0x60));
        {
            static const char *pr[3] = { "Eco", "Balanced", "Turbo" };
            for (i = 0; i < 3; ++i) {
                struct zd_rect s = { bar.x + 18 + i * 130, bar.y + 16,
                                     122, 40 };
                if (i == 2) {
                    zd_draw_fill_round_rect(&bm, s, 20, t.accent);
                    zd_draw_stroke_round_rect(&bm, s, 20, 1,
                        zd_color_lerp(t.accent, 0xFFFFFF, 55));
                }
                dtext(&bm, s.x + 26, s.y + 13, pr[i],
                      i == 2 ? ZD_COLOR_WHITE : t.text_secondary, 1);
            }
        }
        zd_paint_app_tile_icon(&bm, (struct zd_rect){ bar.x + 432,
            bar.y + 12, 48, 48 }, ZD_COLOR_ELECTRIC_BLUE,
            zd_color_lerp(ZD_COLOR_ELECTRIC_BLUE, 0xFFFFFF, 55),
            ZD_ICON_FOLDER);
        zd_paint_app_tile_icon(&bm, (struct zd_rect){ bar.x + 492,
            bar.y + 12, 48, 48 }, ZD_COLOR_CORAL,
            zd_color_lerp(ZD_COLOR_CORAL, 0xFFFFFF, 55), ZD_ICON_PLAY);
        zd_paint_app_tile_icon(&bm, (struct zd_rect){ bar.x + 552,
            bar.y + 12, 48, 48 }, ZD_COLOR_MINT,
            zd_color_lerp(ZD_COLOR_MINT, 0xFFFFFF, 55), ZD_ICON_SPARKLE);
        /* Capture (pressed UX state) */
        {
            struct zd_rect cap = { bar.x + 636, bar.y + 14, 212, 44 };
            zd_draw_gradient_round_rect(&bm, cap, 22, ZD_COLOR_VIOLET,
                ZD_COLOR_ELECTRIC_BLUE, 0, 255);
            zd_draw_blend_round_rect(&bm, cap, 22, 0x000000, 55);
            zd_icon_draw(&bm, cap.x + 34, cap.y + 22, 15, ZD_ICON_IMAGE,
                         ZD_COLOR_WHITE);
            dtext(&bm, cap.x + 62, cap.y + 15, "Capture", ZD_COLOR_WHITE, 2);
        }
    }

    /* corner status */
    zd_draw_fill_circle(&bm, 24, 692, 5, t.success);
    dtext(&bm, 38, 686, "GPU  71C", t.text_secondary, 1);
    dtext(&bm, W - 130, 686, "Ping 12 ms", t.text_secondary, 1);

    snprintf(path, sizeof(path), "%s/13-game-mode.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_music_capsule(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 62);
    bloom(&bm, 220, 180, 280, ZD_COLOR_VIOLET, 85);
    bloom(&bm, 1080, 240, 260, ZD_COLOR_SKY, 80);
    bloom(&bm, 620, 640, 280, ZD_COLOR_CORAL, 55);

    /* music window */
    {
        struct zd_rect win = { 30, 24, 620, 620 };
        card_glow(&bm, win, 22, ZD_COLOR_VIOLET);
        glass_deep(&bm, win, 20, ZD_COLOR_WHITE, 1);
        zd_draw_fill_circle(&bm, win.x + 22, win.y + 24, 6, ZD_COLOR_CORAL);
        zd_draw_fill_circle(&bm, win.x + 44, win.y + 24, 6,
                            ZD_XRGB(0xFB, 0xBF, 0x73));
        zd_draw_fill_circle(&bm, win.x + 66, win.y + 24, 6, ZD_COLOR_MINT);
        dtext(&bm, win.x + 92, win.y + 15, "Music", t.text_primary, 4);
        dtext(&bm, win.x + win.w - 90, win.y + 14, "_  []  x",
              t.text_secondary, 1);
        /* album art */
        zd_draw_gradient_round_rect(&bm, (struct zd_rect){ win.x + 24,
            win.y + 76, 180, 180 }, 18, ZD_COLOR_VIOLET, ZD_COLOR_SKY, 1,
            255);
        zd_draw_blend_circle(&bm, win.x + 114, win.y + 166, 34,
                             ZD_XRGB(0xFB, 0xBF, 0x73), 180);
        dtext(&bm, win.x + 232, win.y + 84, "Aurora Skies", t.text_primary, 4);
        dtext(&bm, win.x + 232, win.y + 132, "Neon Horizon - 2026",
              t.text_secondary, 1);
        waveform(&bm, win.x + 232, win.y + 168, 356, 52, ZD_COLOR_VIOLET);
        waveform(&bm, win.x + 320, win.y + 168, 268, 52, ZD_COLOR_SKY);
        zd_paint_slider(&bm, (struct zd_rect){ win.x + 232, win.y + 238,
            250, 10 }, &t, 160, ZD_COLOR_VIOLET);
        dtext(&bm, win.x + 496, win.y + 234, "1:58 / 3:47",
              t.text_secondary, 1);
        /* transport */
        zd_draw_fill_circle(&bm, win.x + 296, win.y + 300, 26,
            zd_color_lerp(t.accent, ZD_COLOR_WHITE, 62));
        zd_draw_fill_triangle(&bm, win.x + 306, win.y + 288, win.x + 306,
            win.y + 312, win.x + 288, win.y + 300, ZD_COLOR_WHITE);
        zd_draw_fill_circle(&bm, win.x + 380, win.y + 300, 36, t.accent);
        zd_draw_fill_circle(&bm, win.x + 380, win.y + 300, 30,
            ZD_COLOR_CORAL);
        zd_draw_fill_triangle(&bm, win.x + 370, win.y + 284, win.x + 370,
            win.y + 316, win.x + 398, win.y + 300, ZD_COLOR_WHITE);
        zd_draw_fill_circle(&bm, win.x + 464, win.y + 300, 26,
            zd_color_lerp(t.accent_alt, ZD_COLOR_WHITE, 55));
        zd_icon_draw(&bm, win.x + 464, win.y + 300, 15, ZD_ICON_SPARKLE,
                     ZD_COLOR_WHITE);
        /* playlist */
        {
            static const char *names[5] = {
                "Midnight Drive", "Glass Cities", "Slow Orbit",
                "Paper Planes", "Afterglow"
            };
            static const char *times[5] = {
                "3:47", "4:12", "3:20", "4:05", "3:31"
            };
            static const uint32_t tc[5] = {
                ZD_COLOR_VIOLET, ZD_COLOR_MINT, ZD_COLOR_ELECTRIC_BLUE,
                ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_CORAL
            };
            for (i = 0; i < 5; ++i) {
                int32_t ry = win.y + 356 + i * 50;
                if (i == 0) {
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ win.x + 16,
                        ry, win.w - 32, 44 }, 14,
                        zd_color_lerp(t.accent, ZD_COLOR_WHITE, 82));
                    zd_draw_stroke_round_rect(&bm, (struct zd_rect){ win.x + 16,
                        ry, win.w - 32, 44 }, 14, 1, t.accent);
                }
                zd_draw_fill_circle(&bm, win.x + 38, ry + 22, 8, tc[i]);
                dtext(&bm, win.x + 62, ry + 15, names[i],
                      i == 0 ? t.accent : t.text_primary, 2);
                dtext(&bm, win.x + win.w - 116, ry + 16, times[i],
                      t.text_secondary, 1);
                if (i == 0)
                    waveform(&bm, win.x + win.w - 60, ry + 10, 32, 22,
                             t.accent);
            }
        }
    }

    /* dynamic capsule panel */
    {
        struct zd_rect pnl = { 668, 24, 582, 620 };
        card_glow(&bm, pnl, 22, ZD_COLOR_SKY);
        glass_deep(&bm, pnl, 20, ZD_COLOR_WHITE, 1);
        dtext(&bm, pnl.x + 24, pnl.y + 18, "Dynamic Capsule",
              t.text_primary, 4);
        dtext(&bm, pnl.x + 24, pnl.y + 58,
              "Event states - idle renders nothing", t.text_secondary, 1);
        {
            for (i = 0; i < 5; ++i) {
                int32_t cy = pnl.y + 96 + i * 104;
                struct zd_rect cap = { pnl.x + 24, cy, pnl.w - 48, 62 };
                bloom(&bm, cap.x + cap.w / 2, cap.y + 31, 90,
                      ZD_COLOR_VIOLET, 40);
                zd_draw_soft_shadow(&bm, cap, 24, 5, 60);
                zd_draw_fill_round_rect(&bm, cap, 31,
                    ZD_XRGB(0x0B, 0x0F, 0x1A));
                if (i == 0) {
                    zd_draw_gradient_round_rect(&bm, (struct zd_rect){
                        cap.x + 10, cap.y + 11, 40, 40 }, 12,
                        ZD_COLOR_CORAL, ZD_COLOR_VIOLET, 1, 255);
                    zd_icon_draw(&bm, cap.x + 30, cap.y + 31, 13,
                        ZD_ICON_MUSIC, ZD_COLOR_WHITE);
                    waveform(&bm, cap.x + 66, cap.y + 16, 300, 30,
                             ZD_COLOR_SKY);
                    waveform(&bm, cap.x + 150, cap.y + 16, 216, 30,
                             ZD_COLOR_CORAL);
                    zd_draw_fill_triangle(&bm, cap.x + cap.w - 42,
                        cap.y + 21, cap.x + cap.w - 42, cap.y + 41,
                        cap.x + cap.w - 24, cap.y + 31, ZD_COLOR_WHITE);
                } else if (i == 1) {
                    zd_draw_fill_circle(&bm, cap.x + 30, cap.y + 31, 20,
                                        ZD_COLOR_MINT);
                    zd_icon_draw(&bm, cap.x + 30, cap.y + 31, 13,
                        ZD_ICON_DOWNLOAD, ZD_COLOR_WHITE);
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ cap.x + 66,
                        cap.y + 26, 330, 12 }, 6,
                        zd_color_lerp(ZD_COLOR_MINT, 0x000000, 82));
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ cap.x + 66,
                        cap.y + 26, 198, 12 }, 6, ZD_COLOR_MINT);
                    dtext(&bm, cap.x + cap.w - 74, cap.y + 24, "60%",
                          ZD_COLOR_WHITE, 1);
                } else if (i == 2) {
                    zd_draw_fill_circle(&bm, cap.x + 30, cap.y + 31, 20,
                                        ZD_COLOR_WHITE);
                    zd_icon_draw(&bm, cap.x + 30, cap.y + 31, 13,
                        ZD_ICON_CHECK, ZD_XRGB(0x0B, 0x0F, 0x1A));
                    dtext(&bm, cap.x + 68, cap.y + 18, "12:30",
                          ZD_COLOR_WHITE, 4);
                    dtext(&bm, cap.x + cap.w - 66, cap.y + 24, "-1h",
                          t.text_secondary, 1);
                } else if (i == 3) {
                    zd_draw_fill_circle(&bm, cap.x + 30, cap.y + 31, 17,
                                        ZD_COLOR_ELECTRIC_BLUE);
                    dtext(&bm, cap.x + 68, cap.y + 18, "Aarav",
                          ZD_COLOR_WHITE, 4);
                    dtext(&bm, cap.x + cap.w - 88, cap.y + 24, "02:14",
                          ZD_COLOR_WHITE, 1);
                } else {
                    zd_icon_draw(&bm, cap.x + 30, cap.y + 31, 17,
                        ZD_ICON_SPARKLE, ZD_COLOR_VIOLET);
                    dtext(&bm, cap.x + 62, cap.y + 24,
                          "Summarizing 3 files", ZD_COLOR_WHITE, 2);
                }
                {
                    static const char *lab[5] = {
                        "music", "download", "timer", "call", "ai task"
                    };
                    int32_t lw = (int32_t)(strlen(lab[i]) * 7) / 2;
                    dtext(&bm, cap.x + cap.w / 2 - lw, cap.y + cap.h + 8,
                          lab[i], t.text_muted, 1);
                }
            }
        }
    }

    /* dock */
    {
        struct zd_rect dock = { 140, 656, 1000, 56 };
        zd_draw_soft_shadow(&bm, dock, 24, 8, 60);
        zd_draw_blend_round_rect(&bm, dock, 24, ZD_COLOR_WHITE, 235);
        for (i = 0; i < 5; ++i) {
            static const uint32_t dc[5] = {
                ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET, ZD_COLOR_MINT,
                ZD_COLOR_CORAL, ZD_XRGB(0x64, 0x74, 0x8B)
            };
            zd_paint_app_tile_icon(&bm, (struct zd_rect){ dock.x + 12 +
                i * 50, dock.y + 8, 40, 40 }, dc[i],
                zd_color_lerp(dc[i], 0xFFFFFF, 62),
                i == 0 ? ZD_ICON_HOME : i == 1 ? ZD_ICON_SPARKLE :
                i == 2 ? ZD_ICON_MUSIC : i == 3 ? ZD_ICON_IMAGE :
                ZD_ICON_GEAR);
        }
        zd_paint_search_pill(&bm, (struct zd_rect){ dock.x + 272,
            dock.y + 8, 190, 40 }, &t, "Search...");
        zd_draw_gradient_round_rect(&bm, (struct zd_rect){ dock.x + 478,
            dock.y + 8, 40, 40 }, 10, ZD_COLOR_SKY, ZD_COLOR_VIOLET, 1, 255);
        dtext(&bm, dock.x + 528, dock.y + 10, "Aurora Skies",
              t.text_primary, 1);
        dtext(&bm, dock.x + 528, dock.y + 28, "Neon Horizon",
              t.text_muted, 1);
        zd_draw_fill_triangle(&bm, dock.x + 700, dock.y + 16, dock.x + 700,
            dock.y + 38, dock.x + 720, dock.y + 27, t.accent);
        zd_icon_draw(&bm, dock.x + 760, dock.y + 28, 14, ZD_ICON_WIFI,
                     t.text_secondary);
        zd_icon_draw(&bm, dock.x + 792, dock.y + 28, 14, ZD_ICON_BATTERY,
                     t.text_secondary);
        dtext(&bm, dock.x + 830, dock.y + 19, "10:24", t.text_primary, 2);
    }

    /* UX: cursor on play */
    cursor_arrow(&bm, 410, 330, t.accent);

    snprintf(path, sizeof(path), "%s/14-music-capsule.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_ai(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 24);
    bloom(&bm, 220, 180, 280, ZD_COLOR_SKY, 85);
    bloom(&bm, 1080, 240, 260, ZD_COLOR_VIOLET, 80);
    bloom(&bm, 640, 660, 280, ZD_COLOR_ELECTRIC_BLUE, 55);

    /* top AI capsule */
    {
        struct zd_rect cap = { W / 2 - 180, 18, 360, 46 };
        zd_draw_soft_shadow(&bm, cap, 23, 5, 70);
        zd_draw_fill_round_rect(&bm, cap, 23, ZD_XRGB(0x0B, 0x0F, 0x1A));
        zd_icon_draw(&bm, cap.x + 32, cap.y + 23, 15, ZD_ICON_SPARKLE,
                     ZD_COLOR_VIOLET);
        dtext(&bm, cap.x + 56, cap.y + 15, "AI task - summarizing",
              ZD_COLOR_WHITE, 1);
        dtext(&bm, cap.x + cap.w - 52, cap.y + 15, ":", t.text_muted, 1);
    }

    /* guide.pdf window */
    {
        struct zd_rect win = { 60, 84, 520, 570 };
        card_glow(&bm, win, 22, ZD_COLOR_SKY);
        glass_deep(&bm, win, 20, ZD_COLOR_WHITE, 1);
        zd_draw_fill_circle(&bm, win.x + 22, win.y + 24, 6, ZD_COLOR_CORAL);
        zd_draw_fill_circle(&bm, win.x + 44, win.y + 24, 6,
                            ZD_XRGB(0xFB, 0xBF, 0x73));
        zd_draw_fill_circle(&bm, win.x + 66, win.y + 24, 6, ZD_COLOR_MINT);
        zd_paint_app_tile_icon(&bm, (struct zd_rect){ win.x + 92,
            win.y + 12, 26, 26 }, ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_WHITE,
            ZD_ICON_FOLDER);
        dtext(&bm, win.x + 130, win.y + 16, "Guide.pdf", t.text_primary, 2);
        /* thumbnails column */
        for (i = 0; i < 4; ++i) {
            struct zd_rect th = { win.x + 18, win.y + 62 + i * 118, 88, 106 };
            zd_draw_fill_round_rect(&bm, th, 8,
                zd_color_lerp(t.surface, ZD_COLOR_WHITE, 40));
            for (int j = 0; j < 5; ++j)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ th.x + 10,
                    th.y + 12 + j * 14, (j % 2 ? 50 : 66), 6 }, 3,
                    zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 55));
            if (i == 0) {
                zd_draw_stroke_round_rect(&bm, (struct zd_rect){ th.x - 3,
                    th.y - 3, th.w + 6, th.h + 6 }, 10, 2, t.accent);
                zd_draw_fill_circle(&bm, th.x + 22, th.y + 86, 10, t.accent);
                dtext(&bm, th.x + 18, th.y + 80, "1", ZD_COLOR_WHITE, 1);
            } else {
                zd_draw_fill_circle(&bm, th.x + 22, th.y + 86, 10,
                    t.text_muted);
                {
                    char n4[2] = { (char)('0' + i + 1), 0 };
                    dtext(&bm, th.x + 18, th.y + 80, n4, ZD_COLOR_WHITE, 1);
                }
            }
        }
        /* page content */
        {
            int32_t px = win.x + 128;
            dtext(&bm, px, win.y + 76, "DESIGN SYSTEM GUIDE", t.text_muted, 1);
            dtext(&bm, px, win.y + 98, "ZERO Material", t.text_primary, 4);
            dtext(&bm, px, win.y + 146,
                  "Four surface levels. One coherent system.",
                  t.text_secondary, 1);
            for (i = 0; i < 3; ++i)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ px,
                    win.y + 190 + i * 24, i == 2 ? 300 : 380, 12 }, 6,
                    zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 50));
            /* highlighted selection */
            for (i = 0; i < 3; ++i)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ px,
                    win.y + 268 + i * 22, i == 2 ? 280 : 380, 12 }, 6,
                    zd_color_lerp(t.accent, ZD_COLOR_WHITE, 55));
            for (i = 0; i < 3; ++i)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ px,
                    win.y + 346 + i * 22, i == 2 ? 330 : 380, 12 }, 6,
                    zd_color_lerp(t.text_muted, ZD_COLOR_WHITE, 50));
            zd_icon_draw(&bm, px + 10, win.y + 424, 13, ZD_ICON_IMAGE,
                         t.accent);
            dtext(&bm, px + 32, win.y + 418, "Selection: 2 paragraphs",
                  t.accent, 1);
        }
    }

    /* ZERO AI panel */
    {
        struct zd_rect pnl = { 604, 84, 616, 570 };
        card_glow(&bm, pnl, 22, ZD_COLOR_VIOLET);
        glass_deep(&bm, pnl, 20, ZD_COLOR_WHITE, 1);
        zd_draw_gradient_round_rect(&bm, (struct zd_rect){ pnl.x + 24,
            pnl.y + 22, 56, 56 }, 16, ZD_COLOR_VIOLET, ZD_COLOR_SKY, 1, 255);
        zd_icon_draw(&bm, pnl.x + 52, pnl.y + 50, 20, ZD_ICON_SPARKLE,
                     ZD_COLOR_WHITE);
        dtext(&bm, pnl.x + 96, pnl.y + 26, "ZERO AI", t.text_primary, 4);
        dtext(&bm, pnl.x + 96, pnl.y + 66,
              "On-device - private by default", t.text_secondary, 1);
        dtext(&bm, pnl.x + pnl.w - 42, pnl.y + 22, ":", t.text_muted, 1);
        /* prompt card */
        {
            struct zd_rect pc = { pnl.x + 24, pnl.y + 104, pnl.w - 48, 84 };
            zd_draw_fill_round_rect(&bm, pc, 14,
                zd_color_lerp(t.surface, ZD_COLOR_WHITE, 40));
            zd_draw_fill_circle(&bm, pc.x + 34, pc.y + 42, 17,
                zd_color_lerp(t.accent, ZD_COLOR_WHITE, 78));
            zd_icon_draw(&bm, pc.x + 34, pc.y + 42, 12, ZD_ICON_HOME,
                         t.accent);
            dtext(&bm, pc.x + 66, pc.y + 18,
                  "Summarize the selected text", t.text_primary, 1);
            dtext(&bm, pc.x + 66, pc.y + 42,
                  "and list action items.", t.text_primary, 1);
        }
        /* response card */
        {
            struct zd_rect rc = { pnl.x + 24, pnl.y + 204, pnl.w - 48, 200 };
            bloom(&bm, rc.x + rc.w / 2, rc.y + 100, 130, ZD_COLOR_VIOLET,
                  60);
            grad3(&bm, rc, 16, ZD_COLOR_VIOLET, ZD_COLOR_ELECTRIC_BLUE,
                  ZD_XRGB(0xF4, 0x72, 0xB6));
            zd_draw_fill_circle(&bm, rc.x + 34, rc.y + 34, 17, ZD_COLOR_WHITE);
            zd_icon_draw(&bm, rc.x + 34, rc.y + 34, 12, ZD_ICON_SPARKLE,
                         ZD_COLOR_VIOLET);
            dtext(&bm, rc.x + 66, rc.y + 16, "Summary - ZERO Material",
                  ZD_COLOR_WHITE, 1);
            dtext(&bm, rc.x + 66, rc.y + 40, "gives four surface levels",
                  ZD_COLOR_WHITE, 1);
            dtext(&bm, rc.x + 66, rc.y + 64,
                  "with a solid fallback for glass.", ZD_COLOR_WHITE, 1);
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ rc.x + 66,
                rc.y + 96, rc.w - 100, 1 }, 0, ZD_COLOR_WHITE);
            zd_icon_draw(&bm, rc.x + 78, rc.y + 126, 12, ZD_ICON_CHECK,
                         ZD_COLOR_WHITE);
            dtext(&bm, rc.x + 100, rc.y + 120, "3 action items found",
                  ZD_COLOR_WHITE, 1);
            for (i = 0; i < 3; ++i)
                zd_draw_fill_circle(&bm, rc.x + 74 + i * 14, rc.y + 164, 5,
                                    ZD_COLOR_MINT);
        }
        /* chips */
        {
            static const char *ch[4] = {
                "Summarize", "Translate", "Explain", "Rewrite"
            };
            for (i = 0; i < 4; ++i)
                zd_paint_chip(&bm, (struct zd_rect){ pnl.x + 24 + i * 148,
                    pnl.y + 422, 138, 34 }, &t, ch[i], i == 0);
        }
        /* ask bar */
        {
            struct zd_rect q = { pnl.x + 24, pnl.y + 476, pnl.w - 48, 56 };
            zd_draw_fill_round_rect(&bm, q, 28, ZD_COLOR_WHITE);
            zd_draw_stroke_round_rect(&bm, q, 28, 1, t.hairline);
            zd_icon_draw(&bm, q.x + 28, q.y + 28, 15, ZD_ICON_SEARCH,
                         t.text_secondary);
            dtext(&bm, q.x + 56, q.y + 21, "Ask anything...",
                  t.text_muted, 1);
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ q.x + 320,
                q.y + 16, 3, 24 }, 1, t.accent);
            zd_paint_pill_button(&bm, (struct zd_rect){ q.x + q.w - 148,
                q.y + 8, 136, 40 }, &t, "Send", 1);
        }
    }

    /* bottom on-device pill */
    {
        struct zd_rect bp = { W / 2 - 190, 664, 380, 42 };
        zd_draw_soft_shadow(&bm, bp, 21, 5, 60);
        zd_draw_fill_round_rect(&bm, bp, 21, ZD_XRGB(0x0B, 0x0F, 0x1A));
        zd_icon_draw(&bm, bp.x + 32, bp.y + 21, 13, ZD_ICON_LOCK,
                     ZD_COLOR_WHITE);
        dtext(&bm, bp.x + 56, bp.y + 14, "On-device - data stays local",
              ZD_COLOR_WHITE, 1);
    }

    /* UX: typing caret cursor + Send */
    cursor_arrow(&bm, 1140, 588, t.accent);

    snprintf(path, sizeof(path), "%s/15-ai-assistant.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_session_boot(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme dark = zd_theme_make(ZD_THEME_DARK);
    struct zd_rect tw, fw;
    char path[512];
    int32_t dock_top = H - 74;

    zd_paint_wallpaper(&bm, &dark, 0x5A0);

    zd_paint_capsule_music(&bm, (struct zd_rect){ W / 2 - 85, 8, 170, 30 },
                           &dark);

    if (W >= 1000) {
        zd_paint_widget_weather(&bm, (struct zd_rect){ 24, 58, 220, 200 },
                                &dark);
        zd_paint_widget_system(&bm, (struct zd_rect){ 24, 274, 220, 190 },
                               &dark);
    }

    tw.x = W >= 1000 ? 276 : W / 20;
    tw.y = 62;
    tw.w = ZD_MIN(480, W * 2 / 5);
    tw.h = ZD_MIN(330, H * 3 / 5);
    if (tw.y + tw.h > dock_top - 12)
        tw.h = dock_top - 12 - tw.y;
    zd_paint_window_terminal(&bm, tw, &dark);

    /* Window 2: Files (light) */
    fw.w = ZD_MIN(460, W / 2 - 20);
    fw.h = ZD_MIN(400, H / 2 + 80);
    if (fw.h > dock_top - 58)
        fw.h = dock_top - 58;
    if (fw.h < 60)
        fw.h = 60;
    fw.x = W - fw.w - 28;
    fw.y = ZD_MIN(130, dock_top - 12 - fw.h);
    if (fw.y < 46)
        fw.y = 46;

    zd_paint_window_files(&bm, fw, &dark);

    zd_paint_bar(&bm, W, &dark, "10:42 AM");

    zd_font_draw(&bm, 12, 12, "ZEROOS  build e7f9c68", ZD_COLOR_WHITE,
                 &zd_font_reg11);
    zd_font_draw(&bm, W - 12 - zd_font_width(&zd_font_reg11, "1280x720"), 12,
                 "1280x720", ZD_COLOR_WHITE, &zd_font_reg11);

    snprintf(path, sizeof(path), "%s/16-session-boot.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}


/* ==================================================================
 * ORIGINAL CONCEPT SCREENS (designed for ZEROOS, not derived from the
 * approved mockup set): "Halo" command deck and "Canvas" creative board.
 * ================================================================== */

static void screen_command_deck(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    struct zd_rect slab = { 120, 116, 1040, 540 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 101);
    bloom(&bm, 220, 180, 280, ZD_COLOR_VIOLET, 80);
    bloom(&bm, 1080, 240, 260, ZD_COLOR_SKY, 75);
    bloom(&bm, 640, 660, 260, ZD_COLOR_CORAL, 50);
    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 0, 0, W, H }, 0,
                             ZD_XRGB(0x06, 0x0A, 0x14), 160);
    /* floating bubbles */
    zd_draw_blend_circle(&bm, 120, 420, 22, ZD_COLOR_SKY, 46);
    zd_draw_blend_circle(&bm, 1180, 180, 16, ZD_COLOR_VIOLET, 46);
    zd_draw_blend_circle(&bm, 1120, 560, 26, ZD_COLOR_SKY, 38);

    /* HALO facet chip + Ctrl/K (outside the slab) */
    {
        struct zd_rect facet = { 170, 52, 130, 52 };
        grad3(&bm, facet, 16, ZD_COLOR_SKY, ZD_COLOR_VIOLET,
              ZD_XRGB(0xF4, 0x72, 0xB6));
        zd_draw_fill_triangle(&bm, facet.x + 18, facet.y + 12,
            facet.x + 52, facet.y + 12, facet.x + 18, facet.y + 42,
            ZD_COLOR_WHITE);
        dtext(&bm, facet.x + 58, facet.y + 16, "HALO", ZD_COLOR_WHITE, 2);
        struct zd_rect kk = { 312, 60, 150, 40 };
        zd_draw_fill_round_rect(&bm, kk, 14, ZD_XRGB(0x2A, 0x30, 0x40));
        dtext(&bm, kk.x + 22, kk.y + 13, "Ctrl", t.text_secondary, 1);
        dtext(&bm, kk.x + 74, kk.y + 10, "|", t.text_muted, 2);
        dtext(&bm, kk.x + 98, kk.y + 13, "K", ZD_COLOR_WHITE, 1);
    }

    /* glass slab with glowing edge */
    card_glow(&bm, slab, 30, ZD_COLOR_SKY);
    glass_deep(&bm, slab, 28, ZD_XRGB(0x1A, 0x20, 0x2C), 0);
    zd_draw_stroke_round_rect(&bm, slab, 28, 1, ZD_XRGB(0x4A, 0x56, 0x6E));

    /* query line + glass orb */
    {
        struct zd_rect q = { slab.x + 30, slab.y + 24, 700, 58 };
        zd_draw_fill_round_rect(&bm, q, 16, ZD_XRGB(0x23, 0x2A, 0x38));
        zd_draw_stroke_round_rect(&bm, q, 16, 1, ZD_XRGB(0x4A, 0x56, 0x6E));
        zd_icon_draw(&bm, q.x + 32, q.y + 29, 18, ZD_ICON_SEARCH,
                     t.text_secondary);
        dtext(&bm, q.x + 66, q.y + 21, "deploy the staging build",
              ZD_COLOR_WHITE, 2);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ q.x + 332, q.y + 17,
            3, 24 }, 1, ZD_COLOR_SKY);
        /* glass sphere orb */
        zd_draw_blend_circle(&bm, slab.x + 820, slab.y + 53, 34,
                             ZD_COLOR_SKY, 60);
        zd_draw_blend_circle(&bm, slab.x + 812, slab.y + 45, 22,
                             ZD_COLOR_VIOLET, 110);
        zd_draw_fill_circle(&bm, slab.x + 820, slab.y + 53, 17,
                            zd_color_lerp(t.accent, 0x2A3040, 55));
        zd_icon_draw(&bm, slab.x + 820, slab.y + 53, 13, ZD_ICON_SPARKLE,
                     ZD_COLOR_WHITE);
    }

    /* command rows */
    {
        static const char *labels[7] = {
            "Files", "Nova Browser", "Terminal", "Take Screenshot",
            "Start Focus Session", "Toggle Dark Mode", "Ask ZERO AI"
        };
        static const char *keys[7] = {
            "F", "B", "T", "S", "D", "L", "AI"
        };
        static const uint32_t cols[7] = {
            ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_VIOLET, ZD_COLOR_CORAL,
            ZD_COLOR_MINT, ZD_COLOR_SKY, ZD_COLOR_MINT, ZD_COLOR_VIOLET
        };
        static const enum zd_draw_icon ico[7] = {
            ZD_ICON_FOLDER, ZD_ICON_SEARCH, ZD_ICON_TERMINAL,
            ZD_ICON_IMAGE, ZD_ICON_SPARKLE, ZD_ICON_GEAR, ZD_ICON_CHIP
        };
        for (i = 0; i < 7; ++i) {
            int32_t ry = slab.y + 108 + i * 52;
            struct zd_rect row = { slab.x + 30, ry, 420, 52 };
            int hover = (i == 4);
            if (hover) {
                zd_draw_blend_circle(&bm, row.x + row.w / 2,
                    row.y + row.h / 2, 60, ZD_COLOR_WHITE, 26);
                zd_draw_stroke_round_rect(&bm, row, 16, 2, ZD_COLOR_WHITE);
            }
            zd_draw_fill_round_rect(&bm, row, 16,
                ZD_XRGB(0x27, 0x2E, 0x3C));
            zd_paint_app_tile_icon(&bm,
                (struct zd_rect){ row.x + 8, row.y + 9, 34, 34 },
                cols[i], zd_color_lerp(cols[i], 0xFFFFFF, 62), ico[i]);
            dtext(&bm, row.x + 58, row.y + 19, labels[i], ZD_COLOR_WHITE, 1);
            {
                struct zd_rect kc = { row.x + row.w - 58, row.y + 13,
                                      44, 26 };
                zd_draw_fill_round_rect(&bm, kc, 10,
                    ZD_XRGB(0x3A, 0x43, 0x55));
                dtext(&bm, kc.x + 12, kc.y + 8, keys[i], ZD_COLOR_WHITE, 1);
            }
            if (hover) {
                zd_draw_fill_triangle(&bm, row.x + row.w + 12, row.y + 16,
                    row.x + row.w + 12, row.y + 36, row.x + row.w + 34,
                    row.y + 26, ZD_COLOR_WHITE);
            }
        }
    }

    /* live preview pane */
    {
        struct zd_rect pv = { slab.x + 580, slab.y + 112, 300, 372 };
        zd_draw_blend_round_rect(&bm, pv, 18, ZD_XRGB(0x0F, 0x14, 0x1E), 235);
        zd_draw_stroke_round_rect(&bm, pv, 18, 1, ZD_XRGB(0x3A, 0x43, 0x55));
        grad3(&bm, (struct zd_rect){ pv.x + 14, pv.y + 14, pv.w - 28, 190 },
              14, ZD_COLOR_SKY, ZD_XRGB(0xFB, 0xBF, 0x73), ZD_COLOR_VIOLET);
        dtext(&bm, pv.x + 34, pv.y + 36, "Staging build", ZD_COLOR_WHITE, 2);
        zd_paint_ring(&bm, pv.x + pv.w / 2, pv.y + 116, 42, 12, 200,
                      ZD_COLOR_WHITE, zd_color_lerp(t.accent, 0x1E2532, 60));
        dtext(&bm, pv.x + 42, pv.y + 168, "3 checks passing",
              ZD_COLOR_WHITE, 1);
        dtext(&bm, pv.x + 42, pv.y + 186, "Region: eu-central",
              ZD_COLOR_WHITE, 1);
        dtext(&bm, pv.x + 72, pv.y + 228, "Estimated 42s",
              t.text_secondary, 1);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ pv.x + 18,
            pv.y + 262, 128, 44 }, 14, ZD_XRGB(0x27, 0x2E, 0x3C));
        dtext(&bm, pv.x + 52, pv.y + 276, "Run now", ZD_COLOR_WHITE, 1);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ pv.x + 158,
            pv.y + 262, 128, 44 }, 14, ZD_XRGB(0x27, 0x2E, 0x3C));
        dtext(&bm, pv.x + 192, pv.y + 276, "Schedule", t.text_secondary, 1);
    }

    /* hint strip */
    {
        struct zd_rect hint = { slab.x + 30, slab.y + slab.h - 56,
                                slab.w - 60, 38 };
        zd_draw_fill_round_rect(&bm, hint, 12, ZD_XRGB(0x11, 0x16, 0x20));
        dtext(&bm, hint.x + 16, hint.y + 12,
              "Up Down navigate   Enter run   Esc close",
              t.text_muted, 1);
        zd_paint_chip(&bm, (struct zd_rect){ hint.x + hint.w - 140,
            hint.y + 7, 126, 24 }, &t, "on-device", 1);
    }
    cursor_arrow(&bm, slab.x + 380, slab.y + 296, t.accent);

    snprintf(path, sizeof(path), "%s/17-command-deck.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_canvas(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_LIGHT);
    struct zd_rect board = { 60, 40, 1160, 600 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 54);

    /* creative board (frosted) */
    zd_draw_soft_shadow(&bm, board, 28, 12, 70);
    zd_draw_blend_round_rect(&bm, board, 24, ZD_COLOR_WHITE, 236);
    zd_draw_stroke_round_rect(&bm, board, 24, 1, t.hairline);
    dtext(&bm, board.x + 28, board.y + 22, "Canvas", t.text_primary, 2);
    dtext(&bm, board.x + 140, board.y + 26, "Sprint 24 - launch plan",
          t.text_muted, 1);
    zd_paint_chip(&bm, (struct zd_rect){ board.x + board.w - 220,
        board.y + 16, 96, 28 }, &t, "3 online", 1);
    zd_paint_pill_button(&bm, (struct zd_rect){ board.x + board.w - 112,
        board.y + 14, 96, 32 }, &t, "Share", 1);

    /* sticky notes */
    {
        struct zd_rect n1 = { board.x + 40, board.y + 80, 200, 150 };
        zd_draw_soft_shadow(&bm, n1, 10, 4, 36);
        zd_draw_fill_round_rect(&bm, n1, 12,
            ZD_XRGB(0xFD, 0xF0, 0x8A));
        dtext(&bm, n1.x + 16, n1.y + 18, "Ship theme API", 0xFF3F3F2E, 1);
        dtext(&bm, n1.x + 16, n1.y + 42, "Radius + silk + glow",
              0xFF57533C, 1);
        dtext(&bm, n1.x + 16, n1.y + 66, "tokens by Friday", 0xFF57533C, 1);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ n1.x + 16,
            n1.y + 104, 60, 22 }, 8, ZD_COLOR_CORAL);
        dtext(&bm, n1.x + 26, n1.y + 109, "P0", ZD_COLOR_WHITE, 1);

        struct zd_rect n2 = { board.x + 268, board.y + 120, 200, 150 };
        zd_draw_soft_shadow(&bm, n2, 10, 4, 36);
        zd_draw_fill_round_rect(&bm, n2, 12,
            ZD_XRGB(0xC7, 0xF5, 0xE0));
        dtext(&bm, n2.x + 16, n2.y + 18, "UX states", 0xFF14532D, 1);
        dtext(&bm, n2.x + 16, n2.y + 42, "hover / press / focus",
              0xFF25604A, 1);
        dtext(&bm, n2.x + 16, n2.y + 66, "one language, all apps",
              0xFF25604A, 1);

        struct zd_rect n3 = { board.x + 496, board.y + 84, 200, 150 };
        zd_draw_soft_shadow(&bm, n3, 10, 4, 36);
        zd_draw_fill_round_rect(&bm, n3, 12,
            ZD_XRGB(0xE0, 0xE7, 0xFF));
        dtext(&bm, n3.x + 16, n3.y + 18, "Launch film", 0xFF312E81, 1);
        dtext(&bm, n3.x + 16, n3.y + 42, "30s silk + dock story",
              0xFF4338CA, 1);
    }

    /* sketch stroke */
    {
        int32_t x0 = board.x + 760, y0 = board.y + 220;
        for (i = 0; i < 9; ++i) {
            zd_draw_stroke_line(&bm, x0 + i * 40, y0 + ((i & 1) ? 60 : -20),
                x0 + (i + 1) * 40,
                y0 + (((i + 1) & 1) ? 60 : -20), 5,
                (i & 1) ? ZD_COLOR_CORAL : ZD_COLOR_VIOLET);
        }
        dtext(&bm, x0, y0 - 52, "growth curve", t.text_muted, 1);
    }

    /* mini widget cards */
    {
        struct zd_rect w1 = { board.x + 760, board.y + 340, 180, 120 };
        zd_paint_glass(&bm, w1, &t, 16);
        zd_paint_sun_cloud(&bm, w1.x + 52, w1.y + 52, 30);
        dtext(&bm, w1.x + 92, w1.y + 34, "22 C", t.text_primary, 2);
        dtext(&bm, w1.x + 92, w1.y + 62, "Clear skies", t.text_muted, 1);
        dtext(&bm, w1.x + 20, w1.y + 92, "Lucknow", t.text_secondary, 1);

        struct zd_rect w2 = { board.x + 968, board.y + 340, 152, 120 };
        zd_draw_gradient_round_rect(&bm, w2, 16, ZD_COLOR_VIOLET,
            ZD_COLOR_ELECTRIC_BLUE, 1, 255);
        zd_icon_draw(&bm, w2.x + 34, w2.y + 34, 20, ZD_ICON_MUSIC,
                     ZD_COLOR_WHITE);
        dtext(&bm, w2.x + 20, w2.y + 62, "Neon Skies", ZD_COLOR_WHITE, 1);
        waveform(&bm, w2.x + 18, w2.y + 84, 116, 20, ZD_COLOR_WHITE);
    }

    /* selection marquee with handles (UX) + floating toolbar */
    {
        struct zd_rect sel = { board.x + 258, board.y + 108, 222, 174 };
        zd_draw_stroke_round_rect(&bm, sel, 6, 2, t.accent);
        for (i = 0; i < 4; ++i) {
            int32_t hx = (i & 1) ? sel.x + sel.w - 5 : sel.x - 5;
            int32_t hy = (i > 1) ? sel.y + sel.h - 5 : sel.y - 5;
            zd_draw_fill_round_rect(&bm, (struct zd_rect){ hx, hy, 10, 10 },
                3, ZD_COLOR_WHITE);
            zd_draw_stroke_round_rect(&bm, (struct zd_rect){ hx, hy, 10, 10 },
                3, 1, t.accent);
        }
        struct zd_rect tb = { board.x + 300, board.y + 316, 252, 48 };
        zd_draw_soft_shadow(&bm, tb, 12, 5, 50);
        zd_draw_fill_round_rect(&bm, tb, 16, ZD_XRGB(0x14, 0x1B, 0x2E));
        for (i = 0; i < 5; ++i) {
            int32_t bx = tb.x + 12 + i * 48;
            if (i == 1)
                zd_draw_fill_round_rect(&bm, (struct zd_rect){ bx, tb.y + 6,
                    38, 36 }, 12, t.accent);
            zd_icon_draw(&bm, bx + 19, tb.y + 24, 15,
                i == 0 ? ZD_ICON_CHECK : i == 1 ? ZD_ICON_SPARKLE :
                i == 2 ? ZD_ICON_FOLDER : i == 3 ? ZD_ICON_IMAGE :
                ZD_ICON_GEAR,
                i == 1 ? ZD_COLOR_WHITE : ZD_XRGB(0xCB, 0xD5, 0xE1));
        }
    }
    cursor_arrow(&bm, board.x + 420, board.y + 250, t.accent);

    snprintf(path, sizeof(path), "%s/18-canvas.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}


static void screen_notification_center(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    struct zd_rect panel = { 796, 18, 462, 684 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 33);
    bloom(&bm, 300, 260, 320, ZD_COLOR_SKY, 60);
    bloom(&bm, 520, 520, 280, ZD_COLOR_VIOLET, 55);
    bloom(&bm, 240, 620, 220, ZD_COLOR_MINT, 45);

    /* glass panel with green-tinted top glow */
    card_glow(&bm, panel, 26, ZD_COLOR_MINT);
    glass_deep(&bm, panel, 26, ZD_XRGB(0x14, 0x1E, 0x2C), 0);
    zd_draw_gradient_round_rect(&bm, (struct zd_rect){ panel.x + 20,
        panel.y + 8, panel.w - 40, 90 }, 20, ZD_COLOR_MINT,
        ZD_XRGB(0x14, 0x1E, 0x2C), 0, 60);

    /* header */
    dtext(&bm, panel.x + 30, panel.y + 26, "Today", ZD_COLOR_WHITE, 4);
    dtext(&bm, panel.x + 30, panel.y + 66, "Thu, April 24",
          t.text_secondary, 1);
    zd_paint_chip(&bm, (struct zd_rect){ panel.x + panel.w - 130,
        panel.y + 30, 100, 28 }, &t, "Clear all", 0);
    dtext(&bm, panel.x + panel.w - 62, panel.y + 70, "18\u00B0",
          t.text_muted, 1);

    /* week strip */
    {
        static const char *days[7] = {
            "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"
        };
        for (i = 0; i < 7; ++i) {
            int32_t cx = panel.x + 62 + i * 58;
            dtext(&bm, cx - 11, panel.y + 106, days[i], t.text_muted, 1);
            {
                char num[8];
                int day = 21 + i;
                snprintf(num, sizeof(num), "%d", day);
                if (day == 24) {
                    zd_draw_blend_circle(&bm, cx, panel.y + 148, 17,
                                         ZD_COLOR_MINT, 200);
                    zd_draw_fill_circle(&bm, cx, panel.y + 148, 14,
                                        ZD_COLOR_MINT);
                    dtext(&bm, cx - 8, panel.y + 141, num,
                          ZD_COLOR_WHITE, 1);
                } else if (day == 25) {
                    zd_draw_blend_circle(&bm, cx, panel.y + 148, 15,
                                         ZD_COLOR_MINT, 120);
                    zd_draw_fill_circle(&bm, cx, panel.y + 148, 12,
                        ZD_XRGB(0x14, 0x1E, 0x2C));
                    dtext(&bm, cx - 8, panel.y + 141, num,
                          ZD_COLOR_MINT, 1);
                } else {
                    dtext(&bm, cx - 8, panel.y + 141, num,
                          t.text_secondary, 1);
                }
            }
        }
    }

    /* notification cards */
    {
        static const char *titles[5] = {
            "Music", "Messages", "Calendar", "Downloads", "System"
        };
        static const char *subs[5] = {
            "Aurora Skies - playing", "Maya: design review at 5?",
            "Design review starts in 5 minutes", "build-1042.img - done",
            "Battery healthy - 87%"
        };
        static const char *acts[5] = {
            "", "Reply", "Join", "status bar", ""
        };
        static const uint32_t cols[5] = {
            ZD_COLOR_VIOLET, ZD_COLOR_ELECTRIC_BLUE, ZD_XRGB(0xFB, 0xBF, 0x73),
            ZD_COLOR_MINT, ZD_XRGB(0x94, 0xA3, 0xB8)
        };
        static const enum zd_draw_icon ico[5] = {
            ZD_ICON_MUSIC, ZD_ICON_ENVELOPE, ZD_ICON_CALENDAR,
            ZD_ICON_DOWNLOAD, ZD_ICON_BATTERY
        };
        for (i = 0; i < 5; ++i) {
            struct zd_rect nc = { panel.x + 24, panel.y + 186 + i * 66,
                                  panel.w - 48, 58 };
            card_glow(&bm, nc, 14, cols[i]);
            glass_deep(&bm, nc, 14, ZD_XRGB(0x1A, 0x24, 0x34), 0);
            zd_paint_app_tile_icon(&bm, (struct zd_rect){ nc.x + 10,
                nc.y + 11, 36, 36 }, cols[i],
                zd_color_lerp(cols[i], 0xFFFFFF, 62), ico[i]);
            dtext(&bm, nc.x + 58, nc.y + 10, titles[i], ZD_COLOR_WHITE, 1);
            dtext(&bm, nc.x + 58, nc.y + 32, subs[i], t.text_secondary, 1);
            if (i == 0) {
                waveform(&bm, nc.x + nc.w - 150, nc.y + 16, 130, 26,
                         ZD_COLOR_SKY);
            } else if (acts[i][0]) {
                zd_paint_chip(&bm, (struct zd_rect){ nc.x + nc.w - 96,
                    nc.y + 16, 82, 26 }, &t, acts[i], 0);
            } else if (i == 4) {
                zd_icon_draw(&bm, nc.x + nc.w - 28, nc.y + 29, 14,
                             ZD_ICON_BATTERY, t.text_muted);
            }
        }
    }

    /* focus row */
    {
        int32_t fy = panel.y + 526;
        dtext(&bm, panel.x + 30, fy, "Focus", ZD_COLOR_WHITE, 2);
        dtext(&bm, panel.x + 30, fy + 24, "Until 6:00 PM",
              t.text_secondary, 1);
        zd_draw_blend_circle(&bm, panel.x + panel.w - 62, fy + 18, 22,
                             ZD_COLOR_MINT, 70);
        zd_paint_toggle(&bm, panel.x + panel.w - 84, fy + 6, &t, 1,
                        ZD_COLOR_MINT);
    }

    /* widget row: weather + cpu */
    {
        struct zd_rect wth = { panel.x + 24, panel.y + 576, 200, 66 };
        struct zd_rect cpu = { panel.x + 236, panel.y + 576, 202, 66 };
        glass_deep(&bm, wth, 14, ZD_XRGB(0x1A, 0x24, 0x34), 0);
        dtext(&bm, wth.x + 12, wth.y + 8, "Weather", t.text_muted, 1);
        zd_icon_draw(&bm, wth.x + 26, wth.y + 42, 16, ZD_ICON_CLOUD_SUN,
                     t.text_secondary);
        dtext(&bm, wth.x + 48, wth.y + 34, "18\u00B0", ZD_COLOR_WHITE, 2);
        dtext(&bm, wth.x + 82, wth.y + 38, "Partly cloudy",
              t.text_secondary, 1);
        glass_deep(&bm, cpu, 14, ZD_XRGB(0x1A, 0x24, 0x34), 0);
        dtext(&bm, cpu.x + 12, cpu.y + 8, "CPU", t.text_muted, 1);
        dtext(&bm, cpu.x + 12, cpu.y + 32, "18%", ZD_COLOR_WHITE, 2);
        zd_paint_sparkline(&bm, (struct zd_rect){ cpu.x + 66, cpu.y + 26,
            122, 30 }, ZD_COLOR_MINT, 5);
    }

    /* action buttons */
    {
        static const char *lab[3] = { "Screenshot", "Lock", "Settings" };
        static const enum zd_draw_icon ico[3] = {
            ZD_ICON_IMAGE, ZD_ICON_LOCK, ZD_ICON_GEAR
        };
        for (i = 0; i < 3; ++i) {
            struct zd_rect b = { panel.x + 24 + i * 142, panel.y + 642,
                                 132, 38 };
            glass_deep(&bm, b, 14, ZD_XRGB(0x1A, 0x24, 0x34), 0);
            zd_icon_draw(&bm, b.x + 22, b.y + 20, 13, ico[i],
                         t.text_secondary);
            dtext(&bm, b.x + 40, b.y + 14, lab[i], t.text_secondary, 1);
        }
    }

    snprintf(path, sizeof(path), "%s/19-notification-center.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

static void screen_security_center(const char *dir) {
    struct zd_bitmap bm = make_bm(W, H);
    struct zd_theme t = zd_theme_make(ZD_THEME_DARK);
    struct zd_rect win = { 70, 42, 1140, 636 };
    char path[512];
    int i;

    zd_paint_wallpaper(&bm, &t, 47);
    zd_draw_blend_round_rect(&bm, (struct zd_rect){ 0, 0, W, H }, 0,
                             ZD_XRGB(0x06, 0x0A, 0x14), 170);
    bloom(&bm, 1080, 260, 300, ZD_COLOR_MINT, 60);
    bloom(&bm, 220, 420, 280, ZD_COLOR_VIOLET, 55);

    card_glow(&bm, win, 26, ZD_COLOR_ELECTRIC_BLUE);
    glass_deep(&bm, win, 24, ZD_XRGB(0x11, 0x18, 0x26), 0);

    /* header: shield facet + title + chip */
    {
        struct zd_rect sh = { win.x + 28, win.y + 22, 44, 48 };
        zd_draw_gradient_round_rect(&bm, sh, 12, ZD_COLOR_SKY,
            ZD_COLOR_VIOLET, 1, 255);
        zd_draw_fill_triangle(&bm, sh.x + 8, sh.y + 10, sh.x + 36,
            sh.y + 10, sh.x + 22, sh.y + 42, ZD_COLOR_WHITE);
        dtext(&bm, win.x + 88, win.y + 28, "Security & Privacy",
              ZD_COLOR_WHITE, 4);
        {
            struct zd_rect cl = { win.x + 420, win.y + 34, 92, 28 };
            zd_draw_fill_round_rect(&bm, cl, 14,
                zd_color_lerp(ZD_COLOR_MINT, 0x0B2018, 35));
            dtext(&bm, cl.x + 16, cl.y + 8, "All Clear", ZD_COLOR_MINT, 1);
        }
    }

    /* left: protection score */
    {
        struct zd_rect lc = { win.x + 28, win.y + 92, 330, 484 };
        card_glow(&bm, lc, 18, ZD_COLOR_SKY);
        glass_deep(&bm, lc, 18, ZD_XRGB(0x16, 0x1F, 0x30), 0);
        bloom(&bm, lc.x + lc.w / 2, lc.y + 110, 90, ZD_COLOR_SKY, 60);
        zd_paint_ring(&bm, lc.x + lc.w / 2, lc.y + 110, 62, 13, 236,
                      ZD_COLOR_WHITE, ZD_XRGB(0x27, 0x33, 0x48));
        dtext(&bm, lc.x + lc.w / 2 - 30, lc.y + 88, "92", ZD_COLOR_WHITE,
              4);
        dtext(&bm, lc.x + 96, lc.y + 196, "Protection score",
              t.text_secondary, 1);
        {
            static const char *rows[3] = {
                "Firewall active", "Encryption on", "Biometrics enrolled"
            };
            for (i = 0; i < 3; ++i) {
                int32_t ry = lc.y + 240 + i * 62;
                if (i)
                    zd_draw_fill_round_rect(&bm, (struct zd_rect){ lc.x + 16,
                        ry - 12, lc.w - 32, 1 }, 0, t.hairline);
                dtext(&bm, lc.x + 22, ry + 8, rows[i], t.text_secondary, 1);
                zd_draw_fill_circle(&bm, lc.x + lc.w - 36, ry + 13, 11,
                                    ZD_COLOR_MINT);
                zd_icon_draw(&bm, lc.x + lc.w - 36, ry + 13, 8,
                             ZD_ICON_CHECK, ZD_COLOR_WHITE);
            }
        }
    }

    /* middle: 2x2 permission cards */
    {
        static const char *names[4] = {
            "Camera", "Microphone", "Location", "Files"
        };
        static const uint32_t cols[4] = {
            ZD_COLOR_MINT, ZD_COLOR_CORAL, ZD_COLOR_ELECTRIC_BLUE,
            ZD_COLOR_VIOLET
        };
        static const enum zd_draw_icon ico[4] = {
            ZD_ICON_IMAGE, ZD_ICON_CHIP, ZD_ICON_CHART, ZD_ICON_FOLDER
        };
        for (i = 0; i < 4; ++i) {
            struct zd_rect c = { win.x + 382 + (i % 2) * 182,
                win.y + 92 + (i / 2) * 216, 168, 204 };
            card_glow(&bm, c, 16, cols[i]);
            glass_deep(&bm, c, 16, ZD_XRGB(0x16, 0x1F, 0x30), 0);
            zd_paint_app_tile_icon(&bm, (struct zd_rect){ c.x + 16,
                c.y + 16, 38, 38 }, cols[i],
                zd_color_lerp(cols[i], 0xFFFFFF, 62), ico[i]);
            dtext(&bm, c.x + 16, c.y + 70, names[i], ZD_COLOR_WHITE, 2);
            dtext(&bm, c.x + 16, c.y + 98, "App count", t.text_muted, 1);
            zd_paint_toggle(&bm, c.x + 16, c.y + 150, &t, 1, cols[i]);
        }
    }

    /* right: on-device activity */
    {
        struct zd_rect rc = { win.x + 748, win.y + 92, 352, 484 };
        card_glow(&bm, rc, 18, ZD_COLOR_MINT);
        glass_deep(&bm, rc, 18, ZD_XRGB(0x16, 0x1F, 0x30), 0);
        dtext(&bm, rc.x + 22, rc.y + 20, "On-device activity",
              ZD_COLOR_WHITE, 2);
        zd_paint_sparkline(&bm, (struct zd_rect){ rc.x + 22, rc.y + 60,
            308, 130 }, ZD_COLOR_MINT, 11);
        dtext(&bm, rc.x + 22, rc.y + 214, "0 bytes", ZD_COLOR_MINT, 2);
        dtext(&bm, rc.x + 92, rc.y + 218, "uploaded today",
              t.text_secondary, 1);
        dtext(&bm, rc.x + 22, rc.y + 252, "3 apps", ZD_COLOR_MINT, 2);
        dtext(&bm, rc.x + 82, rc.y + 256, "blocked from tracking",
              t.text_secondary, 1);
        {
            struct zd_rect vault = { rc.x + 22, rc.y + 292, 308, 52 };
            zd_draw_fill_round_rect(&bm, vault, 26,
                ZD_XRGB(0x07, 0x0B, 0x14));
            zd_draw_stroke_round_rect(&bm, vault, 26, 1, t.hairline);
            zd_icon_draw(&bm, vault.x + 34, vault.y + 26, 14,
                         ZD_ICON_LOCK, t.text_secondary);
            dtext(&bm, vault.x + 58, vault.y + 19, "Vault - locked",
                  ZD_COLOR_WHITE, 1);
            zd_icon_draw(&bm, vault.x + vault.w - 32, vault.y + 26, 13,
                         ZD_ICON_LOCK, t.text_muted);
        }
        {
            struct zd_rect btn = { rc.x + 22, rc.y + 362, 308, 48 };
            glass_deep(&bm, btn, 16, ZD_XRGB(0x22, 0x2C, 0x40), 0);
            dtext(&bm, btn.x + 78, btn.y + 16, "Unlock with fingerprint",
                  ZD_COLOR_WHITE, 1);
        }
    }

    /* bottom timeline */
    {
        struct zd_rect tl = { win.x + 28, win.y + 530, 1072, 78 };
        glass_deep(&bm, tl, 16, ZD_XRGB(0x16, 0x1F, 0x30), 0);
        zd_draw_fill_round_rect(&bm, (struct zd_rect){ tl.x + 40,
            tl.y + 22, tl.w - 80, 2 }, 1, t.hairline);
        {
            static const char *labs[4] = {
                "Firewall updated", "Vault locked",
                "Permission blocked", "Scan complete"
            };
            for (i = 0; i < 4; ++i) {
                int32_t cx = tl.x + 70 + i * 310;
                zd_draw_blend_circle(&bm, cx, tl.y + 23, 10,
                                     i == 3 ? ZD_XRGB(0x94, 0xA3, 0xB8) :
                                     ZD_COLOR_MINT, 80);
                zd_draw_fill_circle(&bm, cx, tl.y + 23, 5,
                                    i == 3 ? ZD_XRGB(0x94, 0xA3, 0xB8) :
                                    ZD_COLOR_SKY);
                dtext(&bm, cx - 12, tl.y + 44, labs[i],
                      t.text_secondary, 1);
            }
        }
    }

    snprintf(path, sizeof(path), "%s/20-security-center.ppm", dir);
    write_ppm(path, &bm);
    free(bm.pixels);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "design/ui/rendered";
    screen_desktop(dir);
    screen_launcher(dir);
    screen_theme_studio(dir);
    screen_control_center(dir);
    screen_task_view(dir);
    screen_perf_terminal(dir);
    screen_lock(dir);
    screen_browser(dir);
    screen_settings(dir);
    screen_file_manager(dir);
    screen_desktop_dark(dir);
    screen_tablet(dir);
    screen_game(dir);
    screen_music_capsule(dir);
    screen_ai(dir);
    screen_session_boot(dir);
    screen_command_deck(dir);
    screen_canvas(dir);
    screen_notification_center(dir);
    screen_security_center(dir);
    printf("ui_render: wrote 20 frames to %s\n", dir);
    return 0;
}
