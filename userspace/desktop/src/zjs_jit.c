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

/* ---------------- compile state ---------------- */

#define JIT_MAX_FIX 256

struct jit_fix {
    uint32_t at;      /* native rel32 slot */
    uint32_t target;  /* bytecode offset */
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
};

/* field offsets inside struct zjs */
#define OFF_SP   ((int32_t)offsetof(struct zjs, sp))
#define OFF_FRC  ((int32_t)offsetof(struct zjs, frame_count))
#define OFF_FRM  ((int32_t)offsetof(struct zjs, frames))
#define OFF_STK  ((int32_t)offsetof(struct zjs, stack))
#define OFF_BSE  ((int32_t)offsetof(struct zjs_frame, base))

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

/* write a simple value (type + u) at [r14], r14 += 16 */
static void e_push_imm(struct asm *a, uint32_t type, uint64_t u) {
    x_store_i32(a, 14, 0, type);
    x_mov_ri(a, 0, u);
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
            break;
        case ZJS_OP_LE:
            x_setcc(a, 6);       /* setbe */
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

/* ---------------- the compiler ---------------- */

int zjs_jit_compile(struct zjs *j, uint32_t code_off, uint32_t code_end,
                    int32_t *native_off) {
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
    a = &c.a;
    a->buf = j->jit_code + j->jit_used;
    a->cap = j->jit_cap - j->jit_used;
    a->len = 0;
    a->err = 0;
    for (i = 0; i < ZJS_CODE_ARENA; ++i)
        c.map[i] = 0xffffffffu;

    e_prologue(a);

    bc = code_off;
    while (bc < code_end && !a->err) {
        uint8_t op = j->code[bc];
        uint8_t n32 = op_u32s(op);
        uint32_t opnd[4], k;

        c.map[bc] = a->len;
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
            e_push_imm(a, (uint32_t)ZJS_T_UNDEFINED, 0);
            break;
        case ZJS_OP_PUSH_NULL:
            e_push_imm(a, (uint32_t)ZJS_T_NULL, 0);
            break;
        case ZJS_OP_PUSH_TRUE:
            e_push_imm(a, (uint32_t)ZJS_T_BOOL, 1);
            break;
        case ZJS_OP_PUSH_FALSE:
            e_push_imm(a, (uint32_t)ZJS_T_BOOL, 0);
            break;
        case ZJS_OP_PUSH_NUM: {
            double d = opnd[0] < 256 ? j->numbers[opnd[0]] : 0.0;
            uint64_t bits = 0;
            zd_memcpy(&bits, &d, sizeof(bits));
            e_push_imm(a, (uint32_t)ZJS_T_NUMBER, bits);
            break;
        }
        case ZJS_OP_PUSH_STR:
            e_push_imm(a, (uint32_t)ZJS_T_STRING, opnd[0]);
            break;
        case ZJS_OP_POP:
            x_sub_ri8(a, 14, 16);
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
            e_arith(&c, ZJS_OP_ADD);
            break;
        case ZJS_OP_SUB:
            e_arith(&c, ZJS_OP_SUB);
            break;
        case ZJS_OP_MUL:
            e_arith(&c, ZJS_OP_MUL);
            break;
        case ZJS_OP_DIV:
            e_arith(&c, ZJS_OP_DIV);
            break;
        case ZJS_OP_MOD:
            x_mov_ri(a, 2, ZJS_OP_MOD);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_binop);
            break;
        case ZJS_OP_EQ:
        case ZJS_OP_NE:
        case ZJS_OP_LT:
        case ZJS_OP_LE:
        case ZJS_OP_GT:
        case ZJS_OP_GE:
            e_cmp(&c, op);
            break;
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
            x_mov_ri(a, 2, opnd[0]);              /* rdx = argc */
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
            e_local_addr(a, opnd[0]);
            e_push_copy(a, 1, 0);
            break;
        case ZJS_OP_SET_LOCAL:
            e_local_addr(a, opnd[0]);
            e_copy16(a, 1, 0, 14, -16);
            break;
        case ZJS_OP_GET_GLOBAL:
            x_mov_ri(a, 2, opnd[0]);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_get_global);
            break;
        case ZJS_OP_SET_GLOBAL:
            x_mov_ri(a, 2, opnd[0]);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_set_global);
            break;
        case ZJS_OP_GET_PROP:
            x_mov_ri(a, 2, opnd[0]);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_get_prop);
            break;
        case ZJS_OP_SET_PROP:
            x_mov_ri(a, 2, opnd[0]);
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_set_prop);
            break;
        case ZJS_OP_GET_ELEM:
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_get_elem);
            break;
        case ZJS_OP_SET_ELEM:
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_set_elem);
            break;
        case ZJS_OP_NEW_OBJECT:
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_new_object);
            break;
        case ZJS_OP_NEW_ARRAY:
            e_helper_call(a, (void *)(uintptr_t)zjs_jh_new_array);
            break;
        case ZJS_OP_PUSH_FUNC:
            x_mov_ri(a, 2, opnd[0]);
            x_mov_ri(a, 1, /*rcx: 4th arg*/ opnd[1]);
            x_mov_ri(a, 8, opnd[2]);
            x_mov_ri(a, 9, opnd[3]);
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

    if (a->err || a->len > a->cap)
        return -ZD_ENOSPC;
    if (native_off)
        *native_off = (int32_t)j->jit_used;
    j->jit_used += a->len;
    j->stats.jit_compiles++;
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
    zjs_jit_invalidate(j);
    return 0;
}

void zjs_jit_invalidate(struct zjs *j) {
    uint32_t i;
    if (!j)
        return;
    j->jit_used = 0;
    for (i = 0; i < ZJS_OBJECTS; ++i) {
        if (j->objects[i].used) {
            j->objects[i].jit_off = -1;
            j->objects[i].call_count = 0;
        }
    }
}
