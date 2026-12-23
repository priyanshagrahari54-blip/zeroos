/* zwebgpu — queue -> TLV -> zgpu_proc.  Zero heap. */

#include <zeroos/desktop/zwebgpu.h>

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

int zwebgpu_init(struct zwebgpu *g) {
    if (!g)
        return -ZD_EINVAL;
    zd_memset(g, 0, sizeof(*g));
    zgpu_ipc_reset(&g->ipc);
    zgpu_dev_reset(&g->dev);
    g->chan = zgpu_chan_open(&g->ipc);
    return g->chan < 0 ? g->chan : 0;
}

int zwebgpu_create_buffer(struct zwebgpu *g, uint32_t init_bytes) {
    if (!g)
        return -ZD_EINVAL;
    return zgpu_dev_create_buffer(&g->dev, init_bytes);
}

static struct zgpu_chan *ch(struct zwebgpu *g) {
    return zgpu_chan_get(&g->ipc, g->chan);
}

int zwebgpu_queue_write_buffer(struct zwebgpu *g, uint32_t handle,
                               uint32_t offset, const void *data,
                               uint32_t len) {
    uint8_t hdr[12];
    struct zgpu_chan *c;
    int r;
    if (!g || (!data && len) || len > ZGPU_TLV_MAX - 12)
        return -ZD_EINVAL;
    c = ch(g);
    if (!c)
        return -ZD_ESTATE;
    put32(hdr, handle);
    put32(hdr + 4, offset);
    put32(hdr + 8, len);
    /* build the payload: hdr||data — encode via two writes is not atomic,
     * so stage in the scratch arena of the cmd ring (scratch is peek-only;
     * build locally instead) */
    {
        uint8_t payload[ZGPU_TLV_MAX];
        uint32_t i;
        for (i = 0; i < 12; ++i)
            payload[i] = hdr[i];
        for (i = 0; i < len; ++i)
            payload[12 + i] = ((const uint8_t *)data)[i];
        r = zgpu_ring_push(&c->cmd, ZGPU_CMD_WRITE, payload, 12 + len);
    }
    if (r == 0)
        g->submitted++;
    return r;
}

int zwebgpu_queue_copy(struct zwebgpu *g, uint32_t src, uint32_t src_off,
                       uint32_t dst, uint32_t dst_off, uint32_t size) {
    uint8_t payload[20];
    struct zgpu_chan *c;
    int r;
    if (!g)
        return -ZD_EINVAL;
    c = ch(g);
    if (!c)
        return -ZD_ESTATE;
    put32(payload, src);
    put32(payload + 4, src_off);
    put32(payload + 8, dst);
    put32(payload + 12, dst_off);
    put32(payload + 16, size);
    r = zgpu_ring_push(&c->cmd, ZGPU_CMD_COPY, payload, 20);
    if (r == 0)
        g->submitted++;
    return r;
}

int zwebgpu_queue_clear(struct zwebgpu *g, uint32_t handle, uint32_t offset,
                        uint32_t size, uint8_t value) {
    uint8_t payload[16];
    struct zgpu_chan *c;
    int r;
    if (!g)
        return -ZD_EINVAL;
    c = ch(g);
    if (!c)
        return -ZD_ESTATE;
    put32(payload, handle);
    put32(payload + 4, offset);
    put32(payload + 8, size);
    payload[12] = value;
    payload[13] = payload[14] = payload[15] = 0;
    r = zgpu_ring_push(&c->cmd, ZGPU_CMD_CLEAR, payload, 16);
    if (r == 0)
        g->submitted++;
    return r;
}

int zwebgpu_queue_dispatch(struct zwebgpu *g, uint32_t kernel, uint32_t count,
                           uint32_t handle, uint32_t offset) {
    uint8_t payload[16];
    struct zgpu_chan *c;
    int r;
    if (!g)
        return -ZD_EINVAL;
    c = ch(g);
    if (!c)
        return -ZD_ESTATE;
    put32(payload, kernel);
    put32(payload + 4, count);
    put32(payload + 8, handle);
    put32(payload + 12, offset);
    r = zgpu_ring_push(&c->cmd, ZGPU_CMD_DISPATCH, payload, 16);
    if (r == 0)
        g->submitted++;
    return r;
}

int zwebgpu_queue_fence(struct zwebgpu *g, uint64_t value) {
    uint8_t payload[8];
    struct zgpu_chan *c;
    int r;
    if (!g)
        return -ZD_EINVAL;
    c = ch(g);
    if (!c)
        return -ZD_ESTATE;
    put32(payload, (uint32_t)value);
    put32(payload + 4, (uint32_t)(value >> 32));
    r = zgpu_ring_push(&c->cmd, ZGPU_CMD_FENCE, payload, 8);
    if (r == 0)
        g->submitted++;
    return r;
}

int zwebgpu_submit(struct zwebgpu *g) {
    struct zgpu_chan *c;
    if (!g)
        return -ZD_EINVAL;
    c = ch(g);
    if (!c)
        return -ZD_ESTATE;
    return zgpu_chan_run(&g->dev, c);
}

int zwebgpu_buffer_write(struct zwebgpu *g, int handle, uint32_t offset,
                         const void *data, uint32_t len) {
    if (!g)
        return -ZD_EINVAL;
    return zgpu_dev_write(&g->dev, handle, offset, data, len);
}

int zwebgpu_buffer_read(struct zwebgpu *g, int handle, uint32_t offset,
                        void *out, uint32_t len) {
    if (!g)
        return -ZD_EINVAL;
    return zgpu_dev_read(&g->dev, handle, offset, out, len);
}

/* ---- WebGPU subset surface ---- */

static uint32_t first_err(struct zwebgpu_device *g, uint32_t code) {
    if (g && !g->e.err_first)
        g->e.err_first = code;
    return code;
}

static void put32b(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

int zwebgpu_request_adapter(struct zwebgpu_device *g) {
    return g ? 0 : -ZD_EINVAL;
}

int zwebgpu_request_device(struct zwebgpu_device *g) {
    if (!g)
        return -ZD_EINVAL;
    return zwebgpu_init(&g->q);
}

int zwebgpu_dev_create_buffer(struct zwebgpu_device *g, uint32_t size,
                              int mapped) {
    int h;
    if (!g)
        return -ZD_EINVAL;
    h = zwebgpu_create_buffer(&g->q, size);
    if (h > 0 && mapped)
        g->e.buf_mapped[h - 1] = 1;
    return h;
}

void *zwebgpu_buffer_map(struct zwebgpu_device *g, int handle) {
    if (!g || handle < 1 || handle > ZGPU_BUF_COUNT)
        return NULL;
    if (!g->q.dev.size[handle - 1])
        return NULL;
    g->e.buf_mapped[handle - 1] = 1;
    return g->q.dev.mem[handle - 1];
}

int zwebgpu_buffer_unmap(struct zwebgpu_device *g, int handle) {
    if (!g || handle < 1 || handle > ZGPU_BUF_COUNT)
        return -ZD_EINVAL;
    g->e.buf_mapped[handle - 1] = 0;
    return 0;
}

int zwebgpu_create_texture(struct zwebgpu_device *g, uint32_t w, uint32_t h) {
    uint8_t zero[4] = { 0, 0, 0, 0 };
    if (!g)
        return -ZD_EINVAL;
    if (w == 0 || h == 0 || w > 256 || h > 256) {
        first_err(g, ZD_EINVAL);
        return -ZD_EINVAL;
    }
    return zgpu_dev_create_texture(&g->q.dev, w, h, zero);
}

int zwebgpu_queue_write_texture(struct zwebgpu_device *g, int tex,
                                uint32_t w, uint32_t h, const uint8_t *rgba) {
    if (!g || !rgba || tex < 1 || tex > ZGL_MAX_TEXTURES)
        return -ZD_EINVAL;
    if (!g->q.dev.gl.tex[tex - 1].used)
        return -ZD_EINVAL;
    return zgl_tex_image2d(&g->q.dev.gl, tex, w, h, rgba);
}

int zwebgpu_create_sampler(struct zwebgpu_device *g, int filter) {
    if (!g || (filter != 0 && filter != 1))
        return -ZD_EINVAL;
    g->e.sampler = filter;
    return filter;
}

int zwebgpu_create_shader_module(struct zwebgpu_device *g, const char *src,
                                 uint32_t len) {
    int i;
    if (!g || !src || len == 0 || len >= ZWEBGPU_MODULE_SRC) {
        first_err(g, ZD_EINVAL);
        return -ZD_EINVAL;
    }
    for (i = 0; i < ZWEBGPU_MAX_MODULES; ++i) {
        if (!g->e.modules[i].used) {
            uint32_t k;
            g->e.modules[i].used = 1;
            for (k = 0; k < len; ++k)
                g->e.modules[i].src[k] = src[k];
            g->e.modules[i].src[len] = 0;
            g->e.modules[i].len = len;
            return i + 1;
        }
    }
    return -ZD_EOVERFLOW;
}

int zwebgpu_create_render_pipeline(struct zwebgpu_device *g, int vs_module,
                                   int fs_module) {
    char both[ZWEBGPU_MODULE_SRC * 2];
    uint32_t n = 0, k;
    if (!g)
        return -ZD_EINVAL;
    if (vs_module < 1 || vs_module > ZWEBGPU_MAX_MODULES ||
        fs_module < 1 || fs_module > ZWEBGPU_MAX_MODULES ||
        !g->e.modules[vs_module - 1].used || !g->e.modules[fs_module - 1].used) {
        first_err(g, ZD_EINVAL);
        return -ZD_EINVAL;
    }
    for (k = 0; k < g->e.modules[vs_module - 1].len; ++k)
        both[n++] = g->e.modules[vs_module - 1].src[k];
    both[n++] = '\n';
    for (k = 0; k < g->e.modules[fs_module - 1].len; ++k)
        both[n++] = g->e.modules[fs_module - 1].src[k];
    {
        int pipe = zgpu_dev_create_pipeline(&g->q.dev, both, n);
        if (pipe < 0)
            first_err(g, (uint32_t)-pipe);
        return pipe;
    }
}

int zwebgpu_begin_render_pass(struct zwebgpu_device *g, int load_op,
                              float r, float gr, float b, float a) {
    uint8_t payload[20];
    if (!g || (load_op != 0 && load_op != 1))
        return -ZD_EINVAL;
    put32b(payload, (uint32_t)load_op);
    zd_memcpy(payload + 4, &r, 4);
    zd_memcpy(payload + 8, &gr, 4);
    zd_memcpy(payload + 12, &b, 4);
    zd_memcpy(payload + 16, &a, 4);
    g->e.passes++;
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_PASS_BEGIN, payload, 20);
}

int zwebgpu_set_pipeline(struct zwebgpu_device *g, int pipe) {
    uint8_t p[4];
    if (!g)
        return -ZD_EINVAL;
    put32b(p, (uint32_t)pipe);
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_SET_PIPELINE, p, 4);
}

int zwebgpu_set_vertex_buffer(struct zwebgpu_device *g, int buf,
                              uint32_t offset, uint32_t stride) {
    uint8_t p[12];
    if (!g)
        return -ZD_EINVAL;
    put32b(p, (uint32_t)buf);
    put32b(p + 4, offset);
    put32b(p + 8, stride);
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_SET_VBUF, p, 12);
}

int zwebgpu_set_index_buffer(struct zwebgpu_device *g, int buf,
                             uint32_t offset) {
    uint8_t p[8];
    if (!g)
        return -ZD_EINVAL;
    put32b(p, (uint32_t)buf);
    put32b(p + 4, offset);
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_SET_IBUF, p, 8);
}

int zwebgpu_set_texture(struct zwebgpu_device *g, int tex) {
    uint8_t p[4];
    if (!g)
        return -ZD_EINVAL;
    put32b(p, (uint32_t)tex);
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_SET_TEXTURE, p, 4);
}

int zwebgpu_draw(struct zwebgpu_device *g, uint32_t first, uint32_t count) {
    uint8_t p[8];
    if (!g)
        return -ZD_EINVAL;
    put32b(p, first);
    put32b(p + 4, count);
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_DRAW, p, 8);
}

int zwebgpu_draw_indexed(struct zwebgpu_device *g, uint32_t count,
                         uint32_t type, uint32_t index_offset) {
    uint8_t p[12];
    if (!g)
        return -ZD_EINVAL;
    put32b(p, count);
    put32b(p + 4, type);
    put32b(p + 8, index_offset);
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_DRAW_INDEXED, p, 12);
}

int zwebgpu_copy_texture_to_buffer(struct zwebgpu_device *g, int tex,
                                   int buf, uint32_t offset) {
    /* texture -> host buffer via the raster core's texture store */
    if (!g || tex < 1 || tex > ZGL_MAX_TEXTURES || buf < 1 ||
        buf > ZGPU_BUF_COUNT)
        return -ZD_EINVAL;
    if (!g->q.dev.size[buf - 1] || !g->q.dev.gl.tex[tex - 1].used)
        return -ZD_EINVAL;
    {
        struct zgl_tex *t = &g->q.dev.gl.tex[tex - 1];
        uint32_t bytes = t->w * t->h * 4;
        if (offset > g->q.dev.size[buf - 1] ||
            bytes > g->q.dev.size[buf - 1] - offset)
            return -ZD_EINVAL;
        return zgl_get_tex_image(&g->q.dev.gl, tex,
                                 g->q.dev.mem[buf - 1] + offset, bytes);
    }
}

int zwebgpu_present(struct zwebgpu_device *g) {
    if (!g)
        return -ZD_EINVAL;
    return zgpu_ring_push(&g->q.ipc.chans[g->q.chan].cmd,
                          ZGPU_CMD_PRESENT, NULL, 0);
}

uint32_t zwebgpu_get_error(struct zwebgpu_device *g) {
    if (!g)
        return ZD_EINVAL;
    if (g->e.err_first)
        return g->e.err_first;
    if (g->q.dev.err_code) {
        g->e.err_first = g->q.dev.err_code;
        return g->e.err_first;
    }
    return 0;
}
