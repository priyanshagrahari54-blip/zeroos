#include <zeroos/desktop/zwebgl2.h>

int zwgl2_init(struct zwgl2_ctx *c, uint8_t *buf, size_t buf_len, uint32_t w, uint32_t h) {
    if (!c || !buf || w == 0 || h == 0 || w > ZWGL2_MAX_DIM || h > ZWGL2_MAX_DIM)
        return -ZD_EINVAL;
    if (buf_len < (size_t)w * (size_t)h * 4u)
        return -ZD_EOVERFLOW;
    zd_memset(c, 0, sizeof(*c));
    c->rgba = buf;
    c->w = w;
    c->h = h;
    c->x0 = 0;
    c->y0 = 0;
    c->x1 = w;
    c->y1 = h;
    c->depth_mask = 1; /* GL default: depth writes enabled */
    c->pos_var = -1;
    c->gl_pos_var = -1;
    c->frag_var = -1;
    c->color_var = -1;
    c->uv_attr = -1;
    c->uv_vs = -1;
    c->uv_fs = -1;
    return 0;
}

void zwgl2_clear(struct zwgl2_ctx *c, const uint8_t rgba[4]) {
    uint32_t x, y;
    for (y = c->y0; y < c->y1; ++y) {
        uint8_t *row = c->rgba + ((size_t)y * c->w + c->x0) * 4u;
        for (x = c->x0; x < c->x1; ++x) {
            row[0] = rgba[0];
            row[1] = rgba[1];
            row[2] = rgba[2];
            row[3] = rgba[3];
            row += 4;
        }
    }
}

int zwgl2_set_depth(struct zwgl2_ctx *c, uint16_t *buf, size_t buf_len) {
    if (!buf) {
        c->depth = NULL;
        c->depth_test = 0;
        return 0;
    }
    if (buf_len < (size_t)c->w * (size_t)c->h * 2u)
        return -ZD_EOVERFLOW;
    c->depth = buf;
    return 0;
}

static int func_ok(enum zwgl2_func f) {
    return (int)f >= (int)ZWGL2_NEVER && (int)f <= (int)ZWGL2_ALWAYS;
}

static int factor_ok(enum zwgl2_factor f) {
    return (int)f >= (int)ZWGL2_ZERO && (int)f <= (int)ZWGL2_ONE_MINUS_DST_ALPHA;
}

int zwgl2_depth_test(struct zwgl2_ctx *c, int enable, enum zwgl2_func f) {
    if (!func_ok(f))
        return -ZD_EINVAL;
    if (enable && !c->depth)
        return -ZD_ESTATE;
    c->depth_test = enable ? 1 : 0;
    c->depth_func = f;
    return 0;
}

void zwgl2_depth_mask(struct zwgl2_ctx *c, int write) {
    c->depth_mask = write ? 1 : 0;
}

void zwgl2_clear_depth(struct zwgl2_ctx *c, uint16_t value) {
    uint32_t x, y;
    if (!c->depth)
        return;
    for (y = c->y0; y < c->y1; ++y)
        for (x = c->x0; x < c->x1; ++x)
            c->depth[(size_t)y * c->w + x] = value;
}

int zwgl2_blend(struct zwgl2_ctx *c, int enable, enum zwgl2_factor sf, enum zwgl2_factor df) {
    if (!factor_ok(sf) || !factor_ok(df))
        return -ZD_EINVAL;
    c->blend = enable ? 1 : 0;
    c->blend_src = sf;
    c->blend_dst = df;
    return 0;
}

void zwgl2_set_color(struct zwgl2_ctx *c, const uint8_t rgba[4]) {
    zd_memcpy(c->color, rgba, 4);
}

int zwgl2_scissor(struct zwgl2_ctx *c, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint64_t x1, y1;
    if (w == 0 || h == 0)
        return -ZD_EINVAL;
    x1 = (uint64_t)x + w;
    y1 = (uint64_t)y + h;
    if (x >= c->w || y >= c->h)
        return -ZD_EINVAL;
    c->x0 = x;
    c->y0 = y;
    c->x1 = x1 > c->w ? c->w : (uint32_t)x1;
    c->y1 = y1 > c->h ? c->h : (uint32_t)y1;
    return 0;
}

/* Top-left rule for an edge with direction (dx, dy) in a positive-area triangle:
 * a pixel centre exactly on the edge is inside only on a top or left edge.
 * Reversing the direction flips the answer, so a shared edge is drawn once. */
static int is_top_left(int64_t dx, int64_t dy) {
    return dy < 0 || (dy == 0 && dx > 0);
}

static int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0)))
        --q;
    return q;
}

/* Edge function: positive on the inside of edge a->b for points to its left. */
static int64_t edge(const struct zwgl2_pt *a, const struct zwgl2_pt *b, int64_t px, int64_t py) {
    return ((int64_t)b->x - a->x) * (py - a->y) - ((int64_t)b->y - a->y) * (px - a->x);
}

/* Factor value 0..255 for a blend factor, given source and destination pixel. */
static uint32_t factor_value(enum zwgl2_factor f, const uint8_t src[4], const uint8_t dst[4]) {
    switch (f) {
    case ZWGL2_ZERO: return 0;
    case ZWGL2_ONE: return 255;
    case ZWGL2_SRC_ALPHA: return src[3];
    case ZWGL2_ONE_MINUS_SRC_ALPHA: return 255u - src[3];
    case ZWGL2_DST_ALPHA: return dst[3];
    default: return 255u - dst[3];
    }
}

static uint8_t blend_channel(uint8_t s, uint8_t d, uint32_t sf, uint32_t df) {
    uint32_t v = ((uint32_t)s * sf + (uint32_t)d * df + 127u) / 255u;
    return v > 255u ? 255u : (uint8_t)v;
}

static int depth_pass(enum zwgl2_func f, uint16_t incoming, uint16_t stored) {
    switch (f) {
    case ZWGL2_NEVER: return 0;
    case ZWGL2_LESS: return incoming < stored;
    case ZWGL2_EQUAL: return incoming == stored;
    case ZWGL2_LEQUAL: return incoming <= stored;
    case ZWGL2_GREATER: return incoming > stored;
    case ZWGL2_NOTEQUAL: return incoming != stored;
    case ZWGL2_GEQUAL: return incoming >= stored;
    default: return 1;
    }
}

/* Shared rasterizer.  shaded selects the fragment shader for colour; otherwise
 * the fill colour is used.  vary holds the varying at each vertex (NULL: none). */
static void raster(struct zwgl2_ctx *c, const struct zwgl2_pt v[3], int shaded, const float vary[3][2]);

void zwgl2_fill_triangle(struct zwgl2_ctx *c, const struct zwgl2_pt v[3]) {
    raster(c, v, 0, NULL);
}

static int shade_pixel(struct zwgl2_ctx *c, uint32_t px, uint32_t py, uint16_t z, const float uv[2],
                       uint8_t out[4]) {
    float in[4], col[4];
    int n = 0, i;
    in[0] = (float)px + 0.5f;
    in[1] = (float)py + 0.5f;
    in[2] = (float)z / 65535.0f;
    in[3] = 1.0f;
    zwgsl_var_set(c->fs, c->frag_var, in, 4);
    if (c->uv_fs >= 0)
        zwgsl_var_set(c->fs, c->uv_fs, uv, 2);
    zwgsl_run(c->fs);
    if (zwgsl_discarded(c->fs))
        return 0;
    zwgsl_var_get(c->fs, c->color_var, col, &n);
    for (i = 0; i < 4; ++i) {
        float x = col[i];
        if (x < 0.0f)
            x = 0.0f;
        if (x > 1.0f)
            x = 1.0f;
        out[i] = (uint8_t)(x * 255.0f + 0.5f);
    }
    return 1;
}

static void raster(struct zwgl2_ctx *c, const struct zwgl2_pt v[3], int shaded, const float vary[3][2]) {
    struct zwgl2_pt p[3];
    float pv[3][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}};
    int64_t area, minx, miny, maxx, maxy, px, py;
    int64_t bias[3];
    int i;
    p[0] = v[0];
    p[1] = v[1];
    p[2] = v[2];
    if (vary)
        zd_memcpy(pv, vary, sizeof(pv));
    area = edge(&p[0], &p[1], p[2].x, p[2].y);
    if (area == 0)
        return;
    if (area < 0) { /* make the winding positive; the area flips with it */
        struct zwgl2_pt t = p[1];
        float tv0 = pv[1][0], tv1 = pv[1][1];
        p[1] = p[2];
        p[2] = t;
        pv[1][0] = pv[2][0];
        pv[1][1] = pv[2][1];
        pv[2][0] = tv0;
        pv[2][1] = tv1;
        area = -area;
    }
    /* bounding box in pixels, clipped to the scissor */
    minx = p[0].x;
    maxx = p[0].x;
    miny = p[0].y;
    maxy = p[0].y;
    for (i = 1; i < 3; ++i) {
        if (p[i].x < minx) minx = p[i].x;
        if (p[i].x > maxx) maxx = p[i].x;
        if (p[i].y < miny) miny = p[i].y;
        if (p[i].y > maxy) maxy = p[i].y;
    }
    minx = floor_div(minx, ZWGL2_SUB);
    miny = floor_div(miny, ZWGL2_SUB);
    maxx = floor_div(maxx + ZWGL2_SUB - 1, ZWGL2_SUB);
    maxy = floor_div(maxy + ZWGL2_SUB - 1, ZWGL2_SUB);
    if (minx < (int64_t)c->x0) minx = c->x0;
    if (miny < (int64_t)c->y0) miny = c->y0;
    if (maxx > (int64_t)c->x1) maxx = c->x1;
    if (maxy > (int64_t)c->y1) maxy = c->y1;
    /* the top-left bias per edge: 0 when the edge is top-left, -1 otherwise */
    for (i = 0; i < 3; ++i) {
        const struct zwgl2_pt *a = &p[i], *b = &p[(i + 1) % 3];
        bias[i] = is_top_left((int64_t)b->x - a->x, (int64_t)b->y - a->y) ? 0 : -1;
    }
    for (py = miny; py < maxy; ++py) {
        for (px = minx; px < maxx; ++px) {
            int inside = 1;
            int64_t cx = px * ZWGL2_SUB + ZWGL2_SUB / 2;
            int64_t cy = py * ZWGL2_SUB + ZWGL2_SUB / 2;
            int64_t e[3];
            uint8_t *dst;
            for (i = 0; i < 3; ++i) {
                const struct zwgl2_pt *a = &p[i], *b = &p[(i + 1) % 3];
                e[i] = edge(a, b, cx, cy);
                if (e[i] < 0 || (e[i] == 0 && bias[i] < 0))
                    inside = 0;
            }
            if (!inside)
                continue;
            /* e[i] is the weight of the vertex opposite edge i: e[0] -> p[2],
             * e[1] -> p[0], e[2] -> p[1].  The weights sum to area. */
            {
                size_t off = (size_t)py * c->w + (size_t)px;
                uint16_t zv = 0;
                uint8_t src[4];
                float uvp[2] = {0.0f, 0.0f};
                int64_t zn = e[1] * p[0].z + e[2] * p[1].z + e[0] * p[2].z;
                zv = (uint16_t)(zn / area > 65535 ? 65535 : zn / area);
                if (vary) {
                    int j;
                    for (j = 0; j < 2; ++j)
                        uvp[j] = ((float)e[1] * pv[0][j] + (float)e[2] * pv[1][j] + (float)e[0] * pv[2][j]) /
                                 (float)area;
                }
                /* the fragment shader runs first: discard drops the pixel
                 * before the depth test and blending */
                if (shaded) {
                    if (!shade_pixel(c, (uint32_t)px, (uint32_t)py, zv, uvp, src))
                        continue;
                } else {
                    zd_memcpy(src, c->color, 4);
                }
                if (c->depth_test && c->depth) {
                    if (!depth_pass(c->depth_func, zv, c->depth[off]))
                        continue;
                    if (c->depth_mask)
                        c->depth[off] = zv;
                }
                dst = c->rgba + off * 4u;
                if (c->blend) {
                    uint8_t out[4];
                    uint32_t sf = factor_value(c->blend_src, src, dst);
                    uint32_t df = factor_value(c->blend_dst, src, dst);
                    for (i = 0; i < 4; ++i)
                        out[i] = blend_channel(src[i], dst[i], sf, df);
                    dst[0] = out[0];
                    dst[1] = out[1];
                    dst[2] = out[2];
                    dst[3] = out[3];
                } else {
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                    dst[3] = src[3];
                }
            }
            ++c->pixels;
        }
    }
}

/* Counts user variables of a kind and component count; returns the first. */
static int pick_user(const struct zwgsl_prog *p, int kind, int comps, int32_t *out) {
    uint32_t i;
    int32_t found = -1;
    for (i = 0; i < p->nvar; ++i) {
        const struct zwgsl_var *v = &p->vars[i];
        if (v->kind != kind || (v->nlen >= 3 && v->name[0] == 'g' && v->name[1] == 'l' && v->name[2] == '_'))
            continue;
        if (zwgsl_var_components(p, (int)i) != comps)
            continue;
        if (found >= 0)
            return -ZD_EINVAL; /* two of the same kind */
        found = (int32_t)i;
    }
    *out = found;
    return 0;
}

/* Rejects user variables whose kind and size this path does not serve. */
static int check_user(const struct zwgsl_prog *p, int kind, int comps_a, int comps_b) {
    uint32_t i;
    for (i = 0; i < p->nvar; ++i) {
        const struct zwgsl_var *v = &p->vars[i];
        int n;
        if (v->kind != kind || (v->nlen >= 3 && v->name[0] == 'g' && v->name[1] == 'l' && v->name[2] == '_'))
            continue;
        n = zwgsl_var_components(p, (int)i);
        if (n != comps_a && n != comps_b)
            return -ZD_EINVAL;
    }
    return 0;
}

static void tex_fetch(void *ctx, int unit, float s, float t, float out[4]);

int zwgl2_use_program(struct zwgl2_ctx *c, struct zwgsl_prog *vs, struct zwgsl_prog *fs) {
    int32_t pos = -1, uvi = -1, uvo = -1, uvf = -1, color = -1, glpos;
    int r;
    if (!vs && !fs) {
        c->vs = NULL;
        c->fs = NULL;
        return 0;
    }
    if (!vs || !fs || vs->stage != ZWGSL_STAGE_VERTEX || fs->stage != ZWGSL_STAGE_FRAGMENT)
        return -ZD_EINVAL;
    glpos = zwgsl_var_find(vs, "gl_Position", 11);
    if (glpos < 0 || zwgsl_var_components(vs, glpos) != 4)
        return -ZD_EINVAL;
    if (check_user(vs, ZWGSL_VAR_IN, 2, 4) || check_user(vs, ZWGSL_VAR_OUT, 2, 2) ||
        check_user(fs, ZWGSL_VAR_IN, 2, 2) || check_user(fs, ZWGSL_VAR_OUT, 4, 4))
        return -ZD_EINVAL;
    if (pick_user(vs, ZWGSL_VAR_IN, 4, &pos) || pick_user(vs, ZWGSL_VAR_IN, 2, &uvi) ||
        pick_user(vs, ZWGSL_VAR_OUT, 2, &uvo) || pick_user(fs, ZWGSL_VAR_IN, 2, &uvf) ||
        pick_user(fs, ZWGSL_VAR_OUT, 4, &color))
        return -ZD_EINVAL;
    if (color < 0 || (uvo >= 0) != (uvf >= 0))
        return -ZD_EINVAL;
    r = 0;
    c->vs = vs;
    c->fs = fs;
    c->pos_var = pos;
    c->color_var = color;
    c->gl_pos_var = glpos;
    c->frag_var = zwgsl_var_find(fs, "gl_FragCoord", 12);
    c->uv_attr = uvi;
    c->uv_vs = uvo;
    c->uv_fs = uvf;
    zwgsl_set_texture_fn(vs, tex_fetch, c);
    zwgsl_set_texture_fn(fs, tex_fetch, c);
    return r;
}

/* Converts one 12.4 coordinate; clamps far outside the framebuffer. */
static int32_t to_fixed(float s) {
    float t = s * (float)ZWGL2_SUB;
    if (t > 1.0e6f)
        t = 1.0e6f;
    if (t < -1.0e6f)
        t = -1.0e6f;
    return (int32_t)(t >= 0.0f ? t + 0.5f : t - 0.5f);
}

/* Nearest texel index along one axis, clamp to edge. */
static uint32_t texel_index(float f, uint32_t n) {
    uint32_t x;
    if (!(f > 0.0f))
        return 0;
    if (f >= 1.0f)
        return n - 1;
    x = (uint32_t)(f * (float)n);
    return x >= n ? n - 1 : x;
}

static void tex_fetch(void *ctx, int unit, float s, float t, float out[4]) {
    struct zwgl2_ctx *c = (struct zwgl2_ctx *)ctx;
    const struct zwgl2_tex *tx;
    size_t off;
    int i;
    if (unit < 0 || unit >= ZWGL2_TEX_UNITS || !c->units[unit]) {
        out[0] = 0.0f;
        out[1] = 0.0f;
        out[2] = 0.0f;
        out[3] = 1.0f;
        return;
    }
    tx = c->units[unit];
    off = ((size_t)texel_index(t, tx->h) * tx->w + texel_index(s, tx->w)) * 4u;
    for (i = 0; i < 4; ++i)
        out[i] = (float)tx->rgba[off + (size_t)i] / 255.0f;
}

int zwgl2_draw_triangles(struct zwgl2_ctx *c, const float *pos, uint32_t nverts) {
    return zwgl2_draw_triangles_uv(c, pos, NULL, nverts);
}

int zwgl2_draw_triangles_uv(struct zwgl2_ctx *c, const float *pos, const float *uv, uint32_t nverts) {
    uint32_t t;
    if (!c->vs || !c->fs)
        return -ZD_ESTATE;
    if (!pos || nverts == 0 || nverts % 3 != 0)
        return -ZD_EINVAL;
    for (t = 0; t < nverts; t += 3) {
        struct zwgl2_pt v[3];
        float vary[3][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}};
        int ok = 1, k;
        for (k = 0; k < 3 && ok; ++k) {
            const float *in = pos + (size_t)(t + (uint32_t)k) * 4u;
            float cl[4], fw, ndc_x, ndc_y, ndc_z, vv[2];
            int n = 0;
            if (c->pos_var >= 0)
                zwgsl_var_set(c->vs, c->pos_var, in, 4);
            if (c->uv_attr >= 0) {
                static const float zero_uv[2] = {0.0f, 0.0f};
                zwgsl_var_set(c->vs, c->uv_attr, uv ? uv + (size_t)(t + (uint32_t)k) * 2u : zero_uv, 2);
            }
            zwgsl_run(c->vs);
            zwgsl_var_get(c->vs, c->gl_pos_var, cl, &n);
            fw = cl[3];
            if (fw <= 0.0f) {
                ok = 0;
                break;
            }
            if (c->uv_vs >= 0) {
                zwgsl_var_get(c->vs, c->uv_vs, vv, &n);
                vary[k][0] = vv[0];
                vary[k][1] = vv[1];
            }
            ndc_x = cl[0] / fw;
            ndc_y = cl[1] / fw;
            ndc_z = cl[2] / fw;
            /* window: x to the right, y down (top row first) */
            v[k].x = to_fixed((ndc_x * 0.5f + 0.5f) * (float)c->w);
            v[k].y = to_fixed((0.5f - ndc_y * 0.5f) * (float)c->h);
            {
                float d = (ndc_z * 0.5f + 0.5f) * 65535.0f;
                if (d < 0.0f)
                    d = 0.0f;
                if (d > 65535.0f)
                    d = 65535.0f;
                v[k].z = (uint16_t)(d + 0.5f > 65535.0f ? 65535.0f : d + 0.5f);
            }
        }
        if (ok)
            raster(c, v, 1, c->uv_vs >= 0 ? (const float (*)[2])vary : NULL);
    }
    return 0;
}

int zwgl2_tex_init(struct zwgl2_tex *t, uint8_t *buf, size_t buf_len, uint32_t w, uint32_t h) {
    if (!t || !buf || w == 0 || h == 0 || w > ZWGL2_MAX_DIM || h > ZWGL2_MAX_DIM)
        return -ZD_EINVAL;
    if (buf_len < (size_t)w * (size_t)h * 4u)
        return -ZD_EOVERFLOW;
    t->rgba = buf;
    t->w = w;
    t->h = h;
    return 0;
}

int zwgl2_bind_texture(struct zwgl2_ctx *c, uint32_t unit, struct zwgl2_tex *t) {
    if (!c || unit >= ZWGL2_TEX_UNITS)
        return -ZD_EINVAL;
    c->units[unit] = t;
    return 0;
}

static int name_is(const char *type, uint32_t len, const char *want) {
    uint32_t i = 0;
    while (want[i] && i < len && type[i] == want[i])
        ++i;
    return i == len && want[i] == 0;
}

int zwgl_get_context_route(const char *type, uint32_t len, uint8_t hw_gl_es3,
                           enum zwgl_backend *out) {
    if (!type || !out || len == 0)
        return -ZD_EINVAL;
    if (name_is(type, len, "2d")) {
        *out = ZWGL_BACKEND_2D;
        return 0;
    }
    if (name_is(type, len, "webgl2")) {
        *out = hw_gl_es3 ? ZWGL_BACKEND_GL_HW : ZWGL_BACKEND_GL_SOFT;
        return 0;
    }
    if (name_is(type, len, "webgpu"))
        return -ZD_ENODEV;
    return -ZD_EINVAL;
}
