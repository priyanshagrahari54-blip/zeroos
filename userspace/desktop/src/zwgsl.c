#include <zeroos/desktop/zwgsl.h>

enum zw_ty { TY_ERR = -1, TY_VOID = 0, TY_BOOL, TY_INT, TY_FLOAT, TY_VEC2, TY_VEC3, TY_VEC4, TY_SAMPLER2D };
enum zw_tk { TK_EOF, TK_IDENT, TK_INT, TK_FLOAT, TK_PUNCT };
enum zw_qual { Q_LOCAL, Q_CONST, Q_IN, Q_OUT, Q_UNIFORM, Q_PARAM };
enum zw_op { OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_LT, OP_GT, OP_LE, OP_GE, OP_EQ, OP_NE, OP_AND, OP_OR };
enum zw_bi { BI_GEN1, BI_GEN2, BI_DOT, BI_LEN, BI_TEX };

struct zw_tok {
    int kind;
    const char *s;
    size_t n;
    uint32_t line, col;
};

struct zw_lex {
    size_t pos;
    uint32_t line, col;
};

struct zw_sym {
    const char *name;
    size_t nlen;
    int ty;
    int qual;
};

struct zw_fn {
    const char *name;
    size_t nlen;
    int ret;
    int np;
    int pt[4];
};

struct zw_ctx {
    const char *src;
    size_t len;
    struct zw_lex lx;
    struct zw_tok tok;
    int stage;
    struct zwgsl_error *err;
    struct zwgsl_info *info;
    struct zw_sym syms[ZWGSL_MAX_SYMS];
    uint32_t nsym, scope_start;
    struct zw_fn fns[ZWGSL_MAX_FUNCS];
    uint32_t nfn;
    int cur_ret;
    int precision_float;
    uint32_t nest;
};

static int fail_at(struct zw_ctx *c, uint32_t line, uint32_t col, const char *msg, int code) {
    size_t i = 0;
    c->err->line = line;
    c->err->col = col;
    while (msg[i] && i + 1 < ZWGSL_ERR_MSG) {
        c->err->msg[i] = msg[i];
        ++i;
    }
    c->err->msg[i] = '\0';
    return -code;
}

static int fail(struct zw_ctx *c, const char *msg) {
    return fail_at(c, c->tok.line, c->tok.col, msg, ZD_EINVAL);
}

static int is_alpha(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

static int is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

static int is_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f' || ch == '\v';
}

/* Reads the next token into c->tok.  Comments and white space are skipped. */
static int lex_next(struct zw_ctx *c) {
    struct zw_lex *l = &c->lx;
    const char *s = c->src;
    size_t n = c->len, start, k;
    struct zw_tok *t = &c->tok;
    for (;;) {
        if (l->pos >= n)
            break;
        if (s[l->pos] == '\n') {
            ++l->line;
            l->col = 1;
            ++l->pos;
        } else if (is_space(s[l->pos])) {
            ++l->col;
            ++l->pos;
        } else if (s[l->pos] == '/' && l->pos + 1 < n && s[l->pos + 1] == '/') {
            while (l->pos < n && s[l->pos] != '\n') {
                ++l->col;
                ++l->pos;
            }
        } else if (s[l->pos] == '/' && l->pos + 1 < n && s[l->pos + 1] == '*') {
            uint32_t bl = l->line, bc = l->col;
            l->pos += 2;
            l->col += 2;
            for (;;) {
                if (l->pos + 1 >= n)
                    return fail_at(c, bl, bc, "unterminated comment", ZD_EINVAL);
                if (s[l->pos] == '*' && s[l->pos + 1] == '/') {
                    l->pos += 2;
                    l->col += 2;
                    break;
                }
                if (s[l->pos] == '\n') {
                    ++l->line;
                    l->col = 1;
                } else {
                    ++l->col;
                }
                ++l->pos;
            }
        } else {
            break;
        }
    }
    t->line = l->line;
    t->col = l->col;
    t->s = s + l->pos;
    t->n = 0;
    if (l->pos >= n) {
        t->kind = TK_EOF;
        return 0;
    }
    start = l->pos;
    if (is_alpha(s[start])) {
        k = start;
        while (k < n && (is_alpha(s[k]) || is_digit(s[k])))
            ++k;
        t->kind = TK_IDENT;
    } else if (is_digit(s[start]) || (s[start] == '.' && start + 1 < n && is_digit(s[start + 1]))) {
        int is_float = 0;
        k = start;
        if (s[k] == '0' && k + 1 < n && (s[k + 1] == 'x' || s[k + 1] == 'X')) {
            k += 2;
            while (k < n && ((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'f') ||
                             (s[k] >= 'A' && s[k] <= 'F')))
                ++k;
            if (k == start + 2)
                return fail_at(c, t->line, t->col, "bad hex literal", ZD_EINVAL);
        } else {
            while (k < n && is_digit(s[k]))
                ++k;
            if (k < n && s[k] == '.') {
                is_float = 1;
                ++k;
                while (k < n && is_digit(s[k]))
                    ++k;
            }
            if (k < n && (s[k] == 'e' || s[k] == 'E')) {
                is_float = 1;
                ++k;
                if (k < n && (s[k] == '+' || s[k] == '-'))
                    ++k;
                if (k >= n || !is_digit(s[k]))
                    return fail_at(c, t->line, t->col, "bad exponent", ZD_EINVAL);
                while (k < n && is_digit(s[k]))
                    ++k;
            }
        }
        if (k < n && (is_alpha(s[k]) || is_digit(s[k])))
            return fail_at(c, t->line, t->col, "numeric suffixes are not supported", ZD_EINVAL);
        t->kind = is_float ? TK_FLOAT : TK_INT;
    } else {
        static const char *const two[] = {"<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/="};
        static const char one[] = "(){};,.=+-*/<>!:#";
        size_t i;
        k = start + 1;
        for (i = 0; i < sizeof(two) / sizeof(two[0]); ++i) {
            if (start + 1 < n && s[start] == two[i][0] && s[start + 1] == two[i][1]) {
                k = start + 2;
                break;
            }
        }
        if (k == start + 1) {
            size_t j;
            int found = 0;
            for (j = 0; one[j]; ++j) {
                if (s[start] == one[j]) {
                    found = 1;
                    break;
                }
            }
            if (!found)
                return fail_at(c, t->line, t->col, "unexpected character", ZD_EINVAL);
        }
        t->kind = TK_PUNCT;
    }
    t->n = k - start;
    t->s = s + start;
    l->col += (uint32_t)(k - start);
    l->pos = k;
    return 0;
}

static int tok_eq(const struct zw_tok *t, const char *w) {
    size_t n = zd_str_length(w);
    return t->n == n && zd_memcmp(t->s, w, n) == 0;
}

static int at_punct(const struct zw_ctx *c, const char *w) {
    return c->tok.kind == TK_PUNCT && tok_eq(&c->tok, w);
}

static int at_word(const struct zw_ctx *c, const char *w) {
    return c->tok.kind == TK_IDENT && tok_eq(&c->tok, w);
}

static int expect(struct zw_ctx *c, const char *w, const char *msg) {
    if (!at_punct(c, w))
        return fail(c, msg);
    return lex_next(c);
}

static int ty_of_tok(const struct zw_tok *t) {
    if (t->kind != TK_IDENT)
        return TY_ERR;
    if (tok_eq(t, "void"))
        return TY_VOID;
    if (tok_eq(t, "bool"))
        return TY_BOOL;
    if (tok_eq(t, "int"))
        return TY_INT;
    if (tok_eq(t, "float"))
        return TY_FLOAT;
    if (tok_eq(t, "vec2"))
        return TY_VEC2;
    if (tok_eq(t, "vec3"))
        return TY_VEC3;
    if (tok_eq(t, "vec4"))
        return TY_VEC4;
    if (tok_eq(t, "sampler2D"))
        return TY_SAMPLER2D;
    return TY_ERR;
}

static int is_vec(int t) {
    return t == TY_VEC2 || t == TY_VEC3 || t == TY_VEC4;
}

static int is_scalar(int t) {
    return t == TY_BOOL || t == TY_INT || t == TY_FLOAT;
}

static int vec_size(int t) {
    return t == TY_VEC2 ? 2 : t == TY_VEC3 ? 3 : t == TY_VEC4 ? 4 : 1;
}

static int is_float_like(int t) {
    return t == TY_FLOAT || is_vec(t);
}

/* Consumes one type name.  A float type needs a default precision in fragment
 * shaders (ES 3.00 section 4.5.3). */
/* Samplers are accepted only for uniform globals (parse_external). */
static int take_type_any(struct zw_ctx *c, int *ty) {
    int t = ty_of_tok(&c->tok);
    if (t == TY_ERR)
        return fail(c, "expected a type");
    if (t == TY_FLOAT && c->stage == ZWGSL_STAGE_FRAGMENT && !c->precision_float)
        return fail(c, "fragment shader needs a float precision (precision mediump float;) first");
    *ty = t;
    return lex_next(c);
}

static int take_type(struct zw_ctx *c, int *ty) {
    if (ty_of_tok(&c->tok) == TY_SAMPLER2D)
        return fail(c, "sampler2D is allowed only as a uniform global");
    return take_type_any(c, ty);
}

static int sym_find(const struct zw_ctx *c, const char *name, size_t nlen) {
    uint32_t i = c->nsym;
    while (i-- > 0) {
        if (c->syms[i].nlen == nlen && zd_memcmp(c->syms[i].name, name, nlen) == 0)
            return (int)i;
    }
    return -1;
}

static int fn_find(const struct zw_ctx *c, const char *name, size_t nlen) {
    uint32_t i;
    for (i = 0; i < c->nfn; ++i) {
        if (c->fns[i].nlen == nlen && zd_memcmp(c->fns[i].name, name, nlen) == 0)
            return (int)i;
    }
    return -1;
}

static int bi_find(const char *name, size_t nlen) {
    static const struct {
        const char *name;
        int kind;
    } table[] = {
        {"sin", BI_GEN1},   {"cos", BI_GEN1},       {"sqrt", BI_GEN1},   {"abs", BI_GEN1},
        {"floor", BI_GEN1}, {"fract", BI_GEN1},     {"normalize", BI_GEN1},
        {"min", BI_GEN2},   {"max", BI_GEN2},       {"dot", BI_DOT},     {"length", BI_LEN},
        {"texture", BI_TEX},
    };
    size_t i;
    for (i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
        size_t l = zd_str_length(table[i].name);
        if (l == nlen && zd_memcmp(table[i].name, name, nlen) == 0)
            return table[i].kind;
    }
    return -1;
}

static int sym_declare(struct zw_ctx *c, const struct zw_tok *name, int ty, int qual) {
    uint32_t i;
    for (i = c->scope_start; i < c->nsym; ++i) {
        if (c->syms[i].nlen == name->n && zd_memcmp(c->syms[i].name, name->s, name->n) == 0)
            return fail(c, "redeclaration in the same scope");
    }
    if (c->nsym >= ZWGSL_MAX_SYMS)
        return fail_at(c, name->line, name->col, "too many variables", ZD_ENOSPC);
    c->syms[c->nsym].name = name->s;
    c->syms[c->nsym].nlen = name->n;
    c->syms[c->nsym].ty = ty;
    c->syms[c->nsym].qual = qual;
    ++c->nsym;
    return 0;
}

static int binop_ty(int op, int a, int b) {
    if (op <= OP_DIV) {
        if (a == b && (a == TY_INT || a == TY_FLOAT || is_vec(a)))
            return a;
        if (a == TY_FLOAT && is_vec(b))
            return b;
        if (is_vec(a) && b == TY_FLOAT)
            return a;
        return TY_ERR;
    }
    if (op <= OP_GE)
        return (a == b && (a == TY_INT || a == TY_FLOAT)) ? TY_BOOL : TY_ERR;
    if (op <= OP_NE)
        return (a == b && a != TY_VOID) ? TY_BOOL : TY_ERR;
    return (a == TY_BOOL && b == TY_BOOL) ? TY_BOOL : TY_ERR;
}

/* Binary operators with precedence: || 1, && 2, equality 3, relational 4,
 * additive 5, multiplicative 6. */
static int binop_of(const struct zw_tok *t, int *op, int *prec) {
    static const struct {
        const char *text;
        int op, prec;
    } table[] = {
        {"||", OP_OR, 1}, {"&&", OP_AND, 2}, {"==", OP_EQ, 3}, {"!=", OP_NE, 3},
        {"<", OP_LT, 4},  {">", OP_GT, 4},   {"<=", OP_LE, 4}, {">=", OP_GE, 4},
        {"+", OP_ADD, 5}, {"-", OP_SUB, 5},  {"*", OP_MUL, 6}, {"/", OP_DIV, 6},
    };
    size_t i;
    if (t->kind != TK_PUNCT)
        return 0;
    for (i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
        if (tok_eq(t, table[i].text)) {
            *op = table[i].op;
            *prec = table[i].prec;
            return 1;
        }
    }
    return 0;
}

static int swz_index(char ch) {
    switch (ch) {
    case 'x': case 'r': case 's': return 0;
    case 'y': case 'g': case 't': return 1;
    case 'z': case 'b': case 'p': return 2;
    case 'w': case 'a': case 'q': return 3;
    default: return -1;
    }
}

static int swz_set(char ch) {
    switch (ch) {
    case 'x': case 'y': case 'z': case 'w': return 0;
    case 'r': case 'g': case 'b': case 'a': return 1;
    default: return 2; /* s t p q */
    }
}

static int swizzle_ty(struct zw_ctx *c, int base, const char *s, size_t n, int unique, int *out) {
    uint32_t seen = 0;
    size_t i;
    int size;
    if (!is_vec(base))
        return fail(c, "swizzle on a non-vector");
    if (n < 1 || n > 4)
        return fail(c, "swizzle must have 1 to 4 components");
    size = vec_size(base);
    for (i = 0; i < n; ++i) {
        int idx = swz_index(s[i]);
        if (idx < 0 || swz_set(s[i]) != swz_set(s[0]))
            return fail(c, "bad swizzle component");
        if (idx >= size)
            return fail(c, "swizzle component is outside the vector");
        if (unique && (seen & (1u << idx)))
            return fail(c, "repeated component in an assignment swizzle");
        seen |= 1u << idx;
    }
    *out = n == 1 ? TY_FLOAT : n == 2 ? TY_VEC2 : n == 3 ? TY_VEC3 : TY_VEC4;
    return 0;
}

static int ctor_ty(struct zw_ctx *c, int target, const int *at, int n) {
    int i, total = 0;
    if (is_scalar(target)) {
        if (n != 1 || at[0] == TY_VOID)
            return fail(c, "scalar constructor takes one argument");
        return target;
    }
    if (n == 1 && is_scalar(at[0]))
        return target;
    if (n == 1 && is_vec(at[0]) && vec_size(at[0]) >= vec_size(target))
        return target;
    for (i = 0; i < n; ++i) {
        if (is_scalar(at[i]))
            total += 1;
        else if (is_vec(at[i]))
            total += vec_size(at[i]);
        else
            return fail(c, "bad constructor argument");
    }
    if (total != vec_size(target))
        return fail(c, "wrong number of components in constructor");
    return target;
}

static int builtin_ty(struct zw_ctx *c, int kind, const int *at, int n) {
    switch (kind) {
    case BI_GEN1:
        if (n == 1 && is_float_like(at[0]))
            return at[0];
        break;
    case BI_GEN2:
        if (n == 2 && at[0] == at[1] && is_float_like(at[0]))
            return at[0];
        if (n == 2 && is_vec(at[0]) && at[1] == TY_FLOAT)
            return at[0];
        break;
    case BI_DOT:
        if (n == 2 && is_vec(at[0]) && at[0] == at[1])
            return TY_FLOAT;
        break;
    case BI_LEN:
        if (n == 1 && is_float_like(at[0]))
            return TY_FLOAT;
        break;
    case BI_TEX:
        if (n == 2 && at[0] == TY_SAMPLER2D && at[1] == TY_VEC2)
            return TY_VEC4;
        break;
    default:
        break;
    }
    return fail(c, "no built-in overload matches these arguments");
}

static int enter(struct zw_ctx *c) {
    if (++c->nest > ZWGSL_MAX_NEST)
        return fail_at(c, c->tok.line, c->tok.col, "expression or block nesting too deep", ZD_ENOSPC);
    return 0;
}

static void leave(struct zw_ctx *c) {
    --c->nest;
}

static int parse_assign(struct zw_ctx *c, int *ty);

/* The comma operator is not supported, so an expression is an assignment. */
static int parse_expr(struct zw_ctx *c, int *ty) {
    return parse_assign(c, ty);
}

/* Parses "( args )" into at[]; at most max arguments. */
static int parse_args(struct zw_ctx *c, int *at, int max, int *count) {
    int n = 0, t, r;
    r = expect(c, "(", "expected '('");
    if (r)
        return r;
    if (at_punct(c, ")")) {
        *count = 0;
        return lex_next(c);
    }
    for (;;) {
        if (n >= max)
            return fail(c, "too many arguments");
        r = parse_expr(c, &t);
        if (r)
            return r;
        at[n++] = t;
        if (!at_punct(c, ","))
            break;
        r = lex_next(c);
        if (r)
            return r;
    }
    r = expect(c, ")", "expected ')'");
    if (r)
        return r;
    *count = n;
    return 0;
}

static int parse_primary(struct zw_ctx *c, int *ty) {
    struct zw_tok t = c->tok;
    int r, at[4], n = 0, tt;
    if (t.kind == TK_INT) {
        *ty = TY_INT;
        return lex_next(c);
    }
    if (t.kind == TK_FLOAT) {
        *ty = TY_FLOAT;
        return lex_next(c);
    }
    if (at_punct(c, "(")) {
        r = enter(c);
        if (r)
            return r;
        r = lex_next(c);
        if (!r)
            r = parse_expr(c, ty);
        if (!r)
            r = expect(c, ")", "expected ')'");
        leave(c);
        return r;
    }
    if (t.kind != TK_IDENT)
        return fail(c, "expected an expression");
    if (tok_eq(&t, "true") || tok_eq(&t, "false")) {
        *ty = TY_BOOL;
        return lex_next(c);
    }
    tt = ty_of_tok(&t);
    if (tt != TY_ERR) {
        if (tt == TY_VOID)
            return fail(c, "void is not a constructor");
        r = take_type(c, &tt);
        if (r)
            return r;
        if (!at_punct(c, "("))
            return fail(c, "expected '(' after a type name");
        r = parse_args(c, at, 4, &n);
        if (r)
            return r;
        r = ctor_ty(c, tt, at, n);
        if (r < 0)
            return r;
        *ty = r;
        return 0;
    }
    r = lex_next(c);
    if (r)
        return r;
    if (at_punct(c, "(")) {
        int fi = fn_find(c, t.s, t.n);
        if (fi >= 0) {
            struct zw_fn *f = &c->fns[fi];
            int i;
            r = parse_args(c, at, 4, &n);
            if (r)
                return r;
            if (n != f->np)
                return fail_at(c, t.line, t.col, "wrong number of arguments", ZD_EINVAL);
            for (i = 0; i < n; ++i) {
                if (at[i] != f->pt[i])
                    return fail_at(c, t.line, t.col, "argument type mismatch", ZD_EINVAL);
            }
            *ty = f->ret;
            return 0;
        }
        {
            int bk = bi_find(t.s, t.n);
            if (bk < 0)
                return fail_at(c, t.line, t.col, "undeclared function", ZD_EINVAL);
            r = parse_args(c, at, 2, &n);
            if (r)
                return r;
            r = builtin_ty(c, bk, at, n);
            if (r < 0)
                return r;
            *ty = r;
            return 0;
        }
    }
    {
        int si = sym_find(c, t.s, t.n);
        if (si < 0)
            return fail_at(c, t.line, t.col, "undeclared identifier", ZD_EINVAL);
        *ty = c->syms[si].ty;
    }
    return 0;
}

static int parse_postfix(struct zw_ctx *c, int *ty) {
    int r = parse_primary(c, ty);
    if (r)
        return r;
    while (at_punct(c, ".")) {
        r = lex_next(c);
        if (r)
            return r;
        if (c->tok.kind != TK_IDENT)
            return fail(c, "expected a swizzle");
        r = swizzle_ty(c, *ty, c->tok.s, c->tok.n, 0, ty);
        if (r)
            return r;
        r = lex_next(c);
        if (r)
            return r;
    }
    return 0;
}

static int parse_unary(struct zw_ctx *c, int *ty) {
    int r;
    if (at_punct(c, "-") || at_punct(c, "+") || at_punct(c, "!")) {
        int is_not = at_punct(c, "!");
        r = enter(c);
        if (r)
            return r;
        r = lex_next(c);
        if (!r)
            r = parse_unary(c, ty);
        leave(c);
        if (r)
            return r;
        if (is_not) {
            if (*ty != TY_BOOL)
                return fail(c, "'!' needs a bool");
        } else if (!(*ty == TY_INT || *ty == TY_FLOAT || is_vec(*ty))) {
            return fail(c, "unary sign needs a number");
        }
        return 0;
    }
    return parse_postfix(c, ty);
}

static int parse_binary(struct zw_ctx *c, int minprec, int *ty) {
    int lhs, rhs, op, prec, r;
    r = parse_unary(c, &lhs);
    if (r)
        return r;
    while (c->tok.kind == TK_PUNCT && binop_of(&c->tok, &op, &prec) && prec >= minprec) {
        r = lex_next(c);
        if (r)
            return r;
        r = parse_binary(c, prec + 1, &rhs);
        if (r)
            return r;
        lhs = binop_ty(op, lhs, rhs);
        if (lhs == TY_ERR)
            return fail(c, "operand types do not fit this operator");
    }
    *ty = lhs;
    return 0;
}

/* Assignment operators: returns 1 and the arithmetic op (or -1 for plain '=') */
static int assign_op(const struct zw_tok *t, int *op) {
    if (t->kind != TK_PUNCT)
        return 0;
    if (tok_eq(t, "=")) {
        *op = -1;
        return 1;
    }
    if (tok_eq(t, "+=")) {
        *op = OP_ADD;
        return 1;
    }
    if (tok_eq(t, "-=")) {
        *op = OP_SUB;
        return 1;
    }
    if (tok_eq(t, "*=")) {
        *op = OP_MUL;
        return 1;
    }
    if (tok_eq(t, "/=")) {
        *op = OP_DIV;
        return 1;
    }
    return 0;
}

static int parse_assign(struct zw_ctx *c, int *ty) {
    int r;
    if (c->tok.kind == TK_IDENT) {
        int si = sym_find(c, c->tok.s, c->tok.n);
        if (si >= 0) {
            /* Look ahead: NAME [. SWIZZLE] assign-op starts an assignment */
            struct zw_lex save_lx = c->lx;
            struct zw_tok save_tok = c->tok;
            int lty = c->syms[si].ty, lq = c->syms[si].qual, op = 0;
            const char *sws = NULL;
            size_t swn = 0;
            r = lex_next(c);
            if (r)
                return r;
            if (at_punct(c, ".")) {
                r = lex_next(c);
                if (r)
                    return r;
                if (c->tok.kind == TK_IDENT) {
                    sws = c->tok.s;
                    swn = c->tok.n;
                    r = lex_next(c);
                    if (r)
                        return r;
                }
            }
            if (c->tok.kind == TK_PUNCT && assign_op(&c->tok, &op)) {
                int rty;
                if (lq == Q_IN || lq == Q_UNIFORM || lq == Q_CONST)
                    return fail(c, "cannot assign to an in, uniform or const variable");
                if (sws) {
                    r = swizzle_ty(c, lty, sws, swn, 1, &lty);
                    if (r)
                        return r;
                }
                r = lex_next(c);
                if (r)
                    return r;
                r = parse_assign(c, &rty);
                if (r)
                    return r;
                if (op < 0) {
                    if (rty != lty)
                        return fail(c, "assignment type mismatch");
                } else if (binop_ty(op, lty, rty) != lty) {
                    return fail(c, "compound assignment type mismatch");
                }
                *ty = lty;
                return 0;
            }
            c->lx = save_lx;
            c->tok = save_tok;
        }
    }
    return parse_binary(c, 1, ty);
}

static int parse_compound(struct zw_ctx *c, int same_scope);

static int parse_decl(struct zw_ctx *c, int is_const) {
    int ty, r;
    if (is_const) {
        r = lex_next(c);
        if (r)
            return r;
    }
    r = take_type(c, &ty);
    if (r)
        return r;
    if (ty == TY_VOID)
        return fail(c, "a variable cannot be void");
    for (;;) {
        struct zw_tok name = c->tok;
        int it;
        if (name.kind != TK_IDENT)
            return fail(c, "expected a variable name");
        r = lex_next(c);
        if (r)
            return r;
        if (at_punct(c, "[") )
            return fail(c, "arrays are not supported");
        if (at_punct(c, "=")) {
            r = lex_next(c);
            if (r)
                return r;
            r = parse_assign(c, &it);
            if (r)
                return r;
            if (it != ty)
                return fail(c, "initialiser type mismatch");
        } else if (is_const) {
            return fail(c, "a const needs an initialiser");
        }
        r = sym_declare(c, &name, ty, is_const ? Q_CONST : Q_LOCAL);
        if (r)
            return r;
        if (!at_punct(c, ","))
            break;
        r = lex_next(c);
        if (r)
            return r;
    }
    return expect(c, ";", "expected ';'");
}

static int parse_statement(struct zw_ctx *c) {
    int r, t;
    if (at_punct(c, "{"))
        return parse_compound(c, 0);
    if (at_punct(c, ";"))
        return lex_next(c);
    if (at_word(c, "if")) {
        r = lex_next(c);
        if (r)
            return r;
        r = expect(c, "(", "expected '(' after if");
        if (r)
            return r;
        r = parse_expr(c, &t);
        if (r)
            return r;
        if (t != TY_BOOL)
            return fail(c, "if condition must be bool");
        r = expect(c, ")", "expected ')'");
        if (r)
            return r;
        r = parse_statement(c);
        if (r)
            return r;
        if (at_word(c, "else")) {
            r = lex_next(c);
            if (r)
                return r;
            return parse_statement(c);
        }
        return 0;
    }
    if (at_word(c, "return")) {
        r = lex_next(c);
        if (r)
            return r;
        if (at_punct(c, ";")) {
            if (c->cur_ret != TY_VOID)
                return fail(c, "return needs a value");
        } else {
            r = parse_expr(c, &t);
            if (r)
                return r;
            if (c->cur_ret == TY_VOID || t != c->cur_ret)
                return fail(c, "return type does not match the function");
        }
        return expect(c, ";", "expected ';'");
    }
    if (at_word(c, "discard")) {
        if (c->stage != ZWGSL_STAGE_FRAGMENT)
            return fail(c, "discard is only allowed in a fragment shader");
        r = lex_next(c);
        if (r)
            return r;
        return expect(c, ";", "expected ';'");
    }
    if (at_word(c, "for") || at_word(c, "while") || at_word(c, "do") || at_word(c, "break") ||
        at_word(c, "continue") || at_word(c, "switch"))
        return fail(c, "this control statement is not supported");
    if (at_word(c, "const"))
        return parse_decl(c, 1);
    if (ty_of_tok(&c->tok) != TY_ERR) {
        /* a type name starts a declaration, unless it is a constructor call */
        struct zw_lex save_lx = c->lx;
        struct zw_tok save_tok = c->tok;
        r = lex_next(c);
        if (r)
            return r;
        if (!at_punct(c, "(")) {
            c->lx = save_lx;
            c->tok = save_tok;
            return parse_decl(c, 0);
        }
        c->lx = save_lx;
        c->tok = save_tok;
    }
    r = parse_expr(c, &t);
    if (r)
        return r;
    return expect(c, ";", "expected ';'");
}

static int parse_compound(struct zw_ctx *c, int same_scope) {
    uint32_t saved_nsym = c->nsym, saved_start = c->scope_start;
    int r = enter(c);
    if (r)
        return r;
    r = expect(c, "{", "expected '{'");
    if (r) {
        leave(c);
        return r;
    }
    if (!same_scope)
        c->scope_start = c->nsym;
    while (!at_punct(c, "}")) {
        if (c->tok.kind == TK_EOF) {
            leave(c);
            return fail(c, "unexpected end of file in a block");
        }
        r = parse_statement(c);
        if (r) {
            leave(c);
            return r;
        }
    }
    r = lex_next(c);
    if (!same_scope) {
        c->nsym = saved_nsym;
        c->scope_start = saved_start;
    }
    leave(c);
    return r;
}

static int parse_function(struct zw_ctx *c, int ret, const struct zw_tok *name) {
    struct zw_fn f;
    uint32_t saved_nsym = c->nsym, saved_start = c->scope_start;
    int is_main, r;
    if (c->nfn >= ZWGSL_MAX_FUNCS)
        return fail_at(c, name->line, name->col, "too many functions", ZD_ENOSPC);
    if (fn_find(c, name->s, name->n) >= 0 || bi_find(name->s, name->n) >= 0)
        return fail_at(c, name->line, name->col, "function redefined or shadows a built-in", ZD_EINVAL);
    is_main = tok_eq(name, "main");
    f.name = name->s;
    f.nlen = name->n;
    f.ret = ret;
    f.np = 0;
    r = expect(c, "(", "expected '('");
    if (r)
        return r;
    c->scope_start = c->nsym;
    if (at_word(c, "void")) {
        r = lex_next(c);
        if (r)
            return r;
        if (!at_punct(c, ")"))
            return fail(c, "expected ')' after void parameter list");
    } else if (!at_punct(c, ")")) {
        for (;;) {
            int pt;
            struct zw_tok pname;
            if (at_word(c, "const") || at_word(c, "in")) {
                r = lex_next(c);
                if (r)
                    return r;
            }
            r = take_type(c, &pt);
            if (r)
                return r;
            if (pt == TY_VOID)
                return fail(c, "a parameter cannot be void");
            pname = c->tok;
            if (pname.kind != TK_IDENT)
                return fail(c, "expected a parameter name");
            if (f.np >= 4)
                return fail(c, "too many parameters (limit 4)");
            r = lex_next(c);
            if (r)
                return r;
            if (at_punct(c, "["))
                return fail(c, "arrays are not supported");
            r = sym_declare(c, &pname, pt, Q_PARAM);
            if (r)
                return r;
            f.pt[f.np++] = pt;
            if (!at_punct(c, ","))
                break;
            r = lex_next(c);
            if (r)
                return r;
        }
    }
    r = expect(c, ")", "expected ')'");
    if (r)
        return r;
    if (at_punct(c, ";"))
        return fail(c, "function prototypes are not supported; define before use");
    if (is_main && (ret != TY_VOID || f.np != 0))
        return fail(c, "main must be declared as void main()");
    c->cur_ret = ret;
    r = parse_compound(c, 1);
    c->nsym = saved_nsym;
    c->scope_start = saved_start;
    if (r)
        return r;
    /* registered after the body, so a function cannot call itself */
    c->fns[c->nfn++] = f;
    c->info->functions++;
    if (is_main)
        c->info->has_main = 1;
    return 0;
}

static int parse_precision(struct zw_ctx *c) {
    int r, ty;
    r = lex_next(c);
    if (r)
        return r;
    if (!(at_word(c, "lowp") || at_word(c, "mediump") || at_word(c, "highp")))
        return fail(c, "expected a precision qualifier");
    r = lex_next(c);
    if (r)
        return r;
    ty = ty_of_tok(&c->tok);
    if (ty != TY_FLOAT && ty != TY_INT)
        return fail(c, "precision applies to float or int");
    if (ty == TY_FLOAT)
        c->precision_float = 1;
    r = lex_next(c);
    if (r)
        return r;
    return expect(c, ";", "expected ';'");
}

static int parse_external(struct zw_ctx *c) {
    int qual = Q_LOCAL, is_const = 0, layout = 0, ty, r;
    struct zw_tok name;
    if (at_word(c, "layout")) {
        layout = 1;
        r = lex_next(c);
        if (r)
            return r;
        r = expect(c, "(", "expected '(' after layout");
        if (r)
            return r;
        if (!at_word(c, "location"))
            return fail(c, "only layout(location = N) is supported");
        r = lex_next(c);
        if (r)
            return r;
        r = expect(c, "=", "expected '='");
        if (r)
            return r;
        if (c->tok.kind != TK_INT)
            return fail(c, "location must be an integer");
        r = lex_next(c);
        if (r)
            return r;
        r = expect(c, ")", "expected ')'");
        if (r)
            return r;
    }
    if (at_word(c, "in"))
        qual = Q_IN;
    else if (at_word(c, "out"))
        qual = Q_OUT;
    else if (at_word(c, "uniform"))
        qual = Q_UNIFORM;
    else if (at_word(c, "const")) {
        qual = Q_CONST;
        is_const = 1;
    }
    /* ES 3.00 allows layout(location) on in and out only (uniform locations are ES 3.10) */
    if (layout && qual != Q_IN && qual != Q_OUT)
        return fail(c, "layout(location) applies to in and out in ES 3.00");
    if (qual != Q_LOCAL) {
        r = lex_next(c);
        if (r)
            return r;
    }
    r = take_type_any(c, &ty);
    if (r)
        return r;
    if (ty == TY_SAMPLER2D && qual != Q_UNIFORM)
        return fail(c, "sampler2D is allowed only as a uniform global");
    name = c->tok;
    if (name.kind != TK_IDENT)
        return fail(c, "expected a name");
    r = lex_next(c);
    if (r)
        return r;
    if (at_punct(c, "(")) {
        if (qual != Q_LOCAL)
            return fail(c, "a function cannot be qualified");
        return parse_function(c, ty, &name);
    }
    if (ty == TY_VOID)
        return fail(c, "a variable cannot be void");
    for (;;) {
        int it;
        if (at_punct(c, "[") )
            return fail(c, "arrays are not supported");
        if (is_const) {
            if (!at_punct(c, "="))
                return fail(c, "a const needs an initialiser");
        }
        if (at_punct(c, "=")) {
            if (!is_const)
                return fail(c, "only const globals can be initialised");
            r = lex_next(c);
            if (r)
                return r;
            r = parse_assign(c, &it);
            if (r)
                return r;
            if (it != ty)
                return fail(c, "initialiser type mismatch");
        }
        r = sym_declare(c, &name, ty, qual);
        if (r)
            return r;
        if (qual == Q_IN)
            c->info->inputs++;
        else if (qual == Q_OUT)
            c->info->outputs++;
        else if (qual == Q_UNIFORM)
            c->info->uniforms++;
        if (!at_punct(c, ","))
            break;
        r = lex_next(c);
        if (r)
            return r;
        name = c->tok;
        if (name.kind != TK_IDENT)
            return fail(c, "expected a name");
        r = lex_next(c);
        if (r)
            return r;
    }
    return expect(c, ";", "expected ';'");
}

int zwgsl_check(const char *src, size_t len, int stage, struct zwgsl_info *info,
                struct zwgsl_error *err) {
    static struct zw_ctx c; /* ~6 KB: static keeps the parser's stack small */
    int r;
    if ((!src && len) || !info || !err)
        return -ZD_EINVAL;
    if (stage != ZWGSL_STAGE_VERTEX && stage != ZWGSL_STAGE_FRAGMENT)
        return -ZD_EINVAL;
    zd_memset(info, 0, sizeof(*info));
    zd_memset(err, 0, sizeof(*err));
    zd_memset(&c, 0, sizeof(c));
    c.src = src;
    c.len = len;
    c.stage = stage;
    c.err = err;
    c.info = info;
    c.cur_ret = TY_VOID;
    c.lx.line = 1;
    c.lx.col = 1;
    /* built-in variables live in the global scope; redeclaring them is an error */
    if (stage == ZWGSL_STAGE_VERTEX) {
        c.syms[0].name = "gl_Position";
        c.syms[0].nlen = 11;
        c.syms[0].ty = TY_VEC4;
        c.syms[0].qual = Q_OUT;
    } else {
        c.syms[0].name = "gl_FragCoord";
        c.syms[0].nlen = 12;
        c.syms[0].ty = TY_VEC4;
        c.syms[0].qual = Q_IN;
    }
    c.nsym = 1;
    r = lex_next(&c);
    if (r)
        return r;
    /* the version directive must be the first thing in the source */
    if (!at_punct(&c, "#"))
        return fail(&c, "the first line must be #version 300 es");
    r = lex_next(&c);
    if (r)
        return r;
    if (!at_word(&c, "version"))
        return fail(&c, "expected #version");
    r = lex_next(&c);
    if (r)
        return r;
    if (c.tok.kind != TK_INT || !tok_eq(&c.tok, "300"))
        return fail(&c, "expected #version 300 es");
    r = lex_next(&c);
    if (r)
        return r;
    if (!at_word(&c, "es"))
        return fail(&c, "expected #version 300 es");
    r = lex_next(&c);
    if (r)
        return r;
    while (c.tok.kind != TK_EOF) {
        if (at_punct(&c, "#"))
            return fail(&c, "preprocessor directives are not supported");
        if (at_word(&c, "precision"))
            r = parse_precision(&c);
        else
            r = parse_external(&c);
        if (r)
            return r;
    }
    if (!info->has_main) {
        return fail_at(&c, 0, 0, "main() is not defined", ZD_EINVAL);
    }
    return 0;
}

/* ---- executor ----------------------------------------------------------
 * The source is already accepted by zwgsl_check, so this second parser only
 * builds the AST; it does not report errors except for pool overflow. */

enum zw_nk {
    E_LIT = 1, E_VAR, E_SWZ, E_NEG, E_NOT, E_BIN, E_ASSIGN, E_CTOR, E_CALL,
    E_BI1, E_BI2, E_DOT, E_LEN, E_TEX,
    S_EXPR, S_DECL, S_IF, S_RET, S_DISCARD, S_BLOCK
};

struct zwc {
    struct zwgsl_prog *p;
    struct zw_ctx cx;
    struct zwgsl_error err;
    int rc;
    int32_t ilast;
    const char *sn[ZWGSL_MAX_SLOTS];
    size_t sl[ZWGSL_MAX_SLOTS];
    int32_t sslot[ZWGSL_MAX_SLOTS];
    uint32_t nscope;
    const char *fnn[ZWGSL_MAX_FUNCS];
    size_t fnl[ZWGSL_MAX_FUNCS];
};

static void cw_adv(struct zwc *w) {
    int r = lex_next(&w->cx);
    if (r && !w->rc)
        w->rc = r;
}

static int cw_is(struct zwc *w, const char *s) { return at_punct(&w->cx, s); }
static int cw_word(struct zwc *w, const char *s) { return at_word(&w->cx, s); }

static void cw_expect(struct zwc *w, const char *s) {
    if (cw_is(w, s))
        cw_adv(w);
    else if (!w->rc)
        w->rc = -ZD_EINVAL;
}

static int32_t cw_node(struct zwc *w, uint8_t kind, int32_t ty) {
    struct zwgsl_node *n;
    uint32_t i = w->p->nnodes;
    if (i >= ZWGSL_MAX_NODES) {
        if (!w->rc)
            w->rc = -ZD_ENOSPC;
        return 0;
    }
    n = &w->p->nodes[i];
    zd_memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->ty = ty;
    n->a = -1;
    n->b = -1;
    n->c = -1;
    n->first = -1;
    n->next = -1;
    w->p->nnodes++;
    return (int32_t)i;
}

static void cw_link(struct zwc *w, int32_t *first, int32_t *last, int32_t n) {
    if (n < 0)
        return;
    if (*first < 0)
        *first = n;
    else
        w->p->nodes[*last].next = n;
    *last = n;
}

static int32_t cw_slot(struct zwc *w, int32_t ty) {
    uint32_t i = w->p->nslots;
    if (i >= ZWGSL_MAX_SLOTS) {
        if (!w->rc)
            w->rc = -ZD_ENOSPC;
        return 0;
    }
    w->p->nslots++;
    w->p->slots[i].ty = ty;
    return (int32_t)i;
}

static void cw_push(struct zwc *w, const struct zw_tok *name, int32_t slot) {
    if (w->nscope >= ZWGSL_MAX_SLOTS) {
        if (!w->rc)
            w->rc = -ZD_ENOSPC;
        return;
    }
    w->sn[w->nscope] = name->s;
    w->sl[w->nscope] = name->n;
    w->sslot[w->nscope] = slot;
    w->nscope++;
}

static int32_t cw_lookup(struct zwc *w, const struct zw_tok *t) {
    uint32_t i = w->nscope;
    while (i-- > 0) {
        if (w->sl[i] == t->n && zd_memcmp(w->sn[i], t->s, t->n) == 0)
            return w->sslot[i];
    }
    if (!w->rc)
        w->rc = -ZD_EINVAL;
    return 0;
}

static int cw_fnfind(struct zwc *w, const char *s, size_t n) {
    uint32_t i;
    for (i = 0; i < w->p->nfn; ++i) {
        if (w->fnl[i] == n && zd_memcmp(w->fnn[i], s, n) == 0)
            return (int)i;
    }
    return -1;
}

static int cw_name_index(const struct zw_tok *t, const char *const names[], int count) {
    int i;
    for (i = 0; i < count; ++i) {
        size_t l = zd_str_length(names[i]);
        if (l == t->n && zd_memcmp(names[i], t->s, t->n) == 0)
            return i;
    }
    return 0;
}

static int32_t cw_binty(int op, int32_t a, int32_t b) {
    if (op >= OP_LT)
        return TY_BOOL;
    if (is_vec(a))
        return a;
    if (is_vec(b))
        return b;
    return a;
}

static float zw_parse_num(const char *s, size_t n) {
    float v = 0.0f, scale = 1.0f;
    size_t i = 0;
    int frac = 0, eneg = 0;
    uint32_t ex = 0, k;
    for (; i < n; ++i) {
        char ch = s[i];
        if (ch == '.') {
            frac = 1;
            continue;
        }
        if (ch == 'e' || ch == 'E')
            break;
        if (ch < '0' || ch > '9')
            continue;
        if (frac) {
            scale *= 0.1f;
            v += (float)(ch - '0') * scale;
        } else {
            v = v * 10.0f + (float)(ch - '0');
        }
    }
    if (i < n) {
        ++i;
        if (i < n && (s[i] == '+' || s[i] == '-')) {
            eneg = s[i] == '-';
            ++i;
        }
        for (; i < n; ++i) {
            if (s[i] >= '0' && s[i] <= '9')
                ex = ex * 10u + (uint32_t)(s[i] - '0');
        }
        for (k = 0; k < ex && k < 64u; ++k)
            v = eneg ? v * 0.1f : v * 10.0f;
    }
    return v;
}

static int32_t cw_expr(struct zwc *w);

static void cw_args(struct zwc *w, int32_t n) {
    int32_t last = -1;
    cw_expect(w, "(");
    if (!cw_is(w, ")")) {
        for (;;) {
            int32_t e = cw_expr(w);
            if (last < 0)
                w->p->nodes[n].first = e;
            else
                w->p->nodes[last].next = e;
            last = e;
            if (!cw_is(w, ","))
                break;
            cw_adv(w);
        }
    }
    cw_expect(w, ")");
}

static int32_t cw_primary(struct zwc *w) {
    struct zw_tok t = w->cx.tok;
    int32_t n;
    int ty, bk;
    if (t.kind == TK_INT || t.kind == TK_FLOAT) {
        n = cw_node(w, E_LIT, t.kind == TK_INT ? TY_INT : TY_FLOAT);
        w->p->nodes[n].lit[0] = zw_parse_num(t.s, t.n);
        cw_adv(w);
        return n;
    }
    if (cw_is(w, "(")) {
        cw_adv(w);
        n = cw_expr(w);
        cw_expect(w, ")");
        return n;
    }
    if (tok_eq(&t, "true") || tok_eq(&t, "false")) {
        n = cw_node(w, E_LIT, TY_BOOL);
        w->p->nodes[n].lit[0] = tok_eq(&t, "true") ? 1.0f : 0.0f;
        cw_adv(w);
        return n;
    }
    ty = ty_of_tok(&t);
    if (ty != TY_ERR) {
        cw_adv(w);
        n = cw_node(w, E_CTOR, ty);
        cw_args(w, n);
        return n;
    }
    cw_adv(w);
    if (cw_is(w, "(")) {
        int fi = cw_fnfind(w, t.s, t.n);
        if (fi >= 0) {
            n = cw_node(w, E_CALL, w->p->fns[fi].ret);
            w->p->nodes[n].a = fi;
            cw_args(w, n);
            return n;
        }
        bk = bi_find(t.s, t.n);
        if (bk == BI_GEN1) {
            static const char *const names[] = {"sin", "cos", "sqrt", "abs", "floor", "fract", "normalize"};
            n = cw_node(w, E_BI1, TY_FLOAT);
            w->p->nodes[n].op = (uint8_t)cw_name_index(&t, names, 7);
            cw_args(w, n);
            w->p->nodes[n].ty = w->p->nodes[w->p->nodes[n].first].ty;
            return n;
        }
        if (bk == BI_GEN2) {
            static const char *const names[] = {"min", "max"};
            int32_t a0, a1;
            n = cw_node(w, E_BI2, TY_FLOAT);
            w->p->nodes[n].op = (uint8_t)cw_name_index(&t, names, 2);
            cw_args(w, n);
            a0 = w->p->nodes[n].first;
            a1 = a0 >= 0 ? w->p->nodes[a0].next : -1;
            w->p->nodes[n].ty = (a0 >= 0 && a1 >= 0) ? cw_binty(OP_ADD, w->p->nodes[a0].ty, w->p->nodes[a1].ty)
                                                     : TY_FLOAT;
            return n;
        }
        if (bk == BI_TEX) {
            n = cw_node(w, E_TEX, TY_VEC4);
            cw_args(w, n);
            return n;
        }
        n = cw_node(w, bk == BI_DOT ? E_DOT : E_LEN, TY_FLOAT);
        cw_args(w, n);
        return n;
    }
    n = cw_node(w, E_VAR, TY_FLOAT);
    w->p->nodes[n].a = cw_lookup(w, &t);
    w->p->nodes[n].ty = w->p->slots[w->p->nodes[n].a].ty;
    return n;
}

static int32_t cw_postfix(struct zwc *w) {
    int32_t e = cw_primary(w);
    while (cw_is(w, ".")) {
        struct zw_tok t;
        int32_t s;
        int base, k, i, sc;
        cw_adv(w);
        t = w->cx.tok;
        cw_adv(w);
        base = w->p->nodes[e].ty;
        k = (int)t.n;
        sc = is_vec(base) ? TY_FLOAT : base;
        s = cw_node(w, E_SWZ, k == 1 ? sc : k == 2 ? TY_VEC2 : k == 3 ? TY_VEC3 : TY_VEC4);
        w->p->nodes[s].a = e;
        w->p->nodes[s].nswz = (uint8_t)k;
        for (i = 0; i < k && i < 4; ++i)
            w->p->nodes[s].swz[i] = (uint8_t)swz_index(t.s[i]);
        e = s;
    }
    return e;
}

static int32_t cw_unary(struct zwc *w) {
    if (cw_is(w, "-")) {
        int32_t e, n;
        cw_adv(w);
        e = cw_unary(w);
        n = cw_node(w, E_NEG, w->p->nodes[e].ty);
        w->p->nodes[n].a = e;
        return n;
    }
    if (cw_is(w, "+")) {
        cw_adv(w);
        return cw_unary(w);
    }
    if (cw_is(w, "!")) {
        int32_t e, n;
        cw_adv(w);
        e = cw_unary(w);
        n = cw_node(w, E_NOT, TY_BOOL);
        w->p->nodes[n].a = e;
        return n;
    }
    return cw_postfix(w);
}

static int32_t cw_binary(struct zwc *w, int minprec) {
    int32_t lhs = cw_unary(w);
    int op = 0, prec = 0;
    while (w->cx.tok.kind == TK_PUNCT && binop_of(&w->cx.tok, &op, &prec) && prec >= minprec) {
        int32_t rhs, n;
        cw_adv(w);
        rhs = cw_binary(w, prec + 1);
        n = cw_node(w, E_BIN, cw_binty(op, w->p->nodes[lhs].ty, w->p->nodes[rhs].ty));
        w->p->nodes[n].op = (uint8_t)op;
        w->p->nodes[n].a = lhs;
        w->p->nodes[n].b = rhs;
        lhs = n;
    }
    return lhs;
}

static int32_t cw_expr(struct zwc *w) {
    int32_t lhs = cw_binary(w, 1);
    int op = 0;
    if (assign_op(&w->cx.tok, &op)) {
        int32_t rhs, n, slot;
        cw_adv(w);
        rhs = cw_expr(w);
        slot = w->p->nodes[lhs].kind == E_SWZ ? w->p->nodes[w->p->nodes[lhs].a].a : w->p->nodes[lhs].a;
        n = cw_node(w, E_ASSIGN, w->p->slots[slot].ty);
        w->p->nodes[n].a = slot;
        w->p->nodes[n].b = rhs;
        w->p->nodes[n].op = op < 0 ? 0 : (uint8_t)(op + 1);
        if (w->p->nodes[lhs].kind == E_SWZ) {
            uint32_t i;
            w->p->nodes[n].nswz = w->p->nodes[lhs].nswz;
            for (i = 0; i < 4; ++i)
                w->p->nodes[n].swz[i] = w->p->nodes[lhs].swz[i];
        }
        return n;
    }
    return lhs;
}

static int32_t cw_block(struct zwc *w);

static int32_t cw_decl(struct zwc *w, int is_const) {
    int32_t wrap, first = -1, last = -1;
    int32_t ty;
    if (is_const)
        cw_adv(w);
    ty = ty_of_tok(&w->cx.tok);
    cw_adv(w);
    wrap = cw_node(w, S_BLOCK, TY_VOID);
    for (;;) {
        struct zw_tok name = w->cx.tok;
        int32_t init = -1, d, slot;
        cw_adv(w);
        if (cw_is(w, "=")) {
            cw_adv(w);
            init = cw_expr(w);
        }
        slot = cw_slot(w, ty);
        cw_push(w, &name, slot);
        d = cw_node(w, S_DECL, ty);
        w->p->nodes[d].a = slot;
        w->p->nodes[d].b = init;
        cw_link(w, &first, &last, d);
        if (!cw_is(w, ","))
            break;
        cw_adv(w);
    }
    cw_expect(w, ";");
    w->p->nodes[wrap].first = first;
    return wrap;
}

static int32_t cw_stmt(struct zwc *w) {
    if (cw_is(w, "{"))
        return cw_block(w);
    if (cw_is(w, ";")) {
        cw_adv(w);
        return -1;
    }
    if (cw_word(w, "if")) {
        int32_t c, t, e = -1, n;
        cw_adv(w);
        cw_expect(w, "(");
        c = cw_expr(w);
        cw_expect(w, ")");
        t = cw_stmt(w);
        if (cw_word(w, "else")) {
            cw_adv(w);
            e = cw_stmt(w);
        }
        n = cw_node(w, S_IF, TY_VOID);
        w->p->nodes[n].a = c;
        w->p->nodes[n].b = t;
        w->p->nodes[n].c = e;
        return n;
    }
    if (cw_word(w, "return")) {
        int32_t e = -1, n;
        cw_adv(w);
        if (!cw_is(w, ";"))
            e = cw_expr(w);
        cw_expect(w, ";");
        n = cw_node(w, S_RET, TY_VOID);
        w->p->nodes[n].a = e;
        return n;
    }
    if (cw_word(w, "discard")) {
        cw_adv(w);
        cw_expect(w, ";");
        return cw_node(w, S_DISCARD, TY_VOID);
    }
    if (cw_word(w, "const"))
        return cw_decl(w, 1);
    if (ty_of_tok(&w->cx.tok) != TY_ERR) {
        /* a type name starts a declaration unless it is a constructor call */
        struct zw_lex save_lx = w->cx.lx;
        struct zw_tok save_tok = w->cx.tok;
        int is_ctor;
        cw_adv(w);
        is_ctor = cw_is(w, "(");
        w->cx.lx = save_lx;
        w->cx.tok = save_tok;
        if (!is_ctor)
            return cw_decl(w, 0);
    }
    {
        int32_t e = cw_expr(w), n;
        cw_expect(w, ";");
        n = cw_node(w, S_EXPR, TY_VOID);
        w->p->nodes[n].a = e;
        return n;
    }
}

static int32_t cw_block(struct zwc *w) {
    uint32_t mark = w->nscope;
    int32_t first = -1, last = -1, b;
    cw_expect(w, "{");
    while (!cw_is(w, "}") && w->cx.tok.kind != TK_EOF && w->rc == 0) {
        int32_t s = cw_stmt(w);
        cw_link(w, &first, &last, s);
    }
    cw_expect(w, "}");
    w->nscope = mark;
    b = cw_node(w, S_BLOCK, TY_VOID);
    w->p->nodes[b].first = first;
    return b;
}

static void cw_function(struct zwc *w, int32_t ret, const struct zw_tok *name) {
    uint32_t idx = w->p->nfn, mark = w->nscope;
    struct zwgsl_fn *f;
    int32_t body;
    if (idx >= ZWGSL_MAX_FUNCS) {
        if (!w->rc)
            w->rc = -ZD_ENOSPC;
        return;
    }
    w->fnn[idx] = name->s;
    w->fnl[idx] = name->n;
    w->p->nfn++;
    f = &w->p->fns[idx];
    f->ret = ret;
    f->np = 0;
    cw_expect(w, "(");
    if (cw_word(w, "void")) {
        cw_adv(w);
    } else if (!cw_is(w, ")")) {
        for (;;) {
            int32_t pt, slot;
            struct zw_tok pn;
            if (cw_word(w, "const") || cw_word(w, "in"))
                cw_adv(w);
            pt = ty_of_tok(&w->cx.tok);
            cw_adv(w);
            pn = w->cx.tok;
            cw_adv(w);
            slot = cw_slot(w, pt);
            cw_push(w, &pn, slot);
            if (f->np < 4)
                f->pslot[f->np++] = slot;
            if (!cw_is(w, ","))
                break;
            cw_adv(w);
        }
    }
    cw_expect(w, ")");
    body = cw_block(w);
    f->body = body;
    w->nscope = mark;
    if (name->n == 4 && zd_memcmp(name->s, "main", 4) == 0)
        w->p->main_fn = (int32_t)idx;
}

static void cw_add_var(struct zwc *w, const struct zw_tok *name, int32_t slot, int32_t kind) {
    struct zwgsl_var *v;
    uint32_t i = w->p->nvar;
    if (i >= ZWGSL_MAX_VARS || name->n >= sizeof(v->name)) {
        if (!w->rc)
            w->rc = -ZD_ENOSPC;
        return;
    }
    v = &w->p->vars[i];
    zd_memcpy(v->name, name->s, name->n);
    v->name[name->n] = 0;
    v->nlen = (uint32_t)name->n;
    v->slot = slot;
    v->kind = kind;
    w->p->nvar++;
}

static void cw_external(struct zwc *w) {
    int32_t kind = -1, ty, slot;
    if (cw_word(w, "layout")) {
        cw_adv(w);
        cw_expect(w, "(");
        while (!cw_is(w, ")") && w->cx.tok.kind != TK_EOF)
            cw_adv(w);
        cw_expect(w, ")");
    }
    for (;;) {
        if (cw_word(w, "const")) {
            /* a const global has an initialiser, which runs before main */
        } else if (cw_word(w, "in"))
            kind = ZWGSL_VAR_IN;
        else if (cw_word(w, "out"))
            kind = ZWGSL_VAR_OUT;
        else if (cw_word(w, "uniform"))
            kind = ZWGSL_VAR_UNIFORM;
        else if (!cw_word(w, "highp") && !cw_word(w, "mediump") && !cw_word(w, "lowp"))
            break;
        cw_adv(w);
    }
    ty = ty_of_tok(&w->cx.tok);
    cw_adv(w);
    for (;;) {
        struct zw_tok name = w->cx.tok;
        int32_t init = -1, d;
        cw_adv(w);
        if (cw_is(w, "(")) {
            cw_function(w, ty, &name);
            return;
        }
        slot = cw_slot(w, ty);
        if (kind >= 0)
            cw_add_var(w, &name, slot, kind);
        cw_push(w, &name, slot);
        if (cw_is(w, "=")) {
            cw_adv(w);
            init = cw_expr(w);
        }
        if (init >= 0) {
            d = cw_node(w, S_DECL, ty);
            w->p->nodes[d].a = slot;
            w->p->nodes[d].b = init;
            if (w->p->init < 0)
                w->p->init = d;
            else
                w->p->nodes[w->ilast].next = d;
            w->ilast = d;
        }
        if (!cw_is(w, ","))
            break;
        cw_adv(w);
    }
    cw_expect(w, ";");
}

int zwgsl_compile(struct zwgsl_prog *p, const char *src, size_t len, int stage,
                  struct zwgsl_error *err) {
    static struct zwc w; /* static: the parser state is large */
    struct zwgsl_info info;
    static const char vname[] = "gl_Position";
    static const char fname[] = "gl_FragCoord";
    int r, i;
    if (!p || !err)
        return -ZD_EINVAL;
    /* reset first: a failed compile must not leave an earlier program runnable */
    zd_memset(p, 0, sizeof(*p));
    p->main_fn = -1;
    p->init = -1;
    r = zwgsl_check(src, len, stage, &info, err);
    if (r)
        return r;
    zd_memset(&w, 0, sizeof(w));
    p->stage = stage;
    p->main_fn = -1;
    p->init = -1;
    p->nslots = 1; /* slot 0 is the built-in */
    p->slots[0].ty = TY_VEC4;
    w.p = p;
    w.ilast = -1;
    w.cx.src = src;
    w.cx.len = len;
    w.cx.err = &w.err;
    w.cx.lx.line = 1;
    w.cx.lx.col = 1;
    if (stage == ZWGSL_STAGE_VERTEX) {
        w.sn[0] = vname;
        w.sl[0] = sizeof(vname) - 1;
        cw_add_var(&w, &(struct zw_tok){0, vname, sizeof(vname) - 1, 0, 0}, 0, ZWGSL_VAR_OUT);
    } else {
        w.sn[0] = fname;
        w.sl[0] = sizeof(fname) - 1;
        cw_add_var(&w, &(struct zw_tok){0, fname, sizeof(fname) - 1, 0, 0}, 0, ZWGSL_VAR_IN);
    }
    w.sslot[0] = 0;
    w.nscope = 1;
    cw_adv(&w);
    /* #version 300 es: the checker has verified these four tokens */
    for (i = 0; i < 4; ++i)
        cw_adv(&w);
    while (w.cx.tok.kind != TK_EOF && w.rc == 0) {
        if (cw_word(&w, "precision")) {
            while (!cw_is(&w, ";") && w.cx.tok.kind != TK_EOF)
                cw_adv(&w);
            cw_expect(&w, ";");
        } else {
            cw_external(&w);
        }
    }
    if (w.rc)
        return w.rc;
    if (p->main_fn < 0)
        return -ZD_EINVAL;
    return 0;
}

int zwgsl_var_find(const struct zwgsl_prog *p, const char *name, size_t len) {
    uint32_t i;
    for (i = 0; i < p->nvar; ++i) {
        if (p->vars[i].nlen == len && zd_memcmp(p->vars[i].name, name, len) == 0)
            return (int)i;
    }
    return -1;
}

int zwgsl_var_set(struct zwgsl_prog *p, int var, const float *v, int n) {
    const struct zwgsl_var *d;
    struct zwgsl_val *s;
    int i, size;
    if (!p || var < 0 || (uint32_t)var >= p->nvar || !v)
        return -ZD_EINVAL;
    d = &p->vars[var];
    if (d->kind == ZWGSL_VAR_OUT)
        return -ZD_EINVAL;
    s = &p->slots[d->slot];
    size = vec_size(s->ty);
    if (n != size)
        return -ZD_EINVAL;
    for (i = 0; i < size; ++i)
        s->v[i] = v[i];
    return 0;
}

int zwgsl_var_components(const struct zwgsl_prog *p, int var) {
    if (!p || var < 0 || (uint32_t)var >= p->nvar)
        return 0;
    return vec_size(p->slots[p->vars[var].slot].ty);
}

int zwgsl_var_get(const struct zwgsl_prog *p, int var, float *v, int *n) {
    const struct zwgsl_val *s;
    int i, size;
    if (!p || var < 0 || (uint32_t)var >= p->nvar || !v || !n)
        return -ZD_EINVAL;
    s = &p->slots[p->vars[var].slot];
    size = vec_size(s->ty);
    for (i = 0; i < size; ++i)
        v[i] = s->v[i];
    *n = size;
    return 0;
}

int zwgsl_discarded(const struct zwgsl_prog *p) { return p->discarded; }

void zwgsl_set_texture_fn(struct zwgsl_prog *p, zwgsl_tex_fn fn, void *ctx) {
    if (p) {
        p->tex_fn = fn;
        p->tex_ctx = ctx;
    }
}

/* ---- math without libm -------------------------------------------------- */

static float zw_floor(float x) {
    int32_t t;
    if (x >= 8388608.0f || x <= -8388608.0f)
        return x;
    t = (int32_t)x;
    if ((float)t > x)
        t--;
    return (float)t;
}

static float zw_trunc(float r) {
    if (r >= 2.0e9f)
        return 2.0e9f;
    if (r <= -2.0e9f)
        return -2.0e9f;
    return (float)(int32_t)r;
}

static float zw_sin(float x) {
    const float two_pi = 6.2831853f;
    float k = zw_floor(x / two_pi + 0.5f);
    float r = x - k * two_pi; /* now in [-pi, pi] */
    float r2 = r * r, term = r, sum = r;
    int i;
    for (i = 1; i <= 6; ++i) {
        term *= -r2 / (float)((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

static float zw_cos(float x) { return zw_sin(x + 1.5707963f); }

static float zw_sqrt(float x) {
    float g;
    int i;
    if (x <= 0.0f)
        return 0.0f;
    g = x > 1.0f ? x : 1.0f;
    for (i = 0; i < 24; ++i)
        g = 0.5f * (g + x / g);
    return g;
}

static float zw_comp(const struct zwgsl_val *v, int i) {
    return vec_size(v->ty) == 1 ? v->v[0] : v->v[i];
}

static float zw_arith(int op, float x, float y, int is_int) {
    switch (op) {
    case OP_ADD: return x + y;
    case OP_SUB: return x - y;
    case OP_MUL: return x * y;
    default: {
        float r;
        if (y == 0.0f)
            return 0.0f;
        r = x / y;
        return is_int ? zw_trunc(r) : r;
    }
    }
}

static float zw_fn1(int op, float x) {
    switch (op) {
    case 0: return zw_sin(x);
    case 1: return zw_cos(x);
    case 2: return zw_sqrt(x);
    case 3: return x < 0.0f ? -x : x;
    case 4: return zw_floor(x);
    default: return x - zw_floor(x);
    }
}

/* ---- interpreter -------------------------------------------------------- */

static void st(struct zwgsl_prog *p, int32_t idx);

static void ev(struct zwgsl_prog *p, int32_t idx, struct zwgsl_val *o) {
    const struct zwgsl_node *nd = &p->nodes[idx];
    struct zwgsl_val a, b, t;
    int i, n;
    o->ty = nd->ty;
    switch (nd->kind) {
    case E_LIT:
        for (i = 0; i < 4; ++i)
            o->v[i] = nd->lit[i];
        return;
    case E_VAR:
        *o = p->slots[nd->a];
        return;
    case E_SWZ:
        ev(p, nd->a, &t);
        for (i = 0; i < nd->nswz; ++i)
            o->v[i] = t.v[nd->swz[i]];
        return;
    case E_NEG:
        ev(p, nd->a, &a);
        n = vec_size(nd->ty);
        for (i = 0; i < n; ++i)
            o->v[i] = -zw_comp(&a, i);
        return;
    case E_NOT:
        ev(p, nd->a, &a);
        o->v[0] = a.v[0] == 0.0f ? 1.0f : 0.0f;
        return;
    case E_BIN: {
        int is_int = nd->ty == TY_INT;
        if (nd->op == OP_AND || nd->op == OP_OR) {
            int shortc;
            ev(p, nd->a, &a);
            shortc = nd->op == OP_AND ? a.v[0] == 0.0f : a.v[0] != 0.0f;
            if (shortc) {
                o->v[0] = nd->op == OP_AND ? 0.0f : 1.0f;
            } else {
                ev(p, nd->b, &b);
                o->v[0] = b.v[0] != 0.0f ? 1.0f : 0.0f;
            }
            return;
        }
        ev(p, nd->a, &a);
        ev(p, nd->b, &b);
        if (nd->op >= OP_LT) {
            float x = a.v[0], y = b.v[0];
            int r = 0;
            switch (nd->op) {
            case OP_LT: r = x < y; break;
            case OP_GT: r = x > y; break;
            case OP_LE: r = x <= y; break;
            case OP_GE: r = x >= y; break;
            case OP_EQ: r = x == y; break;
            default: r = x != y; break;
            }
            o->v[0] = r ? 1.0f : 0.0f;
            return;
        }
        n = vec_size(nd->ty);
        for (i = 0; i < n; ++i)
            o->v[i] = zw_arith(nd->op, zw_comp(&a, i), zw_comp(&b, i), is_int);
        return;
    }
    case E_ASSIGN: {
        struct zwgsl_val *s = &p->slots[nd->a];
        struct zwgsl_val rhs, cur;
        int sz = nd->nswz ? nd->nswz : vec_size(s->ty);
        int is_int = s->ty == TY_INT;
        ev(p, nd->b, &rhs);
        for (i = 0; i < sz; ++i)
            cur.v[i] = nd->nswz ? s->v[nd->swz[i]] : s->v[i];
        for (i = 0; i < sz; ++i) {
            float y = zw_comp(&rhs, i);
            float res = nd->op == 0 ? y : zw_arith(nd->op - 1, cur.v[i], y, is_int);
            if (nd->nswz)
                s->v[nd->swz[i]] = res;
            else
                s->v[i] = res;
        }
        *o = *s;
        return;
    }
    case E_CTOR: {
        float comp[16];
        int nc = 0, t2;
        int32_t e = nd->first;
        while (e >= 0 && nc < 16) {
            struct zwgsl_val arg;
            int k, m;
            ev(p, e, &arg);
            m = vec_size(arg.ty);
            for (k = 0; k < m && nc < 16; ++k)
                comp[nc++] = arg.v[k];
            e = p->nodes[e].next;
        }
        t2 = vec_size(nd->ty);
        for (i = 0; i < t2; ++i) {
            if (nc == 1)
                o->v[i] = comp[0];
            else
                o->v[i] = i < nc ? comp[i] : 0.0f;
            if (nd->ty == TY_INT)
                o->v[i] = zw_trunc(o->v[i]);
            else if (nd->ty == TY_BOOL)
                o->v[i] = o->v[i] != 0.0f ? 1.0f : 0.0f;
        }
        return;
    }
    case E_CALL: {
        const struct zwgsl_fn *f = &p->fns[nd->a];
        struct zwgsl_val args[4];
        int32_t e = nd->first;
        int k = 0;
        while (e >= 0 && k < 4) {
            ev(p, e, &args[k]);
            k++;
            e = p->nodes[e].next;
        }
        for (i = 0; i < k && i < f->np; ++i)
            p->slots[f->pslot[i]] = args[i];
        st(p, f->body);
        if (p->flow == 1)
            p->flow = 0;
        *o = p->ret;
        o->ty = nd->ty;
        return;
    }
    case E_BI1: {
        float x[4];
        ev(p, nd->first, &a);
        n = vec_size(nd->ty);
        for (i = 0; i < n; ++i)
            x[i] = zw_comp(&a, i);
        if (nd->op == 6) { /* normalize */
            float len = 0.0f;
            for (i = 0; i < n; ++i)
                len += x[i] * x[i];
            len = zw_sqrt(len);
            for (i = 0; i < n; ++i)
                o->v[i] = len > 0.0f ? x[i] / len : x[i];
        } else {
            for (i = 0; i < n; ++i)
                o->v[i] = zw_fn1(nd->op, x[i]);
        }
        return;
    }
    case E_BI2: {
        int32_t a1 = p->nodes[nd->first].next;
        ev(p, nd->first, &a);
        ev(p, a1, &b);
        n = vec_size(nd->ty);
        for (i = 0; i < n; ++i) {
            float x = zw_comp(&a, i), y = zw_comp(&b, i);
            if (nd->op == 0)
                o->v[i] = x < y ? x : y;
            else
                o->v[i] = x > y ? x : y;
        }
        return;
    }
    case E_DOT: {
        int32_t a1 = p->nodes[nd->first].next;
        float sum = 0.0f;
        ev(p, nd->first, &a);
        ev(p, a1, &b);
        n = vec_size(a.ty);
        for (i = 0; i < n; ++i)
            sum += zw_comp(&a, i) * zw_comp(&b, i);
        o->v[0] = sum;
        return;
    }
    case E_TEX: {
        int32_t a1 = p->nodes[nd->first].next;
        struct zwgsl_val s, uv;
        float col[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        ev(p, nd->first, &s);
        ev(p, a1, &uv);
        if (p->tex_fn)
            p->tex_fn(p->tex_ctx, (int)s.v[0], uv.v[0], uv.v[1], col);
        for (i = 0; i < 4; ++i)
            o->v[i] = col[i];
        return;
    }
    case E_LEN: {
        float sum = 0.0f;
        ev(p, nd->first, &a);
        n = vec_size(a.ty);
        for (i = 0; i < n; ++i)
            sum += zw_comp(&a, i) * zw_comp(&a, i);
        o->v[0] = zw_sqrt(sum);
        return;
    }
    default:
        return;
    }
}

static void st(struct zwgsl_prog *p, int32_t idx) {
    const struct zwgsl_node *nd;
    struct zwgsl_val t;
    int i;
    if (idx < 0)
        return;
    nd = &p->nodes[idx];
    switch (nd->kind) {
    case S_EXPR:
        ev(p, nd->a, &t);
        break;
    case S_DECL:
        if (nd->b >= 0) {
            ev(p, nd->b, &t);
            for (i = 0; i < 4; ++i)
                p->slots[nd->a].v[i] = t.v[i];
        } else {
            for (i = 0; i < 4; ++i)
                p->slots[nd->a].v[i] = 0.0f;
        }
        break;
    case S_IF:
        ev(p, nd->a, &t);
        if (t.v[0] != 0.0f)
            st(p, nd->b);
        else if (nd->c >= 0)
            st(p, nd->c);
        break;
    case S_RET:
        if (nd->a >= 0)
            ev(p, nd->a, &p->ret);
        p->flow = 1;
        break;
    case S_DISCARD:
        p->flow = 2;
        p->discarded = 1;
        break;
    case S_BLOCK: {
        int32_t c;
        for (c = nd->first; c >= 0 && p->flow == 0; c = p->nodes[c].next)
            st(p, c);
        break;
    }
    default:
        break;
    }
}

int zwgsl_run(struct zwgsl_prog *p) {
    int32_t c;
    if (!p || p->main_fn < 0)
        return -ZD_EINVAL;
    p->flow = 0;
    p->discarded = 0;
    for (c = p->init; c >= 0 && p->flow == 0; c = p->nodes[c].next)
        st(p, c);
    st(p, p->fns[p->main_fn].body);
    p->flow = 0;
    return 0;
}
