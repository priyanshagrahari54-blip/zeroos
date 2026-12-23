/* GPU command record and replay (Sprint 5 section 6).  See zgpu_proc.h for the
 * record format. */

#include <zeroos/desktop/zgpu_proc.h>

#define REC_MAGIC0 'Z'
#define REC_MAGIC1 'G'
#define REC_MAGIC2 'P'
#define REC_MAGIC3 '1'

/* Number of words an op uses, or 0 for an unknown op. */
static uint32_t op_words(uint32_t op) {
    switch (op) {
    case ZGPU_OP_WRITE: return 4;
    case ZGPU_OP_COPY: return 5;
    case ZGPU_OP_DISPATCH: return 12;
    case ZGPU_OP_DESTROY: return 1;
    case ZGPU_OP_FENCE: return 1;
    default: return 0;
    }
}

static void put16(uint8_t *d, uint32_t v) {
    d[0] = (uint8_t)v;
    d[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *d, uint32_t v) {
    d[0] = (uint8_t)v;
    d[1] = (uint8_t)(v >> 8);
    d[2] = (uint8_t)(v >> 16);
    d[3] = (uint8_t)(v >> 24);
}

static uint32_t get16(const uint8_t *d) {
    return (uint32_t)d[0] | ((uint32_t)d[1] << 8);
}

static uint32_t get32(const uint8_t *d) {
    return (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
}

static uint32_t checksum(const uint8_t *d, size_t n) {
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < n; ++i) {
        h ^= d[i];
        h *= 16777619u;
    }
    return h;
}

int zgpu_rec_encode(uint8_t rec[ZGPU_REC_SIZE], uint32_t seq, const struct zgpu_op *op) {
    uint32_t n, i;
    if (!rec || !op)
        return -ZD_EINVAL;
    n = op_words(op->op);
    if (n == 0)
        return -ZD_EINVAL;
    for (i = n; i < ZGPU_REC_WORDS; ++i)
        if (op->w[i] != 0)
            return -ZD_EINVAL;
    zd_memset(rec, 0, ZGPU_REC_SIZE);
    rec[0] = REC_MAGIC0;
    rec[1] = REC_MAGIC1;
    rec[2] = REC_MAGIC2;
    rec[3] = REC_MAGIC3;
    put16(rec + 4, ZGPU_REC_VERSION);
    put16(rec + 6, op->op);
    put32(rec + 8, seq);
    for (i = 0; i < ZGPU_REC_WORDS; ++i)
        put32(rec + 12 + 4 * i, op->w[i]);
    put32(rec + 60, checksum(rec, 60));
    return 0;
}

int zgpu_rec_decode(const uint8_t rec[ZGPU_REC_SIZE], uint32_t expect_seq, struct zgpu_op *out) {
    uint32_t n, i, op;
    struct zgpu_op o;
    if (!rec || !out)
        return -ZD_EINVAL;
    if (rec[0] != REC_MAGIC0 || rec[1] != REC_MAGIC1 || rec[2] != REC_MAGIC2 || rec[3] != REC_MAGIC3)
        return -ZD_EINVAL;
    if (get16(rec + 4) != ZGPU_REC_VERSION)
        return -ZD_EINVAL;
    if (get32(rec + 60) != checksum(rec, 60))
        return -ZD_EINVAL;
    op = get16(rec + 6);
    n = op_words(op);
    if (n == 0)
        return -ZD_EINVAL;
    o.op = (uint16_t)op;
    o.seq = get32(rec + 8);
    if (o.seq != expect_seq)
        return -ZD_EINVAL;
    for (i = 0; i < ZGPU_REC_WORDS; ++i) {
        o.w[i] = get32(rec + 12 + 4 * i);
        if (i >= n && o.w[i] != 0)
            return -ZD_EINVAL;
    }
    *out = o;
    return 0;
}

int zgpu_proc_init(struct zgpu_proc *p) {
    struct zwgpu_adapter a;
    int r;
    if (!p)
        return -ZD_EINVAL;
    zd_memset(p, 0, sizeof(*p));
    r = zwgpu_request_adapter(&a);
    if (r)
        return r;
    r = zwgpu_device_init(&p->dev, &a);
    if (r)
        return r;
    p->next_seq = 1;
    p->batch_seq = 1;
    p->next_fence = 1;
    return 0;
}

/* The slot a handle names, or NULL.  Replay accepts a buffer whose destroy is
 * still pending (the destroy comes later in the log); recording does not. */
static struct zgpu_slot *lookup(struct zgpu_proc *p, uint32_t h, int allow_pending) {
    uint32_t k = h & 0xffu;
    struct zgpu_slot *s;
    if (k == 0 || k > ZWGPU_MAX_BUFFERS)
        return NULL;
    s = &p->slots[k - 1];
    if (!s->used || s->gen != (h >> 8))
        return NULL;
    if (!allow_pending && s->pending_destroy)
        return NULL;
    return s;
}

int zgpu_proc_buffer_create(struct zgpu_proc *p, uint8_t *data, uint32_t size, uint32_t usage, uint32_t *handle) {
    uint32_t i, gen;
    struct zgpu_slot *s = NULL;
    int r;
    if (!p || !handle)
        return -ZD_EINVAL;
    for (i = 0; i < ZWGPU_MAX_BUFFERS; ++i) {
        if (!p->slots[i].used) {
            s = &p->slots[i];
            break;
        }
    }
    if (!s)
        return -ZD_ENOSPC;
    gen = (s->gen + 1u) & 0xffffffu;
    if (gen == 0)
        gen = 1;
    r = zwgpu_buffer_create(&p->dev, &s->buf, data, size, usage, 0);
    if (r)
        return r;
    s->gen = gen;
    s->used = 1;
    s->pending_destroy = 0;
    *handle = (gen << 8) | (i + 1u);
    return 0;
}

int zgpu_proc_program_create(struct zgpu_proc *p, const char *src, size_t len, uint32_t *id,
                             struct zwgpu_wgsl_error *err) {
    uint32_t i;
    int r;
    if (!p || !src || !id || !err)
        return -ZD_EINVAL;
    for (i = 0; i < ZGPU_MAX_PROGS; ++i)
        if (!p->prog_used[i])
            break;
    if (i == ZGPU_MAX_PROGS)
        return -ZD_ENOSPC;
    r = zwgpu_wgsl_compile(&p->progs[i], src, len, err);
    if (r)
        return r;
    p->prog_used[i] = 1;
    *id = i;
    return 0;
}

/* Appends one record.  The caller has checked capacity. */
static int push(struct zgpu_proc *p, uint16_t op, const uint32_t *w, uint32_t nw) {
    struct zgpu_op o;
    uint32_t i;
    int r;
    if (p->nrec >= ZGPU_MAX_RECS)
        return -ZD_ENOSPC;
    if (p->next_seq == 0)
        return -ZD_EOVERFLOW;
    zd_memset(&o, 0, sizeof(o));
    o.op = op;
    for (i = 0; i < nw; ++i)
        o.w[i] = w[i];
    r = zgpu_rec_encode(p->rec[p->nrec], p->next_seq, &o);
    if (r)
        return r;
    p->nrec++;
    p->next_seq++;
    return 0;
}

int zgpu_proc_write(struct zgpu_proc *p, uint32_t buf, uint32_t offset, const uint8_t *src, uint32_t len) {
    uint32_t w[4];
    int r;
    if (!p || !src || !lookup(p, buf, 0))
        return -ZD_EINVAL;
    if (len == 0 || len % ZWGPU_ALIGN != 0 || offset % ZWGPU_ALIGN != 0)
        return -ZD_EINVAL;
    if (p->nrec >= ZGPU_MAX_RECS)
        return -ZD_ENOSPC;
    if (len > ZGPU_BLOB_BYTES - p->blob_used)
        return -ZD_ENOSPC;
    w[0] = buf;
    w[1] = offset;
    w[2] = p->blob_used;
    w[3] = len;
    r = push(p, ZGPU_OP_WRITE, w, 4);
    if (r)
        return r;
    zd_memcpy(p->blob + p->blob_used, src, len);
    p->blob_used += len;
    return 0;
}

int zgpu_proc_copy(struct zgpu_proc *p, uint32_t src, uint32_t soff, uint32_t dst, uint32_t doff, uint32_t len) {
    uint32_t w[5];
    if (!p || !lookup(p, src, 0) || !lookup(p, dst, 0) || src == dst)
        return -ZD_EINVAL;
    if (len == 0 || len % ZWGPU_ALIGN || soff % ZWGPU_ALIGN || doff % ZWGPU_ALIGN)
        return -ZD_EINVAL;
    w[0] = src;
    w[1] = soff;
    w[2] = dst;
    w[3] = doff;
    w[4] = len;
    return push(p, ZGPU_OP_COPY, w, 5);
}

int zgpu_proc_dispatch(struct zgpu_proc *p, uint32_t prog, uint32_t gx, uint32_t gy, uint32_t gz,
                       const uint32_t *bufs, uint32_t nbufs) {
    uint32_t w[12], i;
    if (!p || prog >= ZGPU_MAX_PROGS || !p->prog_used[prog])
        return -ZD_EINVAL;
    if (nbufs != p->progs[prog].nbind || nbufs > ZWGPU_WGSL_MAX_BINDINGS)
        return -ZD_EINVAL;
    if (nbufs && !bufs)
        return -ZD_EINVAL;
    for (i = 0; i < nbufs; ++i)
        if (!lookup(p, bufs[i], 0))
            return -ZD_EINVAL;
    zd_memset(w, 0, sizeof(w));
    w[0] = prog;
    w[1] = gx;
    w[2] = gy;
    w[3] = gz;
    for (i = 0; i < nbufs; ++i)
        w[4 + i] = bufs[i];
    return push(p, ZGPU_OP_DISPATCH, w, 12);
}

int zgpu_proc_destroy(struct zgpu_proc *p, uint32_t buf) {
    uint32_t w[1];
    struct zgpu_slot *s;
    int r;
    if (!p || !(s = lookup(p, buf, 0)))
        return -ZD_EINVAL;
    w[0] = buf;
    r = push(p, ZGPU_OP_DESTROY, w, 1);
    if (r)
        return r;
    s->pending_destroy = 1;
    return 0;
}

int zgpu_proc_fence(struct zgpu_proc *p, uint32_t *value) {
    uint32_t w[1], k;
    int r;
    if (!p || !value)
        return -ZD_EINVAL;
    if (p->next_fence == 0)
        return -ZD_EOVERFLOW;
    k = p->next_fence % ZGPU_FENCE_RING;
    if (p->fence_state[k] == ZGPU_FENCE_PENDING)
        return -ZD_ENOSPC;
    w[0] = p->next_fence;
    r = push(p, ZGPU_OP_FENCE, w, 1);
    if (r)
        return r;
    p->fence_state[k] = ZGPU_FENCE_PENDING;
    p->fence_value[k] = p->next_fence;
    *value = p->next_fence;
    p->next_fence++;
    return 0;
}

/* Replays one decoded record.  Every check here repeats the immediate API. */
static int replay_one(struct zgpu_proc *p, const struct zgpu_op *o) {
    struct zgpu_slot *s, *d;
    switch (o->op) {
    case ZGPU_OP_WRITE:
        s = lookup(p, o->w[0], 1);
        if (!s)
            return -ZD_EINVAL;
        if (o->w[2] > p->blob_used || o->w[3] > p->blob_used - o->w[2])
            return -ZD_EINVAL;
        return zwgpu_queue_write(&p->dev, &s->buf, o->w[1], p->blob + o->w[2], o->w[3]);
    case ZGPU_OP_COPY:
        s = lookup(p, o->w[0], 1);
        d = lookup(p, o->w[2], 1);
        if (!s || !d)
            return -ZD_EINVAL;
        return zwgpu_buffer_copy(&p->dev, &s->buf, o->w[1], &d->buf, o->w[3], o->w[4]);
    case ZGPU_OP_DISPATCH: {
        struct zwgpu_wgsl_prog *pr;
        struct zwgpu_wgsl_bind binds[ZWGPU_WGSL_MAX_BINDINGS];
        uint32_t i, j, nb;
        if (o->w[0] >= ZGPU_MAX_PROGS || !p->prog_used[o->w[0]])
            return -ZD_EINVAL;
        pr = &p->progs[o->w[0]];
        nb = pr->nbind;
        for (i = 0; i < nb; ++i) {
            struct zgpu_slot *b = lookup(p, o->w[4 + i], 1);
            if (!b || !(b->buf.usage & ZWGPU_USAGE_STORAGE))
                return -ZD_EINVAL;
            if (b->buf.map_state != ZWGPU_UNMAPPED)
                return -ZD_ESTATE;
            /* a writable binding may not alias another binding of the same buffer */
            for (j = 0; j < i; ++j) {
                if (o->w[4 + j] == o->w[4 + i] && (!pr->bind[i].read_only || !pr->bind[j].read_only))
                    return -ZD_EINVAL;
            }
            binds[i].group = pr->bind[i].group;
            binds[i].binding = pr->bind[i].binding;
            binds[i].data = b->buf.data;
            binds[i].size = b->buf.size;
        }
        return zwgpu_wgsl_dispatch(pr, binds, nb, o->w[1], o->w[2], o->w[3]);
    }
    case ZGPU_OP_DESTROY: {
        int r;
        s = lookup(p, o->w[0], 1);
        if (!s)
            return -ZD_EINVAL;
        r = zwgpu_buffer_destroy(&p->dev, &s->buf);
        if (r)
            return r;
        s->used = 0;
        s->pending_destroy = 0;
        return 0;
    }
    case ZGPU_OP_FENCE: {
        uint32_t k = o->w[0] % ZGPU_FENCE_RING;
        p->fence_state[k] = ZGPU_FENCE_DONE;
        p->fence_value[k] = o->w[0];
        return 0;
    }
    default:
        return -ZD_EINVAL;
    }
}

/* Resets the batch after a submit or a failure. */
static void batch_reset(struct zgpu_proc *p) {
    p->nrec = 0;
    p->nreplayed = 0;
    p->blob_used = 0;
    p->batch_seq = p->next_seq;
}

int zgpu_proc_submit(struct zgpu_proc *p) {
    uint32_t i;
    int r = 0;
    if (!p)
        return -ZD_EINVAL;
    for (i = p->nreplayed; i < p->nrec; ++i) {
        struct zgpu_op o;
        r = zgpu_rec_decode(p->rec[i], p->batch_seq + i, &o);
        if (r == 0)
            r = replay_one(p, &o);
        if (r) {
            uint32_t j;
            p->last_error = r;
            p->last_seq = p->batch_seq + i;
            /* the rest of the batch never runs: its fences fail and its
             * pending destroys are cancelled */
            for (j = i; j < p->nrec; ++j) {
                struct zgpu_op t;
                if (zgpu_rec_decode(p->rec[j], p->batch_seq + j, &t))
                    continue;
                if (t.op == ZGPU_OP_FENCE) {
                    uint32_t k = t.w[0] % ZGPU_FENCE_RING;
                    if (p->fence_value[k] == t.w[0])
                        p->fence_state[k] = ZGPU_FENCE_FAILED;
                } else if (t.op == ZGPU_OP_DESTROY) {
                    struct zgpu_slot *s = lookup(p, t.w[0], 1);
                    if (s)
                        s->pending_destroy = 0;
                }
            }
            batch_reset(p);
            return r;
        }
        p->nreplayed = i + 1;
    }
    batch_reset(p);
    return 0;
}

int zgpu_proc_fence_status(const struct zgpu_proc *p, uint32_t value) {
    uint32_t k;
    if (!p || value == 0 || value >= p->next_fence)
        return -ZD_EINVAL;
    k = value % ZGPU_FENCE_RING;
    if (p->fence_value[k] != value)
        return -ZD_EOVERFLOW;
    return p->fence_state[k];
}

int zgpu_proc_fence_wait(struct zgpu_proc *p, uint32_t value) {
    int st = zgpu_proc_fence_status(p, value);
    if (st < 0)
        return st;
    if (st == ZGPU_FENCE_PENDING) {
        zgpu_proc_submit(p);
        st = zgpu_proc_fence_status(p, value);
        if (st < 0)
            return st;
    }
    if (st == ZGPU_FENCE_DONE)
        return 0;
    return -ZD_ESTATE;
}

int zgpu_proc_buffer_data(struct zgpu_proc *p, uint32_t buf, uint8_t **out) {
    struct zgpu_slot *s;
    if (!p || !out || !(s = lookup(p, buf, 0)))
        return -ZD_EINVAL;
    if (p->nrec != 0)
        return -ZD_ESTATE;
    *out = s->buf.data;
    return 0;
}
