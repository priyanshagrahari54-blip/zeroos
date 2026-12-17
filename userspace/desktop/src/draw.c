/* ZEROOS software raster toolkit.  See draw.h.  Freestanding: no libc —
 * only compiler builtins; coverage math is double on x86-64 SSE2. */
#include <zeroos/desktop/draw.h>
#include <zeroos/font8x8.h>

#define ZD_DRAW_MAX(a, b) ((a) > (b) ? (a) : (b))
#define ZD_DRAW_MIN(a, b) ((a) < (b) ? (a) : (b))
#define ZD_DRAW_CLAMP(v, lo, hi) ZD_DRAW_MIN(ZD_DRAW_MAX((v), (lo)), (hi))

static int32_t rr_clamp_radius(struct zd_rect r, int32_t radius) {
    int32_t half = ZD_DRAW_MIN(r.w, r.h) / 2;
    if (radius < 0)
        radius = 0;
    return ZD_DRAW_MIN(radius, half);
}

static void blend_px(struct zd_bitmap *bm, int32_t x, int32_t y,
                     uint32_t xrgb, uint8_t alpha) {
    uint32_t *p;
    if (x < 0 || y < 0 || x >= bm->width || y >= bm->height || alpha == 0)
        return;
    p = bm->pixels + (size_t)y * (size_t)bm->stride_px + (size_t)x;
    *p = (alpha == 255) ? xrgb : zd_color_blend(*p, xrgb, alpha);
}

/* Anti-aliased coverage of a rounded rect at pixel center (px, py).  No
 * sqrt: corner band interpolates between (r-0.5)^2 and (r+0.5)^2. */
static double rr_cov(double px, double py, double x, double y,
                     double w, double h, double r) {
    double cx = x + w * 0.5, cy = y + h * 0.5;
    double ax = __builtin_fabs(px - cx), ay = __builtin_fabs(py - cy);
    double ex = ax - w * 0.5, ey = ay - h * 0.5;   /* >0 outside */
    double qx = ax - (w * 0.5 - r), qy = ay - (h * 0.5 - r);
    double cov;

    if (qx <= 0.0 || qy <= 0.0) {
        double e = ex > ey ? ex : ey;
        cov = 0.5 - e;
    } else {
        double d2 = qx * qx + qy * qy;
        double ro = r + 0.5, ri = r - 0.5;
        if (ri < 0.0)
            ri = 0.0;
        if (d2 >= ro * ro)
            cov = 0.0;
        else if (d2 <= ri * ri)
            cov = 1.0;
        else
            cov = (ro * ro - d2) / (ro * ro - ri * ri);
    }
    return ZD_DRAW_CLAMP(cov, 0.0, 1.0);
}

/* Anti-aliased coverage of a full circle. */
static double circ_cov(double px, double py, double cx, double cy, double r) {
    double dx = px - cx, dy = py - cy;
    double d2 = dx * dx + dy * dy;
    double ro = r + 0.5, ri = r - 0.5;
    if (ri < 0.0)
        ri = 0.0;
    if (d2 >= ro * ro)
        return 0.0;
    if (d2 <= ri * ri)
        return 1.0;
    return (ro * ro - d2) / (ro * ro - ri * ri);
}

void zd_draw_clear(struct zd_bitmap *bm, uint32_t xrgb) {
    int32_t x, y;
    if (!bm || !bm->pixels)
        return;
    for (y = 0; y < bm->height; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = 0; x < bm->width; ++x)
            row[x] = xrgb;
    }
}

void zd_draw_pixel(struct zd_bitmap *bm, int32_t x, int32_t y, uint32_t xrgb) {
    if (!bm || !bm->pixels || x < 0 || y < 0 || x >= bm->width || y >= bm->height)
        return;
    bm->pixels[(size_t)y * (size_t)bm->stride_px + (size_t)x] = xrgb;
}

void zd_draw_fill_rect(struct zd_bitmap *bm, struct zd_rect r, uint32_t xrgb) {
    int32_t x, y, x0, y0, x1, y1;
    if (!bm || !bm->pixels || zd_rect_empty(r))
        return;
    x0 = ZD_DRAW_MAX(r.x, 0);
    y0 = ZD_DRAW_MAX(r.y, 0);
    x1 = ZD_DRAW_MIN(r.x + r.w, bm->width);
    y1 = ZD_DRAW_MIN(r.y + r.h, bm->height);
    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x)
            row[x] = xrgb;
    }
}

void zd_draw_blend_rect(struct zd_bitmap *bm, struct zd_rect r,
                        uint32_t xrgb, uint8_t alpha) {
    int32_t x, y, x0, y0, x1, y1;
    if (!bm || !bm->pixels || zd_rect_empty(r) || alpha == 0)
        return;
    x0 = ZD_DRAW_MAX(r.x, 0);
    y0 = ZD_DRAW_MAX(r.y, 0);
    x1 = ZD_DRAW_MIN(r.x + r.w, bm->width);
    y1 = ZD_DRAW_MIN(r.y + r.h, bm->height);
    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x)
            row[x] = zd_color_blend(row[x], xrgb, alpha);
    }
}

/* Shared painter for rounded rects: solid c0==c1, gradient otherwise. */
static void rr_paint(struct zd_bitmap *bm, struct zd_rect r, int32_t radius,
                     uint32_t c0, uint32_t c1, int32_t vertical,
                     uint8_t alpha) {
    int32_t x, y, x0, y0, x1, y1;
    double fx, fy, fw, fh, fr;

    if (!bm || !bm->pixels || zd_rect_empty(r) || alpha == 0)
        return;
    radius = rr_clamp_radius(r, radius);
    x0 = ZD_DRAW_MAX(r.x - 1, 0);
    y0 = ZD_DRAW_MAX(r.y - 1, 0);
    x1 = ZD_DRAW_MIN(r.x + r.w + 1, bm->width);
    y1 = ZD_DRAW_MIN(r.y + r.h + 1, bm->height);
    fx = (double)r.x;
    fy = (double)r.y;
    fw = (double)r.w;
    fh = (double)r.h;
    fr = (double)radius;

    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x) {
            double cov = rr_cov((double)x + 0.5, (double)y + 0.5,
                                fx, fy, fw, fh, fr);
            uint32_t color = c0;
            if (cov <= 0.0)
                continue;
            if (c0 != c1) {
                uint8_t t;
                if (vertical)
                    t = (uint8_t)ZD_DRAW_CLAMP(
                        (int32_t)(((double)(y - r.y) * 255.0) / fh), 0, 255);
                else
                    t = (uint8_t)ZD_DRAW_CLAMP(
                        (int32_t)(((double)(x - r.x) * 255.0) / fw), 0, 255);
                color = zd_color_lerp(c0, c1, t);
            }
            if (cov >= 1.0)
                row[x] = zd_color_blend(row[x], color, alpha);
            else
                row[x] = zd_color_blend(row[x], color,
                                        (uint8_t)(cov * (double)alpha));
        }
    }
}

void zd_draw_fill_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                             int32_t radius, uint32_t xrgb) {
    rr_paint(bm, r, radius, xrgb, xrgb, 0, 255);
}

void zd_draw_blend_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                              int32_t radius, uint32_t xrgb, uint8_t alpha) {
    rr_paint(bm, r, radius, xrgb, xrgb, 0, alpha);
}

void zd_draw_gradient_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                                 int32_t radius, uint32_t c0, uint32_t c1,
                                 int32_t vertical, uint8_t alpha) {
    rr_paint(bm, r, radius, c0, c1, vertical, alpha);
}

void zd_draw_stroke_round_rect(struct zd_bitmap *bm, struct zd_rect r,
                               int32_t radius, int32_t thickness,
                               uint32_t xrgb) {
    int32_t x, y, x0, y0, x1, y1;
    struct zd_rect in;
    double fx, fy, fw, fh, fr, ix, iy, iw, ih, ir;

    if (!bm || !bm->pixels || zd_rect_empty(r) || thickness <= 0)
        return;
    radius = rr_clamp_radius(r, radius);
    in.x = r.x + thickness;
    in.y = r.y + thickness;
    in.w = r.w - 2 * thickness;
    in.h = r.h - 2 * thickness;
    if (zd_rect_empty(in)) {
        zd_draw_fill_round_rect(bm, r, radius, xrgb);
        return;
    }
    ir = rr_clamp_radius(in, radius - thickness);
    x0 = ZD_DRAW_MAX(r.x - 1, 0);
    y0 = ZD_DRAW_MAX(r.y - 1, 0);
    x1 = ZD_DRAW_MIN(r.x + r.w + 1, bm->width);
    y1 = ZD_DRAW_MIN(r.y + r.h + 1, bm->height);
    fx = (double)r.x; fy = (double)r.y;
    fw = (double)r.w; fh = (double)r.h; fr = (double)radius;
    ix = (double)in.x; iy = (double)in.y;
    iw = (double)in.w; ih = (double)in.h; ir = (double)ir;

    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x) {
            double px = (double)x + 0.5, py = (double)y + 0.5;
            double cov = rr_cov(px, py, fx, fy, fw, fh, fr) -
                         rr_cov(px, py, ix, iy, iw, ih, ir);
            if (cov <= 0.0)
                continue;
            if (cov >= 1.0)
                row[x] = xrgb;
            else
                row[x] = zd_color_blend(row[x], xrgb,
                                        (uint8_t)(cov * 255.0));
        }
    }
}

void zd_draw_fill_pill(struct zd_bitmap *bm, struct zd_rect r, uint32_t xrgb) {
    zd_draw_fill_round_rect(bm, r, r.h / 2, xrgb);
}

void zd_draw_gradient_pill(struct zd_bitmap *bm, struct zd_rect r,
                           uint32_t c0, uint32_t c1, int32_t vertical) {
    zd_draw_gradient_round_rect(bm, r, r.h / 2, c0, c1, vertical, 255);
}

void zd_draw_fill_circle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                         int32_t radius, uint32_t xrgb) {
    int32_t x, y, x0, y0, x1, y1;
    if (!bm || !bm->pixels || radius <= 0)
        return;
    x0 = ZD_DRAW_MAX(cx - radius - 1, 0);
    y0 = ZD_DRAW_MAX(cy - radius - 1, 0);
    x1 = ZD_DRAW_MIN(cx + radius + 2, bm->width);
    y1 = ZD_DRAW_MIN(cy + radius + 2, bm->height);
    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x) {
            double cov = circ_cov((double)x + 0.5, (double)y + 0.5,
                                  (double)cx, (double)cy, (double)radius);
            if (cov <= 0.0)
                continue;
            if (cov >= 1.0)
                row[x] = xrgb;
            else
                row[x] = zd_color_blend(row[x], xrgb,
                                        (uint8_t)(cov * 255.0));
        }
    }
}

void zd_draw_blend_circle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                          int32_t radius, uint32_t xrgb, uint8_t alpha) {
    int32_t x, y, x0, y0, x1, y1;
    if (!bm || !bm->pixels || radius <= 0 || alpha == 0)
        return;
    x0 = ZD_DRAW_MAX(cx - radius - 1, 0);
    y0 = ZD_DRAW_MAX(cy - radius - 1, 0);
    x1 = ZD_DRAW_MIN(cx + radius + 2, bm->width);
    y1 = ZD_DRAW_MIN(cy + radius + 2, bm->height);
    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x) {
            double cov = circ_cov((double)x + 0.5, (double)y + 0.5,
                                  (double)cx, (double)cy, (double)radius);
            if (cov <= 0.0)
                continue;
            row[x] = zd_color_blend(row[x], xrgb,
                                    (uint8_t)(cov * (double)alpha));
        }
    }
}

void zd_draw_ring(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t radius, int32_t thickness, uint32_t xrgb) {
    int32_t x, y, x0, y0, x1, y1;
    double r_in;
    if (!bm || !bm->pixels || radius <= 0 || thickness <= 0)
        return;
    r_in = (double)(radius - thickness);
    if (r_in < 0.0)
        r_in = 0.0;
    x0 = ZD_DRAW_MAX(cx - radius - 1, 0);
    y0 = ZD_DRAW_MAX(cy - radius - 1, 0);
    x1 = ZD_DRAW_MIN(cx + radius + 2, bm->width);
    y1 = ZD_DRAW_MIN(cy + radius + 2, bm->height);
    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x) {
            double px = (double)x + 0.5, py = (double)y + 0.5;
            double cov = circ_cov(px, py, (double)cx, (double)cy,
                                  (double)radius) -
                         circ_cov(px, py, (double)cx, (double)cy, r_in);
            if (cov <= 0.0)
                continue;
            if (cov >= 1.0)
                row[x] = xrgb;
            else
                row[x] = zd_color_blend(row[x], xrgb,
                                        (uint8_t)(cov * 255.0));
        }
    }
}

void zd_draw_fill_triangle(struct zd_bitmap *bm,
                           int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           int32_t x2, int32_t y2, uint32_t xrgb) {
    int32_t minx, miny, maxx, maxy, x, y;
    int64_t area;

    if (!bm || !bm->pixels)
        return;
    area = (int64_t)(x1 - x0) * (y2 - y0) - (int64_t)(y1 - y0) * (x2 - x0);
    if (area == 0)
        return;
    if (area < 0) { /* keep winding consistent */
        int32_t tx = x1, ty = y1;
        x1 = x2; y1 = y2; x2 = tx; y2 = ty;
        area = -area;
    }
    minx = ZD_DRAW_MAX(ZD_DRAW_MIN(x0, ZD_DRAW_MIN(x1, x2)), 0);
    miny = ZD_DRAW_MAX(ZD_DRAW_MIN(y0, ZD_DRAW_MIN(y1, y2)), 0);
    maxx = ZD_DRAW_MIN(ZD_DRAW_MAX(x0, ZD_DRAW_MAX(x1, x2)) + 1, bm->width);
    maxy = ZD_DRAW_MIN(ZD_DRAW_MAX(y0, ZD_DRAW_MAX(y1, y2)) + 1, bm->height);

    for (y = miny; y < maxy; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = minx; x < maxx; ++x) {
            int64_t w0 = (int64_t)(x1 - x0) * (y - y0) -
                         (int64_t)(y1 - y0) * (x - x0);
            int64_t w1 = (int64_t)(x2 - x1) * (y - y1) -
                         (int64_t)(y2 - y1) * (x - x1);
            int64_t w2 = (int64_t)(x0 - x2) * (y - y2) -
                         (int64_t)(y0 - y2) * (x - x2);
            if ((w0 >= 0 && w1 >= 0 && w2 >= 0) ||
                (w0 <= 0 && w1 <= 0 && w2 <= 0))
                row[x] = xrgb;
        }
    }
}

void zd_draw_radial_glow(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                         int32_t radius, uint32_t xrgb, uint8_t alpha) {
    int32_t x, y, x0, y0, x1, y1;
    if (!bm || !bm->pixels || radius <= 0 || alpha == 0)
        return;
    x0 = ZD_DRAW_MAX(cx - radius, 0);
    y0 = ZD_DRAW_MAX(cy - radius, 0);
    x1 = ZD_DRAW_MIN(cx + radius + 1, bm->width);
    y1 = ZD_DRAW_MIN(cy + radius + 1, bm->height);
    for (y = y0; y < y1; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = x0; x < x1; ++x) {
            double dx = ((double)x + 0.5 - (double)cx) / (double)radius;
            double dy = ((double)y + 0.5 - (double)cy) / (double)radius;
            double t = 1.0 - (dx * dx + dy * dy);
            double a;
            if (t <= 0.0)
                continue;
            /* smoothstep falloff */
            a = t * t * (3.0 - 2.0 * t);
            row[x] = zd_color_blend(row[x], xrgb,
                                    (uint8_t)(a * (double)alpha));
        }
    }
}

void zd_draw_soft_shadow(struct zd_bitmap *bm, struct zd_rect r,
                         int32_t radius, int32_t blur, uint8_t alpha) {
    int32_t k, layers;
    struct zd_rect s;

    if (!bm || !bm->pixels || zd_rect_empty(r) || blur <= 0 || alpha == 0)
        return;
    layers = ZD_DRAW_MAX(blur / 2, 4);
    s = r;
    s.y += blur / 3; /* light from above, like the mockups */
    for (k = layers; k >= 1; --k) {
        int32_t grow = blur * k / layers;
        struct zd_rect g;
        uint8_t a;
        g.x = s.x - grow;
        g.y = s.y - grow;
        g.w = s.w + 2 * grow;
        g.h = s.h + 2 * grow;
        /* thin outer layers, denser near the core */
        a = (uint8_t)((uint32_t)alpha * (uint32_t)(layers - k + 1) /
                      (uint32_t)(layers * 2));
        zd_draw_blend_round_rect(bm, g, radius + grow, 0x000000u, a);
    }
}

int32_t zd_draw_text_width(const char *s, int32_t scale) {
    int32_t n = 0;
    if (!s || scale < 1)
        return 0;
    while (*s++)
        ++n;
    return n * 7 * scale;
}

void zd_draw_text_blend(struct zd_bitmap *bm, int32_t x, int32_t y,
                        const char *s, uint32_t xrgb, int32_t scale,
                        uint8_t alpha) {
    int32_t pen;
    if (!bm || !bm->pixels || !s || scale < 1 || alpha == 0)
        return;
    pen = x;
    for (; *s; ++s, pen += 7 * scale) {
        const unsigned char *glyph;
        int32_t row, col, sx, sy;
        unsigned char c = (unsigned char)*s;
        if (c < FONT8X8_FIRST || c > FONT8X8_LAST)
            continue;
        glyph = font8x8_basic[c - FONT8X8_FIRST];
        for (row = 0; row < FONT8X8_ROWS; ++row) {
            for (col = 0; col < 8; ++col) {
                /* Glyph rows are LSB-leftmost (bit 0 = left pixel). */
                if (!(glyph[row] & (1u << col)))
                    continue;
                for (sy = 0; sy < scale; ++sy)
                    for (sx = 0; sx < scale; ++sx)
                        blend_px(bm, pen + col * scale + sx,
                                 y + row * scale + sy, xrgb, alpha);
            }
        }
    }
}

void zd_draw_text(struct zd_bitmap *bm, int32_t x, int32_t y, const char *s,
                  uint32_t xrgb, int32_t scale) {
    zd_draw_text_blend(bm, x, y, s, xrgb, scale, 255);
}

/* Thick polyline segment (used by icons). */
static void seg(struct zd_bitmap *bm, int32_t x0, int32_t y0,
                int32_t x1, int32_t y1, int32_t rad, uint32_t xrgb) {
    int32_t steps, i;
    int32_t dx = x1 - x0, dy = y1 - y0;
    steps = ZD_DRAW_MAX(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
    if (steps == 0) {
        zd_draw_fill_circle(bm, x0, y0, rad, xrgb);
        return;
    }
    for (i = 0; i <= steps; ++i) {
        int32_t px = x0 + dx * i / steps;
        int32_t py = y0 + dy * i / steps;
        zd_draw_fill_circle(bm, px, py, rad, xrgb);
    }
}

/* Astroid (4-point sparkle) without sqrt:
 * sqrt(u)+sqrt(v) <= 1  <=>  u+v < 1 && (1-u-v)^2 >= 4uv, u=|dx|/a, v=|dy|/b. */
static void sparkle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                    int32_t a, int32_t b, uint32_t xrgb) {
    int32_t x, y;
    for (y = cy - b - 1; y <= cy + b + 1; ++y) {
        for (x = cx - a - 1; x <= cx + a + 1; ++x) {
            double u = __builtin_fabs((double)(x - cx)) / (double)a;
            double v = __builtin_fabs((double)(y - cy)) / (double)b;
            double s;
            if (u + v >= 1.0)
                continue;
            s = 1.0 - u - v;
            if (s * s >= 4.0 * u * v)
                blend_px(bm, x, y, xrgb, 255);
        }
    }
}

void zd_draw_icon(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t size, enum zd_draw_icon icon, uint32_t xrgb) {
    int32_t h = size / 2;
    int32_t t = ZD_DRAW_MAX(size / 8, 2); /* stroke weight */

    if (!bm || size < 4 || icon < 0 || icon >= ZD_ICON_COUNT)
        return;

    switch (icon) {
    case ZD_ICON_HOME:
        zd_draw_fill_triangle(bm, cx - h, cy - size / 10,
                              cx, cy - h + 1, cx + h, cy - size / 10, xrgb);
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ cx - h * 2 / 3, cy - size / 10,
                              h * 4 / 3, h + size / 10 },
            t, xrgb);
        break;
    case ZD_ICON_FOLDER:
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ cx - h, cy - h / 3, size, h * 5 / 3 },
            t, xrgb);
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ cx - h, cy - h * 2 / 3, size / 2, h / 2 },
            t, xrgb);
        break;
    case ZD_ICON_SEARCH:
        zd_draw_ring(bm, cx - size / 8, cy - size / 8,
                     size * 3 / 8, t + 1, xrgb);
        seg(bm, cx + size / 8, cy + size / 8, cx + h - 1, cy + h - 1,
            t, xrgb);
        break;
    case ZD_ICON_GEAR: {
        static const int32_t dirs[8][2] = {
            { 1, 0 }, { 707, 707 }, { 0, 1 }, { -707, 707 },
            { -1, 0 }, { -707, -707 }, { 0, -1 }, { 707, -707 }
        };
        int32_t i;
        zd_draw_ring(bm, cx, cy, size * 3 / 8, t + 1, xrgb);
        for (i = 0; i < 8; ++i)
            zd_draw_fill_circle(bm,
                cx + dirs[i][0] * (size * 3 / 8) / 1000,
                cy + dirs[i][1] * (size * 3 / 8) / 1000,
                t, xrgb);
        zd_draw_fill_circle(bm, cx, cy, t + 1, xrgb);
        break;
    }
    case ZD_ICON_WIFI: {
        /* three upper half-rings above a dot */
        int32_t i;
        int32_t dot_y = cy + h * 3 / 4;
        for (i = 0; i < 3; ++i) {
            int32_t rad = size / 4 + i * size / 4;
            int32_t x, y;
            for (y = dot_y - rad - 1; y <= dot_y; ++y) {
                for (x = cx - rad - 1; x <= cx + rad + 1; ++x) {
                    double px = (double)x + 0.5, py = (double)y + 0.5;
                    double cov = circ_cov(px, py, (double)cx,
                                          (double)dot_y, (double)rad) -
                                 circ_cov(px, py, (double)cx, (double)dot_y,
                                          (double)(rad - t - 1));
                    if (cov > 0.0)
                        blend_px(bm, x, y, xrgb, (uint8_t)(cov * 255.0));
                }
            }
        }
        zd_draw_fill_circle(bm, cx, dot_y, t, xrgb);
        break;
    }
    case ZD_ICON_BATTERY:
        zd_draw_stroke_round_rect(bm,
            (struct zd_rect){ cx - h, cy - h / 2, size * 3 / 4, size / 2 },
            t, 2, xrgb);
        zd_draw_fill_rect(bm,
            (struct zd_rect){ cx + h * 5 / 10, cy - h / 4,
                              h / 4, h / 2 }, xrgb);
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ cx - h + 4, cy - h / 2 + 4,
                              size / 2, size / 2 - 8 }, 2, xrgb);
        break;
    case ZD_ICON_MUSIC:
        seg(bm, cx - size / 6, cy - h / 2, cx - size / 6, cy + h / 3, 2, xrgb);
        seg(bm, cx + size / 6, cy - h / 2 - 2, cx + size / 6, cy + h / 3 - 2,
            2, xrgb);
        zd_draw_fill_rect(bm,
            (struct zd_rect){ cx - size / 6, cy - h / 2 - t,
                              size / 3 + t, t + 1 }, xrgb);
        zd_draw_fill_circle(bm, cx - size / 6 - t, cy + h / 3, t + 2, xrgb);
        zd_draw_fill_circle(bm, cx + size / 6 - t, cy + h / 3 - 2, t + 2, xrgb);
        break;
    case ZD_ICON_PLAY:
        zd_draw_fill_triangle(bm, cx - h * 2 / 3, cy - h * 4 / 5,
                              cx - h * 2 / 3, cy + h * 4 / 5,
                              cx + h, cy, xrgb);
        break;
    case ZD_ICON_DOWNLOAD:
        seg(bm, cx, cy - h * 4 / 5, cx, cy + h / 4, t, xrgb);
        zd_draw_fill_triangle(bm, cx - h * 2 / 3, cy + h / 4,
                              cx + h * 2 / 3, cy + h / 4,
                              cx, cy + h * 3 / 4, xrgb);
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ cx - h * 3 / 4, cy + h * 3 / 4 + t,
                              h * 3 / 2, t + 1 }, t, xrgb);
        break;
    case ZD_ICON_LOCK:
        zd_draw_fill_round_rect(bm,
            (struct zd_rect){ cx - h * 2 / 3, cy - h / 4,
                              h * 4 / 3, h * 5 / 4 }, t, xrgb);
        /* shackle: upper half-ring */
        {
            int32_t x, y, rad = h / 2;
            for (y = cy - h / 4 - rad - 1; y <= cy - h / 4; ++y)
                for (x = cx - rad - 1; x <= cx + rad + 1; ++x) {
                    double px = (double)x + 0.5, py = (double)y + 0.5;
                    double cov = circ_cov(px, py, (double)cx,
                                          (double)(cy - h / 4), (double)rad) -
                                 circ_cov(px, py, (double)cx,
                                          (double)(cy - h / 4),
                                          (double)(rad - t - 1));
                    if (cov > 0.0)
                        blend_px(bm, x, y, xrgb, (uint8_t)(cov * 255.0));
                }
        }
        break;
    case ZD_ICON_SPARKLE:
        sparkle(bm, cx, cy, h, h, xrgb);
        sparkle(bm, cx + h / 2, cy - h / 2, h / 3, h / 3, xrgb);
        break;
    case ZD_ICON_CHECK:
        seg(bm, cx - h * 3 / 4, cy + h / 8,
            cx - h / 6, cy + h * 2 / 3, t + 1, xrgb);
        seg(bm, cx - h / 6, cy + h * 2 / 3,
            cx + h * 3 / 4, cy - h * 2 / 3, t + 1, xrgb);
        break;
    default:
        break;
    }
}

void zd_draw_icon_tile(struct zd_bitmap *bm, struct zd_rect r,
                       uint32_t bg, enum zd_draw_icon icon, uint32_t fg) {
    int32_t radius, size;
    if (!bm || zd_rect_empty(r))
        return;
    radius = r.w * 28 / 100; /* squircle-ish: 28% of tile */
    zd_draw_gradient_round_rect(bm, r, radius,
                                zd_color_lerp(bg, ZD_COLOR_WHITE, 32),
                                bg, 1, 255);
    size = ZD_DRAW_MIN(r.w, r.h) / 2;
    zd_draw_icon(bm, r.x + r.w / 2, r.y + r.h / 2, size, icon, fg);
}
