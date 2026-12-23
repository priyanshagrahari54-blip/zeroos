/* zwgsl — WGSL subset -> flat IR compiler + interpreter.  Zero heap. */

#include <zeroos/desktop/zwgsl.h>

/* ============================== lexer ============================== */

struct tok {
    int kind; /* 0 eof, 1 id, 2 num, 3 punct */
    char text[32];
    double num;
    char punct;
};

struct lex {
    const char *s;
    uint32_t len, pos;
    struct tok t;
};

static int is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static int is_digit(char c) { return c >= '0' && c <= '9'; }

static void lex_next(struct lex *l) {
    char c;
    uint32_t n = 0;
    l->t.kind = 0;
    l->t.text[0] = 0;
    l->t.punct = 0;
    for (;;) {
        while (l->pos < l->len) {
            c = l->s[l->pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                l->pos++;
            else
                break;
        }
        if (l->pos + 1 < l->len && l->s[l->pos] == '/' &&
            l->s[l->pos + 1] == '/') {
            while (l->pos < l->len && l->s[l->pos] != '\n')
                l->pos++;
            continue;
        }
        break;
    }
    if (l->pos >= l->len)
        return;
    c = l->s[l->pos];
    if (is_alpha(c)) {
        l->t.kind = 1;
        while (l->pos < l->len &&
               (is_alpha(l->s[l->pos]) || is_digit(l->s[l->pos])) && n < 31)
            l->t.text[n++] = l->s[l->pos++];
        l->t.text[n] = 0;
        return;
    }
    if (is_digit(c)) {
        double v = 0, frac = 1;
        int seen_dot = 0;
        l->t.kind = 2;
        while (l->pos < l->len) {
            c = l->s[l->pos];
            if (is_digit(c)) {
                if (!seen_dot)
                    v = v * 10 + (c - '0');
                else {
                    frac *= 0.1;
                    v += (c - '0') * frac;
                }
                l->pos++;
            } else if (c == '.' && !seen_dot) {
                seen_dot = 1;
                l->pos++;
            } else if (c == 'f' || c == 'u' || c == 'i') {
                l->pos++; /* numeric suffix */
                break;
            } else
                break;
        }
        l->t.num = v;
        return;
    }
    l->t.kind = 3;
    l->t.punct = c;
    l->pos++;
}

static int tok_kw(struct lex *l, const char *s) {
    uint32_t i = 0;
    if (l->t.kind != 1)
        return 0;
    while (s[i] && l->t.text[i] == s[i])
        i++;
    return s[i] == 0 && l->t.text[i] == 0;
}
static int tok_punct(struct lex *l, char p) {
    return l->t.kind == 3 && l->t.punct == p;
}
static int tok_at_kw(struct lex *l, const char *s) {
    return tok_kw(l, s); /* used after consuming '@' */
}

/* ============================== state ============================== */

struct local {
    char name[32];
    uint8_t reg;
    uint8_t kind; /* 0 f32 .. 3 vec4 */
    uint8_t is_mat;
    uint8_t is_arr; /* array: reg holds the data base */
    uint32_t mat_off;
};

struct cstate {
    struct zwgsl_ir *ir;
    struct zwgsl_prog *p;
    struct lex l;
    struct local locals[64];
    uint32_t nlocals;
    uint8_t next_reg;
    int stage; /* 0 vs 1 fs */
    int err;
    int in_fn;
    uint32_t uni_cursor; /* running std140 byte offset */
    uint32_t ret_base;   /* index into p->unis[] of the vs return struct */
    int have_ret;        /* vs returns a struct */
    uint8_t tbase;       /* temps >= tbase are scratch; locals sit below */
    uint8_t max_reg;     /* high-water mark of next_reg across entries */
    uint8_t arr_pin;     /* array data regs live below this — never reuse */
    char tex_name[24];
    char smp_name[24];
    /* user functions (§5.3): recorded, inlined at call sites */
    struct fnrec {
        char name[32];
        char params[8][32];
        uint8_t np;
        uint32_t body_start; /* source pos of '{' */
        uint32_t body_end;   /* source pos just past '}' */
    } fns[8];
    int nfns;
    int fn_depth;            /* >0 while inlining a body */
    uint8_t fn_ret;          /* result reg of current inline */
    uint32_t fn_endjmp[16];
    int nfnjmp;
};


static void seterr(struct cstate *c, int e) {
    if (!c->err) {
        c->err = e;
    }
}

static uint8_t emit(struct cstate *c, uint8_t op, uint8_t dst, uint8_t a,
                    uint8_t b, uint32_t imm) {
    struct zwgsl_opq *q;
    if (c->ir->used >= ZWGSL_IR_MAX) {
        seterr(c, -ZD_EOVERFLOW);
        return 0;
    }
    q = &c->ir->ops[c->ir->used];
    q->op = op;
    q->dst = dst;
    q->a = a;
    q->b = b;
    q->imm = imm;
    return (uint8_t)c->ir->used++;
}

static uint8_t reg_alloc(struct cstate *c) {
    if (c->next_reg >= ZWGSL_REGS) {
        seterr(c, -ZD_EOVERFLOW);
        return 0;
    }
    if (c->next_reg + 1 > c->max_reg)
        c->max_reg = c->next_reg + 1;
    return c->next_reg++;
}

/* dst for a binary/unary op: reuse a dead operand's temp slot when possible */
static int reg_is_local(struct cstate *c, uint8_t r) {
    uint32_t i;
    for (i = 0; i < c->nlocals; ++i)
        if (c->locals[i].reg == r)
            return 1;
    return 0;
}
static uint8_t dst_reuse(struct cstate *c, uint8_t ra, uint8_t rb) {
    /* never clobber a local's register (loops re-read locals across
     * statements — §5.3 regression guard) */
    if (ra >= c->tbase && ra + 1 < ZWGSL_REGS && !reg_is_local(c, ra))
        return ra;
    if (rb >= c->tbase && rb + 1 < ZWGSL_REGS && !reg_is_local(c, rb))
        return rb;
    return reg_alloc(c);
}

struct val {
    uint8_t kind;  /* 0 f32 .. 3 vec4 */
    uint8_t is_mat;
    uint8_t is_arr; /* array/ptr: reg holds the data base */
    uint8_t reg;
    uint32_t mat_off; /* float index of column 0 */
    uint8_t mat_dim;  /* 2,3,4 */
};

static uint32_t swiz_imm(const char *swz, int len) {
    uint32_t imm = (uint32_t)len;
    int i;
    for (i = 0; i < len; ++i) {
        char ch = swz[i];
        uint32_t comp = (ch == 'x' || ch == 'r') ? 0 : (ch == 'y' || ch == 'g') ? 1
                        : (ch == 'z' || ch == 'b') ? 2 : 3;
        imm |= comp << (8 + 2 * i);
    }
    return imm;
}

static struct val swizzle(struct cstate *c, struct val v, const char *swz,
                          int len) {
    struct val r;
    uint8_t d = dst_reuse(c, v.reg, 255);
    emit(c, ZWGSL_OP_SWIZ, d, v.reg, 0, swiz_imm(swz, len));
    if (d + 1 < ZWGSL_REGS && d + 1 > c->next_reg)
        c->next_reg = (uint8_t)(d + 1);
    else if (v.reg >= c->tbase && d + 1 < ZWGSL_REGS)
        c->next_reg = (uint8_t)(d + 1); /* v's slot became d's */
    r.kind = (uint8_t)(len - 1);
    r.is_mat = 0;
    r.reg = d;
    r.mat_off = 0;
    r.mat_dim = 0;
    return r;
}

static struct val parse_expr(struct cstate *c);
static uint32_t parse_u32(struct cstate *c);
static void parse_block(struct cstate *c);
static void parse_stmt(struct cstate *c);
static void parse_block(struct cstate *c);
static struct local *add_local(struct cstate *c, const char *name);

static struct local *find_local(struct cstate *c, const char *name) {
    uint32_t i;
    for (i = c->nlocals; i > 0; --i) {
        struct local *l = &c->locals[i - 1];
        uint32_t k = 0;
        while (name[k] && l->name[k] == name[k])
            k++;
        if (!name[k] && !l->name[k])
            return l;
    }
    return NULL;
}

/* ============================== types ============================== */

static int type_kind(const char *s) { /* -1 unknown */
    if (zd_str_equal(s, "f32"))
        return 0;
    if (zd_str_equal(s, "vec2"))
        return 1;
    if (zd_str_equal(s, "vec3"))
        return 2;
    if (zd_str_equal(s, "vec4"))
        return 3;
    return -1;
}

static int type_is_mat(const char *s) {
    if (zd_str_equal(s, "mat2x2") || zd_str_equal(s, "mat2"))
        return 2;
    if (zd_str_equal(s, "mat3x3") || zd_str_equal(s, "mat3"))
        return 3;
    if (zd_str_equal(s, "mat4x4") || zd_str_equal(s, "mat4"))
        return 4;
    return 0;
}

static int type_comps(int kind) {
    return kind + 1;
}

/* std140 field placement */
static uint32_t std140_align(int kind, int mat_dim) {
    if (mat_dim)
        return 16;
    if (kind == 0)
        return 4;
    if (kind == 1)
        return 8;
    return 16;
}
static uint32_t std140_size(int kind, int mat_dim) {
    if (mat_dim)
        return (uint32_t)mat_dim * 16;
    if (kind == 0)
        return 4;
    if (kind == 1)
        return 8;
    if (kind == 2)
        return 12;
    return 16;
}

/* ============================== expressions ============================== */

static struct val parse_primary(struct cstate *c) {
    struct val r;
    r.kind = 0;
    r.is_mat = 0;
    r.is_arr = 0;
    r.mat_off = 0;
    r.mat_dim = 0;
    r.reg = 0;
    r.mat_off = 0;
    r.mat_dim = 0;
    if (c->err)
        return r;
    if (c->l.t.kind == 2) { /* number */
        uint8_t d = reg_alloc(c);
        struct zwgsl_opq *q;
        emit(c, ZWGSL_OP_MOV, d, 0, 0, 0);
        q = &c->ir->ops[c->ir->used - 1];
        /* stash the literal in the op itself via NOP-imm trick:
         * MOV dst, a=0 with imm = we need float bits.  Use LOAD imm form:
         * dedicated: treat NOP with b=255 as "load literal": rewrite op */
        {
            float fv = (float)c->l.t.num;
            uint32_t bits;
            zd_memcpy(&bits, &fv, 4);
            q->op = ZWGSL_OP_NOP;
            q->dst = d;
            q->a = 255; /* marker: literal load */
            q->imm = bits;
        }
        lex_next(&c->l);
        r.reg = d;
        return r;
    }
    if (tok_punct(&c->l, '(')) {
        lex_next(&c->l);
        r = parse_expr(c);
        if (!tok_punct(&c->l, ')'))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        return r;
    }
    if (c->l.t.kind == 1) { /* identifier / call / builtin */
        char name[32];
        uint32_t i;
        for (i = 0; i < 32; ++i)
            name[i] = c->l.t.text[i];
        lex_next(&c->l);
        /* generic type args: vec4<f32>( ...) — only for type constructors,
         * so `i < 3.0` stays a comparison (§5.3 regression guard) */
        if (tok_punct(&c->l, '<') &&
            (zd_str_equal(name, "vec2") || zd_str_equal(name, "vec3") ||
             zd_str_equal(name, "vec4") || zd_str_equal(name, "mat2") ||
             zd_str_equal(name, "mat3") || zd_str_equal(name, "mat4") ||
             zd_str_equal(name, "mat2x2") || zd_str_equal(name, "mat2x3") ||
             zd_str_equal(name, "mat2x4") || zd_str_equal(name, "mat3x2") ||
             zd_str_equal(name, "mat3x3") || zd_str_equal(name, "mat3x4") ||
             zd_str_equal(name, "mat4x2") || zd_str_equal(name, "mat4x3") ||
             zd_str_equal(name, "mat4x4") || zd_str_equal(name, "array") ||
             zd_str_equal(name, "ptr"))) {
            int depth = 1;
            lex_next(&c->l);
            while (depth && c->l.t.kind) {
                if (tok_punct(&c->l, '<'))
                    depth++;
                if (tok_punct(&c->l, '>'))
                    depth--;
                if (depth)
                    lex_next(&c->l);
            }
            lex_next(&c->l);
        }
        /* call? */
        if (tok_punct(&c->l, '(')) {
            struct val args[4];
            int nargs = 0, k;
            uint8_t cmark = c->next_reg;
            lex_next(&c->l);
            if (!tok_punct(&c->l, ')')) {
                for (;;) {
                    if (nargs >= 4) {
                        seterr(c, -ZD_EOVERFLOW);
                        break;
                    }
                    args[nargs] = parse_expr(c);
                    /* pin the arg's reg; free its temporaries */
                    if (args[nargs].reg >= cmark &&
                        args[nargs].reg + 1 < ZWGSL_REGS)
                        c->next_reg = (uint8_t)(args[nargs].reg + 1);
                    else if (c->next_reg > cmark)
                        c->next_reg = cmark;
                    nargs++;
                    if (tok_punct(&c->l, ',')) {
                        lex_next(&c->l);
                        continue;
                    }
                    break;
                }
            }
            if (!tok_punct(&c->l, ')'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
            /* generic type args like vec4<f32>(...) come through as id
             * "vec4" followed by '<' — handled in parse_type_call below via
             * name match here (we accept "vec4" etc. directly). */
            {
                int dim = 0;
                if (name[0] == 'v' && name[1] == 'e' && name[2] == 'c' &&
                    !name[4]) {
                    dim = name[3] - '0';
                    if (dim < 1 || dim > 4 || nargs < 1) {
                        seterr(c, -ZD_EINVAL);
                        return r;
                    }
                    /* gather components */
                    {
                        uint8_t d = reg_alloc(c);
                        int slot = 0;
                        emit(c, ZWGSL_OP_NOP, d, 0, 0, 0x7e000000u); /* zero */
                        for (k = 0; k < nargs && slot < dim; ++k) {
                            int comps = type_comps(args[k].kind);
                            int m;
                            for (m = 0; m < comps && slot < dim; ++m) {
                                uint8_t sc = reg_alloc(c);
                                emit(c, ZWGSL_OP_SWIZ, sc, args[k].reg, 0,
                                     swiz_imm("xyzw" + m, 1));
                                emit(c, ZWGSL_OP_INS, d, d, sc,
                                     (uint32_t)slot);
                                slot++;
                                if (sc >= c->tbase && sc + 1 < ZWGSL_REGS)
                                    c->next_reg = sc; /* sc dies */
                            }
                        }
                        r.reg = d;
                        r.kind = (uint8_t)(dim - 1);
                        return r;
                    }
                }
                if (zd_str_equal(name, "dot")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_DOT, d, args[0].reg, args[1].reg, 0);
                    r.reg = d;
                    r.kind = 0;
                    return r;
                }
                if (zd_str_equal(name, "normalize")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_NORM, d, args[0].reg, 0, 0);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "length")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_LEN, d, args[0].reg, 0, 0);
                    r.reg = d;
                    r.kind = 0;
                    return r;
                }
                if (zd_str_equal(name, "abs")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_ABS, d, args[0].reg, 0, 0);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "sqrt")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_SQRT, d, args[0].reg, 0, 0);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "floor")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_FLOOR, d, args[0].reg, 0, 0);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "max")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_MAX, d, args[0].reg, args[1].reg, 0);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "min")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_MIN, d, args[0].reg, args[1].reg, 0);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "mix")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_MIX, d, args[0].reg, args[1].reg,
                         args[2].reg);
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "clamp")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_CLAMP, d, args[0].reg, args[1].reg,
                         args[2].reg); /* hi reg in imm */
                    r.reg = d;
                    r.kind = args[0].kind;
                    return r;
                }
                if (zd_str_equal(name, "step")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_STEP, d, args[0].reg, args[1].reg, 0);
                    r.reg = d;
                    r.kind = args[1].kind;
                    return r;
                }
                /* same math builtins as GLSL (§5.3) */
                {
                    static const struct {
                        const char *nm;
                        uint8_t op;
                        uint8_t nargs;
                    } M[] = {
                        { "radians", ZWGSL_OP_RADIANS, 1 },
                        { "degrees", ZWGSL_OP_DEGREES, 1 },
                        { "sin", ZWGSL_OP_SIN, 1 },
                        { "cos", ZWGSL_OP_COS, 1 },
                        { "tan", ZWGSL_OP_TAN, 1 },
                        { "asin", ZWGSL_OP_ASIN, 1 },
                        { "acos", ZWGSL_OP_ACOS, 1 },
                        { "atan", ZWGSL_OP_ATAN, 1 },
                        { "atan2", ZWGSL_OP_ATAN2, 2 },
                        { "pow", ZWGSL_OP_POW, 2 },
                        { "exp", ZWGSL_OP_EXP, 1 },
                        { "log", ZWGSL_OP_LOG, 1 },
                        { "exp2", ZWGSL_OP_EXP2, 1 },
                        { "log2", ZWGSL_OP_LOG2, 1 },
                        { "inverseSqrt", ZWGSL_OP_INVERSESQRT, 1 },
                        { "sign", ZWGSL_OP_SIGN, 1 },
                        { "ceil", ZWGSL_OP_CEIL, 1 },
                        { "fract", ZWGSL_OP_FRACT, 1 },
                        { "mod", ZWGSL_OP_MOD, 2 },
                        { "fmod", ZWGSL_OP_MOD, 2 },
                        { "smoothstep", ZWGSL_OP_SMOOTHSTEP, 3 },
                        { "distance", ZWGSL_OP_DISTANCE, 2 },
                        { "cross", ZWGSL_OP_CROSS, 2 },
                        { "reflect", ZWGSL_OP_REFLECT, 2 },
                        { "refract", ZWGSL_OP_REFRACT, 3 },
                    };
                    uint32_t mi;
                    for (mi = 0; mi < sizeof(M) / sizeof(M[0]); ++mi) {
                        if (zd_str_equal(name, M[mi].nm)) {
                            uint8_t d = reg_alloc(c);
                            if (M[mi].nargs == 1)
                                emit(c, M[mi].op, d, args[0].reg, 0, 0);
                            else if (M[mi].nargs == 2)
                                emit(c, M[mi].op, d, args[0].reg,
                                     args[1].reg, 0);
                            else
                                emit(c, M[mi].op, d, args[0].reg,
                                     args[1].reg, args[2].reg);
                            r.reg = d;
                            r.kind = (M[mi].op == ZWGSL_OP_ATAN2 ||
                                      M[mi].op == ZWGSL_OP_DISTANCE)
                                         ? 0
                                         : args[0].kind;
                            return r;
                        }
                    }
                }
                if (zd_str_equal(name, "textureSample")) {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_TEX, d, args[2].reg, 0, 0);
                    r.reg = d;
                    r.kind = 3;
                    return r;
                }
                /* array constructor array<T,N>(e0, ...) */
                if (zd_str_equal(name, "array") && nargs >= 1) {
                    uint8_t base = reg_alloc(c);
                    int ai;
                    for (ai = 1; ai < nargs; ++ai)
                        (void)reg_alloc(c);
                    if (base + nargs > c->arr_pin)
                        c->arr_pin = (uint8_t)(base + nargs);
                    for (ai = 0; ai < nargs; ++ai)
                        emit(c, ZWGSL_OP_MOV, (uint8_t)(base + ai),
                             args[ai].reg, 0, 0);
                    {
                        uint8_t h = reg_alloc(c);
                        float fv = (float)base;
                        uint32_t bits;
                        zd_memcpy(&bits, &fv, 4);
                        emit(c, ZWGSL_OP_NOP, h, 255, 0, bits);
                        r.reg = h;
                        r.kind = 0;
                        r.is_mat = 0;
                        r.is_arr = 1;
                        return r;
                    }
                }
                /* user function call: inline the body (§5.3) */
                {
                    int fi, found = -1;
                    for (fi = 0; fi < c->nfns; ++fi) {
                        uint32_t k = 0;
                        while (name[k] && c->fns[fi].name[k] == name[k])
                            k++;
                        if (!name[k] && !c->fns[fi].name[k]) {
                            found = fi;
                            break;
                        }
                    }
                    if (found >= 0) {
                        struct fnrec *fn = &c->fns[found];
                        struct lex save = c->l;
                        int save_nlocals = (int)c->nlocals;
                        uint8_t save_ret = c->fn_ret;
                        int save_njmp = c->nfnjmp;
                        uint8_t ret;
                        int pi;
                        if (c->fn_depth >= 4 || nargs > (int)fn->np) {
                            seterr(c, -ZD_EINVAL);
                            return r;
                        }
                        for (pi = 0; pi < (int)fn->np; ++pi) {
                            struct local *pl = add_local(c, fn->params[pi]);
                            if (pi < nargs)
                                emit(c, ZWGSL_OP_MOV, pl->reg,
                                     args[pi].reg, 0, 0);
                        }
                        ret = reg_alloc(c);
                        c->fn_depth++;
                        c->fn_ret = ret;
                        c->nfnjmp = 0;
                        /* sub-lex the recorded body */
                        c->l.s = save.s;
                        c->l.len = fn->body_end;
                        c->l.pos = fn->body_start;
                        lex_next(&c->l); /* '{' */
                        lex_next(&c->l);
                        parse_block(c);
                        {
                            int ji;
                            for (ji = 0; ji < c->nfnjmp; ++ji)
                                c->ir->ops[c->fn_endjmp[ji]].imm = c->ir->used;
                        }
                        c->fn_depth--;
                        c->fn_ret = save_ret;
                        c->nfnjmp = save_njmp;
                        c->l = save;
                        c->nlocals = (uint32_t)save_nlocals;
                        r.reg = ret;
                        r.kind = 0;
                        r.is_mat = 0;
                        return r;
                    }
                }
                /* vs return struct constructor: VSOut(pos, col, ...) */
                if (c->have_ret) {
                    struct zwgsl_uniform *u = &c->p->unis[c->ret_base];
                    uint32_t k = 0;
                    while (name[k] && u->name[k] == name[k])
                        k++;
                    if (!name[k] && !u->name[k] && nargs == (int)u->field_count) {
                        uint32_t fi;
                        for (fi = 0; fi < u->field_count; ++fi) {
                            struct val av = args[fi];
                            if (u->fields[fi].fattr == 1)
                                emit(c, ZWGSL_OP_STORE_POS, 0, av.reg, 0, 0);
                            else if (u->fields[fi].fattr == 2)
                                emit(c, ZWGSL_OP_STORE_VARY,
                                     (uint8_t)u->fields[fi].fidx, av.reg, 0,
                                     0);
                        }
                        r.reg = 255; /* stored in place */
                        r.kind = 255;
                        return r;
                    }
                }
                /* mat constructor mat4x4(...) etc — build columns */
                {
                    int md = type_is_mat(name);
                    if (md) {
                        uint8_t d = reg_alloc(c);
                        emit(c, ZWGSL_OP_NOP, d, 0, 0, 0x7e000000u);
                        r.reg = d;
                        r.is_mat = 1;
                        r.mat_dim = (uint8_t)md;
                        r.mat_off = 0;
                        r.kind = 3;
                        /* register columns: constructor of mat from args is
                         * not supported for arbitrary use; treat as identity
                         * unless args given as 4 vec4s -> INS columns is not
                         * representable in one reg; mat values only come from
                         * uniforms.  Error if used. */
                        seterr(c, -ZD_EINVAL);
                        return r;
                    }
                }
                seterr(c, -ZD_EINVAL); /* unknown function */
                return r;
            }
        }
        /* plain identifier */
        {
            struct local *loc = find_local(c, name);
            if (loc) {
                r.reg = loc->reg;
                r.kind = loc->kind;
                r.is_mat = loc->is_mat;
                r.mat_off = loc->mat_off;
                r.mat_dim = loc->is_mat ? 4 : 0;
                return r;
            }
            /* uniform name?  handled by caller through member access;
             * bare uniform scalar is legal too */
            {
                uint32_t i;
                for (i = 0; i < c->p->uni_count; ++i) {
                    struct zwgsl_uniform *u = &c->p->unis[i];
                    uint32_t k = 0;
                    while (name[k] && u->name[k] == name[k])
                        k++;
                    if (name[k] || u->name[k])
                        continue;
                    if (u->is_struct) {
                        /* struct value: mark via mat_off = base, kind=255 */
                        r.reg = 255;
                        r.kind = 255;
                        r.mat_off = u->offset;
                        return r;
                    }
                    {
                        uint8_t d = reg_alloc(c);
                        emit(c, ZWGSL_OP_LOAD_SCAL, d, 0, 0,
                             u->offset / 4);
                        r.reg = d;
                        r.kind = 0;
                        return r;
                    }
                }
            }
            if (c->tex_name[0] && zd_str_equal(name, c->tex_name)) {
                r.reg = 0;
                r.kind = 0;
                return r;
            }
            if (c->smp_name[0] && zd_str_equal(name, c->smp_name)) {
                r.reg = 0;
                r.kind = 0;
                return r;
            }
            seterr(c, -ZD_EINVAL); /* unknown identifier */
            return r;
        }
    }
    seterr(c, -ZD_EINVAL);
    return r;
}

static struct val parse_postfix(struct cstate *c) {
    struct val r = parse_primary(c);
    for (;;) {
        if (tok_punct(&c->l, '[')) {
            /* array / pointer indexing: LD_PTR(base-holder, idx) */
            uint8_t d = reg_alloc(c);
            lex_next(&c->l);
            {
                struct val iv = parse_expr(c);
                if (!tok_punct(&c->l, ']')) {
                    seterr(c, -ZD_EINVAL);
                    return r;
                }
                lex_next(&c->l);
                emit(c, ZWGSL_OP_LD_PTR, d, r.reg, iv.reg, 0);
            }
            r.reg = d;
            r.kind = 0;
            r.is_mat = 0;
            continue;
        }
        if (tok_punct(&c->l, '.')) {
            char sel[8];
            uint32_t n = 0;
            lex_next(&c->l);
            if (c->l.t.kind != 1) {
                seterr(c, -ZD_EINVAL);
                return r;
            }
            while (c->l.t.text[n] && n < 7) {
                sel[n] = c->l.t.text[n];
                n++;
            }
            sel[n] = 0;
            lex_next(&c->l);
            if (r.kind == 255) { /* struct: uniform member */
                uint32_t base = r.mat_off;
                uint32_t i;
                /* find the uniform to get field info */
                struct zwgsl_uniform *u = NULL;
                for (i = 0; i < c->p->uni_count; ++i)
                    if (c->p->unis[i].offset == base) {
                        u = &c->p->unis[i];
                        break;
                    }
                if (!u) {
                    seterr(c, -ZD_EINVAL);
                    return r;
                }
                for (i = 0; i < u->field_count; ++i) {
                    uint32_t k = 0;
                    while (sel[k] && u->fields[i].name[k] == sel[k])
                        k++;
                    if (sel[k] || u->fields[i].name[k])
                        continue;
                    if (u->fields[i].kind >= 4) { /* matrix */
                        r.reg = 255;
                        r.kind = 3;
                        r.is_mat = 1;
                        r.mat_dim = (uint8_t)(u->fields[i].kind == 6 ? 2 :
                                              u->fields[i].kind == 5 ? 3 : 4);
                        r.mat_off = (base + u->fields[i].offset) / 4;
                        break;
                    }
                    {
                        uint8_t d = reg_alloc(c);
                        if (u->fields[i].kind == 0)
                            emit(c, ZWGSL_OP_LOAD_SCAL, d, 0, 0,
                                 (base + u->fields[i].offset) / 4);
                        else
                            emit(c, ZWGSL_OP_LOAD_UNIF, d, 0, 0,
                                 (base + u->fields[i].offset) / 4);
                        r.reg = d;
                        r.kind = u->fields[i].kind;
                        r.is_mat = 0;
                        break;
                    }
                }
                if (!c->err && r.reg == 255 && r.kind == 3 && r.is_mat)
                    continue; /* matrix member resolved */
                if (!c->err && r.reg != 255)
                    continue; /* scalar/vector member resolved */
                seterr(c, -ZD_EINVAL);
                return r;
            }
            if (r.is_mat) {
                seterr(c, -ZD_EINVAL);
                return r;
            }
            /* vector swizzle */
            r = swizzle(c, r, sel, (int)n);
            continue;
        }
        if (tok_punct(&c->l, '[')) {
            /* matrix column access: m[i] — only valid on uniform mats */
            lex_next(&c->l);
            {
                struct val idx = parse_expr(c);
                if (!tok_punct(&c->l, ']'))
                    seterr(c, -ZD_EINVAL);
                lex_next(&c->l);
                if (!r.is_mat || idx.kind != 0) {
                    seterr(c, -ZD_EINVAL);
                    return r;
                }
                {
                    uint8_t d = reg_alloc(c);
                    emit(c, ZWGSL_OP_LOAD_UNIF, d, 0, 0, r.mat_off);
                    r.reg = d;
                    r.is_mat = 0;
                    r.kind = 3;
                }
                continue;
            }
        }
        break;
    }
    return r;
}

static struct val parse_unary(struct cstate *c) {
    if (tok_punct(&c->l, '&')) {
        /* address-of: scalar -> its register number; array -> its base
         * holder value (pointer = float holding a register number) */
        struct val v;
        uint8_t d;
        lex_next(&c->l);
        if (c->l.t.kind != 1) {
            seterr(c, -ZD_EINVAL);
            return v;
        }
        {
            char nm[32];
            uint32_t i = 0;
            struct local *loc;
            while (c->l.t.text[i] && i < 31) {
                nm[i] = c->l.t.text[i];
                i++;
            }
            nm[i] = 0;
            lex_next(&c->l);
            loc = find_local(c, nm);
            if (!loc) {
                seterr(c, -ZD_EINVAL);
                return v;
            }
            if (loc->is_arr) {
                v.reg = loc->reg;
                v.kind = 0;
                v.is_mat = 0;
                v.is_arr = 1;
                return v;
            }
            d = reg_alloc(c);
            {
                float fv = (float)loc->reg;
                uint32_t bits;
                zd_memcpy(&bits, &fv, 4);
                emit(c, ZWGSL_OP_NOP, d, 255, 0, bits);
            }
            v.reg = d;
            v.kind = 0;
            v.is_mat = 0;
            v.is_arr = 0;
            return v;
        }
    }
    if (tok_punct(&c->l, '*')) {
        /* pointer deref read: *p == p[0] */
        struct val v;
        uint8_t d;
        lex_next(&c->l);
        v = parse_unary(c);
        d = reg_alloc(c);
        emit(c, ZWGSL_OP_LD_PTR, d, v.reg, 255, 0);
        v.reg = d;
        v.kind = 0;
        v.is_mat = 0;
        return v;
    }
    if (tok_punct(&c->l, '-')) {
        struct val v;
        uint8_t d;
        lex_next(&c->l);
        v = parse_unary(c);
        d = dst_reuse(c, v.reg, 255);
        emit(c, ZWGSL_OP_NEG, d, v.reg, 0, 0);
        v.reg = d;
        return v;
    }
    return parse_postfix(c);
}

static struct val parse_mul(struct cstate *c) {
    struct val a = parse_unary(c);
    for (;;) {
        char op;
        if (tok_punct(&c->l, '*'))
            op = '*';
        else if (tok_punct(&c->l, '/'))
            op = '/';
        else
            break;
        lex_next(&c->l);
        {
            struct val b = parse_unary(c);
            uint8_t d = dst_reuse(c, a.reg, b.reg);
            if (a.is_mat && !b.is_mat) {
                emit(c, ZWGSL_OP_NOP, d, b.reg, 0, 0x7f000000u | a.mat_off);
                /* NOP marker 255: mat-vec mul, imm = mat col0 offset */
                a.reg = d;
                a.is_mat = 0;
                a.kind = 3;
            } else if (b.is_mat && !a.is_mat) {
                emit(c, ZWGSL_OP_NOP, d, a.reg, 0, 0x7f000000u | b.mat_off);
                a.reg = d;
                a.is_mat = 0;
                a.kind = 3;
            } else {
                emit(c, op == '*' ? ZWGSL_OP_MUL : ZWGSL_OP_DIV, d, a.reg,
                     b.reg, 0);
                a.reg = d;
                a.is_mat = 0;
            }
        }
    }
    return a;
}

static struct val parse_add(struct cstate *c) {
    struct val a = parse_mul(c);
    for (;;) {
        uint8_t op;
        if (tok_punct(&c->l, '+'))
            op = ZWGSL_OP_ADD;
        else if (tok_punct(&c->l, '-'))
            op = ZWGSL_OP_SUB;
        else
            break;
        lex_next(&c->l);
        {
            struct val b = parse_mul(c);
            uint8_t d = dst_reuse(c, a.reg, b.reg);
            emit(c, op, d, a.reg, b.reg, 0);
            a.reg = d;
            a.is_mat = 0;
        }
    }
    return a;
}

static struct val parse_cmp(struct cstate *c) {
    struct val a = parse_add(c);
    for (;;) {
        char p = c->l.t.punct;
        uint8_t eq = 0, less = 0, inv = 0;
        if (c->l.t.kind != 3 || (p != '<' && p != '>' && p != '='))
            break;
        lex_next(&c->l);
        if (p == '<') {
            less = 1;
            if (tok_punct(&c->l, '=')) {
                lex_next(&c->l);
                eq = 1;
            }
        } else if (p == '>') {
            less = 1;
            inv = 1;
            if (tok_punct(&c->l, '=')) {
                lex_next(&c->l);
                eq = 1;
            }
        } else { /* '=' */
            if (!tok_punct(&c->l, '=')) {
                seterr(c, -ZD_EINVAL);
                break;
            }
            lex_next(&c->l);
            eq = 1;
        }
        {
            struct val b = parse_add(c);
            uint8_t d = dst_reuse(c, a.reg, b.reg);
            uint32_t imm = (uint32_t)(eq | (less << 1) | (inv << 2));
            emit(c, ZWGSL_OP_CMP, d, inv ? b.reg : a.reg, inv ? a.reg : b.reg,
                 imm);
            a.reg = d;
            a.kind = 0;
            a.is_mat = 0;
            a.is_arr = 0;
        }
    }
    return a;
}

static struct val parse_expr(struct cstate *c) {
    return parse_cmp(c);
}

/* ============================== statements ============================== */

static void parse_type_name(struct cstate *c, int *kind, int *mat) {
    /* type or type<param> or type<param, param> */
    char t[32];
    uint32_t i;
    if (c->l.t.kind != 1) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    for (i = 0; i < 32; ++i)
        t[i] = c->l.t.text[i];
    lex_next(&c->l);
    if (tok_punct(&c->l, '<')) {
        int depth = 1;
        lex_next(&c->l);
        while (depth && c->l.t.kind) {
            if (tok_punct(&c->l, '<'))
                depth++;
            if (tok_punct(&c->l, '>'))
                depth--;
            if (depth)
                lex_next(&c->l);
        }
        lex_next(&c->l); /* '>' */
    }
    *kind = type_kind(t);
    *mat = type_is_mat(t);
    if (*kind < 0 && !*mat) {
        /* struct name used as local type — not supported */
        seterr(c, -ZD_EINVAL);
    }
}

static struct local *add_local(struct cstate *c, const char *name) {
    struct local *l;
    uint32_t i = 0;
    if (c->nlocals >= 64) {
        seterr(c, -ZD_EOVERFLOW);
        return &c->locals[0];
    }
    l = &c->locals[c->nlocals++];
    while (name[i] && i < 31) {
        l->name[i] = name[i];
        i++;
    }
    l->name[i] = 0;
    l->reg = reg_alloc(c);
    l->kind = 0;
    l->is_mat = 0;
    l->mat_off = 0;
    return l;
}

static void parse_stmt(struct cstate *c) {
    if (c->err)
        return;
    if (tok_kw(&c->l, "return")) {
        lex_next(&c->l);
        if (c->fn_depth > 0) {
            /* user-fn return: result -> fn_ret, jump to fn end */
            if (!tok_punct(&c->l, ';')) {
                struct val v = parse_expr(c);
                if (v.reg != c->fn_ret)
                    emit(c, ZWGSL_OP_MOV, c->fn_ret, v.reg, 0, 0);
            }
            if (!tok_punct(&c->l, ';'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
            if (c->nfnjmp < 16)
                c->fn_endjmp[c->nfnjmp++] = emit(c, ZWGSL_OP_JMP, 0, 0, 0, 0);
            else
                seterr(c, -ZD_EOVERFLOW);
            return;
        }
        if (!tok_punct(&c->l, ';')) {
            struct val v = parse_expr(c);
            if (v.reg != 255 || v.kind != 255) {
                if (c->stage == 0)
                    emit(c, ZWGSL_OP_STORE_POS, 0, v.reg, 0, 0);
                else
                    emit(c, ZWGSL_OP_STORE_FRAG, 0, v.reg, 0, 0);
            }
        }
        if (!tok_punct(&c->l, ';'))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        emit(c, ZWGSL_OP_RET, 0, 0, 0, 0);
        return;
    }
    if (tok_kw(&c->l, "discard")) {
        lex_next(&c->l);
        emit(c, ZWGSL_OP_RET, 0, 0, 0, 1); /* imm 1 = discard */
        if (!tok_punct(&c->l, ';'))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        return;
    }
    if (tok_kw(&c->l, "if")) {
        uint32_t jz;
        lex_next(&c->l);
        if (!tok_punct(&c->l, '('))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        {
            struct val v = parse_expr(c);
            jz = emit(c, ZWGSL_OP_JZ, 0, v.reg, 0, 0);
        }
        if (!tok_punct(&c->l, ')'))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        if (tok_punct(&c->l, '{')) {
            lex_next(&c->l);
            parse_block(c);
        } else
            parse_stmt(c);
        if (tok_kw(&c->l, "else")) {
            uint32_t jmp;
            lex_next(&c->l);
            jmp = emit(c, ZWGSL_OP_JMP, 0, 0, 0, 0);
            c->ir->ops[jz].imm = c->ir->used;
            if (tok_punct(&c->l, '{')) {
                lex_next(&c->l);
                parse_block(c);
            } else
                parse_stmt(c);
            c->ir->ops[jmp].imm = c->ir->used;
        } else {
            c->ir->ops[jz].imm = c->ir->used;
        }
        return;
    }
    if (tok_kw(&c->l, "while")) {
        uint32_t top, jz;
        lex_next(&c->l);
        top = c->ir->used;
        if (!tok_punct(&c->l, '(')) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        lex_next(&c->l);
        {
            struct val v = parse_expr(c);
            jz = emit(c, ZWGSL_OP_JZ, 0, v.reg, 0, 0);
        }
        if (!tok_punct(&c->l, ')'))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        if (tok_punct(&c->l, '{')) {
            lex_next(&c->l);
            parse_block(c);
        } else
            parse_stmt(c);
        emit(c, ZWGSL_OP_JMP, 0, 0, 0, top);
        c->ir->ops[jz].imm = c->ir->used;
        return;
    }
    if (tok_kw(&c->l, "for")) {
        struct lex save;
        uint32_t top, jz = 0xffffffffu;
        lex_next(&c->l);
        if (!tok_punct(&c->l, '(')) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        lex_next(&c->l);
        if (!tok_punct(&c->l, ';'))
            parse_stmt(c); /* init (consumes ';') */
        else
            lex_next(&c->l);
        top = c->ir->used;
        if (!tok_punct(&c->l, ';')) {
            struct val v = parse_expr(c);
            jz = emit(c, ZWGSL_OP_JZ, 0, v.reg, 0, 0);
            if (!tok_punct(&c->l, ';'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
        } else
            lex_next(&c->l);
        /* save update clause, skip to matching ')' */
        save = c->l;
        {
            int depth = 1;
            while (depth && c->l.t.kind) {
                if (tok_punct(&c->l, '('))
                    depth++;
                if (tok_punct(&c->l, ')'))
                    depth--;
                if (depth)
                    lex_next(&c->l);
            }
            lex_next(&c->l); /* ')' */
        }
        {
        struct lex after_body;
        if (tok_punct(&c->l, '{')) {
            lex_next(&c->l);
            parse_block(c);
        } else
            parse_stmt(c);
        after_body = c->l;
        /* update clause: `name = expr` */
        c->l = save;
        if (c->l.t.kind == 1) {
            char name[32];
            uint32_t i = 0;
            struct local *loc;
            while (c->l.t.text[i] && i < 31) {
                name[i] = c->l.t.text[i];
                i++;
            }
            name[i] = 0;
            lex_next(&c->l);
            loc = find_local(c, name);
            if (tok_punct(&c->l, '=')) {
                lex_next(&c->l);
                {
                    struct val v = parse_expr(c);
                    if (loc && v.reg != loc->reg)
                        emit(c, ZWGSL_OP_MOV, loc->reg, v.reg, 0, 0);
                    if (loc)
                        loc->kind = v.kind;
                }
            }
        }
        if (tok_punct(&c->l, ')'))
            lex_next(&c->l);
        c->l = after_body; /* body is compiled — snap past it */
        }
        emit(c, ZWGSL_OP_JMP, 0, 0, 0, top);
        if (jz != 0xffffffffu)
            c->ir->ops[jz].imm = c->ir->used;
        return;
    }
    if (tok_kw(&c->l, "let") || tok_kw(&c->l, "var")) {
        int is_var = tok_kw(&c->l, "var");
        char name[32];
        uint32_t i = 0;
        lex_next(&c->l);
        if (c->l.t.kind != 1) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        while (c->l.t.text[i] && i < 31) {
            name[i] = c->l.t.text[i];
            i++;
        }
        name[i] = 0;
        lex_next(&c->l);
        if (is_var && tok_punct(&c->l, ':')) {
            int kind = 0, mat = 0;
            lex_next(&c->l);
            parse_type_name(c, &kind, &mat);
            (void)kind;
            (void)mat;
        }
        {
            struct local *loc = add_local(c, name); /* pin reg first */
            struct val v;
            if (!tok_punct(&c->l, '=')) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
            v = parse_expr(c);
            if (v.reg != loc->reg)
                emit(c, ZWGSL_OP_MOV, loc->reg, v.reg, 0, 0);
            loc->kind = v.kind;
            loc->is_mat = v.is_mat;
            loc->is_arr = v.is_arr;
            loc->mat_off = v.mat_off;
        }
        if (!tok_punct(&c->l, ';'))
            seterr(c, -ZD_EINVAL);
        lex_next(&c->l);
        return;
    }
    if (tok_punct(&c->l, '{')) {
        lex_next(&c->l);
        parse_block(c);
        return;
    }
    if (tok_punct(&c->l, ';')) {
        lex_next(&c->l);
        return;
    }
    /* pointer store: *p = expr */
    if (tok_punct(&c->l, '*')) {
        lex_next(&c->l);
        if (c->l.t.kind != 1) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        {
            char pname[32];
            uint32_t i = 0;
            struct local *loc;
            while (c->l.t.text[i] && i < 31) {
                pname[i] = c->l.t.text[i];
                i++;
            }
            pname[i] = 0;
            lex_next(&c->l);
            loc = find_local(c, pname);
            if (!loc || !tok_punct(&c->l, '=')) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
            {
                struct val v = parse_expr(c);
                emit(c, ZWGSL_OP_ST_PTR, 0, loc->reg, v.reg, 255);
            }
            if (!tok_punct(&c->l, ';'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
            return;
        }
    }
    /* assignment or expression stmt */
    {
        char name[32];
        struct local *loc;
        uint32_t i = 0;
        struct lex lsave = c->l;
        if (c->l.t.kind != 1) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        while (c->l.t.text[i] && i < 31) {
            name[i] = c->l.t.text[i];
            i++;
        }
        name[i] = 0;
        lex_next(&c->l);
        if (tok_punct(&c->l, '(')) {
            /* call statement: f(args); — parse as expression */
            c->l = lsave;
            (void)parse_expr(c);
            if (!tok_punct(&c->l, ';'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
            return;
        }
        (void)lsave;
        loc = find_local(c, name);
        if (loc && tok_punct(&c->l, '[')) {
            /* array element store: a[i] = expr */
            lex_next(&c->l);
            {
                struct val iv = parse_expr(c);
                if (!tok_punct(&c->l, ']')) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
                if (!tok_punct(&c->l, '=')) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
                {
                    struct val v = parse_expr(c);
                    emit(c, ZWGSL_OP_ST_PTR, 0, loc->reg, v.reg, iv.reg);
                }
                if (!tok_punct(&c->l, ';'))
                    seterr(c, -ZD_EINVAL);
                lex_next(&c->l);
                return;
            }
        }
        if (tok_punct(&c->l, '.')) {
            char sel[8];
            uint32_t n = 0;
            lex_next(&c->l);
            while (c->l.t.text[n] && n < 7) {
                sel[n] = c->l.t.text[n];
                n++;
            }
            sel[n] = 0;
            lex_next(&c->l);
            if (!tok_punct(&c->l, '=') || !loc) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
            {
                struct val v = parse_expr(c);
                char ssel[8];
                uint32_t n2 = 0;
                uint32_t off = 0;
                uint32_t sn = 0;
                /* the RHS selector comes from the source side: re-read it
                 * was folded into `sel`? no — the RHS carries its own
                 * selector; parse_expr left it in v.  The statement form is
                 * v.dst = expr; expr may end in a swizzle already applied.
                 * For v.xz = a.wy the selector after '=' was consumed by
                 * parse_expr as a SWIZ on a.  So per dest lane, re-swiz v
                 * for the lane. */
                while (sel[n2] && n2 < 7) {
                    /* RHS is packed lane n2; dest lane = sel[n2] */
                    static const char LANE[] = "xyzw";
                    ssel[0] = LANE[n2 & 3];
                    ssel[1] = 0;
                    {
                        uint8_t sc = reg_alloc(c);
                        emit(c, ZWGSL_OP_SWIZ, sc, v.reg, 0, swiz_imm(ssel, 1));
                        emit(c, ZWGSL_OP_INS, loc->reg, loc->reg, sc,
                             (uint32_t)(sel[n2] == 'y' || sel[n2] == 'g' ? 1 :
                                        sel[n2] == 'z' || sel[n2] == 'b' ? 2 :
                                        sel[n2] == 'w' || sel[n2] == 'a' ? 3 :
                                        0));
                    }
                    ++n2;
                }
                (void)off;
                (void)sn;
            }
            if (!tok_punct(&c->l, ';'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
            return;
        }
        if (tok_punct(&c->l, '=')) {
            lex_next(&c->l);
            if (!loc) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            {
                struct val v = parse_expr(c);
                if (v.reg != loc->reg)
                    emit(c, ZWGSL_OP_MOV, loc->reg, v.reg, 0, 0);
                loc->kind = v.kind;
            }
            if (!tok_punct(&c->l, ';'))
                seterr(c, -ZD_EINVAL);
            lex_next(&c->l);
            return;
        }
        seterr(c, -ZD_EINVAL);
    }
}

static void parse_block(struct cstate *c) {
    while (!c->err && !tok_punct(&c->l, '}') && c->l.t.kind) {
        uint8_t mark = c->next_reg;
        c->tbase = mark;
        parse_stmt(c);
        /* free temporaries; a local born in this statement pins its reg */
        if (c->nlocals && c->locals[c->nlocals - 1].reg >= mark)
            c->next_reg = c->locals[c->nlocals - 1].reg + 1;
        else
            c->next_reg = mark;
        if (c->next_reg < c->arr_pin)
            c->next_reg = c->arr_pin;
    }
    if (!tok_punct(&c->l, '}'))
        seterr(c, -ZD_EINVAL);
    lex_next(&c->l);
}

/* ============================== declarations ============================== */

static void parse_struct(struct cstate *c, struct zwgsl_uniform *u) {
    /* 'struct' NAME '{' ... '}'  — cursor after 'struct' */
    char name[24];
    uint32_t i = 0;
    if (c->l.t.kind != 1) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    while (c->l.t.text[i] && i < 23) {
        name[i] = c->l.t.text[i];
        i++;
    }
    name[i] = 0;
    lex_next(&c->l);
    zd_memcpy(u->name, name, sizeof(u->name));
    u->is_struct = 1;
    u->field_count = 0;
    u->offset = 0;
    if (!tok_punct(&c->l, '{')) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    while (!c->err && !tok_punct(&c->l, '}') && c->l.t.kind) {
        char fname[24];
        int kind = 0, mat = 0;
        uint32_t off;
        uint8_t fattr = 0, fidx = 0;
        while (tok_punct(&c->l, '@')) { /* field attributes */
            lex_next(&c->l);
            if (tok_at_kw(&c->l, "builtin")) {
                lex_next(&c->l);
                fattr = 1;
                if (tok_punct(&c->l, '(')) {
                    lex_next(&c->l);
                    if (c->l.t.kind == 1)
                        lex_next(&c->l);
                    if (!tok_punct(&c->l, ')')) {
                        seterr(c, -ZD_EINVAL);
                        return;
                    }
                    lex_next(&c->l);
                }
            } else if (tok_at_kw(&c->l, "location")) {
                lex_next(&c->l);
                fattr = 2;
                if (tok_punct(&c->l, '(')) {
                    lex_next(&c->l);
                    fidx = (uint8_t)parse_u32(c);
                    if (!tok_punct(&c->l, ')')) {
                        seterr(c, -ZD_EINVAL);
                        return;
                    }
                    lex_next(&c->l);
                }
            } else {
                seterr(c, -ZD_EINVAL);
                return;
            }
        }
        i = 0;
        if (c->l.t.kind != 1) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        while (c->l.t.text[i] && i < 23) {
            fname[i] = c->l.t.text[i];
            i++;
        }
        fname[i] = 0;
        lex_next(&c->l);
        if (!tok_punct(&c->l, ':')) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        lex_next(&c->l);
        parse_type_name(c, &kind, &mat);
        if (c->err)
            return;
        if (u->field_count >= ZWGSL_MAX_FIELDS) {
            seterr(c, -ZD_EOVERFLOW);
            return;
        }
        {
            struct zwgsl_field *f = &u->fields[u->field_count++];
            uint32_t align = std140_align(kind, mat);
            uint32_t size = std140_size(kind, mat);
            off = (u->offset + align - 1) & ~(align - 1);
            zd_memcpy(f->name, fname, sizeof(f->name));
            f->offset = off;
            f->size = size;
            f->kind = mat ? (uint8_t)(mat == 4 ? 4 : mat == 3 ? 5 : 6)
                          : (uint8_t)kind;
            f->fattr = fattr;
            f->fidx = fidx;
            u->offset = off + size;
        }
        if (tok_punct(&c->l, ','))
            lex_next(&c->l);
    }
    if (!tok_punct(&c->l, '}'))
        seterr(c, -ZD_EINVAL);
    lex_next(&c->l);
    if (!tok_punct(&c->l, ';'))
        seterr(c, -ZD_EINVAL);
    lex_next(&c->l);
    /* round the struct up to 16 */
    u->offset = (u->offset + 15u) & ~15u;
    u->size = u->offset;
}

static uint32_t parse_u32(struct cstate *c) {
    uint32_t v = 0;
    if (c->l.t.kind != 2) {
        seterr(c, -ZD_EINVAL);
        return 0;
    }
    v = (uint32_t)c->l.t.num;
    lex_next(&c->l);
    return v;
}

static void parse_entry(struct cstate *c) {
    /* cursor after '@' : vertex | fragment ... */
    int is_vs = 0, is_fs = 0;
    (void)is_fs;
    if (tok_at_kw(&c->l, "vertex"))
        is_vs = 1;
    else if (tok_at_kw(&c->l, "fragment"))
        is_fs = 1;
    else {
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    if (!tok_kw(&c->l, "fn")) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    if (c->l.t.kind != 1) { /* entry name */
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    c->stage = is_vs ? 0 : 1;
    c->nlocals = 0;
    c->next_reg = 1;
    if (is_vs) {
        c->p->vs_start = c->ir->used;
    } else {
        c->p->fs_start = c->ir->used;
    }
    if (!tok_punct(&c->l, '(')) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    /* parameters: @location(N) name : type */
    if (is_vs)
        c->p->attr_count = 0;
    else
        c->p->vary_count = 0;
    c->have_ret = 0;
    if (!tok_punct(&c->l, ')')) {
        for (;;) {
            uint32_t locn = 0;
            int kind = 0, mat = 0;
            char pname[32];
            uint32_t i = 0;
            if (tok_punct(&c->l, '@')) {
                lex_next(&c->l);
                if (!tok_at_kw(&c->l, "location")) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
                if (!tok_punct(&c->l, '(')) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
                locn = parse_u32(c);
                if (!tok_punct(&c->l, ')')) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
            }
            if (c->l.t.kind != 1) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            while (c->l.t.text[i] && i < 31) {
                pname[i] = c->l.t.text[i];
                i++;
            }
            pname[i] = 0;
            lex_next(&c->l);
            if (!tok_punct(&c->l, ':')) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
            parse_type_name(c, &kind, &mat);
            if (c->err)
                return;
            if (is_vs) {
                uint8_t d = reg_alloc(c);
                struct local *loc;
                if (locn >= ZWGSL_MAX_ATTRS) {
                    seterr(c, -ZD_EOVERFLOW);
                    return;
                }
                emit(c, ZWGSL_OP_LOAD_ATTR, d, 0, 0, locn);
                loc = add_local(c, pname);
                loc->reg = d;
                loc->kind = (uint8_t)kind;
                if (locn + 1 > c->p->attr_count)
                    c->p->attr_count = (uint8_t)(locn + 1);
                c->p->attr_size[locn] = (uint8_t)(kind + 1);
                zd_memcpy(c->p->attr_names[locn], pname,
                          sizeof(c->p->attr_names[locn]));
            } else {
                uint8_t d = reg_alloc(c);
                struct local *loc;
                if (locn >= ZWGSL_MAX_VARYS) {
                    seterr(c, -ZD_EOVERFLOW);
                    return;
                }
                emit(c, ZWGSL_OP_LOAD_VARY, d, 0, 0, locn);
                loc = add_local(c, pname);
                loc->reg = d;
                loc->kind = (uint8_t)kind;
                if (locn + 1 > c->p->vary_count)
                    c->p->vary_count = (uint8_t)(locn + 1);
                c->p->vary_size[locn] = (uint8_t)(kind + 1);
                zd_memcpy(c->p->vary_names[locn], pname,
                          sizeof(c->p->vary_names[locn]));
            }
            if (tok_punct(&c->l, ',')) {
                lex_next(&c->l);
                continue;
            }
            break;
        }
    }
    if (!tok_punct(&c->l, ')')) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    /* return type: -> @builtin(position) vec4<f32>  (we accept -> type or
     * -> @builtin(..) type) */
    if (tok_punct(&c->l, '-') && c->l.t.kind == 3) {
        lex_next(&c->l);
        if (!tok_punct(&c->l, '>')) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        lex_next(&c->l);
        if (tok_punct(&c->l, '@')) {
            lex_next(&c->l);
            if (c->l.t.kind != 1) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l); /* builtin / location */
            if (tok_punct(&c->l, '(')) {
                lex_next(&c->l);
                if (c->l.t.kind != 1 && c->l.t.kind != 2) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
                if (!tok_punct(&c->l, ')')) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
            }
        }
        if (c->l.t.kind == 1) {
            char tname[32];
            uint32_t k = 0, i;
            while (c->l.t.text[k] && k < 31) {
                tname[k] = c->l.t.text[k];
                k++;
            }
            tname[k] = 0;
            if (type_kind(tname) >= 0 || type_is_mat(tname)) {
                lex_next(&c->l);
                if (tok_punct(&c->l, '<')) {
                    int depth = 1;
                    lex_next(&c->l);
                    while (depth && c->l.t.kind) {
                        if (tok_punct(&c->l, '<'))
                            depth++;
                        if (tok_punct(&c->l, '>'))
                            depth--;
                        if (depth)
                            lex_next(&c->l);
                    }
                    lex_next(&c->l);
                }
            } else {
                /* struct return type */
                for (i = 0; i < c->p->uni_count; ++i) {
                    uint32_t m = 0;
                    struct zwgsl_uniform *u = &c->p->unis[i];
                    while (tname[m] && u->name[m] == tname[m])
                        m++;
                    if (!tname[m] && !u->name[m] && u->is_struct) {
                        c->have_ret = 1;
                        c->ret_base = i;
                        break;
                    }
                }
                if (!c->have_ret) {
                    seterr(c, -ZD_EINVAL);
                    return;
                }
                lex_next(&c->l);
            }
        } else {
            seterr(c, -ZD_EINVAL);
            return;
        }
    }
    if (!tok_punct(&c->l, '{')) {
        seterr(c, -ZD_EINVAL);
        return;
    }
    lex_next(&c->l);
    parse_block(c);
    emit(c, ZWGSL_OP_RET, 0, 0, 0, 0);
    if (is_vs)
        c->p->vs_len = c->ir->used - c->p->vs_start;
    else
        c->p->fs_len = c->ir->used - c->p->fs_start;
}

static void parse_var_decl(struct cstate *c) {
    /* cursor at 'var' or after attributes: var<uniform> NAME : TYPE; */
    uint32_t binding = 0;
    (void)binding;
    if (tok_kw(&c->l, "var")) {
        lex_next(&c->l);
        if (tok_punct(&c->l, '<')) {
            lex_next(&c->l);
            if (c->l.t.kind != 1) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            /* uniform / private / ... */
            lex_next(&c->l);
            if (!tok_punct(&c->l, '>')) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
        }
        if (c->l.t.kind != 1) {
            seterr(c, -ZD_EINVAL);
            return;
        }
        {
            char name[24];
            uint32_t i = 0;
            while (c->l.t.text[i] && i < 23) {
                name[i] = c->l.t.text[i];
                i++;
            }
            name[i] = 0;
            lex_next(&c->l);
            if (!tok_punct(&c->l, ':')) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
            if (c->l.t.kind != 1) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            /* type: Uniforms struct name | texture_2d<f32> | sampler |
             * f32/vecN for plain uniforms */
            if (zd_str_equal(c->l.t.text, "texture_2d") ||
                zd_str_equal(c->l.t.text, "sampler")) {
                int is_tex = zd_str_equal(c->l.t.text, "texture_2d");
                uint32_t z = 0;
                char *dst = is_tex ? c->tex_name : c->smp_name;
                while (name[z] && z < 23) {
                    dst[z] = name[z];
                    z++;
                }
                dst[z] = 0;
                lex_next(&c->l);
                if (tok_punct(&c->l, '<')) {
                    int depth = 1;
                    lex_next(&c->l);
                    while (depth && c->l.t.kind) {
                        if (tok_punct(&c->l, '<'))
                            depth++;
                        if (tok_punct(&c->l, '>'))
                            depth--;
                        if (depth)
                            lex_next(&c->l);
                    }
                    lex_next(&c->l);
                }
            } else {
                char tname[32];
                uint32_t k = 0;
                while (c->l.t.text[k] && k < 31) {
                    tname[k] = c->l.t.text[k];
                    k++;
                }
                tname[k] = 0;
                lex_next(&c->l);
                if (tok_punct(&c->l, '<')) {
                    /* generic — skip */
                    int depth = 1;
                    lex_next(&c->l);
                    while (depth && c->l.t.kind) {
                        if (tok_punct(&c->l, '<'))
                            depth++;
                        if (tok_punct(&c->l, '>'))
                            depth--;
                        if (depth)
                            lex_next(&c->l);
                    }
                    lex_next(&c->l);
                }
                /* struct uniform: find parsed struct with this name */
                {
                    uint32_t i;
                    int found = 0;
                    for (i = 0; i < c->p->uni_count; ++i) {
                        uint32_t m = 0;
                        struct zwgsl_uniform *u = &c->p->unis[i];
                        while (tname[m] && u->name[m] == tname[m])
                            m++;
                        if (!tname[m] && !u->name[m] && u->is_struct &&
                            u->field_count) {
                            /* instance name replaces the struct name */
                            uint32_t j = 0;
                            while (name[j] && j < 23) {
                                u->name[j] = name[j];
                                j++;
                            }
                            u->name[j] = 0;
                            u->is_uni_block = 1;
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        /* plain scalar/vec uniform */
                        struct zwgsl_uniform *u;
                        int kind = type_kind(tname);
                        int mat = type_is_mat(tname);
                        if (c->p->uni_count >= ZWGSL_MAX_UNIFORMS) {
                            seterr(c, -ZD_EOVERFLOW);
                            return;
                        }
                        u = &c->p->unis[c->p->uni_count++];
                        zd_memcpy(u->name, name, sizeof(u->name));
                        u->is_struct = 0;
                        u->is_uni_block = 1;
                        u->field_count = 0;
                        {
                            uint32_t align = std140_align(kind, mat);
                            uint32_t size = std140_size(kind, mat);
                            u->offset = (c->uni_cursor + align - 1) & ~(align - 1);
                            u->size = size;
                            u->kind = mat ? (uint8_t)(mat == 4 ? 4 : mat == 3 ? 5 : 6)
                                          : (uint8_t)kind;
                            c->uni_cursor = u->offset + size;
                        }
                    }
                }
            }
            if (!tok_punct(&c->l, ';')) {
                seterr(c, -ZD_EINVAL);
                return;
            }
            lex_next(&c->l);
        }
    }
}

/* ============================== public API ============================== */

void zwgsl_ir_reset(struct zwgsl_ir *ir) {
    if (!ir)
        return;
    zd_memset(ir, 0, sizeof(*ir));
}

uint32_t zwgsl_layout(struct zwgsl_uniform *u) {
    if (!u)
        return 0;
    return (u->offset + 15u) & ~15u;
}

int zwgsl_compile(struct zwgsl_ir *ir, struct zwgsl_prog *prog,
                  const char *src, uint32_t len) {
    struct cstate c;
    if (!ir || !prog || (!src && len))
        return -ZD_EINVAL;
    zd_memset(prog, 0, sizeof(*prog));
    zd_memset(&c, 0, sizeof(c));
    c.ir = ir;
    c.p = prog;
    c.l.s = src;
    c.l.len = len;
    lex_next(&c.l);
    while (!c.err && c.l.t.kind) {
        if (tok_kw(&c.l, "struct")) {
            if (prog->uni_count >= ZWGSL_MAX_UNIFORMS) {
                seterr(&c, -ZD_EOVERFLOW);
                break;
            }
            lex_next(&c.l);
            parse_struct(&c, &prog->unis[prog->uni_count]);
            if (!c.err) {
                prog->unis[prog->uni_count].offset = 0;
                prog->uni_count++;
            }
        } else if (tok_punct(&c.l, '@')) {
            lex_next(&c.l);
            if (tok_at_kw(&c.l, "group") || tok_at_kw(&c.l, "binding")) {
                /* @group(0) @binding(0) var<uniform> ... */
                lex_next(&c.l);
                if (tok_punct(&c.l, '(')) {
                    lex_next(&c.l);
                    parse_u32(&c);
                    if (!tok_punct(&c.l, ')')) {
                        seterr(&c, -ZD_EINVAL);
                        break;
                    }
                    lex_next(&c.l);
                }
                if (tok_punct(&c.l, '@')) {
                    lex_next(&c.l);
                    if (c.l.t.kind == 1)
                        lex_next(&c.l);
                    if (tok_punct(&c.l, '(')) {
                        lex_next(&c.l);
                        parse_u32(&c);
                        if (!tok_punct(&c.l, ')')) {
                            seterr(&c, -ZD_EINVAL);
                            break;
                        }
                        lex_next(&c.l);
                    }
                }
                parse_var_decl(&c);
            } else {
                parse_entry(&c);
            }
        } else if (tok_kw(&c.l, "var")) {
            parse_var_decl(&c);
        } else if (tok_kw(&c.l, "fn")) {
            /* user function: record signature + body span for inlining */
            struct fnrec *fn;
            if (c.nfns >= 8) {
                seterr(&c, -ZD_EOVERFLOW);
                break;
            }
            fn = &c.fns[c.nfns];
            zd_memset(fn, 0, sizeof(*fn));
            lex_next(&c.l);
            if (c.l.t.kind != 1) {
                seterr(&c, -ZD_EINVAL);
                break;
            }
            {
                uint32_t i = 0;
                while (c.l.t.text[i] && i < 31) {
                    fn->name[i] = c.l.t.text[i];
                    i++;
                }
                fn->name[i] = 0;
            }
            lex_next(&c.l);
            if (!tok_punct(&c.l, '(')) {
                seterr(&c, -ZD_EINVAL);
                break;
            }
            lex_next(&c.l);
            while (!tok_punct(&c.l, ')') && c.l.t.kind) {
                /* param: name : type */
                if (c.l.t.kind != 1 || fn->np >= 8) {
                    seterr(&c, -ZD_EINVAL);
                    break;
                }
                {
                    uint32_t i = 0;
                    while (c.l.t.text[i] && i < 31) {
                        fn->params[fn->np][i] = c.l.t.text[i];
                        i++;
                    }
                    fn->params[fn->np][i] = 0;
                }
                lex_next(&c.l);
                if (!tok_punct(&c.l, ':')) {
                    seterr(&c, -ZD_EINVAL);
                    break;
                }
                lex_next(&c.l);
                /* type name + optional <...> */
                if (c.l.t.kind != 1) {
                    seterr(&c, -ZD_EINVAL);
                    break;
                }
                lex_next(&c.l);
                if (tok_punct(&c.l, '<')) {
                    int depth = 1;
                    lex_next(&c.l);
                    while (depth && c.l.t.kind) {
                        if (tok_punct(&c.l, '<'))
                            depth++;
                        if (tok_punct(&c.l, '>'))
                            depth--;
                        if (depth)
                            lex_next(&c.l);
                    }
                    lex_next(&c.l);
                }
                fn->np++;
                if (tok_punct(&c.l, ','))
                    lex_next(&c.l);
            }
            if (!tok_punct(&c.l, ')')) {
                seterr(&c, -ZD_EINVAL);
                break;
            }
            lex_next(&c.l);
            /* optional -> type */
            if (tok_punct(&c.l, '-')) {
                lex_next(&c.l);
                if (tok_punct(&c.l, '>')) {
                    lex_next(&c.l);
                    if (c.l.t.kind == 1) {
                        lex_next(&c.l);
                        if (tok_punct(&c.l, '<')) {
                            int depth = 1;
                            lex_next(&c.l);
                            while (depth && c.l.t.kind) {
                                if (tok_punct(&c.l, '<'))
                                    depth++;
                                if (tok_punct(&c.l, '>'))
                                    depth--;
                                if (depth)
                                    lex_next(&c.l);
                            }
                            lex_next(&c.l);
                        }
                    }
                }
            }
            /* body: '{' ... matching '}' — record span, do not emit */
            if (!tok_punct(&c.l, '{')) {
                seterr(&c, -ZD_EINVAL);
                break;
            }
            fn->body_start = c.l.pos - 1;
            {
                uint32_t depth = 1, pos = c.l.pos;
                while (pos < c.l.len && depth) {
                    if (c.l.s[pos] == '{')
                        depth++;
                    else if (c.l.s[pos] == '}')
                        depth--;
                    pos++;
                }
                if (depth) {
                    seterr(&c, -ZD_EINVAL);
                    break;
                }
                fn->body_end = pos;
            }
            c.l.pos = fn->body_end;
            lex_next(&c.l);
            c.nfns++;
        } else if (tok_kw(&c.l, "const") || tok_kw(&c.l, "override") ||
                   tok_kw(&c.l, "diagnostic")) {
            /* top-level const/override: skip to ';' */
            while (c.l.t.kind && !tok_punct(&c.l, ';'))
                lex_next(&c.l);
            lex_next(&c.l);
        } else {
            seterr(&c, -ZD_EINVAL);
        }
    }
    /* fix up struct instance names: struct defs were renamed by var decls;
     * recompute prog->uni_size */
    {
        uint32_t i, sz = 0;
        for (i = 0; i < prog->uni_count; ++i) {
            uint32_t end;
            if (!prog->unis[i].is_uni_block)
                continue;
            end = prog->unis[i].offset + prog->unis[i].size;
            if (end > sz)
                sz = end;
        }
        prog->uni_size = (sz + 15u) & ~15u;
    }
    prog->reg_n = c.max_reg ? c.max_reg : 1;
    if (c.err)
        return c.err;
    if (!prog->vs_len || !prog->fs_len)
        return -ZD_EINVAL;
    return 0;
}

/* ============================== interpreter ============================== */

static float fop(uint8_t op, float a, float b) {
    switch (op) {
    case ZWGSL_OP_ADD: return a + b;
    case ZWGSL_OP_SUB: return a - b;
    case ZWGSL_OP_MUL: return a * b;
    case ZWGSL_OP_DIV: return b != 0 ? a / b : 0;
    default: return 0;
    }
}


/* ---- portable math kernel (no libm; precision ~1e-5) ---- */

static float zgm_floorf(float x) {
    int i;
    if (x >= 2147483647.0f || x <= -2147483648.0f)
        return x;
    i = (int)x;
    return (float)i > x ? (float)(i - 1) : (float)i;
}

static float zgm_sqrtf(float x) {
    float r;
    int i;
    if (x <= 0)
        return 0;
    r = x > 1 ? x : 1;
    for (i = 0; i < 24; ++i)
        r = 0.5f * (r + x / r);
    return r;
}

static float zgm_sinf(float x) {
    const float pi = 3.1415926535897932f;
    const float tpi = 6.2831853071795865f;
    float y;
    x -= tpi * zgm_floorf(x / tpi + 0.5f);
    if (x > pi)
        x -= tpi;
    if (x > pi / 2)
        x = pi - x;
    else if (x < -pi / 2)
        x = -pi - x;
    y = x * x;
    return x * (1.0f + y * (-1.0f / 6.0f +
            y * (1.0f / 120.0f + y * (-1.0f / 5040.0f +
            y * (1.0f / 362880.0f)))));
}

static float zgm_cosf(float x) {
    return zgm_sinf(x + 1.5707963267948966f);
}

static float zgm_atanf(float x) {
    float a, y, z2;
    int inv = 0, neg = 0;
    if (x < 0) {
        x = -x;
        neg = 1;
    }
    if (x > 1) {
        x = 1.0f / x;
        inv = 1;
    }
    if (x > 0.5f) {
        /* shift around 1: atan(x) = pi/4 + atan((x-1)/(x+1)), arg <= 1/3 */
        z2 = (x - 1.0f) / (x + 1.0f);
        y = z2 * z2;
        a = 0.7853981633974483f + z2 * (1.0f + y * (-1.0f / 3.0f +
            y * (1.0f / 5.0f + y * (-1.0f / 7.0f +
            y * (1.0f / 9.0f + y * (-1.0f / 11.0f))))));
    } else {
        y = x * x;
        a = x * (1.0f + y * (-1.0f / 3.0f +
            y * (1.0f / 5.0f + y * (-1.0f / 7.0f +
            y * (1.0f / 9.0f + y * (-1.0f / 11.0f +
            y * (-1.0f / 13.0f)))))));
    }
    if (inv)
        a = 1.5707963267948966f - a;
    return neg ? -a : a;
}

static float zgm_atan2f(float y, float x) {
    const float pi = 3.1415926535897932f;
    if (x == 0 && y == 0)
        return 0;
    if (x > 0)
        return zgm_atanf(y / x);
    if (x < 0) {
        if (y >= 0)
            return zgm_atanf(y / x) + pi;
        return zgm_atanf(y / x) - pi;
    }
    return y > 0 ? pi / 2 : -pi / 2;
}

static float zgm_ceilf(float x) { return -zgm_floorf(-x); }

static float zgm_asinf(float x) {
    if (x <= -1)
        return -1.5707963267948966f;
    if (x >= 1)
        return 1.5707963267948966f;
    return zgm_atanf(x / zgm_sqrtf(1.0f - x * x));
}

static float zgm_acosf(float x) {
    if (x <= -1)
        return 3.1415926535897932f;
    if (x >= 1)
        return 0;
    return 1.5707963267948966f - zgm_asinf(x);
}

static float zgm_expf(float x) {
    const float ln2 = 0.69314718055994531f;
    float r, p, s;
    int n, e;
    if (x > 88.0f)
        x = 88.0f;
    if (x < -88.0f)
        return 0;
    n = (int)(x / ln2 + (x >= 0 ? 0.5f : -0.5f));
    r = x - (float)n * ln2;
    p = 1;
    s = 1;
    p *= r; s += p / 1;
    p *= r; s += p / 2;
    p *= r; s += p / 6;
    p *= r; s += p / 24;
    p *= r; s += p / 120;
    p *= r; s += p / 720;
    p *= r; s += p / 5040;
    e = n + 127;
    if (e <= 0)
        return 0;
    {
        union { float f; uint32_t u; } v;
        if (e >= 255)
            e = 255;
        v.u = (uint32_t)e << 23;
        return s * v.f;
    }
}

static float zgm_logf(float x) {
    const float ln2 = 0.69314718055994531f;
    union { float f; uint32_t u; } v;
    float m, z, z2;
    int e;
    if (x <= 0)
        return -88.0f;
    v.f = x;
    e = (int)((v.u >> 23) & 0xff) - 127;
    v.u = (v.u & 0x807fffffu) | (127u << 23);
    m = v.f;
    z = (m - 1.0f) / (m + 1.0f);
    z2 = z * z;
    return 2.0f * z * (1.0f + z2 * (1.0f / 3.0f +
           z2 * (1.0f / 5.0f + z2 * (1.0f / 7.0f +
           z2 * (1.0f / 9.0f))))) + (float)e * ln2;
}

static float zgm_exp2f(float x) { return zgm_expf(x * 0.69314718055994531f); }

static float zgm_log2f(float x) {
    return zgm_logf(x) * 1.44269504088896341f;
}

static float zgm_powf(float x, float y) {
    if (y == 0)
        return 1;
    if (x == 0)
        return 0;
    if (x > 0)
        return zgm_expf(y * zgm_logf(x));
    {
        float yi = zgm_floorf(y);
        float r;
        if (yi != y)
            return 0;
        r = zgm_expf(y * zgm_logf(-x));
        return (((int)yi) & 1) ? -r : r;
    }
}

int zwgsl_run(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
              struct zwgsl_vctx *ctx) {
    uint32_t pc = start, end = start + len;
    int guard = 65536;
    if (!ir || !ctx)
        return -ZD_EINVAL;
    ctx->discard = 0;
    while (pc < end && guard-- > 0) {
        const struct zwgsl_opq *q = &ir->ops[pc];
        float *d = ctx->regs[q->dst];
        const float *a = ctx->regs[q->a];
        const float *b = ctx->regs[q->b];
        switch (q->op) {
        case ZWGSL_OP_NOP:
            if (q->a == 255) { /* literal */
                float fv;
                zd_memcpy(&fv, &q->imm, 4);
                d[0] = d[1] = d[2] = d[3] = 0;
                d[0] = fv;
            } else if ((q->imm & 0xff000000u) == 0x7e000000u) {
                d[0] = d[1] = d[2] = d[3] = 0;
            } else if ((q->imm & 0xff000000u) == 0x7f000000u) {
                /* mat-vec: dst = mat(col0 at uniform float idx imm) * a */
                const float *m = &ctx->uniforms[q->imm & 0xffffffu];
                const float *v = a;
                float o[4];
                int r, k;
                for (r = 0; r < 4; ++r) {
                    o[r] = 0;
                    for (k = 0; k < 4; ++k)
                        o[r] += m[k * 4 + r] * v[k];
                }
                d[0] = o[0];
                d[1] = o[1];
                d[2] = o[2];
                d[3] = o[3];
            }
            break;
        case ZWGSL_OP_INS: {
            float o[4];
            o[0] = a[0];
            o[1] = a[1];
            o[2] = a[2];
            o[3] = a[3];
            o[q->imm & 3u] = b[0];
            d[0] = o[0];
            d[1] = o[1];
            d[2] = o[2];
            d[3] = o[3];
            break;
        }
        case ZWGSL_OP_MOV:
            d[0] = a[0];
            d[1] = a[1];
            d[2] = a[2];
            d[3] = a[3];
            break;
        case ZWGSL_OP_ADD:
        case ZWGSL_OP_SUB:
        case ZWGSL_OP_MUL:
        case ZWGSL_OP_DIV:
            d[0] = fop(q->op, a[0], b[0]);
            d[1] = fop(q->op, a[1], b[1]);
            d[2] = fop(q->op, a[2], b[2]);
            d[3] = fop(q->op, a[3], b[3]);
            break;
        case ZWGSL_OP_NEG:
            d[0] = -a[0];
            d[1] = -a[1];
            d[2] = -a[2];
            d[3] = -a[3];
            break;
        case ZWGSL_OP_SWIZ: {
            float o[4];
            int i, n = (int)(q->imm & 0xfu);
            for (i = 0; i < 4; ++i) {
                if (i < n) {
                    uint32_t s = (q->imm >> (8 + 2 * i)) & 3u;
                    o[i] = a[s];
                } else
                    o[i] = 0;
            }
            d[0] = o[0];
            d[1] = o[1];
            d[2] = o[2];
            d[3] = o[3];
            break;
        }
        case ZWGSL_OP_DOT: {
            float s = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
            d[0] = d[1] = d[2] = d[3] = s;
            break;
        }
        case ZWGSL_OP_DOT3: {
            float s = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            d[0] = d[1] = d[2] = d[3] = s;
            break;
        }
        case ZWGSL_OP_NORM: {
            float s = a[0] * a[0] + a[1] * a[1] + a[2] * a[2] + a[3] * a[3];
            float inv = 0;
            int i;
            if (s > 0) {
                /* sqrt then divide */
                float r = s, x = r > 1 ? r : 1;
                int it;
                /* sqrt via Newton (no libc) */
                for (it = 0; it < 8; ++it)
                    x = 0.5f * (x + r / x);
                inv = 1.0f / x;
            }
            for (i = 0; i < 4; ++i)
                d[i] = a[i] * inv;
            break;
        }
        case ZWGSL_OP_LEN: {
            float s = a[0] * a[0] + a[1] * a[1] + a[2] * a[2] + a[3] * a[3];
            float x = s > 1 ? s : 1;
            int it;
            for (it = 0; it < 8; ++it)
                x = 0.5f * (x + s / x);
            d[0] = d[1] = d[2] = d[3] = x;
            break;
        }
        case ZWGSL_OP_MAX:
            d[0] = a[0] > b[0] ? a[0] : b[0];
            d[1] = a[1] > b[1] ? a[1] : b[1];
            d[2] = a[2] > b[2] ? a[2] : b[2];
            d[3] = a[3] > b[3] ? a[3] : b[3];
            break;
        case ZWGSL_OP_MIN:
            d[0] = a[0] < b[0] ? a[0] : b[0];
            d[1] = a[1] < b[1] ? a[1] : b[1];
            d[2] = a[2] < b[2] ? a[2] : b[2];
            d[3] = a[3] < b[3] ? a[3] : b[3];
            break;
        case ZWGSL_OP_ABS:
            d[0] = a[0] < 0 ? -a[0] : a[0];
            d[1] = a[1] < 0 ? -a[1] : a[1];
            d[2] = a[2] < 0 ? -a[2] : a[2];
            d[3] = a[3] < 0 ? -a[3] : a[3];
            break;
        case ZWGSL_OP_SQRT: {
            int i;
            for (i = 0; i < 4; ++i) {
                float s = a[i], x = s > 1 ? s : 1;
                int it;
                if (s <= 0) {
                    d[i] = 0;
                    continue;
                }
                for (it = 0; it < 12; ++it)
                    x = 0.5f * (x + s / x);
                d[i] = x;
            }
            break;
        }
        case ZWGSL_OP_FLOOR:
            d[0] = (float)(int)a[0] - (a[0] < 0 && a[0] != (float)(int)a[0] ? 1 : 0);
            d[1] = (float)(int)a[1] - (a[1] < 0 && a[1] != (float)(int)a[1] ? 1 : 0);
            d[2] = (float)(int)a[2] - (a[2] < 0 && a[2] != (float)(int)a[2] ? 1 : 0);
            d[3] = (float)(int)a[3] - (a[3] < 0 && a[3] != (float)(int)a[3] ? 1 : 0);
            break;
        case ZWGSL_OP_MIX: {
            const float *t = ctx->regs[q->imm];
            int i;
            for (i = 0; i < 4; ++i)
                d[i] = a[i] + (b[i] - a[i]) * t[0];
            break;
        }
        case ZWGSL_OP_CLAMP: {
            const float *hi = ctx->regs[q->imm];
            int i;
            for (i = 0; i < 4; ++i) {
                float v = a[i];
                if (v < b[0])
                    v = b[0];
                if (v > hi[0])
                    v = hi[0];
                d[i] = v;
            }
            break;
        }
        case ZWGSL_OP_STEP: {
            int i;
            for (i = 0; i < 4; ++i)
                d[i] = b[i] < a[0] ? 0.0f : 1.0f;
            break;
        }
        case ZWGSL_OP_CMP: {
            float res;
            int eq = (int)(q->imm & 1u), less = (int)((q->imm >> 1) & 1u);
            if (less)
                res = eq ? (a[0] <= b[0] ? 1.0f : 0.0f)
                         : (a[0] < b[0] ? 1.0f : 0.0f);
            else
                res = (a[0] == b[0] ? 1.0f : 0.0f);
            d[0] = d[1] = d[2] = d[3] = res;
            break;
        }
        case ZWGSL_OP_LOAD_ATTR: {
            const float *base = ctx->attrs[q->imm];
            int i;
            for (i = 0; i < 4; ++i)
                d[i] = base ? base[i] : 0;
            break;
        }
        case ZWGSL_OP_LOAD_UNIF: {
            const float *m = &ctx->uniforms[q->imm];
            int i;
            for (i = 0; i < 4; ++i)
                d[i] = m[i];
            break;
        }
        case ZWGSL_OP_LOAD_SCAL:
            d[0] = d[1] = d[2] = d[3] = ctx->uniforms[q->imm];
            break;
        case ZWGSL_OP_LOAD_VARY: {
            const float *v = ctx->varyings[q->imm];
            int i;
            for (i = 0; i < 4; ++i)
                d[i] = v[i];
            break;
        }
        case ZWGSL_OP_STORE_VARY: {
            float *v = ctx->varyings[q->imm];
            int i;
            for (i = 0; i < 4; ++i)
                v[i] = a[i];
            break;
        }
        case ZWGSL_OP_STORE_POS:
            ctx->pos[0] = a[0];
            ctx->pos[1] = a[1];
            ctx->pos[2] = a[2];
            ctx->pos[3] = a[3];
            break;
        case ZWGSL_OP_STORE_FRAG:
            ctx->frag[0] = a[0];
            ctx->frag[1] = a[1];
            ctx->frag[2] = a[2];
            ctx->frag[3] = a[3];
            break;
        case ZWGSL_OP_TEX:
        case ZWGSL_OP_TEXBIAS:
        case ZWGSL_OP_TEXLOD: {
            /* texture unit 0: nearest sample, rgba8; wrap per vctx
             * (0 = repeat, 1 = clamp); LOD-0 only, bias ignored */
            int x, y, i;
            float u = a[0], v = a[1];
            if (!ctx->tex || ctx->tex_w <= 0 || ctx->tex_h <= 0) {
                d[0] = d[1] = d[2] = 0;
                d[3] = 1;
                break;
            }
            if (ctx->tex_wrap_s) {
                if (u < 0)
                    u = 0;
                else if (u > 1)
                    u = 1;
            } else {
                u -= (float)(int)u;
                if (u < 0)
                    u += 1;
            }
            if (ctx->tex_wrap_t) {
                if (v < 0)
                    v = 0;
                else if (v > 1)
                    v = 1;
            } else {
                v -= (float)(int)v;
                if (v < 0)
                    v += 1;
            }
            x = (int)(u * (float)ctx->tex_w);
            y = (int)(v * (float)ctx->tex_h);
            if (x >= ctx->tex_w)
                x = ctx->tex_w - 1;
            if (y >= ctx->tex_h)
                y = ctx->tex_h - 1;
            if (x < 0)
                x = 0;
            if (y < 0)
                y = 0;
            for (i = 0; i < 4; ++i)
                d[i] = (float)ctx->tex[(y * ctx->tex_w + x) * 4 + i] / 255.0f;
            break;
        }
        case ZWGSL_OP_RADIANS:
        case ZWGSL_OP_DEGREES:
        case ZWGSL_OP_SIN:
        case ZWGSL_OP_COS:
        case ZWGSL_OP_TAN:
        case ZWGSL_OP_ASIN:
        case ZWGSL_OP_ACOS:
        case ZWGSL_OP_ATAN:
        case ZWGSL_OP_EXP:
        case ZWGSL_OP_LOG:
        case ZWGSL_OP_EXP2:
        case ZWGSL_OP_LOG2:
        case ZWGSL_OP_INVERSESQRT:
        case ZWGSL_OP_SIGN:
        case ZWGSL_OP_CEIL:
        case ZWGSL_OP_FRACT: {
            int i;
            for (i = 0; i < 4; ++i) {
                float x = a[i], r;
                switch (q->op) {
                case ZWGSL_OP_RADIANS:
                    r = x * 0.01745329251994329577f; break;
                case ZWGSL_OP_DEGREES:
                    r = x * 57.295779513082320877f; break;
                case ZWGSL_OP_SIN:
                    r = zgm_sinf(x); break;
                case ZWGSL_OP_COS:
                    r = zgm_cosf(x); break;
                case ZWGSL_OP_TAN:
                    r = zgm_sinf(x) / zgm_cosf(x); break;
                case ZWGSL_OP_ASIN:
                    r = x <= -1.0f ? -1.5707963267948966f :
                        x >= 1.0f ? 1.5707963267948966f : zgm_asinf(x); break;
                case ZWGSL_OP_ACOS:
                    r = x <= -1.0f ? 3.1415926535897932f :
                        x >= 1.0f ? 0.0f : zgm_acosf(x); break;
                case ZWGSL_OP_ATAN:
                    r = zgm_atanf(x); break;
                case ZWGSL_OP_EXP:
                    r = zgm_expf(x); break;
                case ZWGSL_OP_LOG:
                    r = x > 0 ? zgm_logf(x) : 0.0f; break;
                case ZWGSL_OP_EXP2:
                    r = zgm_exp2f(x); break;
                case ZWGSL_OP_LOG2:
                    r = x > 0 ? zgm_log2f(x) : 0.0f; break;
                case ZWGSL_OP_INVERSESQRT:
                    r = x > 0 ? 1.0f / zgm_sqrtf(x) : 0.0f; break;
                case ZWGSL_OP_SIGN:
                    r = x > 0 ? 1.0f : (x < 0 ? -1.0f : 0.0f); break;
                case ZWGSL_OP_CEIL:
                    r = zgm_ceilf(x); break;
                default: /* FRACT */
                    r = x - zgm_floorf(x); break;
                }
                d[i] = r;
            }
            break;
        }
        case ZWGSL_OP_ATAN2:
        case ZWGSL_OP_POW:
        case ZWGSL_OP_MOD: {
            int i;
            for (i = 0; i < 4; ++i) {
                float x = a[i], y = b[i], r;
                if (q->op == ZWGSL_OP_ATAN2)
                    r = zgm_atan2f(x, y);
                else if (q->op == ZWGSL_OP_POW)
                    r = x == 0 ? 0.0f : zgm_powf(x, y);
                else
                    r = y == 0 ? 0.0f : x - y * zgm_floorf(x / y);
                d[i] = r;
            }
            break;
        }
        case ZWGSL_OP_SMOOTHSTEP: {
            const float *t = ctx->regs[q->imm];
            int i;
            for (i = 0; i < 4; ++i) {
                float e0 = a[i], e1 = b[i], x = t[i], u;
                if (e1 == e0) {
                    d[i] = x < e0 ? 0.0f : 1.0f;
                    continue;
                }
                u = (x - e0) / (e1 - e0);
                if (u < 0)
                    u = 0;
                else if (u > 1)
                    u = 1;
                d[i] = u * u * (3.0f - 2.0f * u);
            }
            break;
        }
        case ZWGSL_OP_DISTANCE: {
            float s = (a[0] - b[0]) * (a[0] - b[0]) +
                      (a[1] - b[1]) * (a[1] - b[1]) +
                      (a[2] - b[2]) * (a[2] - b[2]) +
                      (a[3] - b[3]) * (a[3] - b[3]);
            d[0] = d[1] = d[2] = d[3] = zgm_sqrtf(s);
            break;
        }
        case ZWGSL_OP_CROSS: {
            float o0 = a[1] * b[2] - a[2] * b[1];
            float o1 = a[2] * b[0] - a[0] * b[2];
            float o2 = a[0] * b[1] - a[1] * b[0];
            d[0] = o0;
            d[1] = o1;
            d[2] = o2;
            d[3] = 0;
            break;
        }
        case ZWGSL_OP_REFLECT: {
            float dot2 = 2.0f * (b[0] * a[0] + b[1] * a[1] +
                                 b[2] * a[2] + b[3] * a[3]);
            int i;
            for (i = 0; i < 4; ++i)
                d[i] = a[i] - dot2 * b[i];
            break;
        }
        case ZWGSL_OP_REFRACT: {
            const float *e = ctx->regs[q->imm];
            float eta = e[0];
            float dotni = b[0] * a[0] + b[1] * a[1] + b[2] * a[2] +
                          b[3] * a[3];
            float k = 1.0f - eta * eta * (1.0f - dotni * dotni);
            int i;
            if (k < 0) {
                d[0] = d[1] = d[2] = d[3] = 0;
            } else {
                float f = eta * dotni + zgm_sqrtf(k);
                for (i = 0; i < 4; ++i)
                    d[i] = eta * a[i] - f * b[i];
            }
            break;
        }
        case ZWGSL_OP_LD_PTR: {
            int idx = (int)a[0] + (q->b == 255 ? 0 : (int)ctx->regs[q->b][0]);
            if (idx < 0 || idx >= ZWGSL_REGS)
                return -ZD_EINVAL;
            {
                int j;
                for (j = 0; j < 4; ++j)
                    d[j] = ctx->regs[idx][j];
            }
            break;
        }
        case ZWGSL_OP_ST_PTR: {
            int idx = (int)a[0] + (q->imm == 255 ? 0 : (int)ctx->regs[q->imm][0]);
            if (idx < 0 || idx >= ZWGSL_REGS)
                return -ZD_EINVAL;
            {
                int j;
                for (j = 0; j < 4; ++j)
                    ctx->regs[idx][j] = b[j];
            }
            break;
        }
        case ZWGSL_OP_JZ:
            if (a[0] == 0) {
                pc = q->imm;
                continue;
            }
            break;
        case ZWGSL_OP_JMP:
            pc = q->imm;
            continue;
        case ZWGSL_OP_RET:
            if (q->imm)
                ctx->discard = 1;
            return 0;
        default:
            return -ZD_EINVAL;
        }
        pc++;
    }
    return guard <= 0 ? -ZD_EOVERFLOW : 0;
}

/* ================= SSE2 4-wide kernel (§4.2 second executor) ================
 * Executes the SAME IR with __m128 register lanes (vec4 <-> __m128).
 * Hot vec4 ops run as packed single-precision SIMD; transcendentals use
 * the scalar math kernel per lane.  On non-SSE2 targets this falls back
 * to the interpreter so results are identical by construction. */

#ifdef __SSE2__
#include <emmintrin.h>

#define ZGM_PERLANE1(opcall) \
    { \
        float x[4], o[4]; \
        int i; \
        _mm_storeu_ps(x, a); \
        for (i = 0; i < 4; ++i) { opcall } \
        d = _mm_loadu_ps(o); \
        break; \
    }

int zwgsl_run_sse2n(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
                    struct zwgsl_vctx *ctx, uint8_t nregs) {
    __m128 r[ZWGSL_REGS];
    uint32_t pc, end;
    uint32_t i;
    if (!ir || !ctx)
        return -ZD_EINVAL;
    if (nregs == 0 || nregs > ZWGSL_REGS)
        nregs = ZWGSL_REGS;
    for (i = 0; i < nregs; ++i)
        r[i] = _mm_loadu_ps(ctx->regs[i]);
    end = start + len;
    if (end > ir->used)
        end = ir->used;
    for (pc = start; pc < end; ++pc) {
        const struct zwgsl_opq *q = &ir->ops[pc];
        __m128 a = r[q->a], b = r[q->b], d;
        if (q->a == 255) {
            float fv;
            zd_memcpy(&fv, &q->imm, 4);
            a = _mm_set1_ps(fv);
        }
        if (q->b == 255) {
            float fv;
            zd_memcpy(&fv, &q->imm, 4);
            b = _mm_set1_ps(fv);
        }
        d = r[q->dst];
        switch ((int)q->op) {
        case ZWGSL_OP_NOP:
            if (q->a == 255) {
                float fv;
                zd_memcpy(&fv, &q->imm, 4);
                d = _mm_setr_ps(fv, 0, 0, 0);
            } else if ((q->imm & 0xff000000u) == 0x7e000000u) {
                d = _mm_setzero_ps();
            } else if ((q->imm & 0xff000000u) == 0x7f000000u) {
                const float *m = &ctx->uniforms[q->imm & 0xffffffu];
                float v[4], o[4];
                int rr, k;
                _mm_storeu_ps(v, a);
                for (rr = 0; rr < 4; ++rr) {
                    o[rr] = 0;
                    for (k = 0; k < 4; ++k)
                        o[rr] += m[k * 4 + rr] * v[k];
                }
                d = _mm_loadu_ps(o);
            }
            break;
        case ZWGSL_OP_INS: {
            float o[4], bv[4];
            _mm_storeu_ps(o, a);
            _mm_storeu_ps(bv, b);
            o[q->imm & 3u] = bv[0];
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_MOV:
            d = a;
            break;
        case ZWGSL_OP_ADD:
            d = _mm_add_ps(a, b);
            break;
        case ZWGSL_OP_SUB:
            d = _mm_sub_ps(a, b);
            break;
        case ZWGSL_OP_MUL:
            d = _mm_mul_ps(a, b);
            break;
        case ZWGSL_OP_DIV: {
            float x[4], y[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = y[i2] != 0 ? x[i2] / y[i2] : 0;
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_NEG:
            d = _mm_sub_ps(_mm_setzero_ps(), a);
            break;
        case ZWGSL_OP_SWIZ: {
            float x[4], o[4];
            int i2, n = (int)(q->imm & 0xfu);
            _mm_storeu_ps(x, a);
            for (i2 = 0; i2 < 4; ++i2) {
                if (i2 < n) {
                    uint32_t s = (q->imm >> (8 + 2 * i2)) & 3u;
                    o[i2] = x[s];
                } else
                    o[i2] = 0;
            }
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_DOT: {
            float x[4], y[4];
            float s;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            s = x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + x[3] * y[3];
            d = _mm_set1_ps(s);
            break;
        }
        case ZWGSL_OP_DOT3: {
            float x[4], y[4];
            float s;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            s = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
            d = _mm_set1_ps(s);
            break;
        }
        case ZWGSL_OP_NORM: {
            float x[4];
            float s;
            _mm_storeu_ps(x, a);
            s = x[0] * x[0] + x[1] * x[1] + x[2] * x[2] + x[3] * x[3];
            s = s > 0 ? 1.0f / zgm_sqrtf(s) : 0;
            d = _mm_mul_ps(a, _mm_set1_ps(s));
            break;
        }
        case ZWGSL_OP_LEN: {
            float x[4];
            float s;
            _mm_storeu_ps(x, a);
            s = x[0] * x[0] + x[1] * x[1] + x[2] * x[2] + x[3] * x[3];
            d = _mm_set1_ps(zgm_sqrtf(s));
            break;
        }
        case ZWGSL_OP_MAX:
            d = _mm_max_ps(a, b);
            break;
        case ZWGSL_OP_MIN:
            d = _mm_min_ps(a, b);
            break;
        case ZWGSL_OP_ABS:
            d = _mm_andnot_ps(_mm_set1_ps(-0.0f), a);
            break;
        case ZWGSL_OP_SQRT: {
            float x[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = x[i2] >= 0 ? zgm_sqrtf(x[i2]) : 0;
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_FLOOR:
            ZGM_PERLANE1(o[i] = zgm_floorf(x[i]);)
        case ZWGSL_OP_CEIL:
            ZGM_PERLANE1(o[i] = zgm_ceilf(x[i]);)
        case ZWGSL_OP_MIX: {
            float x[4], y[4], t[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            _mm_storeu_ps(t, r[q->imm]);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = x[i2] + (y[i2] - x[i2]) * t[0];
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_CLAMP: {
            float x[4], y[4], h[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            _mm_storeu_ps(h, r[q->imm]);
            for (i2 = 0; i2 < 4; ++i2) {
                float v2 = x[i2];
                if (v2 < y[0])
                    v2 = y[0];
                if (v2 > h[0])
                    v2 = h[0];
                o[i2] = v2;
            }
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_STEP: {
            float x[4], y[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = y[i2] < x[0] ? 0.0f : 1.0f;
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_CMP: {
            float x[4], y[4];
            float res;
            int eq = (int)(q->imm & 1u), less = (int)((q->imm >> 1) & 1u);
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            if (less)
                res = eq ? (x[0] <= y[0] ? 1.0f : 0.0f)
                         : (x[0] < y[0] ? 1.0f : 0.0f);
            else
                res = (x[0] == y[0] ? 1.0f : 0.0f);
            d = _mm_set1_ps(res);
            break;
        }
        case ZWGSL_OP_LOAD_ATTR: {
            const float *base = ctx->attrs[q->imm];
            d = base ? _mm_loadu_ps(base) : _mm_setzero_ps();
            break;
        }
        case ZWGSL_OP_LOAD_UNIF:
            d = _mm_loadu_ps(&ctx->uniforms[q->imm]);
            break;
        case ZWGSL_OP_LOAD_SCAL:
            d = _mm_set1_ps(ctx->uniforms[q->imm]);
            break;
        case ZWGSL_OP_LOAD_VARY:
            d = _mm_loadu_ps(ctx->varyings[q->imm]);
            break;
        case ZWGSL_OP_STORE_VARY:
            _mm_storeu_ps(ctx->varyings[q->imm], a);
            break;
        case ZWGSL_OP_STORE_POS:
            _mm_storeu_ps(ctx->pos, a);
            break;
        case ZWGSL_OP_STORE_FRAG:
            _mm_storeu_ps(ctx->frag, a);
            break;
        case ZWGSL_OP_TEX:
        case ZWGSL_OP_TEXBIAS:
        case ZWGSL_OP_TEXLOD: {
            float x[4], o[4];
            int px2, py2, i2;
            float u, v2;
            _mm_storeu_ps(x, a);
            u = x[0];
            v2 = x[1];
            if (!ctx->tex || ctx->tex_w <= 0 || ctx->tex_h <= 0) {
                o[0] = o[1] = o[2] = 0;
                o[3] = 1;
                d = _mm_loadu_ps(o);
                break;
            }
            if (ctx->tex_wrap_s) {
                if (u < 0)
                    u = 0;
                else if (u > 1)
                    u = 1;
            } else {
                u -= (float)(int)u;
                if (u < 0)
                    u += 1;
            }
            if (ctx->tex_wrap_t) {
                if (v2 < 0)
                    v2 = 0;
                else if (v2 > 1)
                    v2 = 1;
            } else {
                v2 -= (float)(int)v2;
                if (v2 < 0)
                    v2 += 1;
            }
            px2 = (int)(u * (float)ctx->tex_w);
            py2 = (int)(v2 * (float)ctx->tex_h);
            if (px2 >= ctx->tex_w)
                px2 = ctx->tex_w - 1;
            if (py2 >= ctx->tex_h)
                py2 = ctx->tex_h - 1;
            if (px2 < 0)
                px2 = 0;
            if (py2 < 0)
                py2 = 0;
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = (float)ctx->tex[(py2 * ctx->tex_w + px2) * 4 + i2] /
                        255.0f;
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_RADIANS:
            d = _mm_mul_ps(a, _mm_set1_ps(0.01745329251994329577f));
            break;
        case ZWGSL_OP_DEGREES:
            d = _mm_mul_ps(a, _mm_set1_ps(57.295779513082320877f));
            break;
        case ZWGSL_OP_SIN:
            ZGM_PERLANE1(o[i] = zgm_sinf(x[i]);)
        case ZWGSL_OP_COS:
            ZGM_PERLANE1(o[i] = zgm_cosf(x[i]);)
        case ZWGSL_OP_TAN:
            ZGM_PERLANE1(o[i] = zgm_sinf(x[i]) / zgm_cosf(x[i]);)
        case ZWGSL_OP_ASIN:
            ZGM_PERLANE1(o[i] = zgm_asinf(x[i]);)
        case ZWGSL_OP_ACOS:
            ZGM_PERLANE1(o[i] = zgm_acosf(x[i]);)
        case ZWGSL_OP_ATAN:
            ZGM_PERLANE1(o[i] = zgm_atanf(x[i]);)
        case ZWGSL_OP_ATAN2: {
            float x[4], y[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = zgm_atan2f(x[i2], y[i2]);
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_POW: {
            float x[4], y[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = zgm_powf(x[i2], y[i2]);
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_EXP:
            ZGM_PERLANE1(o[i] = zgm_expf(x[i]);)
        case ZWGSL_OP_LOG:
            ZGM_PERLANE1(o[i] = zgm_logf(x[i]);)
        case ZWGSL_OP_EXP2:
            ZGM_PERLANE1(o[i] = zgm_exp2f(x[i]);)
        case ZWGSL_OP_LOG2:
            ZGM_PERLANE1(o[i] = zgm_log2f(x[i]);)
        case ZWGSL_OP_INVERSESQRT:
            ZGM_PERLANE1(o[i] = x[i] > 0 ? 1.0f / zgm_sqrtf(x[i]) : 0.0f;)
        case ZWGSL_OP_SIGN:
            ZGM_PERLANE1(o[i] = x[i] > 0 ? 1.0f : (x[i] < 0 ? -1.0f : 0.0f);)
        case ZWGSL_OP_FRACT:
            ZGM_PERLANE1(o[i] = x[i] - zgm_floorf(x[i]);)
        case ZWGSL_OP_MOD: {
            float x[4], y[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            for (i2 = 0; i2 < 4; ++i2)
                o[i2] = y[i2] == 0
                            ? 0.0f
                            : x[i2] - y[i2] * zgm_floorf(x[i2] / y[i2]);
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_SMOOTHSTEP: {
            float x[4], y[4], t[4], o[4];
            int i2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            _mm_storeu_ps(t, r[q->imm]);
            for (i2 = 0; i2 < 4; ++i2) {
                float e0 = x[i2], e1 = y[i2], xx = t[i2], u;
                if (e1 == e0) {
                    o[i2] = xx < e0 ? 0.0f : 1.0f;
                    continue;
                }
                u = (xx - e0) / (e1 - e0);
                if (u < 0)
                    u = 0;
                else if (u > 1)
                    u = 1;
                o[i2] = u * u * (3.0f - 2.0f * u);
            }
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_DISTANCE: {
            __m128 t = _mm_sub_ps(a, b);
            t = _mm_mul_ps(t, t);
            {
                float x[4];
                _mm_storeu_ps(x, t);
                d = _mm_set1_ps(
                    zgm_sqrtf(x[0] + x[1] + x[2] + x[3]));
            }
            break;
        }
        case ZWGSL_OP_CROSS: {
            float x[4], y[4], o[4];
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            o[0] = x[1] * y[2] - x[2] * y[1];
            o[1] = x[2] * y[0] - x[0] * y[2];
            o[2] = x[0] * y[1] - x[1] * y[0];
            o[3] = 0;
            d = _mm_loadu_ps(o);
            break;
        }
        case ZWGSL_OP_REFLECT: {
            float x[4], y[4];
            float dot2;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            dot2 = 2.0f * (y[0] * x[0] + y[1] * x[1] + y[2] * x[2] +
                           y[3] * x[3]);
            d = _mm_sub_ps(a, _mm_mul_ps(b, _mm_set1_ps(dot2)));
            break;
        }
        case ZWGSL_OP_REFRACT: {
            float x[4], y[4], e[4];
            float eta, dotni, k;
            _mm_storeu_ps(x, a);
            _mm_storeu_ps(y, b);
            _mm_storeu_ps(e, r[q->imm]);
            eta = e[0];
            dotni = y[0] * x[0] + y[1] * x[1] + y[2] * x[2] + y[3] * x[3];
            k = 1.0f - eta * eta * (1.0f - dotni * dotni);
            if (k < 0) {
                d = _mm_setzero_ps();
            } else {
                float f = eta * dotni + zgm_sqrtf(k);
                d = _mm_sub_ps(_mm_mul_ps(a, _mm_set1_ps(eta)),
                               _mm_mul_ps(b, _mm_set1_ps(f)));
            }
            break;
        }
        case ZWGSL_OP_LD_PTR: {
            float x[4];
            int idx, j;
            _mm_storeu_ps(x, a);
            idx = (int)x[0];
            if (q->b != 255) {
                float y[4];
                _mm_storeu_ps(y, r[q->b]);
                idx += (int)y[0];
            }
            if (idx < 0 || idx >= ZWGSL_REGS)
                return -ZD_EINVAL;
            d = r[idx];
            (void)j;
            break;
        }
        case ZWGSL_OP_ST_PTR: {
            float x[4];
            int idx;
            _mm_storeu_ps(x, a);
            idx = (int)x[0];
            if (q->imm != 255) {
                float y[4];
                _mm_storeu_ps(y, r[q->imm]);
                idx += (int)y[0];
            }
            if (idx < 0 || idx >= ZWGSL_REGS)
                return -ZD_EINVAL;
            r[idx] = b;
            goto sse2_skip_store;
        }
        case ZWGSL_OP_JZ: {
            float x[4];
            _mm_storeu_ps(x, a);
            if (x[0] == 0)
                pc = q->imm - 1;
            break;
        }
        case ZWGSL_OP_JMP:
            pc = q->imm - 1;
            break;
        case ZWGSL_OP_RET:
            if (q->imm == 1)
                ctx->discard = 1;
            goto sse2_done;
        default:
            break;
        }
        r[q->dst] = d;
sse2_skip_store: ;
    }
sse2_done:
    for (i = 0; i < nregs; ++i)
        _mm_storeu_ps(ctx->regs[i], r[i]);
    return 0;
}

int zwgsl_run_sse2(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
                   struct zwgsl_vctx *ctx) {
    return zwgsl_run_sse2n(ir, start, len, ctx, ZWGSL_REGS);
}
#else /* !__SSE2__ */
int zwgsl_run_sse2n(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
                    struct zwgsl_vctx *ctx, uint8_t nregs) {
    (void)nregs;
    return zwgsl_run(ir, start, len, ctx);
}
int zwgsl_run_sse2(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
                   struct zwgsl_vctx *ctx) {
    return zwgsl_run(ir, start, len, ctx);
}
#endif
