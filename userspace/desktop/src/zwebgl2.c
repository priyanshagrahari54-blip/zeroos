/* zwebgl2 — software rasterizer with zwgsl IR shaders.  Zero heap. */

#include <zeroos/desktop/zwebgl2.h>

/* texture pool: bounded, file-scope (64 MB cap, committed lazily) */
static uint8_t g_texmem[ZGL_TEX_MEM];
static int gl_err(struct zgl_ctx *c, int code);

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

void zgl_init(struct zgl_ctx *c) {
    uint32_t i;
    if (!c)
        return;
    zd_memset(c, 0, sizeof(*c));
    c->w = ZGL_W;
    c->h = ZGL_H;
    c->cur_prog = -1;
    c->tex0 = -1;
    c->idx_buf = -1;
    c->err = 0;
    zwgsl_ir_reset(&c->ir);
    c->depth_clear = 0xffff; /* glClearDepth(1.0) */
    for (i = 0; i < ZGL_W * ZGL_H; ++i) {
        c->depth[i] = 0xffffu;
        c->stencil[i] = 0;
    }
    /* render target: default canvas */
    c->fb_color = c->rgba;
    c->fb_depth = c->depth;
    c->fb_sten = c->stencil;
    c->fb_w = ZGL_W;
    c->fb_h = ZGL_H;
    /* GL state defaults */
    c->blend_src_rgb = ZGL_ONE;
    c->blend_dst_rgb = ZGL_ZERO;
    c->blend_src_a = ZGL_ONE;
    c->blend_dst_a = ZGL_ZERO;
    c->blend_eq = ZGL_FUNC_ADD;
    c->depth_func = ZGL_LESS;
    c->depth_mask = 1;
    c->stencil_func = ZGL_ALWAYS;
    c->stencil_ref = 0;
    c->stencil_val_mask = 0xff;
    c->stencil_fail = ZGL_KEEP;
    c->stencil_zfail = ZGL_KEEP;
    c->stencil_zpass = ZGL_KEEP;
    c->stencil_wmask = 0xff;
    c->sc_w = ZGL_W;
    c->sc_h = ZGL_H;
    c->cull_face = ZGL_BACK;
    c->front_face = ZGL_CCW;
    /* VAO 0 is the default array (always present) */
    c->vaos[0].used = 1;
    c->vaos[0].idx_buf = -1;
    c->cur_vao = 0;
    c->cur_fbo = -1;
    c->cur_rb = -1;
}

void zgl_viewport(struct zgl_ctx *c, int x, int y, uint32_t w, uint32_t h) {
    if (!c || w == 0 || h == 0 || w > ZGL_W || h > ZGL_H ||
        x < 0 || y < 0 || (uint32_t)x + w > ZGL_W || (uint32_t)y + h > ZGL_H)
        return;
    c->vp_x = x;
    c->vp_y = y;
    c->w = w;
    c->h = h;
}

void zgl_clear_color(struct zgl_ctx *c, float r, float g, float b, float a) {
    uint32_t i;
    if (!c)
        return;
    c->clear_rgba[0] = r;
    c->clear_rgba[1] = g;
    c->clear_rgba[2] = b;
    c->clear_rgba[3] = a;
    {
        uint8_t cr = (uint8_t)(clampf(r, 0, 1) * 255.0f + 0.5f);
        uint8_t cg = (uint8_t)(clampf(g, 0, 1) * 255.0f + 0.5f);
        uint8_t cb = (uint8_t)(clampf(b, 0, 1) * 255.0f + 0.5f);
        uint8_t ca = (uint8_t)(clampf(a, 0, 1) * 255.0f + 0.5f);
        for (i = 0; i < ZGL_W * ZGL_H; ++i) {
            c->rgba[i * 4 + 0] = cr;
            c->rgba[i * 4 + 1] = cg;
            c->rgba[i * 4 + 2] = cb;
            c->rgba[i * 4 + 3] = ca;
        }
    }
}

void zgl_clear_depth(struct zgl_ctx *c, uint16_t d) {
    uint32_t i;
    if (!c)
        return;
    c->depth_clear = d;
    for (i = 0; i < ZGL_W * ZGL_H; ++i)
        c->depth[i] = d;
}

/* ---- textures ---- */

void zgl_clear(struct zgl_ctx *c, uint32_t mask) {
    int x0, y0, x1, y1, px, py;
    if (!c)
        return;
    x0 = 0;
    y0 = 0;
    x1 = (int)c->fb_w;
    y1 = (int)c->fb_h;
    if (c->scissor_test) {
        if (c->sc_x > x0)
            x0 = c->sc_x;
        if (c->sc_y > y0)
            y0 = c->sc_y;
        if (c->sc_x + (int)c->sc_w < x1)
            x1 = c->sc_x + (int)c->sc_w;
        if (c->sc_y + (int)c->sc_h < y1)
            y1 = c->sc_y + (int)c->sc_h;
    }
    if (x1 <= x0 || y1 <= y0)
        return;
    if (mask & ZGL_COLOR_BUFFER_BIT) {
        uint8_t cl[4];
        int i;
        for (i = 0; i < 4; ++i)
            cl[i] = (uint8_t)(clampf(c->clear_rgba[i], 0, 1) * 255.0f + 0.5f);
        for (py = y0; py < y1; ++py)
            for (px = x0; px < x1; ++px) {
                uint8_t *o = &c->fb_color[((uint32_t)py * c->fb_w + px) * 4];
                o[0] = cl[0];
                o[1] = cl[1];
                o[2] = cl[2];
                o[3] = cl[3];
            }
    }
    if ((mask & ZGL_DEPTH_BUFFER_BIT) && c->fb_depth) {
        for (py = y0; py < y1; ++py)
            for (px = x0; px < x1; ++px)
                c->fb_depth[(uint32_t)py * c->fb_w + px] =
                    (uint16_t)c->depth_clear;
    }
    if ((mask & ZGL_STENCIL_BUFFER_BIT) && c->fb_sten) {
        for (py = y0; py < y1; ++py)
            for (px = x0; px < x1; ++px)
                c->fb_sten[(uint32_t)py * c->fb_w + px] =
                    (uint8_t)(c->stencil_clear & 0xff);
    }
}

int zgl_create_texture(struct zgl_ctx *c) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    for (i = 0; i < ZGL_MAX_TEXTURES; ++i) {
        if (!c->tex[i].used) {
            c->tex[i].used = 1;
            c->tex[i].off = c->tex_used;
            c->tex[i].w = c->tex[i].h = 0;
            return i + 1;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

int zgl_tex_image2d(struct zgl_ctx *c, int tex, uint32_t w, uint32_t h,
                    const uint8_t *rgba) {
    struct zgl_tex *t;
    uint32_t bytes;
    if (!c || tex < 1 || tex > ZGL_MAX_TEXTURES || !rgba || w == 0 || h == 0 ||
        w > ZGL_TEX_MAX_DIM || h > ZGL_TEX_MAX_DIM)
        return -ZD_EINVAL;
    t = &c->tex[tex - 1];
    if (!t->used)
        return -ZD_EINVAL;
    bytes = w * h * 4;
    if (t->off + bytes > ZGL_TEX_MEM)
        return gl_err(c, -ZD_EOVERFLOW);
    zd_memcpy(g_texmem + t->off, rgba, bytes);
    t->w = (uint16_t)w;
    t->h = (uint16_t)h;
    c->tex_used = t->off + bytes;
    return 0;
}

int zgl_bind_texture(struct zgl_ctx *c, int tex) {
    if (!c || tex < 1 || tex > ZGL_MAX_TEXTURES || !c->tex[tex - 1].used)
        return -ZD_EINVAL;
    c->tex0 = tex - 1;
    return 0;
}

/* ---- buffers ---- */

int zgl_create_buffer(struct zgl_ctx *c) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    for (i = 0; i < ZGL_MAX_BUFS; ++i) {
        if (!c->bufs[i].bound) {
            c->bufs[i].bound = 1;
            c->bufs[i].used = 0;
            return i + 1;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

static int g_cur_buf = -1;

int zgl_bind_buffer(struct zgl_ctx *c, int buf) {
    if (!c || buf < 1 || buf > ZGL_MAX_BUFS || !c->bufs[buf - 1].bound)
        return -ZD_EINVAL;
    g_cur_buf = buf - 1;
    return 0;
}

int zgl_buffer_data(struct zgl_ctx *c, const void *data, uint32_t bytes) {
    if (!c || !data || g_cur_buf < 0 || bytes > ZGL_BUF_BYTES)
        return -ZD_EINVAL;
    zd_memcpy(c->bufs[g_cur_buf].data, data, bytes);
    c->bufs[g_cur_buf].used = bytes;
    return 0;
}

int zgl_vertex_attrib_pointer(struct zgl_ctx *c, int loc, int size,
                              uint32_t stride_bytes, uint32_t offset_bytes) {
    if (!c || loc < 0 || loc >= ZWGSL_MAX_ATTRS || size < 1 || size > 4 ||
        g_cur_buf < 0)
        return -ZD_EINVAL;
    if (stride_bytes == 0)
        stride_bytes = (uint32_t)size * 4;
    if (offset_bytes >= ZGL_BUF_BYTES ||
        stride_bytes % 4 != 0 || offset_bytes % 4 != 0)
        return -ZD_EINVAL;
    c->attr_ptr[loc] = c->bufs[g_cur_buf].data + offset_bytes;
    c->attr_stride[loc] = stride_bytes / 4;
    c->attr_off[loc] = offset_bytes / 4;
    c->attr_size[loc] = (uint8_t)size;
    c->attr_live |= (uint8_t)(1u << loc);
    {
        struct zgl_vao *v = &c->vaos[c->cur_vao];
        v->attr_ptr[loc] = c->attr_ptr[loc];
        v->attr_stride[loc] = c->attr_stride[loc];
        v->attr_off[loc] = c->attr_off[loc];
        v->attr_size[loc] = c->attr_size[loc];
        v->attr_live = c->attr_live;
    }
    return 0;
}

/* ---- programs ---- */

int zgl_create_program(struct zgl_ctx *c) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    for (i = 0; i < ZGL_MAX_PROGS; ++i) {
        if (!c->progs[i].used) {
            c->progs[i].used = 1;
            zd_memset(c->progs[i].uniforms, 0, sizeof(c->progs[i].uniforms));
            return i + 1;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

int zgl_compile_program(struct zgl_ctx *c, int prog, const char *wgsl,
                        uint32_t len) {
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS || !wgsl)
        return -ZD_EINVAL;
    if (!c->progs[prog - 1].used)
        return -ZD_EINVAL;
    return zwgsl_compile(&c->ir, &c->progs[prog - 1].p, wgsl, len);
}

int zgl_use_program(struct zgl_ctx *c, int prog) {
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS || !c->progs[prog - 1].used)
        return -ZD_EINVAL;
    c->cur_prog = prog - 1;
    c->progs[prog - 1].cur = 1;
    return 0;
}

int zgl_get_attrib_location(struct zgl_ctx *c, int prog, const char *name) {
    struct zgl_prog *p;
    uint32_t i;
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS || !name)
        return -ZD_EINVAL;
    p = &c->progs[prog - 1];
    for (i = 0; i < p->p.attr_count; ++i) {
        if (zd_str_equal(p->p.attr_names[i], name))
            return (int)i;
    }
    return -ZD_ENOENT;
}

int zgl_get_uniform_location(struct zgl_ctx *c, int prog, const char *name) {
    struct zgl_prog *p;
    uint32_t i, k;
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS || !name)
        return -ZD_EINVAL;
    p = &c->progs[prog - 1];
    for (i = 0; i < p->p.uni_count; ++i) {
        struct zwgsl_uniform *u = &p->p.unis[i];
        if (!u->is_uni_block && u->is_struct)
            continue;
        if (u->is_uni_block) {
            uint32_t j;
            for (j = 0; j < u->field_count; ++j) {
                /* qualified name "u.field" */
                const char *dot = name;
                uint32_t plen = 0;
                while (name[plen] && name[plen] != '.')
                    plen++;
                if (zd_str_equal(name, u->name))
                    return (int)(u->offset / 4);
                dot = name + plen;
                if (*dot == '.') {
                    const char *field = dot + 1;
                    uint32_t m = 0;
                    while (field[m] && u->fields[j].name[m] == field[m])
                        m++;
                    if (!field[m] && !u->fields[j].name[m]) {
                        /* name prefix must match the instance */
                        uint32_t q = 0;
                        while (q < plen && name[q] == u->name[q])
                            q++;
                        if (q == plen)
                            return (int)((u->offset + u->fields[j].offset) / 4);
                    }
                }
            }
        } else if (zd_str_equal(name, u->name)) {
            return (int)(u->offset / 4);
        }
    }
    (void)k;
    return -ZD_ENOENT;
}

int zgl_uniform4f(struct zgl_ctx *c, int loc, float x, float y, float z,
                  float w) {
    if (!c || c->cur_prog < 0 || loc < 0 || loc + 4 > 256)
        return -ZD_EINVAL;
    c->progs[c->cur_prog].uniforms[loc + 0] = x;
    c->progs[c->cur_prog].uniforms[loc + 1] = y;
    c->progs[c->cur_prog].uniforms[loc + 2] = z;
    c->progs[c->cur_prog].uniforms[loc + 3] = w;
    return 0;
}

int zgl_uniform1f(struct zgl_ctx *c, int loc, float x) {
    if (!c || c->cur_prog < 0 || loc < 0 || loc + 1 > 256)
        return -ZD_EINVAL;
    c->progs[c->cur_prog].uniforms[loc] = x;
    return 0;
}

int zgl_uniform_matrix4fv(struct zgl_ctx *c, int loc, const float *m16) {
    int i;
    if (!c || c->cur_prog < 0 || loc < 0 || loc + 16 > 256 || !m16)
        return -ZD_EINVAL;
    for (i = 0; i < 16; ++i)
        c->progs[c->cur_prog].uniforms[loc + i] = m16[i];
    return 0;
}

int zgl_enable_depth(struct zgl_ctx *c, int on) {
    if (!c)
        return -ZD_EINVAL;
    c->depth_test = on ? 1 : 0;
    return 0;
}

int zgl_enable_cull(struct zgl_ctx *c, int on) {
    if (!c)
        return -ZD_EINVAL;
    c->cull = on ? 1 : 0;
    return 0;
}

/* ---- §4.1 state setters ---- */

void zgl_enable(struct zgl_ctx *c, int cap) {
    if (!c)
        return;
    switch (cap) {
    case ZGL_BLEND: c->blend = 1; break;
    case ZGL_DEPTH_TEST: c->depth_test = 1; break;
    case ZGL_CULL_FACE: c->cull = 1; break;
    case ZGL_SCISSOR_TEST: c->scissor_test = 1; break;
    case ZGL_STENCIL_TEST: c->stencil_test = 1; break;
    default: gl_err(c, -ZD_EINVAL); break;
    }
}

void zgl_disable(struct zgl_ctx *c, int cap) {
    if (!c)
        return;
    switch (cap) {
    case ZGL_BLEND: c->blend = 0; break;
    case ZGL_DEPTH_TEST: c->depth_test = 0; break;
    case ZGL_CULL_FACE: c->cull = 0; break;
    case ZGL_SCISSOR_TEST: c->scissor_test = 0; break;
    case ZGL_STENCIL_TEST: c->stencil_test = 0; break;
    default: gl_err(c, -ZD_EINVAL); break;
    }
}

static int blend_factor_ok(int f) {
    switch (f) {
    case ZGL_ZERO:
    case ZGL_ONE:
    case ZGL_SRC_COLOR:
    case ZGL_ONE_MINUS_SRC_COLOR:
    case ZGL_SRC_ALPHA:
    case ZGL_ONE_MINUS_SRC_ALPHA:
    case ZGL_DST_ALPHA:
    case ZGL_ONE_MINUS_DST_ALPHA:
    case ZGL_DST_COLOR:
    case ZGL_ONE_MINUS_DST_COLOR:
    case ZGL_SRC_ALPHA_SATURATE:
    case ZGL_CONSTANT_COLOR:
    case ZGL_ONE_MINUS_CONSTANT_COLOR:
    case ZGL_CONSTANT_ALPHA:
    case ZGL_ONE_MINUS_CONSTANT_ALPHA:
        return 1;
    default:
        return 0;
    }
}

void zgl_blend_func_separate(struct zgl_ctx *c, int src_rgb, int dst_rgb,
                             int src_a, int dst_a) {
    if (!c)
        return;
    if (!blend_factor_ok(src_rgb) || !blend_factor_ok(dst_rgb) ||
        !blend_factor_ok(src_a) || !blend_factor_ok(dst_a)) {
        gl_err(c, -ZD_EINVAL);
        return;
    }
    c->blend_src_rgb = src_rgb;
    c->blend_dst_rgb = dst_rgb;
    c->blend_src_a = src_a;
    c->blend_dst_a = dst_a;
}

void zgl_blend_func(struct zgl_ctx *c, int src, int dst) {
    zgl_blend_func_separate(c, src, dst, src, dst);
}

void zgl_blend_equation(struct zgl_ctx *c, int eq) {
    if (!c)
        return;
    if (eq != ZGL_FUNC_ADD && eq != ZGL_FUNC_SUBTRACT &&
        eq != ZGL_FUNC_REVERSE_SUBTRACT) {
        gl_err(c, -ZD_EINVAL);
        return;
    }
    c->blend_eq = eq;
}

void zgl_blend_color(struct zgl_ctx *c, float r, float g, float b, float a) {
    if (!c)
        return;
    c->blend_const[0] = r;
    c->blend_const[1] = g;
    c->blend_const[2] = b;
    c->blend_const[3] = a;
}

void zgl_depth_func(struct zgl_ctx *c, int func) {
    if (!c)
        return;
    if (func < ZGL_NEVER || func > ZGL_ALWAYS) {
        gl_err(c, -ZD_EINVAL);
        return;
    }
    c->depth_func = func;
}

void zgl_depth_mask(struct zgl_ctx *c, int on) {
    if (!c)
        return;
    c->depth_mask = on ? 1 : 0;
}

void zgl_cull_face(struct zgl_ctx *c, int mode) {
    if (!c)
        return;
    if (mode != ZGL_FRONT && mode != ZGL_BACK &&
        mode != ZGL_FRONT_AND_BACK) {
        gl_err(c, -ZD_EINVAL);
        return;
    }
    c->cull_face = mode;
}

void zgl_front_face(struct zgl_ctx *c, int mode) {
    if (!c)
        return;
    if (mode != ZGL_CW && mode != ZGL_CCW) {
        gl_err(c, -ZD_EINVAL);
        return;
    }
    c->front_face = mode;
}

void zgl_scissor(struct zgl_ctx *c, int x, int y, uint32_t w, uint32_t h) {
    if (!c)
        return;
    c->sc_x = x;
    c->sc_y = y;
    c->sc_w = w;
    c->sc_h = h;
}

void zgl_stencil_func(struct zgl_ctx *c, int func, int ref, uint32_t mask) {
    if (!c)
        return;
    if (func < ZGL_NEVER || func > ZGL_ALWAYS) {
        gl_err(c, -ZD_EINVAL);
        return;
    }
    c->stencil_func = func;
    c->stencil_ref = ref & 0xff;
    c->stencil_val_mask = (int)(mask & 0xff);
}

void zgl_stencil_op(struct zgl_ctx *c, int fail, int zfail, int zpass) {
    if (!c)
        return;
    c->stencil_fail = fail;
    c->stencil_zfail = zfail;
    c->stencil_zpass = zpass;
}

void zgl_stencil_mask(struct zgl_ctx *c, uint32_t mask) {
    if (!c)
        return;
    c->stencil_wmask = (int)(mask & 0xff);
}

void zgl_finish(struct zgl_ctx *c) {
    (void)c; /* software raster is synchronous */
}

void zgl_flush(struct zgl_ctx *c) {
    (void)c;
}

int zgl_get_parameter(struct zgl_ctx *c, int pname, float out[4]) {
    if (!c || !out)
        return -ZD_EINVAL;
    switch (pname) {
    case ZGL_VIEWPORT:
        out[0] = (float)c->vp_x;
        out[1] = (float)c->vp_y;
        out[2] = (float)c->w;
        out[3] = (float)c->h;
        return 0;
    case ZGL_SCISSOR_BOX:
        out[0] = (float)c->sc_x;
        out[1] = (float)c->sc_y;
        out[2] = (float)c->sc_w;
        out[3] = (float)c->sc_h;
        return 0;
    case ZGL_COLOR_CLEAR_VALUE:
        out[0] = c->clear_rgba[0];
        out[1] = c->clear_rgba[1];
        out[2] = c->clear_rgba[2];
        out[3] = c->clear_rgba[3];
        return 0;
    case ZGL_DEPTH_CLEAR_VALUE:
        out[0] = (float)((uint32_t)c->depth_clear) / 65535.0f;
        out[1] = 0;
        out[2] = 0;
        out[3] = 0;
        return 0;
    case ZGL_BLEND:
    case ZGL_DEPTH_TEST:
    case ZGL_CULL_FACE:
    case ZGL_SCISSOR_TEST:
    case ZGL_STENCIL_TEST:
        out[0] = (pname == ZGL_BLEND) ? (float)c->blend :
                 (pname == ZGL_DEPTH_TEST) ? (float)c->depth_test :
                 (pname == ZGL_CULL_FACE) ? (float)c->cull :
                 (pname == ZGL_SCISSOR_TEST) ? (float)c->scissor_test :
                 (float)c->stencil_test;
        out[1] = out[2] = out[3] = 0;
        return 0;
    default:
        return -ZD_EINVAL;
    }
}

/* ---- rasterizer ---- */

struct tri_v {
    float sx, sy, z, invw;   /* window coords + 1/w */
    float vary[ZWGSL_MAX_VARYS][4];
};

static float edge(float ax, float ay, float bx, float by, float px, float py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static int gl_err(struct zgl_ctx *c, int code) {
    if (c && c->err == 0)
        c->err = code;
    return code;
}

static int shade_tri(struct zgl_ctx *c, struct zgl_prog *gp,
                     struct zwgsl_vctx *vc, uint32_t i0, uint32_t i1,
                     uint32_t i2);

static int edge_topleft(float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    return (dy < 0) || (dy == 0 && dx > 0);
}

/* ---- fixed-function helpers (§4.1) ---- */

static int depth_cmp(int func, uint16_t a, uint16_t b) {
    switch (func) {
    case ZGL_NEVER: return 0;
    case ZGL_LESS: return a < b;
    case ZGL_EQUAL: return a == b;
    case ZGL_LEQUAL: return a <= b;
    case ZGL_GREATER: return a > b;
    case ZGL_NOTEQUAL: return a != b;
    case ZGL_GEQUAL: return a >= b;
    default: return 1; /* ZGL_ALWAYS */
    }
}

static int stencil_cmp(int func, int ref, int val, int mask) {
    int r = ref & mask, v = val & mask;
    switch (func) {
    case ZGL_NEVER: return 0;
    case ZGL_LESS: return r < v;
    case ZGL_EQUAL: return r == v;
    case ZGL_LEQUAL: return r <= v;
    case ZGL_GREATER: return r > v;
    case ZGL_NOTEQUAL: return r != v;
    case ZGL_GEQUAL: return r >= v;
    default: return 1; /* ZGL_ALWAYS */
    }
}

static int stencil_apply(int op, int cur, int ref, int wmask) {
    int v;
    switch (op) {
    case ZGL_KEEP: return cur;
    case ZGL_ZERO: v = 0; break;
    case ZGL_REPLACE: v = ref & 0xff; break;
    case ZGL_INCR: v = cur + 1; if (v > 255) v = 255; break;
    case ZGL_DECR: v = cur - 1; if (v < 0) v = 0; break;
    case ZGL_INVERT: v = (~cur) & 0xff; break;
    case ZGL_INCR_WRAP: v = (cur + 1) & 0xff; break;
    case ZGL_DECR_WRAP: v = (cur - 1) & 0xff; break;
    default: return cur;
    }
    return (cur & ~wmask) | (v & wmask);
}

static float factor_val(int f, int ch, float sa, float da,
                        const float *kc) {
    float sc = sa, dc = da;
    (void)sc;
    (void)dc;
    switch (f) {
    case ZGL_ZERO: return 0.0f;
    case ZGL_ONE: return 1.0f;
    case ZGL_SRC_ALPHA: return sa;
    case ZGL_ONE_MINUS_SRC_ALPHA: return 1.0f - sa;
    case ZGL_DST_ALPHA: return da;
    case ZGL_ONE_MINUS_DST_ALPHA: return 1.0f - da;
    case ZGL_SRC_ALPHA_SATURATE:
        return ch < 3 ? (sa < 1.0f - da ? sa : 1.0f - da) : 1.0f;
    case ZGL_CONSTANT_COLOR:
    case ZGL_CONSTANT_ALPHA:
        return kc[ch < 3 ? ch : 3];
    case ZGL_ONE_MINUS_CONSTANT_COLOR:
    case ZGL_ONE_MINUS_CONSTANT_ALPHA:
        return 1.0f - kc[ch < 3 ? ch : 3];
    default:
        return 1.0f; /* SRC/DST _COLOR variants resolved by caller */
    }
}

/* blend + write one fragment into the target */
static void blend_write(struct zgl_ctx *c, uint8_t *out, const float fr[4]) {
    uint8_t src[4];
    int i;
    for (i = 0; i < 4; ++i)
        src[i] = (uint8_t)(clampf(fr[i], 0, 1) * 255.0f + 0.5f);
    if (!c->blend) {
        out[0] = src[0];
        out[1] = src[1];
        out[2] = src[2];
        out[3] = src[3];
        return;
    }
    {
        float sa = (float)src[3] / 255.0f;
        float da = (float)out[3] / 255.0f;
        for (i = 0; i < 4; ++i) {
            float sv = (float)src[i] / 255.0f;
            float dv = (float)out[i] / 255.0f;
            float sf, df, r;
            int sfac = (i == 3) ? c->blend_src_a : c->blend_src_rgb;
            int dfac = (i == 3) ? c->blend_dst_a : c->blend_dst_rgb;
            if (sfac == ZGL_SRC_COLOR)
                sf = sv;
            else if (sfac == ZGL_ONE_MINUS_SRC_COLOR)
                sf = 1.0f - sv;
            else if (sfac == ZGL_DST_COLOR)
                sf = dv;
            else if (sfac == ZGL_ONE_MINUS_DST_COLOR)
                sf = 1.0f - dv;
            else
                sf = factor_val(sfac, i, sa, da, c->blend_const);
            if (dfac == ZGL_SRC_COLOR)
                df = sv;
            else if (dfac == ZGL_ONE_MINUS_SRC_COLOR)
                df = 1.0f - sv;
            else if (dfac == ZGL_DST_COLOR)
                df = dv;
            else if (dfac == ZGL_ONE_MINUS_DST_COLOR)
                df = 1.0f - dv;
            else
                df = factor_val(dfac, i, sa, da, c->blend_const);
            switch (c->blend_eq) {
            case ZGL_FUNC_SUBTRACT: r = sv * sf - dv * df; break;
            case ZGL_FUNC_REVERSE_SUBTRACT: r = dv * df - sv * sf; break;
            default: r = sv * sf + dv * df; break;
            }
            out[i] = (uint8_t)(clampf(r, 0, 1) * 255.0f + 0.5f);
        }
    }
}

/* stencil/depth/blend commit for one covered pixel (shared by triangle,
 * point and line raster paths). */
static void commit_pixel(struct zgl_ctx *c, uint32_t idx, float z,
                         const float frag[4]) {
    uint16_t dz = (uint16_t)(clampf(z, 0, 1) * 65535.0f);
    int spass = 1;
    int dpass = 1;
    if (!c->stencil_test && !c->depth_test && !c->blend) {
        /* common case: no fixed-function state -> direct write */
        uint8_t *out = &c->fb_color[idx * 4];
        out[0] = (uint8_t)(clampf(frag[0], 0, 1) * 255.0f + 0.5f);
        out[1] = (uint8_t)(clampf(frag[1], 0, 1) * 255.0f + 0.5f);
        out[2] = (uint8_t)(clampf(frag[2], 0, 1) * 255.0f + 0.5f);
        out[3] = (uint8_t)(clampf(frag[3], 0, 1) * 255.0f + 0.5f);
        return;
    }
    if (c->stencil_test && c->fb_sten) {
        spass = stencil_cmp(c->stencil_func, c->stencil_ref,
                            c->fb_sten[idx], c->stencil_val_mask);
        if (!spass) {
            c->fb_sten[idx] = (uint8_t)stencil_apply(
                c->stencil_fail, c->fb_sten[idx], c->stencil_ref,
                c->stencil_wmask);
            return;
        }
    }
    if (c->depth_test && c->fb_depth)
        dpass = depth_cmp(c->depth_func, dz, c->fb_depth[idx]);
    if (spass && c->stencil_test && c->fb_sten) {
        c->fb_sten[idx] = (uint8_t)stencil_apply(
            dpass ? c->stencil_zpass : c->stencil_zfail, c->fb_sten[idx],
            c->stencil_ref, c->stencil_wmask);
    }
    if (!dpass)
        return;
    if (c->fb_depth && c->depth_mask)
        c->fb_depth[idx] = dz;
    blend_write(c, &c->fb_color[idx * 4], frag);
}

/* Rasterize one screen-space triangle (top-left fill rule, perspective-
 * correct varyings, depth/stencil/blend per §4.1).  `tv` holds the three
 * shaded vertices. */
static int zgl_raster_triangle(struct zgl_ctx *c, struct zgl_prog *gp,
                               struct zwgsl_vctx *vc, const struct tri_v tv[3])
{
    float area, minx, miny, maxx, maxy;
    int px, py;
    int tl0, tl1, tl2;
    area = edge(tv[0].sx, tv[0].sy, tv[1].sx, tv[1].sy, tv[2].sx, tv[2].sy);
    if (area == 0)
        return 0;
    {
    float sgn = area < 0 ? -1.0f : 1.0f;
    if (c->cull) {
        int front = area > 0;
        if (c->front_face == ZGL_CW)
            front = !front;
        if (c->cull_face == ZGL_FRONT_AND_BACK)
            return 0;
        if (c->cull_face == ZGL_FRONT && front)
            return 0;
        if (c->cull_face == ZGL_BACK && !front)
            return 0;
    }
    area = sgn * area; /* positive */
    tl0 = edge_topleft(tv[1].sx, tv[1].sy, tv[2].sx, tv[2].sy);
    tl1 = edge_topleft(tv[2].sx, tv[2].sy, tv[0].sx, tv[0].sy);
    tl2 = edge_topleft(tv[0].sx, tv[0].sy, tv[1].sx, tv[1].sy);
    minx = tv[0].sx < tv[1].sx ? tv[0].sx : tv[1].sx;
    minx = minx < tv[2].sx ? minx : tv[2].sx;
    maxx = tv[0].sx > tv[1].sx ? tv[0].sx : tv[1].sx;
    maxx = maxx > tv[2].sx ? maxx : tv[2].sx;
    miny = tv[0].sy < tv[1].sy ? tv[0].sy : tv[1].sy;
    miny = miny < tv[2].sy ? miny : tv[2].sy;
    maxy = tv[0].sy > tv[1].sy ? tv[0].sy : tv[1].sy;
    maxy = maxy > tv[2].sy ? maxy : tv[2].sy;
    {
        int x0 = (int)minx, y0 = (int)miny;
        int x1 = (int)maxx + 1, y1 = (int)maxy + 1;
        if (x0 < c->vp_x)
            x0 = c->vp_x;
        if (y0 < c->vp_y)
            y0 = c->vp_y;
        if (x1 > c->vp_x + (int)c->w)
            x1 = c->vp_x + (int)c->w;
        if (y1 > c->vp_y + (int)c->h)
            y1 = c->vp_y + (int)c->h;
        if (x1 > (int)c->fb_w)
            x1 = (int)c->fb_w;
        if (y1 > (int)c->fb_h)
            y1 = (int)c->fb_h;
        if (c->scissor_test) {
            if (x0 < c->sc_x)
                x0 = c->sc_x;
            if (y0 < c->sc_y)
                y0 = c->sc_y;
            if (x1 > c->sc_x + (int)c->sc_w)
                x1 = c->sc_x + (int)c->sc_w;
            if (y1 > c->sc_y + (int)c->sc_h)
                y1 = c->sc_y + (int)c->sc_h;
        }
        if (!c->fb_color)
            return -ZD_ESTATE;
        /* uniforms + texture unit are per-draw state set up by
         * zgl_draw_arrays; per-pixel work below touches only regs +
         * varyings + outputs */
        float inv_area = area != 0 ? 1.0f / area : 0;
        float inv_iw = 0;
        for (py = y0; py < y1; ++py) {
            for (px = x0; px < x1; ++px) {
                float cx = (float)px + 0.5f, cy = (float)py + 0.5f;
                float w0, w1, w2, lam0, lam1, lam2, z, iw;
                uint32_t idx;
                w0 = sgn * edge(tv[1].sx, tv[1].sy, tv[2].sx, tv[2].sy, cx, cy);
                w1 = sgn * edge(tv[2].sx, tv[2].sy, tv[0].sx, tv[0].sy, cx, cy);
                w2 = sgn * edge(tv[0].sx, tv[0].sy, tv[1].sx, tv[1].sy, cx, cy);
                /* top-left fill rule: inside iff all >= 0, with exact
                 * zero accepted only on top-left edges */
                if (!(w0 > 0 || (w0 == 0 && tl0)))
                    continue;
                if (!(w1 > 0 || (w1 == 0 && tl1)))
                    continue;
                if (!(w2 > 0 || (w2 == 0 && tl2)))
                    continue;
                lam0 = w0 * inv_area;
                lam1 = w1 * inv_area;
                lam2 = w2 * inv_area;
                /* perspective-correct */
                iw = lam0 * tv[0].invw + lam1 * tv[1].invw +
                     lam2 * tv[2].invw;
                if (iw == 0)
                    continue;
                inv_iw = 1.0f / iw;
                z = (lam0 * tv[0].z * tv[0].invw +
                     lam1 * tv[1].z * tv[1].invw +
                     lam2 * tv[2].z * tv[2].invw) * inv_iw;
                idx = (uint32_t)py * c->fb_w + (uint32_t)px;
                if (gp->fs_const) {
                    if (!gp->fs_cdiscard)
                        commit_pixel(c, idx, z, gp->fs_cfrag);
                    continue;
                }
                {
                    float lam[3];
                    uint32_t vi2;
                    lam[0] = lam0 * tv[0].invw * inv_iw;
                    lam[1] = lam1 * tv[1].invw * inv_iw;
                    lam[2] = lam2 * tv[2].invw * inv_iw;
                    {
                        uint32_t rn2 = gp->p.reg_n;
                        if (rn2 == 0 || rn2 > ZWGSL_REGS)
                            rn2 = ZWGSL_REGS;
                        zd_memset(vc->regs, 0, rn2 * sizeof(vc->regs[0]));
                    }
                    vc->frag[0] = 0.0f;
                    vc->frag[1] = 0.0f;
                    vc->frag[2] = 0.0f;
                    vc->frag[3] = 0.0f;
                    vc->discard = 0;
                    for (vi2 = 0; vi2 < gp->p.vary_count; ++vi2) {
                        int k;
                        for (k = 0; k < 4; ++k) {
                            vc->varyings[vi2][k] =
                                lam[0] * tv[0].vary[vi2][k] +
                                lam[1] * tv[1].vary[vi2][k] +
                                lam[2] * tv[2].vary[vi2][k];
                        }
                    }
                    if (zwgsl_run_sse2n(&c->ir, gp->p.fs_start,
                                        gp->p.fs_len, vc,
                                        gp->p.reg_n) != 0)
                        return -ZD_EINVAL;
                    if (vc->discard)
                        continue;
                    commit_pixel(c, idx, z, vc->frag);
                }
            }
        }
        }
    }
    return 0;
}

int zgl_draw_arrays(struct zgl_ctx *c, uint32_t first, uint32_t count) {
    struct zgl_prog *gp;
    struct zwgsl_vctx vc;
    uint32_t t, i;
    if (!c || c->cur_prog < 0 || count < 3)
        return gl_err(c, -ZD_EINVAL);
    gp = &c->progs[c->cur_prog];
    if (!gp->p.vs_len || !gp->p.fs_len)
        return gl_err(c, -ZD_ESTATE);
    if (count % 3 != 0)
        return gl_err(c, -ZD_EINVAL);
    /* every attribute the program reads must be bound */
    for (i = 0; i < gp->p.attr_count; ++i) {
        if (!(c->attr_live & (1u << i)) || !c->attr_ptr[i])
            return gl_err(c, -ZD_ESTATE);
        if (c->attr_size[i] != gp->p.attr_size[i])
            return gl_err(c, -ZD_EINVAL);
    }
    /* per-draw constant interpreter state (uniforms + texture unit) */
    zd_memset(&vc, 0, sizeof(vc));
    zd_memcpy(vc.uniforms, gp->uniforms, sizeof(gp->uniforms));
    if (c->tex0 >= 0) {
        vc.tex = g_texmem + c->tex[c->tex0].off;
        vc.tex_w = c->tex[c->tex0].w;
        vc.tex_h = c->tex[c->tex0].h;
    }
    if (gp->fs_const) {
        if (zwgsl_run_sse2n(&c->ir, gp->p.fs_start, gp->p.fs_len, &vc,
                            gp->p.reg_n) != 0)
            return gl_err(c, -ZD_EINVAL);
        zd_memcpy(gp->fs_cfrag, vc.frag, sizeof(gp->fs_cfrag));
        gp->fs_cdiscard = (uint8_t)(vc.discard ? 1 : 0);
    }
    for (t = 0; t + 2 < count; t += 3) {
        int r = shade_tri(c, gp, &vc, first + t, first + t + 1, first + t + 2);
        if (r != 0)
            return gl_err(c, r);
    }
    return 0;
}

/* shade + rasterize one triangle whose vertex indices are i0,i1,i2 */
static int shade_tri(struct zgl_ctx *c, struct zgl_prog *gp,
                     struct zwgsl_vctx *vc, uint32_t i0, uint32_t i1,
                     uint32_t i2) {
    struct tri_v tv[3];
    uint32_t idx[3];
    uint32_t v, i;
    idx[0] = i0;
    idx[1] = i1;
    idx[2] = i2;
    for (v = 0; v < 3; ++v) {
        uint32_t vi = idx[v];
        float pos[4];
        uint32_t rn = gp->p.reg_n;
        if (rn == 0 || rn > ZWGSL_REGS)
            rn = ZWGSL_REGS;
        zd_memset(vc->regs, 0, rn * sizeof(vc->regs[0]));
        vc->pos[0] = 0.0f;
        vc->pos[1] = 0.0f;
        vc->pos[2] = 0.0f;
        vc->pos[3] = 0.0f;
        for (i = 0; i < gp->p.attr_count; ++i) {
            vc->attrs[i] = (const float *)(c->attr_ptr[i] +
                vi * c->attr_stride[i] * 4);
        }
        if (zwgsl_run_sse2n(&c->ir, gp->p.vs_start, gp->p.vs_len, vc,
                                    gp->p.reg_n) != 0)
            return -ZD_EINVAL;
        pos[0] = vc->pos[0];
        pos[1] = vc->pos[1];
        pos[2] = vc->pos[2];
        pos[3] = vc->pos[3];
        if (pos[3] == 0)
            return -ZD_EINVAL;
        tv[v].invw = 1.0f / pos[3];
        {
            float ndcx = pos[0] * tv[v].invw;
            float ndcy = pos[1] * tv[v].invw;
            float ndcz = pos[2] * tv[v].invw;
            tv[v].sx = (float)c->vp_x + (ndcx * 0.5f + 0.5f) * (float)c->w;
            tv[v].sy = (float)c->vp_y + (0.5f - ndcy * 0.5f) * (float)c->h;
            tv[v].z = ndcz * 0.5f + 0.5f;
        }
        for (i = 0; i < gp->p.vary_count; ++i) {
            int k;
            for (k = 0; k < 4; ++k) {
                tv[v].vary[i][k] = vc->varyings[i][k];
                vc->varyings[i][k] = 0.0f;
            }
        }
    }
    return zgl_raster_triangle(c, gp, vc, tv);
}

int zgl_bind_index_buffer(struct zgl_ctx *c, int buf) {
    if (!c)
        return -ZD_EINVAL;
    if (buf < 1 || buf > ZGL_MAX_BUFS || !c->bufs[buf - 1].bound)
        return gl_err(c, -ZD_EINVAL);
    c->idx_buf = buf - 1;
    c->vaos[c->cur_vao].idx_buf = c->idx_buf;
    return 0;
}

int zgl_draw_elements(struct zgl_ctx *c, uint32_t count, uint32_t type,
                      uint32_t offset) {
    struct zgl_prog *gp;
    struct zwgsl_vctx vc;
    struct zgl_buf *ib;
    uint32_t t, i, isz, icount;
    if (!c || c->cur_prog < 0 || count < 3)
        return gl_err(c, -ZD_EINVAL);
    if (count % 3 != 0)
        return gl_err(c, -ZD_EINVAL);
    if (type != ZGL_UNSIGNED_SHORT && type != ZGL_UNSIGNED_INT)
        return gl_err(c, -ZD_EINVAL);
    isz = (type == ZGL_UNSIGNED_SHORT) ? 2 : 4;
    if (c->idx_buf < 0 || !c->bufs[c->idx_buf].bound)
        return gl_err(c, -ZD_ESTATE);
    ib = &c->bufs[c->idx_buf];
    if (offset > ib->used || (uint64_t)count * isz + offset > ib->used)
        return gl_err(c, -ZD_EINVAL);
    icount = ib->used / isz;
    gp = &c->progs[c->cur_prog];
    if (!gp->p.vs_len || !gp->p.fs_len)
        return gl_err(c, -ZD_ESTATE);
    for (i = 0; i < gp->p.attr_count; ++i) {
        if (!(c->attr_live & (1u << i)) || !c->attr_ptr[i])
            return gl_err(c, -ZD_ESTATE);
        if (c->attr_size[i] != gp->p.attr_size[i])
            return gl_err(c, -ZD_EINVAL);
    }
    zd_memset(&vc, 0, sizeof(vc));
    zd_memcpy(vc.uniforms, gp->uniforms, sizeof(gp->uniforms));
    if (c->tex0 >= 0) {
        vc.tex = g_texmem + c->tex[c->tex0].off;
        vc.tex_w = c->tex[c->tex0].w;
        vc.tex_h = c->tex[c->tex0].h;
    }
    if (gp->fs_const) {
        if (zwgsl_run_sse2n(&c->ir, gp->p.fs_start, gp->p.fs_len, &vc,
                            gp->p.reg_n) != 0)
            return gl_err(c, -ZD_EINVAL);
        zd_memcpy(gp->fs_cfrag, vc.frag, sizeof(gp->fs_cfrag));
        gp->fs_cdiscard = (uint8_t)(vc.discard ? 1 : 0);
    }
    for (t = 0; t + 2 < count; t += 3) {
        uint32_t tri[3];
        int r;
        for (i = 0; i < 3; ++i) {
            uint32_t k = offset / isz + t + i;
            if (k >= icount)
                return gl_err(c, -ZD_EINVAL);
            if (isz == 2)
                tri[i] = (uint32_t)ib->data[k * 2] |
                         ((uint32_t)ib->data[k * 2 + 1] << 8);
            else
                tri[i] = (uint32_t)ib->data[k * 4] |
                         ((uint32_t)ib->data[k * 4 + 1] << 8) |
                         ((uint32_t)ib->data[k * 4 + 2] << 16) |
                         ((uint32_t)ib->data[k * 4 + 3] << 24);
        }
        r = shade_tri(c, gp, &vc, tri[0], tri[1], tri[2]);
        if (r != 0)
            return gl_err(c, r);
    }
    return 0;
}

int zgl_get_tex_image(struct zgl_ctx *c, int tex, uint8_t *out, uint32_t cap) {
    struct zgl_tex *t;
    uint32_t bytes;
    if (!c || !out || tex < 1 || tex > ZGL_MAX_TEXTURES)
        return gl_err(c, -ZD_EINVAL);
    t = &c->tex[tex - 1];
    if (!t->used || t->w == 0 || t->h == 0)
        return gl_err(c, -ZD_ESTATE);
    bytes = t->w * t->h * 4;
    if (cap < bytes)
        return gl_err(c, -ZD_EOVERFLOW);
    zd_memcpy(out, g_texmem + t->off, bytes);
    return 0;
}

int zgl_get_error(struct zgl_ctx *c) {
    int e;
    if (!c)
        return -ZD_EINVAL;
    e = c->err;
    c->err = 0;
    return e;
}

int zgl_tex_sub_image2d(struct zgl_ctx *c, int tex, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h, const uint8_t *rgba) {
    struct zgl_tex *t;
    uint32_t row;
    if (!c || !rgba || tex < 0 || tex >= ZGL_MAX_TEXTURES)
        return gl_err(c, -ZD_EINVAL);
    t = &c->tex[tex];
    if (!t->used)
        return gl_err(c, -ZD_EINVAL);
    if (x + w > t->w || y + h > t->h || w == 0 || h == 0)
        return gl_err(c, -ZD_EINVAL);
    for (row = 0; row < h; ++row) {
        zd_memcpy(g_texmem + t->off + ((y + row) * t->w + x) * 4,
                  rgba + row * w * 4, w * 4);
    }
    return 0;
}

int zgl_read_pixels(struct zgl_ctx *c, int x, int y, uint32_t w, uint32_t h,
                    uint8_t *out) {
    uint32_t row;
    if (!c || !out || !c->fb_color || x < 0 || y < 0 || w == 0 || h == 0 ||
        (uint32_t)x + w > c->fb_w || (uint32_t)y + h > c->fb_h)
        return -ZD_EINVAL;
    for (row = 0; row < h; ++row) {
        /* GL reads bottom-up: row y is the bottom */
        uint32_t src_row = (uint32_t)y + (h - 1 - row);
        zd_memcpy(out + row * w * 4,
                  &c->fb_color[(src_row * c->fb_w + (uint32_t)x) * 4],
                  w * 4);
    }
    return 0;
}

/* ---- §4.1 VAOs ---- */

int zgl_create_vertex_array(struct zgl_ctx *c) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    for (i = 1; i < ZGL_MAX_VAOS; ++i) {
        if (!c->vaos[i].used) {
            int k;
            struct zgl_vao *v = &c->vaos[i];
            v->used = 1;
            v->attr_live = 0;
            v->idx_buf = -1;
            for (k = 0; k < ZWGSL_MAX_ATTRS; ++k) {
                v->attr_ptr[k] = 0;
                v->attr_stride[k] = 0;
                v->attr_off[k] = 0;
                v->attr_size[k] = 0;
            }
            return i;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

int zgl_bind_vertex_array(struct zgl_ctx *c, int vao) {
    int k;
    if (!c || vao < 0 || vao >= ZGL_MAX_VAOS || !c->vaos[vao].used)
        return -ZD_EINVAL;
    c->cur_vao = vao;
    for (k = 0; k < ZWGSL_MAX_ATTRS; ++k) {
        c->attr_ptr[k] = c->vaos[vao].attr_ptr[k];
        c->attr_stride[k] = c->vaos[vao].attr_stride[k];
        c->attr_off[k] = c->vaos[vao].attr_off[k];
        c->attr_size[k] = c->vaos[vao].attr_size[k];
    }
    c->attr_live = c->vaos[vao].attr_live;
    c->idx_buf = c->vaos[vao].idx_buf;
    return 0;
}

int zgl_enable_vertex_array_attrib(struct zgl_ctx *c, int loc) {
    if (!c || loc < 0 || loc >= ZWGSL_MAX_ATTRS)
        return -ZD_EINVAL;
    c->attr_live |= (uint8_t)(1u << loc);
    c->vaos[c->cur_vao].attr_live = c->attr_live;
    return 0;
}

int zgl_disable_vertex_array_attrib(struct zgl_ctx *c, int loc) {
    if (!c || loc < 0 || loc >= ZWGSL_MAX_ATTRS)
        return -ZD_EINVAL;
    c->attr_live &= (uint8_t)~(1u << loc);
    c->vaos[c->cur_vao].attr_live = c->attr_live;
    return 0;
}

/* ---- §4.1 bufferSubData ---- */

int zgl_buffer_sub_data(struct zgl_ctx *c, uint32_t offset,
                        const void *data, uint32_t bytes) {
    if (!c || !data || g_cur_buf < 0)
        return -ZD_EINVAL;
    if (bytes == 0)
        return 0;
    if (offset > ZGL_BUF_BYTES || bytes > ZGL_BUF_BYTES - offset)
        return gl_err(c, -ZD_EOVERFLOW);
    zd_memcpy(c->bufs[g_cur_buf].data + offset, data, bytes);
    if (offset + bytes > c->bufs[g_cur_buf].used)
        c->bufs[g_cur_buf].used = offset + bytes;
    return 0;
}

/* ---- §4.1 shader objects ---- */

int zgl_create_shader(struct zgl_ctx *c, int type) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    if (type != ZGL_VERTEX_SHADER && type != ZGL_FRAGMENT_SHADER)
        return -ZD_EINVAL;
    for (i = 0; i < ZGL_MAX_SHADERS; ++i) {
        if (!c->shaders[i].used) {
            c->shaders[i].used = 1;
            c->shaders[i].type = (type == ZGL_VERTEX_SHADER) ? 0 : 1;
            c->shaders[i].compiled = 0;
            c->shaders[i].src_len = 0;
            c->shaders[i].src[0] = 0;
            return i + 1;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

int zgl_shader_source(struct zgl_ctx *c, int shader, const char *src,
                      uint32_t len) {
    struct zgl_shader *sh;
    uint32_t i;
    if (!c || shader < 1 || shader > ZGL_MAX_SHADERS || !src)
        return -ZD_EINVAL;
    sh = &c->shaders[shader - 1];
    if (!sh->used)
        return -ZD_EINVAL;
    if (len >= ZGL_SHADER_SRC)
        return gl_err(c, -ZD_EOVERFLOW);
    for (i = 0; i < len; ++i)
        sh->src[i] = src[i];
    sh->src[len] = 0;
    sh->src_len = len;
    sh->compiled = 0;
    return 0;
}

int zgl_compile_shader(struct zgl_ctx *c, int shader) {
    struct zgl_shader *sh;
    if (!c || shader < 1 || shader > ZGL_MAX_SHADERS)
        return -ZD_EINVAL;
    sh = &c->shaders[shader - 1];
    if (!sh->used || sh->src_len == 0)
        return -ZD_ESTATE;
    {
        /* WGSL: validation compile into a scratch IR window.  GLSL:
         * syntax is validated at link time by zglsl_compile2 (needs both
         * stages), so compile just checks for an entry point here. */
        static struct zwgsl_ir scratch;
        struct zwgsl_prog tmp;
        int r;
        uint32_t i;
        int is_glsl = 0;
        for (i = 0; i + 7 < sh->src_len; ++i) {
            if (sh->src[i] == 'v' && sh->src[i + 1] == 'o' &&
                sh->src[i + 2] == 'i' && sh->src[i + 3] == 'd' &&
                sh->src[i + 4] == ' ' && sh->src[i + 5] == 'm') {
                is_glsl = 1;
                break;
            }
        }
        if (is_glsl) {
            sh->compiled = 1;
            return 0;
        }
        zwgsl_ir_reset(&scratch);
        zd_memset(&tmp, 0, sizeof(tmp));
        r = zwgsl_compile(&scratch, &tmp, sh->src, sh->src_len);
        sh->compiled = (r == 0) ? 1 : 0;
        return r;
    }
}

int zgl_attach_shader(struct zgl_ctx *c, int prog, int shader) {
    struct zgl_prog *gp;
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS ||
        shader < 1 || shader > ZGL_MAX_SHADERS)
        return -ZD_EINVAL;
    gp = &c->progs[prog - 1];
    if (!gp->used || !c->shaders[shader - 1].used)
        return -ZD_EINVAL;
    if (c->shaders[shader - 1].type == 0) { /* vertex */
        if (gp->shaders[0])
            return -ZD_ESTATE;
        gp->shaders[0] = shader;
    } else {
        if (gp->shaders[1])
            return -ZD_ESTATE;
        gp->shaders[1] = shader;
    }
    gp->linked = 0;
    return 0;
}

int zgl_detach_shader(struct zgl_ctx *c, int prog, int shader) {
    struct zgl_prog *gp;
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS)
        return -ZD_EINVAL;
    gp = &c->progs[prog - 1];
    if (!gp->used)
        return -ZD_EINVAL;
    if (gp->shaders[0] == shader)
        gp->shaders[0] = 0;
    if (gp->shaders[1] == shader)
        gp->shaders[1] = 0;
    return 0;
}

int zgl_link_program(struct zgl_ctx *c, int prog) {
    struct zgl_prog *gp;
    const struct zgl_shader *vs, *fs;
    int r;
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS)
        return -ZD_EINVAL;
    gp = &c->progs[prog - 1];
    if (!gp->used)
        return -ZD_EINVAL;
    if (!gp->shaders[0] || !gp->shaders[1])
        return -ZD_ESTATE;
    vs = &c->shaders[gp->shaders[0] - 1];
    fs = &c->shaders[gp->shaders[1] - 1];
    if (vs->type != 0 || fs->type != 1)
        return -ZD_ESTATE;
    {
        uint32_t i;
        int glsl = 0;
        for (i = 0; i + 6 < vs->src_len; ++i) {
            if (vs->src[i] == 'v' && vs->src[i + 1] == 'o' &&
                vs->src[i + 2] == 'i' && vs->src[i + 3] == 'd' &&
                vs->src[i + 4] == ' ' && vs->src[i + 5] == 'm') {
                glsl = 1;
                break;
            }
        }
        if (glsl) {
            extern int zglsl_compile2(struct zwgsl_ir *ir,
                                      struct zwgsl_prog *prog,
                                      const char *vs_src, uint32_t vs_len,
                                      const char *fs_src, uint32_t fs_len);
            r = zglsl_compile2(&c->ir, &gp->p, vs->src, vs->src_len,
                               fs->src, fs->src_len);
            gp->lang = 1;
        } else {
            static char joined[ZGL_SHADER_SRC * 2];
            uint32_t n = 0, k;
            for (k = 0; k < vs->src_len && n + 1 < sizeof(joined); ++k)
                joined[n++] = vs->src[k];
            if (n + 1 < sizeof(joined))
                joined[n++] = '\n';
            for (k = 0; k < fs->src_len && n + 1 < sizeof(joined); ++k)
                joined[n++] = fs->src[k];
            r = zwgsl_compile(&c->ir, &gp->p, joined, n);
            gp->lang = 0;
        }
        if (r == 0) {
            uint32_t k;
            gp->linked = 1;
            gp->fs_const = 1;
            for (k = gp->p.fs_start;
                 k < gp->p.fs_start + gp->p.fs_len && k < c->ir.used; ++k) {
                uint8_t op = c->ir.ops[k].op;
                if (op == ZWGSL_OP_LOAD_VARY || op == ZWGSL_OP_LOAD_ATTR) {
                    gp->fs_const = 0;
                    break;
                }
            }
        }
        return r;
    }
}

int zgl_get_shader_parameter(struct zgl_ctx *c, int shader, int pname,
                             int *out) {
    const struct zgl_shader *sh;
    if (!c || shader < 1 || shader > ZGL_MAX_SHADERS || !out)
        return -ZD_EINVAL;
    sh = &c->shaders[shader - 1];
    if (!sh->used)
        return -ZD_EINVAL;
    if (pname == ZGL_COMPILE_STATUS) {
        *out = sh->compiled;
        return 0;
    }
    return -ZD_EINVAL;
}

int zgl_get_program_parameter(struct zgl_ctx *c, int prog, int pname,
                              int *out) {
    const struct zgl_prog *gp;
    if (!c || prog < 1 || prog > ZGL_MAX_PROGS || !out)
        return -ZD_EINVAL;
    gp = &c->progs[prog - 1];
    if (!gp->used)
        return -ZD_EINVAL;
    switch (pname) {
    case ZGL_LINK_STATUS:
        *out = gp->linked;
        return 0;
    case ZGL_ATTACHED_SHADERS:
        *out = (gp->shaders[0] != 0) + (gp->shaders[1] != 0);
        return 0;
    case ZGL_ACTIVE_UNIFORMS:
        *out = (int)gp->p.uni_count;
        return 0;
    default:
        return -ZD_EINVAL;
    }
}

/* ---- §4.1 extra uniforms ---- */

int zgl_uniform1i(struct zgl_ctx *c, int loc, int x) {
    return zgl_uniform1f(c, loc, (float)x);
}

int zgl_uniform2f(struct zgl_ctx *c, int loc, float x, float y) {
    if (!c || c->cur_prog < 0 || loc < 0 || loc + 2 > 256)
        return -ZD_EINVAL;
    c->progs[c->cur_prog].uniforms[loc + 0] = x;
    c->progs[c->cur_prog].uniforms[loc + 1] = y;
    return 0;
}

int zgl_uniform3f(struct zgl_ctx *c, int loc, float x, float y, float z) {
    if (!c || c->cur_prog < 0 || loc < 0 || loc + 3 > 256)
        return -ZD_EINVAL;
    c->progs[c->cur_prog].uniforms[loc + 0] = x;
    c->progs[c->cur_prog].uniforms[loc + 1] = y;
    c->progs[c->cur_prog].uniforms[loc + 2] = z;
    return 0;
}

int zgl_uniform1fv(struct zgl_ctx *c, int loc, const float *v,
                   uint32_t count) {
    uint32_t i;
    if (!c || !v || c->cur_prog < 0 || loc < 0 ||
        loc + (int)count > 256)
        return -ZD_EINVAL;
    for (i = 0; i < count; ++i)
        c->progs[c->cur_prog].uniforms[loc + i] = v[i];
    return 0;
}

int zgl_uniform4fv(struct zgl_ctx *c, int loc, const float *v,
                   uint32_t count) {
    return zgl_uniform1fv(c, loc, v, count * 4);
}

int zgl_uniform_matrix3fv(struct zgl_ctx *c, int loc, const float *m9) {
    struct zgl_prog *gp;
    uint32_t k;
    if (!c || !m9 || c->cur_prog < 0 || loc < 0 || loc + 12 > 256)
        return -ZD_EINVAL;
    gp = &c->progs[c->cur_prog];
    /* IR mat3 = 3 vec4 columns (stride-4, pad 0); m9 is column-major 3x3 */
    for (k = 0; k < 3; ++k) {
        gp->uniforms[loc + k * 4 + 0] = m9[k * 3 + 0];
        gp->uniforms[loc + k * 4 + 1] = m9[k * 3 + 1];
        gp->uniforms[loc + k * 4 + 2] = m9[k * 3 + 2];
        gp->uniforms[loc + k * 4 + 3] = 0.0f;
    }
    return 0;
}

/* ---- §4.1 texture params + mipmaps ---- */

int zgl_tex_parameteri(struct zgl_ctx *c, int pname, int value) {
    struct zgl_tex *t;
    if (!c || c->tex0 < 0)
        return -ZD_EINVAL;
    t = &c->tex[c->tex0];
    switch (pname) {
    case ZGL_TEXTURE_MAG_FILTER:
        if (value != ZGL_NEAREST && value != ZGL_LINEAR)
            return -ZD_EINVAL;
        t->mag_filter = (uint8_t)value;
        return 0;
    case ZGL_TEXTURE_MIN_FILTER:
        if (value != ZGL_NEAREST && value != ZGL_LINEAR &&
            value != ZGL_NEAREST_MIPMAP_NEAREST &&
            value != ZGL_LINEAR_MIPMAP_LINEAR)
            return -ZD_EINVAL;
        t->min_filter = (uint8_t)value;
        return 0;
    case ZGL_TEXTURE_WRAP_S:
        if (value != ZGL_CLAMP_TO_EDGE && value != ZGL_REPEAT)
            return -ZD_EINVAL;
        t->wrap_s = (uint8_t)value;
        return 0;
    case ZGL_TEXTURE_WRAP_T:
        if (value != ZGL_CLAMP_TO_EDGE && value != ZGL_REPEAT)
            return -ZD_EINVAL;
        t->wrap_t = (uint8_t)value;
        return 0;
    default:
        return -ZD_EINVAL;
    }
}

int zgl_generate_mipmap(struct zgl_ctx *c, int target) {
    struct zgl_tex *t;
    uint32_t lvl, w, h, x, y;
    if (!c || target != ZGL_TEXTURE_2D || c->tex0 < 0)
        return -ZD_EINVAL;
    t = &c->tex[c->tex0];
    if (!t->used || !t->w || !t->h)
        return -ZD_ESTATE;
    /* box-filter chain; sampling is LOD-0 with bias ignored (documented) */
    w = t->w;
    h = t->h;
    t->levels = 1;
    t->level_off[0] = t->off;
    t->level_w[0] = (uint16_t)w;
    t->level_h[0] = (uint16_t)h;
    for (lvl = 1; lvl < ZGL_TEX_LEVELS && (w > 1 || h > 1); ++lvl) {
        uint32_t nw = w > 1 ? w / 2 : 1;
        uint32_t nh = h > 1 ? h / 2 : 1;
        uint32_t need = nw * nh * 4;
        uint32_t off = t->off + (uint32_t)t->w * t->h * 4;
        uint32_t k;
        for (k = 1; k < t->levels; ++k)
            off += (uint32_t)t->level_w[k] * t->level_h[k] * 4;
        if (off + need > ZGL_TEX_MEM)
            return gl_err(c, -ZD_EOVERFLOW);
        t->level_off[lvl] = off;
        t->level_w[lvl] = (uint16_t)nw;
        t->level_h[lvl] = (uint16_t)nh;
        for (y = 0; y < nh; ++y) {
            for (x = 0; x < nw; ++x) {
                uint32_t sx = x * 2, sy = y * 2;
                uint32_t s1x = sx + 1 < w ? sx + 1 : sx;
                uint32_t s1y = sy + 1 < h ? sy + 1 : sy;
                const uint8_t *p00 =
                    &g_texmem[t->level_off[lvl - 1] + (sy * w + sx) * 4];
                const uint8_t *p10 =
                    &g_texmem[t->level_off[lvl - 1] + (sy * w + s1x) * 4];
                const uint8_t *p01 =
                    &g_texmem[t->level_off[lvl - 1] + (s1y * w + sx) * 4];
                const uint8_t *p11 =
                    &g_texmem[t->level_off[lvl - 1] + (s1y * w + s1x) * 4];
                uint8_t *d = &g_texmem[off + (y * nw + x) * 4];
                int ch;
                for (ch = 0; ch < 4; ++ch)
                    d[ch] = (uint8_t)((p00[ch] + p10[ch] + p01[ch] +
                                       p11[ch]) / 4);
            }
        }
        t->levels = (uint8_t)(lvl + 1);
        w = nw;
        h = nh;
    }
    return 0;
}

/* ---- §4.1 FBO + renderbuffers ---- */

int zgl_create_framebuffer(struct zgl_ctx *c) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    for (i = 1; i < ZGL_MAX_FBOS; ++i) {
        if (!c->fbos[i].used) {
            c->fbos[i].used = 1;
            c->fbos[i].color_tex = 0;
            c->fbos[i].depth_rb = 0;
            c->fbos[i].w = 0;
            c->fbos[i].h = 0;
            return i;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

int zgl_bind_framebuffer(struct zgl_ctx *c, int target, int fbo) {
    if (!c || target != ZGL_FRAMEBUFFER)
        return -ZD_EINVAL;
    if (fbo == 0) {
        c->cur_fbo = -1;
        c->fb_color = c->rgba;
        c->fb_depth = c->depth;
        c->fb_sten = c->stencil;
        c->fb_w = ZGL_W;
        c->fb_h = ZGL_H;
        return 0;
    }
    if (fbo < 1 || fbo >= ZGL_MAX_FBOS || !c->fbos[fbo].used)
        return -ZD_EINVAL;
    c->cur_fbo = fbo;
    {
        struct zgl_fbo *f = &c->fbos[fbo];
        if (f->color_tex > 0) {
            struct zgl_tex *t = &c->tex[f->color_tex - 1];
            c->fb_color = g_texmem + t->off;
            c->fb_w = t->w;
            c->fb_h = t->h;
        } else {
            c->fb_color = 0;
            c->fb_w = 0;
            c->fb_h = 0;
        }
        if (f->depth_rb > 0) {
            struct zgl_rb *rb = &c->rbs[f->depth_rb - 1];
            c->fb_depth = (uint16_t *)(void *)(g_texmem + rb->off);
        } else {
            c->fb_depth = 0;
        }
        c->fb_sten = 0;
    }
    return 0;
}

int zgl_framebuffer_texture2d(struct zgl_ctx *c, int target, int attachment,
                              int textarget, int tex, int level) {
    struct zgl_fbo *f;
    if (!c || target != ZGL_FRAMEBUFFER ||
        attachment != ZGL_COLOR_ATTACHMENT0 ||
        textarget != ZGL_TEXTURE_2D || level != 0)
        return -ZD_EINVAL;
    if (c->cur_fbo < 0 || !c->fbos[c->cur_fbo].used)
        return -ZD_ESTATE;
    if (tex < 0 || (tex > 0 && (tex > ZGL_MAX_TEXTURES ||
                                !c->tex[tex - 1].used)))
        return -ZD_EINVAL;
    f = &c->fbos[c->cur_fbo];
    f->color_tex = tex;
    if (tex > 0) {
        f->w = c->tex[tex - 1].w;
        f->h = c->tex[tex - 1].h;
    }
    return zgl_bind_framebuffer(c, ZGL_FRAMEBUFFER, c->cur_fbo);
}

int zgl_create_renderbuffer(struct zgl_ctx *c) {
    int i;
    if (!c)
        return -ZD_EINVAL;
    for (i = 1; i < ZGL_MAX_RBS; ++i) {
        if (!c->rbs[i].used) {
            c->rbs[i].used = 1;
            c->rbs[i].off = 0;
            c->rbs[i].w = 0;
            c->rbs[i].h = 0;
            return i;
        }
    }
    return gl_err(c, -ZD_EOVERFLOW);
}

int zgl_bind_renderbuffer(struct zgl_ctx *c, int target, int rb) {
    if (!c || target != ZGL_RENDERBUFFER)
        return -ZD_EINVAL;
    if (rb < 0 || (rb > 0 && (rb >= ZGL_MAX_RBS || !c->rbs[rb].used)))
        return -ZD_EINVAL;
    c->cur_rb = rb;
    return 0;
}

int zgl_renderbuffer_storage(struct zgl_ctx *c, int format, uint32_t w,
                             uint32_t h) {
    struct zgl_rb *rb;
    uint32_t need, off;
    if (!c || format != ZGL_DEPTH_COMPONENT16 || w == 0 || h == 0 ||
        w > ZGL_TEX_MAX_DIM || h > ZGL_TEX_MAX_DIM)
        return -ZD_EINVAL;
    if (c->cur_rb < 0 || !c->rbs[c->cur_rb].used)
        return -ZD_ESTATE;
    rb = &c->rbs[c->cur_rb];
    need = w * h * 2;
    off = c->tex_used;
    if (off + need > ZGL_TEX_MEM)
        return gl_err(c, -ZD_EOVERFLOW);
    rb->off = off;
    rb->w = w;
    rb->h = h;
    c->tex_used = off + need;
    zd_memset(g_texmem + off, 0xff, need); /* depth clear = far */
    return 0;
}

int zgl_framebuffer_renderbuffer(struct zgl_ctx *c, int target,
                                 int attachment, int rbtarget, int rb) {
    if (!c || target != ZGL_FRAMEBUFFER ||
        attachment != ZGL_DEPTH_ATTACHMENT || rbtarget != ZGL_RENDERBUFFER)
        return -ZD_EINVAL;
    if (c->cur_fbo < 0 || !c->fbos[c->cur_fbo].used)
        return -ZD_ESTATE;
    if (rb < 0 || (rb > 0 && (rb >= ZGL_MAX_RBS || !c->rbs[rb].used)))
        return -ZD_EINVAL;
    c->fbos[c->cur_fbo].depth_rb = rb;
    return zgl_bind_framebuffer(c, ZGL_FRAMEBUFFER, c->cur_fbo);
}

/* ---- §4.3 point + 1px line raster ---- */

static int shade_vert1(struct zgl_ctx *c, struct zgl_prog *gp,
                       struct zwgsl_vctx *vc, uint32_t vi,
                       struct tri_v *out) {
    float pos[4];
    uint32_t rn = gp->p.reg_n, i;
    if (rn == 0 || rn > ZWGSL_REGS)
        rn = ZWGSL_REGS;
    zd_memset(vc->regs, 0, rn * sizeof(vc->regs[0]));
    vc->pos[0] = 0.0f;
    vc->pos[1] = 0.0f;
    vc->pos[2] = 0.0f;
    vc->pos[3] = 0.0f;
    for (i = 0; i < gp->p.attr_count; ++i) {
        vc->attrs[i] = (const float *)(c->attr_ptr[i] +
            vi * c->attr_stride[i] * 4);
    }
    if (zwgsl_run_sse2n(&c->ir, gp->p.vs_start, gp->p.vs_len, vc,
                                    gp->p.reg_n) != 0)
        return -ZD_EINVAL;
    pos[0] = vc->pos[0];
    pos[1] = vc->pos[1];
    pos[2] = vc->pos[2];
    pos[3] = vc->pos[3];
    if (pos[3] == 0)
        return -ZD_EINVAL;
    out->invw = 1.0f / pos[3];
    {
        float ndcx = pos[0] * out->invw;
        float ndcy = pos[1] * out->invw;
        float ndcz = pos[2] * out->invw;
        out->sx = (float)c->vp_x + (ndcx * 0.5f + 0.5f) * (float)c->w;
        out->sy = (float)c->vp_y + (0.5f - ndcy * 0.5f) * (float)c->h;
        out->z = ndcz * 0.5f + 0.5f;
    }
    for (i = 0; i < gp->p.vary_count; ++i) {
        int k;
        for (k = 0; k < 4; ++k) {
            out->vary[i][k] = vc->varyings[i][k];
            vc->varyings[i][k] = 0.0f;
        }
    }
    return 0;
}

static int fs_pixel(struct zgl_ctx *c, struct zgl_prog *gp,
                    struct zwgsl_vctx *vc, int px, int py, float z,
                    const float vary[ZWGSL_MAX_VARYS][4], uint32_t vcount) {
    uint32_t idx, vi2, rn2;
    if (!c->fb_color || px < 0 || py < 0 ||
        (uint32_t)px >= c->fb_w || (uint32_t)py >= c->fb_h)
        return 0;
    if (c->scissor_test &&
        (px < c->sc_x || py < c->sc_y ||
         px >= c->sc_x + (int)c->sc_w || py >= c->sc_y + (int)c->sc_h))
        return 0;
    rn2 = gp->p.reg_n;
    if (rn2 == 0 || rn2 > ZWGSL_REGS)
        rn2 = ZWGSL_REGS;
    zd_memset(vc->regs, 0, rn2 * sizeof(vc->regs[0]));
    vc->frag[0] = 0.0f;
    vc->frag[1] = 0.0f;
    vc->frag[2] = 0.0f;
    vc->frag[3] = 0.0f;
    vc->discard = 0;
    for (vi2 = 0; vi2 < vcount && vi2 < ZWGSL_MAX_VARYS; ++vi2) {
        int k;
        for (k = 0; k < 4; ++k)
            vc->varyings[vi2][k] = vary[vi2][k];
    }
    idx = (uint32_t)py * c->fb_w + (uint32_t)px;
    if (gp->fs_const) {
        if (!gp->fs_cdiscard)
            commit_pixel(c, idx, z, gp->fs_cfrag);
        return 0;
    }
    if (zwgsl_run_sse2n(&c->ir, gp->p.fs_start, gp->p.fs_len, vc,
                        gp->p.reg_n) != 0)
        return -ZD_EINVAL;
    if (vc->discard)
        return 0;
    commit_pixel(c, idx, z, vc->frag);
    return 0;
}

static int raster_point(struct zgl_ctx *c, struct zgl_prog *gp,
                        struct zwgsl_vctx *vc, const struct tri_v *tv) {
    return fs_pixel(c, gp, vc, (int)tv->sx, (int)tv->sy, tv->z,
                    tv->vary, gp->p.vary_count);
}

static int raster_line(struct zgl_ctx *c, struct zgl_prog *gp,
                       struct zwgsl_vctx *vc, const struct tri_v *a,
                       const struct tri_v *b) {
    /* 1px DDA in screen space; varyings + z interpolate linearly
     * (GL line convention) */
    float dx = b->sx - a->sx, dy = b->sy - a->sy;
    float steps = dx < 0 ? -dx : dx;
    float ady = dy < 0 ? -dy : dy;
    float n, i;
    if (ady > steps)
        steps = ady;
    n = steps < 1.0f ? 1.0f : steps;
    for (i = 0.0f; i <= n; i += 1.0f) {
        float t = i / n;
        float vary[ZWGSL_MAX_VARYS][4];
        uint32_t v;
        int px = (int)(a->sx + dx * t + 0.5f);
        int py = (int)(a->sy + dy * t + 0.5f);
        for (v = 0; v < gp->p.vary_count; ++v) {
            int k;
            for (k = 0; k < 4; ++k)
                vary[v][k] = a->vary[v][k] +
                             (b->vary[v][k] - a->vary[v][k]) * t;
        }
        {
            int r = fs_pixel(c, gp, vc, px, py,
                             a->z + (b->z - a->z) * t, vary,
                             gp->p.vary_count);
            if (r != 0)
                return r;
        }
    }
    return 0;
}

int zgl_draw_mode(struct zgl_ctx *c, int mode, uint32_t first,
                  uint32_t count) {
    struct zgl_prog *gp;
    struct zwgsl_vctx vc;
    uint32_t i;
    if (!c || c->cur_prog < 0 || count == 0)
        return gl_err(c, -ZD_EINVAL);
    gp = &c->progs[c->cur_prog];
    if (!gp->p.vs_len || !gp->p.fs_len)
        return gl_err(c, -ZD_ESTATE);
    for (i = 0; i < gp->p.attr_count; ++i) {
        if (!(c->attr_live & (1u << i)) || !c->attr_ptr[i])
            return gl_err(c, -ZD_ESTATE);
    }
    if (mode == ZGL_TRIANGLES)
        return zgl_draw_arrays(c, first, count);
    if (mode != ZGL_POINTS && mode != ZGL_LINES)
        return gl_err(c, -ZD_EINVAL);
    zd_memset(&vc, 0, sizeof(vc));
    zd_memcpy(vc.uniforms, gp->uniforms, sizeof(gp->uniforms));
    if (c->tex0 >= 0) {
        vc.tex = g_texmem + c->tex[c->tex0].off;
        vc.tex_w = c->tex[c->tex0].w;
        vc.tex_h = c->tex[c->tex0].h;
    }
    if (gp->fs_const) {
        if (zwgsl_run_sse2n(&c->ir, gp->p.fs_start, gp->p.fs_len, &vc,
                            gp->p.reg_n) != 0)
            return gl_err(c, -ZD_EINVAL);
        zd_memcpy(gp->fs_cfrag, vc.frag, sizeof(gp->fs_cfrag));
        gp->fs_cdiscard = (uint8_t)(vc.discard ? 1 : 0);
    }
    if (mode == ZGL_POINTS) {
        for (i = 0; i < count; ++i) {
            struct tri_v tv;
            int r = shade_vert1(c, gp, &vc, first + i, &tv);
            if (r != 0)
                return gl_err(c, r);
            r = raster_point(c, gp, &vc, &tv);
            if (r != 0)
                return gl_err(c, r);
        }
    } else {
        if (count % 2 != 0)
            return gl_err(c, -ZD_EINVAL);
        for (i = 0; i + 1 < count; i += 2) {
            struct tri_v tv[2];
            int r = shade_vert1(c, gp, &vc, first + i, &tv[0]);
            if (r != 0)
                return gl_err(c, r);
            r = shade_vert1(c, gp, &vc, first + i + 1, &tv[1]);
            if (r != 0)
                return gl_err(c, r);
            r = raster_line(c, gp, &vc, &tv[0], &tv[1]);
            if (r != 0)
                return gl_err(c, r);
        }
    }
    return 0;
}
