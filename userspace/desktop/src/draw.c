/* ZEROOS software raster toolkit.  See draw.h.
 *
 * Freestanding: no libc, NO floating point.  Coverage math is Q8
 * fixed-point (256 units per pixel) so the same object links into the
 * Ring-3 session image (built with -mgeneral-regs-only -nostdlib, which
 * has neither SSE nor soft-float libgcc helpers).  Integer coverage is
 * also faster on the hot fill paths:
 *   - radius-0 fills degrade to fill_rect / per-row fills;
 *   - rounded fills prefill the solid core and compute AA only in the
 *     edge + corner band;
 *   - every primitive honours the clip rect (damage / strip painting).
 */
#include <zeroos/desktop/draw.h>
#include <zeroos/font8x8.h>

#define ZD_DRAW_MAX(a, b) ((a) > (b) ? (a) : (b))
#define ZD_DRAW_MIN(a, b) ((a) < (b) ? (a) : (b))
#define ZD_DRAW_CLAMP(v, lo, hi) ZD_DRAW_MIN(ZD_DRAW_MAX((v), (lo)), (hi))

/* ---- clip state (damage-driven rendering / strip painting) ---- */

static struct zd_rect g_clip;
static int g_clip_on;

void zd_draw_clip(struct zd_bitmap *bm, struct zd_rect r) {
    struct zd_rect b;
    if (!bm || !bm->pixels) {
        g_clip_on = 0;
        return;
    }
    b.x = ZD_DRAW_MAX(r.x, 0);
    b.y = ZD_DRAW_MAX(r.y, 0);
    b.w = ZD_DRAW_MIN(r.x + r.w, bm->width) - b.x;
    b.h = ZD_DRAW_MIN(r.y + r.h, bm->height) - b.y;
    if (zd_rect_empty(b)) {
        /* Empty clip: every op becomes a no-op. */
        b.x = 0;
        b.y = 0;
        b.w = 0;
        b.h = 0;
    }
    g_clip = b;
    g_clip_on = 1;
}

void zd_draw_clip_off(void) {
    g_clip_on = 0;
}

/* r clipped to bitmap bounds and the active clip. */
static struct zd_rect eff(struct zd_bitmap *bm, struct zd_rect r) {
    struct zd_rect b;
    b.x = ZD_DRAW_MAX(r.x, 0);
    b.y = ZD_DRAW_MAX(r.y, 0);
    b.w = ZD_DRAW_MIN(r.x + r.w, bm->width) - b.x;
    b.h = ZD_DRAW_MIN(r.y + r.h, bm->height) - b.y;
    if (g_clip_on) {
        int32_t x1 = ZD_DRAW_MIN(b.x + b.w, g_clip.x + g_clip.w);
        int32_t y1 = ZD_DRAW_MIN(b.y + b.h, g_clip.y + g_clip.h);
        b.x = ZD_DRAW_MAX(b.x, g_clip.x);
        b.y = ZD_DRAW_MAX(b.y, g_clip.y);
        b.w = x1 - b.x;
        b.h = y1 - b.y;
    }
    return zd_rect_empty(b) ? (struct zd_rect){ 0, 0, 0, 0 } : b;
}

struct zd_rect zd_draw_active_bounds(struct zd_bitmap *bm) {
    if (!bm || !bm->pixels)
        return (struct zd_rect){ 0, 0, 0, 0 };
    return eff(bm, (struct zd_rect){ 0, 0, bm->width, bm->height });
}

static int32_t rr_clamp_radius(struct zd_rect r, int32_t radius) {
    int32_t half = ZD_DRAW_MIN(r.w, r.h) / 2;
    if (radius < 0)
        radius = 0;
    return ZD_DRAW_MIN(radius, half);
}

static void blend_px(struct zd_bitmap *bm, int32_t x, int32_t y,
                     uint32_t xrgb, uint8_t alpha) {
    uint32_t *p;
    if (alpha == 0 || x < 0 || y < 0 || x >= bm->width || y >= bm->height)
        return;
    if (g_clip_on &&
        (x < g_clip.x || y < g_clip.y ||
         x >= g_clip.x + g_clip.w || y >= g_clip.y + g_clip.h))
        return;
    p = bm->pixels + (size_t)y * (size_t)bm->stride_px + (size_t)x;
    *p = (alpha == 255) ? xrgb : zd_color_blend(*p, xrgb, alpha);
}

/* ---- Q8 coverage (pixel center = (x<<8)+128) ---- */

/* Anti-aliased rounded-rect coverage, 0..255.  Corner band interpolates
 * between (r-0.5)^2 and (r+0.5)^2 — no sqrt needed. */
static int32_t rr_cov_q8(int64_t px, int64_t py,
                         int64_t x, int64_t y, int64_t w, int64_t h,
                         int64_t r) {
    int64_t cx = x + w / 2, cy = y + h / 2;
    int64_t ax = px > cx ? px - cx : cx - px;
    int64_t ay = py > cy ? py - cy : cy - py;
    int64_t ex = ax - w / 2, ey = ay - h / 2;
    int64_t qx = ax - (w / 2 - r), qy = ay - (h / 2 - r);

    if (qx <= 0 || qy <= 0) {
        int64_t e = ex > ey ? ex : ey;
        int64_t cov = 128 - e;
        return (int32_t)ZD_DRAW_CLAMP(cov, 0, 255);
    }
    {
        int64_t d2 = qx * qx + qy * qy;
        int64_t ro = r + 128, ri = r > 128 ? r - 128 : 0;
        int64_t ro2 = ro * ro, ri2 = ri * ri;
        if (d2 >= ro2)
            return 0;
        if (d2 <= ri2)
            return 255;
        return (int32_t)(((ro2 - d2) * 255) / (ro2 - ri2));
    }
}

static int32_t circ_cov_q8(int64_t px, int64_t py, int64_t cx, int64_t cy,
                           int64_t r) {
    int64_t dx = px - cx, dy = py - cy;
    int64_t d2 = dx * dx + dy * dy;
    int64_t ro = r + 128, ri = r > 128 ? r - 128 : 0;
    int64_t ro2 = ro * ro, ri2 = ri * ri;
    if (d2 >= ro2)
        return 0;
    if (d2 <= ri2)
        return 255;
    return (int32_t)(((ro2 - d2) * 255) / (ro2 - ri2));
}

/* ---- basics ---- */

void zd_draw_clear(struct zd_bitmap *bm, uint32_t xrgb) {
    struct zd_rect b;
    if (!bm || !bm->pixels)
        return;
    b = eff(bm, (struct zd_rect){ 0, 0, bm->width, bm->height });
    zd_draw_fill_rect(bm, b, xrgb);
}

void zd_draw_pixel(struct zd_bitmap *bm, int32_t x, int32_t y, uint32_t xrgb) {
    if (!bm || !bm->pixels)
        return;
    blend_px(bm, x, y, xrgb, 255);
}

void zd_draw_fill_rect(struct zd_bitmap *bm, struct zd_rect r, uint32_t xrgb) {
    int32_t x, y;
    struct zd_rect b;
    if (!bm || !bm->pixels || zd_rect_empty(r))
        return;
    b = eff(bm, r);
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x)
            row[x] = xrgb;
    }
}

static inline uint32_t blend_fast_pre(uint32_t dst, uint32_t sr_a,
                                        uint32_t sg_a, uint32_t sb_a,
                                        uint32_t inv) {
    uint32_t r = (((dst >> 16) & 0xFFU) * inv + sr_a) >> 8;
    uint32_t g = (((dst >> 8) & 0xFFU) * inv + sg_a) >> 8;
    uint32_t b = ((dst & 0xFFU) * inv + sb_a) >> 8;
    return (r << 16) | (g << 8) | b;
}

void zd_draw_blend_rect(struct zd_bitmap *bm, struct zd_rect r,
                        uint32_t xrgb, uint8_t alpha) {
    int32_t x, y;
    struct zd_rect b;
    uint32_t a, inv, sr_a, sg_a, sb_a;
    if (!bm || !bm->pixels || zd_rect_empty(r) || alpha == 0)
        return;
    b = eff(bm, r);
    if (zd_rect_empty(b))
        return;
    if (alpha == 255) {
        zd_draw_fill_rect(bm, b, xrgb);
        return;
    }
    a = (uint32_t)alpha + 1U;
    inv = 256U - a;
    sr_a = ((xrgb >> 16) & 0xFFU) * a;
    sg_a = ((xrgb >> 8) & 0xFFU) * a;
    sb_a = (xrgb & 0xFFU) * a;
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x)
            row[x] = blend_fast_pre(row[x], sr_a, sg_a, sb_a, inv);
    }
}

/* Solid/gradient rounded-rect painter with core fast path. */
static void rr_paint(struct zd_bitmap *bm, struct zd_rect r, int32_t radius,
                     uint32_t c0, uint32_t c1, int32_t vertical,
                     uint8_t alpha) {
    struct zd_rect b, core;
    int32_t x, y;

    if (!bm || !bm->pixels || zd_rect_empty(r) || alpha == 0)
        return;
    radius = rr_clamp_radius(r, radius);

    /* Fast path: radius 0 is a plain rect fill. */
    if (radius == 0) {
        if (c0 == c1) {
            zd_draw_blend_rect(bm, r, c0, alpha);
            return;
        }
        if (vertical) {
            for (y = r.y; y < r.y + r.h; ++y) {
                uint8_t t = (uint8_t)(((y - r.y) * 255) / r.h);
                zd_draw_blend_rect(bm,
                    (struct zd_rect){ r.x, y, r.w, 1 },
                    zd_color_lerp(c0, c1, t), alpha);
            }
        } else {
            for (x = r.x; x < r.x + r.w; ++x) {
                uint8_t t = (uint8_t)(((x - r.x) * 255) / r.w);
                zd_draw_blend_rect(bm,
                    (struct zd_rect){ x, r.y, 1, r.h },
                    zd_color_lerp(c0, c1, t), alpha);
            }
        }
        return;
    }

    b = eff(bm, (struct zd_rect){ r.x - 1, r.y - 1, r.w + 2, r.h + 2 });
    if (zd_rect_empty(b))
        return;

    /* Prefill the solid core (>=1px from every edge, clear of the corner
     * arcs); the loop below then only computes AA on the edge/corner band. */
    core.x = r.x + radius + 1;
    core.y = r.y + 1;
    core.w = r.w - 2 * radius - 2;
    core.h = r.h - 2;
    if (!zd_rect_empty(core)) {
        if (c0 == c1) {
            zd_draw_blend_rect(bm, core, c0, alpha);
        } else if (vertical) {
            for (y = core.y; y < core.y + core.h; ++y) {
                uint8_t t = (uint8_t)(((y - r.y) * 255) / r.h);
                zd_draw_blend_rect(bm,
                    (struct zd_rect){ core.x, y, core.w, 1 },
                    zd_color_lerp(c0, c1, t), alpha);
            }
        } else {
            for (x = core.x; x < core.x + core.w; ++x) {
                uint8_t t = (uint8_t)(((x - r.x) * 255) / r.w);
                zd_draw_blend_rect(bm,
                    (struct zd_rect){ x, core.y, 1, core.h },
                    zd_color_lerp(c0, c1, t), alpha);
            }
        }
    }

    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        int32_t in_core_y = (!zd_rect_empty(core) && y >= core.y && y < core.y + core.h);
        uint32_t row_col = c0;
        if (c0 != c1 && vertical) {
            uint8_t t = (uint8_t)ZD_DRAW_CLAMP(((y - r.y) * 255) / r.h, 0, 255);
            row_col = zd_color_lerp(c0, c1, t);
        }
        int64_t py = (int64_t)y * 256 + 128;
        int64_t rx = (int64_t)r.x * 256, ry = (int64_t)r.y * 256;
        int64_t rw = (int64_t)r.w * 256, rh = (int64_t)r.h * 256;
        int64_t rr_q8 = (int64_t)radius * 256;
        for (x = b.x; x < b.x + b.w; ++x) {
            int32_t cov, a;
            uint32_t color;
            if (in_core_y && x == core.x) {
                /* Skip entire prefilled horizontal core span in O(1)! */
                x = core.x + core.w - 1;
                continue;
            }
            cov = rr_cov_q8((int64_t)x * 256 + 128, py, rx, ry, rw, rh, rr_q8);
            if (cov <= 0)
                continue;
            if (c0 != c1 && !vertical) {
                uint8_t t = (uint8_t)ZD_DRAW_CLAMP(((x - r.x) * 255) / r.w, 0, 255);
                color = zd_color_lerp(c0, c1, t);
            } else {
                color = row_col;
            }
            a = (alpha == 255) ? cov : ((cov * alpha) >> 8);
            uint32_t au = (uint32_t)a + 1U;
            if (au > 256U) au = 256U;
            row[x] = blend_fast_pre(row[x],
                                    ((color >> 16) & 0xFFU) * au,
                                    ((color >> 8) & 0xFFU) * au,
                                    (color & 0xFFU) * au,
                                    256U - au);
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
    struct zd_rect b, in;
    int32_t x, y;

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
    b = eff(bm, (struct zd_rect){ r.x - 1, r.y - 1, r.w + 2, r.h + 2 });
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x) {
            int64_t px = (int64_t)x * 256 + 128, py = (int64_t)y * 256 + 128;
            int32_t cov = rr_cov_q8(px, py,
                    (int64_t)r.x * 256, (int64_t)r.y * 256,
                    (int64_t)r.w * 256, (int64_t)r.h * 256,
                    (int64_t)radius * 256) -
                rr_cov_q8(px, py,
                    (int64_t)in.x * 256, (int64_t)in.y * 256,
                    (int64_t)in.w * 256, (int64_t)in.h * 256,
                    (int64_t)rr_clamp_radius(in, radius - thickness) * 256);
            if (cov <= 0)
                continue;
            row[x] = zd_color_blend(row[x], xrgb,
                                    (uint8_t)ZD_DRAW_CLAMP(cov, 0, 255));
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

/* ---- circles, shapes, glow, shadow ---- */

static void circ_paint(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                       int32_t radius, uint32_t xrgb, uint8_t alpha) {
    struct zd_rect b;
    int32_t x, y;

    if (!bm || !bm->pixels || radius <= 0 || alpha == 0)
        return;
    b = eff(bm, (struct zd_rect){ cx - radius - 1, cy - radius - 1,
                                  2 * radius + 3, 2 * radius + 3 });
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x) {
            int32_t cov = circ_cov_q8((int64_t)x * 256 + 128,
                                      (int64_t)y * 256 + 128,
                                      (int64_t)cx * 256, (int64_t)cy * 256,
                                      (int64_t)radius * 256);
            int32_t a;
            if (cov <= 0)
                continue;
            a = (alpha == 255) ? cov : (cov * alpha) / 255;
            row[x] = zd_color_blend(row[x], xrgb, (uint8_t)a);
        }
    }
}

void zd_draw_fill_circle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                         int32_t radius, uint32_t xrgb) {
    circ_paint(bm, cx, cy, radius, xrgb, 255);
}

void zd_draw_blend_circle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                          int32_t radius, uint32_t xrgb, uint8_t alpha) {
    circ_paint(bm, cx, cy, radius, xrgb, alpha);
}

void zd_draw_ring(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t radius, int32_t thickness, uint32_t xrgb) {
    struct zd_rect b;
    int32_t x, y, r_in;

    if (!bm || !bm->pixels || radius <= 0 || thickness <= 0)
        return;
    r_in = radius - thickness;
    if (r_in < 0)
        r_in = 0;
    b = eff(bm, (struct zd_rect){ cx - radius - 1, cy - radius - 1,
                                  2 * radius + 3, 2 * radius + 3 });
    for (y = b.y; y < b.y + b.h; ++y) {
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x) {
            int64_t px = (int64_t)x * 256 + 128, py = (int64_t)y * 256 + 128;
            int32_t cov = circ_cov_q8(px, py, (int64_t)cx * 256,
                                      (int64_t)cy * 256,
                                      (int64_t)radius * 256) -
                circ_cov_q8(px, py, (int64_t)cx * 256, (int64_t)cy * 256,
                            (int64_t)r_in * 256);
            if (cov <= 0)
                continue;
            row[x] = zd_color_blend(row[x], xrgb,
                                    (uint8_t)ZD_DRAW_CLAMP(cov, 0, 255));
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
    if (area < 0) {
        int32_t tx = x1, ty = y1;
        x1 = x2; y1 = y2; x2 = tx; y2 = ty;
        area = -area;
    }
    minx = ZD_DRAW_MAX(ZD_DRAW_MIN(x0, ZD_DRAW_MIN(x1, x2)), 0);
    miny = ZD_DRAW_MAX(ZD_DRAW_MIN(y0, ZD_DRAW_MIN(y1, y2)), 0);
    maxx = ZD_DRAW_MIN(ZD_DRAW_MAX(x0, ZD_DRAW_MAX(x1, x2)) + 1, bm->width);
    maxy = ZD_DRAW_MIN(ZD_DRAW_MAX(y0, ZD_DRAW_MAX(y1, y2)) + 1, bm->height);
    if (g_clip_on) {
        minx = ZD_DRAW_MAX(minx, g_clip.x);
        miny = ZD_DRAW_MAX(miny, g_clip.y);
        maxx = ZD_DRAW_MIN(maxx, g_clip.x + g_clip.w);
        maxy = ZD_DRAW_MIN(maxy, g_clip.y + g_clip.h);
    }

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
    struct zd_rect b;
    int32_t x, y;
    uint64_t rad2, recip_q24;
    uint32_t sr, sg, sb;

    if (!bm || !bm->pixels || radius <= 0 || alpha == 0)
        return;
    rad2 = (uint64_t)radius * (uint64_t)radius;
    if (rad2 == 0ULL)
        return;
    /* Precompute Q24 reciprocal once per glow: zero 64-bit idiv in pixel loop! */
    recip_q24 = ((1ULL << 32) + (rad2 >> 1)) / rad2;
    sr = (xrgb >> 16) & 0xFFU;
    sg = (xrgb >> 8) & 0xFFU;
    sb = xrgb & 0xFFU;
    b = eff(bm, (struct zd_rect){ cx - radius, cy - radius,
                                  2 * radius + 1, 2 * radius + 1 });
    for (y = b.y; y < b.y + b.h; ++y) {
        int64_t dy = (int64_t)(y - cy);
        uint64_t dy2 = (uint64_t)(dy * dy);
        if (dy2 >= rad2)
            continue;
        uint64_t rem_y = rad2 - dy2;
        uint32_t *row = bm->pixels + (size_t)y * (size_t)bm->stride_px;
        for (x = b.x; x < b.x + b.w; ++x) {
            int64_t dx = (int64_t)(x - cx);
            uint64_t dx2 = (uint64_t)(dx * dx);
            if (dx2 >= rem_y)
                continue;
            uint32_t t = (uint32_t)(((rem_y - dx2) * recip_q24) >> 24); /* Q8, 0..256 */
            if (t > 256U) t = 256U;
            uint32_t a = (t * t * (768U - 2U * t)) >> 16; /* smoothstep, Q8 */
            uint32_t ea = (a * (uint32_t)alpha) >> 8;
            if (ea == 0U)
                continue;
            if (ea > 255U) ea = 255U;
            uint32_t au = ea + 1U;
            row[x] = blend_fast_pre(row[x], sr * au, sg * au, sb * au, 256U - au);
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
    s.y += blur / 3;
    /* Paint each shadow ring ONLY in its outer border band (never repaint
     * the huge inner panel rect 4-6 times!). Massive speedup for frosted UI. */
    uint32_t inv_acc = 256U;
    for (k = layers; k >= 1; --k) {
        int32_t grow = blur * k / layers;
        int32_t prev_grow = (k > 1) ? (blur * (k - 1) / layers) : 0;
        struct zd_rect g = { s.x - grow, s.y - grow,
                             s.w + 2 * grow, s.h + 2 * grow };
        uint8_t a = (uint8_t)((uint32_t)alpha * (uint32_t)(layers - k + 1) /
                              (uint32_t)(layers * 2));
        if (a == 0)
            continue;
        inv_acc = (inv_acc * (256U - ((uint32_t)a + 1U))) >> 8;
        int32_t band = grow - prev_grow;
        if (band <= 0) band = 1;
        /* Top, bottom, left, right outer shadow strips only (exact alpha!). */
        zd_draw_blend_rect(bm, (struct zd_rect){ g.x + band, g.y, g.w - 2 * band, band }, 0x000000u, a);
        zd_draw_blend_rect(bm, (struct zd_rect){ g.x + band, g.y + g.h - band, g.w - 2 * band, band }, 0x000000u, a);
        zd_draw_blend_rect(bm, (struct zd_rect){ g.x, g.y, band, g.h }, 0x000000u, a);
        zd_draw_blend_rect(bm, (struct zd_rect){ g.x + g.w - band, g.y, band, g.h }, 0x000000u, a);
    }
    /* One single combined interior shadow pass instead of 4-6 full repaints! */
    uint32_t combined = (inv_acc < 256U) ? (256U - inv_acc) : 0U;
    if (combined > 255U) combined = 255U;
    if (combined > 0U)
        zd_draw_blend_round_rect(bm, s, radius, 0x000000u, (uint8_t)combined);
}

/* ---- text (8x8 bitmap font, nearest-scaled) ---- */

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

/* ---- icons ---- */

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

void zd_draw_stroke_line(struct zd_bitmap *bm, int32_t x0, int32_t y0,
                         int32_t x1, int32_t y1, int32_t width,
                         uint32_t xrgb) {
    int32_t rad = (width - 1) / 2;
    if (rad < 0)
        rad = 0;
    seg(bm, x0, y0, x1, y1, rad, xrgb);
}

/* Astroid (4-point sparkle) without sqrt:
 * sqrt(u)+sqrt(v) <= 1  <=>  u+v < 1 && (1-u-v)^2 >= 4uv. */
static void sparkle(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                    int32_t a, int32_t b, uint32_t xrgb) {
    int32_t x, y;
    for (y = cy - b - 1; y <= cy + b + 1; ++y) {
        for (x = cx - a - 1; x <= cx + a + 1; ++x) {
            int64_t ax = x - cx < 0 ? (int64_t)(cx - x) * 256
                                    : (int64_t)(x - cx) * 256;
            int64_t ay = y - cy < 0 ? (int64_t)(cy - y) * 256
                                    : (int64_t)(y - cy) * 256;
            int64_t u = ax / (a > 0 ? a : 1);  /* Q8 */
            int64_t v = ay / (b > 0 ? b : 1);
            int64_t s;
            if (u + v >= 256)
                continue;
            s = 256 - u - v;
            if (s * s >= 4 * u * v)
                blend_px(bm, x, y, xrgb, 255);
        }
    }
}

void zd_draw_icon(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t size, enum zd_draw_icon icon, uint32_t xrgb) {
    int32_t h = size / 2;
    int32_t t = ZD_DRAW_MAX(size / 8, 2);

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
        int32_t i;
        int32_t dot_y = cy + h * 3 / 4;
        for (i = 0; i < 3; ++i) {
            int32_t rad = size / 4 + i * size / 4;
            int32_t x, y;
            for (y = dot_y - rad - 1; y <= dot_y; ++y) {
                for (x = cx - rad - 1; x <= cx + rad + 1; ++x) {
                    int32_t cov =
                        circ_cov_q8((int64_t)x * 256 + 128,
                                    (int64_t)y * 256 + 128,
                                    (int64_t)cx * 256, (int64_t)dot_y * 256,
                                    (int64_t)rad * 256) -
                        circ_cov_q8((int64_t)x * 256 + 128,
                                    (int64_t)y * 256 + 128,
                                    (int64_t)cx * 256, (int64_t)dot_y * 256,
                                    (int64_t)(rad - t - 1) * 256);
                    if (cov > 0)
                        blend_px(bm, x, y, xrgb, (uint8_t)ZD_DRAW_MIN(cov, 255));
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
        {
            int32_t x, y, rad = h / 2;
            for (y = cy - h / 4 - rad - 1; y <= cy - h / 4; ++y)
                for (x = cx - rad - 1; x <= cx + rad + 1; ++x) {
                    int32_t cov =
                        circ_cov_q8((int64_t)x * 256 + 128,
                                    (int64_t)y * 256 + 128,
                                    (int64_t)cx * 256,
                                    (int64_t)(cy - h / 4) * 256,
                                    (int64_t)rad * 256) -
                        circ_cov_q8((int64_t)x * 256 + 128,
                                    (int64_t)y * 256 + 128,
                                    (int64_t)cx * 256,
                                    (int64_t)(cy - h / 4) * 256,
                                    (int64_t)(rad - t - 1) * 256);
                    if (cov > 0)
                        blend_px(bm, x, y, xrgb, (uint8_t)ZD_DRAW_MIN(cov, 255));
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
    radius = r.w * 28 / 100;
    zd_draw_gradient_round_rect(bm, r, radius,
                                zd_color_lerp(bg, ZD_COLOR_WHITE, 32),
                                bg, 1, 255);
    size = ZD_DRAW_MIN(r.w, r.h) / 2;
    zd_draw_icon(bm, r.x + r.w / 2, r.y + r.h / 2, size, icon, fg);
}
