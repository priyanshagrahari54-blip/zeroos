/* ZEROOS paint: complete themed surfaces - wallpaper, glass, windows,
 * controls, Dynamic Capsule, ZERO Bar.  Premium "Clean Custom Premium"
 * language (design/ui/README.md): AA sans text, Font Awesome icons,
 * layered shadows, vibrant aurora wallpaper.
 *
 * Integer-only: this file links into the -mgeneral-regs-only session image.
 */
#include <zeroos/desktop/paint.h>
#include <zeroos/desktop/font_atlas.h>
#include <zeroos/desktop/theme.h>

#ifndef ZD_PAINT_MIN
#define ZD_PAINT_MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef ZD_PAINT_MAX
#define ZD_PAINT_MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

/* ---- wallpaper: vibrant aurora with flowing glows ---- */

static uint32_t wall_grad(uint8_t t) {
    /* deep indigo -> violet -> electric blue -> cyan -> pink -> peach */
    static const uint32_t stops[6] = {
        0xFF2A1259u, 0xFF7C3AEDu, 0xFF3B82F6u,
        0xFF22D3EEu, 0xFFF472B6u, 0xFFFDBA74u
    };
    uint32_t seg = (uint32_t)t * 5u / 255u;
    uint32_t u = ((uint32_t)t * 5u - seg * 255u);
    if (seg >= 4u)
        u = (uint32_t)t * 5u - 4u * 255u;
    if (seg > 4u)
        seg = 4u;
    return zd_color_lerp(stops[seg], stops[seg + 1], (uint8_t)u);
}

/* Soft elliptical glow composited over the wallpaper (Q8 integer). */
static void wall_ellipse(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                         int32_t rx, int32_t ry, uint32_t xrgb, uint8_t alpha) {
    struct zd_rect b;
    int32_t x, y;
    if (rx <= 0 || ry <= 0 || alpha == 0)
        return;
    b = zd_draw_active_bounds(bm);
    {
        struct zd_rect box = { cx - rx, cy - ry, 2 * rx + 1, 2 * ry + 1 };
        int32_t x1 = b.x + b.w < box.x + box.w ? b.x + b.w : box.x + box.w;
        int32_t y1 = b.y + b.h < box.y + box.h ? b.y + b.h : box.y + box.h;
        b.x = b.x > box.x ? b.x : box.x;
        b.y = b.y > box.y ? b.y : box.y;
        b.w = x1 - b.x;
        b.h = y1 - b.y;
    }
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x) {
            int64_t u = ((int64_t)(x - cx) * 256) / rx; /* Q8 */
            int64_t v = ((int64_t)(y - cy) * 256) / ry;
            int64_t k = 256 - (u * u + v * v) / 256;
            int64_t a;
            if (k <= 0)
                continue;
            if (k > 256)
                k = 256;
            a = (k * k * (768 - 2 * k)) >> 16; /* smoothstep, Q8 */
            if (a <= 0)
                continue;
            row[x] = zd_color_blend(row[x], xrgb,
                                    (uint8_t)ZD_PAINT_MIN(a * alpha / 256, 255));
        }
    }
}

void zd_paint_wallpaper(struct zd_bitmap *bm, const struct zd_theme *t,
                        uint32_t seed) {
    struct zd_rect b;
    int32_t x, y;

    if (!bm || !bm->pixels || !t)
        return;
    b = zd_draw_active_bounds(bm);
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x) {
            /* Smooth two-axis diagonal ramp (0..255), no wrap seam. */
            uint32_t u = bm->width > 1
                ? (uint32_t)x * 255u / (uint32_t)(bm->width - 1) : 0u;
            uint32_t v = bm->height > 1
                ? (uint32_t)y * 255u / (uint32_t)(bm->height - 1) : 0u;
            uint32_t tt = (u + v + (seed & 0x3Fu)) >> 1;
            row[x] = wall_grad((uint8_t)(tt > 255u ? 255u : tt));
        }
    }
    /* Flow blobs - big, soft, overlapping (aurora waves). */
    wall_ellipse(bm, bm->width * 3 / 4, bm->height / 5,
                 bm->width / 2, bm->height / 2,
                 ZD_COLOR_SKY, 170);
    wall_ellipse(bm, bm->width / 6, bm->height * 3 / 4,
                 bm->width / 2, bm->height / 2,
                 ZD_COLOR_CORAL, 135);
    wall_ellipse(bm, bm->width / 2, bm->height / 2,
                 bm->width / 3, bm->height / 2,
                 ZD_COLOR_VIOLET, 150);
    wall_ellipse(bm, bm->width * 7 / 8, bm->height * 7 / 8,
                 bm->width / 3, bm->height / 3,
                 ZD_COLOR_MINT, 95);
    wall_ellipse(bm, bm->width / 8, bm->height / 8,
                 bm->width / 3, bm->height / 3,
                 ZD_COLOR_SKY, 110);
    /* Gentle vignette: darken the far corners for depth. */
    {
        struct zd_rect vb = zd_draw_active_bounds(bm);
        int32_t cx = bm->width / 2, cy = bm->height / 2;
        int32_t rx = bm->width / 2 + bm->width / 6;
        int32_t ry = bm->height / 2 + bm->height / 6;
        for (y = vb.y; y < vb.y + vb.h; ++y) {
            uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
            for (x = vb.x; x < vb.x + vb.w; ++x) {
                int64_t u = ((int64_t)(x - cx) * 256) / rx;
                int64_t v = ((int64_t)(y - cy) * 256) / ry;
                int64_t k = (u * u + v * v) / 256 - 128; /* outside core */
                int64_t a;
                if (k <= 0)
                    continue;
                if (k > 128)
                    k = 128;
                a = k * 55 / 128; /* max ~21% black */
                row[x] = zd_color_blend(row[x], 0x000000, (uint8_t)a);
            }
        }
    }
}

/* ---- glass & cards ---- */

void zd_paint_glass(struct zd_bitmap *bm, struct zd_rect r,
                    const struct zd_theme *t, int32_t radius) {
    if (!bm || !t)
        return;
    zd_draw_blend_round_rect(bm, r, radius, t->surface_glass, t->glass_alpha);
    zd_draw_stroke_round_rect(bm, r, radius, 1, t->hairline);
    /* inner top highlight for glass depth */
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + radius, r.y + 1,
                          r.w - 2 * radius > 0 ? r.w - 2 * radius : 0, 1 },
        ZD_COLOR_WHITE, 60);
}

void zd_paint_card(struct zd_bitmap *bm, struct zd_rect r,
                   const struct zd_theme *t) {
    if (!bm || !t)
        return;
    zd_draw_soft_shadow(bm, r, 10, 4, 46);
    zd_paint_glass(bm, r, t, t->radius_card);
}

/* ---- window chrome ---- */

void zd_paint_window(struct zd_bitmap *bm, struct zd_rect r,
                     const struct zd_theme *t, const char *title,
                     enum zd_draw_icon icon, uint32_t icon_bg) {
    struct zd_rect bar;
    int32_t i, cx;
    uint32_t edge = zd_color_lerp(t->surface, 0x000000, 26);

    if (!bm || !t)
        return;
    /* layered shadow: wide soft + tight contact */
    zd_draw_soft_shadow(bm, r, 22, 8, 40);
    zd_draw_soft_shadow(bm, r, 8, 3, 60);
    /* body + chrome */
    zd_draw_fill_round_rect(bm, r, t->radius_window, t->surface);
    bar = (struct zd_rect){ r.x, r.y, r.w, 36 };
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + t->radius_window, r.y, r.w - 2 * t->radius_window,
                          36 },
        zd_color_lerp(t->surface, 0xFFFFFF, t->scheme == ZD_THEME_LIGHT ? 40 : 12),
        255);
    zd_draw_fill_rect(bm,
        (struct zd_rect){ r.x + 1, r.y + 35, r.w - 2, 1 }, edge);
    /* top inner highlight */
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + t->radius_window, r.y + 1,
                          r.w - 2 * t->radius_window, 1 },
        ZD_COLOR_WHITE, t->scheme == ZD_THEME_LIGHT ? 120 : 26);

    /* traffic dots */
    for (i = 0; i < 3; ++i) {
        uint32_t dot = i == 0 ? 0xFFFF5F57u : (i == 1 ? 0xFFFFBD2Eu : 0xFF28C840u);
        zd_draw_fill_circle(bm, r.x + 22 + i * 22, r.y + 18, 6, dot);
    }

    /* app icon tile + title */
    cx = r.x + 88;
    zd_draw_gradient_round_rect(bm, (struct zd_rect){ cx, r.y + 8, 20, 20 },
        6, icon_bg, zd_color_lerp(icon_bg, 0xFFFFFF, 60), 1, 255);
    zd_icon_draw(bm, cx + 10, r.y + 18, 12, icon, ZD_COLOR_WHITE);
    if (title)
        zd_font_draw(bm, cx + 28, r.y + 11, title,
                     t->text_primary, &zd_font_bold16);

    /* window controls: min / max / close, thin strokes, inside the
     * title bar at the right edge (24 px pitch, 10 px glyphs ending
     * 14 px from the edge — the session hit-test mirrors this). */
    {
        int32_t wx = r.x + r.w - 14; /* right glyph edge */

        zd_draw_fill_rect(bm, (struct zd_rect){ wx - 58, r.y + 17, 10, 2 },
                          t->text_secondary);
        zd_draw_stroke_round_rect(bm,
            (struct zd_rect){ wx - 34, r.y + 13, 10, 9 }, 2, 1,
            t->text_secondary);
        zd_draw_stroke_line(bm, wx - 10, r.y + 13, wx - 2, r.y + 21, 2,
                            t->text_secondary);
        zd_draw_stroke_line(bm, wx - 2, r.y + 13, wx - 10, r.y + 21, 2,
                            t->text_secondary);
    }
    (void)bar;
}

/* ---- controls ---- */

void zd_paint_pill_button(struct zd_bitmap *bm, struct zd_rect r,
                          const struct zd_theme *t, const char *label,
                          int gradient) {
    if (!bm || !t)
        return;
    if (gradient)
        zd_draw_gradient_round_rect(bm, r, r.h / 2, t->accent, t->accent_alt,
                                    1, 255);
    else
        zd_draw_fill_round_rect(bm, r, r.h / 2, t->surface_elevated);
    if (label) {
        int32_t tw = zd_font_width(&zd_font_bold16, label);
        int32_t th = zd_font_bold16.ascent + zd_font_bold16.descent;
        zd_font_draw(bm, r.x + (r.w - tw) / 2, r.y + (r.h - th) / 2, label,
                     gradient ? ZD_COLOR_WHITE : t->text_primary,
                     &zd_font_bold16);
    }
}

void zd_paint_chip(struct zd_bitmap *bm, struct zd_rect r,
                   const struct zd_theme *t, const char *label, int active) {
    if (!bm || !t)
        return;
    if (active)
        zd_draw_fill_round_rect(bm, r, r.h / 2, t->accent);
    else
        zd_draw_blend_round_rect(bm, r, r.h / 2, t->surface_elevated, 255);
    if (label) {
        int32_t tw = zd_font_width(&zd_font_reg11, label);
        int32_t th = zd_font_reg11.ascent + zd_font_reg11.descent;
        zd_font_draw(bm, r.x + (r.w - tw) / 2, r.y + (r.h - th) / 2, label,
                     active ? ZD_COLOR_WHITE : t->text_secondary,
                     &zd_font_reg11);
    }
}

void zd_paint_toggle(struct zd_bitmap *bm, int32_t x, int32_t y,
                     const struct zd_theme *t, int on, uint32_t color) {
    uint32_t track;
    if (!bm || !t)
        return;
    track = on ? color : zd_color_lerp(t->surface, t->text_secondary, 60);
    zd_draw_fill_pill(bm, (struct zd_rect){ x, y, 46, 26 }, track);
    if (on)
        zd_draw_fill_circle(bm, x + 33, y + 13, 10, ZD_COLOR_WHITE);
    else
        zd_draw_fill_circle(bm, x + 13, y + 13, 10, ZD_COLOR_WHITE);
}

void zd_paint_slider(struct zd_bitmap *bm, struct zd_rect r,
                     const struct zd_theme *t, int value256, uint32_t color) {
    struct zd_rect track;
    int32_t fx;
    if (!bm || !t || value256 < 0)
        return;
    if (value256 > 255)
        value256 = 255;
    track = (struct zd_rect){ r.x, r.y + r.h / 2 - 3, r.w, 6 };
    zd_draw_fill_pill(bm, track, zd_color_lerp(t->surface, t->text_secondary,
                                               60));
    fx = (int32_t)((int64_t)r.w * value256 / 255);
    if (fx > 0)
        zd_draw_fill_pill(bm, (struct zd_rect){ track.x, track.y, fx, 6 },
                          color);
    zd_draw_fill_circle(bm, track.x + fx, track.y + 3, 10, ZD_COLOR_WHITE);
}

void zd_paint_search_pill(struct zd_bitmap *bm, struct zd_rect r,
                          const struct zd_theme *t, const char *text) {
    if (!bm || !t)
        return;
    zd_draw_fill_pill(bm, r, t->surface_elevated);
    zd_icon_draw(bm, r.x + 22, r.y + r.h / 2, 14, ZD_ICON_SEARCH,
                 t->text_secondary);
    if (text)
        zd_font_draw(bm, r.x + 40, r.y + (r.h - (zd_font_reg14.ascent +
                     zd_font_reg14.descent)) / 2, text,
                     t->text_secondary, &zd_font_reg14);
}

/* ---- Dynamic Capsule ---- */

static void capsule_base(struct zd_bitmap *bm, struct zd_rect r) {
    zd_draw_fill_pill(bm, r, ZD_COLOR_CAPSULE);
}

void zd_paint_capsule_music(struct zd_bitmap *bm, struct zd_rect r,
                            const struct zd_theme *t) {
    int32_t i;
    (void)t;
    if (!bm)
        return;
    capsule_base(bm, r);
    /* album chip */
    zd_draw_gradient_round_rect(bm,
        (struct zd_rect){ r.x + 5, r.y + 5, r.h - 10, r.h - 10 }, 7,
        ZD_COLOR_VIOLET, ZD_COLOR_CORAL, 1, 255);
    zd_icon_draw(bm, r.x + 5 + (r.h - 10) / 2, r.y + r.h / 2, 12,
                 ZD_ICON_MUSIC, ZD_COLOR_WHITE);
    /* animated equalizer bars */
    for (i = 0; i < 5; ++i) {
        int32_t bh = 5 + ((i * 9 + i * i * 3) % 14);
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ r.x + r.h + 2 + i * 7,
                              r.y + (r.h - bh) / 2, 4, bh },
            2, i % 2 ? ZD_COLOR_MINT : ZD_COLOR_SKY);
    }
    zd_icon_draw(bm, r.x + r.w - 14, r.y + r.h / 2, 12, ZD_ICON_PLAY,
                 ZD_COLOR_WHITE);
}

void zd_paint_capsule_progress(struct zd_bitmap *bm, struct zd_rect r,
                               const struct zd_theme *t, int value256) {
    (void)t;
    if (!bm || value256 < 0)
        return;
    if (value256 > 255)
        value256 = 255;
    capsule_base(bm, r);
    zd_draw_fill_round_rect(bm, (struct zd_rect){ r.x + 5, r.y + 5, 18, 18 },
        5, ZD_COLOR_MINT);
    zd_icon_draw(bm, r.x + 14, r.y + r.h / 2, 11, ZD_ICON_DOWNLOAD,
                 ZD_COLOR_WHITE);
    zd_draw_fill_pill(bm,
        (struct zd_rect){ r.x + 30, r.y + r.h / 2 - 3, r.w - 40, 6 },
        ZD_XRGB(0x2A, 0x2F, 0x38));
    if (value256 > 0)
        zd_draw_fill_pill(bm,
            (struct zd_rect){ r.x + 30, r.y + r.h / 2 - 3,
                              (r.w - 40) * value256 / 255, 6 },
            ZD_COLOR_MINT);
}

/* ---- ZERO Bar ---- */

void zd_paint_bar(struct zd_bitmap *bm, int32_t width,
                  const struct zd_theme *t, const char *clock_text) {
    static const enum zd_draw_icon pins[6] = {
        ZD_ICON_FOLDER, ZD_ICON_TERMINAL, ZD_ICON_ENVELOPE,
        ZD_ICON_CALENDAR, ZD_ICON_IMAGE, ZD_ICON_GEAR
    };
    static const uint32_t pin_bg[6] = {
        ZD_COLOR_ELECTRIC_BLUE, ZD_XRGB(0x33, 0x3F, 0x52), ZD_COLOR_SKY,
        ZD_COLOR_CORAL, ZD_COLOR_VIOLET, ZD_XRGB(0x64, 0x74, 0x8B)
    };
    struct zd_rect bar;
    int32_t i, x, y, npins;
    int wide = width >= 900;

    if (!bm || !t)
        return;
    /* Adaptive floating bar (DESIGN_UI_UX.md 4.1: the bar compresses on
     * small displays): full layout from 900px, compact below. */
    bar.w = ZD_PAINT_MIN(width * 2 / 3, 920);
    bar.h = 60;
    if (bar.w < 320)
        bar.w = ZD_PAINT_MIN(width - 16, 320);
    bar.x = (width - bar.w) / 2;
    bar.y = bm->height - bar.h - 14;

    zd_draw_soft_shadow(bm, bar, 18, 6, 50);
    zd_draw_blend_round_rect(bm, bar, 20, t->surface_glass, 240);
    zd_draw_stroke_round_rect(bm, bar, 20, 1, t->hairline);
    x = bar.x + 14;
    y = bar.y + (bar.h - 40) / 2;

    /* start tile: gradient squircle with the ZERO mark */
    zd_draw_gradient_round_rect(bm, (struct zd_rect){ x, y, 40, 40 },
        12, t->accent, t->accent_alt, 1, 255);
    for (i = 0; i < 4; ++i)
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ x + 10 + (i % 2) * 12, y + 10 + (i / 2) * 12,
                              8, 8 }, 2, ZD_COLOR_WHITE);
    x += 52;

    if (wide) {
        zd_paint_search_pill(bm,
            (struct zd_rect){ x, y + 5, 180, 30 }, t, "Search anything...");
        x += 192;
    }

    /* pinned apps */
    npins = wide ? 6 : 4;
    for (i = 0; i < npins; ++i) {
        zd_draw_gradient_round_rect(bm,
            (struct zd_rect){ x, y + 2, 36, 36 }, 11, pin_bg[i],
            zd_color_lerp(pin_bg[i], 0xFFFFFF, 60), 1, 255);
        zd_icon_draw(bm, x + 18, y + 20, 18, pins[i], ZD_COLOR_WHITE);
        x += 46;
    }
    x += 10;

    /* Dynamic Capsule (music event) where there is room for it */
    if (bar.x + bar.w - x > 240) {
        zd_paint_capsule_music(bm, (struct zd_rect){ x, y + 5, 120, 30 }, t);
        x += 136;
    }

    /* status cluster */
    zd_icon_draw(bm, x + 10, y + 20, 15, ZD_ICON_WIFI, t->text_secondary);
    zd_icon_draw(bm, x + 34, y + 20, 15, ZD_ICON_BATTERY, t->text_secondary);
    x += 54;
    if (clock_text) {
        int32_t th = zd_font_reg14.ascent + zd_font_reg14.descent;
        int32_t tw = zd_font_width(&zd_font_reg14, clock_text);
        if (x + tw < bar.x + bar.w - 10)
            zd_font_draw(bm, bar.x + bar.w - 10 - tw,
                         y + 20 - th / 2, clock_text,
                         t->text_primary, &zd_font_reg14);
    }
}

void zd_paint_bar_strip(struct zd_bitmap *bm, const struct zd_theme *t,
                        const char *label, const char *clock_text,
                        int32_t panel_h) {
    struct zd_rect strip;
    int32_t h, x, right;

    if (!bm || !bm->pixels || !t)
        return;
    h = t->bar_height;
    strip.x = 0;
    strip.y = panel_h - h;
    strip.w = bm->width;
    strip.h = h;
    if (zd_rect_empty(strip))
        return;

    /* flat glass strip with a hairline top edge */
    zd_draw_blend_rect(bm, strip, t->surface_glass, 235);
    zd_draw_fill_rect(bm,
        (struct zd_rect){ strip.x, strip.y, strip.w, 1 }, t->hairline);

    x = 12;
    /* start tile */
    zd_draw_gradient_round_rect(bm,
        (struct zd_rect){ x, strip.y + (h - 24) / 2, 24, 24 },
        7, t->accent, t->accent_alt, 1, 255);
    x += 34;

    if (label) {
        int32_t th = zd_font_reg11.ascent + zd_font_reg11.descent;
        zd_font_draw(bm, x, strip.y + (h - th) / 2, label,
                     t->text_secondary, &zd_font_reg11);
        x += zd_font_width(&zd_font_reg11, label) + 16;
    }

    /* right cluster: status icons + clock */
    right = strip.w - 12;
    if (clock_text) {
        int32_t tw = zd_font_width(&zd_font_reg14, clock_text);
        int32_t th = zd_font_reg14.ascent + zd_font_reg14.descent;
        right -= tw;
        zd_font_draw(bm, right, strip.y + (h - th) / 2, clock_text,
                     t->text_primary, &zd_font_reg14);
        right -= 16;
    }
    right -= 12;
    zd_icon_draw(bm, right, strip.y + h / 2, 15, ZD_ICON_BATTERY,
                 t->text_secondary);
    right -= 24;
    zd_icon_draw(bm, right, strip.y + h / 2, 15, ZD_ICON_WIFI,
                 t->text_secondary);
}

/* ---- data-viz helpers (widgets) ---- */

void zd_paint_sparkline(struct zd_bitmap *bm, struct zd_rect r,
                        uint32_t color, uint32_t seed) {
    int32_t x, prev_y = r.y + r.h / 2;
    if (!bm || r.w < 2 || r.h < 2)
        return;
    for (x = 0; x < r.w; ++x) {
        uint32_t n = (seed + (uint32_t)x * 37u + ((uint32_t)x >> 2) * 11u);
        int32_t amp = (int32_t)((n * 2654435761u >> 26) & 7u) - 3;
        int32_t y = r.y + r.h / 2 + amp * r.h / 16;
        if (y < r.y)
            y = r.y;
        if (y > r.y + r.h - 1)
            y = r.y + r.h - 1;
        if (x > 0)
            zd_draw_stroke_line(bm, r.x + x - 1, prev_y, r.x + x, y, 3,
                                color);
        prev_y = y;
    }
}

/* ---- showcase content: widgets and demo windows (boot desktop) ---- */

void zd_paint_widget_weather(struct zd_bitmap *bm, struct zd_rect r,
                             const struct zd_theme *t) {
    static const char *const days[4] = { "Mon", "Tue", "Wed", "Thu" };
    static const char *const temps[4] = { "19°", "20°", "18°", "17°" };
    int32_t i, x0;
    if (!bm || !t)
        return;
    zd_paint_card(bm, r, t);
    zd_font_draw(bm, r.x + 18, r.y + 16, "Lucknow", t->text_secondary,
                 &zd_font_reg11);
    zd_paint_sun_cloud(bm, r.x + r.w - 52, r.y + 56, 64);
    zd_font_draw(bm, r.x + 18, r.y + 38, "18°", t->text_primary,
                 &zd_font_bold28);
    zd_font_draw(bm, r.x + 18, r.y + 88, "Partly cloudy", t->text_primary,
                 &zd_font_reg14);
    zd_font_draw(bm, r.x + 18, r.y + 108, "H: 21°   L: 13°",
                 t->text_secondary, &zd_font_reg11);
    /* 4-day forecast row */
    x0 = r.x + 14;
    for (i = 0; i < 4; ++i) {
        int32_t cx = x0 + i * ((r.w - 28) / 4) + (r.w - 28) / 8;
        zd_icon_draw(bm, cx, r.y + 140, 13, ZD_ICON_CLOUD_SUN,
                     t->text_secondary);
        zd_font_draw_c(bm, cx, r.y + 156, days[i], t->text_secondary,
                       &zd_font_reg11);
        zd_font_draw_c(bm, cx, r.y + 172, temps[i], t->text_primary,
                       &zd_font_reg11);
    }
}

void zd_paint_widget_system(struct zd_bitmap *bm, struct zd_rect r,
                            const struct zd_theme *t) {
    static const struct {
        const char *name, *pct;
        enum zd_draw_icon icon;
        uint32_t color;
        uint32_t seed;
    } rows[3] = {
        { "CPU",    "24%", ZD_ICON_CHIP,  ZD_COLOR_ELECTRIC_BLUE, 11 },
        { "Memory", "62%", ZD_ICON_CHART, ZD_COLOR_VIOLET,        47 },
        { "Disk",   "48%", ZD_ICON_DOWNLOAD, ZD_COLOR_MINT,       83 },
    };
    int32_t i;
    if (!bm || !t)
        return;
    zd_paint_card(bm, r, t);
    zd_font_draw(bm, r.x + 44, r.y + 16, "System", t->text_primary,
                 &zd_font_bold16);
    zd_icon_draw(bm, r.x + 24, r.y + 23, 15, ZD_ICON_CHIP, t->accent);
    for (i = 0; i < 3; ++i) {
        int32_t ry = r.y + 52 + i * 44;
        zd_icon_draw(bm, r.x + 24, ry + 10, 14, rows[i].icon, rows[i].color);
        zd_font_draw(bm, r.x + 42, ry, rows[i].name, t->text_secondary,
                     &zd_font_reg11);
        zd_font_draw(bm, r.x + 42, ry + 14, rows[i].pct, t->text_primary,
                     &zd_font_bold16);
        zd_paint_sparkline(bm,
            (struct zd_rect){ r.x + 110, ry + 6, r.w - 130, 18 },
            rows[i].color, rows[i].seed);
    }
}

void zd_paint_window_terminal(struct zd_bitmap *bm, struct zd_rect r,
                              const struct zd_theme *t) {
    static const struct {
        const char *text;
        uint32_t color;
        int bold;
    } rows[7] = {
        { "zeroos:~ $ make elf",        ZD_COLOR_MINT,  1 },
        { "  CC  kernel/kernel.c",      ZD_XRGB(0x94, 0xA3, 0xB8), 0 },
        { "  LD  build/zeroos.elf",     ZD_XRGB(0x94, 0xA3, 0xB8), 0 },
        { "boot: kernel ready",         ZD_XRGB(0xCB, 0xD5, 0xE1), 0 },
        { "zeroos:~ $ session &",       ZD_COLOR_MINT,  1 },
        { "[1] 42",                     ZD_XRGB(0x94, 0xA3, 0xB8), 0 },
        { "zeroos:~ $",                 ZD_COLOR_MINT,  1 },
    };
    const struct zd_theme *dark = t;
    struct zd_theme store;
    int32_t i, line_h = 20;
    if (!bm || !t)
        return;
    store = zd_theme_make(ZD_THEME_DARK);
    dark = &store;
    zd_paint_window(bm, r, dark, "Terminal.app", ZD_ICON_TERMINAL,
                    ZD_COLOR_ELECTRIC_BLUE);
    /* deep terminal body */
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + 1, r.y + 37, r.w - 2, r.h - 38 },
        ZD_XRGB(0x0B, 0x11, 0x20), 255);
    for (i = 0; i < 7; ++i) {
        if (r.y + 54 + (i + 1) * line_h > r.y + r.h - 4)
            break;  /* window too short for more lines */
        zd_font_draw(bm, r.x + 20, r.y + 54 + i * line_h, rows[i].text,
                     rows[i].color,
                     rows[i].bold ? &zd_font_bold16 : &zd_font_reg14);
    }
    /* block cursor after the live prompt */
    if (r.y + 54 + 7 * line_h <= r.y + r.h - 4)
        zd_draw_fill_rect(bm,
            (struct zd_rect){ r.x + 20 + zd_font_width(&zd_font_bold16,
                              "zeroos:~ $") + 4, r.y + 54 + 6 * line_h, 8, 15 },
            ZD_COLOR_MINT);
    /* focused window ring */
    zd_draw_stroke_round_rect(bm, r, dark->radius_window, 2,
                              dark->accent);
}

void zd_paint_window_files(struct zd_bitmap *bm, struct zd_rect r,
                           const struct zd_theme *t) {
    static const struct {
        const char *name;
        enum zd_draw_icon icon;
        int active;
    } side[4] = {
        { "Home",      ZD_ICON_HOME,         1 },
        { "Desktop",   ZD_ICON_FOLDER_OPEN,  0 },
        { "Documents", ZD_ICON_FOLDER,       0 },
        { "Downloads", ZD_ICON_DOWNLOAD,     0 },
    };
    static const struct {
        const char *name, *date, *size;
        enum zd_draw_icon icon;
        uint32_t bg;
    } files[5] = {
        { "Project Aurora",  "Today 10:42 AM", "—",      ZD_ICON_FOLDER,      ZD_COLOR_ELECTRIC_BLUE },
        { "Design v2.fig",   "Today 9:17 AM",  "4.2 MB", ZD_ICON_IMAGE,       ZD_COLOR_VIOLET },
        { "Roadmap Q2.pdf",  "Yesterday",      "2.8 MB", ZD_ICON_ENVELOPE,    ZD_COLOR_CORAL },
        { "Meeting notes",   "Apr 14, 2025",   "12 KB",  ZD_ICON_TERMINAL,    ZD_COLOR_MINT },
        { "IMG_0421.png",    "Apr 13, 2025",   "3.6 MB", ZD_ICON_IMAGE,       ZD_COLOR_SKY },
    };
    const struct zd_theme *light = t;
    struct zd_theme store;
    int32_t i, sx, lx;
    if (!bm || !t)
        return;
    store = zd_theme_make(ZD_THEME_LIGHT);
    light = &store;
    zd_paint_window(bm, r, light, "Files", ZD_ICON_FOLDER, ZD_COLOR_SKY);

    /* toolbar: nav pills + path + search */
    sx = r.x + 12;
    zd_draw_fill_pill(bm, (struct zd_rect){ sx, r.y + 44, 28, 24 },
                      light->surface_elevated);
    zd_font_draw_c(bm, sx + 14, r.y + 50, "\u2190", light->text_primary,
                   &zd_font_bold16);
    zd_draw_fill_pill(bm, (struct zd_rect){ sx + 34, r.y + 44, 28, 24 },
                      light->surface_elevated);
    zd_font_draw_c(bm, sx + 48, r.y + 50, "\u2192", light->text_primary,
                   &zd_font_bold16);
    zd_draw_fill_pill(bm, (struct zd_rect){ sx + 74, r.y + 44, 120, 24 },
                      light->surface_elevated);
    zd_icon_draw(bm, sx + 92, r.y + 56, 13, ZD_ICON_HOME, light->text_secondary);
    zd_font_draw(bm, sx + 104, r.y + 50, "Home", light->text_primary,
                 &zd_font_reg11);
    if (r.w > 380)
        zd_paint_search_pill(bm,
            (struct zd_rect){ r.x + r.w - 186, r.y + 44, 174, 24 },
            light, "Search files...");

    /* sidebar */
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + 1, r.y + 78, 132, r.h - 79 },
        light->surface_glass, 130);
    zd_draw_fill_rect(bm,
        (struct zd_rect){ r.x + 132, r.y + 78, 1, r.h - 79 }, light->hairline);
    for (i = 0; i < 4; ++i) {
        int32_t ry = r.y + 92 + i * 32;
        if (ry + 28 > r.y + r.h - 6)
            break;  /* window too short for more rows */
        if (side[i].active)
            zd_draw_fill_round_rect(bm,
                (struct zd_rect){ r.x + 10, ry, 112, 26 }, 8,
                light->accent);
        zd_icon_draw(bm, r.x + 28, ry + 13, 14, side[i].icon,
                     side[i].active ? ZD_COLOR_WHITE : light->text_secondary);
        zd_font_draw(bm, r.x + 46, ry + 7, side[i].name,
                     side[i].active ? ZD_COLOR_WHITE : light->text_primary,
                     &zd_font_reg14);
    }

    /* file list */
    lx = r.x + 148;
    zd_font_draw(bm, lx, r.y + 88, "Quick access", light->text_secondary,
                 &zd_font_reg11);
    for (i = 0; i < 5; ++i) {
        int32_t ry = r.y + 110 + i * 34;
        if (ry + 28 > r.y + r.h - 6)
            break;  /* window too short for more rows */
        if (files[i].icon == ZD_ICON_FOLDER)
            zd_draw_folder3d(bm, (struct zd_rect){ lx, ry, 28, 25 },
                             files[i].bg);
        else {
            zd_draw_gradient_round_rect(bm,
                (struct zd_rect){ lx, ry, 26, 26 }, 8, files[i].bg,
                zd_color_lerp(files[i].bg, 0xFFFFFF, 70), 1, 255);
            zd_icon_draw(bm, lx + 13, ry + 13, 13, files[i].icon,
                         ZD_COLOR_WHITE);
        }
        zd_font_draw(bm, lx + 38, ry + 2, files[i].name, light->text_primary,
                     &zd_font_reg14);
        if (r.w > 340) {
            zd_font_draw(bm, lx + 38, ry + 18, files[i].date,
                         light->text_muted, &zd_font_reg11);
            int32_t tw = zd_font_width(&zd_font_reg11, files[i].size);
            zd_font_draw(bm, r.x + r.w - 18 - tw, ry + 2, files[i].size,
                         light->text_muted, &zd_font_reg11);
        }
    }
}

/* ================= premium primitives (mockup-grade) ================= */


/* ================= premium primitives (mockup-grade) ================= */

/* angle: 256 units per turn, sin/cos in -256..256 */
static const int16_t qsin_tab[65] = {
    0, 6, 13, 19, 25, 31, 38, 44,
    50, 56, 62, 68, 74, 80, 86, 92,
    98, 104, 109, 115, 121, 126, 132, 137,
    142, 147, 152, 157, 162, 167, 172, 177,
    181, 185, 190, 194, 198, 202, 206, 209,
    213, 216, 220, 223, 226, 229, 231, 234,
    237, 239, 241, 243, 245, 247, 248, 250,
    251, 252, 253, 254, 255, 255, 256, 256,
    256,
};

static int32_t zsin256(int32_t t) {
    t &= 255;
    if (t <= 64)
        return qsin_tab[t];
    if (t <= 128)
        return qsin_tab[128 - t];
    if (t <= 192)
        return -qsin_tab[t - 128];
    return -qsin_tab[256 - t];
}

static int32_t zcos256(int32_t t) {
    return zsin256(t + 64);
}

/* Glossy app tile: vertical gradient + inner top gloss + soft rim. */
void zd_paint_app_tile(struct zd_bitmap *bm, struct zd_rect r,
                       uint32_t top, uint32_t bottom) {
    if (!bm)
        return;
    if (r.w < 4 || r.h < 4)
        return;
    zd_draw_soft_shadow(bm, r, 6, 2, 36);
    zd_draw_gradient_round_rect(bm, r, r.w / 4 > 4 ? r.w / 4 : 4,
                                top, bottom, 1, 255);
    /* gloss band */
    zd_draw_blend_round_rect(bm,
        (struct zd_rect){ r.x + 1, r.y + 1, r.w - 2, r.h / 2 },
        r.w / 4 > 4 ? r.w / 4 : 4, ZD_COLOR_WHITE, 42);
    /* bottom rim shade */
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + 2, r.y + r.h - 3, r.w - 4, 2 },
        ZD_COLOR_WHITE, 18);
}

void zd_paint_app_tile_icon(struct zd_bitmap *bm, struct zd_rect r,
                            uint32_t top, uint32_t bottom,
                            enum zd_draw_icon icon) {
    zd_paint_app_tile(bm, r, top, bottom);
    zd_icon_draw(bm, r.x + r.w / 2, r.y + r.h / 2, r.w * 5 / 8, icon,
                 ZD_COLOR_WHITE);
}

void zd_paint_app_tile_brand(struct zd_bitmap *bm, struct zd_rect r,
                             uint32_t top, uint32_t bottom,
                             enum zd_brand_icon icon, uint32_t fg) {
    zd_paint_app_tile(bm, r, top, bottom);
    zd_brand_draw(bm, r.x + r.w / 2, r.y + r.h / 2, r.w * 5 / 8, icon, fg);
}

/* 3D folder icon (mockup Files style): tab + back + front flap. */
void zd_draw_folder3d(struct zd_bitmap *bm, struct zd_rect r,
                      uint32_t base) {
    uint32_t dark = zd_color_lerp(base, 0x000000, 45);
    uint32_t light = zd_color_lerp(base, 0xFFFFFF, 85);
    int32_t tab_w = r.w * 44 / 100;
    int32_t tab_h = r.h * 18 / 100;
    int32_t front_y = r.y + r.h * 26 / 100;
    if (r.w < 8 || r.h < 8)
        return;
    zd_draw_soft_shadow(bm, r, 6, 2, 42);
    /* back panel + tab */
    zd_draw_fill_round_rect(bm, (struct zd_rect){ r.x, r.y + tab_h,
        r.w, r.h - tab_h }, 4, dark);
    zd_draw_fill_round_rect(bm, (struct zd_rect){ r.x, r.y,
        tab_w, tab_h * 2 }, 4, dark);
    /* front flap with vertical gradient */
    zd_draw_gradient_round_rect(bm,
        (struct zd_rect){ r.x, front_y, r.w, r.y + r.h - front_y },
        4, light, base, 1, 255);
    /* top fold highlight */
    zd_draw_blend_rect(bm,
        (struct zd_rect){ r.x + 2, front_y + 1, r.w - 4, 2 },
        ZD_COLOR_WHITE, 70);
}

/* Progress ring: track + colored arc (pct256 = 0..255). */
void zd_paint_ring(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                   int32_t radius, int32_t thick, int32_t pct256,
                   uint32_t color, uint32_t track) {
    int32_t i, steps;
    if (!bm || radius <= 0)
        return;
    if (pct256 < 0)
        pct256 = 0;
    if (pct256 > 255)
        pct256 = 255;
    steps = radius * 4;
    if (steps < 32)
        steps = 32;
    for (i = 0; i < steps; ++i) {
        int32_t a = 256 * i / steps;
        int32_t x = cx + zcos256(a) * radius / 256;
        int32_t y = cy + zsin256(a) * radius / 256;
        int32_t colored = 256 * i < 256 * pct256 * steps / 255;
        /* keep the arc solid: draw track only where the colored arc is not */
        if (colored || i * 256 >= pct256 * steps)
            zd_draw_fill_circle(bm, x, y, (thick - 1) / 2,
                                colored ? color : track);
    }
}

/* Weather illustration: sun with rays behind a soft cloud. */
void zd_paint_sun_cloud(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                        int32_t size) {
    uint32_t gold = ZD_XRGB(0xFD, 0xE0, 0x47);
    uint32_t gold2 = ZD_XRGB(0xFB, 0xBF, 0x24);
    uint32_t cloud = ZD_XRGB(0xF8, 0xFA, 0xFC);
    uint32_t cloud_sh = ZD_XRGB(0xC7, 0xD2, 0xFE);
    int32_t sun_r = size * 32 / 100;
    int32_t sun_x = cx - size * 18 / 100;
    int32_t sun_y = cy - size * 18 / 100;
    int32_t i;
    if (!bm || size < 12)
        return;
    /* rays */
    for (i = 0; i < 8; ++i) {
        int32_t x0 = sun_x + zcos256(i * 32) * (sun_r + 2) / 256;
        int32_t y0 = sun_y + zsin256(i * 32) * (sun_r + 2) / 256;
        int32_t x1 = sun_x + zcos256(i * 32) * (sun_r + size * 14 / 100) / 256;
        int32_t y1 = sun_y + zsin256(i * 32) * (sun_r + size * 14 / 100) / 256;
        zd_draw_stroke_line(bm, x0, y0, x1, y1, 3, gold2);
    }
    zd_draw_fill_circle(bm, sun_x, sun_y, sun_r, gold);
    zd_draw_fill_circle(bm, sun_x - sun_r / 4, sun_y - sun_r / 4,
                        sun_r / 2, ZD_XRGB(0xFE, 0xF3, 0xC7));
    /* cloud: shadow base + body + bumps */
    zd_draw_fill_pill(bm,
        (struct zd_rect){ cx - size * 40 / 100, cy + size * 10 / 100,
                          size * 72 / 100, size * 30 / 100 }, cloud_sh);
    zd_draw_fill_pill(bm,
        (struct zd_rect){ cx - size * 42 / 100, cy + size * 4 / 100,
                          size * 72 / 100, size * 28 / 100 }, cloud);
    zd_draw_fill_circle(bm, cx - size * 12 / 100, cy + size * 2 / 100,
                        size * 18 / 100, cloud);
    zd_draw_fill_circle(bm, cx + size * 12 / 100, cy + size * 8 / 100,
                        size * 13 / 100, cloud);
}

/* Flowing hero waves (browser hero art): stacked soft sine bands. */
void zd_paint_hero_waves(struct zd_bitmap *bm, struct zd_rect r,
                         uint32_t c1, uint32_t c2, uint32_t c3) {
    struct zd_rect bb;
    int32_t x, y, b;
    if (!bm || r.w < 4 || r.h < 4)
        return;
    bb = zd_draw_active_bounds(bm);
    /* base gradient fill */
    for (y = 0; y < r.h; ++y)
        zd_draw_blend_rect(bm, (struct zd_rect){ r.x, r.y + y, r.w, 1 },
            zd_color_lerp(c1, c2, (uint8_t)(y * 255 / (r.h > 1 ? r.h - 1 : 1))),
            255);
    /* three flowing bands with soft edges */
    for (b = 0; b < 3; ++b) {
        uint32_t col = b == 0 ? c2 : (b == 1 ? c3 : c1);
        int32_t amp = r.h * (10 + b * 4) / 100;
        int32_t base_y = r.h * (28 + b * 24) / 100;
        for (x = r.x; x < r.x + r.w; ++x) {
            int32_t wave = zsin256(((x - r.x) * 96 / r.w) + b * 60) * amp / 256;
            int32_t wy = r.y + base_y + wave;
            if (x < bb.x || x >= bb.x + bb.w)
                continue;
            for (y = wy; y < r.y + r.h; ++y) {
                int32_t d = y - wy;
                int32_t a = d < 12 ? 255 - d * 14 : 168;
                uint32_t *row;
                if (y < bb.y || y >= bb.y + bb.h)
                    continue;
                row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
                row[x] = zd_color_blend(row[x], col, (uint8_t)a);
            }
        }
    }
}


/* ==== Animated wallpapers ----------------------------------------------
 * Procedural, integer-only, zero file I/O, zero runtime allocation.
 * Styles are painted through the active clip rect so the shell can draw
 * picker thumbnails and damage strips without overpainting neighbours.
 *
 * Zero-load contract: the phase is stateless and derived from the clock,
 * so the wallpaper itself holds no timers and allocates nothing. Motion
 * costs a repaint only when a frame is already being presented; the
 * shell must not submit wallpaper damage while the compositor reports
 * deep idle (see docs/optimisation.md). */

uint32_t zd_wallpaper_phase(uint64_t now_ns) {
    /* ~8 ticks per second; full cycle 256 ticks = 32 s. Slow drift. */
    return (uint32_t)((now_ns / 125000000ULL) & 255u);
}

static void wall_min_base(struct zd_bitmap *bm, const struct zd_theme *t,
                          uint32_t seed) {
    struct zd_rect r = zd_draw_active_bounds(bm);
    int32_t x, y;
    uint32_t top = zd_color_lerp(0x0B1020u, t->accent, 10u);
    uint32_t bot = zd_color_lerp(0x1B2545u, t->accent, 16u);
    (void)seed;
    for (y = r.y; y < r.y + r.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        uint32_t k = r.h > 1
            ? (uint32_t)(y - r.y) * 255u / (uint32_t)(r.h - 1) : 0u;
        for (x = r.x; x < r.x + r.w; ++x)
            row[x] = zd_color_blend(top, bot, (uint8_t)k);
    }
}

/* style 0: aurora drift - three slow orbiting glow blobs */
static void wall_anim_aurora(struct zd_bitmap *bm, const struct zd_theme *t,
                             uint32_t phase, uint32_t seed) {
    struct zd_rect r = zd_draw_active_bounds(bm);
    int32_t cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    (void)seed;
    wall_min_base(bm, t, 0);
    zd_draw_blend_circle(bm,
        cx + (int32_t)zsin256((int32_t)(phase)) * r.w / 900,
        cy + (int32_t)zcos256((int32_t)(phase)) * r.h / 700,
        r.w / 3, ZD_COLOR_SKY, 110);
    zd_draw_blend_circle(bm,
        cx + (int32_t)zsin256((int32_t)(phase + 90)) * r.w / 700,
        cy + (int32_t)zcos256((int32_t)(phase + 90)) * r.h / 900,
        r.w / 3, ZD_COLOR_VIOLET, 105);
    zd_draw_blend_circle(bm,
        cx + (int32_t)zsin256((int32_t)(phase + 170)) * r.w / 800,
        cy + (int32_t)zcos256((int32_t)(phase + 170)) * r.h / 800,
        r.w / 4, ZD_COLOR_CORAL, 85);
}

/* style 1: wave lines - flowing sine ribbons, geometric and clean */
static void wall_anim_waves(struct zd_bitmap *bm, const struct zd_theme *t,
                            uint32_t phase, uint32_t seed) {
    static const uint32_t cols[6] = {
        ZD_COLOR_SKY, ZD_COLOR_VIOLET, ZD_COLOR_CORAL,
        ZD_COLOR_MINT, ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_SKY
    };
    struct zd_rect r = zd_draw_active_bounds(bm);
    int32_t i, x;
    wall_min_base(bm, t, seed);
    for (i = 0; i < 6; ++i) {
        int32_t base = r.y + r.h * (i + 1) / 7;
        int32_t amp = r.h / 14 + i * 2;
        int32_t prev_x = r.x, prev_y = base;
        for (x = r.x + 4; x <= r.x + r.w; x += 6) {
            int32_t u = (x - r.x) * 256 / (r.w > 1 ? r.w : 1);
            int32_t y = base + zsin256((u + (int32_t)phase * 2 + i * 40) & 255)
                              * amp / 256;
            zd_draw_stroke_line(bm, prev_x, prev_y, x, y,
                                i < 3 ? 3 : 2, cols[i]);
            prev_x = x;
            prev_y = y;
        }
    }
}

/* style 2: geo grid - dot lattice with rolling light waves */
static void wall_anim_grid(struct zd_bitmap *bm, const struct zd_theme *t,
                           uint32_t phase, uint32_t seed) {
    struct zd_rect r = zd_draw_active_bounds(bm);
    int32_t x, y;
    wall_min_base(bm, t, seed);
    for (y = r.y + 12; y < r.y + r.h; y += 22) {
        for (x = r.x + 12; x < r.x + r.w; x += 22) {
            int32_t w = zsin256(((x + y) / 10 + (int32_t)phase * 2) & 255);
            int32_t a = 26 + (w + 256) / 12;
            uint32_t col = (w > 120) ? ZD_COLOR_SKY :
                           (w < -120) ? ZD_COLOR_VIOLET : ZD_COLOR_WHITE;
            zd_draw_blend_circle(bm, x, y, 3, col, (uint8_t)a);
        }
    }
}

/* style 3: mesh drift - soft pastel fields, minimal mesh */
static void wall_anim_mesh(struct zd_bitmap *bm, const struct zd_theme *t,
                           uint32_t phase, uint32_t seed) {
    struct zd_rect r = zd_draw_active_bounds(bm);
    int32_t cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    wall_min_base(bm, t, seed);
    zd_draw_blend_circle(bm,
        cx + (int32_t)zsin256((int32_t)(phase + 30)) * r.w / 1100,
        cy - r.h / 4, r.w / 3, ZD_COLOR_SKY, 70);
    zd_draw_blend_circle(bm,
        cx - r.w / 4,
        cy + (int32_t)zcos256((int32_t)(phase + 60)) * r.h / 900,
        r.w / 3, ZD_COLOR_VIOLET, 70);
    zd_draw_blend_circle(bm,
        cx + r.w / 4,
        cy + (int32_t)zsin256((int32_t)(phase + 120)) * r.h / 1000,
        r.w / 4, ZD_XRGB(0xFB, 0xBF, 0x73), 55);
    zd_draw_blend_circle(bm,
        cx + (int32_t)zcos256((int32_t)(phase + 200)) * r.w / 900,
        cy + r.h / 4, r.w / 4, ZD_COLOR_MINT, 55);
}

/* style 4: starfield - drifting stars with slow twinkle */
static void wall_anim_stars(struct zd_bitmap *bm, const struct zd_theme *t,
                            uint32_t phase, uint32_t seed) {
    struct zd_rect r = zd_draw_active_bounds(bm);
    uint32_t s = seed ? seed : 0x9E3779B9u;
    int32_t i;
    wall_min_base(bm, t, seed);
    for (i = 0; i < 90; ++i) {
        int32_t x, y, a;
        s = s * 1103515245u + 12345u;
        x = r.x + (int32_t)((s >> 8) % (uint32_t)(r.w > 1 ? r.w : 1));
        s = s * 1103515245u + 12345u;
        y = r.y + (int32_t)((s >> 8) % (uint32_t)(r.h > 1 ? r.h : 1));
        a = 40 + (zsin256((int32_t)((phase + (uint32_t)i * 7u) & 255u))
                  + 256) / 6;
        if (a > 255)
            a = 255;
        zd_draw_blend_circle(bm, x, y, (i % 7 == 0) ? 2 : 1,
            (i % 5 == 0) ? ZD_COLOR_SKY : ZD_COLOR_WHITE, (uint8_t)a);
    }
}

uint32_t zd_wallpaper_styles(void) {
    return 5u;
}

void zd_wallpaper_paint_rect(struct zd_bitmap *bm, const struct zd_theme *t,
                             uint32_t style, uint32_t phase, uint32_t seed,
                             struct zd_rect r) {
    if (!bm || !bm->pixels || !t || zd_rect_empty(r))
        return;
    zd_draw_clip(bm, r);
    switch (style % 5u) {
    case 0: wall_anim_aurora(bm, t, phase, seed); break;
    case 1: wall_anim_waves(bm, t, phase, seed); break;
    case 2: wall_anim_grid(bm, t, phase, seed); break;
    case 3: wall_anim_mesh(bm, t, phase, seed); break;
    default: wall_anim_stars(bm, t, phase, seed); break;
    }
    zd_draw_clip_off();
}

void zd_wallpaper_paint(struct zd_bitmap *bm, const struct zd_theme *t,
                        uint32_t style, uint32_t phase, uint32_t seed) {
    if (!bm || !bm->pixels)
        return;
    zd_wallpaper_paint_rect(bm, t, style, phase, seed,
                            (struct zd_rect){ 0, 0, bm->width, bm->height });
}
