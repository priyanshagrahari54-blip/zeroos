#ifndef ZEROOS_ZNEXTGEN_CORE_H
#define ZEROOS_ZNEXTGEN_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS 60th Core — Next-Gen OS Tech & Extreme -O2 Optimizations
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 *
 *   1. io_uring-style Lock-Free Async SQ/CQ Ring (zero-syscall batched I/O).
 *   2. Verifier-proven eBPF-style Kernel Filter VM (forward-only jumps,
 *      guaranteed termination, zero crash surface).
 *   3. Capability-Sandboxed Portable App VM (ZAPP bytecode + fuel limit —
 *      honest modern alternative to Win32 DLLs; does NOT fake .exe/DX12).
 *   4. Scan-Resistant ARC-like Cache Policy (T1 recent vs T2 frequent —
 *      beats LRU thrashing on 2 GB DDR3 RAM).
 *   5. Extreme -O2 Hot-Paths: 256-entry Castagnoli CRC32C LUT & 64-bit
 *      word-stride dual-pixel XRGB framebuffer fast-fill.
 *   6. Exclusive Low-Latency Stereo Audio Ring (lock-free, underrun-counted).
 * ============================================================================ */

/* ---- 1. io_uring-Style Async SQ/CQ Ring ---- */

#define ZRING_OP_NOP    0U
#define ZRING_OP_READ   1U
#define ZRING_OP_WRITE  2U
#define ZRING_OP_FSYNC  3U
#define ZRING_OP_NET_RX 4U
#define ZRING_OP_NET_TX 5U

struct zring_sqe {
    uint8_t  op;
    uint8_t  flags;
    uint16_t fd;
    uint32_t len;
    uint64_t offset;
    uint64_t user_data;
};

struct zring_cqe {
    uint64_t user_data;
    int32_t  res;
    uint32_t flags;
};

struct zring_ctx {
    struct zring_sqe *sq;
    struct zring_cqe *cq;
    uint32_t mask;        /* cap - 1 (power of 2) */
    uint32_t sq_head;
    uint32_t sq_tail;
    uint32_t cq_head;
    uint32_t cq_tail;
    uint32_t submitted;
    uint32_t completed;
};

int zring_init(struct zring_ctx *ctx, struct zring_sqe *sq,
               struct zring_cqe *cq, uint32_t cap_pow2);
int zring_submit(struct zring_ctx *ctx, const struct zring_sqe *sqe);
int zring_pop_sqe(struct zring_ctx *ctx, struct zring_sqe *out);
int zring_push_cqe(struct zring_ctx *ctx, uint64_t user_data, int32_t res);
int zring_poll_cqe(struct zring_ctx *ctx, struct zring_cqe *out);

/* ---- 2. Verifier-Proven eBPF-Style Packet/Event Filter VM ---- */

enum zbpf_op {
    ZBPF_LD_B = 1,   /* R0 = pkt[imm] (u8) */
    ZBPF_LD_H,       /* R0 = be16(pkt + imm) */
    ZBPF_LD_W,       /* R0 = be32(pkt + imm) */
    ZBPF_MOV_IMM,    /* R[dst] = imm */
    ZBPF_ADD_IMM,    /* R[dst] += imm */
    ZBPF_AND_IMM,    /* R[dst] &= imm */
    ZBPF_JEQ_JMP,    /* if R[dst] == imm pc += jt */
    ZBPF_JGT_JMP,    /* if R[dst] > imm pc += jt */
    ZBPF_RET_R0,     /* return R0 */
    ZBPF_RET_IMM     /* return imm */
};

struct zbpf_insn {
    uint8_t  op;
    uint8_t  dst;    /* 0..3 */
    uint8_t  jt;     /* forward jump offset >= 1 */
    uint8_t  pad;
    uint32_t imm;
};

#define ZBPF_MAX_INSNS 64U

/* Static verifier: guarantees forward-only jumps, valid regs, bounded RET. */
int zbpf_verify(const struct zbpf_insn *prog, uint32_t count);
/* Executes verified filter on pkt[0..pkt_len). Returns action code or -1. */
int64_t zbpf_exec(const struct zbpf_insn *prog, uint32_t count,
                  const uint8_t *pkt, uint32_t pkt_len);

/* ---- 3. Capability-Sandboxed Portable App VM (ZAPP) ---- */

#define ZAPP_CAP_DISPLAY (1U << 0)
#define ZAPP_CAP_AUDIO   (1U << 1)
#define ZAPP_CAP_NET     (1U << 2)
#define ZAPP_CAP_FS      (1U << 3)

struct zapp_result {
    int32_t  exit_code;
    uint32_t fuel_used;
    uint8_t  faulted;
    uint8_t  cap_denied;
    uint16_t reserved;
};

/* Runs a tiny capability-checked register program with strict fuel cap. */
int zapp_run_sandboxed(const struct zbpf_insn *prog, uint32_t count,
                       uint32_t granted_caps, uint32_t required_caps,
                       uint32_t max_fuel, struct zapp_result *out);

/* ---- 4. Scan-Resistant ARC-Like Cache Policy ---- */

struct zarc_policy {
    uint32_t cap;
    uint32_t t1_len;    /* Recent (seen once — protects against scan bursts) */
    uint32_t t2_len;    /* Frequent (seen >= 2x — hot working set) */
    uint32_t target_p;  /* Adaptive split between T1 and T2 */
    uint32_t hits_t1;
    uint32_t hits_t2;
    uint32_t misses;
    uint32_t scan_evicts;
};

void zarc_init(struct zarc_policy *arc, uint32_t cap);
/* Notify access: was_in_t1, was_in_t2, ghost_hit_b1, ghost_hit_b2.
 * Returns 1 to evict from T1 (scan burst), 2 to evict from T2, 0 if no evict. */
int  zarc_on_access(struct zarc_policy *arc, int in_t1, int in_t2,
                    int ghost_b1, int ghost_b2);

/* ---- 5. Extreme -O2 Hot-Paths: CRC32C LUT & 64-bit Dual-Pixel Fill ---- */

uint32_t zcrc32c_fast(const uint8_t *data, uint32_t len, uint32_t seed);
void     zfb_fill_xrgb_fast64(uint32_t *dst, uint32_t count_px, uint32_t xrgb);

/* ---- 6. Exclusive Low-Latency Stereo Audio Ring ---- */

struct zaud_ll_ring {
    int16_t *buf_lr;
    uint32_t mask_frames; /* cap_frames - 1 (power of 2) */
    uint32_t rd;
    uint32_t wr;
    uint32_t underruns;
    uint32_t overruns;
};

int      zaud_ll_init(struct zaud_ll_ring *r, int16_t *buf_lr, uint32_t cap_frames_pow2);
uint32_t zaud_ll_write(struct zaud_ll_ring *r, const int16_t *in_lr, uint32_t frames);
uint32_t zaud_ll_read(struct zaud_ll_ring *r, int16_t *out_lr, uint32_t frames);

#endif /* ZEROOS_ZNEXTGEN_CORE_H */
