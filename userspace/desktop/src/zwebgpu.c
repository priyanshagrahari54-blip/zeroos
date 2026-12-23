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
