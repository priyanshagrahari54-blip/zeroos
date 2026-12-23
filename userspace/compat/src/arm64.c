/* Small AArch64 semantics oracle for translator bring-up. */
#include <zeroos/compat/arm64.h>

enum zarm64_op {
    ZARM64_OP_NOP,
    ZARM64_OP_MOVZ,
    ZARM64_OP_MOVK,
    ZARM64_OP_ADD_IMM,
    ZARM64_OP_SUB_IMM,
    ZARM64_OP_B,
    ZARM64_OP_BL,
    ZARM64_OP_RET
};

struct zarm64_decoded {
    enum zarm64_op op;
    uint8_t rd;
    uint8_t rn;
    uint8_t width;
    uint8_t shift;
    uint16_t immediate;
    int64_t branch_offset;
};

static int decode(uint32_t word, struct zarm64_decoded *out) {
    uint32_t sf;
    uint32_t hw;
    uint32_t imm12;

    if (!out)
        return ZARM64_BADARG;
    if (word == 0xd503201fU) {
        out->op = ZARM64_OP_NOP;
        return ZARM64_OK;
    }

    /* MOVZ/MOVK, W/X forms. MOVN and reserved W shifts are rejected. */
    sf = word >> 31;
    hw = (word >> 21) & 3U;
    if ((word & 0x7f800000U) == 0x52800000U ||
        (word & 0x7f800000U) == 0x72800000U) {
        if (!sf && hw > 1U)
            return ZARM64_UNSUPPORTED;
        out->op = (word & 0x7f800000U) == 0x52800000U ?
                  ZARM64_OP_MOVZ : ZARM64_OP_MOVK;
        out->rd = (uint8_t)(word & 31U);
        out->width = sf ? 64U : 32U;
        out->shift = (uint8_t)(hw * 16U);
        out->immediate = (uint16_t)((word >> 5) & 0xffffU);
        return ZARM64_OK;
    }

    /* ADD/SUB (immediate), S=0. Register 31 denotes SP for this form. */
    if ((word & 0x1f800000U) == 0x11000000U) {
        if ((word & (1U << 29)) != 0)
            return ZARM64_UNSUPPORTED; /* flag-setting form not in this POC */
        out->op = (word & (1U << 30)) ?
                  ZARM64_OP_SUB_IMM : ZARM64_OP_ADD_IMM;
        out->rd = (uint8_t)(word & 31U);
        out->rn = (uint8_t)((word >> 5) & 31U);
        out->width = sf ? 64U : 32U;
        out->shift = (word & (1U << 22)) ? 12U : 0U;
        imm12 = (word >> 10) & 0xfffU;
        out->immediate = (uint16_t)imm12;
        return ZARM64_OK;
    }

    /* B/BL: sign-extend imm26 and scale by four bytes. */
    if ((word & 0x7c000000U) == 0x14000000U) {
        int64_t imm26 = (int64_t)(word & 0x03ffffffU);
        if (imm26 & (1LL << 25))
            imm26 -= (1LL << 26);
        out->op = (word & 0x80000000U) ? ZARM64_OP_BL : ZARM64_OP_B;
        out->branch_offset = imm26 * 4;
        return ZARM64_OK;
    }

    /* RET Xn; the register number is bits 9:5. */
    if ((word & 0xfffffc1fU) == 0xd65f0000U) {
        out->op = ZARM64_OP_RET;
        out->rn = (uint8_t)((word >> 5) & 31U);
        return ZARM64_OK;
    }
    return ZARM64_UNSUPPORTED;
}

static uint64_t read_sp_or_x(const struct zarm64_state *state, uint8_t reg,
                             int register_31_is_sp) {
    if (reg == 31U)
        return register_31_is_sp ? state->sp : 0;
    return state->x[reg];
}

static void write_sp_or_x(struct zarm64_state *state, uint8_t reg,
                          int register_31_is_sp, uint64_t value) {
    if (reg == 31U) {
        if (register_31_is_sp)
            state->sp = value;
        return; /* otherwise XZR: discard */
    }
    state->x[reg] = value;
}

int zarm64_step(const uint32_t *code, uint32_t code_words,
                struct zarm64_state *state) {
    struct zarm64_decoded insn;
    uint64_t code_bytes;
    uint64_t next_pc;
    uint32_t word;
    uint64_t lhs;
    uint64_t rhs;
    uint64_t result;
    int rc;

    if (!code || !state || !code_words)
        return ZARM64_BADARG;
    code_bytes = (uint64_t)code_words * 4ULL;
    if ((state->pc & 3ULL) || state->pc >= code_bytes)
        return ZARM64_PC_RANGE;
    word = code[state->pc / 4ULL];
    rc = decode(word, &insn);
    if (rc != ZARM64_OK)
        return rc;
    next_pc = state->pc + 4ULL;

    switch (insn.op) {
    case ZARM64_OP_NOP:
        state->pc = next_pc;
        return ZARM64_OK;
    case ZARM64_OP_MOVZ:
    case ZARM64_OP_MOVK: {
        uint64_t lane_mask = 0xffffULL << insn.shift;
        uint64_t value = (uint64_t)insn.immediate << insn.shift;
        if (insn.op == ZARM64_OP_MOVK)
            value = (read_sp_or_x(state, insn.rd, 0) & ~lane_mask) | value;
        if (insn.width == 32U)
            value = (uint32_t)value;
        write_sp_or_x(state, insn.rd, 0, value);
        state->pc = next_pc;
        return ZARM64_OK;
    }
    case ZARM64_OP_ADD_IMM:
    case ZARM64_OP_SUB_IMM:
        lhs = read_sp_or_x(state, insn.rn, 1);
        rhs = (uint64_t)insn.immediate << insn.shift;
        result = insn.op == ZARM64_OP_ADD_IMM ? lhs + rhs : lhs - rhs;
        if (insn.width == 32U)
            result = (uint32_t)result;
        write_sp_or_x(state, insn.rd, 1, result);
        state->pc = next_pc;
        return ZARM64_OK;
    case ZARM64_OP_B:
    case ZARM64_OP_BL:
        if (insn.branch_offset < 0 &&
            (uint64_t)(-insn.branch_offset) > state->pc)
            return ZARM64_PC_RANGE;
        if (insn.op == ZARM64_OP_BL)
            state->x[30] = next_pc;
        state->pc = insn.branch_offset < 0 ?
                    state->pc - (uint64_t)(-insn.branch_offset) :
                    state->pc + (uint64_t)insn.branch_offset;
        return ZARM64_OK;
    case ZARM64_OP_RET:
        state->pc = read_sp_or_x(state, insn.rn, 0);
        return ZARM64_STOP;
    default:
        return ZARM64_UNSUPPORTED;
    }
}

int zarm64_run(const uint32_t *code, uint32_t code_words,
               struct zarm64_state *state, uint32_t max_steps,
               uint32_t *out_steps) {
    uint32_t steps;
    int rc;

    if (out_steps)
        *out_steps = 0;
    if (!code || !state || !code_words || !max_steps)
        return ZARM64_BADARG;
    for (steps = 0; steps < max_steps; ++steps) {
        rc = zarm64_step(code, code_words, state);
        if (rc == ZARM64_STOP) {
            if (out_steps)
                *out_steps = steps + 1U;
            return ZARM64_OK;
        }
        if (rc != ZARM64_OK) {
            if (out_steps)
                *out_steps = steps;
            return rc;
        }
    }
    if (out_steps)
        *out_steps = max_steps;
    return ZARM64_STEP_LIMIT;
}
