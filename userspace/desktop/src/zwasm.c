#include <zeroos/desktop/zwasm.h>

/* WebAssembly 1.0 subset: decoder, validator, interpreter.  See zwasm.h. */

#define OP_UNREACHABLE 0x00
#define OP_NOP 0x01
#define OP_BLOCK 0x02
#define OP_LOOP 0x03
#define OP_IF 0x04
#define OP_ELSE 0x05
#define OP_END 0x0B
#define OP_BR 0x0C
#define OP_BR_IF 0x0D
#define OP_RETURN 0x0F
#define OP_CALL 0x10
#define OP_DROP 0x1A
#define OP_SELECT 0x1B
#define OP_LOCAL_GET 0x20
#define OP_LOCAL_SET 0x21
#define OP_LOCAL_TEE 0x22
#define OP_I32_LOAD 0x28
#define OP_I32_LOAD8_U 0x2D
#define OP_I32_STORE 0x36
#define OP_I32_STORE8 0x3A
#define OP_MEM_SIZE 0x3F
#define OP_MEM_GROW 0x40
#define OP_I32_CONST 0x41
#define OP_I32_EQZ 0x45
#define OP_I32_EQ 0x46
#define OP_I32_GE_U 0x4F
#define OP_I32_CLZ 0x67
#define OP_I32_POPCNT 0x69
#define OP_I32_ADD 0x6A
#define OP_I32_ROTR 0x78

#define VT_I32 0x7F
#define BT_EMPTY 0x40
#define VALIDATE_FRAMES 64

/* ---- LEB128 ---- */

static int read_u32(const uint8_t *p, uint32_t end, uint32_t *pos, uint32_t *out) {
    uint32_t result = 0, shift = 0, i = *pos;
    uint8_t b;
    for (;;) {
        if (i >= end) return -1;
        b = p[i++];
        if (shift == 28 && (b & 0x70) != 0) return -1; /* does not fit 32 bits */
        result |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
        if (shift > 28) return -1;
    }
    *out = result;
    *pos = i;
    return 0;
}

static int read_s32(const uint8_t *p, uint32_t end, uint32_t *pos, int32_t *out) {
    uint32_t i = *pos, shift = 0;
    uint32_t result = 0;
    uint8_t b = 0;
    for (;;) {
        if (i >= end) return -1;
        b = p[i++];
        if (shift == 28) {
            /* last byte: bits 4..6 must be sign extension of bit 3 */
            uint8_t hi = (uint8_t)(b & 0x70);
            int sign = (b & 0x08) != 0;
            if (b & 0x80) return -1;
            if (sign ? (hi != 0x70) : (hi != 0)) return -1;
            result |= (uint32_t)(b & 0x0F) << 28;
            break;
        }
        result |= (uint32_t)(b & 0x7F) << shift;
        shift += 7;
        if (!(b & 0x80)) {
            if (b & 0x40) result |= ~0u << shift;
            break;
        }
    }
    *out = (int32_t)result;
    *pos = i;
    return 0;
}

/* ---- section helpers ---- */

static int read_name(const uint8_t *p, uint32_t end, uint32_t *pos, const uint8_t **name,
                     uint32_t *nlen) {
    uint32_t n;
    if (read_u32(p, end, pos, &n) != 0) return -1;
    if (n > end - *pos) return -1;
    *name = p + *pos;
    *nlen = n;
    *pos += n;
    return 0;
}

/* ---- validation of one function body ---- */

struct vframe {
    uint8_t kind;             /* 0 function, 1 block, 2 loop, 3 if */
    uint32_t height;          /* operand height at entry */
    uint8_t arity;
    uint8_t else_seen;
    uint8_t unreachable;
    uint32_t id;
    uint32_t start_pc;
};

struct vstate {
    struct zwasm_module *m;
    struct vframe fr[VALIDATE_FRAMES];
    uint32_t nfr;
    uint32_t h;               /* operand-stack height */
    uint32_t nlocals;
    uint32_t end;             /* exclusive bound of the body */
};

static int vpop(struct vstate *s, uint32_t n) {
    struct vframe *top = &s->fr[s->nfr - 1];
    if (s->h - top->height >= n) {
        s->h -= n;
        return 0;
    }
    if (top->unreachable) {
        s->h = top->height;
        return 0;
    }
    return -1;
}

static void vpush(struct vstate *s, uint32_t n) {
    s->h += n;
}

static int vblocktype(struct vstate *s, uint32_t *pos, uint8_t *arity) {
    uint8_t b;
    if (*pos >= s->end) return -1;
    b = s->m->code[*pos];
    (*pos)++;
    if (b == BT_EMPTY) *arity = 0;
    else if (b == VT_I32) *arity = 1;
    else return -1; /* type-index block types are not in the subset */
    (void)s;
    return 0;
}

static int vmemarg(struct vstate *s, uint32_t *pos) {
    uint32_t align, offset;
    if (!s->m->has_memory) return -1;
    if (read_u32(s->m->code, s->end, pos, &align) != 0) return -1;
    if (read_u32(s->m->code, s->end, pos, &offset) != 0) return -1;
    (void)align;
    (void)offset;
    return 0;
}

static int validate_body(struct zwasm_module *m, uint32_t fi) {
    struct vstate s;
    uint32_t pc = m->funcs[fi].code_off;
    struct zwasm_func *fn = &m->funcs[fi];
    zd_memset(&s, 0, sizeof(s));
    s.m = m;
    s.nlocals = fn->nlocals;
    s.end = fn->code_end + 1;
    s.nfr = 1;
    s.fr[0].kind = 0;
    s.fr[0].height = 0;
    s.fr[0].arity = fn->nresults;
    s.h = 0;

    while (pc < s.end) {
        uint8_t op = m->code[pc];
        uint32_t here = pc;
        struct vframe *top = &s.fr[s.nfr - 1];
        pc++;
        switch (op) {
        case OP_UNREACHABLE:
            s.h = top->height;
            top->unreachable = 1;
            break;
        case OP_NOP:
            break;
        case OP_BLOCK:
        case OP_LOOP:
        case OP_IF: {
            uint8_t arity;
            if (op == OP_IF && vpop(&s, 1) != 0) return -ZD_EINVAL;
            if (vblocktype(&s, &pc, &arity) != 0) return -ZD_EINVAL;
            if (s.nfr >= VALIDATE_FRAMES || m->nctl >= ZWASM_CTL_MAX) return -ZD_EOVERFLOW;
            s.fr[s.nfr].kind = (op == OP_BLOCK) ? 1 : (op == OP_LOOP ? 2 : 3);
            s.fr[s.nfr].height = s.h;
            s.fr[s.nfr].arity = arity;
            s.fr[s.nfr].else_seen = 0;
            s.fr[s.nfr].unreachable = 0;
            s.fr[s.nfr].id = m->nctl;
            s.fr[s.nfr].start_pc = here;
            m->ctl_idx[here] = (uint16_t)m->nctl;
            m->ctl_end[m->nctl] = 0;
            m->ctl_else[m->nctl] = 0;
            m->nctl++;
            s.nfr++;
            break;
        }
        case OP_ELSE: {
            struct vframe *f = top;
            if (s.nfr == 1 || f->kind != 3 || f->else_seen) return -ZD_EINVAL;
            if (f->unreachable == 0 && s.h - f->height != f->arity) return -ZD_EINVAL;
            if (vpop(&s, s.h - f->height) != 0) return -ZD_EINVAL;
            s.h = f->height;
            f->else_seen = 1;
            f->unreachable = 0;
            m->ctl_else[f->id] = here;
            m->ctl_idx[here] = (uint16_t)f->id;
            break;
        }
        case OP_END: {
            struct vframe *f = top;
            if (f->unreachable == 0 && s.h - f->height != f->arity) return -ZD_EINVAL;
            if (f->kind == 3 && !f->else_seen && f->arity != 0) return -ZD_EINVAL;
            if (s.nfr == 1) {
                /* function body end: must be the last byte */
                if (here != fn->code_end) return -ZD_EINVAL;
                s.nfr = 0;
                break;
            }
            m->ctl_end[f->id] = here;
            m->ctl_idx[here] = (uint16_t)f->id;
            s.h = f->height + f->arity;
            s.nfr--;
            break;
        }
        case OP_BR:
        case OP_BR_IF: {
            uint32_t depth;
            struct vframe *t;
            if (read_u32(m->code, s.end, &pc, &depth) != 0) return -ZD_EINVAL;
            if (depth >= s.nfr) return -ZD_EINVAL;
            t = &s.fr[s.nfr - 1 - depth];
            if (op == OP_BR_IF && vpop(&s, 1) != 0) return -ZD_EINVAL;
            {
                uint8_t need = (t->kind == 2) ? 0 : t->arity;
                if (top->unreachable == 0 && s.h - top->height < need) return -ZD_EINVAL;
            }
            if (op == OP_BR) {
                s.h = top->height;
                top->unreachable = 1;
            }
            break;
        }
        case OP_RETURN: {
            uint8_t need = s.fr[0].arity;
            if (top->unreachable == 0 && s.h - top->height < need) return -ZD_EINVAL;
            s.h = top->height;
            top->unreachable = 1;
            break;
        }
        case OP_CALL: {
            uint32_t callee;
            struct zwasm_func *cf;
            if (read_u32(m->code, s.end, &pc, &callee) != 0) return -ZD_EINVAL;
            if (callee >= m->nfuncs) return -ZD_EINVAL;
            cf = &m->funcs[callee];
            if (vpop(&s, cf->nparams) != 0) return -ZD_EINVAL;
            vpush(&s, cf->nresults);
            break;
        }
        case OP_DROP:
            if (vpop(&s, 1) != 0) return -ZD_EINVAL;
            break;
        case OP_SELECT:
            if (vpop(&s, 3) != 0) return -ZD_EINVAL;
            vpush(&s, 1);
            break;
        case OP_LOCAL_GET: {
            uint32_t idx;
            if (read_u32(m->code, s.end, &pc, &idx) != 0 || idx >= s.nlocals) return -ZD_EINVAL;
            vpush(&s, 1);
            break;
        }
        case OP_LOCAL_SET:
        case OP_LOCAL_TEE: {
            uint32_t idx;
            if (read_u32(m->code, s.end, &pc, &idx) != 0 || idx >= s.nlocals) return -ZD_EINVAL;
            if (vpop(&s, 1) != 0) return -ZD_EINVAL;
            if (op == OP_LOCAL_TEE) vpush(&s, 1);
            break;
        }
        case OP_I32_LOAD:
        case OP_I32_LOAD8_U:
            if (vmemarg(&s, &pc) != 0) return -ZD_EINVAL;
            if (vpop(&s, 1) != 0) return -ZD_EINVAL;
            vpush(&s, 1);
            break;
        case OP_I32_STORE:
        case OP_I32_STORE8:
            if (vmemarg(&s, &pc) != 0) return -ZD_EINVAL;
            if (vpop(&s, 2) != 0) return -ZD_EINVAL;
            break;
        case OP_MEM_SIZE:
            if (!m->has_memory || pc >= s.end || m->code[pc] != 0) return -ZD_EINVAL;
            pc++;
            vpush(&s, 1);
            break;
        case OP_MEM_GROW:
            if (!m->has_memory || pc >= s.end || m->code[pc] != 0) return -ZD_EINVAL;
            pc++;
            if (vpop(&s, 1) != 0) return -ZD_EINVAL;
            vpush(&s, 1);
            break;
        case OP_I32_CONST: {
            int32_t v;
            if (read_s32(m->code, s.end, &pc, &v) != 0) return -ZD_EINVAL;
            vpush(&s, 1);
            break;
        }
        case OP_I32_EQZ:
        case OP_I32_CLZ:
        case OP_I32_CLZ + 1: /* ctz */
        case OP_I32_POPCNT:
            if (vpop(&s, 1) != 0) return -ZD_EINVAL;
            vpush(&s, 1);
            break;
        default:
            if (op >= OP_I32_EQ && op <= OP_I32_GE_U) { /* comparisons */
                if (vpop(&s, 2) != 0) return -ZD_EINVAL;
                vpush(&s, 1);
                break;
            }
            if (op >= OP_I32_ADD && op <= OP_I32_ROTR) { /* binary arithmetic */
                if (vpop(&s, 2) != 0) return -ZD_EINVAL;
                vpush(&s, 1);
                break;
            }
            return -ZD_ENOSPC; /* unsupported opcode, rejected rather than skipped */
        }
        if (s.nfr == 0) break;
    }
    if (s.nfr != 0) return -ZD_EINVAL;
    if (pc != s.end) return -ZD_EINVAL;
    return 0;
}

/* ---- load ---- */

static int section_rank(uint8_t id) {
    switch (id) {
    case 1: return 1;
    case 3: return 3;
    case 5: return 5;
    case 7: return 7;
    case 10: return 10;
    case 11: return 11;
    default: return -1;
    }
}

static int parse_types(struct zwasm_module *m, const uint8_t *p, uint32_t end) {
    uint32_t pos = 0, n, i;
    if (read_u32(p, end, &pos, &n) != 0 || n > ZWASM_TYPES) return -ZD_EOVERFLOW;
    m->ntypes = n;
    for (i = 0; i < n; ++i) {
        uint32_t np, nr, k;
        if (pos >= end || p[pos++] != 0x60) return -ZD_EINVAL;
        if (read_u32(p, end, &pos, &np) != 0) return -ZD_EINVAL;
        if (np > ZWASM_PARAMS) return -ZD_ENOSPC;
        for (k = 0; k < np; ++k) {
            if (pos >= end) return -ZD_EINVAL;
            if (p[pos++] != VT_I32) return -ZD_ENOSPC; /* non-i32 value type */
        }
        if (read_u32(p, end, &pos, &nr) != 0) return -ZD_EINVAL;
        if (nr > 1) return -ZD_ENOSPC;
        for (k = 0; k < nr; ++k) {
            if (pos >= end) return -ZD_EINVAL;
            if (p[pos++] != VT_I32) return -ZD_ENOSPC;
        }
        m->type_np[i] = (uint8_t)np;
        m->type_nr[i] = (uint8_t)nr;
    }
    return pos == end ? 0 : -ZD_EINVAL;
}

static int parse_functions(struct zwasm_module *m, const uint8_t *p, uint32_t end) {
    uint32_t pos = 0, n, i;
    if (read_u32(p, end, &pos, &n) != 0 || n > ZWASM_FUNCS) return -ZD_EOVERFLOW;
    m->nfuncs = n;
    for (i = 0; i < n; ++i) {
        uint32_t t;
        if (read_u32(p, end, &pos, &t) != 0 || t >= m->ntypes) return -ZD_EINVAL;
        m->funcs[i].nparams = m->type_np[t];
        m->funcs[i].nresults = m->type_nr[t];
    }
    return pos == end ? 0 : -ZD_EINVAL;
}

static int parse_memory(struct zwasm_module *m, const uint8_t *p, uint32_t end) {
    uint32_t pos = 0, n, flags, min, max = 0;
    if (read_u32(p, end, &pos, &n) != 0 || n > 1) return -ZD_ENOSPC;
    if (n == 0) return pos == end ? 0 : -ZD_EINVAL;
    if (pos >= end) return -ZD_EINVAL;
    flags = p[pos++];
    if (flags > 1) return -ZD_EINVAL;
    if (read_u32(p, end, &pos, &min) != 0) return -ZD_EINVAL;
    if (flags == 1 && read_u32(p, end, &pos, &max) != 0) return -ZD_EINVAL;
    if (min > ZWASM_MEM_PAGES) return -ZD_ENOSPC;
    if (flags == 1 && (max < min || max > ZWASM_MEM_PAGES)) return -ZD_ENOSPC;
    m->has_memory = 1;
    m->mem_min_pages = min;
    return pos == end ? 0 : -ZD_EINVAL;
}

static int parse_exports(struct zwasm_module *m, const uint8_t *p, uint32_t end) {
    uint32_t pos = 0, n, i, k;
    if (read_u32(p, end, &pos, &n) != 0 || n > ZWASM_EXPORTS) return -ZD_EOVERFLOW;
    m->nexports = n;
    for (i = 0; i < n; ++i) {
        const uint8_t *name;
        uint32_t nlen, idx;
        if (read_name(p, end, &pos, &name, &nlen) != 0) return -ZD_EINVAL;
        if (nlen == 0 || nlen >= ZWASM_NAME_MAX) return -ZD_EINVAL;
        for (k = 0; k < nlen; ++k)
            if (name[k] < 0x20 || name[k] > 0x7E) return -ZD_EINVAL; /* ASCII names only */
        if (pos >= end) return -ZD_EINVAL;
        {
            uint8_t kind = p[pos++];
            if (read_u32(p, end, &pos, &idx) != 0) return -ZD_EINVAL;
            if (kind == 0x00) {
                if (idx >= m->nfuncs) return -ZD_EINVAL;
            } else {
                return -ZD_ENOSPC; /* memory, table, global exports */
            }
            m->exports[i].func = idx;
        }
        zd_memcpy(m->exports[i].name, name, nlen);
        m->exports[i].name_len = (uint8_t)nlen;
        for (k = 0; k < i; ++k)
            if (m->exports[k].name_len == nlen && zd_memcmp(m->exports[k].name, name, nlen) == 0)
                return -ZD_EINVAL;
    }
    return pos == end ? 0 : -ZD_EINVAL;
}

static int parse_code(struct zwasm_module *m, const uint8_t *p, uint32_t end) {
    uint32_t pos = 0, n, i;
    if (read_u32(p, end, &pos, &n) != 0) return -ZD_EINVAL;
    if (n != m->nfuncs) return -ZD_EINVAL;
    for (i = 0; i < n; ++i) {
        uint32_t size, bend, lpos, ngroups, g, total = m->funcs[i].nparams;
        if (read_u32(p, end, &pos, &size) != 0) return -ZD_EINVAL;
        if (size > end - pos || size == 0) return -ZD_EINVAL;
        bend = pos + size;
        lpos = pos;
        if (read_u32(p, bend, &lpos, &ngroups) != 0) return -ZD_EINVAL;
        for (g = 0; g < ngroups; ++g) {
            uint32_t cnt;
            if (read_u32(p, bend, &lpos, &cnt) != 0) return -ZD_EINVAL;
            if (cnt > ZWASM_LOCALS || total + cnt > ZWASM_LOCALS) return -ZD_EOVERFLOW;
            if (lpos >= bend) return -ZD_EINVAL;
            if (p[lpos++] != VT_I32) return -ZD_ENOSPC;
            total += cnt;
        }
        if (bend - lpos == 0 || p[bend - 1] != OP_END) return -ZD_EINVAL;
        /* copy the instruction bytes into the module's code area */
        if (m->code_len + (bend - lpos) > ZWASM_CODE_MAX) return -ZD_EOVERFLOW;
        m->funcs[i].nlocals = (uint8_t)total;
        m->funcs[i].code_off = m->code_len;
        zd_memcpy(m->code + m->code_len, p + lpos, bend - lpos);
        m->code_len += bend - lpos;
        m->funcs[i].code_end = m->code_len - 1;
        {
            int rc = validate_body(m, i);
            if (rc != 0) return rc;
        }
        pos = bend;
    }
    return pos == end ? 0 : -ZD_EINVAL;
}

static int parse_data(struct zwasm_module *m, const uint8_t *p, uint32_t end) {
    uint32_t pos = 0, n, i;
    if (read_u32(p, end, &pos, &n) != 0 || n > ZWASM_DATA_SEGS) return -ZD_EOVERFLOW;
    m->nsegs = n;
    for (i = 0; i < n; ++i) {
        uint32_t flags, len;
        int32_t off;
        if (read_u32(p, end, &pos, &flags) != 0) return -ZD_EINVAL;
        if (flags != 0 || !m->has_memory) return -ZD_ENOSPC; /* passive or other memories */
        if (pos >= end || p[pos++] != OP_I32_CONST) return -ZD_EINVAL;
        if (read_s32(p, end, &pos, &off) != 0) return -ZD_EINVAL;
        if (pos >= end || p[pos++] != OP_END) return -ZD_EINVAL;
        if (off < 0) return -ZD_EINVAL;
        if (read_u32(p, end, &pos, &len) != 0) return -ZD_EINVAL;
        if (len > end - pos) return -ZD_EINVAL;
        if (len > ZWASM_DATA_MAX - m->data_len) return -ZD_EOVERFLOW;
        m->segs[i].offset = (uint32_t)off;
        m->segs[i].len = len;
        m->segs[i].data_off = m->data_len;
        zd_memcpy(m->data + m->data_len, p + pos, len);
        m->data_len += len;
        pos += len;
    }
    return pos == end ? 0 : -ZD_EINVAL;
}

int zwasm_load(struct zwasm_module *m, const uint8_t *bin, uint32_t len) {
    uint32_t pos = 8;
    int last_rank = 0;
    int have_code = 0, have_func = 0;
    if (!m || !bin) return -ZD_EINVAL;
    zd_memset(m, 0, sizeof(*m));
    if (len < 8 || bin[0] != 0x00 || bin[1] != 'a' || bin[2] != 's' || bin[3] != 'm')
        return -ZD_EINVAL;
    if (bin[4] != 1 || bin[5] != 0 || bin[6] != 0 || bin[7] != 0) return -ZD_EINVAL;

    while (pos < len) {
        uint8_t id = bin[pos++];
        uint32_t size, sec_end;
        int rc = 0;
        if (read_u32(bin, len, &pos, &size) != 0) return -ZD_EINVAL;
        if (size > len - pos) return -ZD_EINVAL;
        sec_end = pos + size;
        if (id == 0) { /* custom section: skipped, not interpreted */
            pos = sec_end;
            continue;
        }
        if (section_rank(id) < 0) {
            if (id == 2 || id == 4 || id == 6 || id == 8 || id == 9 || id == 12) return -ZD_ENOSPC;
            return -ZD_EINVAL;
        }
        if (section_rank(id) <= last_rank) return -ZD_EINVAL; /* order and no duplicates */
        last_rank = section_rank(id);
        switch (id) {
        case 1: rc = parse_types(m, bin + pos, size); break;
        case 3: rc = parse_functions(m, bin + pos, size); have_func = 1; break;
        case 5: rc = parse_memory(m, bin + pos, size); break;
        case 7: rc = parse_exports(m, bin + pos, size); break;
        case 10: rc = parse_code(m, bin + pos, size); have_code = 1; break;
        case 11: rc = parse_data(m, bin + pos, size); break;
        default: rc = -ZD_EINVAL; break;
        }
        if (rc != 0) return rc;
        pos = sec_end;
    }
    if (have_code && !have_func) return -ZD_EINVAL;
    if (m->nfuncs > 0 && !have_code) return -ZD_EINVAL;
    return 0;
}

/* ---- instance ---- */

int zwasm_instantiate(struct zwasm_instance *inst, const struct zwasm_module *m) {
    uint32_t i;
    if (!inst || !m) return -ZD_EINVAL;
    zd_memset(inst, 0, sizeof(*inst));
    inst->m = m;
    inst->mem_pages = m->has_memory ? m->mem_min_pages : 0;
    for (i = 0; i < m->nsegs; ++i) {
        uint64_t end = (uint64_t)m->segs[i].offset + m->segs[i].len;
        if (end > (uint64_t)inst->mem_pages * 65536u) return -ZD_EOVERFLOW;
        zd_memcpy(inst->mem + m->segs[i].offset, m->data + m->segs[i].data_off, m->segs[i].len);
    }
    return 0;
}

int zwasm_find_export(const struct zwasm_module *m, const char *name) {
    uint32_t i, n = 0;
    if (!m || !name) return -1;
    while (name[n]) ++n;
    for (i = 0; i < m->nexports; ++i) {
        if (m->exports[i].func == (uint32_t)-1) continue;
        if (m->exports[i].name_len == n && zd_memcmp(m->exports[i].name, name, n) == 0)
            return (int)i;
    }
    return -1;
}

/* ---- interpreter ---- */

static uint32_t rotl32(uint32_t a, uint32_t b) {
    uint32_t s = b & 31u;
    return s ? (a << s) | (a >> (32u - s)) : a;
}

static uint32_t rotr32(uint32_t a, uint32_t b) {
    uint32_t s = b & 31u;
    return s ? (a >> s) | (a << (32u - s)) : a;
}

static uint32_t clz32(uint32_t a) {
    uint32_t n = 0;
    if (a == 0) return 32;
    while (!(a & 0x80000000u)) { a <<= 1; ++n; }
    return n;
}

static uint32_t ctz32(uint32_t a) {
    uint32_t n = 0;
    if (a == 0) return 32;
    while (!(a & 1u)) { a >>= 1; ++n; }
    return n;
}

static uint32_t popcnt32(uint32_t a) {
    uint32_t n = 0;
    while (a) { a &= a - 1; ++n; }
    return n;
}

static int run_body(struct zwasm_instance *inst, uint32_t fi, uint32_t fp);

static int run_func(struct zwasm_instance *inst, uint32_t fi, uint32_t fp) {
    int rc;
    if (inst->depth >= ZWASM_CALL_DEPTH) return ZW_TRAP_CALL_DEPTH;
    inst->depth++;
    rc = run_body(inst, fi, fp);
    inst->depth--;
    return rc;
}

#define PUSH(v) do { uint32_t pv_ = (uint32_t)(v); if (inst->sp >= ZWASM_STACK) return ZW_TRAP_STACK; inst->stack[inst->sp++] = pv_; } while (0)
#define POP() (inst->stack[--inst->sp])

static int push_label(struct zwasm_instance *inst, uint8_t arity, uint32_t cont, uint8_t is_loop,
                      uint8_t is_func) {
    struct zwasm_label *l;
    if (inst->nlabels >= ZWASM_LABELS) return ZW_TRAP_STACK;
    l = &inst->labels[inst->nlabels++];
    l->height = inst->sp;
    l->arity = arity;
    l->cont = cont;
    l->is_loop = is_loop;
    l->is_func = is_func;
    return ZW_OK;
}

/* Moves the top `arity` values down to `height` and drops operands above. */
static void settle(struct zwasm_instance *inst, uint32_t height, uint8_t arity) {
    uint32_t i;
    for (i = 0; i < arity; ++i) inst->stack[height + i] = inst->stack[inst->sp - arity + i];
    inst->sp = height + arity;
}

static int run_body(struct zwasm_instance *inst, uint32_t fi, uint32_t fp) {
    const struct zwasm_module *m = inst->m;
    const struct zwasm_func *fn = &m->funcs[fi];
    uint32_t pc = fn->code_off;
    uint32_t fl; /* index of this call's function label */
    int rc;

    rc = push_label(inst, fn->nresults, fn->code_end + 1, 0, 1);
    if (rc != ZW_OK) {  return rc; }
    fl = inst->nlabels - 1;
    inst->labels[fl].height = fp;

    for (;;) {
        uint8_t op;
        if (inst->fuel-- <= 0) {  return ZW_TRAP_BUDGET; }
        op = m->code[pc++];
        switch (op) {
        case OP_UNREACHABLE:
            
            return ZW_TRAP_UNREACHABLE;
        case OP_NOP:
            break;
        case OP_BLOCK:
        case OP_LOOP: {
            uint8_t arity = (m->code[pc] == VT_I32) ? 1 : 0;
            uint32_t id, cont;
            pc++;
            id = m->ctl_idx[pc - 2];
            if (op == OP_LOOP) cont = pc - 2;
            else cont = m->ctl_end[id] + 1;
            rc = push_label(inst, op == OP_LOOP ? 0 : arity, cont, op == OP_LOOP, 0);
            if (rc != ZW_OK) {  return rc; }
            break;
        }
        case OP_IF: {
            uint8_t arity = (m->code[pc] == VT_I32) ? 1 : 0;
            uint32_t id, endpc, elsepc;
            uint32_t cond;
            pc++;
            id = m->ctl_idx[pc - 2];
            endpc = m->ctl_end[id];
            elsepc = m->ctl_else[id];
            cond = POP();
            if (cond) {
                rc = push_label(inst, arity, endpc + 1, 0, 0);
                if (rc != ZW_OK) {  return rc; }
            } else if (elsepc) {
                rc = push_label(inst, arity, endpc + 1, 0, 0);
                if (rc != ZW_OK) {  return rc; }
                pc = elsepc + 1;
            } else {
                pc = endpc + 1;
            }
            break;
        }
        case OP_ELSE: {
            /* reached at the end of a taken then-branch: run to the matching end */
            uint32_t id = m->ctl_idx[pc - 1];
            pc = m->ctl_end[id];
            break;
        }
        case OP_END: {
            struct zwasm_label l;
            if (inst->nlabels == 0) {  return ZW_TRAP_STACK; }
            l = inst->labels[--inst->nlabels];
            settle(inst, l.height, l.arity);
            if (l.is_func) {
                
                return ZW_OK;
            }
            break;
        }
        case OP_BR:
        case OP_BR_IF: {
            uint32_t depth = 0, shift = 0;
            uint32_t idx, target;
            struct zwasm_label l;
            uint8_t b;
            int taken = 1;
            do {
                b = m->code[pc++];
                depth |= (uint32_t)(b & 0x7F) << shift;
                shift += 7;
            } while (b & 0x80);
            if (op == OP_BR_IF) taken = POP() != 0;
            if (!taken) break;
            idx = inst->nlabels - 1 - depth;
            target = idx;
            l = inst->labels[target];
            settle(inst, l.height, l.is_loop ? 0 : l.arity);
            inst->nlabels = target;
            if (l.is_func) {
                
                return ZW_OK;
            }
            pc = l.cont;
            break;
        }
        case OP_RETURN: {
            struct zwasm_label *f = &inst->labels[fl];
            settle(inst, f->height, f->arity);
            inst->nlabels = fl;
            
            return ZW_OK;
        }
        case OP_CALL: {
            uint32_t callee = 0, shift = 0, np, nl, k;
            uint8_t b;
            do {
                b = m->code[pc++];
                callee |= (uint32_t)(b & 0x7F) << shift;
                shift += 7;
            } while (b & 0x80);
            np = m->funcs[callee].nparams;
            nl = m->funcs[callee].nlocals;
            {
                uint32_t nfp = inst->sp - np;
                for (k = np; k < nl; ++k) PUSH(0);
                rc = run_func(inst, callee, nfp);
                if (rc != ZW_OK) {  return rc; }
                inst->sp = nfp + m->funcs[callee].nresults;
            }
            break;
        }
        case OP_DROP:
            (void)POP();
            break;
        case OP_SELECT: {
            uint32_t c = POP(), b2 = POP(), a = POP();
            PUSH(c ? a : b2);
            break;
        }
        case OP_LOCAL_GET: {
            uint32_t idx = 0, shift = 0;
            uint8_t b;
            do { b = m->code[pc++]; idx |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            PUSH(inst->stack[fp + idx]);
            break;
        }
        case OP_LOCAL_SET:
        case OP_LOCAL_TEE: {
            uint32_t idx = 0, shift = 0, v;
            uint8_t b;
            do { b = m->code[pc++]; idx |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            v = (op == OP_LOCAL_TEE) ? inst->stack[inst->sp - 1] : POP();
            inst->stack[fp + idx] = v;
            break;
        }
        case OP_I32_LOAD:
        case OP_I32_LOAD8_U: {
            uint32_t align = 0, offset = 0, shift = 0, addr, ea, limit;
            uint8_t b;
            do { b = m->code[pc++]; align |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            shift = 0;
            do { b = m->code[pc++]; offset |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            addr = POP();
            ea = addr + offset;
            limit = inst->mem_pages * 65536u;
            if (ea < addr) {  return ZW_TRAP_MEMORY; } /* wrap */
            if (op == OP_I32_LOAD) {
                if ((uint64_t)ea + 4 > limit) {  return ZW_TRAP_MEMORY; }
                PUSH((uint32_t)inst->mem[ea] | ((uint32_t)inst->mem[ea + 1] << 8) |
                     ((uint32_t)inst->mem[ea + 2] << 16) | ((uint32_t)inst->mem[ea + 3] << 24));
            } else {
                if ((uint64_t)ea + 1 > limit) {  return ZW_TRAP_MEMORY; }
                PUSH(inst->mem[ea]);
            }
            break;
        }
        case OP_I32_STORE:
        case OP_I32_STORE8: {
            uint32_t align = 0, offset = 0, shift = 0, v, addr, ea, limit;
            uint8_t b;
            do { b = m->code[pc++]; align |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            shift = 0;
            do { b = m->code[pc++]; offset |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            v = POP();
            addr = POP();
            ea = addr + offset;
            limit = inst->mem_pages * 65536u;
            if (ea < addr) {  return ZW_TRAP_MEMORY; }
            if (op == OP_I32_STORE) {
                if ((uint64_t)ea + 4 > limit) {  return ZW_TRAP_MEMORY; }
                inst->mem[ea] = (uint8_t)v;
                inst->mem[ea + 1] = (uint8_t)(v >> 8);
                inst->mem[ea + 2] = (uint8_t)(v >> 16);
                inst->mem[ea + 3] = (uint8_t)(v >> 24);
            } else {
                if ((uint64_t)ea + 1 > limit) {  return ZW_TRAP_MEMORY; }
                inst->mem[ea] = (uint8_t)v;
            }
            break;
        }
        case OP_MEM_SIZE:
            pc++; /* reserved byte */
            PUSH(inst->mem_pages);
            break;
        case OP_MEM_GROW: {
            uint32_t n = POP();
            uint32_t old = inst->mem_pages;
            pc++; /* reserved byte */
            if ((uint64_t)old + n > ZWASM_MEM_PAGES) {
                PUSH((uint32_t)-1);
            } else {
                uint32_t i;
                for (i = old * 65536u; i < (old + n) * 65536u; ++i) inst->mem[i] = 0;
                inst->mem_pages = old + n;
                PUSH(old);
            }
            break;
        }
        case OP_I32_CONST: {
            uint32_t v = 0, shift = 0;
            uint8_t b;
            do { b = m->code[pc++]; v |= (uint32_t)(b & 0x7F) << shift; shift += 7; } while (b & 0x80);
            if (shift < 32 && (b & 0x40)) v |= ~0u << shift;
            PUSH(v);
            break;
        }
        case OP_I32_EQZ:
            PUSH(POP() == 0);
            break;
        case OP_I32_CLZ:
            PUSH(clz32(POP()));
            break;
        case OP_I32_CLZ + 1:
            PUSH(ctz32(POP()));
            break;
        case OP_I32_POPCNT:
            PUSH(popcnt32(POP()));
            break;
        default:
            if (op >= OP_I32_EQ && op <= OP_I32_GE_U) {
                uint32_t b2 = POP(), a = POP();
                int32_t sa = (int32_t)a, sb = (int32_t)b2;
                uint32_t r = 0;
                switch (op) {
                case 0x46: r = a == b2; break;
                case 0x47: r = a != b2; break;
                case 0x48: r = sa < sb; break;
                case 0x49: r = a < b2; break;
                case 0x4A: r = sa > sb; break;
                case 0x4B: r = a > b2; break;
                case 0x4C: r = sa <= sb; break;
                case 0x4D: r = a <= b2; break;
                case 0x4E: r = sa >= sb; break;
                default: r = a >= b2; break;
                }
                PUSH(r);
                break;
            }
            if (op >= OP_I32_ADD && op <= OP_I32_ROTR) {
                uint32_t b2 = POP(), a = POP(), r = 0;
                int32_t sa = (int32_t)a, sb = (int32_t)b2;
                switch (op) {
                case 0x6A: r = a + b2; break;
                case 0x6B: r = a - b2; break;
                case 0x6C: r = a * b2; break;
                case 0x6D: /* div_s */
                    if (b2 == 0) {  return ZW_TRAP_DIVIDE; }
                    if (sa == INT32_MIN && sb == -1) {  return ZW_TRAP_OVERFLOW; }
                    r = (uint32_t)(sa / sb);
                    break;
                case 0x6E: /* div_u */
                    if (b2 == 0) {  return ZW_TRAP_DIVIDE; }
                    r = a / b2;
                    break;
                case 0x6F: /* rem_s */
                    if (b2 == 0) {  return ZW_TRAP_DIVIDE; }
                    r = (sa == INT32_MIN && sb == -1) ? 0 : (uint32_t)(sa % sb);
                    break;
                case 0x70: /* rem_u */
                    if (b2 == 0) {  return ZW_TRAP_DIVIDE; }
                    r = a % b2;
                    break;
                case 0x71: r = a & b2; break;
                case 0x72: r = a | b2; break;
                case 0x73: r = a ^ b2; break;
                case 0x74: r = a << (b2 & 31u); break;
                case 0x75: r = (uint32_t)(sa >> (b2 & 31u)); break;
                case 0x76: r = a >> (b2 & 31u); break;
                case 0x77: r = rotl32(a, b2); break;
                default: r = rotr32(a, b2); break;
                }
                PUSH(r);
                break;
            }
            
            return ZW_TRAP_UNREACHABLE; /* unreachable after validation */
        }
    }
}

int zwasm_invoke(struct zwasm_instance *inst, uint32_t export_index, const uint32_t *args,
                 uint32_t nargs, uint32_t *result, int64_t fuel) {
    const struct zwasm_module *m;
    uint32_t fi, k, fp;
    int rc;
    if (!inst || !inst->m || export_index >= inst->m->nexports) return ZW_ERR_NOT_FOUND;
    m = inst->m;
    fi = m->exports[export_index].func;
    if (fi == (uint32_t)-1 || fi >= m->nfuncs) return ZW_ERR_NOT_FOUND;
    if (nargs != m->funcs[fi].nparams) return ZW_ERR_ARG;
    if (nargs && !args) return ZW_ERR_ARG;

    inst->sp = 0;
    inst->nlabels = 0;
    inst->depth = 0;
    inst->fuel = fuel;
    for (k = 0; k < nargs; ++k) inst->stack[inst->sp++] = args[k];
    fp = 0;
    for (k = m->funcs[fi].nparams; k < m->funcs[fi].nlocals; ++k) inst->stack[inst->sp++] = 0;
    rc = run_func(inst, fi, fp);
    if (rc != ZW_OK) return rc;
    if (result) *result = m->funcs[fi].nresults ? inst->stack[fp] : 0;
    return ZW_OK;
}
