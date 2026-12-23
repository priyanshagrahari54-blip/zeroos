/* zglsl — GLSL ES 3.00 subset -> zwgsl IR (see zglsl.h for the exact
 * accepted subset).  Zero heap, zero libm. */

#include <zeroos/desktop/zglsl.h>

/* ============================== lexer ============================== */

struct tok {
    int kind; /* 0 eof, 1 id, 2 num, 3 punct */
    char text[32];
    double num;
    char punct;
    char punct2;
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
    l->t.punct2 = 0;
    for (;;) {
        while (l->pos < l->len &&
               (l->s[l->pos] == ' ' || l->s[l->pos] == '\t' ||
                l->s[l->pos] == '\r' || l->s[l->pos] == '\n'))
            l->pos++;
        if (l->pos + 1 < l->len && l->s[l->pos] == '/' &&
            l->s[l->pos + 1] == '/') {
            while (l->pos < l->len && l->s[l->pos] != '\n')
                l->pos++;
            continue;
        }
        if (l->pos + 1 < l->len && l->s[l->pos] == '/' &&
            l->s[l->pos + 1] == '*') {
            l->pos += 2;
            while (l->pos + 1 < l->len &&
                   !(l->s[l->pos] == '*' && l->s[l->pos + 1] == '/'))
                l->pos++;
            l->pos = l->pos + 1 < l->len ? l->pos + 2 : l->len;
            continue;
        }
        if (l->pos < l->len && l->s[l->pos] == '#') {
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
        while (l->pos < l->len && n < 31 &&
               (is_alpha(l->s[l->pos]) || is_digit(l->s[l->pos]))) {
            l->t.text[n++] = l->s[l->pos++];
        }
        l->t.text[n] = 0;
        return;
    }
    if (is_digit(c) || (c == '.' && l->pos + 1 < l->len &&
                        is_digit(l->s[l->pos + 1]))) {
        double v = 0, frac = 1;
        l->t.kind = 2;
        while (l->pos < l->len && is_digit(l->s[l->pos])) {
            v = v * 10 + (l->s[l->pos] - '0');
            l->pos++;
        }
        if (l->pos < l->len && l->s[l->pos] == '.') {
            l->pos++;
            while (l->pos < l->len && is_digit(l->s[l->pos])) {
                frac *= 0.1;
                v += (l->s[l->pos] - '0') * frac;
                l->pos++;
            }
        }
        if (l->pos < l->len &&
            (l->s[l->pos] == 'e' || l->s[l->pos] == 'E')) {
            int en = 0, esign = 1;
            l->pos++;
            if (l->pos < l->len && l->s[l->pos] == '-') {
                esign = -1;
                l->pos++;
            } else if (l->pos < l->len && l->s[l->pos] == '+') {
                l->pos++;
            }
            while (l->pos < l->len && is_digit(l->s[l->pos])) {
                en = en * 10 + (l->s[l->pos] - '0');
                l->pos++;
            }
            {
                double m = 1;
                int i;
                for (i = 0; i < en && i < 30; ++i)
                    m *= esign > 0 ? 10.0 : 0.1;
                v *= m;
            }
        }
        if (l->pos < l->len &&
            (l->s[l->pos] == 'f' || l->s[l->pos] == 'F' ||
             l->s[l->pos] == 'u' || l->s[l->pos] == 'U'))
            l->pos++;
        l->t.num = v;
        return;
    }
    /* two-char puncts */
    if (l->pos + 1 < l->len) {
        char d = l->s[l->pos + 1];
        if ((c == '<' && d == '=') || (c == '>' && d == '=') ||
            (c == '=' && d == '=') || (c == '!' && d == '=') ||
            (c == '&' && d == '&') || (c == '|' && d == '|') ||
            (c == '+' && d == '=') || (c == '-' && d == '=') ||
            (c == '*' && d == '=') || (c == '/' && d == '=') ||
            (c == '+' && d == '+') || (c == '-' && d == '-') ||
            (c == '=' && d == '>')) {
            l->t.kind = 3;
            l->t.punct = c;
            l->t.punct2 = d;
            l->pos += 2;
            return;
        }
    }
    l->t.kind = 3;
    l->t.punct = c;
    l->pos++;
}

static int tok_punct2(struct lex *l, char a, char b) {
    return l->t.kind == 3 && l->t.punct == a && l->t.punct2 == b;
}
static int tok_punct(struct lex *l, char a) {
    return l->t.kind == 3 && l->t.punct == a && !l->t.punct2;
}
static int tok_kw(struct lex *l, const char *kw) {
    uint32_t i = 0;
    if (l->t.kind != 1)
        return 0;
    while (kw[i] && kw[i] == l->t.text[i])
        i++;
    return !kw[i] && !l->t.text[i];
}

/* ============================ types ============================ */

#define TY_VOID    0
#define TY_FLOAT   1
#define TY_VEC2    2
#define TY_VEC3    3
#define TY_VEC4    4
#define TY_INT     5
#define TY_IVEC2   6
#define TY_IVEC3   7
#define TY_IVEC4   8
#define TY_BOOL    9
#define TY_BVEC2   10
#define TY_BVEC3   11
#define TY_BVEC4   12
#define TY_MAT2    13
#define TY_MAT3    14
#define TY_MAT4    15
#define TY_SAMPLER 16

static int ty_width(int ty) {
    if (ty == TY_FLOAT || ty == TY_INT || ty == TY_BOOL)
        return 1;
    if (ty >= TY_VEC2 && ty <= TY_VEC4)
        return ty - TY_VEC2 + 2;
    if (ty >= TY_IVEC2 && ty <= TY_IVEC4)
        return ty - TY_IVEC2 + 2;
    if (ty >= TY_BVEC2 && ty <= TY_BVEC4)
        return ty - TY_BVEC2 + 2;
    return 1;
}
static int ty_is_mat(int ty) {
    return ty >= TY_MAT2 && ty <= TY_MAT4;
}
static int ty_mat_dim(int ty) {
    return ty_is_mat(ty) ? ty - TY_MAT2 + 2 : 0;
}
static int ty_vec_of(int ty, int w) {
    if (ty == TY_INT || (ty >= TY_IVEC2 && ty <= TY_IVEC4))
        return w == 1 ? TY_INT : TY_IVEC2 + (w - 2);
    if (ty == TY_BOOL || (ty >= TY_BVEC2 && ty <= TY_BVEC4))
        return w == 1 ? TY_BOOL : TY_BVEC2 + (w - 2);
    return w == 1 ? TY_FLOAT : TY_VEC2 + (w - 2);
}

/* ============================ symbols ============================ */

#define ST_LOCAL  0
#define ST_CONST  1
#define ST_UNIF   2
#define ST_ATTR   3
#define ST_VIN    4
#define ST_VOUT   5
#define ST_FRAG   6

struct gsym {
    char name[24];
    uint8_t ty;
    uint8_t storage;
    uint8_t reg;      /* local/param: base register */
    uint8_t cdim;     /* const matrix dim */
    float cval[4];    /* const scalar/vector value */
    float ccol[4][4]; /* const matrix columns */
    uint32_t uoff;    /* uniform float offset */
    uint8_t slot;     /* attr index / varying slot */
};

struct gval {
    uint8_t ty;
    uint8_t reg;       /* value register (non-matrix) */
    uint8_t col[4];    /* matrix column registers */
    uint8_t dim;       /* matrix dim */
    int32_t unif;      /* uniform float offset if matrix from uniform */
    uint8_t is_lval;
    const struct gsym *sym;
    uint8_t swz[4];    /* pending swizzle on lvalue (255 = none) */
    uint8_t colidx;    /* matrix column lvalue index (255 = none) */
};

struct gc {
    struct zwgsl_ir *ir;
    struct zwgsl_prog *prog;
    struct lex l;
    int entry; /* 0 = vs, 1 = fs */
    struct gsym syms[96];
    int nsyms;
    int scope_mark[8];
    int nscopes;
    uint8_t varn;
    uint8_t temp0;
    uint8_t tused;
    int err;
    int in_main;
    int fn_depth;
    /* loop patch stacks */
    uint32_t break_patch[2][16];
    int nbreak[2];
    uint32_t cont_target[2];
    int loop_lvl;
    /* recorded entry windows */
    uint32_t vs_start, vs_len, fs_start, fs_len;
    int has_vs, has_fs;
    int vs_attr_hint[ZWGSL_MAX_ATTRS];
};

static int gerr(struct gc *g, int code) {
    if (!g->err) {
        g->err = code;
#ifdef ZGLSL_DEBUG
        extern int fprintf(void *, const char *, ...);
        (void)0;
#endif
    }
    return 0;
}

static uint8_t emit(struct gc *g, uint32_t op, uint8_t dst, uint8_t a,
                    uint8_t b, uint32_t imm) {
    struct zwgsl_opq *q;
    if (g->ir->used >= ZWGSL_IR_MAX) {
        gerr(g, -ZD_EOVERFLOW);
        return 0;
    }
    q = &g->ir->ops[g->ir->used++];
    q->op = (uint8_t)op;
    q->dst = dst;
    q->a = a;
    q->b = b;
    q->imm = imm;
    return dst;
}

static uint8_t lit(struct gc *g, float v) {
    uint8_t d = (uint8_t)(g->varn + g->tused);
    if (g->varn + g->tused >= ZWGSL_REGS) {
        gerr(g, -ZD_ESTATE);
        return 0;
    }
    g->tused++;
    {
        float f = v;
        uint32_t bits;
        zd_memcpy(&bits, &f, 4);
        emit(g, ZWGSL_OP_NOP, d, 255, 0, bits);
    }
    return d;
}

static uint8_t alloc_temp(struct gc *g) {
    uint8_t d = (uint8_t)(g->varn + g->tused);
    if (g->varn + g->tused >= ZWGSL_REGS) {
        gerr(g, -ZD_ESTATE);
        return 0;
    }
    g->tused++;
    return d;
}

/* SWIZ imm: low 4 bits = lane count, bits 8+2i = src comp of lane i */
static uint32_t swz1(uint32_t comp) {
    return 1u | (comp << 8);
}
static struct gsym *sym_find(struct gc *g, const char *name) {
    int i;
    for (i = g->nsyms - 1; i >= 0; --i) {
        if (zd_str_equal(g->syms[i].name, name))
            return &g->syms[i];
    }
    return NULL;
}

static struct gsym *sym_add(struct gc *g, const char *name, int ty) {
    struct gsym *s;
    if (g->nsyms >= (int)(sizeof(g->syms) / sizeof(g->syms[0]))) {
        gerr(g, -ZD_EOVERFLOW);
        return NULL;
    }
    s = &g->syms[g->nsyms++];
    zd_memset(s, 0, sizeof(*s));
    {
        uint32_t i = 0;
        while (name[i] && i < 23) {
            s->name[i] = name[i];
            i++;
        }
        s->name[i] = 0;
    }
    s->ty = (uint8_t)ty;
    s->uoff = 0xffffffffu;
    return s;
}

/* splat scalar reg into a 4-lane temp (all lanes = .x) */
static uint8_t splat(struct gc *g, uint8_t r) {
    uint8_t t = alloc_temp(g);
    uint8_t i;
    emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
    for (i = 0; i < 4; ++i)
        emit(g, ZWGSL_OP_INS, t, t, r, i);
    return t;
}

/* make a value's register hold all lanes valid (scalar -> splat) */
static uint8_t vecreg(struct gc *g, struct gval *v) {
    if (ty_width(v->ty) == 1)
        return splat(g, v->reg);
    return v->reg;
}

static void val_scalar(struct gval *v, int ty, uint8_t reg) {
    zd_memset(v, 0, sizeof(*v));
    v->ty = (uint8_t)ty;
    v->reg = reg;
    v->unif = -1;
    v->colidx = 255;
    v->swz[0] = v->swz[1] = v->swz[2] = v->swz[3] = 255;
}

/* ========================= expression codegen ========================= */

static struct gval parse_expr(struct gc *g);
static struct gval parse_assign(struct gc *g);

/* load a symbol value */
static struct gval load_sym(struct gc *g, struct gsym *s) {
    struct gval v;
    val_scalar(&v, s->ty, 0);
    v.sym = s;
    if (s->storage == ST_CONST) {
        if (ty_is_mat(s->ty)) {
            int d = s->cdim, i, k;
            v.ty = s->ty;
            v.dim = (uint8_t)d;
            v.unif = -1;
            for (i = 0; i < d; ++i) {
                uint8_t r = alloc_temp(g);
                uint32_t bits;
                float f;
                emit(g, ZWGSL_OP_NOP, r, 0, 0, 0x7e000000u);
                for (k = 0; k < 4; ++k) {
                    f = s->ccol[i][k];
                    zd_memcpy(&bits, &f, 4);
                    emit(g, ZWGSL_OP_NOP, r, 255, 0, bits);
                    emit(g, ZWGSL_OP_INS, r, r, r, k);
                    /* note: literal reg + insert lane k: reuse r as src */
                }
                v.col[i] = r;
            }
            return v;
        }
        v.reg = lit(g, s->cval[0]);
        if (ty_width(s->ty) > 1) {
            /* const vector: build from lanes */
            uint8_t t = alloc_temp(g);
            int k;
            emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
            for (k = 0; k < ty_width(s->ty); ++k) {
                uint8_t lr = lit(g, s->cval[k]);
                emit(g, ZWGSL_OP_INS, t, t, lr, k);
            }
            v.reg = t;
        }
        return v;
    }
    if (s->storage == ST_UNIF) {
        if (ty_is_mat(s->ty)) {
            int d = ty_mat_dim(s->ty), i;
            v.ty = s->ty;
            v.dim = (uint8_t)d;
            v.unif = (int32_t)s->uoff;
            for (i = 0; i < d; ++i) {
                uint8_t r = alloc_temp(g);
                emit(g, ZWGSL_OP_LOAD_UNIF, r, 0, 0, s->uoff + (uint32_t)i * 4);
                v.col[i] = r;
            }
            return v;
        }
        {
            uint8_t r = alloc_temp(g);
            if (ty_width(s->ty) == 1) {
                emit(g, ZWGSL_OP_LOAD_SCAL, r, 0, 0, s->uoff);
            } else {
                emit(g, ZWGSL_OP_LOAD_UNIF, r, 0, 0, s->uoff);
            }
            v.reg = r;
            return v;
        }
    }
    if (s->storage == ST_ATTR) {
        uint8_t r = alloc_temp(g);
        emit(g, ZWGSL_OP_LOAD_ATTR, r, 0, 0, s->slot);
        v.reg = r;
        return v;
    }
    if (s->storage == ST_VIN) {
        uint8_t r = alloc_temp(g);
        emit(g, ZWGSL_OP_LOAD_VARY, r, 0, 0, s->slot);
        v.reg = r;
        return v;
    }
    /* local / param */
    v.reg = s->reg;
    v.is_lval = 1;
    if (ty_is_mat(s->ty)) {
        int d = ty_mat_dim(s->ty), i;
        v.ty = (uint8_t)s->ty;
        v.dim = (uint8_t)d;
        v.unif = -1;
        for (i = 0; i < d; ++i)
            v.col[i] = (uint8_t)(s->reg + i);
    }
    return v;
}

/* dst = M * v  (M: dim x dim, columns in cols) */
static uint8_t matvec(struct gc *g, const uint8_t *cols, int dim,
                      uint8_t vreg, int32_t unif_off) {
    uint8_t t = alloc_temp(g);
    if (dim == 4 && unif_off >= 0) {
        emit(g, ZWGSL_OP_NOP, t, vreg, 0, 0x7f000000u | (uint32_t)unif_off);
        return t;
    }
    {
        /* r = M * v = sum_j v[j] * col_j  (column-major accumulation).
         * The old dot(col_i, v) form computed M^T * v — wrong for any
         * non-symmetric matrix (golden: glsl_mat_col_write). */
        uint8_t acc = alloc_temp(g);
        int i;
        emit(g, ZWGSL_OP_NOP, acc, 0, 0, 0x7e000000u);
        for (i = 0; i < dim; ++i) {
            uint8_t vi = alloc_temp(g);
            emit(g, ZWGSL_OP_SWIZ, vi, vreg, 0, swz1((uint32_t)i));
            emit(g, ZWGSL_OP_MUL, t, cols[i], splat(g, vi), 0);
            emit(g, ZWGSL_OP_ADD, acc, acc, t, 0);
        }
        return acc;
    }
}

/* componentwise binary: op ADD/SUB/MUL/DIV/MAX/MIN */
static struct gval bin_arith(struct gc *g, uint32_t op, struct gval *a,
                             struct gval *b) {
    struct gval r;
    int wa = ty_width(a->ty), wb = ty_width(b->ty), w;
    uint8_t ra = a->reg, rb = b->reg;
    int ty;
    if (ty_is_mat(a->ty) || ty_is_mat(b->ty)) {
        gerr(g, -ZD_EINVAL);
        val_scalar(&r, TY_FLOAT, 0);
        return r;
    }
    w = wa > wb ? wa : wb;
    ty = ty_vec_of(a->ty >= TY_INT && b->ty >= TY_INT ? TY_INT : TY_FLOAT, w);
    if (wa == 1 && w > 1)
        ra = splat(g, a->reg);
    if (wb == 1 && w > 1)
        rb = splat(g, b->reg);
    {
        uint8_t d = alloc_temp(g);
        emit(g, op, d, ra, rb, 0);
        val_scalar(&r, ty, d);
    }
    return r;
}

static struct gval mat_scale(struct gc *g, struct gval *m, struct gval *s,
                             uint32_t op) {
    struct gval r;
    int d = m->dim, i;
    val_scalar(&r, m->ty, 0);
    r.dim = (uint8_t)d;
    r.unif = -1;
    for (i = 0; i < d; ++i) {
        uint8_t t = alloc_temp(g);
        uint8_t sb = ty_width(s->ty) == 1 ? s->reg : s->reg;
        emit(g, op, t, m->col[i], splat(g, sb), 0);
        r.col[i] = t;
    }
    return r;
}

static struct gval mat_mul(struct gc *g, struct gval *a, struct gval *b) {
    /* a*b matrix product: col_j = A * B.col_j */
    struct gval r;
    int d = a->dim, i;
    val_scalar(&r, a->ty, 0);
    r.dim = (uint8_t)d;
    r.unif = -1;
    for (i = 0; i < d; ++i) {
        r.col[i] = matvec(g, a->col, d, b->col[i], a->unif);
    }
    return r;
}

/* comparison -> bool scalar.  rel: 0 '<' 1 '==' 2 '<=' 3 '>' 4 '>=' 5 '!=' */
static struct gval bin_cmp(struct gc *g, int rel, struct gval *a,
                           struct gval *b) {
    struct gval r;
    uint8_t d = alloc_temp(g);
    uint8_t ra = a->reg, rb = b->reg;
    int swap = rel == 3 || rel == 4;
    /* CMP imm: bit0 = eq, bit1 = less -> '=='=1, '<'=2, '<='=3 */
    int kind = rel == 1 ? 1 : ((rel == 2 || rel == 4) ? 3 : 2);
    if (ty_width(a->ty) == 1 && ty_width(b->ty) > 1)
        ra = splat(g, ra);
    if (ty_width(b->ty) == 1 && ty_width(a->ty) > 1)
        rb = splat(g, rb);
    if (swap) {
        uint8_t t = ra;
        ra = rb;
        rb = t;
    }
    if (ty_width(a->ty) > 1 || ty_width(b->ty) > 1) {
        /* vector compare: sum |d_i| against 0 (eq / ne only) */
        uint8_t t = alloc_temp(g);
        uint8_t s0 = alloc_temp(g), s1 = alloc_temp(g);
        emit(g, ZWGSL_OP_SUB, t, ra, rb, 0);
        emit(g, ZWGSL_OP_ABS, t, t, 0, 0);
        emit(g, ZWGSL_OP_SWIZ, s0, t, 0, swz1(0));
        emit(g, ZWGSL_OP_SWIZ, s1, t, 0, swz1(1));
        emit(g, ZWGSL_OP_ADD, s0, s0, s1, 0);
        emit(g, ZWGSL_OP_SWIZ, s1, t, 0, swz1(2));
        emit(g, ZWGSL_OP_ADD, s0, s0, s1, 0);
        emit(g, ZWGSL_OP_SWIZ, s1, t, 0, swz1(3));
        emit(g, ZWGSL_OP_ADD, s0, s0, s1, 0);
        if (rel == 1) /* == : sum == 0 */
            emit(g, ZWGSL_OP_CMP, d, s0, lit(g, 0.0f), 1u);
        else /* != : 0 < sum */
            emit(g, ZWGSL_OP_CMP, d, lit(g, 0.0f), s0, 0u);
    } else if (rel == 5) {
        /* scalar != : (a<b) + (b<a) */
        uint8_t t1 = alloc_temp(g), t2 = alloc_temp(g);
        emit(g, ZWGSL_OP_CMP, t1, ra, rb, 0u);
        emit(g, ZWGSL_OP_CMP, t2, rb, ra, 0u);
        emit(g, ZWGSL_OP_ADD, d, t1, t2, 0);
    } else {
        emit(g, ZWGSL_OP_CMP, d, ra, rb, (uint32_t)kind);
    }
    val_scalar(&r, TY_BOOL, d);
    return r;
}

struct fninfo {
    char name[24];
    int ret_ty;
    int nparams;
    char pname[6][24];
    int pty[6];
    uint32_t body_pos;
};
static const struct fninfo *fn_find(const char *name);
static struct gval inline_call(struct gc *g, const struct fninfo *f,
                               struct gval *args, int nargs);
static struct gval builtin_call(struct gc *g, const char *name,
                                struct gval *args, int nargs,
                                int *handled);

/* primary expression */
static struct gval parse_primary(struct gc *g) {
    struct gval v;
    val_scalar(&v, TY_FLOAT, 0);
    if (g->l.t.kind == 2) {
        v.reg = lit(g, (float)g->l.t.num);
        lex_next(&g->l);
        return v;
    }
    if (tok_punct(&g->l, '(')) {
        lex_next(&g->l);
        v = parse_expr(g);
        if (!tok_punct(&g->l, ')'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        return v;
    }
    if (g->l.t.kind == 1) {
        char name[32];
        uint32_t i = 0;
        while (g->l.t.text[i] && i < 31) {
            name[i] = g->l.t.text[i];
            i++;
        }
        name[i] = 0;
        lex_next(&g->l);
        /* constructor types */
        {
            int ctor = 0, cty = TY_VOID;
            if (zd_str_equal(name, "float"))
                ctor = 1, cty = TY_FLOAT;
            else if (zd_str_equal(name, "int"))
                ctor = 1, cty = TY_INT;
            else if (zd_str_equal(name, "bool"))
                ctor = 1, cty = TY_BOOL;
            else if (zd_str_equal(name, "vec2"))
                ctor = 1, cty = TY_VEC2;
            else if (zd_str_equal(name, "vec3"))
                ctor = 1, cty = TY_VEC3;
            else if (zd_str_equal(name, "vec4"))
                ctor = 1, cty = TY_VEC4;
            else if (zd_str_equal(name, "ivec2"))
                ctor = 1, cty = TY_IVEC2;
            else if (zd_str_equal(name, "ivec3"))
                ctor = 1, cty = TY_IVEC3;
            else if (zd_str_equal(name, "ivec4"))
                ctor = 1, cty = TY_IVEC4;
            else if (zd_str_equal(name, "bvec2"))
                ctor = 1, cty = TY_BVEC2;
            else if (zd_str_equal(name, "bvec3"))
                ctor = 1, cty = TY_BVEC3;
            else if (zd_str_equal(name, "bvec4"))
                ctor = 1, cty = TY_BVEC4;
            else if (zd_str_equal(name, "mat2"))
                ctor = 2, cty = TY_MAT2;
            else if (zd_str_equal(name, "mat3"))
                ctor = 2, cty = TY_MAT3;
            else if (zd_str_equal(name, "mat4"))
                ctor = 2, cty = TY_MAT4;
            if (ctor) {
                struct gval args[16];
                int nargs = 0, w, k;
                if (!tok_punct(&g->l, '(')) {
                    gerr(g, -ZD_EINVAL);
                    return v;
                }
                lex_next(&g->l);
                while (!tok_punct(&g->l, ')') && g->l.t.kind && nargs < 16) {
                    args[nargs++] = parse_assign(g);
                    if (tok_punct(&g->l, ','))
                        lex_next(&g->l);
                    else
                        break;
                }
                if (!tok_punct(&g->l, ')'))
                    gerr(g, -ZD_EINVAL);
                else
                    lex_next(&g->l);
                if (ctor == 2) {
                    /* matrix constructor */
                    struct gval r;
                    int dim = ty_mat_dim(cty), cc, kk;
                    val_scalar(&r, cty, 0);
                    r.dim = (uint8_t)dim;
                    r.unif = -1;
                    if (nargs == 1 && ty_is_mat(args[0].ty)) {
                        int sd = args[0].dim;
                        for (cc = 0; cc < dim; ++cc) {
                            uint8_t t = alloc_temp(g);
                            emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
                            for (kk = 0; kk < dim; ++kk) {
                                uint8_t e;
                                if (cc < sd && kk < sd) {
                                    e = alloc_temp(g);
                                    emit(g, ZWGSL_OP_SWIZ, e,
                                         args[0].col[cc], 0,
                                         swz1((uint32_t)kk));
                                } else {
                                    e = lit(g, kk == cc ? 1.0f : 0.0f);
                                }
                                emit(g, ZWGSL_OP_INS, t, t, e,
                                     (uint32_t)kk);
                            }
                            r.col[cc] = t;
                        }
                        return r;
                    }
                    if (nargs == 1 && !ty_is_mat(args[0].ty)) {
                        /* diagonal from scalar or vector */
                        for (cc = 0; cc < dim; ++cc) {
                            uint8_t t = alloc_temp(g);
                            emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
                            for (kk = 0; kk < dim; ++kk) {
                                uint8_t e;
                                if (kk == cc) {
                                    if (ty_width(args[0].ty) == 1) {
                                        e = args[0].reg;
                                    } else {
                                        e = alloc_temp(g);
                                        emit(g, ZWGSL_OP_SWIZ, e,
                                             args[0].reg, 0,
                                             swz1((uint32_t)cc));
                                    }
                                } else {
                                    e = lit(g, 0.0f);
                                }
                                emit(g, ZWGSL_OP_INS, t, t, e,
                                     (uint32_t)kk);
                            }
                            r.col[cc] = t;
                        }
                        return r;
                    }
                    /* column-major component list */
                    {
                        int ai = 0, lane = 0;
                        for (cc = 0; cc < dim; ++cc) {
                            uint8_t t = alloc_temp(g);
                            emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
                            for (kk = 0; kk < dim; ++kk) {
                                uint8_t e;
                                if (ai < nargs) {
                                    int aw = ty_width(args[ai].ty);
                                    if (aw == 1) {
                                        e = args[ai].reg;
                                        ai++;
                                    } else {
                                        e = alloc_temp(g);
                                        emit(g, ZWGSL_OP_SWIZ, e,
                                             args[ai].reg, 0,
                                             swz1((uint32_t)lane));
                                        lane++;
                                        if (lane >= aw) {
                                            ai++;
                                            lane = 0;
                                        }
                                    }
                                } else {
                                    e = lit(g, kk == cc ? 1.0f : 0.0f);
                                }
                                emit(g, ZWGSL_OP_INS, t, t, e,
                                     (uint32_t)kk);
                            }
                            r.col[cc] = t;
                        }
                        return r;
                    }
                }
                w = ty_width(cty);
                if (nargs == 0) {
                    uint8_t t = alloc_temp(g);
                    emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
                    val_scalar(&v, cty, t);
                    return v;
                }
                if (nargs == 1 && ty_width(args[0].ty) == 1 && w > 1) {
                    uint8_t t = splat(g, args[0].reg);
                    val_scalar(&v, cty, t);
                    return v;
                }
                {
                    uint8_t srcs[16];
                    int nsrc = 0, ai;
                    for (ai = 0; ai < nargs && nsrc < 16; ++ai) {
                        int aw = ty_width(args[ai].ty);
                        if (aw == 1) {
                            srcs[nsrc++] = args[ai].reg;
                        } else {
                            int k2;
                            for (k2 = 0; k2 < aw && nsrc < 16; ++k2) {
                                uint8_t x = alloc_temp(g);
                                emit(g, ZWGSL_OP_SWIZ, x, args[ai].reg, 0,
                                     swz1((uint32_t)k2));
                                srcs[nsrc++] = x;
                            }
                        }
                    }
                    {
                        uint8_t t = alloc_temp(g);
                        emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
                        for (k = 0; k < w; ++k) {
                            uint8_t lr = k < nsrc ? srcs[k]
                                                  : lit(g, 0.0f);
                            emit(g, ZWGSL_OP_INS, t, t, lr, (uint32_t)k);
                        }
                        val_scalar(&v, cty, t);
                        return v;
                    }
                }
            }
        }
        /* function / builtin call */
        if (tok_punct(&g->l, '(')) {
            struct gval args[8];
            int nargs = 0, handled = 0;
            lex_next(&g->l);
            while (!tok_punct(&g->l, ')') && g->l.t.kind && nargs < 8) {
                args[nargs++] = parse_assign(g);
                if (tok_punct(&g->l, ','))
                    lex_next(&g->l);
                else
                    break;
            }
            if (!tok_punct(&g->l, ')'))
                gerr(g, -ZD_EINVAL);
            else
                lex_next(&g->l);
            v = builtin_call(g, name, args, nargs, &handled);
            if (handled)
                return v;
            /* user function: inline expansion */
            {
                const struct fninfo *f = fn_find(name);
                if (!f) {
                    gerr(g, -ZD_ENOENT);
                    return v;
                }
                return inline_call(g, f, args, nargs);
            }
        }
        /* variable */
        {
            struct gsym *s = sym_find(g, name);
            if (!s) {
                gerr(g, -ZD_ENOENT);
                return v;
            }
            return load_sym(g, s);
        }
    }
    gerr(g, -ZD_EINVAL);
    lex_next(&g->l);
    return v;
}

/* postfix: swizzle / ++ / -- / matrix column [i] */
static struct gval parse_postfix(struct gc *g) {
    struct gval v = parse_primary(g);
    for (;;) {
        if (tok_punct(&g->l, '[')) {
            int idx;
            struct gval r;
            lex_next(&g->l);
            if (g->l.t.kind != 2) {
                gerr(g, -ZD_EINVAL);
                return v;
            }
            idx = (int)g->l.t.num;
            lex_next(&g->l);
            if (!tok_punct(&g->l, ']')) {
                gerr(g, -ZD_EINVAL);
                return v;
            }
            lex_next(&g->l);
            if (!ty_is_mat(v.ty) || idx < 0 || idx >= ty_mat_dim(v.ty)) {
                gerr(g, -ZD_EINVAL);
                return v;
            }
            val_scalar(&r, ty_vec_of(TY_FLOAT, ty_mat_dim(v.ty)),
                       v.col[idx]);
            if (v.sym && v.is_lval) {
                r.is_lval = 1;
                r.sym = v.sym;
                r.colidx = (uint8_t)idx;
            }
            return r;
        }
        if (tok_punct(&g->l, '.')) {
            lex_next(&g->l);
            if (g->l.t.kind == 1) {
                char set[8];
                int i = 0, n = 0, swz[4];
                while (g->l.t.text[i] && i < 7) {
                    set[i] = g->l.t.text[i];
                    i++;
                }
                set[i] = 0;
                i = 0;
                while (set[i] && n < 4) {
                    int c = set[i] == 'x' || set[i] == 'r'   ? 0
                            : set[i] == 'y' || set[i] == 'g' ? 1
                            : set[i] == 'z' || set[i] == 'b' ? 2
                                                             : 3;
                    swz[n++] = c;
                    i++;
                }
                lex_next(&g->l);
                if (ty_is_mat(v.ty)) {
                    /* matrix column access m[i] handled by postfix [ ] */
                    gerr(g, -ZD_EINVAL);
                    return v;
                }
                {
                    struct gval r;
                    uint8_t t = alloc_temp(g);
                    uint32_t imm = (uint32_t)n;
                    int k;
                    for (k = 0; k < n; ++k)
                        imm |= (uint32_t)swz[k] << (8 + 2 * k);
                    emit(g, ZWGSL_OP_SWIZ, t, v.reg, 0, imm);
                    val_scalar(&r, ty_vec_of(v.ty, n), t);
                    if (v.is_lval && v.sym) {
                        r.is_lval = 1;
                        r.sym = v.sym;
                        for (k = 0; k < 4; ++k)
                            r.swz[k] = k < n ? (uint8_t)swz[k] : 255;
                    }
                    return r;
                }
            }
        } else if (tok_punct2(&g->l, '+', '+') ||
                   tok_punct2(&g->l, '-', '-')) {
            int dec = tok_punct2(&g->l, '-', '-');
            uint32_t op = dec ? ZWGSL_OP_SUB : ZWGSL_OP_ADD;
            struct gval r;
            uint8_t one = lit(g, 1.0f);
            uint8_t nv;
            lex_next(&g->l);
            if (!v.is_lval) {
                gerr(g, -ZD_EINVAL);
                return v;
            }
            nv = alloc_temp(g);
            if (v.sym && v.sym->storage == ST_LOCAL && !v.swz[0] &&
                v.swz[0] != 0) {
                /* full var */
            }
            if (v.sym && v.sym->storage == ST_LOCAL && v.swz[0] == 255) {
                emit(g, op, nv, v.sym->reg, splat(g, one), 0);
                emit(g, ZWGSL_OP_MOV, v.sym->reg, nv, 0, 0);
                val_scalar(&r, v.ty, v.sym->reg);
                r.is_lval = 1;
                r.sym = v.sym;
                return r;
            }
            {
                /* swizzle/postfix on component */
                uint8_t t = alloc_temp(g);
                emit(g, op, t, v.reg, splat(g, one), 0);
                {
                    struct gval r;
                    val_scalar(&r, v.ty, t);
                    return r;
                }
            }
        } else {
            return v;
        }
    }
}

static struct gval parse_unary(struct gc *g) {
    if (tok_punct(&g->l, '-') || tok_punct(&g->l, '+') ||
        tok_punct(&g->l, '!')) {
        char op = g->l.t.punct;
        struct gval a;
        lex_next(&g->l);
        a = parse_unary(g);
        if (op == '+')
            return a;
        if (op == '!') {
            uint8_t t = alloc_temp(g);
            struct gval r;
            /* !x = 1 - x (bool 0/1) */
            emit(g, ZWGSL_OP_SUB, t, lit(g, 1.0f), a.reg, 0);
            val_scalar(&r, TY_BOOL, t);
            return r;
        }
        {
            uint8_t t = alloc_temp(g);
            struct gval r;
            emit(g, ZWGSL_OP_NEG, t, a.reg, 0, 0);
            val_scalar(&r, a.ty, t);
            return r;
        }
    }
    return parse_postfix(g);
}

static struct gval parse_mul(struct gc *g) {
    struct gval a = parse_unary(g);
    for (;;) {
        uint32_t op;
        struct gval b, r;
        if (tok_punct(&g->l, '*'))
            op = ZWGSL_OP_MUL;
        else if (tok_punct(&g->l, '/'))
            op = ZWGSL_OP_DIV;
        else
            return a;
        lex_next(&g->l);
        b = parse_unary(g);
        if (ty_is_mat(a.ty) && ty_is_mat(b.ty)) {
            a = mat_mul(g, &a, &b);
            continue;
        }
        if (ty_is_mat(a.ty) && !ty_is_mat(b.ty)) {
            int d = a.dim;
            if (ty_width(b.ty) == 1) {
                a = mat_scale(g, &a, &b, op);
            } else {
                a.reg = matvec(g, a.col, d, vecreg(g, &b), a.unif);
                a.ty = b.ty;
                a.dim = 0;
                a.unif = -1;
            }
            continue;
        }
        if (ty_is_mat(b.ty) && !ty_is_mat(a.ty)) {
            /* v * M: row-vector * matrix = M^T * v: cols become rows */
            int d = b.dim, i;
            uint8_t cols[4];
            struct gval v = a;
            for (i = 0; i < d; ++i) {
                /* row i of M = gather lane i of each column */
                uint8_t t = alloc_temp(g);
                uint8_t z = alloc_temp(g);
                int k;
                emit(g, ZWGSL_OP_NOP, z, 0, 0, 0x7e000000u);
                for (k = 0; k < d; ++k) {
                    uint8_t e = alloc_temp(g);
                    emit(g, ZWGSL_OP_SWIZ, e, b.col[k], 0,
                         swz1((uint32_t)i));
                    emit(g, ZWGSL_OP_INS, z, z, e, (uint32_t)k);
                }
                cols[i] = z;
                (void)t;
            }
            a.reg = matvec(g, cols, d, vecreg(g, &v), -1);
            a.ty = v.ty;
            continue;
        }
        r = bin_arith(g, op, &a, &b);
        a = r;
    }
}

static struct gval parse_add(struct gc *g) {
    struct gval a = parse_mul(g);
    for (;;) {
        uint32_t op;
        struct gval b;
        if (tok_punct(&g->l, '+'))
            op = ZWGSL_OP_ADD;
        else if (tok_punct(&g->l, '-'))
            op = ZWGSL_OP_SUB;
        else
            return a;
        lex_next(&g->l);
        b = parse_mul(g);
        if (ty_is_mat(a.ty) || ty_is_mat(b.ty)) {
            /* componentwise matrix add via columns */
            if (ty_is_mat(a.ty) && ty_is_mat(b.ty) && a.dim == b.dim) {
                int d = a.dim, i;
                struct gval r;
                val_scalar(&r, a.ty, 0);
                r.dim = (uint8_t)d;
                r.unif = -1;
                for (i = 0; i < d; ++i) {
                    uint8_t t = alloc_temp(g);
                    emit(g, op, t, a.col[i], b.col[i], 0);
                    r.col[i] = t;
                }
                a = r;
                continue;
            }
            gerr(g, -ZD_EINVAL);
            return a;
        }
        a = bin_arith(g, op, &a, &b);
    }
}

static struct gval parse_rel(struct gc *g) {
    struct gval a = parse_add(g);
    for (;;) {
        int rel;
        struct gval b;
        if (tok_punct2(&g->l, '<', '='))
            rel = 2;
        else if (tok_punct2(&g->l, '>', '='))
            rel = 4;
        else if (tok_punct(&g->l, '<'))
            rel = 0;
        else if (tok_punct(&g->l, '>'))
            rel = 3;
        else
            return a;
        lex_next(&g->l);
        b = parse_add(g);
        a = bin_cmp(g, rel, &a, &b);
    }
}

static struct gval parse_eq(struct gc *g) {
    struct gval a = parse_rel(g);
    for (;;) {
        int eq;
        struct gval b;
        if (tok_punct2(&g->l, '=', '='))
            eq = 1;
        else if (tok_punct2(&g->l, '!', '='))
            eq = 0;
        else
            return a;
        lex_next(&g->l);
        b = parse_rel(g);
        a = bin_cmp(g, eq ? 1 : 5, &a, &b);
    }
}

static struct gval parse_and(struct gc *g) {
    struct gval a = parse_eq(g);
    while (tok_punct2(&g->l, '&', '&')) {
        struct gval b;
        lex_next(&g->l);
        b = parse_eq(g);
        {
            uint8_t t = alloc_temp(g);
            emit(g, ZWGSL_OP_MIN, t, a.reg, b.reg, 0);
            val_scalar(&a, TY_BOOL, t);
        }
    }
    return a;
}

static struct gval parse_or(struct gc *g) {
    struct gval a = parse_and(g);
    while (tok_punct2(&g->l, '|', '|')) {
        struct gval b;
        lex_next(&g->l);
        b = parse_and(g);
        {
            uint8_t t = alloc_temp(g);
            emit(g, ZWGSL_OP_MAX, t, a.reg, b.reg, 0);
            val_scalar(&a, TY_BOOL, t);
        }
    }
    return a;
}

static struct gval parse_ternary(struct gc *g) {
    struct gval c = parse_or(g);
    if (tok_punct(&g->l, '?')) {
        struct gval a, b;
        uint32_t jz, jmp;
        struct gval r;
        lex_next(&g->l);
        a = parse_assign(g);
        if (!tok_punct(&g->l, ':'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        b = parse_assign(g);
        r = a;
        /* result reg */
        {
            uint8_t d = alloc_temp(g);
            jz = g->ir->used;
            emit(g, ZWGSL_OP_JZ, 0, c.reg, 0, 0);
            /* then */
            if (ty_is_mat(a.ty)) {
                int dd = a.dim, i;
                val_scalar(&r, a.ty, 0);
                r.dim = (uint8_t)dd;
                r.unif = -1;
                for (i = 0; i < dd; ++i) {
                    emit(g, ZWGSL_OP_MOV, d, a.col[i], 0, 0);
                    r.col[i] = d;
                    d = alloc_temp(g);
                }
            } else {
                emit(g, ZWGSL_OP_MOV, d, a.reg, 0, 0);
                val_scalar(&r, a.ty, d);
            }
            jmp = g->ir->used;
            emit(g, ZWGSL_OP_JMP, 0, 0, 0, 0);
            g->ir->ops[jz].imm = g->ir->used;
            if (ty_is_mat(b.ty)) {
                int dd = b.dim, i;
                for (i = 0; i < dd; ++i)
                    emit(g, ZWGSL_OP_MOV, r.col[i], b.col[i], 0, 0);
            } else {
                emit(g, ZWGSL_OP_MOV, r.reg, b.reg, 0, 0);
            }
            g->ir->ops[jmp].imm = g->ir->used;
        }
        return r;
    }
    return c;
}

/* store a value into an lvalue (supports swizzle lvalues; out vars have
 * a shadow register that accumulates the value) */
static void store_lval(struct gc *g, struct gval *lv, struct gval *rv) {
    if (!lv->sym) {
        gerr(g, -ZD_EINVAL);
        return;
    }
    if (lv->sym->storage == ST_UNIF || lv->sym->storage == ST_ATTR ||
        lv->sym->storage == ST_VIN || lv->sym->storage == ST_CONST) {
        gerr(g, -ZD_EINVAL);
        return;
    }
    if (lv->colidx != 255) {
        /* matrix column store: m[i] = v -> col reg = sym->reg + i */
        uint8_t src = rv->reg;
        if (ty_width(rv->ty) == 1)
            src = splat(g, rv->reg);
        emit(g, ZWGSL_OP_MOV, (uint8_t)(lv->sym->reg + lv->colidx), src, 0,
             0);
        return;
    }
    if (lv->swz[0] != 255) {
        int n = 0, k;
        while (n < 4 && lv->swz[n] != 255)
            n++;
        for (k = 0; k < n; ++k) {
            uint8_t lr;
            if (ty_width(rv->ty) == 1)
                lr = rv->reg;
            else {
                lr = alloc_temp(g);
                emit(g, ZWGSL_OP_SWIZ, lr, rv->reg, 0, swz1((uint32_t)k));
            }
            emit(g, ZWGSL_OP_INS, lv->sym->reg, lv->sym->reg, lr,
                 lv->swz[k]);
        }
    } else {
        uint8_t src = rv->reg;
        if (ty_width(rv->ty) == 1 && ty_width(lv->ty) > 1)
            src = splat(g, rv->reg);
        emit(g, ZWGSL_OP_MOV, lv->sym->reg, src, 0, 0);
    }
    if (lv->sym->storage == ST_VOUT)
        emit(g, ZWGSL_OP_STORE_VARY, 0, lv->sym->reg, 0, lv->sym->slot);
    else if (lv->sym->storage == ST_FRAG)
        emit(g, ZWGSL_OP_STORE_FRAG, 0, lv->sym->reg, 0, 0);
}

static struct gval parse_assign(struct gc *g) {
    struct gval a = parse_ternary(g);
    if (tok_punct(&g->l, '=') || tok_punct2(&g->l, '+', '=') ||
        tok_punct2(&g->l, '-', '=') || tok_punct2(&g->l, '*', '=') ||
        tok_punct2(&g->l, '/', '=')) {
        char op = g->l.t.punct;
        int compound = g->l.t.punct2 == '=';
        struct gval b, r;
        lex_next(&g->l);
        b = parse_assign(g);
        if (compound && op != '=') {
            uint32_t bop = op == '+'   ? ZWGSL_OP_ADD
                           : op == '-' ? ZWGSL_OP_SUB
                           : op == '*' ? ZWGSL_OP_MUL
                                       : ZWGSL_OP_DIV;
            if (ty_is_mat(a.ty)) {
                struct gval m = a;
                b = mat_scale(g, &m, &b, bop);
            } else {
                b = bin_arith(g, bop, &a, &b);
            }
        }
        store_lval(g, &a, &b);
        /* gl_Position special (VS): mirror to clip position */
        if (a.sym && a.sym->storage == ST_LOCAL &&
            zd_str_equal(a.sym->name, "gl_Position")) {
            emit(g, ZWGSL_OP_STORE_POS, 0, a.sym->reg, 0, 0);
        }
        r = b;
        r.is_lval = 1;
        r.sym = a.sym;
        return r;
    }
    return a;
}

static struct gval parse_expr(struct gc *g) { return parse_assign(g); }

/* ========================= builtin functions ========================= */

static struct gval u1(struct gc *g, uint32_t op, struct gval *a, int ty) {
    struct gval r;
    uint8_t d = alloc_temp(g);
    emit(g, op, d, ty_width(a->ty) == 1 ? a->reg : a->reg, 0, 0);
    val_scalar(&r, ty, d);
    return r;
}

static struct gval u2(struct gc *g, uint32_t op, struct gval *a,
                      struct gval *b, int ty) {
    struct gval r;
    uint8_t d = alloc_temp(g);
    emit(g, op, d, a->reg, b->reg, 0);
    val_scalar(&r, ty, d);
    return r;
}

static struct gval u3imm(struct gc *g, uint32_t op, struct gval *a,
                         struct gval *b, struct gval *c, int ty) {
    struct gval r;
    uint8_t d = alloc_temp(g);
    emit(g, op, d, a->reg, b->reg, c->reg);
    val_scalar(&r, ty, d);
    return r;
}

static struct gval builtin_call(struct gc *g, const char *name,
                                struct gval *args, int nargs,
                                int *handled) {
    struct gval r;
    val_scalar(&r, TY_FLOAT, 0);
    *handled = 1;
    if (nargs == 0 && !zd_str_equal(name, "dFdx") ) {
        /* constructors handled elsewhere */
    }
    /* vector-ish results preserve arg type width */
#define T1 (ty_vec_of(args[0].ty, ty_width(args[0].ty)))
    if (zd_str_equal(name, "radians") && nargs == 1)
        return u1(g, ZWGSL_OP_RADIANS, &args[0], T1);
    if (zd_str_equal(name, "degrees") && nargs == 1)
        return u1(g, ZWGSL_OP_DEGREES, &args[0], T1);
    if (zd_str_equal(name, "sin") && nargs == 1)
        return u1(g, ZWGSL_OP_SIN, &args[0], T1);
    if (zd_str_equal(name, "cos") && nargs == 1)
        return u1(g, ZWGSL_OP_COS, &args[0], T1);
    if (zd_str_equal(name, "tan") && nargs == 1)
        return u1(g, ZWGSL_OP_TAN, &args[0], T1);
    if (zd_str_equal(name, "asin") && nargs == 1)
        return u1(g, ZWGSL_OP_ASIN, &args[0], T1);
    if (zd_str_equal(name, "acos") && nargs == 1)
        return u1(g, ZWGSL_OP_ACOS, &args[0], T1);
    if (zd_str_equal(name, "atan") && nargs == 1)
        return u1(g, ZWGSL_OP_ATAN, &args[0], T1);
    if (zd_str_equal(name, "atan") && nargs == 2)
        return u2(g, ZWGSL_OP_ATAN2, &args[0], &args[1], T1);
    if (zd_str_equal(name, "pow") && nargs == 2)
        return u2(g, ZWGSL_OP_POW, &args[0], &args[1], T1);
    if (zd_str_equal(name, "exp") && nargs == 1)
        return u1(g, ZWGSL_OP_EXP, &args[0], T1);
    if (zd_str_equal(name, "log") && nargs == 1)
        return u1(g, ZWGSL_OP_LOG, &args[0], T1);
    if (zd_str_equal(name, "exp2") && nargs == 1)
        return u1(g, ZWGSL_OP_EXP2, &args[0], T1);
    if (zd_str_equal(name, "log2") && nargs == 1)
        return u1(g, ZWGSL_OP_LOG2, &args[0], T1);
    if (zd_str_equal(name, "sqrt") && nargs == 1)
        return u1(g, ZWGSL_OP_SQRT, &args[0], T1);
    if (zd_str_equal(name, "inversesqrt") && nargs == 1)
        return u1(g, ZWGSL_OP_INVERSESQRT, &args[0], T1);
    if (zd_str_equal(name, "abs") && nargs == 1)
        return u1(g, ZWGSL_OP_ABS, &args[0], T1);
    if (zd_str_equal(name, "sign") && nargs == 1)
        return u1(g, ZWGSL_OP_SIGN, &args[0], T1);
    if (zd_str_equal(name, "floor") && nargs == 1)
        return u1(g, ZWGSL_OP_FLOOR, &args[0], T1);
    if (zd_str_equal(name, "ceil") && nargs == 1)
        return u1(g, ZWGSL_OP_CEIL, &args[0], T1);
    if (zd_str_equal(name, "fract") && nargs == 1)
        return u1(g, ZWGSL_OP_FRACT, &args[0], T1);
    if (zd_str_equal(name, "mod") && nargs == 2)
        return u2(g, ZWGSL_OP_MOD, &args[0], &args[1], T1);
    if (zd_str_equal(name, "min") && nargs == 2)
        return u2(g, ZWGSL_OP_MIN, &args[0], &args[1], T1);
    if (zd_str_equal(name, "max") && nargs == 2)
        return u2(g, ZWGSL_OP_MAX, &args[0], &args[1], T1);
    if (zd_str_equal(name, "clamp") && nargs == 3)
        return u3imm(g, ZWGSL_OP_CLAMP, &args[0], &args[1], &args[2], T1);
    if (zd_str_equal(name, "mix") && nargs == 3)
        return u3imm(g, ZWGSL_OP_MIX, &args[0], &args[1], &args[2], T1);
    if (zd_str_equal(name, "step") && nargs == 2)
        return u2(g, ZWGSL_OP_STEP, &args[0], &args[1], T1);
    if (zd_str_equal(name, "smoothstep") && nargs == 3)
        return u3imm(g, ZWGSL_OP_SMOOTHSTEP, &args[0], &args[1], &args[2],
                     T1);
    if (zd_str_equal(name, "length") && nargs == 1) {
        struct gval z;
        val_scalar(&z, TY_FLOAT, lit(g, 0.0f));
        return u1(g, ZWGSL_OP_LEN, &args[0], TY_FLOAT);
    }
    if (zd_str_equal(name, "distance") && nargs == 2)
        return u2(g, ZWGSL_OP_DISTANCE, &args[0], &args[1], TY_FLOAT);
    if (zd_str_equal(name, "dot") && nargs == 2)
        return u2(g, ZWGSL_OP_DOT, &args[0], &args[1], TY_FLOAT);
    if (zd_str_equal(name, "cross") && nargs == 2)
        return u2(g, ZWGSL_OP_CROSS, &args[0], &args[1], TY_VEC3);
    if (zd_str_equal(name, "normalize") && nargs == 1)
        return u1(g, ZWGSL_OP_NORM, &args[0], T1);
    if (zd_str_equal(name, "reflect") && nargs == 2)
        return u2(g, ZWGSL_OP_REFLECT, &args[0], &args[1], T1);
    if (zd_str_equal(name, "refract") && nargs == 3)
        return u3imm(g, ZWGSL_OP_REFRACT, &args[0], &args[1], &args[2], T1);
    if (zd_str_equal(name, "texture") && nargs == 2) {
        struct gval d;
        uint8_t t = alloc_temp(g);
        emit(g, ZWGSL_OP_TEX, t, args[1].reg, 0, 0);
        val_scalar(&d, TY_VEC4, t);
        return d;
    }
    if (zd_str_equal(name, "texture") && nargs == 3) {
        struct gval d;
        uint8_t t = alloc_temp(g);
        emit(g, ZWGSL_OP_TEXBIAS, t, args[1].reg, 0, args[2].reg);
        val_scalar(&d, TY_VEC4, t);
        return d;
    }
    if (zd_str_equal(name, "textureLod") && nargs == 3) {
        struct gval d;
        uint8_t t = alloc_temp(g);
        emit(g, ZWGSL_OP_TEXLOD, t, args[1].reg, 0, 0);
        val_scalar(&d, TY_VEC4, t);
        return d;
    }
    if ((zd_str_equal(name, "float") || zd_str_equal(name, "int")) &&
        nargs == 1) {
        r = args[0];
        r.ty = zd_str_equal(name, "float") ? TY_FLOAT : TY_INT;
        return r;
    }
#undef T1
    *handled = 0;
    return r;
}

/* ========================= statements ========================= */

static void parse_block(struct gc *g);

static int type_from_kw(struct gc *g, int *ty) {
    if (tok_kw(&g->l, "float"))
        *ty = TY_FLOAT;
    else if (tok_kw(&g->l, "vec2"))
        *ty = TY_VEC2;
    else if (tok_kw(&g->l, "vec3"))
        *ty = TY_VEC3;
    else if (tok_kw(&g->l, "vec4"))
        *ty = TY_VEC4;
    else if (tok_kw(&g->l, "int"))
        *ty = TY_INT;
    else if (tok_kw(&g->l, "ivec2"))
        *ty = TY_IVEC2;
    else if (tok_kw(&g->l, "ivec3"))
        *ty = TY_IVEC3;
    else if (tok_kw(&g->l, "ivec4"))
        *ty = TY_IVEC4;
    else if (tok_kw(&g->l, "bool"))
        *ty = TY_BOOL;
    else if (tok_kw(&g->l, "bvec2"))
        *ty = TY_BVEC2;
    else if (tok_kw(&g->l, "bvec3"))
        *ty = TY_BVEC3;
    else if (tok_kw(&g->l, "bvec4"))
        *ty = TY_BVEC4;
    else if (tok_kw(&g->l, "mat2"))
        *ty = TY_MAT2;
    else if (tok_kw(&g->l, "mat3"))
        *ty = TY_MAT3;
    else if (tok_kw(&g->l, "mat4"))
        *ty = TY_MAT4;
    else if (tok_kw(&g->l, "sampler2D"))
        *ty = TY_SAMPLER;
    else if (tok_kw(&g->l, "void"))
        *ty = TY_VOID;
    else
        return 0;
    return 1;
}

static void scope_push(struct gc *g) {
    if (g->nscopes < 8)
        g->scope_mark[g->nscopes++] = g->nsyms;
}
static void scope_pop(struct gc *g) {
    if (g->nscopes > 0) {
        g->nsyms = g->scope_mark[--g->nscopes];
        if (g->nsyms < 0)
            g->nsyms = 0;
    }
}

/* local variable declaration (with optional initializers) */
static void parse_decl(struct gc *g, int ty) {
    for (;;) {
        char name[32];
        uint32_t i = 0;
        struct gsym *s;
        if (g->l.t.kind != 1) {
            gerr(g, -ZD_EINVAL);
            return;
        }
        while (g->l.t.text[i] && i < 31) {
            name[i] = g->l.t.text[i];
            i++;
        }
        name[i] = 0;
        lex_next(&g->l);
        s = sym_add(g, name, ty);
        if (!s)
            return;
        if (ty_is_mat(ty)) {
            int d = ty_mat_dim(ty), i2;
            s->reg = 0;
            /* matrix locals: columns get dedicated regs via temp block:
             * allocate dim regs from the var area by extending varn */
            if (g->varn + d > ZWGSL_REGS - 4) {
                gerr(g, -ZD_EOVERFLOW);
                return;
            }
            for (i2 = 0; i2 < d; ++i2) {
                /* stash column regs in ccol as reg numbers via reg field
                 * + i (we use uoff as col base) */
            }
            s->reg = g->varn;
            g->varn = (uint8_t)(g->varn + d);
        } else {
            if (g->varn + 1 > ZWGSL_REGS - 4) {
                gerr(g, -ZD_EOVERFLOW);
                return;
            }
            s->reg = g->varn;
            g->varn++;
        }
        if (tok_punct(&g->l, '=')) {
            struct gval init;
            lex_next(&g->l);
            init = parse_assign(g);
            if (ty_is_mat(ty)) {
                int d = ty_mat_dim(ty), i2;
                for (i2 = 0; i2 < d; ++i2) {
                    uint8_t src = init.col[i2];
                    emit(g, ZWGSL_OP_MOV, (uint8_t)(s->reg + i2), src, 0,
                         0);
                }
            } else {
                uint8_t src = init.reg;
                if (ty_width(init.ty) == 1 && ty_width(ty) > 1)
                    src = splat(g, init.reg);
                emit(g, ZWGSL_OP_MOV, s->reg, src, 0, 0);
            }
        } else if (ty_is_mat(ty)) {
            /* identity init */
            int d = ty_mat_dim(ty), cc, kk;
            for (cc = 0; cc < d; ++cc) {
                uint8_t t = alloc_temp(g);
                emit(g, ZWGSL_OP_NOP, t, 0, 0, 0x7e000000u);
                for (kk = 0; kk < d; ++kk) {
                    uint8_t e = lit(g, kk == cc ? 1.0f : 0.0f);
                    emit(g, ZWGSL_OP_INS, t, t, e, (uint32_t)kk);
                }
                emit(g, ZWGSL_OP_MOV, (uint8_t)(s->reg + cc), t, 0, 0);
            }
        }
        if (tok_punct(&g->l, ','))
            lex_next(&g->l);
        else
            break;
    }
    if (!tok_punct(&g->l, ';'))
        gerr(g, -ZD_EINVAL);
    else
        lex_next(&g->l);
}

static void parse_statement(struct gc *g) {
    int ty;
    g->tused = 0;
    if (tok_punct(&g->l, '{')) {
        lex_next(&g->l);
        scope_push(g);
        while (!tok_punct(&g->l, '}') && g->l.t.kind && !g->err)
            parse_statement(g);
        if (tok_punct(&g->l, '}'))
            lex_next(&g->l);
        else
            gerr(g, -ZD_EINVAL);
        scope_pop(g);
        return;
    }
    if (tok_punct(&g->l, ';')) {
        lex_next(&g->l);
        return;
    }
    if (tok_kw(&g->l, "precision")) {
        /* skip to ';' */
        while (g->l.t.kind && !tok_punct(&g->l, ';'))
            lex_next(&g->l);
        if (tok_punct(&g->l, ';'))
            lex_next(&g->l);
        return;
    }
    if (tok_kw(&g->l, "const")) {
        struct gval cv;
        char name[32];
        uint32_t i;
        if (!type_from_kw(g, &ty)) {
            gerr(g, -ZD_EINVAL);
            return;
        }
        lex_next(&g->l);
        i = 0;
        while (g->l.t.text[i] && i < 31) {
            name[i] = g->l.t.text[i];
            i++;
        }
        name[i] = 0;
        lex_next(&g->l);
        if (!tok_punct(&g->l, '='))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        cv = parse_assign(g);
        {
            struct gsym *s = sym_add(g, name, ty);
            if (s) {
                s->storage = ST_CONST;
                if (ty_is_mat(ty)) {
                    /* const matrix: materialize columns into dedicated
                     * regs (runtime const via MOV) */
                    int d = ty_mat_dim(ty), i2;
                    s->reg = g->varn;
                    g->varn = (uint8_t)(g->varn + d);
                    for (i2 = 0; i2 < d; ++i2)
                        emit(g, ZWGSL_OP_MOV, (uint8_t)(s->reg + i2),
                             cv.col[i2], 0, 0);
                    s->storage = ST_LOCAL;
                } else if (ty_width(ty) == 1) {
                    s->cval[0] = 0; /* value in reg; keep as local */
                    s->reg = g->varn;
                    g->varn++;
                    emit(g, ZWGSL_OP_MOV, s->reg, cv.reg, 0, 0);
                    s->storage = ST_LOCAL;
                } else {
                    s->reg = g->varn;
                    g->varn++;
                    emit(g, ZWGSL_OP_MOV, s->reg, cv.reg, 0, 0);
                    s->storage = ST_LOCAL;
                }
            }
        }
        if (!tok_punct(&g->l, ';'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        return;
    }
    if (type_from_kw(g, &ty)) {
        lex_next(&g->l);
        parse_decl(g, ty);
        return;
    }
    if (tok_kw(&g->l, "return")) {
        lex_next(&g->l);
        if (!tok_punct(&g->l, ';')) {
            struct gval rv = parse_expr(g);
            (void)rv;
        }
        if (tok_punct(&g->l, ';'))
            lex_next(&g->l);
        emit(g, ZWGSL_OP_RET, 0, 0, 0, 0);
        return;
    }
    if (tok_kw(&g->l, "discard")) {
        lex_next(&g->l);
        if (tok_punct(&g->l, ';'))
            lex_next(&g->l);
        emit(g, ZWGSL_OP_RET, 0, 0, 0, 1);
        return;
    }
    if (tok_kw(&g->l, "break")) {
        lex_next(&g->l);
        if (tok_punct(&g->l, ';'))
            lex_next(&g->l);
        if (g->loop_lvl > 0 && g->nbreak[g->loop_lvl - 1] < 16) {
            uint32_t j = g->ir->used;
            emit(g, ZWGSL_OP_JMP, 0, 0, 0, 0);
            g->break_patch[g->loop_lvl - 1]
                          [g->nbreak[g->loop_lvl - 1]++] = j;
        }
        return;
    }
    if (tok_kw(&g->l, "continue")) {
        lex_next(&g->l);
        if (tok_punct(&g->l, ';'))
            lex_next(&g->l);
        if (g->loop_lvl > 0)
            emit(g, ZWGSL_OP_JMP, 0, 0, 0, g->cont_target[g->loop_lvl - 1]);
        return;
    }
    if (tok_kw(&g->l, "if")) {
        uint32_t jz, jmps[8], nj = 0;
        struct gval c;
        lex_next(&g->l);
        if (!tok_punct(&g->l, '('))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        c = parse_expr(g);
        if (!tok_punct(&g->l, ')'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        jz = g->ir->used;
        emit(g, ZWGSL_OP_JZ, 0, c.reg, 0, 0);
        parse_statement(g);
        if (tok_kw(&g->l, "else")) {
            jmps[nj++] = g->ir->used;
            emit(g, ZWGSL_OP_JMP, 0, 0, 0, 0);
        }
        g->ir->ops[jz].imm = g->ir->used;
        if (nj) {
            lex_next(&g->l);
            parse_statement(g);
            g->ir->ops[jmps[0]].imm = g->ir->used;
        }
        return;
    }
    if (tok_kw(&g->l, "while")) {
        uint32_t top = g->ir->used, jz;
        struct gval c;
        lex_next(&g->l);
        if (!tok_punct(&g->l, '('))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        g->tused = 0;
        c = parse_expr(g);
        if (!tok_punct(&g->l, ')'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        jz = g->ir->used;
        emit(g, ZWGSL_OP_JZ, 0, c.reg, 0, 0);
        if (g->loop_lvl < 2) {
            g->nbreak[g->loop_lvl] = 0;
            g->cont_target[g->loop_lvl] = top;
            g->loop_lvl++;
        }
        parse_statement(g);
        emit(g, ZWGSL_OP_JMP, 0, 0, 0, top);
        g->ir->ops[jz].imm = g->ir->used;
        if (g->loop_lvl > 0) {
            int li = --g->loop_lvl;
            int k;
            for (k = 0; k < g->nbreak[li]; ++k)
                g->ir->ops[g->break_patch[li][k]].imm = g->ir->used;
        }
        return;
    }
    if (tok_kw(&g->l, "for")) {
        uint32_t top, jz = 0, jmps[8], nj = 0;
        struct gval c;
        int has_cond = 0;
        lex_next(&g->l);
        if (!tok_punct(&g->l, '('))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        scope_push(g);
        g->tused = 0;
        if (!tok_punct(&g->l, ';')) {
            if (type_from_kw(g, &ty)) {
                lex_next(&g->l);
                parse_decl(g, ty);
            } else {
                struct gval e = parse_expr(g);
                (void)e;
                if (!tok_punct(&g->l, ';'))
                    gerr(g, -ZD_EINVAL);
                else
                    lex_next(&g->l);
            }
        } else {
            lex_next(&g->l);
        }
        top = g->ir->used;
        if (!tok_punct(&g->l, ';')) {
            g->tused = 0;
            c = parse_expr(g);
            has_cond = 1;
            jz = g->ir->used;
            emit(g, ZWGSL_OP_JZ, 0, c.reg, 0, 0);
        }
        if (!tok_punct(&g->l, ';'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
        /* increment: parse text range then emit after body */
        {
            uint32_t incr_start = g->ir->used;
            uint32_t save_pos = g->l.pos;
            struct tok save_tok = g->l.t;
            /* skip increment tokens to ')' */
            int depth = 0;
            while (g->l.t.kind && !(tok_punct(&g->l, ')') && depth == 0)) {
                if (tok_punct(&g->l, '('))
                    depth++;
                if (tok_punct(&g->l, ')'))
                    depth--;
                lex_next(&g->l);
            }
            if (tok_punct(&g->l, ')'))
                lex_next(&g->l);
            (void)incr_start;
            if (g->loop_lvl < 2) {
                g->nbreak[g->loop_lvl] = 0;
                g->cont_target[g->loop_lvl] = 0; /* patched later */
                g->loop_lvl++;
            }
            parse_statement(g);
            /* emit increment: re-lex from save_pos */
            {
                uint32_t after_body = g->ir->used;
                uint32_t saved2 = g->l.pos;
                struct tok st2 = g->l.t;
                g->l.pos = save_pos;
                g->l.t = save_tok;
                g->tused = 0;
                if (!tok_punct(&g->l, ')')) {
                    struct gval e = parse_expr(g);
                    (void)e;
                }
                /* continue target = here */
                if (g->loop_lvl > 0)
                    g->cont_target[g->loop_lvl - 1] = after_body;
                emit(g, ZWGSL_OP_JMP, 0, 0, 0, top);
                g->l.pos = saved2;
                g->l.t = st2;
            }
            if (has_cond)
                g->ir->ops[jz].imm = g->ir->used;
            if (g->loop_lvl > 0) {
                int li = --g->loop_lvl;
                int k;
                for (k = 0; k < g->nbreak[li]; ++k)
                    g->ir->ops[g->break_patch[li][k]].imm = g->ir->used;
            }
            scope_pop(g);
            (void)jmps;
            (void)nj;
            return;
        }
    }
    /* expression statement */
    {
        struct gval e = parse_expr(g);
        (void)e;
        if (!tok_punct(&g->l, ';'))
            gerr(g, -ZD_EINVAL);
        else
            lex_next(&g->l);
    }
}

static void parse_block(struct gc *g) {
    if (!tok_punct(&g->l, '{')) {
        gerr(g, -ZD_EINVAL);
        return;
    }
    lex_next(&g->l);
    scope_push(g);
    while (!tok_punct(&g->l, '}') && g->l.t.kind && !g->err)
        parse_statement(g);
    if (tok_punct(&g->l, '}'))
        lex_next(&g->l);
    else
        gerr(g, -ZD_EINVAL);
    scope_pop(g);
}

/* ====================== entry / top level ====================== */

static struct fninfo fns[16];
static int nfns;

static const struct fninfo *fn_find(const char *name) {
    int i;
    for (i = 0; i < nfns; ++i)
        if (zd_str_equal(fns[i].name, name))
            return &fns[i];
    return NULL;
}

static void skip_fn_body(struct gc *g) {
    /* body starts at current '{' */
    int depth = 0;
    if (!tok_punct(&g->l, '{')) {
        gerr(g, -ZD_EINVAL);
        return;
    }
    do {
        if (tok_punct(&g->l, '{'))
            depth++;
        else if (tok_punct(&g->l, '}'))
            depth--;
        lex_next(&g->l);
    } while (depth > 0 && g->l.t.kind);
}

/* user function call: inline */
static struct gval inline_call(struct gc *g, const struct fninfo *f,
                               struct gval *args, int nargs) {
    struct gval r;
    uint32_t saved_pos = g->l.pos;
    struct tok saved_tok = g->l.t;
    int i;
    val_scalar(&r, f->ret_ty, 0);
    if (g->fn_depth > 4) {
        gerr(g, -ZD_ESTATE);
        return r;
    }
    g->fn_depth++;
    scope_push(g);
    for (i = 0; i < f->nparams && i < nargs; ++i) {
        struct gsym *s = sym_add(g, f->pname[i], f->pty[i]);
        if (!s)
            break;
        if (g->varn + 1 > ZWGSL_REGS - 4) {
            gerr(g, -ZD_EOVERFLOW);
            break;
        }
        s->reg = g->varn;
        g->varn++;
        emit(g, ZWGSL_OP_MOV, s->reg,
             ty_width(args[i].ty) == 1 && ty_width(f->pty[i]) > 1
                 ? splat(g, args[i].reg)
                 : args[i].reg,
             0, 0);
    }
    g->l.pos = f->body_pos;
    lex_next(&g->l); /* prime lexer: t = '{' */
    parse_block(g);
    g->l.pos = saved_pos;
    g->l.t = saved_tok;
    scope_pop(g);
    g->fn_depth--;
    return r;
}

static int compile_entry(struct gc *g, const char *src, uint32_t len,
                         int is_fs) {
    /* declarations + main */
    g->l.s = src;
    g->l.len = len;
    g->l.pos = 0;
    lex_next(&g->l);
    nfns = 0;
    g->entry = is_fs;
    /* predefined built-in outputs (shadow reg holds the value) */
    {
        struct gsym *s = sym_add(g, is_fs ? "gl_FragColor" : "gl_Position",
                                 TY_VEC4);
        if (s) {
            s->storage = is_fs ? ST_FRAG : ST_LOCAL;
            s->reg = g->varn++;
        }
    }
    while (g->l.t.kind && !g->err) {
        int ty;
        /* qualifiers */
        int is_in = 0, is_out = 0, is_unif = 0, is_const = 0;
        int layout_slot = -1;
        for (;;) {
            if (tok_kw(&g->l, "in")) {
                is_in = 1;
                lex_next(&g->l);
            } else if (tok_kw(&g->l, "out")) {
                is_out = 1;
                lex_next(&g->l);
            } else if (tok_kw(&g->l, "uniform")) {
                is_unif = 1;
                lex_next(&g->l);
            } else if (tok_kw(&g->l, "const")) {
                is_const = 1;
                lex_next(&g->l);
            } else if (tok_kw(&g->l, "layout")) {
                lex_next(&g->l);
                if (tok_punct(&g->l, '(')) {
                    lex_next(&g->l);
                    if (tok_kw(&g->l, "location")) {
                        lex_next(&g->l);
                        if (tok_punct(&g->l, '=')) {
                            lex_next(&g->l);
                            if (g->l.t.kind == 2) {
                                layout_slot = (int)g->l.t.num;
                                lex_next(&g->l);
                            }
                        }
                    }
                    while (!tok_punct(&g->l, ')') && g->l.t.kind)
                        lex_next(&g->l);
                    if (tok_punct(&g->l, ')'))
                        lex_next(&g->l);
                }
            } else if (tok_kw(&g->l, "highp") || tok_kw(&g->l, "mediump") ||
                       tok_kw(&g->l, "lowp")) {
                lex_next(&g->l);
            } else if (tok_kw(&g->l, "precision")) {
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
            } else if (tok_kw(&g->l, "flat") || tok_kw(&g->l, "smooth") ||
                       tok_kw(&g->l, "centroid")) {
                lex_next(&g->l);
            } else {
                break;
            }
        }
        if (!type_from_kw(g, &ty)) {
            if (g->l.t.kind == 1) {
                /* maybe main or unknown */
                char nm[32];
                uint32_t i = 0;
                while (g->l.t.text[i] && i < 31) {
                    nm[i] = g->l.t.text[i];
                    i++;
                }
                nm[i] = 0;
                lex_next(&g->l);
                if (zd_str_equal(nm, "main") && tok_punct(&g->l, '(')) {
                    /* main body */
                    while (!tok_punct(&g->l, ')') && g->l.t.kind)
                        lex_next(&g->l);
                    if (tok_punct(&g->l, ')'))
                        lex_next(&g->l);
                    if (is_fs)
                        g->fs_start = g->ir->used;
                    else
                        g->vs_start = g->ir->used;
                    g->in_main = 1;
                    g->varn = 1; /* reg 0 = gl_Position shadow */
                    parse_block(g);
                    g->in_main = 0;
                    emit(g, ZWGSL_OP_RET, 0, 0, 0, 0);
                    if (is_fs)
                        g->fs_len = g->ir->used - g->fs_start;
                    else
                        g->vs_len = g->ir->used - g->vs_start;
                    if (is_fs)
                        g->has_fs = 1;
                    else
                        g->has_vs = 1;
                    continue;
                }
                gerr(g, -ZD_EINVAL);
                break;
            }
            gerr(g, -ZD_EINVAL);
            break;
        }
        lex_next(&g->l);
        /* name */
        if (g->l.t.kind != 1) {
            gerr(g, -ZD_EINVAL);
            break;
        }
        {
            char nm[32];
            uint32_t i = 0;
            while (g->l.t.text[i] && i < 31) {
                nm[i] = g->l.t.text[i];
                i++;
            }
            nm[i] = 0;
            lex_next(&g->l);
            if (tok_punct(&g->l, '(') && zd_str_equal(nm, "main")) {
                /* entry point */
                while (!tok_punct(&g->l, ')') && g->l.t.kind)
                    lex_next(&g->l);
                if (tok_punct(&g->l, ')'))
                    lex_next(&g->l);
                if (is_fs)
                    g->fs_start = g->ir->used;
                else
                    g->vs_start = g->ir->used;
                g->in_main = 1; /* varn keeps global/preset regs */
                parse_block(g);
                g->in_main = 0;
                emit(g, ZWGSL_OP_RET, 0, 0, 0, 0);
                if (is_fs)
                    g->fs_len = g->ir->used - g->fs_start;
                else
                    g->vs_len = g->ir->used - g->vs_start;
                if (is_fs)
                    g->has_fs = 1;
                else
                    g->has_vs = 1;
                continue;
            }
            if (tok_punct(&g->l, '(')) {
                /* function definition */
                struct fninfo *f;
                if (nfns >= 16) {
                    gerr(g, -ZD_EOVERFLOW);
                    break;
                }
                f = &fns[nfns++];
                zd_memset(f, 0, sizeof(*f));
                {
                    uint32_t i2 = 0;
                    while (nm[i2] && i2 < 23) {
                        f->name[i2] = nm[i2];
                        i2++;
                    }
                }
                f->ret_ty = ty;
                lex_next(&g->l);
                while (!tok_punct(&g->l, ')') && g->l.t.kind) {
                    int pty;
                    if (!type_from_kw(g, &pty)) {
                        gerr(g, -ZD_EINVAL);
                        break;
                    }
                    lex_next(&g->l);
                    if (g->l.t.kind == 1 && f->nparams < 6) {
                        uint32_t i2 = 0;
                        while (g->l.t.text[i2] && i2 < 23) {
                            f->pname[f->nparams][i2] = g->l.t.text[i2];
                            i2++;
                        }
                        f->pname[f->nparams][i2] = 0;
                        f->pty[f->nparams] = pty;
                        f->nparams++;
                        lex_next(&g->l);
                    }
                    if (tok_punct(&g->l, ','))
                        lex_next(&g->l);
                    else
                        break;
                }
                if (tok_punct(&g->l, ')'))
                    lex_next(&g->l);
                /* l.t should now be '{'; body starts at its char pos */
                f->body_pos = tok_punct(&g->l, '{') ? g->l.pos - 1
                                                    : g->l.pos;
                skip_fn_body(g);
                continue;
            }
            /* global declaration */
            if (is_unif) {
                struct gsym *s = sym_add(g, nm, ty);
                if (!s)
                    break;
                s->storage = ST_UNIF;
                s->uoff = g->prog->uni_size / 4;
                {
                    uint32_t nfloat = ty_is_mat(ty)
                                          ? (uint32_t)ty_mat_dim(ty) * 4
                                          : (uint32_t)(ty_width(ty) > 1
                                                           ? ty_width(ty)
                                                           : 1);
                    /* record in prog->unis (byte offsets) */
                    if (g->prog->uni_count < ZWGSL_MAX_UNIFORMS) {
                        struct zwgsl_uniform *u =
                            &g->prog->unis[g->prog->uni_count++];
                        zd_memset(u, 0, sizeof(*u));
                        {
                            uint32_t i2 = 0;
                            while (nm[i2] && i2 < 23) {
                                u->name[i2] = nm[i2];
                                i2++;
                            }
                        }
                        u->offset = s->uoff * 4;
                        u->size = nfloat * 4;
                        u->kind = (uint8_t)ty;
                    }
                    g->prog->uni_size += nfloat * 4;
                }
                /* ignore optional initializer / array (not supported) */
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                continue;
            }
            if (is_in && !is_fs) {
                /* vertex attribute */
                struct gsym *s = sym_add(g, nm, ty);
                if (!s)
                    break;
                s->storage = ST_ATTR;
                s->slot = layout_slot >= 0 &&
                                  layout_slot < ZWGSL_MAX_ATTRS
                              ? (uint8_t)layout_slot
                              : g->prog->attr_count;
                if (s->slot < ZWGSL_MAX_ATTRS) {
                    uint32_t i2 = 0;
                    g->prog->attr_size[s->slot] = (uint8_t)ty_width(ty);
                    while (nm[i2] && i2 < 23) {
                        g->prog->attr_names[s->slot][i2] = nm[i2];
                        i2++;
                    }
                    if (s->slot >= g->prog->attr_count)
                        g->prog->attr_count = (uint8_t)(s->slot + 1);
                }
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                continue;
            }
            if (is_in && is_fs) {
                /* fragment input = varying; resolve slot by name */
                struct gsym *s = sym_add(g, nm, ty);
                uint32_t vi;
                if (!s)
                    break;
                s->storage = ST_VIN;
                s->slot = 255;
                for (vi = 0; vi < g->prog->vary_count; ++vi) {
                    if (zd_str_equal(g->prog->vary_names[vi], nm)) {
                        s->slot = (uint8_t)vi;
                        break;
                    }
                }
                if (s->slot == 255) {
                    /* allocate a new slot (FS-only varying) */
                    if (g->prog->vary_count < ZWGSL_MAX_VARYS) {
                        uint32_t i2 = 0;
                        s->slot = g->prog->vary_count;
                        g->prog->vary_size[g->prog->vary_count] =
                            (uint8_t)ty_width(ty);
                        while (nm[i2] && i2 < 23) {
                            g->prog->vary_names[g->prog->vary_count][i2] =
                                nm[i2];
                            i2++;
                        }
                        g->prog->vary_count++;
                    }
                }
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                continue;
            }
            if (is_out && !is_fs) {
                /* vertex varying out (shadow reg accumulates) */
                struct gsym *s = sym_add(g, nm, ty);
                if (!s)
                    break;
                s->storage = ST_VOUT;
                s->reg = g->varn++;
                s->slot = g->prog->vary_count;
                if (g->prog->vary_count < ZWGSL_MAX_VARYS) {
                    uint32_t i2 = 0;
                    g->prog->vary_size[g->prog->vary_count] =
                        (uint8_t)ty_width(ty);
                    while (nm[i2] && i2 < 23) {
                        g->prog->vary_names[g->prog->vary_count][i2] =
                            nm[i2];
                        i2++;
                    }
                    g->prog->vary_count++;
                }
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                continue;
            }
            if (is_out && is_fs) {
                /* fragment output (shadow reg accumulates) */
                struct gsym *s = sym_add(g, nm, ty);
                if (!s)
                    break;
                s->storage = ST_FRAG;
                s->reg = g->varn++;
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                continue;
            }
            if (is_const) {
                /* global const: parse initializer, store as local at
                 * fixed reg (global scope) */
                struct gsym *s = sym_add(g, nm, ty);
                if (!s)
                    break;
                if (tok_punct(&g->l, '='))
                    lex_next(&g->l);
                {
                    struct gval cv = parse_assign(g);
                    if (ty_is_mat(ty)) {
                        int d = ty_mat_dim(ty), i2;
                        s->storage = ST_LOCAL;
                        s->reg = g->varn;
                        g->varn = (uint8_t)(g->varn + d);
                        for (i2 = 0; i2 < d; ++i2)
                            emit(g, ZWGSL_OP_MOV, (uint8_t)(s->reg + i2),
                                 cv.col[i2], 0, 0);
                    } else {
                        s->storage = ST_LOCAL;
                        s->reg = g->varn;
                        g->varn++;
                        emit(g, ZWGSL_OP_MOV, s->reg,
                             ty_width(cv.ty) == 1 && ty_width(ty) > 1
                                 ? splat(g, cv.reg)
                                 : cv.reg,
                             0, 0);
                    }
                }
                while (g->l.t.kind && !tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                if (tok_punct(&g->l, ';'))
                    lex_next(&g->l);
                continue;
            }
            /* plain global (unsupported: must be qualified) */
            gerr(g, -ZD_EINVAL);
            break;
        }
    }
    return g->err ? g->err : 0;
}

int zglsl_compile2(struct zwgsl_ir *ir, struct zwgsl_prog *prog,
                   const char *vs, uint32_t vs_len,
                   const char *fs, uint32_t fs_len) {
    struct gc g;
    uint32_t i;
    int rc;
    if (!ir || !prog || !vs || !fs)
        return -ZD_EINVAL;
    zd_memset(&g, 0, sizeof(g));
    g.ir = ir;
    g.prog = prog;
    /* gl_Position predefined for VS */
    rc = compile_entry(&g, vs, vs_len, 0);
    if (rc != 0)
        return rc;
    if (!g.has_vs)
        return -ZD_EINVAL;
    /* resolve FS varying-in slots by name against VS outs */
    rc = compile_entry(&g, fs, fs_len, 1);
    if (rc != 0)
        return rc;
    if (!g.has_fs)
        return -ZD_EINVAL;
    /* FS entry: its ST_VIN syms still have slot 255 — fix by name match.
     * The FS compilation recorded its own sym table (reset per entry), so
     * patch: re-scan is not possible; instead resolve at FS compile time
     * via a name lookup against prog->vary_names. */
    prog->vs_start = g.vs_start;
    prog->vs_len = g.vs_len;
    prog->fs_start = g.fs_start;
    prog->fs_len = g.fs_len;
    /* register window: highest register either entry touches + 1 */
    {
        uint32_t k, hi = 0;
        for (k = 0; k < ir->used; ++k) {
            const struct zwgsl_opq *q = &ir->ops[k];
            uint32_t m = q->dst;
            if (q->a != 255 && q->a > m)
                m = q->a;
            if (q->b != 255 && q->b > m)
                m = q->b;
            if (q->op == ZWGSL_OP_MIX || q->op == ZWGSL_OP_CLAMP ||
                q->op == ZWGSL_OP_SMOOTHSTEP ||
                q->op == ZWGSL_OP_REFRACT) {
                if (q->imm > m && q->imm < ZWGSL_REGS)
                    m = q->imm;
            }
            if (m > hi)
                hi = m;
        }
        prog->reg_n = (uint8_t)(hi + 1);
        if (prog->reg_n == 0 || prog->reg_n > ZWGSL_REGS)
            prog->reg_n = ZWGSL_REGS;
    }
    prog->uni_size = (prog->uni_size + 15u) & ~15u;
    (void)i;
    return 0;
}
