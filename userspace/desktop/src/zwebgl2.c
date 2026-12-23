/* zwebgl2 — software rasterizer with zwgsl IR shaders.  Zero heap. */

#include <zeroos/desktop/zwebgl2.h>

/* texture pool: bounded, file-scope (64 MB cap, committed lazily) */
static uint8_t g_texmem[ZGL_TEX_MEM];

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

void zgl_init(struct zgl_ctx *c) {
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
    {
        uint32_t i;
        for (i = 0; i < ZGL_W * ZGL_H; ++i)
            c->depth[i] = 0xffffu;
    }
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
    uint32_t i, n;
    uint8_t px[4];
    if (!c)
        return;
    px[0] = (uint8_t)(clampf(r, 0, 1) * 255.0f + 0.5f);
    px[1] = (uint8_t)(clampf(g, 0, 1) * 255.0f + 0.5f);
    px[2] = (uint8_t)(clampf(b, 0, 1) * 255.0f + 0.5f);
    px[3] = (uint8_t)(clampf(a, 0, 1) * 255.0f + 0.5f);
    n = ZGL_W * ZGL_H;
    for (i = 0; i < n; ++i) {
        c->rgba[i * 4 + 0] = px[0];
        c->rgba[i * 4 + 1] = px[1];
        c->rgba[i * 4 + 2] = px[2];
        c->rgba[i * 4 + 3] = px[3];
    }
}

void zgl_clear_depth(struct zgl_ctx *c, uint16_t d) {
    uint32_t i;
    if (!c)
        return;
    for (i = 0; i < ZGL_W * ZGL_H; ++i)
        c->depth[i] = d;
}

/* ---- textures ---- */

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
    return -ZD_EOVERFLOW;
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
        return -ZD_EOVERFLOW;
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
    return -ZD_EOVERFLOW;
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
    return -ZD_EOVERFLOW;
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

/* Rasterize one screen-space triangle (top-left fill rule, perspective-
 * correct varyings, depth test).  `tv` holds the three shaded vertices. */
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
    if (area < 0 && c->cull)
        return 0;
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
        /* uniforms + texture unit are per-draw state set up by
         * zgl_draw_arrays; per-pixel work below touches only regs +
         * varyings + outputs */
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
                lam0 = w0 / area;
                lam1 = w1 / area;
                lam2 = w2 / area;
                /* perspective-correct */
                iw = lam0 * tv[0].invw + lam1 * tv[1].invw +
                     lam2 * tv[2].invw;
                if (iw == 0)
                    continue;
                z = lam0 * tv[0].z * tv[0].invw +
                    lam1 * tv[1].z * tv[1].invw +
                    lam2 * tv[2].z * tv[2].invw;
                z /= iw;
                idx = (uint32_t)(py * ZGL_W + px);
                if (c->depth_test) {
                    uint16_t dz = (uint16_t)(clampf(z, 0, 1) * 65535.0f);
                    if (dz >= c->depth[idx])
                        continue;
                    c->depth[idx] = dz;
                }
                {
                    float lam[3];
                    uint32_t vi2;
                    lam[0] = lam0 * tv[0].invw / iw;
                    lam[1] = lam1 * tv[1].invw / iw;
                    lam[2] = lam2 * tv[2].invw / iw;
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
                    if (zwgsl_run(&c->ir, gp->p.fs_start, gp->p.fs_len,
                                  vc) != 0)
                        return -ZD_EINVAL;
                    if (vc->discard)
                        continue;
                    {
                        uint8_t *out = &c->rgba[idx * 4];
                        out[0] = (uint8_t)(clampf(vc->frag[0], 0, 1) *
                                           255.0f + 0.5f);
                        out[1] = (uint8_t)(clampf(vc->frag[1], 0, 1) *
                                           255.0f + 0.5f);
                        out[2] = (uint8_t)(clampf(vc->frag[2], 0, 1) *
                                           255.0f + 0.5f);
                        out[3] = (uint8_t)(clampf(vc->frag[3], 0, 1) *
                                           255.0f + 0.5f);
                    }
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
        if (zwgsl_run(&c->ir, gp->p.vs_start, gp->p.vs_len, vc) != 0)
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
    if (!c || !out || x < 0 || y < 0 || w == 0 || h == 0 ||
        (uint32_t)x + w > ZGL_W || (uint32_t)y + h > ZGL_H)
        return -ZD_EINVAL;
    for (row = 0; row < h; ++row) {
        /* GL reads bottom-up: row y is the bottom */
        uint32_t src_row = (uint32_t)y + (h - 1 - row);
        zd_memcpy(out + row * w * 4,
                  &c->rgba[(src_row * ZGL_W + (uint32_t)x) * 4], w * 4);
    }
    return 0;
}
