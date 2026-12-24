/* zcanvas — software 2D canvas + WebGL-style 3D rasterizer.  See zcanvas.h.
 *
 * The 3D path is a genuine little pipeline: column-major 4x4 matrices,
 * MVP = proj * view * model, perspective divide, viewport transform,
 * triangle rasterization with a per-pixel depth buffer and Gouraud-ish
 * interpolated vertex colours.  All in fixed point-ish floats, no heap. */
#include <zeroos/desktop/zcanvas.h>
#include <zeroos/desktop/draw.h>

static struct zcanvas g_canvases[ZCANVAS_MAX];
static uint32_t g_canvas_dirty;

void zcanvas_init_all(void) {
    zd_memset(g_canvases, 0, sizeof(g_canvases));
    g_canvas_dirty = 0;
}

int zcanvas_create(int is_gl, int32_t w, int32_t h) {
    int i;
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (w > ZCANVAS_W) w = ZCANVAS_W;
    if (h > ZCANVAS_H) h = ZCANVAS_H;
    for (i = 0; i < ZCANVAS_MAX; ++i)
        if (!g_canvases[i].used) {
            struct zcanvas *c = &g_canvases[i];
            zd_memset(c, 0, sizeof(*c));
            c->used = 1;
            c->is_gl = is_gl ? 1 : 0;
            c->w = (uint16_t)w;
            c->h = (uint16_t)h;
            c->owner_node = -1;
            c->fill_style = 0x000000;
            c->stroke_style = 0x000000;
            c->line_width = 1;
            c->text_scale = 1;
            c->text_color = 0x000000;
            c->clear_color = 0x000000;
            /* identity matrices */
            {
                int k;
                for (k = 0; k < 16; ++k) {
                    c->model[k] = (k % 5 == 0) ? 1.0f : 0.0f;
                    c->view[k] = (k % 5 == 0) ? 1.0f : 0.0f;
                    c->proj[k] = (k % 5 == 0) ? 1.0f : 0.0f;
                }
            }
            {
                int32_t p;
                for (p = 0; p < ZCANVAS_W * ZCANVAS_H; ++p)
                    c->depth[p] = 1e30f;
            }
            g_canvas_dirty++;
            return i;
        }
    return -1;
}

struct zcanvas *zcanvas_get(int id) {
    if (id < 0 || id >= ZCANVAS_MAX || !g_canvases[id].used)
        return 0;
    return &g_canvases[id];
}

void zcanvas_set_owner(int id, int32_t node) {
    struct zcanvas *c = zcanvas_get(id);
    if (c)
        c->owner_node = node;
}

int zcanvas_by_node(int32_t node) {
    int i;
    if (node < 0)
        return -1;
    for (i = 0; i < ZCANVAS_MAX; ++i)
        if (g_canvases[i].used && g_canvases[i].owner_node == node)
            return i;
    return -1;
}

uint32_t zcanvas_take_dirty(void) {
    uint32_t d = g_canvas_dirty;
    g_canvas_dirty = 0;
    return d;
}

/* ---- 2d ------------------------------------------------------------- */

void zcanvas_set_pixel(struct zcanvas *c, int32_t x, int32_t y, uint32_t color) {
    if (!c || x < 0 || y < 0 || x >= c->w || y >= c->h)
        return;
    c->px[y * ZCANVAS_W + x] = color & 0x00ffffff;
}

void zcanvas_fill_rect(struct zcanvas *c, int32_t x, int32_t y,
                       int32_t w, int32_t h, uint32_t color) {
    int32_t px, py;
    if (!c || w <= 0 || h <= 0)
        return;
    if (x + w < 0 || y + h < 0 || x >= c->w || y >= c->h)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    for (py = y; py < y + h; ++py)
        for (px = x; px < x + w; ++px)
            c->px[py * ZCANVAS_W + px] = color & 0x00ffffff;
    g_canvas_dirty++;
}

void zcanvas_stroke_rect(struct zcanvas *c, int32_t x, int32_t y,
                         int32_t w, int32_t h, uint32_t color, int32_t lw) {
    if (!c)
        return;
    if (lw < 1) lw = 1;
    if (w <= 0 || h <= 0)
        return;
    zcanvas_fill_rect(c, x, y, w, lw, color);
    zcanvas_fill_rect(c, x, y + h - lw, w, lw, color);
    zcanvas_fill_rect(c, x, y, lw, h, color);
    zcanvas_fill_rect(c, x + w - lw, y, lw, h, color);
}

void zcanvas_clear_rect(struct zcanvas *c, int32_t x, int32_t y,
                        int32_t w, int32_t h) {
    if (!c)
        return;
    /* clear to transparent-black; painter treats 0xFF000000-ish? we use
     * the page background at paint time, so 0 here means "transparent" */
    zcanvas_fill_rect(c, x, y, w, h, 0);
    /* mark pixels as transparent via alpha bit in top byte? Keep simple:
     * 2d clear paints page background colour (white) */
    zcanvas_fill_rect(c, x, y, w, h, 0x00ffffff);
}

void zcanvas_fill_text(struct zcanvas *c, int32_t x, int32_t y,
                       const char *s, uint32_t color, int32_t scale) {
    /* draw into a bitmap view over the canvas pixels (draw.h text) */
    struct zd_bitmap bm;
    int32_t i;
    if (!c || !s)
        return;
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    zd_memset(&bm, 0, sizeof(bm));
    bm.pixels = c->px;
    bm.width = ZCANVAS_W;
    bm.height = ZCANVAS_H;
    bm.stride_px = ZCANVAS_W;
    /* zd_draw_text clips to active bounds — set full */
    {
        int32_t cx = x;
        for (i = 0; s[i]; ++i) {
            char one[2];
            int32_t gw = 7 * scale;
            if (cx + gw > c->w)
                break;
            one[0] = s[i];
            one[1] = 0;
            /* per-char draw keeps clipping trivial and bounds tight */
            zd_draw_text(&bm, cx, y, one, color, scale);
            cx += gw;
        }
    }
    g_canvas_dirty++;
}

/* ---- webgl-style 3d -------------------------------------------------- */

void zcanvas_gl_clear(struct zcanvas *c) {
    int32_t i, n;
    if (!c)
        return;
    n = ZCANVAS_W * ZCANVAS_H;
    for (i = 0; i < n; ++i) {
        c->px[i] = c->clear_color & 0x00ffffff;
        c->depth[i] = 1e30f;
    }
    g_canvas_dirty++;
}

void zcanvas_gl_matrix(struct zcanvas *c, int which, const float *m16) {
    int i;
    float *dst;
    if (!c || !m16)
        return;
    dst = which == 0 ? c->model : which == 1 ? c->view : c->proj;
    for (i = 0; i < 16; ++i)
        dst[i] = m16[i];
    c->matrix_set = 1;
}

/* 4x4 column-major multiply: out = a * b */
static void mat4_mul(const float *a, const float *b, float *out) {
    int r, c;
    for (c = 0; c < 4; ++c)
        for (r = 0; r < 4; ++r) {
            float s = 0;
            int k;
            for (k = 0; k < 4; ++k)
                s += a[k * 4 + r] * b[c * 4 + k];
            out[c * 4 + r] = s;
        }
}

static void mat4_apply(const float *m, const float *v, float *out) {
    int r;
    for (r = 0; r < 4; ++r)
        out[r] = m[0 * 4 + r] * v[0] + m[1 * 4 + r] * v[1] +
                 m[2 * 4 + r] * v[2] + m[3 * 4 + r] * v[3];
}

static float z_min3(float a, float b, float d) {
    float m = a < b ? a : b;
    return m < d ? m : d;
}
static float z_max3(float a, float b, float d) {
    float m = a > b ? a : b;
    return m > d ? m : d;
}

/* rasterize one triangle in screen space with z + interpolated colour */
static void raster_tri(struct zcanvas *c,
                       float x0, float y0, float z0, float r0, float g0, float b0,
                       float x1, float y1, float z1, float r1, float g1, float b1,
                       float x2, float y2, float z2, float r2, float g2, float b2) {
    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    int32_t minx, maxx, miny, maxy, px, py;
    float b0x, b0y, b1x, b1y;

    if (area == 0)
        return;
    /* bounding box clipped to canvas */
    minx = (int32_t)z_min3(x0, x1, x2);
    maxx = (int32_t)z_max3(x0, x1, x2) + 1;
    miny = (int32_t)z_min3(y0, y1, y2);
    maxy = (int32_t)z_max3(y0, y1, y2) + 1;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > c->w) maxx = c->w;
    if (maxy > c->h) maxy = c->h;
    if (minx >= maxx || miny >= maxy)
        return;
    b0x = x1 - x0; b0y = y1 - y0;
    b1x = x2 - x0; b1y = y2 - y0;
    {
        float inv = 1.0f / area;
        for (py = miny; py < maxy; ++py) {
            for (px = minx; px < maxx; ++px) {
                float w0x = (float)px + 0.5f - x0;
                float w0y = (float)py + 0.5f - y0;
                float l1, l2, l3;
                /* barycentric via cross products */
                l2 = (w0x * b1y - w0y * b1x) * inv;
                l3 = (b0x * w0y - b0y * w0x) * inv;
                l1 = 1.0f - l2 - l3;
                /* area sign is absorbed by inv (negative area flips the
                 * same test); inside iff all three >= 0 */
                if (l1 < 0 || l2 < 0 || l3 < 0)
                    continue;
                {
                    float z = z0 * l1 + z1 * l2 + z2 * l3;
                    int32_t idx = py * ZCANVAS_W + px;
                    if (z < c->depth[idx]) {
                        float r = r0 * l1 + r1 * l2 + r2 * l3;
                        float g = g0 * l1 + g1 * l2 + g2 * l3;
                        float b = b0 * l1 + b1 * l2 + b2 * l3;
                        int ri = (int)(r * 255.0f), gi = (int)(g * 255.0f),
                            bi = (int)(b * 255.0f);
                        if (ri < 0) ri = 0;
                        if (ri > 255) ri = 255;
                        if (gi < 0) gi = 0;
                        if (gi > 255) gi = 255;
                        if (bi < 0) bi = 0;
                        if (bi > 255) bi = 255;
                        c->depth[idx] = z;
                        c->px[idx] = ((uint32_t)ri << 16) |
                                     ((uint32_t)gi << 8) | (uint32_t)bi;
                    }
                }
            }
        }
    }
}

void zcanvas_gl_draw_tris(struct zcanvas *c, const float *pos,
                          const float *col, uint32_t nverts) {
    float mv[16], mvp[16];
    uint32_t t;
    if (!c || !pos || !col || !nverts)
        return;
    nverts -= nverts % 3;
    mat4_mul(c->view, c->model, mv);
    mat4_mul(c->proj, mv, mvp);
    for (t = 0; t + 2 < nverts; t += 3) {
        float sx[3], sy[3], sz[3];
        float cr[3], cg[3], cb[3];
        int k, ok = 1;
        for (k = 0; k < 3; ++k) {
            float in[4] = { pos[(t + k) * 3], pos[(t + k) * 3 + 1],
                            pos[(t + k) * 3 + 2], 1.0f };
            float clip[4];
            mat4_apply(mvp, in, clip);
            if (clip[3] < 0.0001f) { ok = 0; break; } /* behind camera */
            {
                float iw = 1.0f / clip[3];
                float ndc_x = clip[0] * iw, ndc_y = clip[1] * iw,
                      ndc_z = clip[2] * iw;
                sx[k] = (ndc_x * 0.5f + 0.5f) * (float)c->w;
                sy[k] = (0.5f - ndc_y * 0.5f) * (float)c->h;
                sz[k] = ndc_z; /* smaller = nearer in clip space (w>0) */
            }
            cr[k] = col[(t + k) * 3];
            cg[k] = col[(t + k) * 3 + 1];
            cb[k] = col[(t + k) * 3 + 2];
        }
        if (!ok)
            continue;
        raster_tri(c, sx[0], sy[0], sz[0], cr[0], cg[0], cb[0],
                   sx[1], sy[1], sz[1], cr[1], cg[1], cb[1],
                   sx[2], sy[2], sz[2], cr[2], cg[2], cb[2]);
    }
    g_canvas_dirty++;
}
