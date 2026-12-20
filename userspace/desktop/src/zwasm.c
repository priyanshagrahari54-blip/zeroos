/* zwasm — WebAssembly 2.0 decoder + interpreter (see zwasm.h). */
#include <zeroos/desktop/zwasm.h>

/* ---------------- LEB128 + byte readers ---------------- */

struct rdr {
    const uint8_t *p;
    uint32_t len, pos;
    int err;
};

static uint32_t rd_u(struct rdr *r) {
    uint32_t v = 0, sh = 0;
    for (;;) {
        uint8_t b;
        if (r->pos >= r->len) {
            r->err = 1;
            return 0;
        }
        b = r->p[r->pos++];
        v |= (uint32_t)(b & 0x7f) << sh;
        if (!(b & 0x80))
            return v;
        sh += 7;
        if (sh > 35) {
            r->err = 1;
            return 0;
        }
    }
}

static int32_t rd_s(struct rdr *r) {
    int32_t v = 0;
    uint32_t sh = 0;
    for (;;) {
        uint8_t b;
        if (r->pos >= r->len) {
            r->err = 1;
            return 0;
        }
        b = r->p[r->pos++];
        v |= (int32_t)(b & 0x7f) << sh;
        sh += 7;
        if (!(b & 0x80)) {
            if (sh < 32 && (b & 0x40))
                v |= -((int32_t)1 << sh);
            return v;
        }
        if (sh > 35) {
            r->err = 1;
            return 0;
        }
    }
}

static int rd_bytes(struct rdr *r, const uint8_t **out, uint32_t n) {
    if (r->pos + n > r->len) {
        r->err = 1;
        return -1;
    }
    *out = r->p + r->pos;
    r->pos += n;
    return 0;
}

static int rd_byte(struct rdr *r, uint8_t *out) {
    if (r->pos >= r->len) {
        r->err = 1;
        return -1;
    }
    *out = r->p[r->pos++];
    return 0;
}

static int rd_u32_fixed(struct rdr *r, uint32_t *out) {
    if (r->pos + 4 > r->len) {
        r->err = 1;
        return -1;
    }
    *out = (uint32_t)r->p[r->pos] | ((uint32_t)r->p[r->pos + 1] << 8) |
           ((uint32_t)r->p[r->pos + 2] << 16) |
           ((uint32_t)r->p[r->pos + 3] << 24);
    r->pos += 4;
    return 0;
}

static int rd_u64_fixed(struct rdr *r, uint64_t *out) {
    uint32_t lo, hi;
    if (rd_u32_fixed(r, &lo) || rd_u32_fixed(r, &hi))
        return -1;
    *out = (uint64_t)lo | ((uint64_t)hi << 32);
    return 0;
}

/* valtype byte -> ZW_K_* ; -1 unsupported */
static int vt_of(uint8_t b) {
    switch (b) {
    case 0x7f: return ZW_K_I32;
    case 0x7e: return ZW_K_I64;
    case 0x7d: return ZW_K_F32;
    case 0x7c: return ZW_K_F64;
    case 0x7b: return ZW_K_V128;
    case 0x70: return ZW_K_FUNCREF;
    case 0x6f: return ZW_K_EXTERNREF;
    default: return -1;
    }
}

/* ---------------- instruction decode ---------------- */

struct ctr { /* open control block during decode */
    uint32_t ins;      /* ZW_OP_BLOCK/LOOP/IF ins index */
    uint32_t kind;     /* 0 block/loop, 1 if */
    uint32_t else_at;  /* patched */
    uint32_t arity;
};

static int dec_body(struct zwasm_module *m, struct rdr *r, uint32_t *start_out,
                    uint32_t *end_out, uint32_t nlocals_declared,
                    uint8_t *local_k);

static int emit_ins(struct zwasm_module *m, struct zw_ins **out) {
    if (m->nins >= ZW_INS_MAX)
        return -1;
    *out = &m->ins[m->nins++];
    zd_memset(*out, 0, sizeof(**out));
    return 0;
}

/* blocktype -> arity (+kind for results); -1 error */
static int blocktype(struct zwasm_module *m, struct rdr *r,
                     uint32_t *arity, uint8_t *res_k) {
    uint8_t b;
    if (rd_byte(r, &b))
        return -1;
    if (b == 0x40) {
        *arity = 0;
        return 0;
    }
    if (vt_of(b) >= 0) {
        *arity = 1;
        *res_k = (uint8_t)vt_of(b);
        return 0;
    }
    /* type-index form: s33 */
    r->pos--; /* re-read as sleb */
    {
        int32_t t = rd_s(r);
        if (r->err || t < 0 || (uint32_t)t >= m->ntypes)
            return -1;
        *arity = m->types[t].nres;
    }
    return 0;
}

/* decode one instruction stream until the matching end; used for code
 * bodies and constant expressions (global init / offsets). */
static int dec_body(struct zwasm_module *m, struct rdr *r, uint32_t *start_out,
                    uint32_t *end_out, uint32_t nlocals_declared,
                    uint8_t *local_k) {
    struct ctr ctrl[ZW_LABELS_MAX];
    uint32_t nctrl = 0;
    (void)nlocals_declared;
    (void)local_k;

    *start_out = m->nins;
    for (;;) {
        uint8_t op;
        struct zw_ins *wi;
        uint8_t k = ZW_K_NONE;
        uint32_t a = 0, b = 0;

        if (rd_byte(r, &op))
            return -1;
        if (op == 0x0b) { /* end */
            if (emit_ins(m, &wi))
                return -1;
            wi->op = ZW_OP_END;
            if (nctrl) {
                nctrl--;
                m->ins[ctrl[nctrl].ins].b = m->nins - 1; /* end idx */
                if (ctrl[nctrl].kind == 1) {
                    /* IF false-path target: else body, or the END ins */
                    if (ctrl[nctrl].else_at) {
                        m->ins[ctrl[nctrl].else_at].a = m->nins - 1;
                        m->ins[ctrl[nctrl].ins].a = ctrl[nctrl].else_at + 1;
                    } else {
                        m->ins[ctrl[nctrl].ins].a = m->nins - 1;
                    }
                }
            } else {
                *end_out = m->nins;
                return 0;
            }
            continue;
        }
        if (op == 0x05) { /* else */
            if (!nctrl || ctrl[nctrl - 1].kind != 1)
                return -1;
            if (emit_ins(m, &wi))
                return -1;
            wi->op = ZW_OP_ELSE;
            ctrl[nctrl - 1].else_at = m->nins - 1;
            /* the IF ins jumps to after-end when condition false:
             * patched at end via .b; the ELSE jumps over else-body to end */
            continue;
        }

        if (emit_ins(m, &wi))
            return -1;

        switch (op) {
        case 0x00: wi->op = ZW_OP_UNREACHABLE; continue;
        case 0x01: wi->op = ZW_OP_NOP; continue;
        case 0x02: case 0x03: case 0x04: { /* block loop if */
            uint8_t rk = ZW_K_NONE;
            uint32_t ar = 0;
            if (nctrl >= ZW_LABELS_MAX)
                return -1;
            if (blocktype(m, r, &ar, &rk))
                return -1;
            wi->op = (uint8_t)(op == 0x02 ? ZW_OP_BLOCK
                                          : (op == 0x03 ? ZW_OP_LOOP
                                                        : ZW_OP_IF));
            wi->k = rk;
            wi->a = 0;   /* loop: br target patched to its own start */
            wi->b = 0;   /* end idx, patched at end */
            if (op == 0x03)
                wi->a = m->nins - 1;
            ctrl[nctrl].ins = m->nins - 1;
            ctrl[nctrl].kind = (op == 0x04) ? 1u : 0u;
            ctrl[nctrl].else_at = 0;
            ctrl[nctrl].arity = ar;
            nctrl++;
            continue;
        }
        case 0x0c: case 0x0d: { /* br, br_if */
            uint32_t depth = rd_u(r);
            wi->op = op == 0x0c ? ZW_OP_BR : ZW_OP_BR_IF;
            if (r->err)
                return -1;
            if (depth > nctrl) /* depth == nctrl targets the function label */
                return -1;
            if (depth < nctrl) {
                struct ctr *t = &ctrl[nctrl - 1 - depth];
                wi->a = t->ins;
            } else {
                wi->a = 0xffffffffu;
            }
            wi->aux = (uint16_t)depth;
            continue;
        }
        case 0x0e: { /* br_table */
            uint32_t n = rd_u(r), i;
            uint32_t default_depth;
            if (r->err || n > 64)
                return -1;
            if (n > nctrl)
                return -1;
            /* encode: a = default ctrl ins; b = first of n entries stored
             * as following ZW_OP_NOP-ish?  keep simple: only up to 4
             * targets in aux/b, n in k; larger tables unsupported */
            if (n > 3)
                return -1;
            wi->op = ZW_OP_BR_TABLE;
            wi->k = (uint8_t)n;
            for (i = 0; i < n; ++i) {
                uint32_t d = rd_u(r);
                uint32_t tgt;
                if (r->err || d > nctrl)
                    return -1;
                tgt = d < nctrl ? ctrl[nctrl - 1 - d].ins : 0xffffffffu;
                if (i == 0)
                    wi->a = tgt;
                if (i == 1)
                    wi->b = tgt;
                if (i == 2)
                    wi->aux = (uint16_t)tgt;
            }
            default_depth = rd_u(r);
            if (r->err || default_depth > nctrl)
                return -1;
            wi->k = (uint8_t)((n & 0x0f) | 0x80); /* mark has-default */
            /* stash default in a separate way: use the ins AFTER (END) */
            if (emit_ins(m, &wi))
                return -1;
            wi->op = ZW_OP_NOP;
            wi->a = default_depth < nctrl
                        ? ctrl[nctrl - 1 - default_depth].ins
                        : 0xffffffffu;
            continue;
        }
        case 0x0f: wi->op = ZW_OP_RETURN; continue;
        case 0x10: { /* call */
            uint32_t idx = rd_u(r);
            if (r->err || idx >= ZW_MAX_FUNCS)
                return -1;
            wi->op = ZW_OP_CALL;
            wi->a = idx;
            continue;
        }
        case 0x11: { /* call_indirect */
            uint32_t tidx = rd_u(r), tbl = rd_u(r);
            if (r->err || tidx >= ZW_MAX_TYPES || tbl >= ZW_MAX_TABLES)
                return -1;
            wi->op = ZW_OP_CALL_INDIRECT;
            wi->a = tidx;
            wi->b = tbl;
            continue;
        }
        case 0x1a: wi->op = ZW_OP_DROP; continue;
        case 0x1b: wi->op = ZW_OP_SELECT; continue;
        case 0x1c: { /* select t */
            uint32_t n = rd_u(r), i;
            if (r->err || n != 1)
                return -1;
            for (i = 0; i < n; ++i) {
                uint8_t vt;
                if (rd_byte(r, &vt) || vt_of(vt) < 0)
                    return -1;
                wi->k = (uint8_t)vt_of(vt);
            }
            wi->op = ZW_OP_SELECT;
            continue;
        }
        case 0x20: case 0x21: case 0x22: {
            uint32_t idx = rd_u(r);
            if (r->err)
                return -1;
            wi->op = (uint8_t)(op == 0x20 ? ZW_OP_LOCAL_GET
                              : op == 0x21 ? ZW_OP_LOCAL_SET
                                           : ZW_OP_LOCAL_TEE);
            wi->a = idx;
            continue;
        }
        case 0x23: case 0x24: {
            uint32_t idx = rd_u(r);
            if (r->err)
                return -1;
            wi->op = op == 0x23 ? ZW_OP_GLOBAL_GET : ZW_OP_GLOBAL_SET;
            wi->a = idx;
            continue;
        }
        default:
            break; /* handled below */
        }
        if (r->err)
            return -1;

        /* memory + numeric + rest */
        {
            /* loads/stores: align, offset */
            static const struct { uint8_t op; uint8_t k; uint8_t load; } ls[] = {
                {0x28, ZW_K_I32, 1}, {0x29, ZW_K_I64, 1}, {0x2a, ZW_K_F32, 1},
                {0x2b, ZW_K_F64, 1}, {0x2c, ZW_K_I32, 1}, {0x2d, ZW_K_I32, 1},
                {0x2e, ZW_K_I64, 1}, {0x2f, ZW_K_I64, 1}, {0x30, ZW_K_I32, 1},
                {0x31, ZW_K_I32, 1}, {0x32, ZW_K_I64, 1}, {0x33, ZW_K_I64, 1},
                {0x34, ZW_K_I64, 1}, {0x35, ZW_K_I64, 1},
                {0x36, ZW_K_I32, 0}, {0x37, ZW_K_I64, 0}, {0x38, ZW_K_F32, 0},
                {0x39, ZW_K_F64, 0}, {0x3a, ZW_K_I32, 0}, {0x3b, ZW_K_I32, 0},
                {0x3c, ZW_K_I64, 0}, {0x3d, ZW_K_I64, 0}, {0x3e, ZW_K_I64, 0},
            };
            uint32_t i;
            int handled = 0;

            for (i = 0; i < sizeof(ls) / sizeof(ls[0]); ++i) {
                if (op == ls[i].op) {
                    uint32_t al = rd_u(r), off = rd_u(r);
                    if (r->err)
                        return -1;
                    wi->op = ls[i].load ? ZW_OP_LOAD : ZW_OP_STORE;
                    wi->k = ls[i].k;
                    /* aux: opcode index for width/sign */
                    wi->aux = (uint16_t)(op - 0x28);
                    wi->a = off;
                    wi->b = al;
                    handled = 1;
                    break;
                }
            }
            if (handled)
                continue;

            switch (op) {
            case 0x3f: wi->op = ZW_OP_MEMORY_SIZE; wi->b = rd_u(r); break;
            case 0x40: wi->op = ZW_OP_MEMORY_GROW; wi->b = rd_u(r); break;
            case 0x41: k = ZW_K_I32; a = (uint32_t)rd_s(r); goto constop;
            case 0x42: k = ZW_K_I64; {
                uint64_t v = (uint64_t)rd_s(r);
                a = (uint32_t)v;
                b = (uint32_t)(v >> 32);
                goto constop;
            }
            case 0x43: { k = ZW_K_F32; if (rd_u32_fixed(r, &a)) return -1; goto constop; }
            case 0x44: { k = ZW_K_F64; { uint64_t v; if (rd_u64_fixed(r, &v)) return -1; a = (uint32_t)v; b = (uint32_t)(v >> 32); } goto constop; }
            constop:
                wi->op = ZW_OP_CONST;
                wi->k = k;
                wi->a = a;
                wi->b = b;
                if (r->err)
                    return -1;
                break;
            case 0x45: wi->op = ZW_OP_EQZ; k = ZW_K_I32; goto typed1;
            case 0x50: wi->op = ZW_OP_EQZ; k = ZW_K_I64; goto typed1;
            case 0x46: case 0x47: case 0x48: case 0x49: case 0x4a:
            case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f: {
                static const uint8_t cmp_tab[10] = {
                    ZW_OP_EQ, ZW_OP_NE, ZW_OP_LT, ZW_OP_LT, ZW_OP_GT,
                    ZW_OP_GT, ZW_OP_LE, ZW_OP_LE, ZW_OP_GE, ZW_OP_GE
                };
                uint32_t s = op - 0x46;
                wi->op = cmp_tab[s];
                wi->aux = (uint16_t)(s >= 2 ? (1u - (s & 1u)) : 0u);
                wi->k = ZW_K_I32;
                continue;
            }
            case 0x51: case 0x52: case 0x53: case 0x54: case 0x55:
            case 0x56: case 0x57: case 0x58: case 0x59: case 0x5a: {
                static const uint8_t cmp_tab64[10] = {
                    ZW_OP_EQ, ZW_OP_NE, ZW_OP_LT, ZW_OP_LT, ZW_OP_GT,
                    ZW_OP_GT, ZW_OP_LE, ZW_OP_LE, ZW_OP_GE, ZW_OP_GE
                };
                uint32_t s = op - 0x51;
                wi->op = cmp_tab64[s];
                wi->aux = (uint16_t)(s >= 2 ? (1u - (s & 1u)) : 0u);
                wi->k = ZW_K_I64;
                continue;
            }
            case 0x5b: k = ZW_K_F32; wi->op = ZW_OP_EQ; goto typed2;
            case 0x5c: k = ZW_K_F32; wi->op = ZW_OP_NE; goto typed2;
            case 0x5d: k = ZW_K_F32; wi->op = ZW_OP_LT; goto typed2;
            case 0x5e: k = ZW_K_F32; wi->op = ZW_OP_LE; goto typed2;
            case 0x5f: k = ZW_K_F32; wi->op = ZW_OP_GT; goto typed2;
            case 0x60: k = ZW_K_F32; wi->op = ZW_OP_GE; goto typed2;
            case 0x61: k = ZW_K_F64; wi->op = ZW_OP_EQ; goto typed2;
            case 0x62: k = ZW_K_F64; wi->op = ZW_OP_NE; goto typed2;
            case 0x63: k = ZW_K_F64; wi->op = ZW_OP_LT; goto typed2;
            case 0x64: k = ZW_K_F64; wi->op = ZW_OP_LE; goto typed2;
            case 0x65: k = ZW_K_F64; wi->op = ZW_OP_GT; goto typed2;
            case 0x66: k = ZW_K_F64; wi->op = ZW_OP_GE; goto typed2;
            case 0x67: k = ZW_K_I32; wi->op = ZW_OP_CLZ; goto typed1;
            case 0x68: k = ZW_K_I32; wi->op = ZW_OP_CTZ; goto typed1;
            case 0x69: k = ZW_K_I32; wi->op = ZW_OP_POPCNT; goto typed1;
            case 0x6a: k = ZW_K_I32; wi->op = ZW_OP_ADD; goto typed2;
            case 0x6b: k = ZW_K_I32; wi->op = ZW_OP_SUB; goto typed2;
            case 0x6c: k = ZW_K_I32; wi->op = ZW_OP_MUL; goto typed2;
            case 0x6d: k = ZW_K_I32; wi->op = ZW_OP_DIV; wi->aux = 1; goto typed2;
            case 0x6e: k = ZW_K_I32; wi->op = ZW_OP_DIV; wi->aux = 0; goto typed2;
            case 0x6f: k = ZW_K_I32; wi->op = ZW_OP_REM; wi->aux = 1; goto typed2;
            case 0x70: k = ZW_K_I32; wi->op = ZW_OP_REM; wi->aux = 0; goto typed2;
            case 0x71: k = ZW_K_I32; wi->op = ZW_OP_AND; goto typed2;
            case 0x72: k = ZW_K_I32; wi->op = ZW_OP_OR; goto typed2;
            case 0x73: k = ZW_K_I32; wi->op = ZW_OP_XOR; goto typed2;
            case 0x74: k = ZW_K_I32; wi->op = ZW_OP_SHL; goto typed2;
            case 0x75: k = ZW_K_I32; wi->op = ZW_OP_SHR; wi->aux = 1; goto typed2;
            case 0x76: k = ZW_K_I32; wi->op = ZW_OP_SHR; wi->aux = 0; goto typed2;
            case 0x77: k = ZW_K_I32; wi->op = ZW_OP_ROTL; goto typed2;
            case 0x78: k = ZW_K_I32; wi->op = ZW_OP_ROTR; goto typed2;
            case 0x79: k = ZW_K_I64; wi->op = ZW_OP_CLZ; goto typed1;
            case 0x7a: k = ZW_K_I64; wi->op = ZW_OP_CTZ; goto typed1;
            case 0x7b: k = ZW_K_I64; wi->op = ZW_OP_POPCNT; goto typed1;
            case 0x7c: k = ZW_K_I64; wi->op = ZW_OP_ADD; goto typed2;
            case 0x7d: k = ZW_K_I64; wi->op = ZW_OP_SUB; goto typed2;
            case 0x7e: k = ZW_K_I64; wi->op = ZW_OP_MUL; goto typed2;
            case 0x7f: k = ZW_K_I64; wi->op = ZW_OP_DIV; wi->aux = 1; goto typed2;
            case 0x80: k = ZW_K_I64; wi->op = ZW_OP_DIV; wi->aux = 0; goto typed2;
            case 0x81: k = ZW_K_I64; wi->op = ZW_OP_REM; wi->aux = 1; goto typed2;
            case 0x82: k = ZW_K_I64; wi->op = ZW_OP_REM; wi->aux = 0; goto typed2;
            case 0x83: k = ZW_K_I64; wi->op = ZW_OP_AND; goto typed2;
            case 0x84: k = ZW_K_I64; wi->op = ZW_OP_OR; goto typed2;
            case 0x85: k = ZW_K_I64; wi->op = ZW_OP_XOR; goto typed2;
            case 0x86: k = ZW_K_I64; wi->op = ZW_OP_SHL; goto typed2;
            case 0x87: k = ZW_K_I64; wi->op = ZW_OP_SHR; wi->aux = 1; goto typed2;
            case 0x88: k = ZW_K_I64; wi->op = ZW_OP_SHR; wi->aux = 0; goto typed2;
            case 0x89: k = ZW_K_I64; wi->op = ZW_OP_ROTL; goto typed2;
            case 0x8a: k = ZW_K_I64; wi->op = ZW_OP_ROTR; goto typed2;
            case 0x8b: k = ZW_K_F32; wi->op = ZW_OP_ABS; goto typed1;
            case 0x8c: k = ZW_K_F32; wi->op = ZW_OP_NEG; goto typed1;
            case 0x8d: k = ZW_K_F32; wi->op = ZW_OP_CEIL; goto typed1;
            case 0x8e: k = ZW_K_F32; wi->op = ZW_OP_FLOOR; goto typed1;
            case 0x8f: k = ZW_K_F32; wi->op = ZW_OP_TRUNC_S; goto typed1;
            case 0x90: k = ZW_K_F32; wi->op = ZW_OP_NEAREST; goto typed1;
            case 0x91: k = ZW_K_F32; wi->op = ZW_OP_SQRT; goto typed1;
            case 0x92: k = ZW_K_F32; wi->op = ZW_OP_ADD; goto typed2;
            case 0x93: k = ZW_K_F32; wi->op = ZW_OP_SUB; goto typed2;
            case 0x94: k = ZW_K_F32; wi->op = ZW_OP_MUL; goto typed2;
            case 0x95: k = ZW_K_F32; wi->op = ZW_OP_DIV; goto typed2;
            case 0x96: k = ZW_K_F32; wi->op = ZW_OP_MIN; goto typed2;
            case 0x97: k = ZW_K_F32; wi->op = ZW_OP_MAX; goto typed2;
            case 0x98: k = ZW_K_F32; wi->op = ZW_OP_COPYSIGN; goto typed2;
            case 0x99: k = ZW_K_F64; wi->op = ZW_OP_ABS; goto typed1;
            case 0x9a: k = ZW_K_F64; wi->op = ZW_OP_NEG; goto typed1;
            case 0x9b: k = ZW_K_F64; wi->op = ZW_OP_CEIL; goto typed1;
            case 0x9c: k = ZW_K_F64; wi->op = ZW_OP_FLOOR; goto typed1;
            case 0x9d: k = ZW_K_F64; wi->op = ZW_OP_TRUNC_S; goto typed1;
            case 0x9e: k = ZW_K_F64; wi->op = ZW_OP_NEAREST; goto typed1;
            case 0x9f: k = ZW_K_F64; wi->op = ZW_OP_SQRT; goto typed1;
            case 0xa0: k = ZW_K_F64; wi->op = ZW_OP_ADD; goto typed2;
            case 0xa1: k = ZW_K_F64; wi->op = ZW_OP_SUB; goto typed2;
            case 0xa2: k = ZW_K_F64; wi->op = ZW_OP_MUL; goto typed2;
            case 0xa3: k = ZW_K_F64; wi->op = ZW_OP_DIV; goto typed2;
            case 0xa4: k = ZW_K_F64; wi->op = ZW_OP_MIN; goto typed2;
            case 0xa5: k = ZW_K_F64; wi->op = ZW_OP_MAX; goto typed2;
            case 0xa6: k = ZW_K_F64; wi->op = ZW_OP_COPYSIGN; goto typed2;
            case 0xa7: wi->op = ZW_OP_I32_WRAP_I64; wi->k = ZW_K_I32;
                continue;
            case 0xa8: case 0xa9: case 0xaa: case 0xab:
                wi->op = ZW_OP_TRUNC_F2I;
                wi->k = ZW_K_I32;
                wi->b = (op <= 0xa9) ? ZW_K_F32 : ZW_K_F64;
                wi->aux = (uint16_t)((op == 0xa9 || op == 0xab) ? 1 : 0);
                continue;
            case 0xac: wi->op = ZW_OP_I64_EXTEND_I32; wi->aux = 0;
                wi->k = ZW_K_I64; continue;
            case 0xad: wi->op = ZW_OP_I64_EXTEND_I32; wi->aux = 1;
                wi->k = ZW_K_I64; continue;
            case 0xae: case 0xaf: case 0xb0: case 0xb1:
                wi->op = ZW_OP_TRUNC_F2I;
                wi->k = ZW_K_I64;
                wi->b = (op <= 0xaf) ? ZW_K_F32 : ZW_K_F64;
                wi->aux = (uint16_t)((op == 0xaf || op == 0xb1) ? 1 : 0);
                continue;
            case 0xb2: case 0xb3: case 0xb4: case 0xb5:
                wi->op = ZW_OP_CONVERT_I2F;
                wi->k = (op <= 0xb3) ? ZW_K_I32 : ZW_K_I64;
                wi->b = ZW_K_F32;
                wi->aux = (uint16_t)(op & 1);
                continue;
            case 0xb6: wi->op = ZW_OP_DEMOTE; wi->k = ZW_K_F64; continue;
            case 0xb7: case 0xb8: case 0xb9: case 0xba:
                wi->op = ZW_OP_CONVERT_I2F;
                wi->k = (op <= 0xb8) ? ZW_K_I32 : ZW_K_I64;
                wi->b = ZW_K_F64;
                wi->aux = (uint16_t)(op & 1);
                continue;
            case 0xbb: wi->op = ZW_OP_PROMOTE; wi->k = ZW_K_F32; continue;
            case 0xbc: wi->op = ZW_OP_REINTERP; wi->aux = 0; continue;
            case 0xbd: wi->op = ZW_OP_REINTERP; wi->aux = 1; continue;
            case 0xbe: wi->op = ZW_OP_REINTERP; wi->aux = 2; continue;
            case 0xbf: wi->op = ZW_OP_REINTERP; wi->aux = 3; continue;
            case 0xc0: wi->op = ZW_OP_EXTEND_S; wi->k = ZW_K_I32;
                wi->aux = 0; continue;
            case 0xc1: wi->op = ZW_OP_EXTEND_S; wi->k = ZW_K_I32;
                wi->aux = 1; continue;
            case 0xc2: wi->op = ZW_OP_EXTEND_S; wi->k = ZW_K_I64;
                wi->aux = 0; continue;
            case 0xc3: wi->op = ZW_OP_EXTEND_S; wi->k = ZW_K_I64;
                wi->aux = 1; continue;
            case 0xc4: wi->op = ZW_OP_EXTEND_S; wi->k = ZW_K_I64;
                wi->aux = 2; continue;
            case 0xd0: { /* ref.null */
                uint8_t vt;
                if (rd_byte(r, &vt))
                    return -1;
                wi->op = ZW_OP_REF_NULL;
                wi->k = (uint8_t)vt_of(vt);
                if (wi->k == ZW_K_NONE)
                    return -1;
                break;
            }
            case 0xd1: wi->op = ZW_OP_REF_IS_NULL; break;
            case 0xd2: {
                uint32_t idx = rd_u(r);
                if (r->err)
                    return -1;
                wi->op = ZW_OP_REF_FUNC;
                wi->a = idx;
                break;
            }
            case 0x25: case 0x26: {
                uint32_t t = rd_u(r);
                if (r->err)
                    return -1;
                wi->op = op == 0x25 ? ZW_OP_TABLE_GET : ZW_OP_TABLE_SET;
                wi->a = t;
                break;
            }
            typed1:
                wi->k = k;
                break;
            typed2:
                wi->k = k;
                break;
            default:
                /* 0xfc / 0xfd / 0xfe prefixes decoded below */
                r->pos--;
                {
                    uint8_t pfx;
                    if (rd_byte(r, &pfx))
                        return -1;
                    if (pfx == 0xfc) {
                        uint32_t sub = rd_u(r);
                        if (r->err)
                            return -1;
                        switch (sub) {
                        case 0: case 1: case 2: case 3: case 4: case 5:
                        case 6: case 7: { /* trunc_sat */
                            wi->op = ZW_OP_TRUNC_F2I;
                            wi->aux = (uint16_t)(2 + (sub & 1)); /* sat */
                            wi->k = sub < 4 ? ZW_K_I32 : ZW_K_I64;
                            wi->b = (sub & 2) ? ZW_K_F64 : ZW_K_F32;
                            break;
                        }
                        case 8: { /* memory.init */
                            uint32_t d = rd_u(r);
                            (void)rd_u(r);
                            if (r->err)
                                return -1;
                            wi->op = ZW_OP_MEMORY_INIT;
                            wi->a = d;
                            break;
                        }
                        case 9: { uint32_t d = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_DATA_DROP; wi->a = d; break; }
                        case 10: { (void)rd_u(r); (void)rd_u(r); if (r->err) return -1; wi->op = ZW_OP_MEMORY_COPY; break; }
                        case 11: { (void)rd_u(r); if (r->err) return -1; wi->op = ZW_OP_MEMORY_FILL; break; }
                        case 12: { uint32_t e = rd_u(r); uint32_t t = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_TABLE_INIT; wi->a = e; wi->b = t; break; }
                        case 13: { uint32_t e = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_ELEM_DROP; wi->a = e; break; }
                        case 14: { uint32_t d = rd_u(r), s = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_TABLE_COPY; wi->a = d; wi->b = s; break; }
                        case 15: { uint32_t t = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_TABLE_GROW; wi->a = t; break; }
                        case 16: { uint32_t t = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_TABLE_SIZE; wi->a = t; break; }
                        case 17: { uint32_t t = rd_u(r); if (r->err) return -1; wi->op = ZW_OP_TABLE_FILL; wi->a = t; break; }
                        default: return -1;
                        }
                    } else if (pfx == 0xfd) {
                        /* SIMD (WASM 2.0 vector, spec numbering) */
                        uint32_t sub = rd_u(r);
                        if (r->err)
                            return -1;
                        if (sub == 0x00 || (sub >= 0x01 && sub <= 0x0a) ||
                            sub == 0x5c || sub == 0x5d) {
                            uint32_t al = rd_u(r), off = rd_u(r);
                            if (r->err)
                                return -1;
                            if (al & 0x40) {
                                uint32_t mi = rd_u(r);
                                if (r->err || mi != 0)
                                    return -1;
                            }
                            wi->op = ZW_OP_V128_LOAD;
                            wi->a = off;
                            wi->aux = (uint16_t)(sub == 0x5c ? 11
                                                 : sub == 0x5d ? 12 : sub);
                            wi->k = ZW_K_V128;
                            break;
                        }
                        if (sub == 0x0b) {
                            uint32_t al = rd_u(r), off = rd_u(r);
                            if (r->err)
                                return -1;
                            if (al & 0x40) {
                                uint32_t mi = rd_u(r);
                                if (r->err || mi != 0)
                                    return -1;
                            }
                            wi->op = ZW_OP_V128_STORE;
                            wi->a = off;
                            break;
                        }
                        if (sub == 0x0c) { /* v128.const: 16 imm bytes */
                            uint32_t j;
                            if (m->nshuf >= 32)
                                return -1;
                            for (j = 0; j < 16; ++j) {
                                uint8_t byte;
                                if (rd_byte(r, &byte))
                                    return -1;
                                m->shuf[m->nshuf][j] = byte;
                            }
                            wi->op = ZW_OP_V128_CONST;
                            wi->a = m->nshuf++;
                            wi->k = ZW_K_V128;
                            break;
                        }
                        if (sub == 0x0d) { /* i8x16.shuffle */
                            uint32_t j;
                            if (m->nshuf >= 32)
                                return -1;
                            for (j = 0; j < 16; ++j) {
                                uint8_t byte;
                                if (rd_byte(r, &byte) || byte > 31)
                                    return -1;
                                m->shuf[m->nshuf][j] = byte;
                            }
                            wi->op = ZW_OP_V128_SHUFFLE;
                            wi->a = m->nshuf++;
                            break;
                        }
                        if (sub == 0x0e) {
                            wi->op = ZW_OP_V128_SWIZZLE;
                            break;
                        }
                        if (sub >= 0x0f && sub <= 0x14) {
                            wi->op = ZW_OP_SPLAT;
                            wi->k = (uint8_t)(sub - 0x0f);
                            break;
                        }
                        if (sub >= 0x15 && sub <= 0x22) {
                            /* extract/replace per type (spec pairs) */
                            uint8_t lane;
                            static const struct {
                                uint8_t sub;
                                uint8_t kind;
                                uint8_t rep;
                                uint8_t su;
                            } ext[] = {
                                {0x15, 0, 0, 0}, {0x16, 0, 0, 1},
                                {0x17, 0, 1, 0},
                                {0x18, 1, 0, 0}, {0x19, 1, 0, 1},
                                {0x1a, 1, 1, 0},
                                {0x1b, 2, 0, 0}, {0x1c, 2, 1, 0},
                                {0x1d, 3, 0, 0}, {0x1e, 3, 1, 0},
                                {0x1f, 4, 0, 0}, {0x20, 4, 1, 0},
                                {0x21, 5, 0, 0}, {0x22, 5, 1, 0}
                            };
                            uint32_t j;
                            for (j = 0; j < 14 && ext[j].sub != sub; ++j) {
                            }
                            if (j == 14 || rd_byte(r, &lane))
                                return -1;
                            wi->op = ext[j].rep ? ZW_OP_REPLACE_LANE
                                                : ZW_OP_EXTRACT_LANE;
                            wi->k = ext[j].kind;
                            wi->aux = (uint16_t)(((uint16_t)lane << 1)
                                                 | (ext[j].su ? 1u : 0u));
                            break;
                        }
                        if (sub >= 0x23 && sub <= 0x4c) {
                            static const struct {
                                uint8_t lo, hi, kind;
                            } cmpg[] = {
                                {0x23, 0x2c, 0}, {0x2d, 0x36, 1},
                                {0x37, 0x40, 2}, {0x41, 0x46, 4},
                                {0x47, 0x4c, 5}
                            };
                            uint32_t j;
                            for (j = 0; j < 5; ++j)
                                if (sub >= cmpg[j].lo && sub <= cmpg[j].hi)
                                    break;
                            if (j == 5)
                                return -1;
                            wi->op = ZW_OP_V128_CMP;
                            wi->k = cmpg[j].kind;
                            wi->aux = (uint16_t)(sub - cmpg[j].lo);
                            break;
                        }
                        if (sub >= 0x4d && sub <= 0x53) {
                            wi->op = ZW_OP_V128_BIT;
                            wi->aux = (uint16_t)(sub == 0x53 ? 6
                                                 : sub - 0x4d);
                            break;
                        }
                        /* per-family unary/binary lane ops */
                        {
                            static const struct {
                                uint8_t sub, op, kind, aux;
                            } vo[] = {
                                {0x60, 0, 0, 0}, {0x61, 0, 0, 1},
                                {0x62, 0, 0, 2}, {0x63, 0, 0, 3},
                                {0x64, 0, 0, 4}, {0x65, 0, 0, 14},
                                {0x66, 0, 0, 15},
                                {0x67, 0, 4, 5}, {0x68, 0, 4, 6},
                                {0x69, 0, 4, 7}, {0x6a, 0, 4, 8},
                                {0x6b, 1, 0, 18}, {0x6c, 1, 0, 19},
                                {0x6d, 1, 0, 20},
                                {0x6e, 1, 0, 0}, {0x6f, 1, 0, 9},
                                {0x70, 1, 0, 10}, {0x71, 1, 0, 1},
                                {0x72, 1, 0, 11}, {0x73, 1, 0, 12},
                                {0x74, 0, 5, 5}, {0x75, 0, 5, 6},
                                {0x76, 1, 0, 4}, {0x77, 1, 0, 5},
                                {0x78, 1, 0, 6}, {0x79, 1, 0, 7},
                                {0x7a, 0, 5, 7}, {0x7b, 1, 0, 8},
                                {0x80, 0, 1, 0}, {0x81, 0, 1, 1},
                                {0x83, 0, 1, 3}, {0x84, 0, 1, 4},
                                {0x85, 0, 1, 14}, {0x86, 0, 1, 15},
                                {0x87, 0, 1, 16}, {0x88, 0, 1, 17},
                                {0x89, 0, 1, 18}, {0x8a, 0, 1, 19},
                                {0x8b, 1, 1, 18}, {0x8c, 1, 1, 19},
                                {0x8d, 1, 1, 20},
                                {0x8e, 1, 1, 0}, {0x8f, 1, 1, 9},
                                {0x90, 1, 1, 10}, {0x91, 1, 1, 1},
                                {0x92, 1, 1, 11}, {0x93, 1, 1, 12},
                                {0x95, 1, 1, 2}, {0x96, 1, 1, 4},
                                {0x97, 1, 1, 5}, {0x98, 1, 1, 6},
                                {0x99, 1, 1, 7}, {0x9b, 1, 1, 8},
                                {0x9c, 1, 1, 21}, {0x9d, 1, 1, 22},
                                {0x9e, 1, 1, 23}, {0x9f, 1, 1, 24},
                                {0xa0, 0, 2, 0}, {0xa1, 0, 2, 1},
                                {0xa3, 0, 2, 3}, {0xa4, 0, 2, 4},
                                {0xa7, 0, 2, 16}, {0xa8, 0, 2, 17},
                                {0xa9, 0, 2, 18}, {0xaa, 0, 2, 19},
                                {0xab, 1, 2, 18}, {0xac, 1, 2, 19},
                                {0xad, 1, 2, 20},
                                {0xae, 1, 2, 0}, {0xb1, 1, 2, 1},
                                {0xb5, 1, 2, 2}, {0xb6, 1, 2, 4},
                                {0xb7, 1, 2, 5}, {0xb8, 1, 2, 6},
                                {0xb9, 1, 2, 7}, {0xba, 1, 2, 17},
                                {0xbc, 1, 2, 21}, {0xbd, 1, 2, 22},
                                {0xbe, 1, 2, 23}, {0xbf, 1, 2, 24},
                                {0xc0, 0, 3, 0}, {0xc1, 0, 3, 1},
                                {0xc4, 0, 3, 4},
                                {0xc7, 0, 3, 16}, {0xc8, 0, 3, 17},
                                {0xc9, 0, 3, 18}, {0xca, 0, 3, 19},
                                {0xcb, 1, 3, 18}, {0xcc, 1, 3, 19},
                                {0xcd, 1, 3, 20},
                                {0xce, 1, 3, 0}, {0xd1, 1, 3, 1},
                                {0xd5, 1, 3, 2},
                                {0xdc, 1, 3, 21}, {0xdd, 1, 3, 22},
                                {0xde, 1, 3, 23}, {0xdf, 1, 3, 24},
                                {0xe0, 0, 4, 0}, {0xe1, 0, 4, 1},
                                {0xe3, 0, 4, 9},
                                {0xe4, 1, 4, 0}, {0xe5, 1, 4, 1},
                                {0xe6, 1, 4, 2}, {0xe7, 1, 4, 3},
                                {0xe8, 1, 4, 13}, {0xe9, 1, 4, 14},
                                {0xea, 1, 4, 15}, {0xeb, 1, 4, 16},
                                {0xec, 0, 5, 0}, {0xed, 0, 5, 1},
                                {0xef, 0, 5, 9},
                                {0xf0, 1, 5, 0}, {0xf1, 1, 5, 1},
                                {0xf2, 1, 5, 2}, {0xf3, 1, 5, 3},
                                {0xf4, 1, 5, 13}, {0xf5, 1, 5, 14},
                                {0xf6, 1, 5, 15}, {0xf7, 1, 5, 16},
                                {0xf8, 0, 2, 10}, {0xf9, 0, 2, 11},
                                {0xfa, 0, 4, 12}, {0xfb, 0, 4, 13}
                            };
                            uint32_t j;
                            for (j = 0; j < sizeof(vo) / sizeof(vo[0]); ++j)
                                if (vo[j].sub == sub)
                                    break;
                            if (j == sizeof(vo) / sizeof(vo[0]))
                                return -1;
                            wi->op = vo[j].op ? ZW_OP_V128_BINOP
                                              : ZW_OP_V128_UNOP;
                            wi->k = vo[j].kind;
                            wi->aux = vo[j].aux;
                            break;
                        }
                    } else if (pfx == 0xfe) {
                        /* threads/atomics (spec numbering) */
                        uint32_t sub = rd_u(r);
                        uint32_t al, off;
                        if (r->err)
                            return -1;
                        if (sub == 3) { /* fence */
                            uint8_t z;
                            if (rd_byte(r, &z) || z != 0)
                                return -1;
                            wi->op = ZW_OP_FENCE;
                            break;
                        }
                        al = rd_u(r);
                        off = rd_u(r);
                        if (r->err)
                            return -1;
                        if (al & 0x40) {
                            uint32_t mi = rd_u(r);
                            if (r->err || mi != 0)
                                return -1;
                        }
                        if (sub == 0) {
                            wi->op = ZW_OP_ATOMIC_NOTIFY;
                            wi->a = off;
                            break;
                        }
                        if (sub == 1 || sub == 2) {
                            wi->op = ZW_OP_ATOMIC_WAIT;
                            wi->k = sub == 1 ? ZW_K_I32 : ZW_K_I64;
                            wi->a = off;
                            break;
                        }
                        if (sub >= 16 && sub <= 22) {
                            wi->op = ZW_OP_ATOMIC_LOAD;
                            wi->aux = (uint16_t)(sub - 16); /* width code */
                            wi->k = (sub - 16) < 3 ? ZW_K_I32 : ZW_K_I64;
                            wi->a = off;
                            break;
                        }
                        if (sub >= 23 && sub <= 29) {
                            wi->op = ZW_OP_ATOMIC_STORE;
                            wi->aux = (uint16_t)(sub - 23);
                            wi->k = (sub - 23) < 3 ? ZW_K_I32 : ZW_K_I64;
                            wi->a = off;
                            break;
                        }
                        if (sub >= 48 && sub <= 96) {
                            /* groups of 7 widths x 7 ops (add..cmpxchg) */
                            uint32_t g = (sub - 48) / 7;
                            uint32_t w = (sub - 48) % 7;
                            static const uint8_t rmw_map[7] = {
                                ZW_RMW_ADD, ZW_RMW_SUB, ZW_RMW_AND,
                                ZW_RMW_OR, ZW_RMW_XOR, ZW_RMW_XCHG,
                                ZW_RMW_CMPXCHG
                            };
                            wi->op = ZW_OP_ATOMIC_RMW;
                            wi->aux = (uint16_t)((rmw_map[g] << 3) | w);
                            wi->k = w < 3 ? ZW_K_I32 : ZW_K_I64;
                            wi->a = off;
                            break;
                        }
                        return -1;
                    } else {
                        return -1;
                    }
                }
                break;
            }
        }
        if (r->err)
            return -1;
        (void)b;
    }
}

/* ---------------- module sections ---------------- */

static int dec_limits(struct rdr *r, uint32_t *min, uint32_t *max,
                      uint8_t *shared) {
    uint8_t fl;
    if (rd_byte(r, &fl))
        return -1;
    *shared = 0;
    if ((fl & 0x03) == 0x03) { /* shared: min + max required */
        *shared = 1;
        *min = rd_u(r);
        *max = rd_u(r);
    } else if (fl & 0x01) {
        *min = rd_u(r);
        *max = rd_u(r);
    } else {
        *min = rd_u(r);
        *max = 0xffffffffu;
    }
    return r->err ? -1 : 0;
}

/* constant expression: i32.const / global.get / ref.* -> one value */
static int dec_const_expr(struct zwasm_module *m, struct rdr *r,
                          struct zw_val *out) {
    uint8_t op, vt;
    if (rd_byte(r, &op))
        return -1;
    if (op == 0x41) {
        out->kind = ZW_K_I32;
        out->u.i32 = rd_s(r);
    } else if (op == 0x42) {
        out->kind = ZW_K_I64;
        out->u.i64 = rd_s(r);
    } else if (op == 0x43) {
        uint32_t v;
        out->kind = ZW_K_F32;
        if (rd_u32_fixed(r, &v))
            return -1;
        zd_memcpy(&out->u.f32, &v, 4);
    } else if (op == 0x44) {
        uint64_t v;
        out->kind = ZW_K_F64;
        if (rd_u64_fixed(r, &v))
            return -1;
        zd_memcpy(&out->u.f64, &v, 8);
    } else if (op == 0xd0) {
        if (rd_byte(r, &vt))
            return -1;
        out->kind = (uint8_t)vt_of(vt);
        out->u.ref = ZW_REF_NULL;
    } else if (op == 0xd2) {
        uint32_t idx = rd_u(r);
        if (r->err)
            return -1;
        out->kind = ZW_K_FUNCREF;
        out->u.ref = idx;
    } else if (op == 0x23) {
        uint32_t idx = rd_u(r);
        if (r->err || idx >= m->nglobals)
            return -1;
        *out = m->globals[idx].val;
    } else {
        return -1;
    }
    if (rd_byte(r, &op) || op != 0x0b)
        return -1;
    return r->err ? -1 : 0;
}

int zwasm_decode(struct zwasm_module *mod, const uint8_t *wasm,
                 uint32_t len) {
    struct rdr r;
    uint32_t i;

    if (!mod || !wasm || len < 8)
        return -ZD_EINVAL;
    zd_memset(mod, 0, sizeof(*mod));
    mod->start_fn = -1;

    r.p = wasm;
    r.len = len;
    r.pos = 0;
    r.err = 0;
    {
        uint32_t magic, ver;
        if (rd_u32_fixed(&r, &magic) || rd_u32_fixed(&r, &ver))
            return -ZD_EINVAL;
        if (magic != 0x6d736100u || ver != 1)
            return -ZD_EINVAL;
    }

    while (r.pos < r.len) {
        uint8_t id;
        uint32_t size, sec_end;
        if (rd_byte(&r, &id))
            return -ZD_EINVAL;
        size = rd_u(&r);
        if (r.err)
            return -ZD_EINVAL;
        sec_end = r.pos + size;
        if (sec_end > r.len)
            return -ZD_EINVAL;

        switch (id) {
        case 0: /* custom: skip */
            r.pos = sec_end;
            break;
        case 1: { /* type */
            uint32_t n = rd_u(&r), t;
            if (r.err || n > ZW_MAX_TYPES)
                return -ZD_EINVAL;
            mod->ntypes = n;
            for (t = 0; t < n; ++t) {
                uint8_t tag, np, nr, k;
                if (rd_byte(&r, &tag) || tag != 0x60)
                    return -ZD_EINVAL;
                np = (uint8_t)rd_u(&r);
                if (r.err || np > ZW_MAX_PARAMS)
                    return -ZD_EINVAL;
                mod->types[t].nparams = np;
                for (k = 0; k < np; ++k) {
                    uint8_t vt;
                    if (rd_byte(&r, &vt))
                        return -ZD_EINVAL;
                    mod->types[t].params[k] = (uint8_t)vt_of(vt);
                    if (mod->types[t].params[k] == ZW_K_NONE)
                        return -ZD_EINVAL;
                }
                nr = (uint8_t)rd_u(&r);
                if (r.err || nr > ZW_MAX_RESULTS)
                    return -ZD_EINVAL;
                mod->types[t].nres = nr;
                for (k = 0; k < nr; ++k) {
                    uint8_t vt;
                    if (rd_byte(&r, &vt))
                        return -ZD_EINVAL;
                    mod->types[t].res[k] = (uint8_t)vt_of(vt);
                    if (mod->types[t].res[k] == ZW_K_NONE)
                        return -ZD_EINVAL;
                }
            }
            break;
        }
        case 2: { /* import */
            uint32_t n = rd_u(&r);
            if (r.err || n)
                return -ZD_EINVAL; /* host imports bound via ctx API */
            break;
        }
        case 3: { /* function */
            uint32_t n = rd_u(&r), f;
            if (r.err || mod->nfuncs + n > ZW_MAX_FUNCS)
                return -ZD_EINVAL;
            for (f = 0; f < n; ++f) {
                uint32_t ty = rd_u(&r);
                if (r.err || ty >= mod->ntypes)
                    return -ZD_EINVAL;
                mod->funcs[mod->nfuncs++].type = ty;
            }
            break;
        }
        case 4: { /* table */
            uint32_t n = rd_u(&r), t;
            if (r.err || n > ZW_MAX_TABLES)
                return -ZD_EINVAL;
            for (t = 0; t < n; ++t) {
                uint8_t vt, fl;
                uint32_t mn, mx;
                if (rd_byte(&r, &vt) || vt_of(vt) == ZW_K_NONE)
                    return -ZD_EINVAL;
                if (rd_byte(&r, &fl))
                    return -ZD_EINVAL;
                mn = rd_u(&r);
                if (fl & 1)
                    mx = rd_u(&r);
                else
                    mx = 256;
                if (r.err || mn > 256 || mx > 256)
                    return -ZD_EINVAL;
                mod->tables[mod->ntables].kind = (uint8_t)vt_of(vt);
                mod->tables[mod->ntables].size = mn;
                mod->tables[mod->ntables].max = mx;
                for (i = 0; i < 256; ++i)
                    mod->tables[mod->ntables].elems[i] = ZW_REF_NULL;
                mod->ntables++;
            }
            break;
        }
        case 5: { /* memory */
            uint32_t n = rd_u(&r);
            if (r.err || n > ZW_MAX_MEMS)
                return -ZD_EINVAL;
            for (i = 0; i < n; ++i) {
                uint8_t sh;
                if (dec_limits(&r, &mod->mem_pages[mod->nmems],
                               &mod->mem_max[mod->nmems], &sh))
                    return -ZD_EINVAL;
                mod->mem_flags[mod->nmems] = sh;
                mod->has_mem = 1;
                mod->nmems++;
            }
            break;
        }
        case 6: { /* global */
            uint32_t n = rd_u(&r), g;
            if (r.err || n > ZW_MAX_GLOBALS)
                return -ZD_EINVAL;
            for (g = 0; g < n; ++g) {
                uint8_t vt, mut;
                if (rd_byte(&r, &vt) || vt_of(vt) == ZW_K_NONE)
                    return -ZD_EINVAL;
                if (rd_byte(&r, &mut) || mut > 1)
                    return -ZD_EINVAL;
                mod->globals[mod->nglobals].kind = (uint8_t)vt_of(vt);
                mod->globals[mod->nglobals].mut = mut;
                if (dec_const_expr(mod, &r, &mod->globals[mod->nglobals].val))
                    return -ZD_EINVAL;
                mod->nglobals++;
            }
            break;
        }
        case 7: { /* export */
            uint32_t n = rd_u(&r), e;
            if (r.err || n > ZW_MAX_EXPORTS)
                return -ZD_EINVAL;
            for (e = 0; e < n; ++e) {
                uint32_t nl = rd_u(&r);
                const uint8_t *nm;
                uint8_t kind;
                uint32_t idx;
                if (r.err || nl > 64 ||
                    mod->nnames + nl + 1 > sizeof(mod->names))
                    return -ZD_EINVAL;
                if (rd_bytes(&r, &nm, nl))
                    return -ZD_EINVAL;
                if (rd_byte(&r, &kind) || kind > 3)
                    return -ZD_EINVAL;
                idx = rd_u(&r);
                if (r.err)
                    return -ZD_EINVAL;
                mod->exports[mod->nexports].name = mod->nnames;
                mod->exports[mod->nexports].kind = kind;
                mod->exports[mod->nexports].idx = idx;
                zd_memcpy(mod->names + mod->nnames, nm, nl);
                mod->nnames += nl;
                mod->names[mod->nnames++] = 0;
                mod->nexports++;
            }
            break;
        }
        case 8: { /* start */
            int32_t s = rd_s(&r);
            if (r.err || s < 0)
                return -ZD_EINVAL;
            mod->start_fn = s;
            break;
        }
        case 9: { /* element */
            uint32_t n = rd_u(&r), e;
            if (r.err || n > ZW_MAX_ELEMS)
                return -ZD_EINVAL;
            for (e = 0; e < n; ++e) {
                uint32_t flags = rd_u(&r), k;
                struct zw_elem *el = &mod->elems[mod->nelems];
                struct zw_val off;
                if (r.err || flags != 0)
                    return -ZD_EINVAL; /* active, table 0, funcref */
                if (dec_const_expr(mod, &r, &off))
                    return -ZD_EINVAL;
                el->table = 0;
                el->offset = (uint32_t)off.u.i32;
                el->n = rd_u(&r);
                if (r.err || el->n > 128)
                    return -ZD_EINVAL;
                for (k = 0; k < el->n; ++k) {
                    uint32_t fi = rd_u(&r);
                    if (r.err || fi >= ZW_MAX_FUNCS)
                        return -ZD_EINVAL;
                    el->funcs[k] = fi;
                }
                mod->nelems++;
            }
            break;
        }
        case 10: { /* code */
            uint32_t n = rd_u(&r), f;
            if (r.err || n != mod->nfuncs)
                return -ZD_EINVAL;
            for (f = 0; f < n; ++f) {
                uint32_t body = rd_u(&r), body_end, nloc, l;
                struct zw_func *fn = &mod->funcs[f];
                body_end = r.pos + body;
                if (r.err || body_end > r.len)
                    return -ZD_EINVAL;
                nloc = rd_u(&r);
                if (r.err || nloc > ZW_MAX_LOCALS)
                    return -ZD_EINVAL;
                fn->nlocals = 0;
                for (l = 0; l < nloc; ++l) {
                    uint32_t cnt = rd_u(&r);
                    uint8_t vt;
                    uint32_t z;
                    if (r.err || fn->nlocals + cnt > ZW_MAX_LOCALS)
                        return -ZD_EINVAL;
                    if (rd_byte(&r, &vt) || vt_of(vt) == ZW_K_NONE)
                        return -ZD_EINVAL;
                    for (z = 0; z < cnt; ++z)
                        fn->local_k[fn->nlocals + z] = (uint8_t)vt_of(vt);
                    fn->nlocals = (uint16_t)(fn->nlocals + cnt);
                }
                if (dec_body(mod, &r, &fn->start, &fn->end, fn->nlocals,
                             fn->local_k))
                    return -ZD_EINVAL;
                if (r.pos != body_end)
                    return -ZD_EINVAL;
            }
            break;
        }
        case 11: { /* data */
            uint32_t n = rd_u(&r), d;
            if (r.err || n > ZW_MAX_DATA)
                return -ZD_EINVAL;
            for (d = 0; d < n; ++d) {
                uint32_t flags = rd_u(&r);
                struct zw_val off;
                const uint8_t *bytes;
                uint32_t dl;
                if (r.err || flags != 0)
                    return -ZD_EINVAL; /* active, mem 0 */
                if (dec_const_expr(mod, &r, &off))
                    return -ZD_EINVAL;
                dl = rd_u(&r);
                if (r.err)
                    return -ZD_EINVAL;
                if (rd_bytes(&r, &bytes, dl))
                    return -ZD_EINVAL;
                mod->datas[mod->ndatas].offset = (uint32_t)off.u.i32;
                mod->datas[mod->ndatas].len = dl;
                mod->datas[mod->ndatas].bytes = bytes;
                mod->ndatas++;
            }
            break;
        }
        case 12: /* datacount: skip */
            break;
        default:
            return -ZD_EINVAL;
        }
        if (r.err)
            return -ZD_EINVAL;
        r.pos = sec_end;
    }
    return 0;
}

int32_t zwasm_find_func(const struct zwasm_module *mod, const char *name,
                        uint32_t namelen) {
    uint32_t e;
    if (!mod || !name)
        return -1;
    for (e = 0; e < mod->nexports; ++e) {
        const char *nm = mod->names + mod->exports[e].name;
        uint32_t l = 0;
        while (nm[l] && l < 64)
            l++;
        if (mod->exports[e].kind == 0 && l == namelen &&
            zd_memcmp(nm, name, namelen) == 0)
            return (int32_t)mod->exports[e].idx;
    }
    return -1;
}

int zwasm_init(struct zwasm_ctx *ctx, struct zwasm_module *mod,
               void *mem, uint32_t mem_cap) {
    uint32_t e, i;

    if (!ctx || !mod)
        return -ZD_EINVAL;
    zd_memset(ctx, 0, sizeof(*ctx));
    ctx->mod = mod;
    ctx->mem = (uint8_t *)mem;
    ctx->mem_cap = mem_cap;

    /* apply active segments */
    for (e = 0; e < mod->nelems; ++e) {
        struct zw_elem *el = &mod->elems[e];
        uint32_t k;
        if (el->table >= mod->ntables)
            return -ZD_EINVAL;
        for (k = 0; k < el->n; ++k) {
            uint32_t slot = el->offset + k;
            if (slot >= mod->tables[el->table].size)
                return -ZD_EINVAL;
            mod->tables[el->table].elems[slot] = el->funcs[k];
        }
    }
    for (e = 0; e < mod->ndatas; ++e) {
        struct zw_data *d = &mod->datas[e];
        if ((uint64_t)d->offset + d->len > mem_cap)
            return -ZD_EINVAL;
        if (mem)
            zd_memcpy((uint8_t *)mem + d->offset, d->bytes, d->len);
    }
    if (mod->has_mem && mem) {
        uint32_t pages = mod->mem_pages[0] ? mod->mem_pages[0] : 1;
        if (pages * 65536u > mem_cap)
            return -ZD_EINVAL;
        ctx->mem_pages_cur = pages;
        ctx->mem_size = pages * 65536u;
        ctx->shared = mod->mem_flags[0];
    }
    for (i = 0; i < ZW_FRAMES_MAX; ++i)
        ctx->frames[i].ret_ip = 0;
    return 0;
}

int zwasm_add_host(struct zwasm_ctx *ctx, zw_host_fn fn, void *user,
                   uint32_t type_idx, uint32_t *idx_out) {
    if (!ctx || !fn || !ctx->mod || type_idx >= ctx->mod->ntypes ||
        ctx->nhosts >= ZW_HOSTS)
        return -ZD_EINVAL;
    if (idx_out)
        *idx_out = ctx->mod->nfuncs + ctx->nhosts;
    ctx->hosts[ctx->nhosts] = fn;
    ctx->host_user[ctx->nhosts] = user;
    ctx->host_type[ctx->nhosts] = type_idx;
    ctx->nhosts++;
    return 0;
}

/* ---------------- executor (fixed-capacity interpreter) ---------------- */

/* float helpers: freestanding-safe (no libm), spec semantics */
static double f64_sqrt(double x) {
    double r;
    __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}

static float f32_sqrt(float x) {
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}

static double f64_trunc(double x) {
    double t;
    if (x != x || x == 0.0 || x > 4503599627370495.0 || x < -4503599627370495.0)
        return x;
    t = (double)(int64_t)x;
    return t;
}

static double f64_floor(double x) {
    double t;
    if (x != x || x == 0.0 || x > 4503599627370495.0 || x < -4503599627370495.0)
        return x;
    t = (double)(int64_t)x;
    if (t > x)
        t -= 1.0;
    return t;
}

static double f64_ceil(double x) {
    double t;
    if (x != x || x == 0.0 || x > 4503599627370495.0 || x < -4503599627370495.0)
        return x;
    t = (double)(int64_t)x;
    if (t < x)
        t += 1.0;
    return t;
}

static double f64_nearest(double x) {
    double t;
    if (x != x || x > 4503599627370495.0 || x < -4503599627370495.0)
        return x;
    t = x + 4503599627370496.0;
    return t - 4503599627370496.0;
}

static float f32_trunc(float x) {
    float t;
    if (x != x || x == 0.0f || x > 8388607.0f || x < -8388607.0f)
        return x;
    t = (float)(int32_t)x;
    return t;
}

static float f32_floor(float x) {
    float t;
    if (x != x || x == 0.0f || x > 8388607.0f || x < -8388607.0f)
        return x;
    t = (float)(int32_t)x;
    if (t > x)
        t -= 1.0f;
    return t;
}

static float f32_ceil(float x) {
    float t;
    if (x != x || x == 0.0f || x > 8388607.0f || x < -8388607.0f)
        return x;
    t = (float)(int32_t)x;
    if (t < x)
        t += 1.0f;
    return t;
}

static float f32_nearest(float x) {
    float t;
    if (x != x || x > 8388607.0f || x < -8388607.0f)
        return x;
    t = x + 8388608.0f;
    return t - 8388608.0f;
}

static double f64_min(double a, double b) {
    if (a != a)
        return a;
    if (b != b)
        return b;
    if (a == 0.0 && b == 0.0)
        return (1.0 / a < 0.0 || 1.0 / b < 0.0) ? -0.0 : 0.0;
    return a < b ? a : b;
}

static double f64_max(double a, double b) {
    if (a != a)
        return a;
    if (b != b)
        return b;
    if (a == 0.0 && b == 0.0)
        return (1.0 / a > 0.0 || 1.0 / b > 0.0) ? 0.0 : -0.0;
    return a > b ? a : b;
}

static float f32_min(float a, float b) {
    if (a != a)
        return a;
    if (b != b)
        return b;
    if (a == 0.0f && b == 0.0f)
        return (1.0f / a < 0.0f || 1.0f / b < 0.0f) ? -0.0f : 0.0f;
    return a < b ? a : b;
}

static float f32_max(float a, float b) {
    if (a != a)
        return a;
    if (b != b)
        return b;
    if (a == 0.0f && b == 0.0f)
        return (1.0f / a > 0.0f || 1.0f / b > 0.0f) ? 0.0f : -0.0f;
    return a > b ? a : b;
}

/* trunc float -> int, spec trap ranges; returns 0 ok, -1 trap */
static int t32(double x, int32_t *out, int is_u) {
    if (x != x)
        return -1;
    if (is_u) {
        if (!(x > -1.0 && x < 4294967296.0))
            return -1;
        *out = (int32_t)(uint32_t)(int64_t)x;
    } else {
        if (!(x > -2147483649.0 && x < 2147483648.0))
            return -1;
        *out = (int32_t)(int64_t)x;
    }
    return 0;
}

static int t64(double x, int64_t *out, int is_u) {
    if (x != x)
        return -1;
    if (is_u) {
        if (!(x > -1.0 && x < 18446744073709551616.0))
            return -1;
        *out = (int64_t)(uint64_t)x;
    } else {
        if (!(x >= -9223372036854775808.0 && x < 9223372036854775808.0))
            return -1;
        *out = (int64_t)x;
    }
    return 0;
}

static int32_t sat32(double x, int is_u) {
    if (x != x)
        return 0;
    if (is_u) {
        if (x <= 0.0)
            return 0;
        if (x >= 4294967295.0)
            return (int32_t)4294967295u;
        return (int32_t)(uint32_t)(int64_t)x;
    }
    if (x <= -2147483648.0)
        return (int32_t)0x80000000;
    if (x >= 2147483647.0)
        return 2147483647;
    return (int32_t)(int64_t)x;
}

static int64_t sat64(double x, int is_u) {
    if (x != x)
        return 0;
    if (is_u) {
        if (x <= 0.0)
            return 0;
        if (x >= 18446744073709551615.0)
            return (int64_t)0xffffffffffffffffull;
        return (int64_t)(uint64_t)x;
    }
    if (x <= -9223372036854775808.0)
        return (int64_t)0x8000000000000000ull;
    if (x >= 9223372036854775807.0)
        return 9223372036854775807;
    return (int64_t)x;
}

/* ---- v128 helpers (byte-exact, portable) ---- */
typedef struct {
    uint8_t b[16];
} zwx_v;

static void vget(const struct zw_val *v, zwx_v *o) {
    zd_memcpy(o->b, v->u.v128, 16);
}

static void vput(struct zw_val *v, const zwx_v *o) {
    v->kind = ZW_K_V128;
    zd_memcpy(v->u.v128, o->b, 16);
}

static const uint8_t zw_lane_w[6] = { 1, 2, 4, 8, 4, 8 };
static const uint8_t zw_lane_n[6] = { 16, 8, 4, 2, 4, 2 };

static uint64_t lane_get(const zwx_v *v, uint32_t kind, uint32_t lane) {
    uint8_t w = zw_lane_w[kind % 6];
    uint32_t off = (lane % zw_lane_n[kind % 6]) * w;
    uint64_t x = 0;
    zd_memcpy(&x, &v->b[off], w);
    return x;
}

static void lane_set(zwx_v *v, uint32_t kind, uint32_t lane, uint64_t bits) {
    uint8_t w = zw_lane_w[kind % 6];
    uint32_t off = (lane % zw_lane_n[kind % 6]) * w;
    zd_memcpy(&v->b[off], &bits, w);
}

static int64_t lane_sext(uint64_t raw, uint32_t kind) {
    uint8_t w = zw_lane_w[kind % 6];
    if (w >= 8)
        return (int64_t)raw;
    {
        uint64_t m = 1ull << (w * 8 - 1);
        raw &= (1ull << (w * 8)) - 1;
        return (int64_t)((raw ^ m) - m);
    }
}

static void push_val(struct zwasm_ctx *ctx, struct zw_val v) {
    if (ctx->sp < ZW_STACK_MAX)
        ctx->stack[ctx->sp++] = v;
}

int zwasm_exec(struct zwasm_ctx *ctx, uint32_t func_idx,
               const struct zw_val *args, uint32_t argc,
               struct zw_val *res, uint32_t nres_cap) {
    struct zwasm_module *m;
    uint32_t ip = 0;
    uint32_t i;

    if (!ctx || !ctx->mod || !res)
        return -ZD_EINVAL;
    m = ctx->mod;
    if (func_idx >= m->nfuncs)
        return -ZD_EINVAL;
    {
        const struct zw_type *ty = &m->types[m->funcs[func_idx].type];
        if (argc != ty->nparams || ty->nres > nres_cap)
            return -ZD_EINVAL;
    }

    ctx->sp = 0;
    ctx->nlabels = 0;
    ctx->nframes = 0;
    for (i = 0; i < argc; ++i) {
        if (ctx->sp >= ZW_STACK_MAX)
            return -ZD_EINVAL;
        ctx->stack[ctx->sp++] = args[i];
    }

    /* enter function (frame 0) */
    {
        struct zw_func *fn = &m->funcs[func_idx];
        const struct zw_type *ty = &m->types[fn->type];
        uint32_t base = ctx->sp - ty->nparams;
        for (i = 0; i < fn->nlocals; ++i) {
            struct zw_val z;
            z.kind = fn->local_k[i];
            z.u.i64 = 0;
            push_val(ctx, z);
        }
        ctx->frames[0].ret_ip = 0;
        ctx->frames[0].base = base;
        ctx->frames[0].func = func_idx;
        ctx->frames[0].arity = ty->nres;
        ctx->nframes = 1;
        ctx->labels[0].kind = 2; /* func marker */
        ctx->labels[0].target = 0xffffffffu;
        ctx->labels[0].end = fn->end;
        ctx->labels[0].stack_base = base;
        ctx->labels[0].arity = ty->nres;
        ctx->labels[0].is_loop = 0;
        ctx->labels[0].has_else = 0;
        ctx->nlabels = 1;
        ip = fn->start;
        ctx->stats_calls++;
    }

    for (;;) {
        const struct zw_ins *wi;
        struct zw_val t1, t2;

        if (ip >= m->nins)
            return -ZD_EINVAL;
        wi = &m->ins[ip];
        ctx->stats_ops++;

        switch (wi->op) {
        case ZW_OP_UNREACHABLE:
            return -ZD_EINVAL;
        case ZW_OP_NOP:
            ip++;
            continue;
        case ZW_OP_BLOCK:
        case ZW_OP_LOOP:
            if (ctx->nlabels >= ZW_LABELS_MAX)
                return -ZD_EINVAL;
            ctx->labels[ctx->nlabels].kind = 0;
            ctx->labels[ctx->nlabels].target = ip;
            ctx->labels[ctx->nlabels].end = wi->b;
            ctx->labels[ctx->nlabels].stack_base = ctx->sp;
            ctx->labels[ctx->nlabels].arity = wi->k == ZW_K_NONE ? 0 : 1;
            ctx->labels[ctx->nlabels].is_loop =
                wi->op == ZW_OP_LOOP ? 1u : 0u;
            ctx->labels[ctx->nlabels].has_else = 0;
            ctx->nlabels++;
            ip++;
            continue;
        case ZW_OP_IF: {
            uint32_t c;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            c = ctx->stack[--ctx->sp].u.u32;
            if (ctx->nlabels >= ZW_LABELS_MAX)
                return -ZD_EINVAL;
            ctx->labels[ctx->nlabels].kind = 1;
            ctx->labels[ctx->nlabels].target = ip;
            ctx->labels[ctx->nlabels].end = wi->b;
            ctx->labels[ctx->nlabels].stack_base = ctx->sp;
            ctx->labels[ctx->nlabels].arity = wi->k == ZW_K_NONE ? 0 : 1;
            ctx->labels[ctx->nlabels].is_loop = 0;
            ctx->labels[ctx->nlabels].has_else = 1;
            ctx->nlabels++;
            ip = c ? ip + 1 : wi->a;
            continue;
        }
        case ZW_OP_ELSE:
            /* end of then-body: jump to the block end marker */
            ip = wi->a;
            continue;
        case ZW_OP_END:
            if (ctx->nlabels == 0)
                return -ZD_EINVAL;
            if (ctx->labels[ctx->nlabels - 1].kind == 2)
                goto do_return; /* do_return pops the func label */
            ctx->nlabels--;
            ip++;
            continue;
        case ZW_OP_BR:
        case ZW_OP_BR_IF: {
            uint32_t depth = wi->aux;
            if (wi->op == ZW_OP_BR_IF) {
                uint32_t take;
                if (ctx->sp == 0)
                    return -ZD_EINVAL;
                take = ctx->stack[--ctx->sp].u.u32;
                if (!take) {
                    ip++;
                    continue;
                }
            }
            if (depth >= ctx->nlabels)
                return -ZD_EINVAL;
            {
                uint32_t li = ctx->nlabels - 1 - depth;
                struct zw_val carry;
                uint32_t ar = ctx->labels[li].arity;
                uint32_t sbase = ctx->labels[li].stack_base;
                if (ctx->sp < sbase + ar)
                    return -ZD_EINVAL;
                if (ar)
                    carry = ctx->stack[ctx->sp - 1];
                if (ctx->labels[li].kind == 2)
                    goto do_return;
                ctx->nlabels = li;
                ctx->sp = sbase;
                if (ar)
                    ctx->stack[ctx->sp++] = carry;
                if (ctx->labels[li].is_loop) {
                    if (ctx->nlabels >= ZW_LABELS_MAX)
                        return -ZD_EINVAL;
                    ctx->labels[ctx->nlabels] = ctx->labels[li];
                    ctx->nlabels++;
                    ip = ctx->labels[li].target + 1;
                } else {
                    ip = ctx->labels[li].end + 1;
                }
            }
            continue;
        }
        case ZW_OP_BR_TABLE: {
            uint32_t n = wi->k & 0x0f;
            uint32_t sel;
            uint32_t target_ins;
            uint32_t li = 0, d;
            int found = 0;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            sel = ctx->stack[--ctx->sp].u.u32;
            if (sel < n)
                target_ins = sel == 0 ? wi->a
                                      : sel == 1 ? wi->b : wi->aux;
            else
                target_ins = m->ins[ip + 1].a;
            for (d = 0; d < ctx->nlabels; ++d) {
                if (ctx->labels[ctx->nlabels - 1 - d].target == target_ins) {
                    li = ctx->nlabels - 1 - d;
                    found = 1;
                    break;
                }
            }
            if (!found)
                return -ZD_EINVAL;
            {
                struct zw_val carry;
                uint32_t ar = ctx->labels[li].arity;
                uint32_t sbase = ctx->labels[li].stack_base;
                if (ctx->sp < sbase + ar)
                    return -ZD_EINVAL;
                if (ar)
                    carry = ctx->stack[ctx->sp - 1];
                if (ctx->labels[li].kind == 2)
                    goto do_return;
                ctx->nlabels = li;
                ctx->sp = sbase;
                if (ar)
                    ctx->stack[ctx->sp++] = carry;
                if (ctx->labels[li].is_loop) {
                    if (ctx->nlabels >= ZW_LABELS_MAX)
                        return -ZD_EINVAL;
                    ctx->labels[ctx->nlabels] = ctx->labels[li];
                    ctx->nlabels++;
                    ip = ctx->labels[li].target + 1;
                } else {
                    ip = ctx->labels[li].end + 1;
                }
            }
            continue;
        }
        case ZW_OP_RETURN:
            goto do_return;
        case ZW_OP_CALL:
        case ZW_OP_CALL_INDIRECT: {
            uint32_t fi;
            struct zw_func *fn2;
            const struct zw_type *cty;
            uint32_t base;
            if (wi->op == ZW_OP_CALL_INDIRECT) {
                struct zw_val idxv;
                uint32_t ref;
                if (ctx->sp == 0 || wi->b >= m->ntables)
                    return -ZD_EINVAL;
                idxv = ctx->stack[--ctx->sp];
                if (idxv.u.u32 >= m->tables[wi->b].size)
                    return -ZD_EINVAL;
                ref = m->tables[wi->b].elems[idxv.u.u32];
                if (ref == ZW_REF_NULL)
                    return -ZD_EINVAL;
                fi = ref;
            } else {
                fi = wi->a;
            }
            if (fi >= m->nfuncs) {
                uint32_t hi = fi - m->nfuncs;
                const struct zw_type *hty;
                int hr;
                if (hi >= ctx->nhosts)
                    return -ZD_EINVAL;
                hty = &m->types[ctx->host_type[hi]];
                if (ctx->sp < hty->nparams)
                    return -ZD_EINVAL;
                hr = ctx->hosts[hi](&ctx->stack[ctx->sp - hty->nparams],
                                    hty->nparams,
                                    &ctx->stack[ctx->sp - hty->nparams],
                                    hty->nres, ctx->host_user[hi]);
                if (hr != 0)
                    return -ZD_EINVAL;
                ctx->sp = ctx->sp - hty->nparams + hty->nres;
                ip++;
                continue;
            }
            fn2 = &m->funcs[fi];
            cty = &m->types[fn2->type];
            if (wi->op == ZW_OP_CALL_INDIRECT && fn2->type != wi->a)
                return -ZD_EINVAL;
            if (ctx->sp < cty->nparams)
                return -ZD_EINVAL;
            base = ctx->sp - cty->nparams;
            for (i = 0; i < fn2->nlocals; ++i) {
                struct zw_val z;
                z.kind = fn2->local_k[i];
                z.u.i64 = 0;
                push_val(ctx, z);
            }
            if (ctx->nframes >= ZW_FRAMES_MAX || ctx->nlabels >= ZW_LABELS_MAX)
                return -ZD_EINVAL;
            ctx->frames[ctx->nframes].ret_ip = ip + 1;
            ctx->frames[ctx->nframes].base = base;
            ctx->frames[ctx->nframes].func = fi;
            ctx->frames[ctx->nframes].arity = cty->nres;
            ctx->nframes++;
            ctx->labels[ctx->nlabels].kind = 2;
            ctx->labels[ctx->nlabels].target = 0xffffffffu;
            ctx->labels[ctx->nlabels].end = fn2->end;
            ctx->labels[ctx->nlabels].stack_base = base;
            ctx->labels[ctx->nlabels].arity = cty->nres;
            ctx->labels[ctx->nlabels].is_loop = 0;
            ctx->labels[ctx->nlabels].has_else = 0;
            ctx->nlabels++;
            ip = fn2->start;
            ctx->stats_calls++;
            continue;
        }
        case ZW_OP_DROP:
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            ctx->sp--;
            ip++;
            continue;
        case ZW_OP_SELECT: {
            struct zw_val c, a, b;
            if (ctx->sp < 3)
                return -ZD_EINVAL;
            c = ctx->stack[--ctx->sp];
            b = ctx->stack[--ctx->sp];
            a = ctx->stack[--ctx->sp];
            push_val(ctx, c.u.u32 ? a : b);
            ip++;
            continue;
        }
        case ZW_OP_LOCAL_GET: {
            uint32_t base = ctx->frames[ctx->nframes - 1].base;
            if (base + wi->a >= ctx->sp)
                return -ZD_EINVAL;
            push_val(ctx, ctx->stack[base + wi->a]);
            ip++;
            continue;
        }
        case ZW_OP_LOCAL_SET:
        case ZW_OP_LOCAL_TEE: {
            uint32_t base = ctx->frames[ctx->nframes - 1].base;
            if (ctx->sp == 0 || base + wi->a >= ctx->sp)
                return -ZD_EINVAL;
            if (wi->op == ZW_OP_LOCAL_SET)
                ctx->stack[base + wi->a] = ctx->stack[--ctx->sp];
            else
                ctx->stack[base + wi->a] = ctx->stack[ctx->sp - 1];
            ip++;
            continue;
        }
        case ZW_OP_GLOBAL_GET:
            if (wi->a >= m->nglobals)
                return -ZD_EINVAL;
            push_val(ctx, m->globals[wi->a].val);
            ip++;
            continue;
        case ZW_OP_GLOBAL_SET:
            if (wi->a >= m->nglobals || ctx->sp == 0)
                return -ZD_EINVAL;
            m->globals[wi->a].val = ctx->stack[--ctx->sp];
            ip++;
            continue;
        case ZW_OP_TABLE_GET: {
            struct zw_val r;
            if (ctx->sp == 0 || wi->a >= m->ntables)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            if (t1.u.u32 >= m->tables[wi->a].size)
                return -ZD_EINVAL;
            r.kind = m->tables[wi->a].kind;
            r.u.ref = m->tables[wi->a].elems[t1.u.u32];
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_TABLE_SET: {
            if (ctx->sp < 2 || wi->a >= m->ntables)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp]; /* ref */
            t2 = ctx->stack[--ctx->sp]; /* index */
            if (t2.u.u32 >= m->tables[wi->a].size)
                return -ZD_EINVAL;
            m->tables[wi->a].elems[t2.u.u32] = t1.u.ref;
            ip++;
            continue;
        }
        case ZW_OP_CONST: {
            struct zw_val v;
            v.kind = wi->k;
            v.u.i64 = 0;
            if (wi->k == ZW_K_I32)
                v.u.i32 = (int32_t)wi->a;
            else if (wi->k == ZW_K_I64)
                v.u.i64 = (int64_t)(((uint64_t)wi->b << 32) | wi->a);
            else if (wi->k == ZW_K_F32) {
                uint32_t bits = wi->a;
                zd_memcpy(&v.u.f32, &bits, 4);
            } else if (wi->k == ZW_K_F64) {
                uint64_t bits = ((uint64_t)wi->b << 32) | wi->a;
                zd_memcpy(&v.u.f64, &bits, 8);
            }
            push_val(ctx, v);
            ip++;
            continue;
        }
        case ZW_OP_EQZ: {
            struct zw_val r;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            r.kind = ZW_K_I32;
            r.u.i32 = (wi->k == ZW_K_I64 ? t1.u.i64 == 0 : t1.u.i32 == 0);
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_EQ:
        case ZW_OP_NE:
        case ZW_OP_LT:
        case ZW_OP_GT:
        case ZW_OP_LE:
        case ZW_OP_GE: {
            struct zw_val r;
            int c = 0;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t2 = ctx->stack[--ctx->sp];
            t1 = ctx->stack[--ctx->sp];
            if (wi->k == ZW_K_I32) {
                if (wi->aux) {
                    int32_t a = t1.u.i32, b = t2.u.i32;
                    c = wi->op == ZW_OP_EQ ? a == b : wi->op == ZW_OP_NE ? a != b
                        : wi->op == ZW_OP_LT ? a < b : wi->op == ZW_OP_GT ? a > b
                        : wi->op == ZW_OP_LE ? a <= b : a >= b;
                } else {
                    uint32_t a = t1.u.u32, b = t2.u.u32;
                    c = wi->op == ZW_OP_EQ ? a == b : wi->op == ZW_OP_NE ? a != b
                        : wi->op == ZW_OP_LT ? a < b : wi->op == ZW_OP_GT ? a > b
                        : wi->op == ZW_OP_LE ? a <= b : a >= b;
                }
            } else if (wi->k == ZW_K_I64) {
                if (wi->aux) {
                    int64_t a = t1.u.i64, b = t2.u.i64;
                    c = wi->op == ZW_OP_EQ ? a == b : wi->op == ZW_OP_NE ? a != b
                        : wi->op == ZW_OP_LT ? a < b : wi->op == ZW_OP_GT ? a > b
                        : wi->op == ZW_OP_LE ? a <= b : a >= b;
                } else {
                    uint64_t a = t1.u.u64, b = t2.u.u64;
                    c = wi->op == ZW_OP_EQ ? a == b : wi->op == ZW_OP_NE ? a != b
                        : wi->op == ZW_OP_LT ? a < b : wi->op == ZW_OP_GT ? a > b
                        : wi->op == ZW_OP_LE ? a <= b : a >= b;
                }
            } else if (wi->k == ZW_K_F32) {
                float a = t1.u.f32, b = t2.u.f32;
                c = wi->op == ZW_OP_EQ ? a == b : wi->op == ZW_OP_NE ? a != b
                    : wi->op == ZW_OP_LT ? a < b : wi->op == ZW_OP_GT ? a > b
                    : wi->op == ZW_OP_LE ? a <= b : a >= b;
            } else {
                double a = t1.u.f64, b = t2.u.f64;
                c = wi->op == ZW_OP_EQ ? a == b : wi->op == ZW_OP_NE ? a != b
                    : wi->op == ZW_OP_LT ? a < b : wi->op == ZW_OP_GT ? a > b
                    : wi->op == ZW_OP_LE ? a <= b : a >= b;
            }
            r.kind = ZW_K_I32;
            r.u.i32 = c;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_CLZ:
        case ZW_OP_CTZ:
        case ZW_OP_POPCNT: {
            uint64_t x;
            uint32_t n = 0, bits = wi->k == ZW_K_I64 ? 64 : 32;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            x = wi->k == ZW_K_I64 ? t1.u.u64
                                  : (uint64_t)(uint32_t)t1.u.i32;
            if (wi->op == ZW_OP_CLZ) {
                if (x) {
                    while (!(x & (1ull << (bits - 1)))) {
                        x <<= 1;
                        n++;
                    }
                } else {
                    n = bits;
                }
            } else if (wi->op == ZW_OP_CTZ) {
                if (x) {
                    while (!(x & 1)) {
                        x >>= 1;
                        n++;
                    }
                } else {
                    n = bits;
                }
            } else {
                uint64_t y = x;
                while (y) {
                    n += (uint32_t)(y & 1);
                    y >>= 1;
                }
            }
            t1.u.i64 = 0;
            if (wi->k == ZW_K_I64)
                t1.u.u64 = n;
            else
                t1.u.u32 = n;
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_ADD:
        case ZW_OP_SUB:
        case ZW_OP_MUL:
        case ZW_OP_DIV:
        case ZW_OP_REM:
        case ZW_OP_AND:
        case ZW_OP_OR:
        case ZW_OP_XOR:
        case ZW_OP_SHL:
        case ZW_OP_SHR:
        case ZW_OP_ROTL:
        case ZW_OP_ROTR: {
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t2 = ctx->stack[--ctx->sp];
            t1 = ctx->stack[--ctx->sp];
            if (wi->k == ZW_K_I32) {
                uint32_t a = t1.u.u32, b = t2.u.u32, r = 0;
                switch (wi->op) {
                case ZW_OP_ADD: r = a + b; break;
                case ZW_OP_SUB: r = a - b; break;
                case ZW_OP_MUL: r = a * b; break;
                case ZW_OP_DIV:
                    if (wi->aux) {
                        if (b == 0 || (a == 0x80000000u && b == 0xffffffffu))
                            return -ZD_EINVAL;
                        r = (uint32_t)((int32_t)a / (int32_t)b);
                    } else {
                        if (b == 0)
                            return -ZD_EINVAL;
                        r = a / b;
                    }
                    break;
                case ZW_OP_REM:
                    if (wi->aux) {
                        if (b == 0)
                            return -ZD_EINVAL;
                        if (a == 0x80000000u && b == 0xffffffffu)
                            r = 0;
                        else
                            r = (uint32_t)((int32_t)a % (int32_t)b);
                    } else {
                        if (b == 0)
                            return -ZD_EINVAL;
                        r = a % b;
                    }
                    break;
                case ZW_OP_AND: r = a & b; break;
                case ZW_OP_OR: r = a | b; break;
                case ZW_OP_XOR: r = a ^ b; break;
                case ZW_OP_SHL: r = a << (b & 31); break;
                case ZW_OP_SHR:
                    r = wi->aux ? (uint32_t)((int32_t)a >> (b & 31))
                                : a >> (b & 31);
                    break;
                case ZW_OP_ROTL: {
                    uint32_t s = b & 31;
                    r = s ? (a << s) | (a >> (32 - s)) : a;
                    break;
                }
                default: {
                    uint32_t s = b & 31;
                    r = s ? (a >> s) | (a << (32 - s)) : a;
                    break;
                }
                }
                t1.u.u32 = r;
                push_val(ctx, t1);
            } else if (wi->k == ZW_K_I64) {
                uint64_t a = t1.u.u64, b = t2.u.u64, r = 0;
                switch (wi->op) {
                case ZW_OP_ADD: r = a + b; break;
                case ZW_OP_SUB: r = a - b; break;
                case ZW_OP_MUL: r = a * b; break;
                case ZW_OP_DIV:
                    if (wi->aux) {
                        if (b == 0 || (a == 0x8000000000000000ull &&
                                       b == 0xffffffffffffffffull))
                            return -ZD_EINVAL;
                        r = (uint64_t)((int64_t)a / (int64_t)b);
                    } else {
                        if (b == 0)
                            return -ZD_EINVAL;
                        r = a / b;
                    }
                    break;
                case ZW_OP_REM:
                    if (wi->aux) {
                        if (b == 0)
                            return -ZD_EINVAL;
                        if (a == 0x8000000000000000ull &&
                            b == 0xffffffffffffffffull)
                            r = 0;
                        else
                            r = (uint64_t)((int64_t)a % (int64_t)b);
                    } else {
                        if (b == 0)
                            return -ZD_EINVAL;
                        r = a % b;
                    }
                    break;
                case ZW_OP_AND: r = a & b; break;
                case ZW_OP_OR: r = a | b; break;
                case ZW_OP_XOR: r = a ^ b; break;
                case ZW_OP_SHL: r = a << (b & 63); break;
                case ZW_OP_SHR:
                    r = wi->aux ? (uint64_t)((int64_t)a >> (b & 63))
                                : a >> (b & 63);
                    break;
                case ZW_OP_ROTL: {
                    uint32_t s = (uint32_t)(b & 63);
                    r = s ? (a << s) | (a >> (64 - s)) : a;
                    break;
                }
                default: {
                    uint32_t s = (uint32_t)(b & 63);
                    r = s ? (a >> s) | (a << (64 - s)) : a;
                    break;
                }
                }
                t1.u.u64 = r;
                push_val(ctx, t1);
            } else if (wi->k == ZW_K_F32) {
                float a = t1.u.f32, b = t2.u.f32, r = 0.0f;
                switch (wi->op) {
                case ZW_OP_ADD: r = a + b; break;
                case ZW_OP_SUB: r = a - b; break;
                case ZW_OP_MUL: r = a * b; break;
                case ZW_OP_DIV: r = a / b; break;
                case ZW_OP_MIN: r = f32_min(a, b); break;
                case ZW_OP_MAX: r = f32_max(a, b); break;
                default: {
                    uint32_t ba, bb;
                    zd_memcpy(&ba, &a, 4);
                    zd_memcpy(&bb, &b, 4);
                    ba = (ba & 0x7fffffffu) | (bb & 0x80000000u);
                    zd_memcpy(&r, &ba, 4);
                    break;
                }
                }
                t1.u.f32 = r;
                push_val(ctx, t1);
            } else {
                double a = t1.u.f64, b = t2.u.f64, r = 0.0;
                switch (wi->op) {
                case ZW_OP_ADD: r = a + b; break;
                case ZW_OP_SUB: r = a - b; break;
                case ZW_OP_MUL: r = a * b; break;
                case ZW_OP_DIV: r = a / b; break;
                case ZW_OP_MIN: r = f64_min(a, b); break;
                case ZW_OP_MAX: r = f64_max(a, b); break;
                default: {
                    uint64_t ba, bb;
                    zd_memcpy(&ba, &a, 8);
                    zd_memcpy(&bb, &b, 8);
                    ba = (ba & 0x7fffffffffffffffull) |
                         (bb & 0x8000000000000000ull);
                    zd_memcpy(&r, &ba, 8);
                    break;
                }
                }
                t1.u.f64 = r;
                push_val(ctx, t1);
            }
            ip++;
            continue;
        }
        case ZW_OP_ABS:
        case ZW_OP_NEG:
        case ZW_OP_CEIL:
        case ZW_OP_FLOOR:
        case ZW_OP_TRUNC_S:
        case ZW_OP_NEAREST:
        case ZW_OP_SQRT: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            if (wi->k == ZW_K_F32) {
                float x = t1.u.f32, r = x;
                switch (wi->op) {
                case ZW_OP_ABS: {
                    uint32_t bits;
                    zd_memcpy(&bits, &x, 4);
                    bits &= 0x7fffffffu;
                    zd_memcpy(&r, &bits, 4);
                    break;
                }
                case ZW_OP_NEG: {
                    uint32_t bits;
                    zd_memcpy(&bits, &x, 4);
                    bits ^= 0x80000000u;
                    zd_memcpy(&r, &bits, 4);
                    break;
                }
                case ZW_OP_CEIL: r = f32_ceil(x); break;
                case ZW_OP_FLOOR: r = f32_floor(x); break;
                case ZW_OP_TRUNC_S: r = f32_trunc(x); break;
                case ZW_OP_NEAREST: r = f32_nearest(x); break;
                default: r = f32_sqrt(x); break;
                }
                t1.u.f32 = r;
            } else {
                double x = t1.u.f64, r = x;
                switch (wi->op) {
                case ZW_OP_ABS: {
                    uint64_t bits;
                    zd_memcpy(&bits, &x, 8);
                    bits &= 0x7fffffffffffffffull;
                    zd_memcpy(&r, &bits, 8);
                    break;
                }
                case ZW_OP_NEG: {
                    uint64_t bits;
                    zd_memcpy(&bits, &x, 8);
                    bits ^= 0x8000000000000000ull;
                    zd_memcpy(&r, &bits, 8);
                    break;
                }
                case ZW_OP_CEIL: r = f64_ceil(x); break;
                case ZW_OP_FLOOR: r = f64_floor(x); break;
                case ZW_OP_TRUNC_S: r = f64_trunc(x); break;
                case ZW_OP_NEAREST: r = f64_nearest(x); break;
                default: r = f64_sqrt(x); break;
                }
                t1.u.f64 = r;
            }
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_I32_WRAP_I64: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            t1.kind = ZW_K_I32;
            t1.u.i32 = (int32_t)(uint32_t)t1.u.u64;
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_I64_EXTEND_I32: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            t1.kind = ZW_K_I64;
            t1.u.i64 = wi->aux ? (int64_t)t1.u.u32 : (int64_t)t1.u.i32;
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_EXTEND_S: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            if (wi->k == ZW_K_I32) {
                if (wi->aux == 0)
                    t1.u.i32 = (int32_t)(int8_t)t1.u.i32;
                else
                    t1.u.i32 = (int32_t)(int16_t)t1.u.i32;
            } else {
                if (wi->aux == 0)
                    t1.u.i64 = (int64_t)(int8_t)t1.u.i64;
                else if (wi->aux == 1)
                    t1.u.i64 = (int64_t)(int16_t)t1.u.i64;
                else
                    t1.u.i64 = (int64_t)(int32_t)t1.u.i64;
            }
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_TRUNC_F2I: {
            int is_u = wi->aux & 1;
            int sat = wi->aux >= 2;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            {
                double x = wi->b == ZW_K_F32 ? (double)t1.u.f32 : t1.u.f64;
                struct zw_val r;
                r.kind = wi->k;
                r.u.i64 = 0;
                if (wi->k == ZW_K_I32) {
                    int32_t v = 0;
                    if (sat) {
                        v = sat32(x, is_u);
                    } else if (t32(x, &v, is_u)) {
                        return -ZD_EINVAL;
                    }
                    r.u.i32 = v;
                } else {
                    int64_t v = 0;
                    if (sat) {
                        v = sat64(x, is_u);
                    } else if (t64(x, &v, is_u)) {
                        return -ZD_EINVAL;
                    }
                    r.u.i64 = v;
                }
                push_val(ctx, r);
            }
            ip++;
            continue;
        }
        case ZW_OP_CONVERT_I2F: {
            struct zw_val r;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            r.kind = wi->b;
            if (wi->b == ZW_K_F32) {
                if (wi->k == ZW_K_I32)
                    r.u.f32 = wi->aux ? (float)t1.u.u32 : (float)t1.u.i32;
                else
                    r.u.f32 = wi->aux ? (float)t1.u.u64 : (float)t1.u.i64;
            } else {
                if (wi->k == ZW_K_I32)
                    r.u.f64 = wi->aux ? (double)t1.u.u32 : (double)t1.u.i32;
                else
                    r.u.f64 = wi->aux ? (double)t1.u.u64 : (double)t1.u.i64;
            }
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_DEMOTE: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            t1.kind = ZW_K_F32;
            t1.u.f32 = (float)t1.u.f64;
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_PROMOTE: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            t1.kind = ZW_K_F64;
            t1.u.f64 = (double)t1.u.f32;
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_REINTERP: {
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            if (wi->aux == 0) {
                uint32_t bits;
                zd_memcpy(&bits, &t1.u.f32, 4);
                t1.kind = ZW_K_I32;
                t1.u.u32 = bits;
            } else if (wi->aux == 1) {
                uint64_t bits;
                zd_memcpy(&bits, &t1.u.f64, 8);
                t1.kind = ZW_K_I64;
                t1.u.u64 = bits;
            } else if (wi->aux == 2) {
                uint32_t bits = t1.u.u32;
                t1.kind = ZW_K_F32;
                zd_memcpy(&t1.u.f32, &bits, 4);
            } else {
                uint64_t bits = t1.u.u64;
                t1.kind = ZW_K_F64;
                zd_memcpy(&t1.u.f64, &bits, 8);
            }
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_REF_NULL: {
            struct zw_val r;
            r.kind = wi->k;
            r.u.ref = ZW_REF_NULL;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_REF_FUNC: {
            struct zw_val r;
            r.kind = ZW_K_FUNCREF;
            r.u.ref = wi->a;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_REF_IS_NULL: {
            struct zw_val r;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            r.kind = ZW_K_I32;
            r.u.i32 = t1.u.ref == ZW_REF_NULL;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_LOAD:
        case ZW_OP_STORE: {
            static const uint8_t lw[23] = {
                4, 8, 4, 8, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4,
                4, 8, 4, 8, 1, 2, 1, 2, 4
            };
            uint32_t ea, w = lw[wi->aux];
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            if (wi->op == ZW_OP_STORE) {
                /* stack (addr, value): value on top */
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                t2 = ctx->stack[--ctx->sp];
                t1 = ctx->stack[--ctx->sp];
            } else {
                t1 = ctx->stack[--ctx->sp];
                t2.kind = 0;
                t2.u.i64 = 0;
            }
            ea = t1.u.u32 + wi->a;
            if ((uint64_t)ea + w > ctx->mem_size)
                return -ZD_EINVAL;
            if (wi->op == ZW_OP_LOAD) {
                struct zw_val r;
                r.kind = wi->k;
                r.u.i64 = 0;
                if (wi->k == ZW_K_F32) {
                    zd_memcpy(&r.u.f32, ctx->mem + ea, 4);
                } else if (wi->k == ZW_K_F64) {
                    zd_memcpy(&r.u.f64, ctx->mem + ea, 8);
                } else if (w == 1) {
                    uint8_t v = ctx->mem[ea];
                    if (wi->aux == 4 || wi->aux == 8)
                        r.u.u64 = (uint64_t)(int64_t)(int8_t)v;
                    else
                        r.u.u64 = v;
                } else if (w == 2) {
                    uint16_t v;
                    zd_memcpy(&v, ctx->mem + ea, 2);
                    if (wi->aux == 6 || wi->aux == 10)
                        r.u.u64 = (uint64_t)(int64_t)(int16_t)v;
                    else
                        r.u.u64 = v;
                } else if (w == 4) {
                    uint32_t v;
                    zd_memcpy(&v, ctx->mem + ea, 4);
                    if (wi->aux == 12)
                        r.u.u64 = (uint64_t)(int64_t)(int32_t)v;
                    else if (wi->k == ZW_K_I64)
                        r.u.u64 = v;
                    else
                        r.u.u32 = v;
                } else {
                    zd_memcpy(&r.u.u64, ctx->mem + ea, 8);
                }
                push_val(ctx, r);
            } else {
                if (wi->k == ZW_K_F32) {
                    zd_memcpy(ctx->mem + ea, &t2.u.f32, 4);
                } else if (wi->k == ZW_K_F64) {
                    zd_memcpy(ctx->mem + ea, &t2.u.f64, 8);
                } else {
                    zd_memcpy(ctx->mem + ea, &t2.u.u64, w);
                }
            }
            ip++;
            continue;
        }
        case ZW_OP_MEMORY_SIZE: {
            struct zw_val r;
            r.kind = ZW_K_I32;
            r.u.i32 = (int32_t)ctx->mem_pages_cur;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_MEMORY_GROW: {
            struct zw_val r;
            uint32_t delta, newp, maxp = ctx->mem_cap / 65536u;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            delta = t1.u.u32;
            r.kind = ZW_K_I32;
            if (m->nmems && m->mem_max[0] < maxp)
                maxp = m->mem_max[0];
            newp = ctx->mem_pages_cur + delta;
            if (delta > 0x10000u || newp > maxp) {
                r.u.i32 = -1;
            } else {
                ctx->mem_pages_cur = newp;
                ctx->mem_size = newp * 65536u;
                r.u.i32 = (int32_t)(newp - delta);
            }
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_MEMORY_FILL: {
            uint32_t d, n, v;
            if (ctx->sp < 3)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            v = ctx->stack[--ctx->sp].u.u32;
            d = ctx->stack[--ctx->sp].u.u32;
            if ((uint64_t)d + n > ctx->mem_size)
                return -ZD_EINVAL;
            for (i = 0; i < n; ++i)
                ctx->mem[d + i] = (uint8_t)v;
            ip++;
            continue;
        }
        case ZW_OP_MEMORY_COPY: {
            uint32_t n, s, d;
            if (ctx->sp < 3)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            s = ctx->stack[--ctx->sp].u.u32;
            d = ctx->stack[--ctx->sp].u.u32;
            if ((uint64_t)s + n > ctx->mem_size ||
                (uint64_t)d + n > ctx->mem_size)
                return -ZD_EINVAL;
            if (d < s) {
                for (i = 0; i < n; ++i)
                    ctx->mem[d + i] = ctx->mem[s + i];
            } else {
                for (i = n; i > 0; --i)
                    ctx->mem[d + i - 1] = ctx->mem[s + i - 1];
            }
            ip++;
            continue;
        }
        case ZW_OP_MEMORY_INIT: {
            uint32_t n, s, d;
            const uint8_t *src;
            if (wi->a >= m->ndatas || m->datas[wi->a].bytes == NULL)
                return -ZD_EINVAL;
            if (ctx->sp < 3)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            s = ctx->stack[--ctx->sp].u.u32;
            d = ctx->stack[--ctx->sp].u.u32;
            src = m->datas[wi->a].bytes;
            if ((uint64_t)s + n > m->datas[wi->a].len ||
                (uint64_t)d + n > ctx->mem_size)
                return -ZD_EINVAL;
            for (i = 0; i < n; ++i)
                ctx->mem[d + i] = src[s + i];
            ip++;
            continue;
        }
        case ZW_OP_DATA_DROP:
            if (wi->a < m->ndatas) {
                m->datas[wi->a].bytes = NULL;
                m->datas[wi->a].len = 0;
            }
            ip++;
            continue;
        case ZW_OP_TABLE_SIZE: {
            struct zw_val r;
            if (wi->a >= m->ntables)
                return -ZD_EINVAL;
            r.kind = ZW_K_I32;
            r.u.i32 = (int32_t)m->tables[wi->a].size;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_TABLE_GROW: {
            struct zw_val r;
            uint32_t n, old, j2;
            r.kind = ZW_K_I32;
            if (wi->a >= m->ntables || ctx->sp < 2)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            t1 = ctx->stack[--ctx->sp];
            old = m->tables[wi->a].size;
            if (old + n > m->tables[wi->a].max) {
                r.u.i32 = -1;
            } else {
                for (j2 = 0; j2 < n; ++j2) {
                    if (old + j2 < 256)
                        m->tables[wi->a].elems[old + j2] = t1.u.ref;
                }
                m->tables[wi->a].size = old + n;
                r.u.i32 = (int32_t)old;
            }
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_TABLE_FILL: {
            uint32_t n, s;
            if (wi->a >= m->ntables || ctx->sp < 3)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            t1 = ctx->stack[--ctx->sp];
            s = ctx->stack[--ctx->sp].u.u32;
            if ((uint64_t)s + n > m->tables[wi->a].size)
                return -ZD_EINVAL;
            for (i = 0; i < n; ++i)
                m->tables[wi->a].elems[s + i] = t1.u.ref;
            ip++;
            continue;
        }
        case ZW_OP_TABLE_COPY: {
            uint32_t n, s, d;
            if (wi->a >= m->ntables || wi->b >= m->ntables || ctx->sp < 3)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            s = ctx->stack[--ctx->sp].u.u32;
            d = ctx->stack[--ctx->sp].u.u32;
            if ((uint64_t)s + n > m->tables[wi->b].size ||
                (uint64_t)d + n > m->tables[wi->a].size)
                return -ZD_EINVAL;
            if (d < s) {
                for (i = 0; i < n; ++i)
                    m->tables[wi->a].elems[d + i] =
                        m->tables[wi->b].elems[s + i];
            } else {
                for (i = n; i > 0; --i)
                    m->tables[wi->a].elems[d + i - 1] =
                        m->tables[wi->b].elems[s + i - 1];
            }
            ip++;
            continue;
        }
        case ZW_OP_TABLE_INIT: {
            uint32_t n, s, d;
            if (wi->a >= m->ntables || wi->b >= m->nelems || ctx->sp < 3)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            s = ctx->stack[--ctx->sp].u.u32;
            d = ctx->stack[--ctx->sp].u.u32;
            if ((uint64_t)s + n > m->elems[wi->b].n ||
                (uint64_t)d + n > m->tables[wi->a].size)
                return -ZD_EINVAL;
            for (i = 0; i < n; ++i)
                m->tables[wi->a].elems[d + i] = m->elems[wi->b].funcs[s + i];
            ip++;
            continue;
        }
        case ZW_OP_ELEM_DROP:
            if (wi->a < m->nelems)
                m->elems[wi->a].n = 0;
            ip++;
            continue;
        case ZW_OP_FENCE:
            ip++;
            continue;
        case ZW_OP_ATOMIC_LOAD:
        case ZW_OP_ATOMIC_STORE: {
            static const uint8_t aw[7] = { 4, 1, 2, 8, 1, 2, 4 };
            uint32_t ea, w = aw[wi->aux];
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            if (wi->op == ZW_OP_ATOMIC_STORE) {
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                t2 = ctx->stack[--ctx->sp];
                t1 = ctx->stack[--ctx->sp];
            } else {
                t1 = ctx->stack[--ctx->sp];
                t2.kind = 0;
                t2.u.i64 = 0;
            }
            ea = t1.u.u32 + wi->a;
            if (ea % w)
                return -ZD_EINVAL;
            if ((uint64_t)ea + w > ctx->mem_size)
                return -ZD_EINVAL;
            if (wi->op == ZW_OP_ATOMIC_LOAD) {
                struct zw_val r;
                r.kind = wi->k;
                r.u.i64 = 0;
                zd_memcpy(&r.u.u64, ctx->mem + ea, w);
                push_val(ctx, r);
            } else {
                zd_memcpy(ctx->mem + ea, &t2.u.u64, w);
            }
            ip++;
            continue;
        }
        case ZW_OP_ATOMIC_RMW: {
            static const uint8_t aw[7] = { 4, 1, 2, 8, 1, 2, 4 };
            uint32_t rmwop = wi->aux >> 3;
            uint32_t w = aw[wi->aux & 7];
            uint32_t ea;
            struct zw_val old, newv;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            newv = ctx->stack[--ctx->sp]; /* replacement (top) */
            if (rmwop == ZW_RMW_CMPXCHG) {
                struct zw_val expect;
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                expect = ctx->stack[--ctx->sp];
                t1 = ctx->stack[--ctx->sp]; /* addr */
                ea = t1.u.u32 + wi->a;
                if (ea % w || (uint64_t)ea + w > ctx->mem_size)
                    return -ZD_EINVAL;
                old.kind = wi->k;
                old.u.i64 = 0;
                zd_memcpy(&old.u.u64, ctx->mem + ea, w);
                {
                    int same;
                    if (w == 8)
                        same = old.u.u64 == expect.u.u64;
                    else {
                        uint32_t msk = (w == 4) ? 0xffffffffu
                                       : (w == 2) ? 0xffffu : 0xffu;
                        same = (old.u.u64 & msk) == (expect.u.u64 & msk);
                    }
                    if (same)
                        zd_memcpy(ctx->mem + ea, &newv.u.u64, w);
                    push_val(ctx, old);
                }
            } else {
                uint64_t a2, b2, r2 = 0;
                uint32_t sh = (uint32_t)(w * 8);
                uint64_t msk = sh == 64 ? ~(uint64_t)0 : (1ull << sh) - 1;
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                t1 = ctx->stack[--ctx->sp]; /* addr */
                ea = t1.u.u32 + wi->a;
                if (ea % w || (uint64_t)ea + w > ctx->mem_size)
                    return -ZD_EINVAL;
                old.kind = wi->k;
                old.u.i64 = 0;
                zd_memcpy(&old.u.u64, ctx->mem + ea, w);
                a2 = old.u.u64 & msk;
                b2 = newv.u.u64 & msk;
                switch (rmwop) {
                case ZW_RMW_ADD: r2 = (a2 + b2) & msk; break;
                case ZW_RMW_SUB: r2 = (a2 - b2) & msk; break;
                case ZW_RMW_AND: r2 = a2 & b2; break;
                case ZW_RMW_OR: r2 = a2 | b2; break;
                case ZW_RMW_XOR: r2 = a2 ^ b2; break;
                default: r2 = b2; break; /* xchg */
                }
                zd_memcpy(ctx->mem + ea, &r2, w);
                push_val(ctx, old);
            }
            ip++;
            continue;
        }
        case ZW_OP_ATOMIC_WAIT: {
            struct zw_val r;
            uint32_t ea, w = wi->k == ZW_K_I64 ? 8 : 4;
            struct zw_val timeout, expect;
            if (ctx->sp < 3)
                return -ZD_EINVAL;
            timeout = ctx->stack[--ctx->sp];
            (void)timeout;
            expect = ctx->stack[--ctx->sp];
            t1 = ctx->stack[--ctx->sp];
            ea = t1.u.u32 + wi->a;
            if (ea % w || (uint64_t)ea + w > ctx->mem_size)
                return -ZD_EINVAL;
            r.kind = ZW_K_I32;
            {
                uint64_t cur = 0, msk;
                zd_memcpy(&cur, ctx->mem + ea, w);
                msk = w == 8 ? ~(uint64_t)0 : (1ull << (w * 8)) - 1;
                r.u.i32 = ((cur & msk) == (expect.u.u64 & msk)) ? 2 : 1;
            }
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_ATOMIC_NOTIFY: {
            struct zw_val r;
            uint32_t ea, n;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            n = ctx->stack[--ctx->sp].u.u32;
            (void)n;
            t1 = ctx->stack[--ctx->sp];
            ea = t1.u.u32 + wi->a;
            if ((uint64_t)ea + 4 > ctx->mem_size)
                return -ZD_EINVAL;
            r.kind = ZW_K_I32;
            r.u.i32 = 0;
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_V128_CONST: {
            struct zw_val r;
            r.kind = ZW_K_V128;
            r.u.i64 = 0;
            zd_memcpy(r.u.v128, m->shuf[wi->a], 16);
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_V128_LOAD: {
            struct zw_val r;
            zwx_v v;
            uint32_t ea;
            static const uint32_t lwv[13] = {
                16, 8, 8, 8, 8, 8, 8, 1, 2, 4, 8, 4, 8
            };
            uint32_t w = lwv[wi->aux];
            uint32_t j;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            ea = t1.u.u32 + wi->a;
            if ((uint64_t)ea + w > ctx->mem_size)
                return -ZD_EINVAL;
            for (j = 0; j < 16; ++j)
                v.b[j] = 0;
            if (wi->aux == 0) {
                zd_memcpy(v.b, ctx->mem + ea, 16);
            } else if (wi->aux >= 1 && wi->aux <= 6) {
                /* loadNxM_s/u: widen each element to twice the width */
                uint32_t lanes = (wi->aux <= 2) ? 8 : (wi->aux <= 4) ? 4 : 2;
                uint32_t esize = w / lanes;
                int sgn = (int)(wi->aux & 1);
                for (j = 0; j < lanes; ++j) {
                    uint64_t raw = 0;
                    zd_memcpy(&raw, ctx->mem + ea + j * esize, esize);
                    if (sgn && esize < 8) {
                        uint64_t mm = 1ull << (esize * 8 - 1);
                        raw = (uint64_t)(int64_t)((raw ^ mm) - mm);
                    }
                    lane_set(&v, esize == 1 ? 1 : esize == 2 ? 2 : 3, j, raw);
                }
            } else if (wi->aux >= 7 && wi->aux <= 10) {
                /* loadN_splat */
                uint32_t esize = 1u << (wi->aux - 7);
                uint64_t raw = 0;
                uint32_t nl = 16 / esize;
                zd_memcpy(&raw, ctx->mem + ea, esize);
                for (j = 0; j < nl; ++j)
                    lane_set(&v, wi->aux - 7, j, raw);
            } else {
                /* load32/64_zero */
                uint32_t esize = wi->aux == 11 ? 4 : 8;
                uint64_t raw = 0;
                zd_memcpy(&raw, ctx->mem + ea, esize);
                lane_set(&v, wi->aux == 11 ? 2 : 3, 0, raw);
            }
            vput(&r, &v);
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_V128_STORE: {
            zwx_v v;
            uint32_t ea;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp]; /* value */
            vget(&t1, &v);
            t2 = ctx->stack[--ctx->sp]; /* addr */
            ea = t2.u.u32 + wi->a;
            if ((uint64_t)ea + 16 > ctx->mem_size)
                return -ZD_EINVAL;
            zd_memcpy(ctx->mem + ea, v.b, 16);
            ip++;
            continue;
        }
        case ZW_OP_V128_SHUFFLE: {
            zwx_v a, b, r;
            uint32_t j;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t2 = ctx->stack[--ctx->sp];
            t1 = ctx->stack[--ctx->sp];
            vget(&t2, &b);
            vget(&t1, &a);
            for (j = 0; j < 16; ++j) {
                uint8_t s = m->shuf[wi->a][j];
                r.b[j] = s < 16 ? a.b[s] : b.b[s - 16];
            }
            vput(&t1, &r);
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_V128_SWIZZLE: {
            zwx_v a, b, r;
            uint32_t j;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t2 = ctx->stack[--ctx->sp];
            t1 = ctx->stack[--ctx->sp];
            vget(&t2, &b);
            vget(&t1, &a);
            for (j = 0; j < 16; ++j)
                r.b[j] = b.b[j] < 16 ? a.b[b.b[j]] : 0;
            vput(&t1, &r);
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_SPLAT: {
            zwx_v v;
            uint32_t j, nl = zw_lane_n[wi->k % 6];
            uint64_t raw = 0;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            if (wi->k % 6 < 4)
                raw = t1.u.u64;
            else if (wi->k % 6 == 4)
                zd_memcpy(&raw, &t1.u.f32, 4);
            else
                zd_memcpy(&raw, &t1.u.f64, 8);
            for (j = 0; j < nl; ++j)
                lane_set(&v, wi->k, j, raw);
            vput(&t1, &v);
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_EXTRACT_LANE: {
            uint32_t lane = wi->aux >> 1;
            int su = wi->aux & 1;
            zwx_v v;
            uint64_t raw;
            struct zw_val r;
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            vget(&t1, &v);
            raw = lane_get(&v, wi->k, lane);
            r.u.i64 = 0;
            if (wi->k % 6 == 4) {
                r.kind = ZW_K_F32;
                zd_memcpy(&r.u.f32, &raw, 4);
            } else if (wi->k % 6 == 5) {
                r.kind = ZW_K_F64;
                zd_memcpy(&r.u.f64, &raw, 8);
            } else if (wi->k % 6 == 3) {
                r.kind = ZW_K_I64;
                r.u.u64 = su ? (uint64_t)lane_sext(raw, wi->k) : raw;
            } else {
                r.kind = ZW_K_I32;
                r.u.u32 = (uint32_t)(su ? (uint64_t)lane_sext(raw, wi->k) : raw);
            }
            push_val(ctx, r);
            ip++;
            continue;
        }
        case ZW_OP_REPLACE_LANE: {
            uint32_t lane = wi->aux >> 1;
            zwx_v v;
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp]; /* scalar */
            t2 = ctx->stack[--ctx->sp]; /* vector */
            vget(&t2, &v);
            if (wi->k % 6 == 4) {
                uint32_t raw;
                zd_memcpy(&raw, &t1.u.f32, 4);
                lane_set(&v, wi->k, lane, raw);
            } else {
                lane_set(&v, wi->k, lane, t1.u.u64);
            }
            vput(&t2, &v);
            push_val(ctx, t2);
            ip++;
            continue;
        }
        case ZW_OP_V128_CMP: {
            zwx_v a, b, r;
            uint32_t j, nl = zw_lane_n[wi->k % 6];
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            t2 = ctx->stack[--ctx->sp];
            t1 = ctx->stack[--ctx->sp];
            vget(&t2, &b);
            vget(&t1, &a);
            for (j = 0; j < nl; ++j) {
                uint64_t ra = lane_get(&a, wi->k, j);
                uint64_t rb = lane_get(&b, wi->k, j);
                int c = 0;
                if (wi->k % 6 == 4) {
                    float fa, fb;
                    zd_memcpy(&fa, &ra, 4);
                    zd_memcpy(&fb, &rb, 4);
                    c = wi->aux == 0 ? fa == fb : wi->aux == 1 ? fa != fb
                        : wi->aux == 2 ? fa < fb : wi->aux == 3 ? fa > fb
                        : wi->aux == 4 ? fa <= fb : fa >= fb;
                } else if (wi->k % 6 == 5) {
                    double fa, fb;
                    zd_memcpy(&fa, &ra, 8);
                    zd_memcpy(&fb, &rb, 8);
                    c = wi->aux == 0 ? fa == fb : wi->aux == 1 ? fa != fb
                        : wi->aux == 2 ? fa < fb : wi->aux == 3 ? fa > fb
                        : wi->aux == 4 ? fa <= fb : fa >= fb;
                } else if (wi->aux >= 2 && (wi->aux & 1) == 0) {
                    int64_t sa = lane_sext(ra, wi->k), sb = lane_sext(rb, wi->k);
                    c = wi->aux == 2 ? sa < sb : wi->aux == 4 ? sa > sb
                        : wi->aux == 6 ? sa <= sb : sa >= sb;
                } else if (wi->aux >= 2) {
                    c = wi->aux == 3 ? ra < rb : wi->aux == 5 ? ra > rb
                        : wi->aux == 7 ? ra <= rb : ra >= rb;
                } else {
                    c = wi->aux == 0 ? ra == rb : ra != rb;
                }
                lane_set(&r, wi->k, j, c ? ~(uint64_t)0 : 0);
            }
            vput(&t1, &r);
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_V128_BIT: {
            if (wi->aux == 6) {
                zwx_v v;
                struct zw_val r;
                uint32_t j;
                int any = 0;
                if (ctx->sp == 0)
                    return -ZD_EINVAL;
                t1 = ctx->stack[--ctx->sp];
                vget(&t1, &v);
                for (j = 0; j < 16; ++j)
                    any |= v.b[j] != 0;
                r.kind = ZW_K_I32;
                r.u.i32 = any;
                push_val(ctx, r);
            } else if (wi->aux == 0) {
                zwx_v v;
                uint32_t j;
                if (ctx->sp == 0)
                    return -ZD_EINVAL;
                t1 = ctx->stack[--ctx->sp];
                vget(&t1, &v);
                for (j = 0; j < 16; ++j)
                    v.b[j] = (uint8_t)~v.b[j];
                vput(&t1, &v);
                push_val(ctx, t1);
            } else if (wi->aux == 5) {
                /* bitselect(v1, v2, c): (v1 & c) | (v2 & ~c) */
                zwx_v v1, v2, c, r;
                uint32_t j;
                if (ctx->sp < 3)
                    return -ZD_EINVAL;
                vget(&ctx->stack[--ctx->sp], &c);
                vget(&ctx->stack[--ctx->sp], &v2);
                vget(&ctx->stack[--ctx->sp], &v1);
                for (j = 0; j < 16; ++j)
                    r.b[j] = (uint8_t)((v1.b[j] & c.b[j]) |
                                       (v2.b[j] & (uint8_t)~c.b[j]));
                t1.kind = ZW_K_V128;
                vput(&t1, &r);
                push_val(ctx, t1);
            } else {
                zwx_v a, b, r;
                uint32_t j;
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                vget(&ctx->stack[--ctx->sp], &b);
                vget(&ctx->stack[--ctx->sp], &a);
                for (j = 0; j < 16; ++j) {
                    switch (wi->aux) {
                    case 1: r.b[j] = (uint8_t)(a.b[j] & b.b[j]); break;
                    case 2: r.b[j] = (uint8_t)(a.b[j] & (uint8_t)~b.b[j]); break;
                    case 3: r.b[j] = (uint8_t)(a.b[j] | b.b[j]); break;
                    default: r.b[j] = (uint8_t)(a.b[j] ^ b.b[j]); break;
                    }
                }
                t1.kind = ZW_K_V128;
                vput(&t1, &r);
                push_val(ctx, t1);
            }
            ip++;
            continue;
        }
        case ZW_OP_V128_UNOP: {
            zwx_v a, r;
            uint32_t j, nl = zw_lane_n[wi->k % 6];
            if (ctx->sp == 0)
                return -ZD_EINVAL;
            t1 = ctx->stack[--ctx->sp];
            vget(&t1, &a);
            if (wi->aux == 3) {
                struct zw_val o;
                int all = 1;
                for (j = 0; j < nl; ++j)
                    if (lane_get(&a, wi->k, j) == 0)
                        all = 0;
                o.kind = ZW_K_I32;
                o.u.i32 = all;
                push_val(ctx, o);
                ip++;
                continue;
            }
            if (wi->aux == 4) {
                struct zw_val o;
                uint32_t msk = 0;
                for (j = 0; j < nl; ++j)
                    if (lane_get(&a, wi->k, j) >>
                        (zw_lane_w[wi->k % 6] * 8 - 1))
                        msk |= 1u << j;
                o.kind = ZW_K_I32;
                o.u.i32 = (int32_t)msk;
                push_val(ctx, o);
                ip++;
                continue;
            }
            if (wi->aux == 14 || wi->aux == 15) {
                /* narrow (signed/unsigned, saturating) */
                zwx_v b, o;
                struct zw_val o2;
                uint32_t inkind = (wi->k % 6) == 0 ? 1 : 2;
                if (ctx->sp == 0)
                    return -ZD_EINVAL;
                vget(&ctx->stack[--ctx->sp], &b);
                for (j = 0; j < nl; ++j) {
                    uint32_t src = j < nl / 2 ? 0 : 1;
                    uint32_t sj = j % (nl / 2);
                    uint64_t raw = lane_get(src ? &b : &a, inkind, sj);
                    int64_t sv = lane_sext(raw, inkind);
                    uint64_t out;
                    uint32_t bits = zw_lane_w[wi->k % 6] * 8;
                    if (wi->aux == 14) {
                        int64_t lo = -(int64_t)(1ll << (bits - 1));
                        int64_t hi = (int64_t)((1ull << (bits - 1)) - 1);
                        if (sv < lo)
                            sv = lo;
                        if (sv > hi)
                            sv = hi;
                        out = (uint64_t)sv;
                    } else {
                        uint64_t msk2 = (1ull << bits) - 1;
                        if (sv < 0)
                            sv = 0;
                        if ((uint64_t)sv > msk2)
                            sv = (int64_t)msk2;
                        out = (uint64_t)sv;
                    }
                    lane_set(&o, wi->k, j, out);
                }
                vput(&o2, &o);
                push_val(ctx, o2);
                ip++;
                continue;
            }
            if (wi->aux >= 16 && wi->aux <= 19) {
                /* extend low/high s/u (k = OUTPUT kind) */
                zwx_v o;
                struct zw_val o2;
                uint32_t ink = (wi->k % 6) - 1;
                int hi_half = (int)(wi->aux & 1);
                int sgn = wi->aux < 18;
                for (j = 0; j < nl; ++j) {
                    uint64_t raw = lane_get(&a, ink, j + (hi_half ? nl : 0));
                    uint64_t out = sgn ? (uint64_t)lane_sext(raw, ink) : raw;
                    lane_set(&o, wi->k, j, out);
                }
                vput(&o2, &o);
                push_val(ctx, o2);
                ip++;
                continue;
            }
            if (wi->aux == 10 || wi->aux == 11) {
                /* trunc_sat f -> int lanes (k = int kind) */
                zwx_v o;
                struct zw_val o2;
                uint32_t fk = (wi->k % 6) == 2 ? 4 : 5;
                int is_u = wi->aux == 11;
                uint32_t bits = zw_lane_w[wi->k % 6] * 8;
                for (j = 0; j < nl; ++j) {
                    uint64_t raw = lane_get(&a, fk, j);
                    double x;
                    uint64_t out = 0;
                    if (fk == 4) {
                        float f;
                        zd_memcpy(&f, &raw, 4);
                        x = (double)f;
                    } else {
                        zd_memcpy(&x, &raw, 8);
                    }
                    if (x != x) {
                        out = 0;
                    } else if (bits == 64) {
                        if (is_u) {
                            if (x <= 0.0)
                                out = 0;
                            else if (x >= 18446744073709551615.0)
                                out = ~(uint64_t)0;
                            else
                                out = (uint64_t)x;
                        } else {
                            if (x <= -9223372036854775808.0)
                                out = 0x8000000000000000ull;
                            else if (x >= 9223372036854775807.0)
                                out = 0x7fffffffffffffffull;
                            else
                                out = (uint64_t)(int64_t)x;
                        }
                    } else {
                        uint64_t msk2 = (1ull << bits) - 1;
                        if (is_u) {
                            if (x <= 0.0)
                                out = 0;
                            else if (x >= (double)(msk2 + 1))
                                out = msk2;
                            else
                                out = (uint64_t)x & msk2;
                        } else {
                            int64_t lo = -(int64_t)(1ll << (bits - 1));
                            int64_t hi = (int64_t)((1ull << (bits - 1)) - 1);
                            if (x <= (double)lo)
                                out = (uint64_t)lo & msk2;
                            else if (x >= (double)hi)
                                out = (uint64_t)hi & msk2;
                            else
                                out = (uint64_t)(int64_t)x & msk2;
                        }
                    }
                    lane_set(&o, wi->k, j, out);
                }
                vput(&o2, &o);
                push_val(ctx, o2);
                ip++;
                continue;
            }
            if (wi->aux == 12 || wi->aux == 13) {
                /* convert int lanes -> float lanes */
                zwx_v o;
                struct zw_val o2;
                uint32_t ik = (wi->k % 6) == 4 ? 2 : 3;
                int is_u = wi->aux == 13;
                for (j = 0; j < nl; ++j) {
                    uint64_t raw = lane_get(&a, ik, j);
                    if (wi->k % 6 == 4) {
                        float f = is_u ? (float)(uint32_t)raw
                                       : (float)(int32_t)raw;
                        uint32_t bits;
                        zd_memcpy(&bits, &f, 4);
                        lane_set(&o, wi->k, j, bits);
                    } else {
                        double d = is_u ? (double)raw : (double)(int64_t)raw;
                        uint64_t bits;
                        zd_memcpy(&bits, &d, 8);
                        lane_set(&o, wi->k, j, bits);
                    }
                }
                vput(&o2, &o);
                push_val(ctx, o2);
                ip++;
                continue;
            }
            /* abs / neg / popcnt / float rounding unops */
            for (j = 0; j < nl; ++j) {
                uint64_t raw = lane_get(&a, wi->k, j);
                if (wi->k % 6 == 4) {
                    float x;
                    zd_memcpy(&x, &raw, 4);
                    switch (wi->aux) {
                    case 0: {
                        uint32_t bb;
                        zd_memcpy(&bb, &x, 4);
                        bb &= 0x7fffffffu;
                        zd_memcpy(&x, &bb, 4);
                        break;
                    }
                    case 1: {
                        uint32_t bb;
                        zd_memcpy(&bb, &x, 4);
                        bb ^= 0x80000000u;
                        zd_memcpy(&x, &bb, 4);
                        break;
                    }
                    case 5: x = f32_ceil(x); break;
                    case 6: x = f32_floor(x); break;
                    case 7: x = f32_trunc(x); break;
                    case 8: x = f32_nearest(x); break;
                    default: x = f32_sqrt(x); break;
                    }
                    zd_memcpy(&raw, &x, 4);
                } else if (wi->k % 6 == 5) {
                    double x;
                    zd_memcpy(&x, &raw, 8);
                    switch (wi->aux) {
                    case 0: {
                        uint64_t bb;
                        zd_memcpy(&bb, &x, 8);
                        bb &= 0x7fffffffffffffffull;
                        zd_memcpy(&x, &bb, 8);
                        break;
                    }
                    case 1: {
                        uint64_t bb;
                        zd_memcpy(&bb, &x, 8);
                        bb ^= 0x8000000000000000ull;
                        zd_memcpy(&x, &bb, 8);
                        break;
                    }
                    case 5: x = f64_ceil(x); break;
                    case 6: x = f64_floor(x); break;
                    case 7: x = f64_trunc(x); break;
                    case 8: x = f64_nearest(x); break;
                    default: x = f64_sqrt(x); break;
                    }
                    zd_memcpy(&raw, &x, 8);
                } else {
                    uint32_t bits = zw_lane_w[wi->k % 6] * 8;
                    uint64_t msk2 = bits == 64 ? ~(uint64_t)0 : (1ull << bits) - 1;
                    if (wi->aux == 0) {
                        int64_t sv = lane_sext(raw, wi->k);
                        if (sv < 0)
                            sv = -sv;
                        raw = (uint64_t)sv & msk2;
                    } else if (wi->aux == 1) {
                        raw = (uint64_t)(-(int64_t)lane_sext(raw, wi->k)) & msk2;
                    } else if (wi->aux == 2) {
                        uint32_t n2 = 0;
                        uint64_t y = raw & msk2;
                        while (y) {
                            n2 += (uint32_t)(y & 1);
                            y >>= 1;
                        }
                        raw = n2;
                    }
                }
                lane_set(&r, wi->k, j, raw);
            }
            vput(&t1, &r);
            push_val(ctx, t1);
            ip++;
            continue;
        }
        case ZW_OP_V128_BINOP: {
            zwx_v a, b, r;
            uint32_t j, nl = zw_lane_n[wi->k % 6];
            if (wi->aux == 17) {
                /* dot_i16x8_s */
                struct zw_val o;
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                vget(&ctx->stack[--ctx->sp], &b);
                vget(&ctx->stack[--ctx->sp], &a);
                for (j = 0; j < 4; ++j) {
                    int64_t acc = 0;
                    uint32_t q;
                    for (q = 0; q < 2; ++q) {
                        int64_t x = lane_sext(lane_get(&a, 1, j * 2 + q), 1);
                        int64_t y = lane_sext(lane_get(&b, 1, j * 2 + q), 1);
                        acc += x * y;
                    }
                    lane_set(&r, 2, j, (uint64_t)(int64_t)(int32_t)acc);
                }
                o.kind = ZW_K_V128;
                vput(&o, &r);
                push_val(ctx, o);
                ip++;
                continue;
            }
            if (wi->aux >= 21) {
                /* extmul low/high (k = output kind) */
                struct zw_val o;
                uint32_t ink = (wi->k % 6) - 1;
                int hi_half = (int)(wi->aux & 1);
                int sgn = wi->aux < 23;
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                vget(&ctx->stack[--ctx->sp], &b);
                vget(&ctx->stack[--ctx->sp], &a);
                for (j = 0; j < nl; ++j) {
                    uint64_t ra = lane_get(&a, ink, j + (hi_half ? nl : 0));
                    uint64_t rb = lane_get(&b, ink, j + (hi_half ? nl : 0));
                    uint64_t out;
                    if (sgn) {
                        int64_t x = lane_sext(ra, ink), y = lane_sext(rb, ink);
                        out = (uint64_t)(x * y);
                    } else {
                        uint32_t bits = zw_lane_w[ink % 6] * 8;
                        uint64_t msk2 = bits == 64 ? ~(uint64_t)0
                                                   : (1ull << bits) - 1;
                        out = (ra & msk2) * (rb & msk2);
                    }
                    lane_set(&r, wi->k, j, out);
                }
                o.kind = ZW_K_V128;
                vput(&o, &r);
                push_val(ctx, o);
                ip++;
                continue;
            }
            if (wi->aux >= 18) {
                /* shifts: second operand is i32 scalar */
                struct zw_val o;
                uint32_t sh;
                if (ctx->sp < 2)
                    return -ZD_EINVAL;
                sh = ctx->stack[--ctx->sp].u.u32;
                vget(&ctx->stack[--ctx->sp], &a);
                for (j = 0; j < nl; ++j) {
                    uint32_t bits = zw_lane_w[wi->k % 6] * 8;
                    uint64_t msk2 = bits == 64 ? ~(uint64_t)0
                                               : (1ull << bits) - 1;
                    uint64_t raw = lane_get(&a, wi->k, j) & msk2;
                    uint32_t s = sh & (bits - 1);
                    uint64_t out;
                    if (wi->aux == 18)
                        out = (raw << s) & msk2;
                    else if (wi->aux == 19)
                        out = (uint64_t)(lane_sext(raw, wi->k) >> s) & msk2;
                    else
                        out = (raw >> s) & msk2;
                    lane_set(&r, wi->k, j, out);
                }
                o.kind = ZW_K_V128;
                vput(&o, &r);
                push_val(ctx, o);
                ip++;
                continue;
            }
            if (ctx->sp < 2)
                return -ZD_EINVAL;
            vget(&ctx->stack[--ctx->sp], &b);
            vget(&ctx->stack[--ctx->sp], &a);
            for (j = 0; j < nl; ++j) {
                uint64_t ra = lane_get(&a, wi->k, j);
                uint64_t rb = lane_get(&b, wi->k, j);
                uint64_t out = 0;
                if (wi->k % 6 == 4) {
                    float fa, fb, fr = 0.0f;
                    zd_memcpy(&fa, &ra, 4);
                    zd_memcpy(&fb, &rb, 4);
                    switch (wi->aux) {
                    case 0: fr = fa + fb; break;
                    case 1: fr = fa - fb; break;
                    case 2: fr = fa * fb; break;
                    case 3: fr = fa / fb; break;
                    case 13: fr = f32_min(fa, fb); break;
                    case 14: fr = f32_max(fa, fb); break;
                    case 15: fr = fb < fa ? fb : fa; break;
                    default: fr = fb > fa ? fb : fa; break;
                    }
                    zd_memcpy(&out, &fr, 4);
                } else if (wi->k % 6 == 5) {
                    double fa, fb, fr = 0.0;
                    zd_memcpy(&fa, &ra, 8);
                    zd_memcpy(&fb, &rb, 8);
                    switch (wi->aux) {
                    case 0: fr = fa + fb; break;
                    case 1: fr = fa - fb; break;
                    case 2: fr = fa * fb; break;
                    case 3: fr = fa / fb; break;
                    case 13: fr = f64_min(fa, fb); break;
                    case 14: fr = f64_max(fa, fb); break;
                    case 15: fr = fb < fa ? fb : fa; break;
                    default: fr = fb > fa ? fb : fa; break;
                    }
                    zd_memcpy(&out, &fr, 8);
                } else {
                    uint32_t bits = zw_lane_w[wi->k % 6] * 8;
                    uint64_t msk2 = bits == 64 ? ~(uint64_t)0
                                               : (1ull << bits) - 1;
                    int64_t sa = lane_sext(ra, wi->k), sb = lane_sext(rb, wi->k);
                    uint64_t ua = ra & msk2, ub = rb & msk2;
                    switch (wi->aux) {
                    case 0: out = (ua + ub) & msk2; break;
                    case 1: out = (ua - ub) & msk2; break;
                    case 2: out = (ua * ub) & msk2; break;
                    case 4: out = sa < sb ? ua : ub; break;
                    case 5: out = ua < ub ? ua : ub; break;
                    case 6: out = sa > sb ? ua : ub; break;
                    case 7: out = ua > ub ? ua : ub; break;
                    case 8: out = ((ua + ub + 1) >> 1) & msk2; break;
                    case 9: {
                        int64_t s = sa + sb;
                        int64_t lo = -(int64_t)(1ll << (bits - 1));
                        int64_t hi = (int64_t)((1ull << (bits - 1)) - 1);
                        if (s < lo)
                            s = lo;
                        if (s > hi)
                            s = hi;
                        out = (uint64_t)s & msk2;
                        break;
                    }
                    case 10: {
                        uint64_t s = ua + ub;
                        if (s > msk2)
                            s = msk2;
                        out = s;
                        break;
                    }
                    case 11: {
                        int64_t s = sa - sb;
                        int64_t lo = -(int64_t)(1ll << (bits - 1));
                        int64_t hi = (int64_t)((1ull << (bits - 1)) - 1);
                        if (s < lo)
                            s = lo;
                        if (s > hi)
                            s = hi;
                        out = (uint64_t)s & msk2;
                        break;
                    }
                    case 12: {
                        uint64_t s = ua >= ub ? ua - ub : 0;
                        out = s & msk2;
                        break;
                    }
                    default: break;
                    }
                }
                lane_set(&r, wi->k, j, out);
            }
            vput(&t1, &r);
            push_val(ctx, t1);
            ip++;
            continue;
        }
        default:
            return -ZD_EINVAL;
        /* end switch: every case continues or returns */
        }

        /* function return path (jumped to via goto) */
        do_return: {
            uint32_t ar = ctx->frames[ctx->nframes - 1].arity;
            uint32_t base = ctx->frames[ctx->nframes - 1].base;
            uint32_t rip = ctx->frames[ctx->nframes - 1].ret_ip;
            if (ar && ctx->sp < base + ar)
                return -ZD_EINVAL;
            for (i = 0; i < ar; ++i)
                ctx->stack[base + i] = ctx->stack[ctx->sp - ar + i];
            ctx->sp = base + ar;
            while (ctx->nlabels && ctx->labels[ctx->nlabels - 1].kind != 2)
                ctx->nlabels--;
            if (ctx->nlabels)
                ctx->nlabels--;
            ctx->nframes--;
            if (ctx->nframes == 0) {
                for (i = 0; i < ar; ++i)
                    res[i] = ctx->stack[i];
                return 0;
            }
            ip = rip;
            continue;
        }
    }
}
