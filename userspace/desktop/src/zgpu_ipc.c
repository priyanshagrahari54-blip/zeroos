/* zgpu_ipc — bounded rings + doorbells + TLV stream.  Zero heap. */

#include <zeroos/desktop/zgpu_ipc.h>

static uint32_t ring_idx(uint32_t cur) {
    return cur % ZGPU_RING_BYTES;
}

void zgpu_ipc_reset(struct zgpu_ipc *ipc) {
    if (!ipc)
        return;
    zd_memset(ipc, 0, sizeof(*ipc));
}

int zgpu_chan_open(struct zgpu_ipc *ipc) {
    int i;
    if (!ipc)
        return -ZD_EINVAL;
    for (i = 0; i < ZGPU_CHANNELS; ++i) {
        if (!ipc->chans[i].used) {
            ipc->chans[i].used = 1;
            ipc->chans[i].cmd.head = ipc->chans[i].cmd.tail = 0;
            ipc->chans[i].resp.head = ipc->chans[i].resp.tail = 0;
            return i;
        }
    }
    return -ZD_EOVERFLOW;
}

struct zgpu_chan *zgpu_chan_get(struct zgpu_ipc *ipc, int id) {
    if (!ipc || id < 0 || id >= ZGPU_CHANNELS || !ipc->chans[id].used)
        return NULL;
    return &ipc->chans[id];
}

uint32_t zgpu_ring_pending(const struct zgpu_ring *r) {
    if (!r || r->head < r->tail)
        return 0;
    return r->head - r->tail;
}

static void ring_copy_out(const struct zgpu_ring *r, uint32_t off,
                          void *dst, uint32_t n) {
    uint8_t *o = dst;
    uint32_t i = ring_idx(off);
    uint32_t chunk = ZGPU_RING_BYTES - i;
    if (chunk > n)
        chunk = n;
    zd_memcpy(o, r->data + i, chunk);
    if (n > chunk)
        zd_memcpy(o + chunk, r->data, n - chunk);
}

static void ring_copy_in(struct zgpu_ring *r, uint32_t off,
                         const void *src, uint32_t n) {
    const uint8_t *in = src;
    uint32_t i = ring_idx(off);
    uint32_t chunk = ZGPU_RING_BYTES - i;
    if (chunk > n)
        chunk = n;
    zd_memcpy(r->data + i, in, chunk);
    if (n > chunk)
        zd_memcpy(r->data, in + chunk, n - chunk);
}

int zgpu_ring_push(struct zgpu_ring *r, uint32_t type, const void *val,
                   uint32_t len) {
    uint32_t need, pending, hdr[2];
    if (!r || (len && !val) || len > ZGPU_TLV_MAX)
        return -ZD_EINVAL;
    need = ZGPU_TLV_HDR + len;
    pending = zgpu_ring_pending(r);
    if (pending + need >= ZGPU_RING_BYTES)
        return -ZD_ENOSPC;
    hdr[0] = type;
    hdr[1] = len;
    ring_copy_in(r, r->head, hdr, ZGPU_TLV_HDR);
    if (len)
        ring_copy_in(r, r->head + ZGPU_TLV_HDR, val, len);
    r->head += need;
    return 0;
}

int zgpu_ring_peek(struct zgpu_ring *r, uint32_t *type, const void **val,
                   uint32_t *len) {
    uint32_t hdr[2], pending;
    if (!r || !type || !val || !len)
        return -ZD_EINVAL;
    pending = zgpu_ring_pending(r);
    if (pending == 0)
        return -ZD_ENOENT;
    if (pending < ZGPU_TLV_HDR)
        return -ZD_EINVAL; /* truncated header */
    ring_copy_out(r, r->tail, hdr, ZGPU_TLV_HDR);
    if (hdr[1] > ZGPU_TLV_MAX ||
        pending < ZGPU_TLV_HDR + hdr[1])
        return -ZD_EINVAL; /* declared length overruns the stream */
    *type = hdr[0];
    *len = hdr[1];
    if (hdr[1]) {
        ring_copy_out(r, r->tail + ZGPU_TLV_HDR, r->scratch, hdr[1]);
        *val = r->scratch;
    } else {
        *val = NULL;
    }
    return 0;
}

int zgpu_ring_commit(struct zgpu_ring *r) {
    uint32_t hdr[2], pending;
    if (!r)
        return -ZD_EINVAL;
    pending = zgpu_ring_pending(r);
    if (pending < ZGPU_TLV_HDR)
        return -ZD_EINVAL;
    ring_copy_out(r, r->tail, hdr, ZGPU_TLV_HDR);
    if (pending < ZGPU_TLV_HDR + hdr[1])
        return -ZD_EINVAL;
    r->tail += ZGPU_TLV_HDR + hdr[1];
    return 0;
}
