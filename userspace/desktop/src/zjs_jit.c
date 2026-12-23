/* ZBrowser JS engine, tier 2: baseline JIT (bytecode -> x86-64).
 *
 * Template JIT: every bytecode op maps to a short native sequence that
 * manipulates the shared value stack (j->stack).  Numeric arithmetic,
 * locals, branches and stack shuffles run inline; everything else
 * (objects, strings, globals, calls) calls engine helpers that perform
 * the exact VM semantics.  Generated code is position-independent and
 * follows the SysV ABI, so it nests freely with the interpreter.
 *
 * Register map inside generated code:
 *   r12 = struct zjs *j        r13 = &j->stack[0]
 *   r14 = stack top pointer    r15 = struct zjs_val *result
 *   rbx = frame base (index)   rax/rcx/rdx/rsi/rdi/r8-r11/xmm0 scratch
 */
#include <zeroos/desktop/zjs.h>

#include <stddef.h>

/* ---------------- hardening: W^X + blinding + layout ----------------
 * Sprint 3c (hardening pass 1, from the Sprint 2 exit criteria):
 *  - W^X: generated code is written RW, then sealed RX.  Each compiled
 *    function owns whole pages (the write cursor is page-aligned), so a
 *    page is never RWX: it is either writable (unsealed tail) or
 *    executable (sealed code).  Hosted builds use mprotect; freestanding
 *    builds no-op here and the kernel maps the pages (same contract).
 *  - constant blinding: attacker-influenced immediates (bytecode operand
 *    values, number payloads) are XOR-blinded with a per-engine key that
 *    lives in the context, never in code (JIT-spray hardening).
 *  - randomized layout: each function starts after a random INT3 pad, so
 *    code offsets vary per engine seed (misaligned CFI entries trap).
 */
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__ && defined(__linux__)
#include <sys/mman.h>
static int jit_prot(uint8_t *p, uint32_t len, int write) {
    uintptr_t start = (uintptr_t)p & ~(uintptr_t)4095u;
    uintptr_t end = ((uintptr_t)p + len + 4095u) & ~(uintptr_t)4095u;
    if (end <= start)
        return 0;
    return mprotect((void *)start, end - start,
                    write ? (PROT_READ | PROT_WRITE)
                          : (PROT_READ | PROT_EXEC));
}
#else
static int jit_prot(uint8_t *p, uint32_t len, int write) {
    (void)p;
    (void)len;
    (void)write;
    return 0;
}
#endif

/* xorshift64* - fine for layout randomization (not crypto). */
static uint64_t jit_rand(struct zjs *j) {
    uint64_t x = j->jit_rnd;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    j->jit_rnd = x;
    return x;
}

void zjs_jit_seed(struct zjs *j, uint64_t seed) {
    if (!j)
        return;
    if (!seed)
        seed = 0x9E3779B97F4A7C15ull;
    j->jit_rnd = seed;
    j->jit_blind = jit_rand(j) | 1u; /* odd, non-zero */
}

/* ---------------- assembler ---------------- */

struct asm {
    uint8_t *buf;
    uint32_t cap, len;
    int err;
};

static void a_b(struct asm *a, uint8_t b) {
    if (a->len < a->cap)
        a->buf[a->len++] = b;
    else
        a->err = 1;
}

static void a_u32(struct asm *a, uint32_t v) {
    a_b(a, (uint8_t)v);
    a_b(a, (uint8_t)(v >> 8));
    a_b(a, (uint8_t)(v >> 16));
    a_b(a, (uint8_t)(v >> 24));
}

static void a_u64(struct asm *a, uint64_t v) {
    a_u32(a, (uint32_t)v);
    a_u32(a, (uint32_t)(v >> 32));
}

/* patch a rel32 jump whose operand sits at `at` so it lands on `target`
 * (both are absolute positions in the emitted buffer) */
static void a_patch_u32(struct asm *a, uint32_t at, uint32_t target) {
    uint32_t v = target - (at + 4);
    if (at + 4 <= a->len) {
        a->buf[at] = (uint8_t)v;
        a->buf[at + 1] = (uint8_t)(v >> 8);
        a->buf[at + 2] = (uint8_t)(v >> 16);
        a->buf[at + 3] = (uint8_t)(v >> 24);
    } else {
        a->err = 1;
    }
}

/* register ids: 0=rax .. 7=rdi, 8=r8 .. 15=r15 */
static void x_shl_ri8(struct asm *a, int reg, uint8_t v);
struct jctx;
static void jctx_jump(struct jctx *c, uint32_t at, uint32_t target);

static void x_rex(struct asm *a, int w, int r, int x, int b) {
    /* REX = 0100 WRXB */
    a_b(a, (uint8_t)(0x40 | (w ? 8 : 0) | ((r >> 3) & 1 ? 4 : 0) |
                     ((x >> 3) & 1 ? 2 : 0) | ((b >> 3) & 1 ? 1 : 0)));
}

/* modrm mod=11 */
static void x_modrm_rr(struct asm *a, int reg, int rm) {
    a_b(a, (uint8_t)(0xC0 | ((reg & 7) << 3) | (rm & 7)));
}

/* mov dst, src (64-bit) */
static void x_mov_rr(struct asm *a, int dst, int src) {
    x_rex(a, 1, src, 0, dst);
    a_b(a, 0x89);
    x_modrm_rr(a, src, dst);
}

/* mov dst, imm64 */
static void x_mov_ri(struct asm *a, int dst, uint64_t imm) {
    x_rex(a, 1, 0, 0, dst);
    a_b(a, (uint8_t)(0xB8 + (dst & 7)));
    a_u64(a, imm);
}

#define OFF_SP   ((int32_t)offsetof(struct zjs, sp))
#define OFF_FRC  ((int32_t)offsetof(struct zjs, frame_count))
#define OFF_FRM  ((int32_t)offsetof(struct zjs, frames))
#define OFF_STK  ((int32_t)offsetof(struct zjs, stack))
#define OFF_BSE  ((int32_t)offsetof(struct zjs_frame, base))
#define OFF_DEOPT ((int32_t)offsetof(struct zjs, jit_deopt))
#define OFF_BLIND ((int32_t)offsetof(struct zjs, jit_blind))
#define OFF_OBJS  ((int32_t)offsetof(struct zjs, objects))
#define OFF_ARRA  ((int32_t)offsetof(struct zjs, arr_arena))
#define OFF_IC0   ((int32_t)offsetof(struct zjs, ic))
#define OFF_ICHIT ((int32_t)offsetof(struct zjs, stats) + \
                   (int32_t)offsetof(struct zjs_stats, ic_hits))
#define OFF_OUSED ((int32_t)offsetof(struct zjs_obj, used))
#define OFF_OSHAP ((int32_t)offsetof(struct zjs_obj, shape))
#define OFF_OPROP ((int32_t)offsetof(struct zjs_obj, props))
#define OFF_OARRF ((int32_t)offsetof(struct zjs_obj, arr_off))
#define OFF_OARRL ((int32_t)offsetof(struct zjs_obj, arr_len))
#define OBJ_SZ    ((int32_t)sizeof(struct zjs_obj))
#define PROP_SZ   ((int32_t)sizeof(((struct zjs_obj *)0)->props[0]))

static void x_load_r(struct asm *a, int dst, int base, int32_t disp);
static void x_addr(struct asm *a, int reg, int base, int index, int scale,
                   int32_t disp);
static void x_modrm_rr(struct asm *a, int reg, int rm);

/* xor dst, src (64-bit) */
static void x_xor_rr(struct asm *a, int dst, int src) {
    x_rex(a, 1, src, 0, dst);
    a_b(a, 0x31);
    x_modrm_rr(a, src, dst);
}

/* mov dst, imm64 with constant blinding: the raw immediate never appears
 * in the code stream (xor with the per-engine key held in the context). */
static void x_mov_ri_bl(struct asm *a, int dst, uint64_t imm, uint64_t key) {
    x_load_r(a, 11, 12, OFF_BLIND); /* r11 = j->jit_blind */
    x_rex(a, 1, 0, 0, dst);
    a_b(a, (uint8_t)(0xB8 + (dst & 7)));
    a_u64(a, imm ^ key);
    x_xor_rr(a, dst, 11);
}

/* cmp reg32, imm32 */
static void x_cmp_ri32(struct asm *a, int reg, uint32_t imm) {
    x_rex(a, 0, 0, 0, reg);
    a_b(a, 0x81);
    a_b(a, (uint8_t)(0xF8 | (reg & 7))); /* /7 */
    a_u32(a, imm);
}

/* imul dst32, src32, imm32 */
static void x_imul_ri32(struct asm *a, int dst, int src, uint32_t imm) {
    x_rex(a, 0, dst, 0, src);
    a_b(a, 0x69);
    x_modrm_rr(a, dst, src);
    a_u32(a, imm);
}

/* movzx dst32, word [base + disp32] */
static void x_movzx16(struct asm *a, int dst, int base, int32_t disp) {
    x_rex(a, 0, dst, 0, base);
    a_b(a, 0x0F);
    a_b(a, 0xB7);
    x_addr(a, dst, base, -1, 0, disp);
}

/* add dword [base + disp32], imm8 */
static void x_add_mi8(struct asm *a, int base, int32_t disp, uint8_t imm) {
    x_rex(a, 0, 0, 0, base);
    a_b(a, 0x83);
    x_addr(a, 0, base, -1, 0, disp);
    a_b(a, imm);
}

/* lea dst, [base + index + disp32] (scale 1) */
static void x_lea_bd(struct asm *a, int dst, int base, int index, int32_t disp) {
    x_rex(a, 1, dst, 0, base);
    a_b(a, 0x8D);
    x_addr(a, dst, base, index, 0, disp);
}

/* cvttsd2si rax, xmm0 */
static void x_cvttsd2si_rax(struct asm *a) {
    a_b(a, 0xF2);
    x_rex(a, 1, 0, 0, 0);
    a_b(a, 0x0F);
    a_b(a, 0x2C);
    a_b(a, 0xC0); /* modrm: reg=rax, rm=xmm0 */
}

/* cmp rm32, reg32 */
static void x_cmp_rr(struct asm *a, int rm, int reg) {
    x_rex(a, 0, reg, 0, rm);
    a_b(a, 0x39);
    x_modrm_rr(a, reg, rm);
}

/* add rm32, reg32 */
static void x_add_rr(struct asm *a, int rm, int reg) {
    x_rex(a, 0, reg, 0, rm);
    a_b(a, 0x01);
    x_modrm_rr(a, reg, rm);
}

/* test reg64, reg64 (64-bit flags) */
static void x_test64(struct asm *a, int reg) {
    x_rex(a, 1, reg, 0, reg);
    a_b(a, 0x85);
    x_modrm_rr(a, reg, reg);
}

/* shr reg64, imm8 */
static void x_shr64_i8(struct asm *a, int reg, uint8_t imm) {
    x_rex(a, 1, 0, 0, reg);
    a_b(a, 0xC1);
    a_b(a, (uint8_t)(0xE8 | (reg & 7))); /* /5 */
    a_b(a, imm);
}

/* [base + disp32] addressing: base in {r12..r15, rbp..} needs SIB when
 * base&7 == 4 (rsp/r12) or 5 (rbp/r13); we always use mod=10 disp32. */
static void x_addr(struct asm *a, int reg, int base, int index, int scale,
                   int32_t disp) {
    /* emits modrm + sib + disp32; caller emits rex + opcode */
    uint8_t modrm, sib;
    int idx = (index < 0) ? 4 : (index & 7);
    modrm = (uint8_t)(0x80 | ((reg & 7) << 3) | 4); /* mod=10, rm=100 */
    sib = (uint8_t)(((scale & 3) << 6) | (idx << 3) | (base & 7));
    a_b(a, modrm);
    a_b(a, sib);
    a_u32(a, (uint32_t)disp);
}

/* lea dst, [base + idxreg*16 + disp]  (rax is used as shift scratch;
 * idxreg must be a caller-saved reg, and rax must be free) */
static void x_lea_scaled(struct asm *a, int dst, int idxreg, int base,
                         int32_t disp) {
    if (idxreg != 0)
        x_mov_rr(a, 0, idxreg);      /* mov rax, idxreg */
    x_shl_ri8(a, 0, 4);              /* rax <<= 4 */
    x_rex(a, 1, dst, 0, base);
    a_b(a, 0x8D);
    x_addr(a, dst, base, 0, 0, disp); /* lea dst, [base + rax + disp] */
}

/* mov dst64, [base + disp32] */
static void x_load_r(struct asm *a, int dst, int base, int32_t disp) {
    x_rex(a, 1, dst, 0, base);
    a_b(a, 0x8B);
    x_addr(a, dst, base, -1, 0, disp);
}

/* mov [base + disp32], src64 */
static void x_store_r(struct asm *a, int base, int32_t disp, int src) {
    x_rex(a, 1, src, 0, base);
    a_b(a, 0x89);
    x_addr(a, src, base, -1, 0, disp);
}

/* mov dword [base + disp32], imm32 */
static void x_store_i32(struct asm *a, int base, int32_t disp, uint32_t v) {
    x_rex(a, 0, 0, 0, base);
    a_b(a, 0xC7);
    x_addr(a, 0, base, -1, 0, disp);
    a_u32(a, v);
}

/* cmp dword [base + disp32], imm8 */
static void x_cmp_i8(struct asm *a, int base, int32_t disp, uint8_t v) {
    x_rex(a, 0, 0, 0, base);
    a_b(a, 0x83);
    x_addr(a, 7, base, -1, 0, disp);
    a_b(a, v);
}

/* cmp qword [base + disp32], imm8 */
static void x_cmp_i8q(struct asm *a, int base, int32_t disp, uint8_t v) {
    x_rex(a, 1, 0, 0, base);
    a_b(a, 0x83);
    x_addr(a, 7, base, -1, 0, disp);
    a_b(a, v);
}

/* cmp reg32, imm8 */
static void x_cmp_ri8(struct asm *a, int reg, uint8_t v) {
    x_rex(a, 0, 0, 0, reg);
    a_b(a, 0x83);
    x_modrm_rr(a, 7, reg);
    a_b(a, v);
}

/* add/sub reg, imm8 */
static void x_add_ri8(struct asm *a, int reg, uint8_t v) {
    x_rex(a, 1, 0, 0, reg);
    a_b(a, 0x83);
    x_modrm_rr(a, 0, reg);
    a_b(a, v);
}

static void x_sub_ri8(struct asm *a, int reg, uint8_t v) {
    x_rex(a, 1, 0, 0, reg);
    a_b(a, 0x83);
    x_modrm_rr(a, 5, reg);
    a_b(a, v);
}

/* shr reg, imm8 */
static void x_shr_ri8(struct asm *a, int reg, uint8_t v) {
    x_rex(a, 1, 0, 0, reg);
    a_b(a, 0xC1);
    x_modrm_rr(a, 5, reg);
    a_b(a, v);
}

/* shl reg, imm8 */
static void x_shl_ri8(struct asm *a, int reg, uint8_t v) {
    x_rex(a, 1, 0, 0, reg);
    a_b(a, 0xC1);
    x_modrm_rr(a, 4, reg);
    a_b(a, v);
}

/* sub dst, src (64) */
static void x_sub_rr(struct asm *a, int dst, int src) {
    x_rex(a, 1, src, 0, dst);
    a_b(a, 0x29);
    x_modrm_rr(a, src, dst);
}

/* mov eax, [base + disp32] (zero-extends) */
static void x_load32(struct asm *a, int dst, int base, int32_t disp) {
    x_rex(a, 0, dst, 0, base);
    a_b(a, 0x8B);
    x_addr(a, dst, base, -1, 0, disp);
}

/* mov [base + disp32], eax */
static void x_store32(struct asm *a, int base, int32_t disp, int src) {
    x_rex(a, 0, src, 0, base);
    a_b(a, 0x89);
    x_addr(a, src, base, -1, 0, disp);
}

/* call rax */
static void x_call_rax(struct asm *a) {
    a_b(a, 0xFF);
    a_b(a, 0xD0);
}

/* jmp rel32 -> returns fixup slot */
static uint32_t x_jmp(struct asm *a) {
    a_b(a, 0xE9);
    a_u32(a, 0);
    return a->len - 4;
}

/* jcc rel32; cc: 4=je, 5=jne, 8=js? we need je/jne only here + setcc */
static uint32_t x_jcc(struct asm *a, uint8_t cc) {
    a_b(a, 0x0F);
    a_b(a, (uint8_t)(0x80 + cc));
    a_u32(a, 0);
    return a->len - 4;
}

/* setcc al */
static void x_setcc(struct asm *a, uint8_t cc) {
    a_b(a, 0x0F);
    a_b(a, (uint8_t)(0x90 + cc));
    a_b(a, 0xC0);
}

/* movzx eax, al */
static void x_movzx_al(struct asm *a) {
    a_b(a, 0x0F);
    a_b(a, 0xB6);
    a_b(a, 0xC0);
}

/* SSE: load/store + arith on xmm0 with [mem] */
static void x_sse_mem(struct asm *a, uint8_t op_hi, int base, int32_t disp,
                      int reg) {
    /* F2 [REX] 0F op /r ; reg = xmm0 (0) */
    a_b(a, 0xF2);
    if (base >= 8 || reg >= 8)
        a_b(a, (uint8_t)(0x40 | ((reg >> 3) & 1 ? 4 : 0) |
                         ((base >> 3) & 1 ? 1 : 0)));
    a_b(a, 0x0F);
    a_b(a, op_hi);
    x_addr(a, reg, base, -1, 0, disp);
}

static void x_movsd_load(struct asm *a, int base, int32_t disp) {
    x_sse_mem(a, 0x10, base, disp, 0);
}

static void x_movsd_store(struct asm *a, int base, int32_t disp) {
    x_sse_mem(a, 0x11, base, disp, 0);
}

static void x_addsd(struct asm *a, int base, int32_t disp) {
    x_sse_mem(a, 0x58, base, disp, 0);
}
static void x_subsd(struct asm *a, int base, int32_t disp) {
    x_sse_mem(a, 0x5C, base, disp, 0);
}
static void x_mulsd(struct asm *a, int base, int32_t disp) {
    x_sse_mem(a, 0x59, base, disp, 0);
}
static void x_divsd(struct asm *a, int base, int32_t disp) {
    x_sse_mem(a, 0x5E, base, disp, 0);
}

/* ucomisd xmm0, [mem] */
static void x_ucomisd(struct asm *a, int base, int32_t disp) {
    a_b(a, 0x66);
    if (base >= 8)
        a_b(a, (uint8_t)(0x40 | ((base >> 3) & 1)));
    a_b(a, 0x0F);
    a_b(a, 0x2E);
    x_addr(a, 0, base, -1, 0, disp);
}

static void x_push(struct asm *a, int reg) {
    if (reg >= 8)
        a_b(a, 0x41);
    a_b(a, (uint8_t)(0x50 + (reg & 7)));
}

static void x_pop(struct asm *a, int reg) {
    if (reg >= 8)
        a_b(a, 0x41);
    a_b(a, (uint8_t)(0x58 + (reg & 7)));
}

/* ---------------- tier 3: typed fast paths ---------------- */

/* unchecked NUMBER arith: both operands are NUMBER, result NUMBER.
 * a.u at [r14-24], b.u at [r14-8]; result collapses to [r14-32/-24]. */
static void e_arith_typed(struct asm *a, uint8_t op) {
    x_movsd_load(a, 14, -24);
    switch (op) {
    case ZJS_OP_ADD:
        x_addsd(a, 14, -8);
        break;
    case ZJS_OP_SUB:
        x_subsd(a, 14, -8);
        break;
    case ZJS_OP_MUL:
        x_mulsd(a, 14, -8);
        break;
    default:
        x_divsd(a, 14, -8);
        break;
    }
    x_store_i32(a, 14, -32, (uint32_t)ZJS_T_NUMBER);
    x_movsd_store(a, 14, -24);
    x_sub_ri8(a, 14, 16);
}

/* unchecked NUMBER compare: result BOOL (NaN -> false, != -> true) */
static void e_cmp_typed(struct asm *a, uint8_t op) {
    x_movsd_load(a, 14, -24);
    x_ucomisd(a, 14, -8);
    switch (op) {
    case ZJS_OP_EQ:
        x_setcc(a, 4);
        a_b(a, 0x0F); a_b(a, 0x9B); a_b(a, 0xC1); /* setnp cl */
        a_b(a, 0x20); a_b(a, 0xC8);
        break;
    case ZJS_OP_NE:
        x_setcc(a, 5);
        a_b(a, 0x0F); a_b(a, 0x9A); a_b(a, 0xC1); /* setp cl */
        a_b(a, 0x08); a_b(a, 0xC8);
        break;
    case ZJS_OP_LT:
        x_setcc(a, 2);
        a_b(a, 0x0F); a_b(a, 0x9B); a_b(a, 0xC1);
        a_b(a, 0x20); a_b(a, 0xC8);
        break;
    case ZJS_OP_LE:
        x_setcc(a, 6);
        a_b(a, 0x0F); a_b(a, 0x9B); a_b(a, 0xC1);
        a_b(a, 0x20); a_b(a, 0xC8);
        break;
    case ZJS_OP_GT:
        x_setcc(a, 7);
        break;
    default:
        x_setcc(a, 3);
        break;
    }
    x_movzx_al(a);
    x_store_i32(a, 14, -32, (uint32_t)ZJS_T_BOOL);
    x_store_r(a, 14, -24, 0);
    x_sub_ri8(a, 14, 16);
}

/* ---------------- compile state ---------------- */

#define JIT_MAX_FIX 256

struct jit_fix {
    uint32_t at;      /* native rel32 slot */
    uint32_t target;  /* bytecode offset */
};

#define JIT_MAX_BLOCKS 512

struct jblk {
    uint32_t bc;
    uint8_t in[ZJS_LOCALS];
    uint8_t out[ZJS_LOCALS];
};

struct jctx {
    struct asm a;
    struct zjs *j;
    uint32_t code_off, code_end;
    uint32_t map[ZJS_CODE_ARENA];   /* bc offset -> native offset */
    struct jit_fix fixes[JIT_MAX_FIX];
    uint32_t nfix;
    uint32_t epilogue_fix[64];
    uint32_t n_epi;
    /* tier-3 (hot) mode */
    const struct zjs_obj *f;        /* NULL = baseline compile */
    uint8_t slot_ty[ZJS_LOCALS];    /* working slot types (AS_*) */
    uint8_t astk[32];               /* operand-stack type marks */
    uint8_t asp;
    uint8_t typed;                  /* binop operands both NUMBER */
    uint32_t deopt_fix[16];         /* guard-fail jumps -> deopt stub */
    uint32_t entry_off;             /* native entry (past the INT3 pad) */
    uint32_t n_deopt;
    struct jblk blk_cache[JIT_MAX_BLOCKS]; /* converged block states */
    uint32_t nblk;
};

/* ---- abstract type lattice + operand marks (sound-by-default) ---- */
#define AS_TOP 0u
#define AS_NUM 1u
#define AS_UNK 2u

static void as_flush(struct jctx *c) { c->asp = 0; }
static void as_push(struct jctx *c, uint8_t t) {
    if (c->asp < 32)
        c->astk[c->asp++] = t;
}
static uint8_t as_pop(struct jctx *c) {
    return c->asp ? c->astk[--c->asp] : AS_UNK;
}
/* sound per-slot join */
static uint8_t ty_meet(uint8_t a, uint8_t b) {
    if (a == AS_TOP)
        return b;
    if (b == AS_TOP)
        return a;
    return a == b ? a : AS_UNK;
}

/* argument type guards for the specialized tier: on mismatch the stub
 * sets j->jit_deopt and leaves through the shared epilogue (no work
 * done yet), so the caller can rerun the frame interpreted. */
static void e_arg_guards(struct jctx *c) {
    struct asm *a = &c->a;
    const struct zjs_obj *f = c->f;
    uint32_t k;
    for (k = 0; k < f->arity && k < ZJS_FB_ARGS; ++k) {
        if (c->slot_ty[k] == 1) {
            uint32_t at;
            x_lea_scaled(a, 1, 3, 13, (int32_t)((2 + k) * 16));
            x_load32(a, 0, 1, 0);
            x_cmp_ri8(a, 0, (uint8_t)ZJS_T_NUMBER);
            at = x_jcc(a, 5); /* jne deopt */
            if (c->n_deopt < 16)
                c->deopt_fix[c->n_deopt++] = at;
        }
    }
}


/* field offsets inside struct zjs */

/* emit: rax = (r14 - r13) >> 4 ; [r12+OFF_SP] = eax   (sync sp) */
static void e_sync_sp(struct asm *a) {
    x_mov_rr(a, 0, 14);          /* mov rax, r14 */
    x_sub_rr(a, 0, 13);          /* sub rax, r13 */
    x_shr_ri8(a, 0, 4);          /* shr rax, 4 */
    x_store32(a, 12, OFF_SP, 0); /* mov [r12+OFF_SP], eax */
}

/* emit: reload r14 from j->sp */
static void e_reload_top(struct asm *a) {
    x_load32(a, 0, 12, OFF_SP);  /* mov eax, [r12+OFF_SP] (zero-extends) */
    x_lea_scaled(a, 14, 0, 13, 0);
}

/* call helper: args already placed by caller (rdi, rsi, rdx, rcx, r8) */
static void e_helper_call(struct asm *a, void *fn) {
    e_sync_sp(a);
    x_mov_rr(a, 7, 12);          /* mov rdi, r12 */
    x_mov_rr(a, 6, 14);          /* mov rsi, r14 */
    x_mov_ri(a, 0, (uint64_t)(uintptr_t)fn);
    x_call_rax(a);
    e_reload_top(a);
}

/* ---- inline-cache fast paths (Sprint 3d) ----
 * Monomorphic property IC: guard obj->shape against the cached slot shape
 * (one compare), then load props[idx] directly.  The slow helper records
 * the (shape, index) pair for next time.  Slots are keyed by the bytecode
 * offset of the callsite (deterministic, reproducible). */

static void patch_all(struct asm *a, const uint32_t *fix, int n, uint32_t to) {
    int i;
    for (i = 0; i < n; ++i)
        a_patch_u32(a, fix[i], to);
}

/* load rax = &j->objects[value.u.obj] for the value at [base+disp];
 * queue-jumps to `fix[]` on type/index mismatch.  Clobbers rax, rcx. */
static void e_objptr(struct asm *a, int base, int32_t disp,
                     uint32_t *fix, int *nf) {
    uint32_t ok;
    x_load32(a, 0, base, disp);        /* eax = value.type */
    x_cmp_ri32(a, 0, (uint32_t)ZJS_T_OBJECT);
    ok = x_jcc(a, 4);                  /* je ok */
    x_cmp_ri32(a, 0, (uint32_t)ZJS_T_FUNCTION);
    fix[(*nf)++] = x_jcc(a, 5);        /* jne slow */
    a_patch_u32(a, ok, a->len);
    x_load32(a, 0, base, disp + 8);    /* eax = u.obj */
    x_cmp_ri32(a, 0, (uint32_t)ZJS_OBJECTS);
    fix[(*nf)++] = x_jcc(a, 3);        /* jae slow */
    x_imul_ri32(a, 0, 0, (uint32_t)OBJ_SZ);
    x_lea_bd(a, 0, 12, 0, OFF_OBJS);   /* rax = &objects[idx] */
    x_load32(a, 1, 0, OFF_OUSED);      /* .used must be set */
    x_test64(a, 1);
    fix[(*nf)++] = x_jcc(a, 4);        /* jz slow */
}

/* shape + idx guards against ic[slot]; rax = &obj on entry, rdx = &props[idx] */
static void e_ic_guard(struct asm *a, uint32_t slot, uint32_t *fix, int *nf) {
    x_movzx16(a, 1, 0, OFF_OSHAP);                  /* ecx = obj->shape */
    x_movzx16(a, 2, 12, OFF_IC0 + slot * 8 + 4);    /* edx = ic.shape */
    x_cmp_rr(a, 1, 2);                              /* cmp ecx, edx */
    fix[(*nf)++] = x_jcc(a, 5);                     /* jne slow */
    x_movzx16(a, 2, 12, OFF_IC0 + slot * 8 + 6);    /* edx = ic.idx */
    x_cmp_ri32(a, 2, (uint32_t)ZJS_PROPS - 1);
    fix[(*nf)++] = x_jcc(a, 7);                     /* ja slow */
    x_imul_ri32(a, 2, 2, (uint32_t)PROP_SZ);
    x_lea_bd(a, 2, 0, 2, OFF_OPROP);                /* rdx = &props[idx] */
}

/* GET_PROP fast: obj at [r14-16] replaced by the property value. */
static void e_getprop_fast(struct asm *a, uint32_t slot, uint32_t name,
                           uint64_t key) {
    uint32_t fix[8], done_f;
    int nf = 0;
    e_objptr(a, 14, -16, fix, &nf);
    e_ic_guard(a, slot, fix, &nf);
    x_load32(a, 1, 2, 8);               /* ecx = props[idx].value.type */
    x_store32(a, 14, -16, 1);
    x_load_r(a, 1, 2, 16);              /* rcx = value.u */
    x_store_r(a, 14, -8, 1);
    x_add_mi8(a, 12, OFF_ICHIT, 1);
    done_f = x_jmp(a);
    patch_all(a, fix, nf, a->len);      /* slow: */
    x_mov_ri_bl(a, 2, name, key);       /* rdx = name */
    x_mov_ri(a, 1, slot);               /* rcx = ic slot */
    e_helper_call(a, (void *)(uintptr_t)zjs_jh_get_prop_ic);
    a_patch_u32(a, done_f, a->len);
}

/* SET_PROP fast: obj at [r14-32], v at [r14-16]; store v, leave v. */
static void e_setprop_fast(struct asm *a, uint32_t slot, uint32_t name,
                           uint64_t key) {
    uint32_t fix[8], done_f;
    int nf = 0;
    e_objptr(a, 14, -32, fix, &nf);
    e_ic_guard(a, slot, fix, &nf);
    x_load32(a, 1, 14, -16);            /* ecx = v.type */
    x_store32(a, 2, 8, 1);
    x_load_r(a, 1, 14, -8);
    x_store_r(a, 2, 16, 1);             /* props[idx].value = v */
    x_load32(a, 1, 14, -16);            /* ecx = v.type again */
    x_store32(a, 14, -32, 1);           /* stack: pop2 push v */
    x_load_r(a, 1, 14, -8);
    x_store_r(a, 14, -24, 1);
    x_sub_ri8(a, 14, 16);
    x_add_mi8(a, 12, OFF_ICHIT, 1);
    done_f = x_jmp(a);
    patch_all(a, fix, nf, a->len);      /* slow: */
    x_mov_ri_bl(a, 2, name, key);
    x_mov_ri(a, 1, slot);
    e_helper_call(a, (void *)(uintptr_t)zjs_jh_set_prop_ic);
    a_patch_u32(a, done_f, a->len);
}

/* shared array-index guard: obj value at [base+odisp], key at [base+kdisp].
 * On success r8 = &obj and edx = index (checked < 2^32). */
static void e_arridx(struct asm *a, int base, int32_t odisp, int32_t kdisp,
                     uint32_t *fix, int *nf) {
    x_load32(a, 0, base, odisp);        /* obj.type */
    x_cmp_ri32(a, 0, (uint32_t)ZJS_T_ARRAY);
    fix[(*nf)++] = x_jcc(a, 5);
    x_load32(a, 0, base, kdisp);        /* key.type */
    x_cmp_ri32(a, 0, (uint32_t)ZJS_T_NUMBER);
    fix[(*nf)++] = x_jcc(a, 5);
    x_load32(a, 0, base, odisp + 8);    /* obj.u.obj */
    x_cmp_ri32(a, 0, (uint32_t)ZJS_OBJECTS);
    fix[(*nf)++] = x_jcc(a, 3);
    x_imul_ri32(a, 0, 0, (uint32_t)OBJ_SZ);
    x_lea_bd(a, 0, 12, 0, OFF_OBJS);    /* rax = &obj */
    x_load32(a, 1, 0, OFF_OUSED);       /* arr->used */
    x_test64(a, 1);
    fix[(*nf)++] = x_jcc(a, 4);         /* jz slow */
    x_mov_rr(a, 8, 0);                  /* r8 = &obj */
    x_movsd_load(a, base, kdisp + 8);   /* xmm0 = key number */
    x_cvttsd2si_rax(a);                 /* rax = trunc(key) */
    x_test64(a, 0);
    fix[(*nf)++] = x_jcc(a, 8);         /* js slow */
    x_mov_rr(a, 2, 0);                  /* edx = idx */
    x_shr64_i8(a, 0, 32);
    fix[(*nf)++] = x_jcc(a, 5);         /* jnz slow (idx >= 2^32) */
    x_load32(a, 1, 8, OFF_OARRL);       /* ecx = arr_len */
    x_cmp_rr(a, 2, 1);                  /* cmp edx, ecx */
    fix[(*nf)++] = x_jcc(a, 3);         /* jae slow */
}

/* GET_ELEM fast: numeric index into a dense array.
 * stack: obj at [r14-32], key at [r14-16] -> value at [r14-32]. */
static void e_getelem_fast(struct asm *a) {
    uint32_t fix[10], done_f;
    int nf = 0;
    e_arridx(a, 14, -32, -16, fix, &nf);
    x_load32(a, 1, 8, OFF_OARRF);       /* ecx = arr_off */
    x_add_rr(a, 1, 2);                  /* ecx += idx */
    x_lea_scaled(a, 2, 1, 12, OFF_ARRA); /* rdx = &arr_arena[off+idx] */
    x_load32(a, 1, 2, 0);               /* copy 16B value down */
    x_store32(a, 14, -32, 1);
    x_load_r(a, 1, 2, 8);
    x_store_r(a, 14, -24, 1);
    x_sub_ri8(a, 14, 16);
    x_add_mi8(a, 12, OFF_ICHIT, 1);
    done_f = x_jmp(a);
    patch_all(a, fix, nf, a->len);      /* slow: */
    e_helper_call(a, (void *)(uintptr_t)zjs_jh_get_elem);
    a_patch_u32(a, done_f, a->len);
}

/* SET_ELEM fast: obj [r14-48], key [r14-32], v [r14-16] -> leaves v. */
static void e_setelem_fast(struct asm *a) {
    uint32_t fix[10], done_f;
    int nf = 0;
    e_arridx(a, 14, -48, -32, fix, &nf);
    x_load32(a, 1, 8, OFF_OARRF);
    x_add_rr(a, 1, 2);
    x_lea_scaled(a, 2, 1, 12, OFF_ARRA); /* rdx = &arr_arena[off+idx] */
    x_load32(a, 1, 14, -16);            /* store v */
    x_store32(a, 2, 0, 1);
    x_load_r(a, 1, 14, -8);
    x_store_r(a, 2, 8, 1);
    x_load32(a, 1, 14, -16);            /* ecx = v.type again */
    x_store32(a, 14, -48, 1);           /* leave v */
    x_load_r(a, 1, 14, -8);
    x_store_r(a, 14, -40, 1);
    x_sub_ri8(a, 14, 32);
    x_add_mi8(a, 12, OFF_ICHIT, 1);
    done_f = x_jmp(a);
    patch_all(a, fix, nf, a->len);
    e_helper_call(a, (void *)(uintptr_t)zjs_jh_set_elem);
    a_patch_u32(a, done_f, a->len);
}

/* copy 16 bytes [src_base+src_disp] -> [dst_base+dst_disp] using rax/rdx */
static void e_copy16(struct asm *a, int dbase, int32_t ddisp, int sbase,
                     int32_t sdisp) {
    x_load_r(a, 0, sbase, sdisp);
    x_load_r(a, 2, sbase, sdisp + 8);
    x_store_r(a, dbase, ddisp, 0);
    x_store_r(a, dbase, ddisp + 8, 2);
}

/* push value: copy 16 bytes to [r14], r14 += 16 */
static void e_push_copy(struct asm *a, int sbase, int32_t sdisp) {
    e_copy16(a, 14, 0, sbase, sdisp);
    x_add_ri8(a, 14, 16);
}

/* write a simple value (type + u) at [r14], r14 += 16; the u payload is
 * constant-blinded (it carries bytecode-derived data like numbers) */
static void e_push_imm(struct asm *a, uint32_t type, uint64_t u, uint64_t key) {
    x_store_i32(a, 14, 0, type);
    x_mov_ri_bl(a, 0, u, key);
    x_store_r(a, 14, 8, 0);
    x_add_ri8(a, 14, 16);
}

/* lea rcx = slot address of local `slot` (frame base rbx) */
static void e_local_addr(struct asm *a, uint32_t slot) {
    x_lea_scaled(a, 1, 3, 13, (int32_t)((2 + slot) * 16));
}

/* arith fast path for add/sub/mul/div; falls back to binop helper */
static void e_arith(struct jctx *c, uint8_t op) {
    struct asm *a = &c->a;
    uint32_t slow, done;
    x_cmp_i8(a, 14, -32, (uint8_t)ZJS_T_NUMBER);
    slow = x_jcc(a, 5); /* jne slow */
    x_cmp_i8(a, 14, -16, (uint8_t)ZJS_T_NUMBER);
    {
        uint32_t s2 = x_jcc(a, 5);
        /* fast path */
        x_movsd_load(a, 14, -24);
        if (op == ZJS_OP_ADD)
            x_addsd(a, 14, -8);
        else if (op == ZJS_OP_SUB)
            x_subsd(a, 14, -8);
        else if (op == ZJS_OP_MUL)
            x_mulsd(a, 14, -8);
        else
            x_divsd(a, 14, -8);
        x_store_i32(a, 14, -32, (uint32_t)ZJS_T_NUMBER);
        x_movsd_store(a, 14, -24);
        x_sub_ri8(a, 14, 16);
        done = x_jmp(a);
        a_patch_u32(a, s2, a->len);
    }
    a_patch_u32(a, slow, a->len);
    /* slow: binop helper */
    {
        x_mov_ri(a, 2, op);      /* rdx = op */
        e_helper_call(a, (void *)(uintptr_t)zjs_jh_binop);
    }
    a_patch_u32(a, done, a->len);
}

/* comparison fast path (both numbers) */
static void e_cmp(struct jctx *c, uint8_t op) {
    struct asm *a = &c->a;
    uint32_t slow, done;
    x_cmp_i8(a, 14, -32, (uint8_t)ZJS_T_NUMBER);
    slow = x_jcc(a, 5);
    x_cmp_i8(a, 14, -16, (uint8_t)ZJS_T_NUMBER);
    {
        uint32_t s2 = x_jcc(a, 5);
        x_movsd_load(a, 14, -24);
        x_ucomisd(a, 14, -8);
        switch (op) {
        case ZJS_OP_EQ:
            x_setcc(a, 4);       /* sete */
            a_b(a, 0x0F); a_b(a, 0x9B); a_b(a, 0xC1); /* setnp cl */
            a_b(a, 0x20); a_b(a, 0xC8);               /* and al, cl */
            break;
        case ZJS_OP_NE:
            x_setcc(a, 5);       /* setne */
            a_b(a, 0x0F); a_b(a, 0x9A); a_b(a, 0xC1); /* setp cl */
            a_b(a, 0x08); a_b(a, 0xC8);               /* or al, cl */
            break;
        case ZJS_OP_LT:
            x_setcc(a, 2);       /* setb */
            a_b(a, 0x0F); a_b(a, 0x9B); a_b(a, 0xC1); /* setnp cl */
            a_b(a, 0x20); a_b(a, 0xC8);               /* and al, cl */
            break;
        case ZJS_OP_LE:
            x_setcc(a, 6);       /* setbe */
            a_b(a, 0x0F); a_b(a, 0x9B); a_b(a, 0xC1); /* setnp cl */
            a_b(a, 0x20); a_b(a, 0xC8);               /* and al, cl */
            break;
        case ZJS_OP_GT:
            x_setcc(a, 7);       /* seta */
            break;
        default:
            x_setcc(a, 3);       /* setae */
            break;
        }
        x_movzx_al(a);
        x_store_i32(a, 14, -32, (uint32_t)ZJS_T_BOOL);
        x_store_r(a, 14, -24, 0);
        x_sub_ri8(a, 14, 16);
        done = x_jmp(a);
        a_patch_u32(a, s2, a->len);
    }
    a_patch_u32(a, slow, a->len);
    x_mov_ri(a, 2, op);
    e_helper_call(a, (void *)(uintptr_t)zjs_jh_binop);
    a_patch_u32(a, done, a->len);
}

/* truthy test of [r14-16] -> al ; falls back to zjs_jh_truthy */
static void e_truthy(struct jctx *c) {
    struct asm *a = &c->a;
    uint32_t slow, decide;
    x_load32(a, 0, 14, -16);      /* mov eax, type */
    x_cmp_ri8(a, 0, (uint8_t)ZJS_T_NUMBER);
    slow = x_jcc(a, 5);           /* not a number -> try bool/helper */
    x_cmp_i8q(a, 14, -8, 0);      /* u == 0 ? */
    a_b(a, 0x0F); a_b(a, 0x95); a_b(a, 0xC0); /* setne al */
    decide = x_jmp(a);
    a_patch_u32(a, slow, a->len);
    /* bool? */
    x_cmp_i8(a, 14, -16, (uint8_t)ZJS_T_BOOL);
    {
        uint32_t h = x_jcc(a, 5);
        x_cmp_i8(a, 14, -8, 0);
        a_b(a, 0x0F); a_b(a, 0x95); a_b(a, 0xC0);
        {
            uint32_t d2 = x_jmp(a);
            a_patch_u32(a, h, a->len);
            /* helper: zjs_jh_truthy(j, &top[-1]) */
            e_sync_sp(a);
            x_mov_rr(a, 7, 12);
            x_mov_rr(a, 6, 14);
            x_sub_ri8(a, 6, 16);  /* rsi = top - 1 */
            x_mov_ri(a, 0, (uint64_t)(uintptr_t)zjs_jh_truthy);
            x_call_rax(a);
            e_reload_top(a);
            a_patch_u32(a, d2, a->len);
        }
    }
    a_patch_u32(a, decide, a->len);
}

/* jump-if template; cc: 4 = je (false), 5 = jne (true) */
static void e_jumpif(struct jctx *c, uint8_t bc_op, uint32_t target) {
    struct asm *a = &c->a;
    int keep = (bc_op == ZJS_OP_JMP_IF_FALSE_KEEP ||
                bc_op == ZJS_OP_JMP_IF_TRUE_KEEP);
    uint8_t cc = (bc_op == ZJS_OP_JMP_IF_FALSE ||
                  bc_op == ZJS_OP_JMP_IF_FALSE_KEEP)
                     ? 4
                     : 5;
    e_truthy(c);
    if (!keep)
        x_sub_ri8(a, 14, 16);
    a_b(a, 0x84); a_b(a, 0xC0);  /* test al, al */
    jctx_jump(c, x_jcc(a, cc), target);
}

/* prologue */
static void e_prologue(struct asm *a) {
    x_push(a, 5);                /* push rbp */
    x_mov_rr(a, 5, 4);           /* mov rbp, rsp */
    x_push(a, 3);                /* rbx, r12..r15 */
    x_push(a, 12);
    x_push(a, 13);
    x_push(a, 14);
    x_push(a, 15);
    x_sub_ri8(a, 4, 8);          /* align rsp */
    x_mov_rr(a, 12, 7);          /* r12 = j */
    x_mov_rr(a, 15, 6);          /* r15 = result */
    /* lea r13, [r12 + OFF_STK]  (r13 = &j->stack) */
    x_rex(a, 1, 13, 0, 12);
    a_b(a, 0x8D);
    x_addr(a, 13, 12, -1, 0, OFF_STK);
    /* r14 = r13 + j->sp * 16 */
    x_load32(a, 0, 12, OFF_SP);
    x_lea_scaled(a, 14, 0, 13, 0);
    /* rbx = frames[frame_count - 1].base */
    x_load32(a, 0, 12, OFF_FRC);
    x_lea_scaled(a, 1, 0, 12, OFF_FRM);  /* rcx = &frames[frame_count] */
    x_load32(a, 3, 1, OFF_BSE - 16);     /* mov ebx, [rcx-16+4] */
}

/* epilogue */
static void e_epilogue(struct asm *a) {
    e_sync_sp(a);
    /* mov rsp, rbp-40 ; pop rbx,r12..r15 ; pop rbp ; ret */
    x_rex(a, 1, 4, 0, 5);
    a_b(a, 0x8D);
    x_addr(a, 4, 5, -1, 0, -40); /* lea rsp, [rbp-40] */
    x_pop(a, 15);
    x_pop(a, 14);
    x_pop(a, 13);
    x_pop(a, 12);
    x_pop(a, 3);
    x_pop(a, 5);
    a_b(a, 0xC3);                /* ret */
}

/* map of u32-operand counts per opcode (matches VM decoding) */
static uint8_t op_u32s(uint8_t op) {
    switch (op) {
    case ZJS_OP_PUSH_NUM:
    case ZJS_OP_PUSH_STR:
    case ZJS_OP_JMP:
    case ZJS_OP_JMP_IF_FALSE:
    case ZJS_OP_JMP_IF_TRUE:
    case ZJS_OP_JMP_IF_FALSE_KEEP:
    case ZJS_OP_JMP_IF_TRUE_KEEP:
    case ZJS_OP_CALL:
    case ZJS_OP_CALL_NEW:
    case ZJS_OP_GET_LOCAL:
    case ZJS_OP_SET_LOCAL:
    case ZJS_OP_GET_GLOBAL:
    case ZJS_OP_SET_GLOBAL:
    case ZJS_OP_GET_PROP:
    case ZJS_OP_SET_PROP:
        return 1;
    case ZJS_OP_PUSH_FUNC:
        return 4;
    default:
        return 0;
    }
}

static uint32_t u32_at(const uint8_t *code, uint32_t pos) {
    return (uint32_t)code[pos] | ((uint32_t)code[pos + 1] << 8) |
           ((uint32_t)code[pos + 2] << 16) |
           ((uint32_t)code[pos + 3] << 24);
}

/* resolve a native jump at rel32 slot `at` toward bytecode ip `target`:
 * backward (already compiled) patches now, forward queues a fixup */
static void jctx_jump(struct jctx *c, uint32_t at, uint32_t target) {
    if (target < ZJS_CODE_ARENA && c->map[target] != 0xffffffffu) {
        a_patch_u32(&c->a, at, c->map[target]);
        return;
    }
    if (c->nfix < JIT_MAX_FIX) {
        c->fixes[c->nfix].at = at;
        c->fixes[c->nfix].target = target;
        c->nfix++;
    } else {
        c->a.err = 1;
    }
}

/* ---------------- tier-3 CFG slot-type analysis ----------------
 * Worklist fixpoint over per-block slot types.  The lattice is
 * TOP(unreached) / NUM / UNK with a sound meet; a slot is NUM at a point
 * only if every reaching path says NUM.  Operand-stack marks stay
 * straight-line (flushed at block entries) — safe by construction. */

#define JIT_MAX_EDGES  1024

static int32_t blk_find(const struct jblk *blks, uint32_t n, uint32_t bc) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        if (blks[i].bc == bc)
            return (int32_t)i;
    return -1;
}

static void ty_vec_meet(uint8_t *dst, const uint8_t *src, uint32_t n,
                        int *changed) {
    uint32_t k;
    for (k = 0; k < n; ++k) {
        uint8_t m = ty_meet(dst[k], src[k]);
        if (m != dst[k]) {
            dst[k] = m;
            *changed = 1;
        }
    }
}

/* transfer one block: in -> out (also models operand marks) */
static void blk_transfer(struct jctx *c, struct jblk *b, uint32_t end) {
    uint8_t slots[ZJS_LOCALS];
    uint32_t bc = b->bc;

    zd_memcpy(slots, b->in, ZJS_LOCALS);
    c->asp = 0;
    zd_memcpy(c->slot_ty, slots, ZJS_LOCALS);
    while (bc < end) {
        uint8_t op = c->j->code[bc];
        uint8_t n32 = op_u32s(op);
        uint32_t opnd[4], k;
        for (k = 0; k < n32; ++k)
            opnd[k] = u32_at(c->j->code, bc + 1 + 4 * k);
        bc += 1 + 4 * n32;
        switch (op) {
        case ZJS_OP_PUSH_NUM:
            as_push(c, AS_NUM);
            break;
        case ZJS_OP_PUSH_UNDEF:
        case ZJS_OP_PUSH_NULL:
        case ZJS_OP_PUSH_TRUE:
        case ZJS_OP_PUSH_FALSE:
        case ZJS_OP_PUSH_STR:
            as_push(c, AS_UNK);
            break;
        case ZJS_OP_GET_LOCAL:
            as_push(c, (opnd[0] < ZJS_LOCALS && slots[opnd[0]] == AS_NUM)
                           ? AS_NUM
                           : AS_UNK);
            break;
        case ZJS_OP_SET_LOCAL: {
            uint8_t m = as_pop(c);
            if (opnd[0] < ZJS_LOCALS)
                slots[opnd[0]] = (m == AS_NUM) ? AS_NUM : AS_UNK;
            as_push(c, m);
            break;
        }
        case ZJS_OP_POP:
            (void)as_pop(c);
            break;
        case ZJS_OP_ADD:
        case ZJS_OP_SUB:
        case ZJS_OP_MUL:
        case ZJS_OP_DIV:
        case ZJS_OP_MOD: {
            uint8_t mb = as_pop(c), ma = as_pop(c);
            as_push(c, (ma == AS_NUM && mb == AS_NUM) ? AS_NUM : AS_UNK);
            break;
        }
        case ZJS_OP_EQ:
        case ZJS_OP_NE:
        case ZJS_OP_LT:
        case ZJS_OP_LE:
        case ZJS_OP_GT:
        case ZJS_OP_GE:
        case ZJS_OP_NOT:
        case ZJS_OP_NEG:
            (void)as_pop(c);
            (void)as_pop(c);
            as_push(c, AS_UNK);
            break;
        default:
            as_flush(c);
            break;
        }
    }
    zd_memcpy(b->out, slots, ZJS_LOCALS);
}

static void jit_analyze(struct jctx *c) {
    struct jblk *blks = c->blk_cache;
    static uint32_t edge_src[JIT_MAX_EDGES], edge_dst[JIT_MAX_EDGES];
    uint32_t nblk = 0, nedge = 0, bc, i, round;
    const struct zjs *j = c->j;

    /* collect block starts: region entry + every jump target */
    blks[nblk++].bc = c->code_off;
    bc = c->code_off;
    while (bc < c->code_end && nblk < JIT_MAX_BLOCKS) {
        uint8_t op = j->code[bc];
        uint8_t n32 = op_u32s(op);
        if (op == ZJS_OP_JMP || op == ZJS_OP_JMP_IF_FALSE ||
            op == ZJS_OP_JMP_IF_TRUE || op == ZJS_OP_JMP_IF_FALSE_KEEP ||
            op == ZJS_OP_JMP_IF_TRUE_KEEP) {
            uint32_t t = u32_at(j->code, bc + 1);
            if (t >= c->code_off && t < c->code_end && blk_find(blks, nblk, t) < 0)
                blks[nblk++].bc = t;
        }
        bc += 1 + 4 * n32;
    }
    /* sort block starts (insertion sort: nblk is small) */
    for (i = 1; i < nblk; ++i) {
        struct jblk tmp = blks[i];
        uint32_t p = i;
        while (p > 0 && blks[p - 1].bc > tmp.bc) {
            blks[p] = blks[p - 1];
            --p;
        }
        blks[p] = tmp;
    }

    /* edges: jumps target blocks; fall-through to the next block */
    for (i = 0; i < nblk; ++i) {
        uint32_t start = blks[i].bc;
        uint32_t end = (i + 1 < nblk) ? blks[i + 1].bc : c->code_end;
        uint8_t last = 0;
        bc = start;
        while (bc < end) {
            last = j->code[bc];
            if (last == ZJS_OP_JMP || last == ZJS_OP_JMP_IF_FALSE ||
                last == ZJS_OP_JMP_IF_TRUE || last == ZJS_OP_JMP_IF_FALSE_KEEP ||
                last == ZJS_OP_JMP_IF_TRUE_KEEP) {
                uint32_t t = u32_at(j->code, bc + 1);
                int32_t d = blk_find(blks, nblk, t);
                if (d >= 0 && nedge < JIT_MAX_EDGES) {
                    edge_src[nedge] = i;
                    edge_dst[nedge] = (uint32_t)d;
                    nedge++;
                }
            }
            bc += 1 + 4 * op_u32s(last);
        }
        if (last != ZJS_OP_JMP && last != ZJS_OP_RET && last != ZJS_OP_HALT &&
            i + 1 < nblk && nedge < JIT_MAX_EDGES) {
            edge_src[nedge] = i;
            edge_dst[nedge] = i + 1;
            nedge++;
        }
    }

    /* init states */
    for (i = 0; i < nblk; ++i) {
        uint32_t k;
        for (k = 0; k < ZJS_LOCALS; ++k) {
            blks[i].in[k] = AS_TOP;
            blks[i].out[k] = AS_TOP;
        }
    }
    {
        uint32_t k;
        for (k = 0; k < ZJS_LOCALS; ++k) {
            uint8_t t = AS_UNK;
            if (k < c->f->arity && k < ZJS_FB_ARGS &&
                c->f->fb_sig[k] == (uint8_t)ZJS_T_NUMBER + 1u)
                t = AS_NUM;
            blks[0].in[k] = t;
        }
    }

    /* round-robin fixpoint */
    for (round = 0; round < 16; ++round) {
        int changed = 0;
        for (i = 0; i < nblk; ++i) {
            blk_transfer(c, &blks[i], (i + 1 < nblk) ? blks[i + 1].bc
                                                     : c->code_end);
        }
        for (i = 0; i < nedge; ++i) {
            int ch = 0;
            ty_vec_meet(blks[edge_dst[i]].in, blks[edge_src[i]].out,
                        ZJS_LOCALS, &ch);
            if (ch)
                changed = 1;
        }
        if (!changed)
            break;
    }
    c->nblk = nblk;
}

/* ---------------- the compiler ---------------- */

static int jcompile(struct zjs *j, uint32_t code_off, uint32_t code_end,
                    const struct zjs_obj *f, int32_t *native_off) {
    static struct jctx c;
    struct asm *a;
    uint32_t bc, i;
    uint32_t epi_pos;

    if (!j || !j->jit_code || code_end > j->code_len || code_off >= code_end)
        return -ZD_EINVAL;
    if (native_off)
        *native_off = -1;

    c.j = j;
    c.code_off = code_off;
    c.code_end = code_end;
    c.nfix = 0;
    c.n_epi = 0;
    c.f = f;
    c.n_deopt = 0;
    c.asp = 0;
    a = &c.a;

    /* W^X: each function owns whole pages.  The previous function's pages
     * were sealed RX; round the cursor up past them (the gap is sealed
     * dead space).  The tail pages we are about to write stay RW. */
    j->jit_used = (j->jit_used + 4095u) & ~4095u;
    if (j->jit_used >= j->jit_cap)
        return -ZD_ENOSPC;
    a->buf = j->jit_code + j->jit_used;
    a->cap = j->jit_cap - j->jit_used;
    a->len = 0;
    a->err = 0;
    for (i = 0; i < ZJS_CODE_ARENA; ++i)
        c.map[i] = 0xffffffffu;

    /* randomized layout: random-length INT3 pad before the prologue; the
     * CFI entry is registered after it (misaligned entries land on INT3) */
    c.entry_off = 1u + (uint32_t)(jit_rand(j) & 15u);
    for (i = 0; i < c.entry_off; ++i)
        a_b(a, 0xCC);

    if (f) {
        jit_analyze(&c);
        for (i = 0; i < ZJS_LOCALS; ++i)
            c.slot_ty[i] = (c.blk_cache[0].in[i] == AS_NUM) ? 1 : 0;
        e_prologue(a);
        e_arg_guards(&c);
    } else {
        e_prologue(a);
    }

    bc = code_off;
    while (bc < code_end && !a->err) {
        uint8_t op = j->code[bc];
        uint8_t n32 = op_u32s(op);
        uint32_t opnd[4], k;

        c.map[bc] = a->len;
        if (f) {
            /* block entry: converged slot types; conservative marks */
            int32_t bi = blk_find(c.blk_cache, c.nblk, bc);
            if (bi >= 0) {
                for (i = 0; i < ZJS_LOCALS; ++i)
                    c.slot_ty[i] = (c.blk_cache[bi].in[i] == AS_NUM) ? 1 : 0;
                c.asp = 0;
            }
            /* ops without a mark model flush before executing */
            if (!(op == ZJS_OP_PUSH_NUM || op == ZJS_OP_PUSH_STR ||
                  op == ZJS_OP_PUSH_UNDEF || op == ZJS_OP_PUSH_NULL ||
                  op == ZJS_OP_PUSH_TRUE || op == ZJS_OP_PUSH_FALSE ||
                  op == ZJS_OP_POP || op == ZJS_OP_GET_LOCAL ||
                  op == ZJS_OP_SET_LOCAL ||
                  (op >= ZJS_OP_ADD && op <= ZJS_OP_GE)))
                c.asp = 0;
        }
        /* resolve forward fixups targeted here */
        for (i = 0; i < c.nfix; ++i) {
            if (c.fixes[i].target == bc) {
                a_patch_u32(a, c.fixes[i].at, a->len);
                c.fixes[i].at = 0xffffffffu;
            }
        }
        for (k = 0; k < n32; ++k)
            opnd[k] = u32_at(j->code, bc + 1 + 4 * k);
        bc += 1 + 4 * n32;

        switch (op) {
        case ZJS_OP_NOP:
            break;
        case ZJS_OP_PUSH_UNDEF:
            e_push_imm(a, (uint32_t)ZJS_T_UNDEFINED, 0, j->jit_blind);
            if (f)
                as_push(&c, AS_UNK);
            break;
        case ZJS_OP_PUSH_NULL:
            e_push_imm(a, (uint32_t)ZJS_T_NULL, 0, j->jit_blind);
            if (f)
                as_push(&c, AS_UNK);
            break;
        case ZJS_OP_PUSH_TRUE:
            e_push_imm(a, (uint32_t)ZJS_T_BOOL, 1, j->jit_blind);
            if (f)
                as_push(&c, AS_UNK);
            break;
        case ZJS_OP_PUSH_FALSE:
            e_push_imm(a, (uint32_t)ZJS_T_BOOL, 0, j->jit_blind);
            if (f)
                as_push(&c, AS_UNK);
            break;
        case ZJS_OP_PUSH_NUM: {
            double d = opnd[0] < 2048 ? j->numbers[opnd[0]] : 0.0;
            uint64_t bits = 0;
            zd_memcpy(&bits, &d, sizeof(bits));
            e_push_imm(a, (uint32_t)ZJS_T_NUMBER, bits, j->jit_blind);
            if (f)
                as_push(&c, AS_NUM);
            break;
        }
        case ZJS_OP_PUSH_STR:
            e_push_imm(a, (uint32_t)ZJS_T_STRING, opnd[0], j->jit_blind);
            if (f)
                as_push(&c, AS_UNK);
            break;
        case ZJS_OP_POP:
            x_sub_ri8(a, 14, 16);
            if (f)
                (void)as_pop(&c);
            break;
        case ZJS_OP_DUP:
            e_push_copy(a, 14, -16);
            break;
        case ZJS_OP_DUP2:
            e_copy16(a, 14, 0, 14, -32);
            e_copy16(a, 14, 16, 14, -16);
            x_add_ri8(a, 14, 32);
            break;
        case ZJS_OP_SWAP:
            x_load_r(a, 0, 14, -32);   /* rax = a (type word) */
            x_load_r(a, 2, 14, -24);   /* rdx = a.u */
            x_load_r(a, 1, 14, -16);   /* rcx = b */
            x_load_r(a, 8, 14, -8);    /* r8  = b.u */
            x_store_r(a, 14, -32, 1);
            x_store_r(a, 14, -24, 8);
            x_store_r(a, 14, -16, 0);
            x_store_r(a, 14, -8, 2);
            break;
        case ZJS_OP_GET_THIS: {
            /* value = stack[rbx] */
            x_lea_scaled(a, 1, 3, 13, 0); /* lea rcx, [r13+rbx*16] */
            e_push_copy(a, 1, 0);
            break;
        }
        case ZJS_OP_ADD:
        case ZJS_OP_SUB:
        case ZJS_OP_MUL:
        case ZJS_OP_DIV:
        case ZJS_OP_MOD: {
            int typed = 0;
            if (f) {
                uint8_t mb = as_pop(&c), ma = as_pop(&c);
                typed = (ma == AS_NUM && mb == AS_NUM && op != ZJS_OP_MOD);
            }
            if (typed && op <= ZJS_OP_DIV) {
                e_arith_typed(a, op);
                if (f)
                    as_push(&c, AS_NUM);
            } else if (op == ZJS_OP_MOD) {
                x_mov_ri(a, 2, ZJS_OP_MOD);
                e_helper_call(a, (void *)(uintptr_t)zjs_jh_binop);
                if (f)
                    as_push(&c, AS_UNK);
            } else {
                e_arith(&c, op);
                if (f)
                    as_push(&c, AS_UNK); /* slow path may concat */
            }
            break;
        }
        case ZJS_OP_EQ:
        case ZJS_OP_NE:
        case ZJS_OP_LT:
        case ZJS_OP_LE:
        case ZJS_OP_GT:
        case ZJS_OP_GE: {
            int typed = 0;
            if (f) {
                uint8_t mb = as_pop(&c), ma = as_pop(&c);
                typed = (ma == AS_NUM && mb == AS_NUM);
            }
            if (typed) {
                e_cmp_typed(a, op);
            } else {
                e_cmp(&c, op);
            }
            if (f)
                as_push(&c, AS_UNK);
            break;
        }
        case ZJS_OP_NOT:
            x_mov_ri(a, 2, 0);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_not);
            break;
        case ZJS_OP_NEG:
            x_mov_ri(a, 2, 0);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_neg);
            break;
        case ZJS_OP_JMP:
            jctx_jump(&c, x_jmp(a), opnd[0]);
            break;
        case ZJS_OP_JMP_IF_FALSE:
        case ZJS_OP_JMP_IF_TRUE:
        case ZJS_OP_JMP_IF_FALSE_KEEP:
        case ZJS_OP_JMP_IF_TRUE_KEEP:
            e_jumpif(&c, op, opnd[0]);
            break;
        case ZJS_OP_CALL:
        case ZJS_OP_CALL_NEW:
            x_mov_ri_bl(a, 2, opnd[0], j->jit_blind); /* rdx = argc */
            x_mov_ri(a, 1, /*rcx: 4th arg*/ op == ZJS_OP_CALL_NEW); /* rcx = is_new */
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_call);
            break;
        case ZJS_OP_RET:
        case ZJS_OP_HALT: {
            /* *r15 = top value ; jmp epilogue */
            e_copy16(a, 15, 0, 14, -16);
            if (c.n_epi < 64) {
                c.epilogue_fix[c.n_epi++] = x_jmp(a);
            } else {
                a->err = 1;
            }
            break;
        }
        case ZJS_OP_GET_LOCAL:
            if (opnd[0] >= ZJS_LOCALS) { a->err = 1; break; }
            e_local_addr(a, opnd[0]);
            e_push_copy(a, 1, 0);
            if (f)
                as_push(&c, (opnd[0] < ZJS_LOCALS && c.slot_ty[opnd[0]] == 1)
                                ? AS_NUM
                                : AS_UNK);
            break;
        case ZJS_OP_SET_LOCAL:
            if (opnd[0] >= ZJS_LOCALS) { a->err = 1; break; }
            e_local_addr(a, opnd[0]);
            e_copy16(a, 1, 0, 14, -16);
            if (f) {
                uint8_t m = as_pop(&c);
                if (opnd[0] < ZJS_LOCALS)
                    c.slot_ty[opnd[0]] = (m == AS_NUM) ? 1 : 0;
                as_push(&c, m);
            }
            break;
        case ZJS_OP_GET_GLOBAL:
            x_mov_ri_bl(a, 2, opnd[0], j->jit_blind);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_get_global);
            break;
        case ZJS_OP_SET_GLOBAL:
            x_mov_ri_bl(a, 2, opnd[0], j->jit_blind);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_set_global);
            break;
        case ZJS_OP_GET_PROP:
            e_getprop_fast(a, bc % ZJS_IC, opnd[0], j->jit_blind);
            break;
        case ZJS_OP_SET_PROP:
            e_setprop_fast(a, bc % ZJS_IC, opnd[0], j->jit_blind);
            break;
        case ZJS_OP_GET_ELEM:
            e_getelem_fast(a);
            break;
        case ZJS_OP_SET_ELEM:
            e_setelem_fast(a);
            break;
        case ZJS_OP_NEW_OBJECT:
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_new_object);
            break;
        case ZJS_OP_NEW_ARRAY:
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_new_array);
            break;
        case ZJS_OP_PUSH_FUNC:
            x_mov_ri_bl(a, 2, opnd[0], j->jit_blind);
            x_mov_ri_bl(a, 1, /*rcx: 4th arg*/ opnd[1], j->jit_blind);
            x_mov_ri_bl(a, 8, opnd[2], j->jit_blind);
            x_mov_ri_bl(a, 9, opnd[3], j->jit_blind);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_push_func);
            break;
        default:
            a->err = 1;
            break;
        }
    }

    /* resolve any remaining fixups to region end (shouldn't happen) */
    for (i = 0; i < c.nfix; ++i)
        if (c.fixes[i].at != 0xffffffffu)
            a_patch_u32(a, c.fixes[i].at, a->len);

    epi_pos = a->len;
    e_epilogue(a);
    for (i = 0; i < c.n_epi; ++i)
        a_patch_u32(a, c.epilogue_fix[i], epi_pos);

    if (f && !a->err) {
        /* shared deopt exit: set j->jit_deopt = 1, leave via the
         * epilogue with the stack exactly as entered */
        uint32_t deopt_pos = a->len;
        x_mov_ri(a, 0, 1);
        x_store32(a, 12, OFF_DEOPT, 0); /* mov [r12+OFF_DEOPT], eax */
        a_patch_u32(a, x_jmp(a), epi_pos);
        for (i = 0; i < c.n_deopt; ++i)
            a_patch_u32(a, c.deopt_fix[i], deopt_pos);
    }

    if (a->err || a->len > a->cap)
        return -ZD_ENOSPC;
    if (native_off)
        *native_off = (int32_t)(j->jit_used + c.entry_off);
    j->jit_used += a->len;
    /* CFI: only registered entry offsets may be called (past the pad) */
    if (j->jit_nent < 32) {
        j->jit_ent[j->jit_nent] =
            (uint32_t)(native_off ? *native_off
                                  : (int32_t)(j->jit_used - a->len + c.entry_off));
        j->jit_nent++;
    }
    /* W^X: seal this function's pages RX (whole pages, never RWX) */
    jit_prot(a->buf, a->len, 0);
    j->stats.jit_compiles++;
    return 0;
}

int zjs_jit_compile(struct zjs *j, uint32_t code_off, uint32_t code_end,
                    int32_t *native_off) {
    return jcompile(j, code_off, code_end, NULL, native_off);
}

int zjs_jit_compile_hot(struct zjs *j, const struct zjs_obj *f,
                        int32_t *native_off) {
    if (!f || !j)
        return -ZD_EINVAL;
    return jcompile(j, f->code_off, f->code_end, f, native_off);
}

int zjs_jit_valid_entry(const struct zjs *j, int32_t off) {
    uint32_t i;
    if (!j || off < 0 || (uint32_t)off >= j->jit_used)
        return 0;
    /* entries are registered in arena order; the newest is the hot one */
    if (j->jit_nent && j->jit_ent[j->jit_nent - 1] == (uint32_t)off)
        return 1;
    for (i = 0; i + 1 < j->jit_nent; ++i)
        if (j->jit_ent[i] == (uint32_t)off)
            return 1;
    return 0;
}

/* ---------------- engine glue ---------------- */

int zjs_jit_init(struct zjs *j, void *exec_buf, uint32_t cap) {
    if (!j || !exec_buf || cap < 4096)
        return -ZD_EINVAL;
    j->jit_code = (uint8_t *)exec_buf;
    j->jit_cap = cap;
    j->jit_used = 0;
    j->jit_force_interp = 0;
    {
        uint32_t k;
        for (k = 0; k < ZJS_IC; ++k) {
            j->ic[k].shape = 0xffffu; /* never matches a real shape */
            j->ic[k].idx = 0;
            j->ic[k].name = 0;
        }
    }
    /* unseal any previous code: the buffer starts writable again */
    jit_prot((uint8_t *)exec_buf, cap, 1);
    /* default per-run seed when the caller did not provide one */
    if (!j->jit_blind)
        zjs_jit_seed(j, (uint64_t)(uintptr_t)j ^ ((uint64_t)(uintptr_t)exec_buf << 17));
    zjs_jit_invalidate(j);
    return 0;
}

void zjs_jit_invalidate(struct zjs *j) {
    uint32_t i;
    if (!j)
        return;
    if (j->jit_code && j->jit_cap)
        jit_prot(j->jit_code, j->jit_cap, 1); /* unseal: writes will resume */
    j->jit_used = 0;
    j->jit_nent = 0;
    j->jit_deopt = 0;
    for (i = 0; i < ZJS_OBJECTS; ++i) {
        if (j->objects[i].used) {
            j->objects[i].jit_off = -1;
            j->objects[i].call_count = 0;
            j->objects[i].tier = 0;
        }
    }
}
