#include <zeroos/desktop/zwgpu_wgsl.h>

/* ---- node and symbol kinds ---------------------------------------------- */

enum {
    NK_LIT = 1, NK_LOCAL, NK_BUILTIN, NK_INDEX, NK_ALEN, NK_UN, NK_BIN, NK_CONV, NK_ABS, NK_MINMAX,
    S_BLOCK, S_DECL, S_ASSIGN_LOCAL, S_ASSIGN_IDX, S_IF, S_FOR, S_RET, S_BRK, S_CONT
};

enum { NF_ABS = 1 }; /* abstract literal: its type is decided by the context */

enum {
    OP_ASSIGN = 0, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_AND, OP_OR, OP_XOR, OP_SHL, OP_SHR,
    OP_LT, OP_LE, OP_GT, OP_GE, OP_EQ, OP_NE, OP_LAND, OP_LOR
};

enum { UO_NEG = 1, UO_NOT, UO_BITNOT };
enum { BO_MIN = 1, BO_MAX };

enum { FL_NONE = 0, FL_RET = 1, FL_BRK = 2, FL_CONT = 3 };

enum { SY_LOCAL = 1, SY_ARRAY, SY_BUILTIN };
enum { TK_EOF = 0, TK_IDENT, TK_INT, TK_FLOAT, TK_PUNCT };

/* ---- lexer ---------------------------------------------------------------- */

struct wtok {
    int kind;
    const char *s;
    uint32_t n;
    uint32_t line, col;
    uint64_t ival;
    double fval;
    uint8_t suffix; /* 'u', 'i', 'f' or 0 */
};

struct wlex {
    const char *src;
    size_t len, pos;
    uint32_t line, col;
};

struct wsym {
    char name[24];
    uint8_t nlen, kind, ty, mut;
    int32_t idx;
};

struct wctx {
    struct zwgpu_wgsl_prog *p;
    struct wlex lx;
    struct wtok tok;
    struct zwgpu_wgsl_error *err;
    struct wsym syms[ZWGPU_WGSL_MAX_SYMS];
    uint32_t nsym;
    uint32_t blk;   /* first symbol of the current block */
    int loop_depth;
    int nest;
};

static struct wctx g_c; /* static: the parser state is large; not reentrant */

static int fail_at(struct wctx *c, uint32_t line, uint32_t col, const char *msg) {
    if (c->err) {
        uint32_t i = 0;
        c->err->line = line;
        c->err->col = col;
        while (msg[i] && i + 1 < ZWGPU_WGSL_ERR_MSG) {
            c->err->msg[i] = msg[i];
            ++i;
        }
        c->err->msg[i] = 0;
    }
    return -ZD_EINVAL;
}

static int fail(struct wctx *c, const char *msg) {
    return fail_at(c, c->tok.line, c->tok.col, msg);
}

static int is_id_start(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

static int is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

static int is_id_char(char ch) {
    return is_id_start(ch) || is_digit(ch);
}

static char lx_at(const struct wlex *l, size_t k) {
    return l->pos + k < l->len ? l->src[l->pos + k] : 0;
}

static void lx_adv(struct wlex *l) {
    char ch = l->src[l->pos++];
    if (ch == '\n') {
        l->line++;
        l->col = 1;
    } else {
        l->col++;
    }
}

static int lx_skip(struct wctx *c) {
    struct wlex *l = &c->lx;
    for (;;) {
        char ch = lx_at(l, 0);
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            lx_adv(l);
        } else if (ch == '/' && lx_at(l, 1) == '/') {
            while (lx_at(l, 0) && lx_at(l, 0) != '\n')
                lx_adv(l);
        } else if (ch == '/' && lx_at(l, 1) == '*') {
            lx_adv(l);
            lx_adv(l);
            while (lx_at(l, 0) && !(lx_at(l, 0) == '*' && lx_at(l, 1) == '/'))
                lx_adv(l);
            if (!lx_at(l, 0))
                return fail(c, "unterminated comment");
            lx_adv(l);
            lx_adv(l);
        } else {
            return 0;
        }
    }
}

static double number_value(const char *s, uint32_t n) {
    uint64_t m = 0;
    int exp10 = 0, frac = 0, used = 0, after_dot = 0;
    int ex = 0, exneg = 0;
    uint32_t i = 0;
    double d;
    for (; i < n && s[i] != 'e' && s[i] != 'E'; ++i) {
        if (s[i] == '.') {
            after_dot = 1;
            continue;
        }
        if (s[i] == 'f')
            break;
        if (used < 18) {
            m = m * 10u + (uint64_t)(s[i] - '0');
            if (m != 0)
                used++;
            if (after_dot)
                frac++;
        } else if (!after_dot) {
            exp10++;
        }
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < n && (s[i] == '+' || s[i] == '-')) {
            exneg = s[i] == '-';
            i++;
        }
        while (i < n && is_digit(s[i])) {
            if (ex < 10000)
                ex = ex * 10 + (s[i] - '0');
            i++;
        }
        if (exneg)
            ex = -ex;
    }
    exp10 += ex - frac;
    d = (double)m;
    while (exp10 > 0 && exp10 > -400) {
        d *= 10.0;
        exp10--;
        if (d > 1e300)
            break;
    }
    while (exp10 < 0) {
        d /= 10.0;
        exp10++;
        if (d < 1e-300)
            break;
    }
    return d;
}

static int lex_number(struct wctx *c) {
    struct wlex *l = &c->lx;
    struct wtok *t = &c->tok;
    size_t start = l->pos;
    int isfloat = 0, hex = 0;
    uint64_t v = 0;
    if (lx_at(l, 0) == '0' && (lx_at(l, 1) == 'x' || lx_at(l, 1) == 'X')) {
        hex = 1;
        lx_adv(l);
        lx_adv(l);
        if (!(lx_at(l, 0) >= '0' && lx_at(l, 0) <= '9') && !((lx_at(l, 0) | 0x20) >= 'a' && (lx_at(l, 0) | 0x20) <= 'f'))
            return fail(c, "expected hex digits");
        while (1) {
            char ch = lx_at(l, 0);
            int d;
            if (ch >= '0' && ch <= '9')
                d = ch - '0';
            else if ((ch | 0x20) >= 'a' && (ch | 0x20) <= 'f')
                d = (ch | 0x20) - 'a' + 10;
            else
                break;
            v = v * 16u + (uint64_t)d;
            if (v > 0xffffffffu)
                return fail(c, "integer literal out of range");
            lx_adv(l);
        }
    } else {
        while (is_digit(lx_at(l, 0)))
            lx_adv(l);
        if (lx_at(l, 0) == '.' ) {
            isfloat = 1;
            lx_adv(l);
            while (is_digit(lx_at(l, 0)))
                lx_adv(l);
        }
        if (lx_at(l, 0) == 'e' || lx_at(l, 0) == 'E') {
            isfloat = 1;
            lx_adv(l);
            if (lx_at(l, 0) == '+' || lx_at(l, 0) == '-')
                lx_adv(l);
            if (!is_digit(lx_at(l, 0)))
                return fail(c, "expected exponent digits");
            while (is_digit(lx_at(l, 0)))
                lx_adv(l);
        }
    }
    t->suffix = 0;
    if (!hex && lx_at(l, 0) == 'f') {
        isfloat = 1;
        t->suffix = 'f';
        lx_adv(l);
    } else if (!isfloat && (lx_at(l, 0) == 'u' || lx_at(l, 0) == 'i')) {
        t->suffix = (uint8_t)lx_at(l, 0);
        lx_adv(l);
    }
    if (is_id_char(lx_at(l, 0)))
        return fail(c, "bad suffix on a number");
    t->s = l->src + start;
    t->n = (uint32_t)(l->pos - start);
    if (isfloat) {
        if (hex)
            return fail(c, "hex float is not supported");
        t->kind = TK_FLOAT;
        t->fval = number_value(t->s, t->n);
        return 0;
    }
    if (!hex) {
        uint32_t i;
        for (i = 0; i < t->n && is_digit(t->s[i]); ++i) {
            v = v * 10u + (uint64_t)(t->s[i] - '0');
            if (v > 0xffffffffu)
                return fail(c, "integer literal out of range");
        }
    }
    t->kind = TK_INT;
    t->ival = v;
    return 0;
}

static int lex(struct wctx *c) {
    struct wlex *l = &c->lx;
    struct wtok *t = &c->tok;
    char ch;
    int r = lx_skip(c);
    if (r)
        return r;
    t->line = l->line;
    t->col = l->col;
    t->suffix = 0;
    if (l->pos >= l->len) {
        t->kind = TK_EOF;
        t->s = l->src + l->len;
        t->n = 0;
        return 0;
    }
    ch = lx_at(l, 0);
    if (is_id_start(ch)) {
        size_t start = l->pos;
        while (is_id_char(lx_at(l, 0)))
            lx_adv(l);
        t->kind = TK_IDENT;
        t->s = l->src + start;
        t->n = (uint32_t)(l->pos - start);
        return 0;
    }
    if (is_digit(ch) || (ch == '.' && is_digit(lx_at(l, 1))))
        return lex_number(c);
    {
        static const char *const two[] = {"==", "!=", "<=", ">=", "&&", "||", "<<", ">>", "++", "--",
                                          "+=", "-=", "*=", "/=", "%=", "->"};
        uint32_t i;
        for (i = 0; i < sizeof(two) / sizeof(two[0]); ++i) {
            if (ch == two[i][0] && lx_at(l, 1) == two[i][1]) {
                t->kind = TK_PUNCT;
                t->s = l->src + l->pos;
                t->n = 2;
                lx_adv(l);
                lx_adv(l);
                return 0;
            }
        }
    }
    {
        static const char single[] = "(){}[];:,=<>+-*/%&|^!~.@";
        uint32_t i;
        for (i = 0; single[i]; ++i) {
            if (single[i] == ch) {
                t->kind = TK_PUNCT;
                t->s = l->src + l->pos;
                t->n = 1;
                lx_adv(l);
                return 0;
            }
        }
    }
    return fail(c, "unexpected character");
}

/* ---- token helpers --------------------------------------------------------- */

static int tok_is(const struct wctx *c, const char *s) {
    size_t l = zd_str_length(s);
    if (c->tok.kind != TK_IDENT && c->tok.kind != TK_PUNCT)
        return 0;
    return c->tok.n == l && zd_memcmp(c->tok.s, s, l) == 0;
}

static int expect(struct wctx *c, const char *s) {
    char msg[40] = "expected ";
    size_t k = zd_str_length(msg);
    size_t i = 0;
    while (s[i] && k + 2 < sizeof(msg)) {
        msg[k++] = s[i++];
    }
    msg[k] = 0;
    if (!tok_is(c, s))
        return fail(c, msg);
    return lex(c);
}

static int ident_is_keyword(const struct wctx *c) {
    static const char *const kw[] = {"fn", "var", "let", "if", "else", "for", "return", "break", "continue",
                                     "true", "false", "const", "struct", "while", "loop", "switch", NULL};
    uint32_t i;
    if (c->tok.kind != TK_IDENT)
        return 0;
    for (i = 0; kw[i]; ++i) {
        size_t l = zd_str_length(kw[i]);
        if (c->tok.n == l && zd_memcmp(c->tok.s, kw[i], l) == 0)
            return 1;
    }
    return 0;
}

/* ---- nodes and symbols ----------------------------------------------------- */

static int32_t node(struct wctx *c, uint8_t kind, uint8_t ty) {
    struct zwgpu_wgsl_node *n;
    uint32_t i = c->p->nnodes;
    if (i >= ZWGPU_WGSL_MAX_NODES) {
        fail(c, "program too large (node pool full)");
        return -ZD_ENOSPC;
    }
    c->p->nnodes++;
    n = &c->p->nodes[i];
    zd_memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->ty = ty;
    n->a = n->b = n->c = n->d = n->next = -1;
    return (int32_t)i;
}

static int32_t sym_find(const struct wctx *c, const struct wtok *t) {
    uint32_t i = c->nsym;
    while (i-- > 0) {
        const struct wsym *s = &c->syms[i];
        if (s->nlen == t->n && zd_memcmp(s->name, t->s, t->n) == 0)
            return (int32_t)i;
    }
    return -1;
}

static int sym_add(struct wctx *c, const struct wtok *t, uint8_t kind, uint8_t ty, uint8_t mut, int32_t idx) {
    struct wsym *s;
    uint32_t i;
    if (t->n >= sizeof(s->name))
        return fail(c, "name too long");
    for (i = c->blk; i < c->nsym; ++i) {
        const struct wsym *o = &c->syms[i];
        if (o->nlen == t->n && zd_memcmp(o->name, t->s, t->n) == 0)
            return fail(c, "name already declared in this block");
    }
    if (c->nsym >= ZWGPU_WGSL_MAX_SYMS)
        return fail(c, "too many names");
    s = &c->syms[c->nsym++];
    zd_memcpy(s->name, t->s, t->n);
    s->nlen = (uint8_t)t->n;
    s->kind = kind;
    s->ty = ty;
    s->mut = mut;
    s->idx = idx;
    return 0;
}

static int type_of_name(const struct wtok *t) {
    if (t->n == 3 && zd_memcmp(t->s, "f32", 3) == 0)
        return ZWGPU_WT_F32;
    if (t->n == 3 && zd_memcmp(t->s, "u32", 3) == 0)
        return ZWGPU_WT_U32;
    if (t->n == 3 && zd_memcmp(t->s, "i32", 3) == 0)
        return ZWGPU_WT_I32;
    if (t->n == 4 && zd_memcmp(t->s, "bool", 4) == 0)
        return ZWGPU_WT_BOOL;
    return 0;
}

static int parse_type(struct wctx *c, uint8_t *ty) {
    int t;
    if (c->tok.kind != TK_IDENT)
        return fail(c, "expected a type");
    t = type_of_name(&c->tok);
    if (!t)
        return fail(c, "unknown type");
    *ty = (uint8_t)t;
    return lex(c);
}

static int is_numeric(int ty) {
    return ty == ZWGPU_WT_I32 || ty == ZWGPU_WT_U32 || ty == ZWGPU_WT_F32;
}

static int is_integer(int ty) {
    return ty == ZWGPU_WT_I32 || ty == ZWGPU_WT_U32;
}

/* Gives an abstract literal the type the context needs.  Anything else must
 * already have that type. */
static int materialize(struct wctx *c, int32_t idx, uint8_t want) {
    struct zwgpu_wgsl_node *n = &c->p->nodes[idx];
    if (!(n->flags & NF_ABS)) {
        if (n->ty != want)
            return fail(c, "type mismatch");
        return 0;
    }
    if (n->kind != NK_LIT)
        return fail(c, "internal: abstract non-literal");
    if (want == ZWGPU_WT_I32) {
        /* The lexer caps abstract magnitudes at 0x7fffffff, and the unary
         * minus fold keeps them in range, so the bits are already a valid i32. */
        if (n->ty != ZWGPU_WT_I32)
            return fail(c, "float literal used as i32");
    } else if (want == ZWGPU_WT_U32) {
        if (n->ty != ZWGPU_WT_I32)
            return fail(c, "float literal used as u32");
        if ((int32_t)n->lit < 0)
            return fail(c, "negative literal used as u32");
    } else if (want == ZWGPU_WT_F32) {
        if (n->ty == ZWGPU_WT_I32) {
            float f = (float)(int32_t)n->lit;
            union { float f; uint32_t u; } x;
            x.f = f;
            n->lit = x.u;
        }
    } else {
        return fail(c, "type mismatch");
    }
    n->ty = want;
    n->flags &= (uint8_t)~NF_ABS;
    return 0;
}

/* Gives both operands of a binary operator one type. */
static int unify(struct wctx *c, int32_t *l, uint8_t *lt, int32_t *r, uint8_t *rt) {
    int la = (c->p->nodes[*l].flags & NF_ABS) != 0;
    int ra = (c->p->nodes[*r].flags & NF_ABS) != 0;
    if (la && !ra) {
        if (materialize(c, *l, *rt))
            return -ZD_EINVAL;
        *lt = *rt;
    } else if (ra && !la) {
        if (materialize(c, *r, *lt))
            return -ZD_EINVAL;
        *rt = *lt;
    } else if (la && ra) {
        uint8_t want = *lt == ZWGPU_WT_F32 || *rt == ZWGPU_WT_F32 ? ZWGPU_WT_F32 : ZWGPU_WT_I32;
        if (materialize(c, *l, want) || materialize(c, *r, want))
            return -ZD_EINVAL;
        *lt = *rt = want;
    }
    return 0;
}

/* The result type of a binary operator, or -ZD_EINVAL. */
static int bin_result(struct wctx *c, int op, uint8_t t, uint8_t *res) {
    switch (op) {
    case OP_ADD:
    case OP_SUB:
    case OP_MUL:
    case OP_DIV:
        if (!is_numeric(t))
            return fail(c, "arithmetic needs a numeric type");
        *res = t;
        return 0;
    case OP_MOD:
        if (!is_integer(t))
            return fail(c, "% needs integers");
        *res = t;
        return 0;
    case OP_AND:
    case OP_OR:
    case OP_XOR:
        if (!is_integer(t))
            return fail(c, "bitwise operator needs integers");
        *res = t;
        return 0;
    case OP_SHL:
    case OP_SHR:
        if (!is_integer(t))
            return fail(c, "shift needs integers");
        *res = t;
        return 0;
    case OP_LT:
    case OP_LE:
    case OP_GT:
    case OP_GE:
        if (!is_numeric(t))
            return fail(c, "comparison needs numbers");
        *res = ZWGPU_WT_BOOL;
        return 0;
    case OP_EQ:
    case OP_NE:
        *res = ZWGPU_WT_BOOL;
        return 0;
    case OP_LAND:
    case OP_LOR:
        if (t != ZWGPU_WT_BOOL)
            return fail(c, "logical operator needs bool");
        *res = ZWGPU_WT_BOOL;
        return 0;
    default:
        return fail(c, "internal: bad operator");
    }
}

/* ---- expressions ----------------------------------------------------------- */

static int32_t expr(struct wctx *c, uint8_t *ty);

static int binop_prec(const struct wctx *c, int *op) {
    static const struct { const char *s; int prec; int op; } tab[] = {
        {"||", 1, OP_LOR},  {"&&", 2, OP_LAND}, {"|", 3, OP_OR},   {"&", 3, OP_AND},   {"^", 3, OP_XOR},
        {"==", 4, OP_EQ},   {"!=", 4, OP_NE},   {"<", 4, OP_LT},   {"<=", 4, OP_LE},   {">", 4, OP_GT},
        {">=", 4, OP_GE},   {"<<", 5, OP_SHL},  {">>", 5, OP_SHR}, {"+", 6, OP_ADD},  {"-", 6, OP_SUB},
        {"*", 7, OP_MUL},   {"/", 7, OP_DIV},   {"%", 7, OP_MOD},
    };
    uint32_t i;
    if (c->tok.kind != TK_PUNCT)
        return 0;
    for (i = 0; i < sizeof(tab) / sizeof(tab[0]); ++i) {
        size_t l = zd_str_length(tab[i].s);
        if (c->tok.n == l && zd_memcmp(c->tok.s, tab[i].s, l) == 0) {
            *op = tab[i].op;
            return tab[i].prec;
        }
    }
    return 0;
}

static int32_t binary(struct wctx *c, int minp, uint8_t *ty);

static int32_t index_expr(struct wctx *c, uint32_t bind, uint8_t elem) {
    uint8_t it = 0;
    int32_t ix, n;
    (void)elem;
    ix = expr(c, &it);
    if (ix < 0)
        return ix;
    if ((c->p->nodes[ix].flags & NF_ABS) && c->p->nodes[ix].ty == ZWGPU_WT_I32) {
        if (materialize(c, ix, ZWGPU_WT_I32))
            return -ZD_EINVAL;
        it = ZWGPU_WT_I32;
    }
    if (it != ZWGPU_WT_I32 && it != ZWGPU_WT_U32)
        return fail(c, "index must be i32 or u32");
    n = node(c, NK_INDEX, elem);
    if (n < 0)
        return n;
    c->p->nodes[n].idx = bind;
    c->p->nodes[n].a = ix;
    c->p->nodes[n].optype = it;
    return n;
}

static int32_t primary(struct wctx *c, uint8_t *ty) {
    int32_t n;
    if (c->tok.kind == TK_INT) {
        uint64_t v = c->tok.ival;
        uint8_t suf = c->tok.suffix;
        if (suf == 'u') {
            n = node(c, NK_LIT, ZWGPU_WT_U32);
            if (n < 0)
                return n;
            c->p->nodes[n].lit = (uint32_t)v;
        } else if (suf == 'i') {
            if (v > 0x7fffffffu)
                return fail(c, "integer literal out of range for i32");
            n = node(c, NK_LIT, ZWGPU_WT_I32);
            if (n < 0)
                return n;
            c->p->nodes[n].lit = (uint32_t)v;
        } else {
            if (v > 0x7fffffffu)
                return fail(c, "abstract integer literal out of range");
            n = node(c, NK_LIT, ZWGPU_WT_I32);
            if (n < 0)
                return n;
            c->p->nodes[n].lit = (uint32_t)v;
            c->p->nodes[n].flags = NF_ABS;
        }
        *ty = c->p->nodes[n].ty;
        if (lex(c))
            return -ZD_EINVAL;
        return n;
    }
    if (c->tok.kind == TK_FLOAT) {
        union { float f; uint32_t u; } x;
        double d = c->tok.fval;
        n = node(c, NK_LIT, ZWGPU_WT_F32);
        if (n < 0)
            return n;
        x.f = (float)d;
        c->p->nodes[n].lit = x.u;
        if (c->tok.suffix != 'f')
            c->p->nodes[n].flags = NF_ABS;
        *ty = ZWGPU_WT_F32;
        if (lex(c))
            return -ZD_EINVAL;
        return n;
    }
    if (tok_is(c, "true") || tok_is(c, "false")) {
        n = node(c, NK_LIT, ZWGPU_WT_BOOL);
        if (n < 0)
            return n;
        c->p->nodes[n].lit = tok_is(c, "true") ? 1u : 0u;
        *ty = ZWGPU_WT_BOOL;
        if (lex(c))
            return -ZD_EINVAL;
        return n;
    }
    if (tok_is(c, "(")) {
        if (lex(c))
            return -ZD_EINVAL;
        n = expr(c, ty);
        if (n < 0)
            return n;
        if (expect(c, ")"))
            return -ZD_EINVAL;
        return n;
    }
    if (c->tok.kind != TK_IDENT || ident_is_keyword(c))
        return fail(c, "expected an expression");
    {
        struct wtok name = c->tok;
        int t;
        int32_t si;
        if (lex(c))
            return -ZD_EINVAL;
        /* calls: conversions, min, max, abs, arrayLength */
        if (tok_is(c, "(")) {
            if (name.n == 11 && zd_memcmp(name.s, "arrayLength", 11) == 0) {
                int32_t bi;
                if (lex(c) || expect(c, "&"))
                    return -ZD_EINVAL;
                if (c->tok.kind != TK_IDENT)
                    return fail(c, "arrayLength needs a storage array");
                si = sym_find(c, &c->tok);
                if (si < 0 || c->syms[si].kind != SY_ARRAY)
                    return fail(c, "arrayLength needs a storage array");
                bi = c->syms[si].idx;
                if (lex(c) || expect(c, ")"))
                    return -ZD_EINVAL;
                n = node(c, NK_ALEN, ZWGPU_WT_U32);
                if (n < 0)
                    return n;
                c->p->nodes[n].idx = (uint32_t)bi;
                *ty = ZWGPU_WT_U32;
                return n;
            }
            t = type_of_name(&name);
            if (t == ZWGPU_WT_F32 || t == ZWGPU_WT_U32 || t == ZWGPU_WT_I32) {
                uint8_t at = 0;
                int32_t a;
                if (lex(c))
                    return -ZD_EINVAL;
                a = expr(c, &at);
                if (a < 0)
                    return a;
                if (expect(c, ")"))
                    return -ZD_EINVAL;
                if (c->p->nodes[a].flags & NF_ABS) {
                    /* an abstract literal converts to the target type directly */
                    if (c->p->nodes[a].ty == ZWGPU_WT_I32 && t == ZWGPU_WT_F32) {
                        if (materialize(c, a, ZWGPU_WT_F32))
                            return -ZD_EINVAL;
                        *ty = ZWGPU_WT_F32;
                        return a;
                    }
                    if (materialize(c, a, (uint8_t)t))
                        return -ZD_EINVAL;
                    *ty = (uint8_t)t;
                    return a;
                }
                n = node(c, NK_CONV, (uint8_t)t);
                if (n < 0)
                    return n;
                c->p->nodes[n].a = a;
                c->p->nodes[n].optype = at;
                *ty = (uint8_t)t;
                return n;
            }
            if ((name.n == 3 && zd_memcmp(name.s, "min", 3) == 0) ||
                (name.n == 3 && zd_memcmp(name.s, "max", 3) == 0)) {
                uint8_t at = 0, bt = 0;
                int32_t a, b;
                int is_min = name.s[1] == 'i';
                if (lex(c))
                    return -ZD_EINVAL;
                a = expr(c, &at);
                if (a < 0)
                    return a;
                if (expect(c, ","))
                    return -ZD_EINVAL;
                b = expr(c, &bt);
                if (b < 0)
                    return b;
                if (expect(c, ")"))
                    return -ZD_EINVAL;
                if (unify(c, &a, &at, &b, &bt))
                    return -ZD_EINVAL;
                if (!is_numeric(at) || at != bt)
                    return fail(c, "min and max need two numbers of one type");
                n = node(c, NK_MINMAX, at);
                if (n < 0)
                    return n;
                c->p->nodes[n].op = (uint8_t)(is_min ? BO_MIN : BO_MAX);
                c->p->nodes[n].a = a;
                c->p->nodes[n].b = b;
                *ty = at;
                return n;
            }
            if (name.n == 3 && zd_memcmp(name.s, "abs", 3) == 0) {
                uint8_t at = 0;
                int32_t a;
                if (lex(c))
                    return -ZD_EINVAL;
                a = expr(c, &at);
                if (a < 0)
                    return a;
                if (expect(c, ")"))
                    return -ZD_EINVAL;
                if ((c->p->nodes[a].flags & NF_ABS) && materialize(c, a, ZWGPU_WT_I32))
                    return -ZD_EINVAL;
                if ((c->p->nodes[a].flags & NF_ABS))
                    at = ZWGPU_WT_I32;
                if (!is_numeric(at))
                    return fail(c, "abs needs a number");
                n = node(c, NK_ABS, at);
                if (n < 0)
                    return n;
                c->p->nodes[n].a = a;
                *ty = at;
                return n;
            }
            return fail_at(c, name.line, name.col, "unknown function");
        }
        si = sym_find(c, &name);
        if (si < 0)
            return fail_at(c, name.line, name.col, "undeclared identifier");
        {
            const struct wsym *s = &c->syms[si];
            if (s->kind == SY_LOCAL) {
                n = node(c, NK_LOCAL, s->ty);
                if (n < 0)
                    return n;
                c->p->nodes[n].idx = (uint32_t)s->idx;
                *ty = s->ty;
                return n;
            }
            if (s->kind == SY_BUILTIN) {
                uint32_t comp;
                if (!tok_is(c, "."))
                    return fail(c, "a builtin needs a component: .x, .y or .z");
                if (lex(c))
                    return -ZD_EINVAL;
                if (tok_is(c, "x"))
                    comp = 0;
                else if (tok_is(c, "y"))
                    comp = 1;
                else if (tok_is(c, "z"))
                    comp = 2;
                else
                    return fail(c, "expected x, y or z");
                if (lex(c))
                    return -ZD_EINVAL;
                n = node(c, NK_BUILTIN, ZWGPU_WT_U32);
                if (n < 0)
                    return n;
                c->p->nodes[n].idx = (uint32_t)s->idx;
                c->p->nodes[n].comp = (uint8_t)comp;
                *ty = ZWGPU_WT_U32;
                return n;
            }
            if (s->kind == SY_ARRAY) {
                uint8_t elem = s->ty;
                int32_t bi = s->idx;
                if (!tok_is(c, "["))
                    return fail(c, "a storage array needs an index");
                if (lex(c))
                    return -ZD_EINVAL;
                n = index_expr(c, (uint32_t)bi, elem);
                if (n < 0)
                    return n;
                if (expect(c, "]"))
                    return -ZD_EINVAL;
                *ty = elem;
                return n;
            }
        }
        return fail(c, "bad identifier");
    }
}

/* An abstract literal that is not used in a typed context takes its default
 * type: i32 for an integer, f32 for a float.  Other nodes are left alone. */
static int materialize_if_abs(struct wctx *c, int32_t idx, uint8_t *t) {
    if (c->p->nodes[idx].flags & NF_ABS) {
        uint8_t want = c->p->nodes[idx].ty == ZWGPU_WT_F32 ? ZWGPU_WT_F32 : ZWGPU_WT_I32;
        if (materialize(c, idx, want))
            return -ZD_EINVAL;
        *t = want;
    }
    return 0;
}

static int32_t unary(struct wctx *c, uint8_t *ty) {
    if (tok_is(c, "-") || tok_is(c, "!") || tok_is(c, "~")) {
        int kind = tok_is(c, "-") ? UO_NEG : tok_is(c, "!") ? UO_NOT : UO_BITNOT;
        int32_t x, n;
        uint8_t t = 0;
        if (lex(c))
            return -ZD_EINVAL;
        x = unary(c, &t);
        if (x < 0)
            return x;
        if (kind == UO_NEG && c->p->nodes[x].kind == NK_LIT && (t == ZWGPU_WT_I32 || t == ZWGPU_WT_F32)) {
            /* fold the sign into the literal (also keeps -1 abstract) */
            struct zwgpu_wgsl_node *lit = &c->p->nodes[x];
            if (t == ZWGPU_WT_I32)
                lit->lit = 0u - lit->lit;
            else
                lit->lit ^= 0x80000000u;
            *ty = t;
            return x;
        }
        if (kind == UO_NEG) {
            if (materialize_if_abs(c, x, &t))
                return -ZD_EINVAL;
            if (t != ZWGPU_WT_I32 && t != ZWGPU_WT_F32)
                return fail(c, "unary - needs i32 or f32");
        } else if (kind == UO_NOT) {
            if (t != ZWGPU_WT_BOOL)
                return fail(c, "! needs bool");
        } else {
            if (materialize_if_abs(c, x, &t))
                return -ZD_EINVAL;
            if (!is_integer(t))
                return fail(c, "~ needs an integer");
        }
        n = node(c, NK_UN, t);
        if (n < 0)
            return n;
        c->p->nodes[n].op = (uint8_t)kind;
        c->p->nodes[n].a = x;
        *ty = t;
        return n;
    }
    return primary(c, ty);
}

static int32_t binary(struct wctx *c, int minp, uint8_t *ty) {
    int32_t left;
    uint8_t lt = 0;
    left = unary(c, &lt);
    if (left < 0)
        return left;
    for (;;) {
        int op = 0;
        int prec = binop_prec(c, &op);
        int32_t right, n;
        uint8_t rt = 0, res = 0;
        if (!prec || prec < minp)
            break;
        if (lex(c))
            return -ZD_EINVAL;
        right = binary(c, prec + 1, &rt);
        if (right < 0)
            return right;
        if (op == OP_SHL || op == OP_SHR) {
            /* the shift count may have another integer type */
            if (c->p->nodes[left].flags & NF_ABS) {
                if (materialize_if_abs(c, left, &lt))
                    return -ZD_EINVAL;
            }
            if (c->p->nodes[right].flags & NF_ABS) {
                if (materialize(c, right, ZWGPU_WT_I32))
                    return -ZD_EINVAL;
                rt = ZWGPU_WT_I32;
            }
            if (!is_integer(lt) || !is_integer(rt))
                return fail(c, "shift needs integers");
            res = lt;
        } else {
            if (unify(c, &left, &lt, &right, &rt))
                return -ZD_EINVAL;
            if (lt != rt)
                return fail(c, "operands have different types");
            if (bin_result(c, op, lt, &res))
                return -ZD_EINVAL;
        }
        n = node(c, NK_BIN, res);
        if (n < 0)
            return n;
        c->p->nodes[n].op = (uint8_t)op;
        c->p->nodes[n].a = left;
        c->p->nodes[n].b = right;
        c->p->nodes[n].optype = lt;
        left = n;
        lt = res;
    }
    *ty = lt;
    return left;
}

static int32_t expr(struct wctx *c, uint8_t *ty) {
    int32_t r;
    if (++c->nest > 48) {
        c->nest--;
        return fail(c, "expression nested too deeply");
    }
    r = binary(c, 1, ty);
    c->nest--;
    return r;
}

/* ---- statements ------------------------------------------------------------ */

static int32_t block(struct wctx *c);

/* let or var, without the ';'. */
static int32_t decl(struct wctx *c) {
    int is_let = tok_is(c, "let");
    struct wtok name;
    uint8_t hint = 0, ety = 0;
    int32_t init = -1, n, slot;
    if (!tok_is(c, "let") && !tok_is(c, "var"))
        return fail(c, "expected let or var");
    if (lex(c))
        return -ZD_EINVAL;
    if (c->tok.kind != TK_IDENT || ident_is_keyword(c))
        return fail(c, "expected a name");
    name = c->tok;
    if (lex(c))
        return -ZD_EINVAL;
    if (tok_is(c, ":")) {
        if (lex(c) || parse_type(c, &hint))
            return -ZD_EINVAL;
    }
    if (tok_is(c, "=")) {
        if (lex(c))
            return -ZD_EINVAL;
        init = expr(c, &ety);
        if (init < 0)
            return init;
        if (hint) {
            if (c->p->nodes[init].flags & NF_ABS) {
                if (materialize(c, init, hint))
                    return -ZD_EINVAL;
            } else if (ety != hint) {
                return fail(c, "initialiser type does not match the declared type");
            }
            ety = hint;
        } else if (materialize_if_abs(c, init, &ety)) {
            return -ZD_EINVAL;
        }
    } else {
        if (!hint)
            return fail(c, "a declaration needs a type or an initialiser");
        if (is_let)
            return fail(c, "let needs an initialiser");
        ety = hint;
    }
    if (c->p->nlocal >= ZWGPU_WGSL_MAX_LOCALS)
        return fail(c, "too many local variables");
    slot = (int32_t)c->p->nlocal++;
    if (sym_add(c, &name, SY_LOCAL, ety, (uint8_t)!is_let, slot))
        return -ZD_EINVAL;
    n = node(c, S_DECL, ety);
    if (n < 0)
        return n;
    c->p->nodes[n].a = slot;
    c->p->nodes[n].b = init;
    return n;
}

/* An assignment or ++/--, without the ';'. */
static int32_t assign_stmt(struct wctx *c) {
    struct wtok name;
    int32_t si, n, rhs;
    uint8_t lt = 0, rt = 0, res = 0;
    int op = OP_ASSIGN, is_local, slot = 0, bind = 0, ixn = -1;
    if (c->tok.kind != TK_IDENT || ident_is_keyword(c))
        return fail(c, "expected a statement");
    name = c->tok;
    if (lex(c))
        return -ZD_EINVAL;
    si = sym_find(c, &name);
    if (si < 0)
        return fail_at(c, name.line, name.col, "undeclared identifier");
    if (c->syms[si].kind == SY_LOCAL) {
        if (!c->syms[si].mut)
            return fail_at(c, name.line, name.col, "cannot assign to a let");
        is_local = 1;
        lt = c->syms[si].ty;
        slot = c->syms[si].idx;
    } else if (c->syms[si].kind == SY_ARRAY) {
        uint8_t ix = 0;
        if (!c->syms[si].mut)
            return fail_at(c, name.line, name.col, "storage array is read-only");
        if (!tok_is(c, "["))
            return fail(c, "a storage array needs an index to assign");
        if (lex(c))
            return -ZD_EINVAL;
        ixn = expr(c, &ix);
        if (ixn < 0)
            return ixn;
        if (c->p->nodes[ixn].flags & NF_ABS) {
            if (materialize(c, ixn, ZWGPU_WT_I32))
                return -ZD_EINVAL;
            ix = ZWGPU_WT_I32;
        }
        if (ix != ZWGPU_WT_I32 && ix != ZWGPU_WT_U32)
            return fail(c, "index must be i32 or u32");
        if (expect(c, "]"))
            return -ZD_EINVAL;
        is_local = 0;
        lt = c->syms[si].ty;
        bind = c->syms[si].idx;
        (void)ix;
    } else {
        return fail_at(c, name.line, name.col, "not assignable");
    }
    if (tok_is(c, "++") || tok_is(c, "--")) {
        if (!is_integer(lt))
            return fail(c, "++ and -- need an integer");
        op = tok_is(c, "++") ? OP_ADD : OP_SUB;
        if (lex(c))
            return -ZD_EINVAL;
        rhs = node(c, NK_LIT, lt);
        if (rhs < 0)
            return rhs;
        c->p->nodes[rhs].lit = 1u;
    } else {
        static const struct { const char *s; int op; } ops[] = {
            {"=", OP_ASSIGN}, {"+=", OP_ADD}, {"-=", OP_SUB}, {"*=", OP_MUL}, {"/=", OP_DIV}};
        uint32_t i;
        int found = 0;
        for (i = 0; i < sizeof(ops) / sizeof(ops[0]); ++i) {
            if (tok_is(c, ops[i].s)) {
                op = ops[i].op;
                found = 1;
                break;
            }
        }
        if (!found)
            return fail(c, "expected an assignment operator");
        if (lex(c))
            return -ZD_EINVAL;
        rhs = expr(c, &rt);
        if (rhs < 0)
            return rhs;
        if (c->p->nodes[rhs].flags & NF_ABS) {
            if (materialize(c, rhs, lt))
                return -ZD_EINVAL;
        } else if (rt != lt) {
            return fail(c, "assigned value has a different type");
        }
        if (op != OP_ASSIGN && bin_result(c, op, lt, &res))
            return -ZD_EINVAL;
    }
    n = node(c, is_local ? S_ASSIGN_LOCAL : S_ASSIGN_IDX, lt);
    if (n < 0)
        return n;
    c->p->nodes[n].op = (uint8_t)op;
    c->p->nodes[n].b = rhs;
    if (is_local) {
        c->p->nodes[n].a = slot;
    } else {
        c->p->nodes[n].a = ixn;
        c->p->nodes[n].idx = (uint32_t)bind;
    }
    return n;
}

static int32_t if_stmt(struct wctx *c) {
    uint8_t ct = 0;
    int32_t cond, then, els = -1, n;
    if (lex(c))
        return -ZD_EINVAL;
    cond = expr(c, &ct);
    if (cond < 0)
        return cond;
    if (ct != ZWGPU_WT_BOOL)
        return fail(c, "if needs a bool condition");
    then = block(c);
    if (then < 0)
        return then;
    if (tok_is(c, "else")) {
        if (lex(c))
            return -ZD_EINVAL;
        if (tok_is(c, "if"))
            els = if_stmt(c);
        else
            els = block(c);
        if (els < 0)
            return els;
    }
    n = node(c, S_IF, 0);
    if (n < 0)
        return n;
    c->p->nodes[n].a = cond;
    c->p->nodes[n].b = then;
    c->p->nodes[n].c = els;
    return n;
}

static int32_t for_stmt(struct wctx *c) {
    uint32_t save_n = c->nsym, save_blk = c->blk;
    int32_t init = -1, cond = -1, update = -1, body, n;
    uint8_t ct = 0;
    if (lex(c) || expect(c, "("))
        return -ZD_EINVAL;
    c->blk = c->nsym;
    if (tok_is(c, "let") || tok_is(c, "var")) {
        init = decl(c);
        if (init < 0)
            return init;
    } else if (!tok_is(c, ";")) {
        init = assign_stmt(c);
        if (init < 0)
            return init;
    }
    if (expect(c, ";"))
        return -ZD_EINVAL;
    if (!tok_is(c, ";")) {
        cond = expr(c, &ct);
        if (cond < 0)
            return cond;
        if (ct != ZWGPU_WT_BOOL)
            return fail(c, "for needs a bool condition");
    }
    if (expect(c, ";"))
        return -ZD_EINVAL;
    if (!tok_is(c, ")")) {
        update = assign_stmt(c);
        if (update < 0)
            return update;
    }
    if (expect(c, ")"))
        return -ZD_EINVAL;
    c->loop_depth++;
    body = block(c);
    c->loop_depth--;
    c->nsym = save_n;
    c->blk = save_blk;
    if (body < 0)
        return body;
    n = node(c, S_FOR, 0);
    if (n < 0)
        return n;
    c->p->nodes[n].a = init;
    c->p->nodes[n].b = cond;
    c->p->nodes[n].c = update;
    c->p->nodes[n].d = body;
    return n;
}

static int32_t statement(struct wctx *c) {
    int32_t n;
    if (tok_is(c, "let") || tok_is(c, "var")) {
        n = decl(c);
        if (n < 0)
            return n;
        if (expect(c, ";"))
            return -ZD_EINVAL;
        return n;
    }
    if (tok_is(c, "if"))
        return if_stmt(c);
    if (tok_is(c, "for"))
        return for_stmt(c);
    if (tok_is(c, "{"))
        return block(c);
    if (tok_is(c, "return")) {
        if (lex(c) || expect(c, ";"))
            return -ZD_EINVAL;
        return node(c, S_RET, 0);
    }
    if (tok_is(c, "break") || tok_is(c, "continue")) {
        int is_break = tok_is(c, "break");
        if (c->loop_depth == 0)
            return fail(c, "break or continue outside a loop");
        if (lex(c) || expect(c, ";"))
            return -ZD_EINVAL;
        return node(c, is_break ? S_BRK : S_CONT, 0);
    }
    n = assign_stmt(c);
    if (n < 0)
        return n;
    if (expect(c, ";"))
        return -ZD_EINVAL;
    return n;
}

static int32_t block(struct wctx *c) {
    uint32_t save_n = c->nsym, save_blk = c->blk;
    int32_t first = -1, last = -1, n;
    if (++c->nest > 32) {
        c->nest--;
        return fail(c, "blocks nested too deeply");
    }
    if (expect(c, "{")) {
        c->nest--;
        return -ZD_EINVAL;
    }
    c->blk = c->nsym;
    while (!tok_is(c, "}")) {
        if (c->tok.kind == TK_EOF) {
            c->nest--;
            return fail(c, "expected }");
        }
        n = statement(c);
        if (n < 0) {
            c->nest--;
            return n;
        }
        if (first < 0)
            first = n;
        else
            c->p->nodes[last].next = n;
        last = n;
    }
    if (lex(c)) {
        c->nest--;
        return -ZD_EINVAL;
    }
    c->nsym = save_n;
    c->blk = save_blk;
    c->nest--;
    n = node(c, S_BLOCK, 0);
    if (n < 0)
        return n;
    c->p->nodes[n].a = first;
    return n;
}

/* ---- program ----------------------------------------------------------------- */

static int take_int(struct wctx *c, uint32_t *v) {
    if (c->tok.kind != TK_INT || c->tok.suffix != 0 || c->tok.ival > 0x7fffffffu)
        return fail(c, "expected a small integer");
    *v = (uint32_t)c->tok.ival;
    return lex(c);
}

/* The optional ", read" or ", read_write" after storage; default read. */
static int access_mode(struct wctx *c, int *rw) {
    *rw = 0;
    if (!tok_is(c, ","))
        return 0;
    if (lex(c))
        return -ZD_EINVAL;
    if (tok_is(c, "read_write")) {
        *rw = 1;
    } else if (!tok_is(c, "read")) {
        return fail(c, "expected read or read_write");
    }
    return lex(c) ? -ZD_EINVAL : 0;
}

static int parse_global(struct wctx *c, uint32_t group, uint32_t binding) {
    struct wtok name;
    uint8_t elem = 0;
    int rw = 0;
    uint32_t i, bi;
    if (!tok_is(c, "var"))
        return fail(c, "expected var after the binding");
    if (lex(c) || expect(c, "<") || expect(c, "storage"))
        return -ZD_EINVAL;
    if (access_mode(c, &rw))
        return -ZD_EINVAL;
    if (expect(c, ">"))
        return -ZD_EINVAL;
    if (c->tok.kind != TK_IDENT || ident_is_keyword(c))
        return fail(c, "expected a name");
    name = c->tok;
    if (lex(c) || expect(c, ":") || expect(c, "array") || expect(c, "<"))
        return -ZD_EINVAL;
    if (parse_type(c, &elem))
        return -ZD_EINVAL;
    if (elem == ZWGPU_WT_BOOL)
        return fail(c, "storage arrays hold f32, u32 or i32");
    if (expect(c, ">") || expect(c, ";"))
        return -ZD_EINVAL;
    for (i = 0; i < c->p->nbind; ++i) {
        if (c->p->bind[i].group == group && c->p->bind[i].binding == binding)
            return fail(c, "duplicate @group and @binding");
    }
    if (c->p->nbind >= ZWGPU_WGSL_MAX_BINDINGS)
        return fail(c, "too many storage bindings");
    bi = c->p->nbind++;
    c->p->bind[bi].group = group;
    c->p->bind[bi].binding = binding;
    c->p->bind[bi].elem = elem;
    c->p->bind[bi].read_only = (uint8_t)!rw;
    return sym_add(c, &name, SY_ARRAY, elem, (uint8_t)rw, (int32_t)bi) ? -ZD_EINVAL : 0;
}

/* The entry point: attributes, fn name(builtin params) { body }. */
static int parse_entry(struct wctx *c, int *has_compute, int *has_wg) {
    static const char *const bnames[] = {"global_invocation_id", "local_invocation_id", "workgroup_id"};
    uint32_t i;
    int32_t body;
    *has_compute = 0;
    *has_wg = 0;
    /* the first attribute name is the current token */
    for (;;) {
        if (tok_is(c, "compute")) {
            if (*has_compute)
                return fail(c, "duplicate @compute");
            *has_compute = 1;
            if (lex(c))
                return -ZD_EINVAL;
        } else if (tok_is(c, "workgroup_size")) {
            uint32_t v = 0;
            if (*has_wg)
                return fail(c, "duplicate @workgroup_size");
            *has_wg = 1;
            if (lex(c) || expect(c, "("))
                return -ZD_EINVAL;
            c->p->wg[0] = c->p->wg[1] = c->p->wg[2] = 1;
            if (take_int(c, &v) || v == 0)
                return fail(c, "workgroup size must be a positive integer");
            c->p->wg[0] = v;
            if (tok_is(c, ",")) {
                if (lex(c))
                    return -ZD_EINVAL;
                if (!tok_is(c, ")")) {
                    if (take_int(c, &v) || v == 0)
                        return fail(c, "workgroup size must be a positive integer");
                    c->p->wg[1] = v;
                }
                if (tok_is(c, ",")) {
                    if (lex(c))
                        return -ZD_EINVAL;
                    if (!tok_is(c, ")")) {
                        if (take_int(c, &v) || v == 0)
                            return fail(c, "workgroup size must be a positive integer");
                        c->p->wg[2] = v;
                    }
                    if (tok_is(c, ","))
                        if (lex(c))
                            return -ZD_EINVAL;
                }
            }
            if (expect(c, ")"))
                return -ZD_EINVAL;
        } else {
            return fail(c, "unknown attribute");
        }
        if (!tok_is(c, "@"))
            break;
        if (lex(c))
            return -ZD_EINVAL;
    }
    if (!*has_compute)
        return fail(c, "missing @compute");
    if (!*has_wg)
        return fail(c, "missing @workgroup_size");
    if (c->p->wg[0] > 256u || c->p->wg[1] > 256u || c->p->wg[2] > 64u ||
        c->p->wg[0] * c->p->wg[1] * c->p->wg[2] > ZWGPU_WGSL_MAX_WG_THREADS)
        return fail(c, "workgroup size is over the device limit");
    if (!tok_is(c, "fn"))
        return fail(c, "expected fn");
    if (lex(c))
        return -ZD_EINVAL;
    if (c->tok.kind != TK_IDENT || ident_is_keyword(c))
        return fail(c, "expected a function name");
    if (lex(c) || expect(c, "("))
        return -ZD_EINVAL;
    c->blk = c->nsym;
    while (!tok_is(c, ")")) {
        int32_t bi = -1;
        struct wtok pname;
        if (expect(c, "@") || expect(c, "builtin") || expect(c, "("))
            return -ZD_EINVAL;
        for (i = 0; i < 3; ++i) {
            size_t l = zd_str_length(bnames[i]);
            if (c->tok.n == l && zd_memcmp(c->tok.s, bnames[i], l) == 0)
                bi = (int32_t)i;
        }
        if (bi < 0)
            return fail(c, "unknown builtin");
        if (lex(c) || expect(c, ")"))
            return -ZD_EINVAL;
        if (c->tok.kind != TK_IDENT || ident_is_keyword(c))
            return fail(c, "expected a parameter name");
        pname = c->tok;
        if (lex(c) || expect(c, ":") || expect(c, "vec3") || expect(c, "<"))
            return -ZD_EINVAL;
        {
            uint8_t t = 0;
            if (parse_type(c, &t))
                return -ZD_EINVAL;
            if (t != ZWGPU_WT_U32)
                return fail(c, "builtin parameters are vec3<u32>");
        }
        if (expect(c, ">"))
            return -ZD_EINVAL;
        if (sym_add(c, &pname, SY_BUILTIN, ZWGPU_WT_U32, 0, bi))
            return -ZD_EINVAL;
        if (tok_is(c, ","))
            if (lex(c))
                return -ZD_EINVAL;
    }
    if (lex(c))
        return -ZD_EINVAL;
    if (tok_is(c, "->"))
        return fail(c, "return types are not supported");
    body = block(c);
    if (body < 0)
        return body;
    c->p->body = body;
    return 0;
}

static int parse_program(struct wctx *c) {
    int seen_entry = 0;
    while (c->tok.kind != TK_EOF) {
        if (tok_is(c, "@")) {
            if (lex(c))
                return -ZD_EINVAL;
            if (tok_is(c, "group")) {
                uint32_t g = 0, b = 0;
                if (seen_entry)
                    return fail(c, "declarations must come before the entry point");
                if (lex(c) || expect(c, "("))
                    return -ZD_EINVAL;
                if (take_int(c, &g) || expect(c, ")"))
                    return -ZD_EINVAL;
                if (expect(c, "@") || expect(c, "binding") || expect(c, "("))
                    return -ZD_EINVAL;
                if (take_int(c, &b) || expect(c, ")"))
                    return -ZD_EINVAL;
                if (parse_global(c, g, b))
                    return -ZD_EINVAL;
            } else {
                int has_compute = 0, has_wg = 0;
                if (seen_entry)
                    return fail(c, "only one entry point is supported");
                seen_entry = 1;
                if (parse_entry(c, &has_compute, &has_wg))
                    return -ZD_EINVAL;
                if (c->tok.kind != TK_EOF)
                    return fail(c, "only one entry point is supported");
            }
        } else if (tok_is(c, "fn")) {
            return fail(c, "functions other than the entry point are not supported");
        } else if (tok_is(c, "var")) {
            return fail(c, "module-scope var needs @group and @binding");
        } else if (tok_is(c, "const") || tok_is(c, "struct") || tok_is(c, "override")) {
            return fail(c, "this declaration is not supported");
        } else {
            return fail(c, "expected a declaration");
        }
    }
    if (!seen_entry)
        return fail(c, "no entry point");
    return 0;
}

int zwgpu_wgsl_compile(struct zwgpu_wgsl_prog *p, const char *src, size_t len, struct zwgpu_wgsl_error *err) {
    struct wctx *c = &g_c;
    int r;
    if (!p || !src)
        return -ZD_EINVAL;
    if (err)
        zd_memset(err, 0, sizeof(*err));
    zd_memset(p, 0, sizeof(*p));
    zd_memset(c, 0, sizeof(*c));
    p->body = -1;
    c->p = p;
    c->err = err;
    c->lx.src = src;
    c->lx.len = len;
    c->lx.line = 1;
    c->lx.col = 1;
    r = lex(c);
    if (!r)
        r = parse_program(c);
    if (r)
        return r;
    p->ok = 1;
    return 0;
}

/* ---- interpreter -------------------------------------------------------------- */

struct wval {
    uint8_t ty;
    uint32_t b; /* bits: u32, i32, f32 bit pattern, or bool 0/1 */
};

enum { RUN_NONE = 0, RUN_RET = 1, RUN_BRK = 2, RUN_CONT = 3 };

static uint32_t fbits(float f) {
    union { float f; uint32_t u; } x;
    x.f = f;
    return x.u;
}

static float ffrom(uint32_t b) {
    union { float f; uint32_t u; } x;
    x.u = b;
    return x.f;
}

static int step(struct zwgpu_wgsl_prog *p) {
    if (++p->steps > ZWGPU_WGSL_MAX_STEPS) {
        p->trap = 1;
        return 0;
    }
    return 1;
}

static struct wval binop(int op, uint8_t t, struct wval x, struct wval y) {
    struct wval r;
    uint32_t a = x.b, b = y.b;
    int32_t sa = (int32_t)a, sb = (int32_t)b;
    r.ty = t;
    r.b = 0;
    switch (op) {
    case OP_ADD:
        r.b = t == ZWGPU_WT_F32 ? fbits(ffrom(a) + ffrom(b)) : a + b;
        break;
    case OP_SUB:
        r.b = t == ZWGPU_WT_F32 ? fbits(ffrom(a) - ffrom(b)) : a - b;
        break;
    case OP_MUL:
        r.b = t == ZWGPU_WT_F32 ? fbits(ffrom(a) * ffrom(b)) : a * b;
        break;
    case OP_DIV:
        if (t == ZWGPU_WT_F32)
            r.b = fbits(ffrom(a) / ffrom(b));
        else if (t == ZWGPU_WT_U32)
            r.b = b == 0 ? a : a / b;
        else if (b == 0 || (a == 0x80000000u && b == 0xffffffffu))
            r.b = a;
        else
            r.b = (uint32_t)(sa / sb);
        break;
    case OP_MOD:
        if (t == ZWGPU_WT_U32)
            r.b = b == 0 ? 0 : a % b;
        else if (b == 0 || (a == 0x80000000u && b == 0xffffffffu))
            r.b = 0;
        else
            r.b = (uint32_t)(sa % sb);
        break;
    case OP_AND:
        r.b = a & b;
        break;
    case OP_OR:
        r.b = a | b;
        break;
    case OP_XOR:
        r.b = a ^ b;
        break;
    case OP_SHL:
        r.b = a << (b & 31u);
        break;
    case OP_SHR:
        r.b = t == ZWGPU_WT_I32 ? (uint32_t)(sa >> (b & 31u)) : a >> (b & 31u);
        break;
    case OP_LT:
    case OP_LE:
    case OP_GT:
    case OP_GE:
    case OP_EQ:
    case OP_NE: {
        int lt, eq;
        if (t == ZWGPU_WT_F32) {
            float fa = ffrom(a), fb = ffrom(b);
            lt = fa < fb;
            eq = fa == fb;
        } else if (t == ZWGPU_WT_I32) {
            lt = sa < sb;
            eq = sa == sb;
        } else {
            lt = a < b;
            eq = a == b;
        }
        r.ty = ZWGPU_WT_BOOL;
        switch (op) {
        case OP_LT: r.b = lt; break;
        case OP_LE: r.b = lt || eq; break;
        case OP_GT: r.b = !lt && !eq; break;
        case OP_GE: r.b = !lt; break;
        case OP_EQ: r.b = eq; break;
        default: r.b = !eq; break;
        }
        break;
    }
    case OP_LAND:
        r.ty = ZWGPU_WT_BOOL;
        r.b = a && b;
        break;
    case OP_LOR:
        r.ty = ZWGPU_WT_BOOL;
        r.b = a || b;
        break;
    default:
        break;
    }
    return r;
}

/* Conversion between the numeric types and bool.  Float to integer saturates. */
static uint32_t convert(struct wval x, uint8_t to) {
    if (x.ty == ZWGPU_WT_F32) {
        float f = ffrom(x.b);
        if (to == ZWGPU_WT_F32)
            return x.b;
        if (f != f)
            return 0;
        if (to == ZWGPU_WT_I32) {
            if (f >= 2147483648.0f)
                return 0x7fffffffu;
            if (f <= -2147483648.0f)
                return 0x80000000u;
            return (uint32_t)(int32_t)f;
        }
        if (f <= 0.0f)
            return 0;
        if (f >= 4294967296.0f)
            return 0xffffffffu;
        return (uint32_t)f;
    }
    if (to == ZWGPU_WT_F32) {
        if (x.ty == ZWGPU_WT_I32)
            return fbits((float)(int32_t)x.b);
        return fbits((float)x.b);
    }
    return x.b;
}

static uint32_t load_elem(const uint8_t *d, uint32_t k) {
    const uint8_t *q = d + (size_t)k * 4u;
    return (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
}

static void store_elem(uint8_t *d, uint32_t k, uint32_t v) {
    uint8_t *q = d + (size_t)k * 4u;
    q[0] = (uint8_t)v;
    q[1] = (uint8_t)(v >> 8);
    q[2] = (uint8_t)(v >> 16);
    q[3] = (uint8_t)(v >> 24);
}

/* Index of a storage access, or -1 when it is out of bounds. */
static int64_t elem_index(const struct zwgpu_wgsl_prog *p, uint32_t bind, struct wval ix) {
    int64_t k = ix.ty == ZWGPU_WT_I32 ? (int64_t)(int32_t)ix.b : (int64_t)ix.b;
    if (k < 0 || k >= (int64_t)p->rt_len[bind])
        return -1;
    return k;
}

static struct wval ev(struct zwgpu_wgsl_prog *p, int32_t i) {
    struct wval r;
    const struct zwgpu_wgsl_node *n;
    r.ty = 0;
    r.b = 0;
    if (!step(p))
        return r;
    n = &p->nodes[i];
    switch (n->kind) {
    case NK_LIT:
        r.ty = n->ty;
        r.b = n->lit;
        return r;
    case NK_LOCAL:
        r.ty = n->ty;
        r.b = p->locals[n->idx];
        return r;
    case NK_BUILTIN:
        r.ty = ZWGPU_WT_U32;
        r.b = p->ids[n->idx][n->comp];
        return r;
    case NK_ALEN:
        r.ty = ZWGPU_WT_U32;
        r.b = p->rt_len[n->idx];
        return r;
    case NK_INDEX: {
        struct wval ix = ev(p, n->a);
        int64_t k;
        ix.ty = n->optype;
        r.ty = n->ty;
        k = elem_index(p, n->idx, ix);
        if (k < 0) {
            p->oob_count++;
            r.b = 0;
            return r;
        }
        r.b = load_elem(p->rt_data[n->idx], (uint32_t)k);
        return r;
    }
    case NK_UN: {
        struct wval x = ev(p, n->a);
        r.ty = n->ty;
        if (n->op == UO_NEG)
            r.b = x.ty == ZWGPU_WT_F32 ? (x.b ^ 0x80000000u) : (0u - x.b);
        else if (n->op == UO_NOT)
            r.b = !x.b;
        else
            r.b = ~x.b;
        return r;
    }
    case NK_BIN: {
        struct wval x, y;
        if (n->op == OP_LAND || n->op == OP_LOR) {
            x = ev(p, n->a);
            if (n->op == OP_LAND && !x.b) {
                r.ty = ZWGPU_WT_BOOL;
                r.b = 0;
                return r;
            }
            if (n->op == OP_LOR && x.b) {
                r.ty = ZWGPU_WT_BOOL;
                r.b = 1;
                return r;
            }
            y = ev(p, n->b);
            r.ty = ZWGPU_WT_BOOL;
            r.b = y.b != 0;
            return r;
        }
        x = ev(p, n->a);
        y = ev(p, n->b);
        r = binop(n->op, n->optype, x, y);
        r.ty = n->ty;
        return r;
    }
    case NK_CONV: {
        struct wval x = ev(p, n->a);
        r.ty = n->ty;
        r.b = convert(x, n->ty);
        return r;
    }
    case NK_ABS: {
        struct wval x = ev(p, n->a);
        r.ty = n->ty;
        if (n->ty == ZWGPU_WT_F32)
            r.b = x.b & 0x7fffffffu;
        else if (n->ty == ZWGPU_WT_I32 && (int32_t)x.b < 0)
            r.b = 0u - x.b;
        else
            r.b = x.b;
        return r;
    }
    case NK_MINMAX: {
        struct wval x = ev(p, n->a), y = ev(p, n->b);
        struct wval lt;
        r.ty = n->ty;
        lt = binop(OP_LT, n->ty, x, y);
        if (n->op == BO_MIN)
            r.b = lt.b ? x.b : y.b;
        else
            r.b = lt.b ? y.b : x.b;
        return r;
    }
    default:
        return r;
    }
}

static int run(struct zwgpu_wgsl_prog *p, int32_t i) {
    const struct zwgpu_wgsl_node *n;
    if (i < 0 || !step(p))
        return RUN_NONE;
    n = &p->nodes[i];
    switch (n->kind) {
    case S_BLOCK: {
        int32_t s;
        for (s = n->a; s >= 0; s = p->nodes[s].next) {
            int f = run(p, s);
            if (f || p->trap)
                return f;
        }
        return RUN_NONE;
    }
    case S_DECL: {
        struct wval v;
        v.ty = n->ty;
        v.b = 0;
        if (n->b >= 0)
            v = ev(p, n->b);
        p->locals[n->a] = v.b;
        return RUN_NONE;
    }
    case S_ASSIGN_LOCAL: {
        struct wval v = ev(p, n->b);
        if (n->op != OP_ASSIGN) {
            struct wval cur;
            cur.ty = n->ty;
            cur.b = p->locals[n->a];
            v = binop(n->op, n->ty, cur, v);
        }
        p->locals[n->a] = v.b;
        return RUN_NONE;
    }
    case S_ASSIGN_IDX: {
        struct wval ix = ev(p, n->a), v;
        int64_t k;
        ix.ty = p->nodes[n->a].ty;
        k = elem_index(p, n->idx, ix);
        v = ev(p, n->b);
        if (k < 0) {
            p->oob_count++;
            return RUN_NONE;
        }
        if (n->op != OP_ASSIGN) {
            struct wval cur;
            cur.ty = n->ty;
            cur.b = load_elem(p->rt_data[n->idx], (uint32_t)k);
            v = binop(n->op, n->ty, cur, v);
        }
        store_elem(p->rt_data[n->idx], (uint32_t)k, v.b);
        return RUN_NONE;
    }
    case S_IF: {
        struct wval c = ev(p, n->a);
        if (p->trap)
            return RUN_NONE;
        if (c.b)
            return run(p, n->b);
        return run(p, n->c);
    }
    case S_FOR:
        run(p, n->a);
        if (p->trap)
            return RUN_NONE;
        for (;;) {
            if (n->b >= 0) {
                struct wval c = ev(p, n->b);
                if (p->trap || !c.b)
                    break;
            }
            {
                int f = run(p, n->d);
                if (f == RUN_RET)
                    return RUN_RET;
                if (f == RUN_BRK)
                    break;
            }
            if (p->trap)
                return RUN_NONE;
            run(p, n->c);
            if (p->trap)
                return RUN_NONE;
        }
        return RUN_NONE;
    case S_RET:
        return RUN_RET;
    case S_BRK:
        return RUN_BRK;
    case S_CONT:
        return RUN_CONT;
    default:
        return RUN_NONE;
    }
}

int zwgpu_wgsl_dispatch(struct zwgpu_wgsl_prog *p, const struct zwgpu_wgsl_bind *binds, uint32_t nbinds,
                        uint32_t gx, uint32_t gy, uint32_t gz) {
    uint32_t i, x, y, z, lx, ly, lz;
    if (!p || !p->ok)
        return -ZD_ESTATE;
    if (nbinds && !binds)
        return -ZD_EINVAL;
    if (gx > 65535u || gy > 65535u || gz > 65535u)
        return -ZD_EINVAL;
    if (gx == 0 || gy == 0 || gz == 0)
        return 0;
    for (i = 0; i < p->nbind; ++i) {
        uint32_t k;
        const struct zwgpu_wgsl_bind *b = NULL;
        for (k = 0; k < nbinds; ++k) {
            if (binds[k].group == p->bind[i].group && binds[k].binding == p->bind[i].binding) {
                b = &binds[k];
                break;
            }
        }
        if (!b)
            return -ZD_ENOENT;
        if (!b->data || b->size % 4u != 0)
            return -ZD_EINVAL;
        p->rt_data[i] = b->data;
        p->rt_len[i] = b->size / 4u;
    }
    for (z = 0; z < gz; ++z)
        for (y = 0; y < gy; ++y)
            for (x = 0; x < gx; ++x)
                for (lz = 0; lz < p->wg[2]; ++lz)
                    for (ly = 0; ly < p->wg[1]; ++ly)
                        for (lx = 0; lx < p->wg[0]; ++lx) {
                            p->ids[0][0] = x * p->wg[0] + lx;
                            p->ids[0][1] = y * p->wg[1] + ly;
                            p->ids[0][2] = z * p->wg[2] + lz;
                            p->ids[1][0] = lx;
                            p->ids[1][1] = ly;
                            p->ids[1][2] = lz;
                            p->ids[2][0] = x;
                            p->ids[2][1] = y;
                            p->ids[2][2] = z;
                            p->steps = 0;
                            p->trap = 0;
                            run(p, p->body);
                            if (p->trap)
                                return -ZD_EOVERFLOW;
                        }
    return 0;
}
