#include "znextgen_core.h"

static uint16_t rd_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static int is_pow2(uint32_t v)
{
    return (v != 0U && (v & (v - 1U)) == 0U) ? 1 : 0;
}

/* ---- 1. io_uring-Style Async SQ/CQ Ring ---- */

int zring_init(struct zring_ctx *ctx, struct zring_sqe *sq,
               struct zring_cqe *cq, uint32_t cap_pow2)
{
    if (!ctx || !sq || !cq || !is_pow2(cap_pow2) || cap_pow2 < 2U) {
        return -1;
    }
    ctx->sq = sq;
    ctx->cq = cq;
    ctx->mask = cap_pow2 - 1U;
    ctx->sq_head = 0U;
    ctx->sq_tail = 0U;
    ctx->cq_head = 0U;
    ctx->cq_tail = 0U;
    ctx->submitted = 0U;
    ctx->completed = 0U;
    return 0;
}

int zring_submit(struct zring_ctx *ctx, const struct zring_sqe *sqe)
{
    if (!ctx || !ctx->sq || !sqe) return -1;
    if ((ctx->sq_tail - ctx->sq_head) > ctx->mask) return -1; /* Full */
    ctx->sq[ctx->sq_tail & ctx->mask] = *sqe;
    ctx->sq_tail++;
    ctx->submitted++;
    return 0;
}

int zring_pop_sqe(struct zring_ctx *ctx, struct zring_sqe *out)
{
    if (!ctx || !ctx->sq || !out || ctx->sq_head == ctx->sq_tail) return -1;
    *out = ctx->sq[ctx->sq_head & ctx->mask];
    ctx->sq_head++;
    return 0;
}

int zring_push_cqe(struct zring_ctx *ctx, uint64_t user_data, int32_t res)
{
    uint32_t idx;
    if (!ctx || !ctx->cq) return -1;
    if ((ctx->cq_tail - ctx->cq_head) > ctx->mask) return -1;
    idx = ctx->cq_tail & ctx->mask;
    ctx->cq[idx].user_data = user_data;
    ctx->cq[idx].res = res;
    ctx->cq[idx].flags = 0U;
    ctx->cq_tail++;
    ctx->completed++;
    return 0;
}

int zring_poll_cqe(struct zring_ctx *ctx, struct zring_cqe *out)
{
    if (!ctx || !ctx->cq || !out || ctx->cq_head == ctx->cq_tail) return -1;
    *out = ctx->cq[ctx->cq_head & ctx->mask];
    ctx->cq_head++;
    return 0;
}

/* ---- 2. Verifier-Proven eBPF-Style Packet/Event Filter VM ---- */

int zbpf_verify(const struct zbpf_insn *prog, uint32_t count)
{
    uint32_t i;
    int saw_ret = 0;
    if (!prog || count == 0U || count > ZBPF_MAX_INSNS) {
        return -1;
    }
    for (i = 0U; i < count; ++i) {
        const struct zbpf_insn *in = &prog[i];
        if (in->dst > 3U) {
            return -1;
        }
        switch (in->op) {
        case ZBPF_LD_B:
        case ZBPF_LD_H:
        case ZBPF_LD_W:
        case ZBPF_MOV_IMM:
        case ZBPF_ADD_IMM:
        case ZBPF_AND_IMM:
            break;
        case ZBPF_JEQ_JMP:
        case ZBPF_JGT_JMP:
            /* Strictly forward-only jumps guarantee termination (no loops). */
            if (in->jt == 0U || (i + 1U + (uint32_t)in->jt) >= count) {
                return -1;
            }
            break;
        case ZBPF_RET_R0:
        case ZBPF_RET_IMM:
            saw_ret = 1;
            break;
        default:
            return -1;
        }
    }
    return saw_ret ? 0 : -1;
}

int64_t zbpf_exec(const struct zbpf_insn *prog, uint32_t count,
                  const uint8_t *pkt, uint32_t pkt_len)
{
    uint32_t r[4] = {0U, 0U, 0U, 0U};
    uint32_t pc = 0U;
    if (zbpf_verify(prog, count) != 0) {
        return -1;
    }
    while (pc < count) {
        const struct zbpf_insn *in = &prog[pc];
        switch (in->op) {
        case ZBPF_LD_B:
            if (!pkt || in->imm >= pkt_len) return -1;
            r[0] = (uint32_t)pkt[in->imm];
            break;
        case ZBPF_LD_H:
            if (!pkt || in->imm + 2U > pkt_len || in->imm + 2U < in->imm) return -1;
            r[0] = (uint32_t)rd_be16(pkt + in->imm);
            break;
        case ZBPF_LD_W:
            if (!pkt || in->imm + 4U > pkt_len || in->imm + 4U < in->imm) return -1;
            r[0] = rd_be32(pkt + in->imm);
            break;
        case ZBPF_MOV_IMM: r[in->dst] = in->imm; break;
        case ZBPF_ADD_IMM: r[in->dst] += in->imm; break;
        case ZBPF_AND_IMM: r[in->dst] &= in->imm; break;
        case ZBPF_JEQ_JMP:
            if (r[in->dst] == in->imm) { pc += (uint32_t)in->jt; }
            break;
        case ZBPF_JGT_JMP:
            if (r[in->dst] > in->imm) { pc += (uint32_t)in->jt; }
            break;
        case ZBPF_RET_R0:  return (int64_t)r[0];
        case ZBPF_RET_IMM: return (int64_t)in->imm;
        default:           return -1;
        }
        pc++;
    }
    return -1;
}

/* ---- 3. Capability-Sandboxed Portable App VM (ZAPP) ---- */

int zapp_run_sandboxed(const struct zbpf_insn *prog, uint32_t count,
                       uint32_t granted_caps, uint32_t required_caps,
                       uint32_t max_fuel, struct zapp_result *out)
{
    uint32_t r[4] = {0U, 0U, 0U, 0U};
    uint32_t pc = 0U, fuel = 0U;
    if (!out) return -1;
    out->exit_code = -1;
    out->fuel_used = 0U;
    out->faulted = 0U;
    out->cap_denied = 0U;
    out->reserved = 0U;

    if ((granted_caps & required_caps) != required_caps) {
        out->cap_denied = 1U;
        return -1;
    }
    if (zbpf_verify(prog, count) != 0) {
        out->faulted = 1U;
        return -1;
    }
    while (pc < count) {
        const struct zbpf_insn *in = &prog[pc];
        if (fuel >= max_fuel) {
            out->faulted = 1U;
            out->fuel_used = fuel;
            return -1;
        }
        fuel++;
        switch (in->op) {
        case ZBPF_MOV_IMM: r[in->dst] = in->imm; break;
        case ZBPF_ADD_IMM: r[in->dst] += in->imm; break;
        case ZBPF_AND_IMM: r[in->dst] &= in->imm; break;
        case ZBPF_JEQ_JMP:
            if (r[in->dst] == in->imm) { pc += (uint32_t)in->jt; }
            break;
        case ZBPF_JGT_JMP:
            if (r[in->dst] > in->imm) { pc += (uint32_t)in->jt; }
            break;
        case ZBPF_RET_R0:
            out->exit_code = (int32_t)r[0];
            out->fuel_used = fuel;
            return 0;
        case ZBPF_RET_IMM:
            out->exit_code = (int32_t)in->imm;
            out->fuel_used = fuel;
            return 0;
        default:
            /* Packet loads denied in unprivileged ZAPP sandbox. */
            out->cap_denied = 1U;
            out->fuel_used = fuel;
            return -1;
        }
        pc++;
    }
    out->faulted = 1U;
    out->fuel_used = fuel;
    return -1;
}

/* ---- 4. Scan-Resistant ARC-Like Cache Policy ---- */

void zarc_init(struct zarc_policy *arc, uint32_t cap)
{
    if (!arc) return;
    arc->cap = (cap < 2U) ? 2U : cap;
    arc->t1_len = 0U;
    arc->t2_len = 0U;
    arc->target_p = arc->cap / 2U;
    arc->hits_t1 = 0U;
    arc->hits_t2 = 0U;
    arc->misses = 0U;
    arc->scan_evicts = 0U;
}

int zarc_on_access(struct zarc_policy *arc, int in_t1, int in_t2,
                   int ghost_b1, int ghost_b2)
{
    if (!arc) return 0;
    if (in_t2) {
        arc->hits_t2++;
        return 0;
    }
    if (in_t1) {
        arc->hits_t1++;
        if (arc->t1_len > 0U) {
            arc->t1_len--;
            if (arc->t2_len < arc->cap) arc->t2_len++;
        }
        return 0;
    }
    arc->misses++;
    if (ghost_b1 && arc->target_p < arc->cap) {
        arc->target_p++;
    } else if (ghost_b2 && arc->target_p > 0U) {
        arc->target_p--;
    }
    /* Evict from T1 first when T1 exceeds target_p (protects hot T2 set). */
    if ((arc->t1_len + arc->t2_len) >= arc->cap) {
        if (arc->t1_len > 0U && (arc->t1_len > arc->target_p || arc->t2_len == 0U)) {
            arc->t1_len--;
            arc->scan_evicts++;
            arc->t1_len++; /* New item enters T1 */
            return 1;
        }
        if (arc->t2_len > 0U) {
            arc->t2_len--;
            arc->t1_len++;
            return 2;
        }
    }
    arc->t1_len++;
    return 0;
}

/* ---- 5. Extreme -O2 Hot-Paths: Slicing-by-8 CRC32C LUT & Unrolled 64b Fill ---- */

static uint32_t g_crc32c_lut[8][256];
static uint8_t  g_crc32c_ready = 0U;

static void crc32c_init_lut(void)
{
    uint32_t i, j;
    for (i = 0U; i < 256U; ++i) {
        uint32_t c = i;
        for (j = 0U; j < 8U; ++j) {
            c = (c & 1U) ? ((c >> 1) ^ 0x82F63B78U) : (c >> 1);
        }
        g_crc32c_lut[0][i] = c;
    }
    for (j = 1U; j < 8U; ++j) {
        for (i = 0U; i < 256U; ++i) {
            uint32_t prev = g_crc32c_lut[j - 1U][i];
            g_crc32c_lut[j][i] = (prev >> 8) ^ g_crc32c_lut[0][prev & 0xFFU];
        }
    }
    g_crc32c_ready = 1U;
}

static inline uint32_t load_le32_safe(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint32_t zcrc32c_fast(const uint8_t *data, uint32_t len, uint32_t seed)
{
    uint32_t c = ~seed;
    uint32_t i = 0U;
    if (!data) return seed;
    if (!g_crc32c_ready) {
        crc32c_init_lut();
    }
    /* Pure-integer slicing-by-8 (zero SIMD, zero UB, ~5-7x faster than 1B/iter). */
    while (len - i >= 8U) {
        uint32_t lo = c ^ load_le32_safe(data + i);
        uint32_t hi = load_le32_safe(data + i + 4U);
        c = g_crc32c_lut[7][ lo        & 0xFFU] ^
            g_crc32c_lut[6][(lo >> 8)  & 0xFFU] ^
            g_crc32c_lut[5][(lo >> 16) & 0xFFU] ^
            g_crc32c_lut[4][(lo >> 24) & 0xFFU] ^
            g_crc32c_lut[3][ hi        & 0xFFU] ^
            g_crc32c_lut[2][(hi >> 8)  & 0xFFU] ^
            g_crc32c_lut[1][(hi >> 16) & 0xFFU] ^
            g_crc32c_lut[0][(hi >> 24) & 0xFFU];
        i += 8U;
    }
    while (i < len) {
        c = g_crc32c_lut[0][(c ^ (uint32_t)data[i]) & 0xFFU] ^ (c >> 8);
        ++i;
    }
    return ~c;
}

void zfb_fill_xrgb_fast64(uint32_t *dst, uint32_t count_px, uint32_t xrgb)
{
    uint64_t pair;
    uint64_t *d64;
    uint32_t pairs, i = 0U;
    if (!dst || count_px == 0U) return;
    if (((uintptr_t)dst & 7U) != 0U) {
        *dst++ = xrgb;
        count_px--;
    }
    pair = (uint64_t)xrgb | ((uint64_t)xrgb << 32);
    d64 = (uint64_t *)(void *)dst;
    pairs = count_px >> 1;
    while (pairs - i >= 4U) {
        d64[i]      = pair;
        d64[i + 1U] = pair;
        d64[i + 2U] = pair;
        d64[i + 3U] = pair;
        i += 4U;
    }
    for (; i < pairs; ++i) {
        d64[i] = pair;
    }
    if (count_px & 1U) {
        dst[pairs * 2U] = xrgb;
    }
}

/* ---- 6. Exclusive Low-Latency Stereo Audio Ring ---- */

int zaud_ll_init(struct zaud_ll_ring *r, int16_t *buf_lr, uint32_t cap_frames_pow2)
{
    if (!r || !buf_lr || !is_pow2(cap_frames_pow2) || cap_frames_pow2 < 2U) {
        return -1;
    }
    r->buf_lr = buf_lr;
    r->mask_frames = cap_frames_pow2 - 1U;
    r->rd = 0U;
    r->wr = 0U;
    r->underruns = 0U;
    r->overruns = 0U;
    return 0;
}

uint32_t zaud_ll_write(struct zaud_ll_ring *r, const int16_t *in_lr, uint32_t frames)
{
    uint32_t cap, avail, space, n, i;
    if (!r || !r->buf_lr || !in_lr) return 0U;
    cap = r->mask_frames + 1U;
    avail = r->wr - r->rd;
    space = (avail >= cap) ? 0U : (cap - avail);
    n = (frames > space) ? space : frames;
    if (n < frames) r->overruns++;
    for (i = 0U; i < n; ++i) {
        uint32_t idx = (r->wr + i) & r->mask_frames;
        r->buf_lr[idx * 2U]      = in_lr[i * 2U];
        r->buf_lr[idx * 2U + 1U] = in_lr[i * 2U + 1U];
    }
    r->wr += n;
    return n;
}

uint32_t zaud_ll_read(struct zaud_ll_ring *r, int16_t *out_lr, uint32_t frames)
{
    uint32_t avail, n, i;
    if (!r || !r->buf_lr || !out_lr) return 0U;
    avail = r->wr - r->rd;
    n = (frames > avail) ? avail : frames;
    if (n < frames) r->underruns++;
    for (i = 0U; i < n; ++i) {
        uint32_t idx = (r->rd + i) & r->mask_frames;
        out_lr[i * 2U]      = r->buf_lr[idx * 2U];
        out_lr[i * 2U + 1U] = r->buf_lr[idx * 2U + 1U];
    }
    for (i = n; i < frames; ++i) {
        out_lr[i * 2U]      = 0;
        out_lr[i * 2U + 1U] = 0;
    }
    r->rd += n;
    return n;
}
