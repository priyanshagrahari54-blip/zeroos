/* ZEROOS shell component painters.  See paint.h.  Freestanding: no libc. */
#include <zeroos/desktop/paint.h>

#define ZD_PAINT_MIN(a, b) ((a) < (b) ? (a) : (b))
#define ZD_PAINT_MAX(a, b) ((a) > (b) ? (a) : (b))

/* 5-stop flowing palette: mint -> sky -> violet -> coral -> warm pink. */
static uint32_t wall_grad(uint8_t t) {
    static const uint32_t stops[5] = {
        ZD_XRGB(0x5E, 0xEA, 0xD4), /* mint   */
        ZD_XRGB(0x60, 0xA5, 0xFA), /* sky    */
        ZD_XRGB(0x8B, 0x5C, 0xF6), /* violet */
        ZD_XRGB(0xF4, 0x72, 0xB6), /* pink   */
        ZD_XRGB(0xFB, 0xBF, 0x73)  /* warm   */
    };
    if (t < 64)
        return zd_color_lerp(stops[0], stops[1], (uint8_t)(t * 4));
    if (t < 128)
        return zd_color_lerp(stops[1], stops[2], (uint8_t)((t - 64) * 4));
    if (t < 192)
        return zd_color_lerp(stops[2], stops[3], (uint8_t)((t - 128) * 4));
    return zd_color_lerp(stops[3], stops[4], (uint8_t)((t - 192) * 4));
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
        /* intersect glow box with the active bounds */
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
            /* Smooth two-axis diagonal ramp (0..255).  No wraparound, so
             * no seam streaks across the wallpaper. */
            uint32_t u = bm->width > 1
                ? (uint32_t)x * 255u / (uint32_t)(bm->width - 1) : 0u;
            uint32_t v = bm->height > 1
                ? (uint32_t)y * 255u / (uint32_t)(bm->height - 1) : 0u;
            uint32_t tt = (u + v + (seed & 0x3Fu)) >> 1;
            row[x] = wall_grad((uint8_t)(tt > 255u ? 255u : tt));
        }
    }
    /* Flow blobs — big, soft, overlapping (aurora-like waves). */
    wall_ellipse(bm, bm->width * 3 / 4, bm->height / 5,
                 bm->width / 2, bm->height / 2,
                 ZD_COLOR_SKY, 150);
    wall_ellipse(bm, bm->width / 6, bm->height * 3 / 4,
                 bm->width / 2, bm->height / 2,
                 ZD_COLOR_CORAL, 110);
    wall_ellipse(bm, bm->width / 2, bm->height / 2,
                 bm->width / 3, bm->height / 2,
                 ZD_COLOR_VIOLET, 130);
    wall_ellipse(bm, bm->width * 7 / 8, bm->height * 7 / 8,
                 bm->width / 3, bm->height / 3,
                 ZD_COLOR_MINT, 120);

    if (t->scheme == ZD_THEME_DARK)
        zd_draw_blend_rect(bm,
            (struct zd_rect){ 0, 0, bm->width, bm->height },
            t->bg, 150);
}

void zd_paint_glass(struct zd_bitmap *bm, struct zd_rect r,
                    const struct zd_theme *t, int32_t radius) {
    zd_draw_soft_shadow(bm, r, radius, 12, t->shadow_alpha);
    zd_draw_blend_round_rect(bm, r, radius, t->surface_glass, t->glass_alpha);
    zd_draw_stroke_round_rect(bm, r, radius, 1, t->hairline);
}

void zd_paint_window(struct zd_bitmap *bm, struct zd_rect r,
                     const struct zd_theme *t, const char *title,
                     enum zd_draw_icon icon, uint32_t icon_bg) {
    int32_t radius = t->radius_window;
    int32_t cy = r.y + 20;
    struct zd_rect dots;

    if (!bm || zd_rect_empty(r))
        return;
    zd_draw_soft_shadow(bm, r, radius, 18, (uint8_t)(t->shadow_alpha + 20));
    zd_draw_fill_round_rect(bm, r, radius, t->surface);
    zd_draw_stroke_round_rect(bm, r, radius, 1, t->hairline);

    /* traffic dots */
    zd_draw_fill_circle(bm, r.x + 18, cy, 5, ZD_COLOR_CORAL);
    zd_draw_fill_circle(bm, r.x + 36, cy, 5, ZD_XRGB(0xFB, 0xBF, 0x73));
    zd_draw_fill_circle(bm, r.x + 54, cy, 5, ZD_COLOR_MINT);

    /* icon tile + title */
    dots = (struct zd_rect){ r.x + 72, r.y + 8, 24, 24 };
    zd_draw_icon_tile(bm, dots, icon_bg, icon, ZD_COLOR_WHITE);
    zd_draw_text(bm, r.x + 104, r.y + 14, title ? title : "",
                 t->text_primary, 2);

    /* minimize / maximize / close (X from two diagonals) */
    zd_draw_fill_rect(bm,
        (struct zd_rect){ r.x + r.w - 78, cy - 1, 12, 2 }, t->text_muted);
    zd_draw_stroke_round_rect(bm,
        (struct zd_rect){ r.x + r.w - 56, cy - 6, 12, 12 }, 2, 1,
        t->text_muted);
    {
        int32_t i;
        for (i = 0; i < 9; ++i) {
            zd_draw_fill_rect(bm,
                (struct zd_rect){ r.x + r.w - 30 + i, cy - 5 + i, 2, 2 },
                t->text_muted);
            zd_draw_fill_rect(bm,
                (struct zd_rect){ r.x + r.w - 30 + i, cy + 3 - i, 2, 2 },
                t->text_muted);
        }
    }
}

void zd_paint_pill_button(struct zd_bitmap *bm, struct zd_rect r,
                          const struct zd_theme *t, const char *label,
                          int gradient) {
    int32_t tw;
    if (!bm || zd_rect_empty(r))
        return;
    if (gradient)
        zd_draw_gradient_pill(bm, r, t->accent, t->accent_alt, 0);
    else {
        zd_draw_fill_pill(bm, r, t->surface);
        zd_draw_stroke_round_rect(bm, r, r.h / 2, 1, t->hairline);
    }
    tw = zd_draw_text_width(label ? label : "", 1);
    zd_draw_text(bm, r.x + (r.w - tw) / 2, r.y + (r.h - 8) / 2,
                 label ? label : "",
                 gradient ? ZD_COLOR_WHITE : t->text_primary, 1);
}

void zd_paint_chip(struct zd_bitmap *bm, struct zd_rect r,
                   const struct zd_theme *t, const char *label, int active) {
    int32_t tw;
    if (!bm || zd_rect_empty(r))
        return;
    if (active)
        zd_draw_gradient_pill(bm, r, t->accent, t->accent_alt, 0);
    else {
        zd_draw_blend_round_rect(bm, r, r.h / 2, t->surface_glass,
                                 t->glass_alpha);
        zd_draw_stroke_round_rect(bm, r, r.h / 2, 1, t->hairline);
    }
    tw = zd_draw_text_width(label ? label : "", 1);
    zd_draw_text(bm, r.x + (r.w - tw) / 2, r.y + (r.h - 8) / 2,
                 label ? label : "",
                 active ? ZD_COLOR_WHITE : t->text_secondary, 1);
}

void zd_paint_toggle(struct zd_bitmap *bm, int32_t x, int32_t y,
                     const struct zd_theme *t, int on, uint32_t color) {
    struct zd_rect track = { x, y, 40, 22 };
    if (!bm)
        return;
    if (on)
        zd_draw_gradient_pill(bm, track,
                              color, zd_color_lerp(color, t->accent_alt, 120),
                              0);
    else
        zd_draw_fill_pill(bm, track, zd_color_lerp(t->surface,
                                                   t->hairline, 120));
    zd_draw_fill_circle(bm, on ? x + 29 : x + 11, y + 11, 8, ZD_COLOR_WHITE);
}

void zd_paint_slider(struct zd_bitmap *bm, struct zd_rect r,
                     const struct zd_theme *t, int value256, uint32_t color) {
    struct zd_rect track = { r.x, r.y + r.h / 2 - 3, r.w, 6 };
    struct zd_rect fill;
    int32_t kx;

    if (!bm || zd_rect_empty(r))
        return;
    value256 = ZD_PAINT_MAX(0, ZD_PAINT_MIN(255, value256));
    zd_draw_fill_pill(bm, track,
                      zd_color_lerp(t->surface, t->hairline, 140));
    fill = track;
    fill.w = (int32_t)((int64_t)r.w * value256 / 255);
    if (fill.w > 0)
        zd_draw_gradient_pill(bm, fill,
                              color, zd_color_lerp(color, t->accent_alt, 130),
                              0);
    kx = r.x + fill.w;
    zd_draw_fill_circle(bm, kx, r.y + r.h / 2, 8, ZD_COLOR_WHITE);
    zd_draw_ring(bm, kx, r.y + r.h / 2, 8, 1,
                 zd_color_lerp(t->hairline, t->text_muted, 80));
}

void zd_paint_search_pill(struct zd_bitmap *bm, struct zd_rect r,
                          const struct zd_theme *t, const char *text) {
    if (!bm || zd_rect_empty(r))
        return;
    zd_draw_blend_round_rect(bm, r, r.h / 2, t->surface_glass,
                             (uint8_t)(t->glass_alpha + 20 > 255 ?
                                       255 : t->glass_alpha + 20));
    zd_draw_stroke_round_rect(bm, r, r.h / 2, 1, t->hairline);
    zd_draw_icon(bm, r.x + 18, r.y + r.h / 2, 14, ZD_ICON_SEARCH,
                 t->text_muted);
    zd_draw_text(bm, r.x + 34, r.y + (r.h - 8) / 2,
                 text ? text : "", t->text_muted, 1);
}

static void capsule_base(struct zd_bitmap *bm, struct zd_rect r) {
    zd_draw_soft_shadow(bm, r, r.h / 2, 10, 60);
    zd_draw_fill_pill(bm, r, ZD_COLOR_CAPSULE);
}

void zd_paint_capsule_music(struct zd_bitmap *bm, struct zd_rect r,
                            const struct zd_theme *t) {
    static const int32_t bars[5] = { 6, 12, 9, 15, 8 };
    static const uint32_t bar_colors[5] = {
        ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_MINT, ZD_COLOR_CORAL,
        ZD_COLOR_SKY, ZD_COLOR_VIOLET
    };
    int32_t i, bx;

    if (!bm || zd_rect_empty(r))
        return;
    capsule_base(bm, r);
    /* album chip */
    zd_draw_gradient_round_rect(bm,
        (struct zd_rect){ r.x + 6, r.y + 6, r.h - 12, r.h - 12 },
        6, ZD_COLOR_VIOLET, ZD_COLOR_CORAL, 1, 255);
    /* equalizer */
    bx = r.x + r.h + 6;
    for (i = 0; i < 5; ++i) {
        int32_t hgt = bars[i] * r.h / 20;
        struct zd_rect b = { bx + i * 7, r.y + (r.h - hgt) / 2, 4, hgt };
        zd_draw_fill_round_rect(bm, b, 2, bar_colors[i]);
    }
    /* play glyph */
    zd_draw_icon(bm, r.x + r.w - 16, r.y + r.h / 2, 10, ZD_ICON_PLAY,
                 ZD_COLOR_WHITE);
    (void)t;
}

void zd_paint_capsule_progress(struct zd_bitmap *bm, struct zd_rect r,
                               const struct zd_theme *t, int value256) {
    struct zd_rect track;
    struct zd_rect fill;

    if (!bm || zd_rect_empty(r))
        return;
    value256 = ZD_PAINT_MAX(0, ZD_PAINT_MIN(255, value256));
    capsule_base(bm, r);
    zd_draw_icon(bm, r.x + 18, r.y + r.h / 2, 12, ZD_ICON_DOWNLOAD,
                 ZD_COLOR_WHITE);
    track = (struct zd_rect){ r.x + 34, r.y + r.h / 2 - 3, r.w - 74, 6 };
    zd_draw_fill_pill(bm, track, ZD_XRGB(0x2A, 0x2A, 0x38));
    fill = track;
    fill.w = (int32_t)((int64_t)track.w * value256 / 255);
    if (fill.w > 0)
        zd_draw_gradient_pill(bm, fill, ZD_COLOR_MINT, ZD_COLOR_SKY, 0);
    zd_draw_text(bm, r.x + r.w - 34, r.y + (r.h - 8) / 2, "...",
                 ZD_COLOR_WHITE, 1);
    (void)t;
}

void zd_paint_bar(struct zd_bitmap *bm, int32_t width,
                  const struct zd_theme *t, const char *clock_text) {
    static const enum zd_draw_icon pins[6] = {
        ZD_ICON_FOLDER, ZD_ICON_SEARCH, ZD_ICON_MUSIC,
        ZD_ICON_DOWNLOAD, ZD_ICON_SPARKLE, ZD_ICON_GEAR
    };
    static const uint32_t pin_bg[6] = {
        ZD_COLOR_ELECTRIC_BLUE, ZD_COLOR_SKY, ZD_COLOR_CORAL,
        ZD_COLOR_MINT, ZD_COLOR_VIOLET, ZD_XRGB(0x64, 0x74, 0x8B)
    };
    struct zd_rect bar;
    int32_t i, x, y, npins;
    int wide = width >= 900;

    if (!bm || !t)
        return;
    /* Adaptive floating bar (DESIGN_UI_UX.md 4.1: the bar compresses on
     * small displays): full layout from 900px, compact below. */
    bar.w = ZD_PAINT_MIN(width * 2 / 3, 880);
    bar.h = 52;
    if (bar.w < 320)
        bar.w = ZD_PAINT_MIN(width - 16, 320);
    bar.x = (width - bar.w) / 2;
    bar.y = bm->height - bar.h - 12;

    zd_paint_glass(bm, bar, t, 26);
    x = bar.x + 12;
    y = bar.y + 6;

    /* start tile: gradient squircle */
    zd_draw_gradient_round_rect(bm, (struct zd_rect){ x, y, 40, 40 },
        12, t->accent, t->accent_alt, 1, 255);
    for (i = 0; i < 4; ++i)
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ x + 10 + (i % 2) * 12, y + 10 + (i / 2) * 12,
                              8, 8 }, 2, ZD_COLOR_WHITE);
    x += 52;

    if (wide) {
        zd_paint_search_pill(bm,
            (struct zd_rect){ x, y + 5, 170, 30 }, t, "Search anything...");
        x += 182;
    }

    /* pinned apps */
    npins = wide ? 6 : 4;
    for (i = 0; i < npins; ++i) {
        zd_draw_icon_tile(bm, (struct zd_rect){ x, y + 2, 36, 36 },
                          pin_bg[i], pins[i], ZD_COLOR_WHITE);
        x += 44;
    }
    x += 8;

    /* Dynamic Capsule (music event) where there is room for it */
    if (bar.x + bar.w - x > 220) {
        zd_paint_capsule_music(bm, (struct zd_rect){ x, y + 5, 110, 30 }, t);
        x += 126;
    }

    /* status cluster */
    zd_draw_icon(bm, x + 10, y + 20, 16, ZD_ICON_WIFI, t->text_secondary);
    zd_draw_icon(bm, x + 34, y + 20, 16, ZD_ICON_BATTERY, t->text_secondary);
    x += 52;
    zd_draw_text(bm, x, y + 16, clock_text ? clock_text : "10:24",
                 t->text_primary, 1);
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

    x = 10;
    /* start tile */
    zd_draw_gradient_round_rect(bm,
        (struct zd_rect){ x, strip.y + (h - 24) / 2, 24, 24 },
        7, t->accent, t->accent_alt, 1, 255);
    x += 32;

    if (label) {
        zd_draw_text(bm, x, strip.y + (h - 8) / 2, label,
                     t->text_secondary, 1);
        x += zd_draw_text_width(label, 1) + 16;
    }

    /* right cluster: status icons + clock */
    right = strip.w - 10;
    if (clock_text) {
        int32_t tw = zd_draw_text_width(clock_text, 1);
        right -= tw;
        zd_draw_text(bm, right, strip.y + (h - 8) / 2, clock_text,
                     t->text_primary, 1);
        right -= 14;
    }
    right -= 18;
    zd_draw_icon(bm, right, strip.y + h / 2, 14, ZD_ICON_BATTERY,
                 t->text_secondary);
    right -= 22;
    zd_draw_icon(bm, right, strip.y + h / 2, 14, ZD_ICON_WIFI,
                 t->text_secondary);
}
