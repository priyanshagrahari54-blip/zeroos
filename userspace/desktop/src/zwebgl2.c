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

void zwgl2_fill_triangle(struct zwgl2_ctx *c, const struct zwgl2_pt v[3]) {
    struct zwgl2_pt p[3];
    int64_t area, minx, miny, maxx, maxy, px, py;
    int64_t bias[3];
    int i;
    p[0] = v[0];
    p[1] = v[1];
    p[2] = v[2];
    area = edge(&p[0], &p[1], p[2].x, p[2].y);
    if (area == 0)
        return;
    if (area < 0) { /* make the winding positive; the area flips with it */
        struct zwgl2_pt t = p[1];
        p[1] = p[2];
        p[2] = t;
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
                int64_t zn = e[1] * p[0].z + e[2] * p[1].z + e[0] * p[2].z;
                zv = (uint16_t)(zn / area > 65535 ? 65535 : zn / area);
                if (c->depth_test && c->depth) {
                    if (!depth_pass(c->depth_func, zv, c->depth[off]))
                        continue;
                    if (c->depth_mask)
                        c->depth[off] = zv;
                }
                dst = c->rgba + off * 4u;
                if (c->blend) {
                    uint8_t out[4];
                    uint32_t sf = factor_value(c->blend_src, c->color, dst);
                    uint32_t df = factor_value(c->blend_dst, c->color, dst);
                    for (i = 0; i < 4; ++i)
                        out[i] = blend_channel(c->color[i], dst[i], sf, df);
                    dst[0] = out[0];
                    dst[1] = out[1];
                    dst[2] = out[2];
                    dst[3] = out[3];
                } else {
                    dst[0] = c->color[0];
                    dst[1] = c->color[1];
                    dst[2] = c->color[2];
                    dst[3] = c->color[3];
                }
            }
            ++c->pixels;
        }
    }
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
