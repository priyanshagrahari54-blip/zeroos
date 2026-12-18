/* Freestanding antialiased text/icon renderer over the generated atlases.
 *
 * Pixel convention: y is the TOP of the ascent line (matches the classic
 * zd_draw_text top-left convention).  Glyphs are 8-bit coverage alpha and
 * are composited with zd_color_blend(), so text sits correctly on glass,
 * gradients and wallpaper.  Everything is integer-only so the renderer
 * links into the -mgeneral-regs-only session image.
 */
#include <zeroos/desktop/draw.h>
#include <zeroos/desktop/font_atlas.h>
#include <zeroos/desktop/theme.h>

/* ---- UTF-8 (the UI charset needs at most 2-byte sequences) ---- */

static uint32_t utf8_next(const char *s, int32_t *i) {
    unsigned char c = (unsigned char)s[*i];
    if (c == 0)
        return 0;
    if (c < 0x80) {
        *i += 1;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && s[*i + 1]) {
        uint32_t cp = ((uint32_t)(c & 0x1F) << 6) |
                      (uint32_t)((unsigned char)s[*i + 1] & 0x3F);
        *i += 2;
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && s[*i + 1] && s[*i + 2]) {
        /* 3-byte sequences: typographic quotes, dashes, ellipsis, arrows */
        uint32_t cp = ((uint32_t)(c & 0x0F) << 12) |
                      ((uint32_t)((unsigned char)s[*i + 1] & 0x3F) << 6) |
                      (uint32_t)((unsigned char)s[*i + 2] & 0x3F);
        *i += 3;
        return cp;
    }
    *i += 1; /* skip unknown */
    return 0xFFFD;
}

const struct zd_font_glyph *zd_font_glyph(const struct zd_font_atlas *a,
                                          uint32_t cp) {
    int32_t lo = 0, hi;
    if (!a || !a->glyphs)
        return 0;
    hi = a->nglyphs - 1;
    while (lo <= hi) {
        int32_t mid = (lo + hi) / 2;
        if (a->cps[mid] == cp)
            return &a->glyphs[mid];
        if (a->cps[mid] < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

int32_t zd_font_width(const struct zd_font_atlas *a, const char *s) {
    int32_t i = 0, w = 0;
    if (!a || !s)
        return 0;
    while (s[i]) {
        uint32_t cp = utf8_next(s, &i);
        const struct zd_font_glyph *g = zd_font_glyph(a, cp);
        w += g ? g->adv : 8;
    }
    return w;
}

static void glyph_blit(struct zd_bitmap *bm, const struct zd_font_atlas *a,
                       const struct zd_font_glyph *g, int32_t x, int32_t y,
                       uint32_t xrgb) {
    struct zd_rect clip = zd_draw_active_bounds(bm);
    int32_t clip_right = clip.x + clip.w;
    int32_t clip_bottom = clip.y + clip.h;
    int32_t gx, gy;

    /* Font atlas blits share the rasterizer's active damage/strip clip.
     * Without this, glyph pixels outside a clipped strip still write through
     * the strip's rebased pixel pointer, potentially before the buffer. */
    if (clip.w <= 0 || clip.h <= 0)
        return;

    for (gy = 0; gy < g->h; ++gy) {
        int32_t py = y + g->ty + gy;
        uint32_t *row;
        if (py < clip.y || py >= clip_bottom)
            continue;
        row = bm->pixels + (size_t)py * (size_t)bm->stride_px;
        for (gx = 0; gx < g->w; ++gx) {
            int32_t px = x + g->bx + gx;
            uint8_t cov;
            if (px < clip.x || px >= clip_right)
                continue;
            cov = a->alpha[g->off + (size_t)gy * g->w + gx];
            if (!cov)
                continue;
            row[px] = zd_color_blend(row[px], xrgb, cov);
        }
    }
}

void zd_font_draw(struct zd_bitmap *bm, int32_t x, int32_t y, const char *s,
                  uint32_t xrgb, const struct zd_font_atlas *a) {
    int32_t i = 0;
    if (!bm || !bm->pixels || !s || !a)
        return;
    while (s[i]) {
        uint32_t cp = utf8_next(s, &i);
        const struct zd_font_glyph *g = zd_font_glyph(a, cp);
        if (g) {
            if (g->w && g->h)
                glyph_blit(bm, a, g, x, y, xrgb);
            x += g->adv;
        } else {
            x += 8;
        }
    }
}

void zd_font_draw_c(struct zd_bitmap *bm, int32_t cx, int32_t y,
                    const char *s, uint32_t xrgb, const struct zd_font_atlas *a) {
    zd_font_draw(bm, cx - zd_font_width(a, s) / 2, y, s, xrgb, a);
}

/* ---- icon glyphs (Font Awesome solid, enum order = glyph order) ---- */

static const struct zd_font_atlas *icon_atlas(int32_t size) {
    return size >= 20 ? &zd_font_icons22 : &zd_font_icons16;
}

void zd_icon_draw(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                  int32_t size, enum zd_draw_icon icon, uint32_t xrgb) {
    const struct zd_font_atlas *a = icon_atlas(size);
    const struct zd_font_glyph *g;
    if (!bm || !bm->pixels || icon < 0 || (int)icon >= a->nglyphs)
        return;
    g = &a->glyphs[(int)icon];
    if (!g->w || !g->h)
        return;
    glyph_blit(bm, a, g, cx - (int32_t)g->w / 2, cy - (int32_t)g->h / 2,
               xrgb);
}

void zd_brand_draw(struct zd_bitmap *bm, int32_t cx, int32_t cy,
                   int32_t size, enum zd_brand_icon icon, uint32_t xrgb) {
    const struct zd_font_atlas *a =
        size >= 20 ? &zd_font_brands22 : &zd_font_brands16;
    const struct zd_font_glyph *g;
    if (!bm || !bm->pixels || icon < 0 || (int)icon >= a->nglyphs)
        return;
    g = &a->glyphs[(int)icon];
    if (!g->w || !g->h)
        return;
    glyph_blit(bm, a, g, cx - (int32_t)g->w / 2, cy - (int32_t)g->h / 2,
               xrgb);
}
