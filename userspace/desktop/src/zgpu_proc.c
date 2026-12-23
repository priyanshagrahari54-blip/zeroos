/* zgpu_proc — TLV command processor with handle/offset validation. */

#include <zeroos/desktop/zgpu_proc.h>

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void latch(struct zgpu_dev *d, uint32_t code, uint32_t cmd) {
    if (!d->err_code) {
        d->err_code = code;
        d->err_cmd = cmd;
    }
}

void zgpu_dev_reset(struct zgpu_dev *d) {
    if (!d)
        return;
    zd_memset(d, 0, sizeof(*d));
    zgl_init(&d->gl);
    d->cur_pipe = 0;
    d->cur_vbuf = 0;
    d->cur_ibuf = 0;
    d->cur_tex = -1;
    d->vstage = zgl_create_buffer(&d->gl);
    d->istage = zgl_create_buffer(&d->gl);
}

int zgpu_dev_create_pipeline(struct zgpu_dev *d, const char *wgsl,
                             uint32_t len) {
    int i, r, prog;
    if (!d || !wgsl || len == 0)
        return -ZD_EINVAL;
    for (i = 0; i < ZGPU_PIPES; ++i) {
        if (!d->pipes[i].used)
            break;
    }
    if (i == ZGPU_PIPES)
        return -ZD_EOVERFLOW;
    prog = zgl_create_program(&d->gl);
    if (prog < 0)
        return prog;
    r = zgl_compile_program(&d->gl, prog, wgsl, len);
    if (r != 0)
        return r;
    d->pipes[i].used = 1;
    d->pipes[i].prog = prog;
    d->pipes[i].attr_count =
        d->gl.progs[prog - 1].p.attr_count;
    {
        uint32_t a, off = 0;
        for (a = 0; a < d->pipes[i].attr_count; ++a) {
            d->pipes[i].attr_size[a] = d->gl.progs[prog - 1].p.attr_size[a];
            d->pipes[i].attr_off[a] = off;
            off += (uint32_t)d->pipes[i].attr_size[a] * 4u;
        }
    }
    return i + 1;
}

int zgpu_dev_create_texture(struct zgpu_dev *d, uint32_t w, uint32_t h,
                            const uint8_t *rgba) {
    int t;
    if (!d || !rgba || w == 0 || h == 0)
        return -ZD_EINVAL;
    t = zgl_create_texture(&d->gl);
    if (t < 0)
        return t;
    if (zgl_tex_image2d(&d->gl, t, w, h, rgba) != 0)
        return -ZD_EINVAL;
    return t;
}

int zgpu_dev_create_buffer(struct zgpu_dev *d, uint32_t init_bytes) {
    int i;
    if (!d || init_bytes == 0 || init_bytes > ZGPU_BUF_BYTES)
        return -ZD_EINVAL;
    for (i = 0; i < ZGPU_BUF_COUNT; ++i) {
        if (!d->size[i]) {
            d->size[i] = init_bytes;
            return i + 1;
        }
    }
    return -ZD_EOVERFLOW;
}

static int buf_ok(struct zgpu_dev *d, uint32_t handle, uint32_t offset,
                  uint32_t size) {
    if (handle == 0 || handle > ZGPU_BUF_COUNT)
        return 0;
    if (!d->size[handle - 1])
        return 0;
    if (offset > d->size[handle - 1] || size > d->size[handle - 1] ||
        offset + size > d->size[handle - 1])
        return 0;
    return 1;
}

int zgpu_dev_write(struct zgpu_dev *d, int handle, uint32_t offset,
                   const void *data, uint32_t len) {
    if (!d || !data || !buf_ok(d, (uint32_t)handle, offset, len))
        return -ZD_EINVAL;
    zd_memcpy(d->mem[handle - 1] + offset, data, len);
    return 0;
}

int zgpu_dev_read(struct zgpu_dev *d, int handle, uint32_t offset,
                  void *out, uint32_t len) {
    if (!d || !out || !buf_ok(d, (uint32_t)handle, offset, len))
        return -ZD_EINVAL;
    zd_memcpy(out, d->mem[handle - 1] + offset, len);
    return 0;
}

/* ---- TLV execution ---- */

int zgpu_cmd_dispatch(struct zgpu_dev *d, uint32_t type, const uint8_t *val,
                      uint32_t len) {
    switch (type) {
    case ZGPU_CMD_NOP:
        return 0;
    case ZGPU_CMD_WRITE: {
        uint32_t h, off, n;
        if (len < 12)
            return -ZD_EINVAL;
        h = get32(val);
        off = get32(val + 4);
        n = get32(val + 8);
        if (n > len - 12 || !buf_ok(d, h, off, n))
            return -ZD_EINVAL;
        zd_memcpy(d->mem[h - 1] + off, val + 12, n);
        return 0;
    }
    case ZGPU_CMD_COPY: {
        uint32_t sh, so, dh, doff, n;
        if (len != 20)
            return -ZD_EINVAL;
        sh = get32(val);
        so = get32(val + 4);
        dh = get32(val + 8);
        doff = get32(val + 12);
        n = get32(val + 16);
        if (!buf_ok(d, sh, so, n) || !buf_ok(d, dh, doff, n))
            return -ZD_EINVAL;
        zd_memcpy(d->mem[dh - 1] + doff, d->mem[sh - 1] + so, n);
        return 0;
    }
    case ZGPU_CMD_CLEAR: {
        uint32_t h, off, n, i;
        if (len != 16)
            return -ZD_EINVAL;
        h = get32(val);
        off = get32(val + 4);
        n = get32(val + 8);
        if (!buf_ok(d, h, off, n))
            return -ZD_EINVAL;
        for (i = 0; i < n; ++i)
            d->mem[h - 1][off + i] = val[12]; /* value byte + 3 pad */
        return 0;
    }
    case ZGPU_CMD_DISPATCH: {
        uint32_t kernel, count, h, off, i;
        if (len != 16)
            return -ZD_EINVAL;
        kernel = get32(val);
        count = get32(val + 4);
        h = get32(val + 8);
        off = get32(val + 12);
        if (kernel >= ZGPU_KERNELS || count > ZGPU_BUF_BYTES / 4)
            return -ZD_EINVAL;
        /* every kernel consumes `count` u32 words at (h, off) */
        if (!buf_ok(d, h, off, count * 4))
            return -ZD_EINVAL;
        switch (kernel) {
        case ZGPU_K_FILL:
            for (i = 0; i < count; ++i) {
                uint8_t *w = d->mem[h - 1] + off + i * 4;
                w[0] = (uint8_t)i;
                w[1] = (uint8_t)(i >> 8);
                w[2] = (uint8_t)(i >> 16);
                w[3] = (uint8_t)(i >> 24);
            }
            break;
        case ZGPU_K_XOR: {
            uint32_t acc = 0;
            for (i = 0; i < count; ++i)
                acc ^= get32(d->mem[h - 1] + off + i * 4);
            {
                uint8_t *w = d->mem[h - 1] + off;
                w[0] = (uint8_t)acc;
                w[1] = (uint8_t)(acc >> 8);
                w[2] = (uint8_t)(acc >> 16);
                w[3] = (uint8_t)(acc >> 24);
            }
            break;
        }
        case ZGPU_K_DOT: {
            /* dot of two halves: words[0..count/2) . words[count/2..count) */
            uint64_t acc = 0;
            uint32_t half = count / 2;
            if (count & 1)
                return -ZD_EINVAL;
            for (i = 0; i < half; ++i)
                acc += (uint64_t)get32(d->mem[h - 1] + off + i * 4) *
                       get32(d->mem[h - 1] + off + (half + i) * 4);
            {
                uint8_t *w = d->mem[h - 1] + off;
                uint32_t v = acc > 0xffffffffull ? 0xffffffffu : (uint32_t)acc;
                w[0] = (uint8_t)v;
                w[1] = (uint8_t)(v >> 8);
                w[2] = (uint8_t)(v >> 16);
                w[3] = (uint8_t)(v >> 24);
            }
            break;
        }
        default:
            break;
        }
        return 0;
    }
    case ZGPU_CMD_FENCE:
        if (len != 8)
            return -ZD_EINVAL;
        d->fence = (uint64_t)get32(val) | ((uint64_t)get32(val + 4) << 32);
        return 0;
    case ZGPU_CMD_SET_PIPELINE: {
        uint32_t h;
        if (len != 4)
            return -ZD_EINVAL;
        h = get32(val);
        if (h == 0 || h > ZGPU_PIPES || !d->pipes[h - 1].used)
            return -ZD_EINVAL;
        d->cur_pipe = (int)h;
        return 0;
    }
    case ZGPU_CMD_SET_VBUF: {
        uint32_t h, off, stride;
        if (len != 12)
            return -ZD_EINVAL;
        h = get32(val);
        off = get32(val + 4);
        stride = get32(val + 8);
        if (!buf_ok(d, h, off, 4) || stride == 0 || stride > ZGL_BUF_BYTES ||
            stride % 4 != 0)
            return -ZD_EINVAL;
        d->cur_vbuf = (int)h;
        d->vbuf_off = off;
        d->vbuf_stride = stride;
        return 0;
    }
    case ZGPU_CMD_SET_IBUF: {
        uint32_t h, off;
        if (len != 8)
            return -ZD_EINVAL;
        h = get32(val);
        off = get32(val + 4);
        if (!buf_ok(d, h, off, 2))
            return -ZD_EINVAL;
        d->cur_ibuf = (int)h;
        d->ibuf_off = off;
        return 0;
    }
    case ZGPU_CMD_SET_TEXTURE: {
        uint32_t h;
        if (len != 4)
            return -ZD_EINVAL;
        h = get32(val);
        if (h == 0 || h > ZGL_MAX_TEXTURES || !d->gl.tex[h - 1].used)
            return -ZD_EINVAL;
        if (zgl_bind_texture(&d->gl, (int)h) != 0)
            return -ZD_EINVAL;
        d->cur_tex = (int)h;
        return 0;
    }
    case ZGPU_CMD_PASS_BEGIN: {
        float rgba[4];
        if (len != 20)
            return -ZD_EINVAL;
        zd_memcpy(rgba, val + 4, 16);
        if (get32(val) == 0)
            zgl_clear_color(&d->gl, rgba[0], rgba[1], rgba[2], rgba[3]);
        return 0;
    }
    case ZGPU_CMD_PASS_END:
        return len == 0 ? 0 : -ZD_EINVAL;
    case ZGPU_CMD_PRESENT:
        if (len != 0)
            return -ZD_EINVAL;
        d->presents++;
        return 0;
    case ZGPU_CMD_DRAW: {
        uint32_t first, count, start, end, i;
        struct zgpu_pipe *pp;
        if (len != 8)
            return -ZD_EINVAL;
        first = get32(val);
        count = get32(val + 4);
        if (d->cur_pipe == 0 || d->cur_vbuf == 0)
            return -ZD_ESTATE;
        if (count < 3 || count % 3 != 0)
            return -ZD_EINVAL;
        pp = &d->pipes[d->cur_pipe - 1];
        start = d->vbuf_off + first * d->vbuf_stride;
        end = d->vbuf_off + (first + count) * d->vbuf_stride;
        if (first + count < first || !buf_ok(d, (uint32_t)d->cur_vbuf,
                                             start, end - start))
            return -ZD_EINVAL;
        if (end - start > ZGL_BUF_BYTES)
            return -ZD_EOVERFLOW;
        /* stage the vertex range, then draw through the raster core */
        if (zgl_bind_buffer(&d->gl, d->vstage) != 0)
            return -ZD_ESTATE;
        if (zgl_buffer_data(&d->gl, d->mem[d->cur_vbuf - 1] + start,
                            end - start) != 0)
            return -ZD_EINVAL;
        for (i = 0; i < pp->attr_count; ++i) {
            if (zgl_vertex_attrib_pointer(&d->gl, (int)i, pp->attr_size[i],
                                          d->vbuf_stride,
                                          pp->attr_off[i]) != 0)
                return -ZD_EINVAL;
        }
        if (zgl_use_program(&d->gl, pp->prog) != 0)
            return -ZD_ESTATE;
        return zgl_draw_arrays(&d->gl, 0, count);
    }
    case ZGPU_CMD_DRAW_INDEXED: {
        uint32_t count, type, ioff, isz, i, start, end, nverts, k;
        struct zgpu_pipe *pp;
        if (len != 12)
            return -ZD_EINVAL;
        count = get32(val);
        type = get32(val + 4);
        ioff = get32(val + 8);
        if (d->cur_pipe == 0 || d->cur_vbuf == 0 || d->cur_ibuf == 0)
            return -ZD_ESTATE;
        if (count < 3 || count % 3 != 0)
            return -ZD_EINVAL;
        if (type != ZGL_UNSIGNED_SHORT && type != ZGL_UNSIGNED_INT)
            return -ZD_EINVAL;
        isz = (type == ZGL_UNSIGNED_SHORT) ? 2 : 4;
        if (!buf_ok(d, (uint32_t)d->cur_ibuf, ioff, count * isz))
            return -ZD_EINVAL;
        pp = &d->pipes[d->cur_pipe - 1];
        /* every referenced vertex must lie inside the vertex buffer */
        for (k = 0; k < count; ++k) {
            uint32_t idx;
            const uint8_t *ip = d->mem[d->cur_ibuf - 1] + ioff + k * isz;
            if (isz == 2)
                idx = (uint32_t)ip[0] | ((uint32_t)ip[1] << 8);
            else
                idx = get32(ip);
            if (!buf_ok(d, (uint32_t)d->cur_vbuf,
                        d->vbuf_off + idx * d->vbuf_stride, d->vbuf_stride))
                return -ZD_EINVAL;
        }
        nverts = (d->size[d->cur_vbuf - 1] - d->vbuf_off) / d->vbuf_stride;
        start = d->vbuf_off;
        end = d->vbuf_off + nverts * d->vbuf_stride;
        if (end - start > ZGL_BUF_BYTES || count * isz > ZGL_BUF_BYTES)
            return -ZD_EOVERFLOW;
        if (zgl_bind_buffer(&d->gl, d->vstage) != 0)
            return -ZD_ESTATE;
        if (zgl_buffer_data(&d->gl, d->mem[d->cur_vbuf - 1] + start,
                            end - start) != 0)
            return -ZD_EINVAL;
        for (i = 0; i < pp->attr_count; ++i) {
            if (zgl_vertex_attrib_pointer(&d->gl, (int)i, pp->attr_size[i],
                                          d->vbuf_stride,
                                          pp->attr_off[i]) != 0)
                return -ZD_EINVAL;
        }
        if (zgl_bind_buffer(&d->gl, d->istage) != 0)
            return -ZD_ESTATE;
        if (zgl_buffer_data(&d->gl, d->mem[d->cur_ibuf - 1] + ioff,
                            count * isz) != 0)
            return -ZD_EINVAL;
        if (zgl_bind_index_buffer(&d->gl, d->istage) != 0)
            return -ZD_ESTATE;
        if (zgl_use_program(&d->gl, pp->prog) != 0)
            return -ZD_ESTATE;
        return zgl_draw_elements(&d->gl, count, type, 0);
    }
    default:
        return -ZD_EINVAL; /* unknown command */
    }
}

int zgpu_chan_run(struct zgpu_dev *d, struct zgpu_chan *c) {
    int done = 0;
    if (!d || !c)
        return -ZD_EINVAL;
    for (;;) {
        uint32_t type = 0, len = 0;
        const void *val = NULL;
        int r = zgpu_ring_peek(&c->cmd, &type, &val, &len);
        if (r == -ZD_ENOENT)
            break;
        if (r != 0) {
            latch(d, (uint32_t)-r, 0xffffffffu);
            return r;
        }
        r = zgpu_cmd_dispatch(d, type, val, len);
        if (r != 0) {
            latch(d, (uint32_t)-r, type);
            zgpu_ring_commit(&c->cmd);
            return r;
        }
        zgpu_ring_commit(&c->cmd);
        d->executed++;
        done++;
    }
    return done;
}
