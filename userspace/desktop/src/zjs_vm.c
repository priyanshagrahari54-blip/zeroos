/* ZBrowser JS engine: single-pass Pratt parser -> bytecode -> VM. */
#include <zeroos/desktop/zjs.h>

/* ============================= helpers ============================= */

static uint32_t v_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

int zjs_truthy(struct zjs_val v) {
    switch (v.type) {
    case ZJS_T_UNDEFINED:
    case ZJS_T_NULL:
        return 0;
    case ZJS_T_BOOL:
        return v.u.boolean != 0;
    case ZJS_T_NUMBER:
        return v.u.number != 0.0;
    case ZJS_T_STRING: {
        /* string truthiness needs the table; treat non-empty as true via
         * len encoded: empty strings are interned with len 0 */
        return v.u.str != 0xffffffffu; /* refined by caller with j */
    }
    default:
        return 1;
    }
}

double zjs_number(struct zjs *j, struct zjs_val v) {
    switch (v.type) {
    case ZJS_T_NUMBER:
        return v.u.number;
    case ZJS_T_BOOL:
        return v.u.boolean ? 1.0 : 0.0;
    case ZJS_T_STRING: {
        /* parse leading numeric text */
        const char *s;
        double sign = 1.0, val = 0.0, scale = 0.1;
        uint32_t i = 0, len;
        if (v.u.str >= j->str_count)
            return 0.0 / 0.0; /* NaN */
        s = j->str_arena + j->str_off[v.u.str];
        len = j->str_len[v.u.str];
        if (!len)
            return 0.0;
        if (s[0] == '-') {
            sign = -1.0;
            i = 1;
        }
        if (i >= len)
            return 0.0 / 0.0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            val = val * 10.0 + (double)(s[i] - '0');
            ++i;
        }
        if (i < len && s[i] == '.') {
            ++i;
            while (i < len && s[i] >= '0' && s[i] <= '9') {
                val += (double)(s[i] - '0') * scale;
                scale *= 0.1;
                ++i;
            }
        }
        return sign * val;
    }
    default:
        return 0.0 / 0.0;
    }
}

/* double -> decimal string (up to 6 fraction digits), NUL-terminated */
static uint32_t j_num_str(double d, char *out, uint32_t cap) {
    uint32_t n = 0, i;
    uint64_t ip;
    double frac;

    if (!cap)
        return 0;
    if (d != d) { /* NaN */
        out[0] = 'N'; out[1] = 'a'; out[2] = 'N'; out[3] = 0;
        return 3;
    }
    if (d < 0) {
        out[n++] = '-';
        d = -d;
    }
    if (d > 1e18)
        d = 1e18;
    ip = (uint64_t)d;
    frac = d - (double)ip;
    {
        char digits[24];
        uint32_t nd = 0;
        if (!ip)
            digits[nd++] = '0';
        while (ip && nd < 24) {
            digits[nd++] = (char)('0' + (ip % 10u));
            ip /= 10u;
        }
        while (nd && n + 1 < cap)
            out[n++] = digits[--nd];
    }
    if (frac > 1e-9 && n + 8 < cap) {
        out[n++] = '.';
        for (i = 0; i < 6; ++i) {
            frac *= 10.0;
            {
                int dgt = (int)frac;
                out[n++] = (char)('0' + dgt);
                frac -= (double)dgt;
            }
        }
        while (n && out[n - 1] == '0')
            --n;
        if (n && out[n - 1] == '.')
            --n;
    }
    out[n] = 0;
    return n;
}

static struct zjs_val mk_undef(void) {
    struct zjs_val v;
    zd_memset(&v, 0, sizeof(v));
    v.type = ZJS_T_UNDEFINED;
    return v;
}
static struct zjs_val mk_num(double d) {
    struct zjs_val v = mk_undef();
    v.type = ZJS_T_NUMBER;
    v.u.number = d;
    return v;
}
static struct zjs_val mk_bool(int b) {
    struct zjs_val v = mk_undef();
    v.type = ZJS_T_BOOL;
    v.u.boolean = b ? 1 : 0;
    return v;
}
static struct zjs_val mk_str(uint32_t idx) {
    struct zjs_val v = mk_undef();
    v.type = ZJS_T_STRING;
    v.u.str = idx;
    return v;
}
static struct zjs_val mk_obj(uint8_t type, uint32_t idx) {
    struct zjs_val v = mk_undef();
    v.type = type;
    v.u.obj = idx;
    return v;
}
static struct zjs_val mk_bmethod(uint32_t meth);
static uint32_t bm_lookup(struct zjs *j, uint8_t rtype, uint32_t name);

static int str_eq(struct zjs *j, uint32_t a, uint32_t b) {
    uint32_t i;
    if (a == b)
        return 1;
    if (a >= j->str_count || b >= j->str_count)
        return 0;
    if (j->str_len[a] != j->str_len[b])
        return 0;
    for (i = 0; i < j->str_len[a]; ++i)
        if (j->str_arena[j->str_off[a] + i] !=
            j->str_arena[j->str_off[b] + i])
            return 0;
    return 1;
}

/* ============================= objects ============================= */

static struct zjs_obj *obj_get(struct zjs *j, uint32_t idx) {
    if (idx >= ZJS_OBJECTS || !j->objects[idx].used)
        return 0;
    return &j->objects[idx];
}

static int obj_new(struct zjs *j, uint8_t kind, uint32_t *idx_out) {
    uint32_t i;
    for (i = 0; i < ZJS_OBJECTS; ++i) {
        if (!j->objects[i].used) {
            struct zjs_obj *o = &j->objects[i];
            zd_memset(o, 0, sizeof(*o));
            o->used = 1;
            o->kind = kind;
            o->proto = UINT32_MAX;
            o->jit_off = -1;
            o->call_count = 0;
            o->code_end = 0;
            o->fb_mono = 1;
            o->tier = 0;
            if (i >= j->obj_count)
                j->obj_count = i + 1; /* high-water mark for iteration */
            *idx_out = i;
            return 0;
        }
    }
    return -ZD_ENOSPC;
}

/* ---- hidden classes (shapes) ----
 * shape 0 is reserved for the empty layout.  Adding property `name` to an
 * object moves it to the (unique) child shape of its current shape.  The
 * invariant props[i].name == shapes[shape].names[i] lets inline caches
 * turn property access into one shape compare + one indexed load. */
static void shape_ensure(struct zjs *j) {
    if (j->shape_count == 0) {
        j->shapes[0].count = 0;
        j->shapes[0].parent = 0xffffu;
        j->shape_count = 1;
    }
}

static void shape_update(struct zjs *j, struct zjs_obj *o, uint32_t name) {
    uint32_t i, parent = o->shape, want = o->prop_count; /* = old count + 1 */
    shape_ensure(j);
    for (i = 0; i < j->shape_count; ++i) {
        struct zjs_shape *sh = &j->shapes[i];
        if (sh->parent == parent && sh->count == want &&
            sh->names[want - 1] == name) {
            o->shape = (uint16_t)i;
            return;
        }
    }
    if (j->shape_count < ZJS_SHAPES) {
        struct zjs_shape *sh = &j->shapes[j->shape_count];
        uint32_t k;
        sh->count = (uint8_t)want;
        sh->parent = parent;
        for (k = 0; k + 1 < want; ++k)
            sh->names[k] = j->shapes[parent].names[k];
        sh->names[want - 1] = name;
        o->shape = j->shape_count++;
    }
    /* shape table full: keep the old shape - the invariant still holds for
     * the object's earlier properties; inline caches just never hit for
     * the new tail (they compare the full shape id) */
}

static struct zjs_val *obj_slot(struct zjs *j, struct zjs_obj *o,
                                uint32_t name, int create) {
    uint32_t i;
    for (i = 0; i < o->prop_count; ++i)
        if (str_eq(j, o->props[i].name, name))
            return &o->props[i].value;
    /* prototype chain lookup */
    if (!create && o->proto != UINT32_MAX) {
        struct zjs_obj *p = obj_get(j, o->proto);
        while (p) {
            for (i = 0; i < p->prop_count; ++i)
                if (str_eq(j, p->props[i].name, name))
                    return &p->props[i].value;
            p = p->proto != UINT32_MAX ? obj_get(j, p->proto) : 0;
        }
    }
    if (!create)
        return 0;
    if (o->prop_count >= ZJS_PROPS)
        return 0;
    o->props[o->prop_count].name = name;
    o->props[o->prop_count].value = mk_undef();
    o->prop_count++;
    shape_update(j, o, name);
    return &o->props[o->prop_count - 1].value;
}

/* ============================= globals ============================= */

static struct zjs_global *glob_find(struct zjs *j, uint32_t name,
                                    int create) {
    uint32_t i;
    for (i = 0; i < ZJS_GLOBALS; ++i) {
        if (j->globals[i].used && str_eq(j, j->globals[i].name, name))
            return &j->globals[i];
    }
    if (!create)
        return 0;
    for (i = 0; i < ZJS_GLOBALS; ++i) {
        if (!j->globals[i].used) {
            j->globals[i].used = 1;
            j->globals[i].name = name;
            j->globals[i].value = mk_undef();
            return &j->globals[i];
        }
    }
    return 0;
}

int zjs_get_global(struct zjs *j, const char *name, struct zjs_val *out) {
    struct zjs_global *g;
    uint32_t i;
    if (!j || !name || !out)
        return -ZD_EINVAL;
    for (i = 0; i < j->str_count; ++i) {
        if (j->str_len[i] == v_len(name)) {
            uint32_t k = 0;
            while (k < j->str_len[i] &&
                   j->str_arena[j->str_off[i] + k] == name[k])
                ++k;
            if (k == j->str_len[i]) {
                g = glob_find(j, i, 0);
                if (g) {
                    *out = g->value;
                    return 0;
                }
                return -ZD_ENOENT;
            }
        }
    }
    return -ZD_ENOENT;
}

int zjs_set_global(struct zjs *j, const char *name, struct zjs_val v) {
    struct zjs_global *g;
    int idx;
    if (!j || !name)
        return -ZD_EINVAL;
    idx = zjs_intern(j, name, v_len(name));
    if (idx < 0)
        return idx;
    g = glob_find(j, (uint32_t)idx, 1);
    if (!g)
        return -ZD_ENOSPC;
    g->value = v;
    return 0;
}

/* ============================= natives ============================= */

int zjs_register_native(struct zjs *j, const char *name, zjs_native_fn fn) {
    int idx;
    if (!j || !name || !fn || j->native_count >= ZJS_NATIVES)
        return -ZD_EINVAL;
    idx = zjs_intern(j, name, v_len(name));
    if (idx < 0)
        return idx;
    j->natives[j->native_count].name = (uint32_t)idx;
    j->natives[j->native_count].used = 1;
    j->natives[j->native_count].fn = fn;
    /* bind the native as a global value for calls */
    {
        struct zjs_global *g = glob_find(j, (uint32_t)idx, 1);
        if (!g)
            return -ZD_ENOSPC;
        g->value.type = ZJS_T_NATIVE;
        g->value.u.obj = j->native_count;
    }
    j->native_count++;
    return 0;
}

/* ============================= compiler ============================= */

struct zjs_c {
    struct zjs *j;
    struct zjs_token t;        /* current token */
    uint32_t locals[ZJS_LOCALS];
    uint32_t nlocals, arity;
    uint32_t scratch;          /* local slot for postfix ++/-- */
    int in_func;
    uint32_t breaks[32], nbreaks, continues[32], ncontinues;
    uint8_t loop_depth;
    int error;
};

static void c_err(struct zjs_c *c) {
    if (!c->error)
        c->error = 1;
}

static void advance(struct zjs_c *c) {
    if (zjs_next(c->j, &c->t) < 0 && c->t.kind == ZJS_TOK_ERROR)
        c_err(c);
}

static int accept(struct zjs_c *c, uint16_t kind) {
    if (c->t.kind == kind) {
        advance(c);
        return 1;
    }
    return 0;
}

static void expect(struct zjs_c *c, uint16_t kind) {
    if (!accept(c, kind))
        c_err(c);
}

static void emit(struct zjs_c *c, uint8_t b) {
    struct zjs *j = c->j;
    if (j->code_len >= ZJS_CODE_ARENA) {
        c_err(c);
        return;
    }
    j->code[j->code_len++] = b;
    j->stats.bytecode_ops++;
}

static void emit_u32(struct zjs_c *c, uint32_t v) {
    emit(c, (uint8_t)(v & 0xffu));
    emit(c, (uint8_t)((v >> 8) & 0xffu));
    emit(c, (uint8_t)((v >> 16) & 0xffu));
    emit(c, (uint8_t)((v >> 24) & 0xffu));
}

static void patch_u32(struct zjs_c *c, uint32_t at, uint32_t v) {
    struct zjs *j = c->j;
    if (at + 4 <= j->code_len) {
        j->code[at] = (uint8_t)(v & 0xffu);
        j->code[at + 1] = (uint8_t)((v >> 8) & 0xffu);
        j->code[at + 2] = (uint8_t)((v >> 16) & 0xffu);
        j->code[at + 3] = (uint8_t)((v >> 24) & 0xffu);
    }
}

/* emit op + u32 operand, return the operand slot for patching */
static uint32_t emit_jump(struct zjs_c *c, uint8_t op) {
    emit(c, op);
    emit_u32(c, 0);
    return c->j->code_len - 4;
}

static int intern_tok(struct zjs_c *c) {
    int idx = zjs_intern(c->j, c->j->src + c->t.start, c->t.len);
    if (idx < 0)
        c_err(c);
    return idx;
}

/* allocate a number-literal slot (max 256 distinct per program) */
static uint32_t num_slot(struct zjs_c *c, double v) {
    struct zjs *j = c->j;
    if (j->number_count >= 2048) {
        c_err(c);
        return 0;
    }
    j->numbers[j->number_count] = v;
    return j->number_count++;
}

static int local_find(struct zjs_c *c, uint32_t name) {
    uint32_t i = c->nlocals;
    while (i--) {
        if (str_eq(c->j, c->locals[i], name))
            return (int)i;
    }
    return -1;
}

static int local_add(struct zjs_c *c, uint32_t name) {
    if (c->nlocals >= ZJS_LOCALS)
        return -ZD_ENOSPC;
    c->locals[c->nlocals] = name;
    return (int)c->nlocals++;
}

/* ---- expression compilation ---- */

enum tgt_kind {
    TGT_NONE = 0,   /* value already on stack */
    TGT_LOCAL,
    TGT_GLOBAL,
    TGT_PROP,       /* obj on stack, name in a */
    TGT_ELEM        /* obj+idx on stack */
};

struct tgt {
    uint8_t kind;
    uint32_t a;
};

static void close_tgt(struct zjs_c *c, struct tgt *g) {
    switch (g->kind) {
    case TGT_LOCAL:
        emit(c, ZJS_OP_GET_LOCAL);
        emit_u32(c, g->a);
        break;
    case TGT_GLOBAL:
        emit(c, ZJS_OP_GET_GLOBAL);
        emit_u32(c, g->a);
        break;
    case TGT_PROP:
        emit(c, ZJS_OP_GET_PROP);
        emit_u32(c, g->a);
        break;
    case TGT_ELEM:
        emit(c, ZJS_OP_GET_ELEM);
        break;
    default:
        break;
    }
    g->kind = TGT_NONE;
}

static void parse_expr_bp(struct zjs_c *c, int min_bp);
static void emit_binop(struct zjs_c *c, uint16_t tok);
static void emit_store(struct zjs_c *c, struct tgt *g);
static int parse_stmt(struct zjs_c *c);

static void parse_stmt_pop(struct zjs_c *c) {
    if (parse_stmt(c))
        emit(c, ZJS_OP_POP);
}

static void parse_args(struct zjs_c *c, uint32_t *argc_out) {
    uint32_t argc = 0;
    expect(c, ZJS_TOK_LP);
    if (c->t.kind != ZJS_TOK_RP) {
        do {
            parse_expr_bp(c, 1);
            ++argc;
        } while (accept(c, ZJS_TOK_COMMA));
    }
    expect(c, ZJS_TOK_RP);
    *argc_out = argc;
}

static void compile_function(struct zjs_c *c, uint32_t name, int is_method);

static void parse_atom_postfix(struct zjs_c *c, struct tgt *g,
                            int allow_calls) {
    g->kind = TGT_NONE;
    switch (c->t.kind) {
    case ZJS_TOK_NUM: {
        uint32_t idx = num_slot(c, c->t.number);
        emit(c, ZJS_OP_PUSH_NUM);
        emit_u32(c, idx);
        advance(c);
        break;
    }
    case ZJS_TOK_STR:
        emit(c, ZJS_OP_PUSH_STR);
        emit_u32(c, c->t.str_idx);
        advance(c);
        break;
    case ZJS_TOK_IDENT: {
        uint32_t name = (uint32_t)intern_tok(c);
        int slot;
        advance(c);
        slot = c->in_func ? local_find(c, name) : -1;
        if (slot >= 0) {
            g->kind = TGT_LOCAL;
            g->a = (uint32_t)slot;
        } else {
            g->kind = TGT_GLOBAL;
            g->a = name;
        }
        break;
    }
    case ZJS_TOK_KW_FUNCTION: {
        /* function EXPRESSION: function [name](args){...} — compiles to a
         * function value left on the stack (declarations are handled in
         * parse_stmt).  Real pages lean on these heavily (callbacks). */
        advance(c);
        if (c->t.kind == ZJS_TOK_IDENT)
            advance(c); /* optional name: parsed, not bound (documented) */
        compile_function(c, 0, 0);
        break;
    }
    case ZJS_TOK_KW_THIS:
            emit(c, ZJS_OP_GET_THIS);
        advance(c);
        break;
    case ZJS_TOK_KW_TRUE:
        emit(c, ZJS_OP_PUSH_TRUE);
        advance(c);
        break;
    case ZJS_TOK_KW_FALSE:
        emit(c, ZJS_OP_PUSH_FALSE);
        advance(c);
        break;
    case ZJS_TOK_KW_NULL:
        emit(c, ZJS_OP_PUSH_NULL);
        advance(c);
        break;
    case ZJS_TOK_KW_UNDEF:
        emit(c, ZJS_OP_PUSH_UNDEF);
        advance(c);
        break;
    case ZJS_TOK_LP:
        advance(c);
        parse_expr_bp(c, 1);
        expect(c, ZJS_TOK_RP);
        break;
    case ZJS_TOK_LB: { /* array literal */
        uint32_t n = 0;
        advance(c);
        emit(c, ZJS_OP_NEW_ARRAY);
        if (c->t.kind != ZJS_TOK_RB) {
            do {
                emit(c, ZJS_OP_DUP);
                emit(c, ZJS_OP_PUSH_NUM);
                emit_u32(c, num_slot(c, (double)n));
                parse_expr_bp(c, 1);
                emit(c, ZJS_OP_SET_ELEM);
                emit(c, ZJS_OP_POP);
                ++n;
            } while (accept(c, ZJS_TOK_COMMA));
        }
        expect(c, ZJS_TOK_RB);
        break;
    }
    case ZJS_TOK_LBR: { /* object literal */
        advance(c);
        emit(c, ZJS_OP_NEW_OBJECT);
        if (c->t.kind != ZJS_TOK_RBR) {
            do {
                uint32_t name;
                if (c->t.kind == ZJS_TOK_IDENT || c->t.kind == ZJS_TOK_STR)
                    name = (uint32_t)intern_tok(c);
                else {
                    c_err(c);
                    return;
                }
                advance(c);
                expect(c, ZJS_TOK_COLON);
                emit(c, ZJS_OP_DUP);
                parse_expr_bp(c, 1);
                emit(c, ZJS_OP_SET_PROP);
                emit_u32(c, name);
                emit(c, ZJS_OP_POP);
            } while (accept(c, ZJS_TOK_COMMA));
        }
        expect(c, ZJS_TOK_RBR);
        break;
    }
    case ZJS_TOK_KW_NEW: {
        advance(c);
        parse_atom_postfix(c, g, 0);
        close_tgt(c, g);
        if (accept(c, ZJS_TOK_LP)) {
            uint32_t argc = 0;
            if (c->t.kind != ZJS_TOK_RP) {
                do {
                    parse_expr_bp(c, 1);
                    ++argc;
                } while (accept(c, ZJS_TOK_COMMA));
            }
            expect(c, ZJS_TOK_RP);
            emit(c, ZJS_OP_CALL_NEW);
            emit_u32(c, argc);
        } else {
            emit(c, ZJS_OP_CALL_NEW);
            emit_u32(c, 0);
        }
        break;
    }
    default:
        c_err(c);
        return;
    }

    /* postfix chain: calls, members, indexing, ++/-- */
    for (;;) {
        if (c->t.kind == ZJS_TOK_INC || c->t.kind == ZJS_TOK_DEC) {
            uint16_t op = c->t.kind;
            struct tgt saved = *g;
            advance(c);
            if (g->kind == TGT_NONE) {
                c_err(c);
            } else {
                /* save old value in the scratch slot, compute new,
                 * store it, then yield the OLD value (JS semantics) */
                if (g->kind == TGT_ELEM) {
                    emit(c, ZJS_OP_DUP2);
                    emit(c, ZJS_OP_GET_ELEM);
                } else if (g->kind == TGT_PROP) {
                    emit(c, ZJS_OP_DUP);
                    emit(c, ZJS_OP_GET_PROP);
                    emit_u32(c, g->a);
                } else {
                    close_tgt(c, g);
                }
                emit(c, ZJS_OP_SET_LOCAL);
                emit_u32(c, c->scratch);       /* scratch = old (value stays) */
                emit(c, ZJS_OP_PUSH_NUM);
                emit_u32(c, num_slot(c, 1.0));
                emit_binop(c, op == ZJS_TOK_INC ? ZJS_TOK_PLUS
                                                : ZJS_TOK_MINUS);
                emit_store(c, &saved);         /* consumes obj/idx + new */
                emit(c, ZJS_OP_POP);
                emit(c, ZJS_OP_GET_LOCAL);
                emit_u32(c, c->scratch);
            }
            g->kind = TGT_NONE;
        } else if (c->t.kind == ZJS_TOK_LP && allow_calls) {
            /* plain call: build [this=undef, callee, args] */
            uint32_t argc = 0;
            close_tgt(c, g);
            emit(c, ZJS_OP_PUSH_UNDEF);
            emit(c, ZJS_OP_SWAP);
            parse_args(c, &argc);
            emit(c, ZJS_OP_CALL);
            emit_u32(c, argc);
            g->kind = TGT_NONE;
        } else if (c->t.kind == ZJS_TOK_DOT) {
            uint32_t name;
            advance(c);
            if (c->t.kind != ZJS_TOK_IDENT) {
                c_err(c);
                return;
            }
            name = (uint32_t)intern_tok(c);
            advance(c);
            close_tgt(c, g); /* base value on stack */
            if (c->t.kind == ZJS_TOK_LP) {
                uint32_t argc = 0;
                /* method call: [this=obj, fn, args] */
                emit(c, ZJS_OP_DUP);
                emit(c, ZJS_OP_GET_PROP);
                emit_u32(c, name);
                parse_args(c, &argc);
                emit(c, ZJS_OP_CALL);
                emit_u32(c, argc);
                g->kind = TGT_NONE;
            } else if (c->t.kind == ZJS_TOK_DOT || c->t.kind == ZJS_TOK_LB) {
                emit(c, ZJS_OP_GET_PROP);
                emit_u32(c, name);
                g->kind = TGT_NONE;
            } else {
                g->kind = TGT_PROP;
                g->a = name;
            }
        } else if (c->t.kind == ZJS_TOK_LB) {
            advance(c);
            close_tgt(c, g);
            parse_expr_bp(c, 1);
            expect(c, ZJS_TOK_RB);
            if (c->t.kind == ZJS_TOK_LP) {
                uint32_t argc = 0;
                emit(c, ZJS_OP_GET_ELEM);
                emit(c, ZJS_OP_PUSH_UNDEF);
                emit(c, ZJS_OP_SWAP);
                parse_args(c, &argc);
                emit(c, ZJS_OP_CALL);
                emit_u32(c, argc);
                g->kind = TGT_NONE;
            } else if (c->t.kind == ZJS_TOK_DOT || c->t.kind == ZJS_TOK_LB) {
                emit(c, ZJS_OP_GET_ELEM);
                g->kind = TGT_NONE;
            } else {
                g->kind = TGT_ELEM;
            }
        } else {
            break;
        }
    }
}

static int bp_of(uint16_t tok) {
    switch (tok) {
    case ZJS_TOK_OR:
        return 1;
    case ZJS_TOK_AND:
        return 2;
    case ZJS_TOK_EQ:
    case ZJS_TOK_NE:
        return 3;
    case ZJS_TOK_LT:
    case ZJS_TOK_LE:
    case ZJS_TOK_GT:
    case ZJS_TOK_GE:
        return 4;
    case ZJS_TOK_PLUS:
    case ZJS_TOK_MINUS:
        return 5;
    case ZJS_TOK_STAR:
    case ZJS_TOK_SLASH:
    case ZJS_TOK_MOD:
        return 6;
    default:
        return 0;
    }
}

static void emit_binop(struct zjs_c *c, uint16_t tok) {
    switch (tok) {
    case ZJS_TOK_PLUS: emit(c, ZJS_OP_ADD); break;
    case ZJS_TOK_MINUS: emit(c, ZJS_OP_SUB); break;
    case ZJS_TOK_STAR: emit(c, ZJS_OP_MUL); break;
    case ZJS_TOK_SLASH: emit(c, ZJS_OP_DIV); break;
    case ZJS_TOK_MOD: emit(c, ZJS_OP_MOD); break;
    case ZJS_TOK_EQ: emit(c, ZJS_OP_EQ); break;
    case ZJS_TOK_NE: emit(c, ZJS_OP_NE); break;
    case ZJS_TOK_LT: emit(c, ZJS_OP_LT); break;
    case ZJS_TOK_LE: emit(c, ZJS_OP_LE); break;
    case ZJS_TOK_GT: emit(c, ZJS_OP_GT); break;
    case ZJS_TOK_GE: emit(c, ZJS_OP_GE); break;
    default: break;
    }
}

/* assignment store for a closed target chain (obj/idx already emitted
 * in the right order): value on top of stack */
static void emit_store(struct zjs_c *c, struct tgt *g) {
    switch (g->kind) {
    case TGT_LOCAL:
        emit(c, ZJS_OP_SET_LOCAL);
        emit_u32(c, g->a);
        break;
    case TGT_GLOBAL:
        emit(c, ZJS_OP_SET_GLOBAL);
        emit_u32(c, g->a);
        break;
    case TGT_PROP:
        emit(c, ZJS_OP_SET_PROP);
        emit_u32(c, g->a);
        break;
    case TGT_ELEM:
        emit(c, ZJS_OP_SET_ELEM);
        break;
    default:
        break;
    }
}

static void parse_expr_bp(struct zjs_c *c, int min_bp) {
    struct tgt g;

    /* unary */
    if (c->t.kind == ZJS_TOK_INC || c->t.kind == ZJS_TOK_DEC) {
        /* prefix ++x / --x on a target: yields the new value */
        uint16_t op = c->t.kind;
        struct tgt g, saved;
        advance(c);
        parse_atom_postfix(c, &g, 1);
        saved = g;
        if (g.kind == TGT_ELEM) {
            emit(c, ZJS_OP_DUP2);
            emit(c, ZJS_OP_GET_ELEM);
        } else if (g.kind == TGT_PROP) {
            emit(c, ZJS_OP_DUP);
            emit(c, ZJS_OP_GET_PROP);
            emit_u32(c, g.a);
        } else {
            close_tgt(c, &g);
        }
        emit(c, ZJS_OP_PUSH_NUM);
        emit_u32(c, num_slot(c, 1.0));
        emit_binop(c, op == ZJS_TOK_INC ? ZJS_TOK_PLUS : ZJS_TOK_MINUS);
        emit_store(c, &saved);
        return;
    }
    if (c->t.kind == ZJS_TOK_MINUS || c->t.kind == ZJS_TOK_NOT ||
        c->t.kind == ZJS_TOK_PLUS) {
        uint16_t op = c->t.kind;
        advance(c);
        parse_expr_bp(c, 8);
        if (op == ZJS_TOK_MINUS)
            emit(c, ZJS_OP_NEG);
        else if (op == ZJS_TOK_NOT)
            emit(c, ZJS_OP_NOT);
        /* value on the stack; continue as a plain operand below */
        g.kind = TGT_NONE;
    } else {
        parse_atom_postfix(c, &g, 1);
    }

    for (;;) {
        uint16_t tok = c->t.kind;
        int bp;

        /* assignment (lowest precedence, right assoc) */
        if ((tok == ZJS_TOK_ASSIGN || tok == ZJS_TOK_PLUS_ASSIGN ||
             tok == ZJS_TOK_MINUS_ASSIGN) &&
            min_bp <= 1 && g.kind != TGT_NONE) {
            uint16_t op = tok;
            advance(c);
            if (op == ZJS_TOK_ASSIGN) {
                parse_expr_bp(c, 1);
                emit_store(c, &g);
            } else {
                /* compound: keep obj+idx on stack for the store */
                struct tgt saved = g;
                if (g.kind == TGT_ELEM) {
                    emit(c, ZJS_OP_DUP2);
                    emit(c, ZJS_OP_GET_ELEM);
                } else if (g.kind == TGT_PROP) {
                    emit(c, ZJS_OP_DUP);
                    emit(c, ZJS_OP_GET_PROP);
                    emit_u32(c, g.a);
                } else {
                    close_tgt(c, &g);
                }
                parse_expr_bp(c, 1);
                emit_binop(c, op == ZJS_TOK_PLUS_ASSIGN ? ZJS_TOK_PLUS
                                                        : ZJS_TOK_MINUS);
                emit_store(c, &saved);
            }
            g.kind = TGT_NONE;
            continue;
        }

        bp = bp_of(tok);
        if (bp == 0 || bp < min_bp)
            break;
        close_tgt(c, &g);
        advance(c);
        if (tok == ZJS_TOK_AND) {
            uint32_t end;
            emit(c, ZJS_OP_DUP);
            end = emit_jump(c, ZJS_OP_JMP_IF_FALSE_KEEP);
            emit(c, ZJS_OP_POP);
            parse_expr_bp(c, bp + 1);
            patch_u32(c, end, c->j->code_len);
            continue;
        }
        if (tok == ZJS_TOK_OR) {
            uint32_t end;
            emit(c, ZJS_OP_DUP);
            end = emit_jump(c, ZJS_OP_JMP_IF_TRUE_KEEP);
            emit(c, ZJS_OP_POP);
            parse_expr_bp(c, bp + 1);
            patch_u32(c, end, c->j->code_len);
            continue;
        }
        parse_expr_bp(c, bp + 1);
        emit_binop(c, tok);
    }
    /* ternary */
    if (min_bp <= 1 && c->t.kind == ZJS_TOK_QUESTION) {
        uint32_t else_j, end_j;
        close_tgt(c, &g);
        advance(c);
        else_j = emit_jump(c, ZJS_OP_JMP_IF_FALSE);
        parse_expr_bp(c, 1);
        expect(c, ZJS_TOK_COLON);
        end_j = emit_jump(c, ZJS_OP_JMP);
        patch_u32(c, else_j, c->j->code_len);
        parse_expr_bp(c, 1);
        patch_u32(c, end_j, c->j->code_len);
        return;
    }
    close_tgt(c, &g);
}

/* ---- statements ---- */

static void parse_block(struct zjs_c *c) {
    expect(c, ZJS_TOK_LBR);
    while (c->t.kind != ZJS_TOK_RBR && c->t.kind != ZJS_TOK_EOF &&
           !c->error)
        parse_stmt_pop(c);
    expect(c, ZJS_TOK_RBR);
}

static void compile_function(struct zjs_c *c, uint32_t name,
                             int is_method) {
    struct zjs *j = c->j;
    uint32_t save_nlocals = c->nlocals, save_arity = c->arity;
    uint32_t save_scratch = c->scratch;
    int save_in_func = c->in_func;
    uint32_t body_jmp, code_off, argc = 0, i;
    uint32_t saved[ZJS_LOCALS];

    (void)is_method;
    for (i = 0; i < ZJS_LOCALS; ++i)
        saved[i] = c->locals[i];

    body_jmp = emit_jump(c, ZJS_OP_JMP);
    code_off = j->code_len;
    c->in_func = 1;
    c->nlocals = 0;
    c->arity = 0;
    expect(c, ZJS_TOK_LP);
    if (c->t.kind != ZJS_TOK_RP) {
        do {
            uint32_t pname;
            if (c->t.kind != ZJS_TOK_IDENT) {
                c_err(c);
                return;
            }
            pname = (uint32_t)intern_tok(c);
            advance(c);
            if (local_add(c, pname) < 0) {
                c_err(c);
                return;
            }
            ++argc;
        } while (accept(c, ZJS_TOK_COMMA));
    }
    expect(c, ZJS_TOK_RP);
    c->arity = argc;
    /* scratch local for postfix ++/-- : the name contains \x01 so no
     * source identifier can ever collide with it (a plain "__post" used
     * to shadow globals called __post from inside every function). */
    c->scratch = (uint32_t)local_add(c, (uint32_t)zjs_intern(j, "\x01pst", 4));
    parse_block(c);
    emit(c, ZJS_OP_PUSH_UNDEF);
    emit(c, ZJS_OP_RET);
    patch_u32(c, body_jmp, j->code_len);
    {
        uint32_t body_end = j->code_len;

        emit(c, ZJS_OP_PUSH_FUNC);
        emit_u32(c, code_off);
        emit_u32(c, argc);
        emit_u32(c, c->nlocals);
        emit_u32(c, body_end);
    }
    if (name) {
        /* class method: proto on stack under the function */
        emit(c, ZJS_OP_SET_PROP);
        emit_u32(c, name);
        emit(c, ZJS_OP_POP);
    }
    for (i = 0; i < ZJS_LOCALS; ++i)
        c->locals[i] = saved[i];
    c->nlocals = save_nlocals;
    c->arity = save_arity;
    c->scratch = save_scratch;
    c->in_func = save_in_func;
}

static int parse_stmt(struct zjs_c *c) {
    switch (c->t.kind) {
    case ZJS_TOK_SEMI:
        advance(c);
        break;
    case ZJS_TOK_LBR:
        parse_block(c);
        break;
    case ZJS_TOK_KW_VAR:
    case ZJS_TOK_KW_LET:
    case ZJS_TOK_KW_CONST: {
        advance(c);
        do {
            uint32_t name;
            if (c->t.kind != ZJS_TOK_IDENT) {
                c_err(c);
                return 0;
            }
            name = (uint32_t)intern_tok(c);
            advance(c);
            if (accept(c, ZJS_TOK_ASSIGN))
                parse_expr_bp(c, 1);
            else
                emit(c, ZJS_OP_PUSH_UNDEF);
            if (c->in_func) {
                int slot = local_add(c, name);
                if (slot < 0) {
                    c_err(c);
                    return 0;
                }
                emit(c, ZJS_OP_SET_LOCAL);
                emit_u32(c, (uint32_t)slot);
            } else {
                emit(c, ZJS_OP_SET_GLOBAL);
                emit_u32(c, name);
            }
            emit(c, ZJS_OP_POP);
        } while (accept(c, ZJS_TOK_COMMA));
        accept(c, ZJS_TOK_SEMI);
        break;
    }
    case ZJS_TOK_KW_IF: {
        uint32_t else_j, end_j = 0;
        advance(c);
        expect(c, ZJS_TOK_LP);
        parse_expr_bp(c, 1);
        expect(c, ZJS_TOK_RP);
        else_j = emit_jump(c, ZJS_OP_JMP_IF_FALSE);
        parse_stmt_pop(c);
        if (accept(c, ZJS_TOK_KW_ELSE)) {
            end_j = emit_jump(c, ZJS_OP_JMP);
            patch_u32(c, else_j, c->j->code_len);
            parse_stmt_pop(c);
            patch_u32(c, end_j, c->j->code_len);
        } else {
            patch_u32(c, else_j, c->j->code_len);
        }
        break;
    }
    case ZJS_TOK_KW_WHILE: {
        uint32_t top = c->j->code_len, exit_j;
        uint32_t mark_b = c->nbreaks, mark_c = c->ncontinues;
        advance(c);
        expect(c, ZJS_TOK_LP);
        parse_expr_bp(c, 1);
        expect(c, ZJS_TOK_RP);
        exit_j = emit_jump(c, ZJS_OP_JMP_IF_FALSE);
        parse_stmt_pop(c);
        {
            uint32_t back = emit_jump(c, ZJS_OP_JMP);
            patch_u32(c, back, top);
        }
        patch_u32(c, exit_j, c->j->code_len);
        while (c->nbreaks > mark_b)
            patch_u32(c, c->breaks[--c->nbreaks], c->j->code_len);
        while (c->ncontinues > mark_c)
            patch_u32(c, c->continues[--c->ncontinues], top);
        break;
    }
    case ZJS_TOK_KW_FOR: {
        uint32_t cond_pos, exit_j = 0, body_jmp, step_pos;
        uint32_t mark_b = c->nbreaks, mark_c = c->ncontinues;
        advance(c);
        expect(c, ZJS_TOK_LP);
        if (c->t.kind != ZJS_TOK_SEMI)
            parse_stmt_pop(c); /* init (decl or expr) */
        else
            advance(c);
        cond_pos = c->j->code_len;
        if (c->t.kind != ZJS_TOK_SEMI) {
            parse_expr_bp(c, 1);
            exit_j = emit_jump(c, ZJS_OP_JMP_IF_FALSE);
        }
        expect(c, ZJS_TOK_SEMI);
        body_jmp = emit_jump(c, ZJS_OP_JMP);
        step_pos = c->j->code_len;
        if (c->t.kind != ZJS_TOK_RP) {
            parse_expr_bp(c, 1);
            emit(c, ZJS_OP_POP);
        }
        expect(c, ZJS_TOK_RP);
        {
            uint32_t back = emit_jump(c, ZJS_OP_JMP);
            patch_u32(c, back, cond_pos);
        }
        patch_u32(c, body_jmp, c->j->code_len);
        parse_stmt_pop(c);
        {
            uint32_t back = emit_jump(c, ZJS_OP_JMP);
            patch_u32(c, back, step_pos);
        }
        if (exit_j)
            patch_u32(c, exit_j, c->j->code_len);
        while (c->nbreaks > mark_b)
            patch_u32(c, c->breaks[--c->nbreaks], c->j->code_len);
        while (c->ncontinues > mark_c)
            patch_u32(c, c->continues[--c->ncontinues], step_pos);
        break;
    }
    case ZJS_TOK_KW_BREAK:
        advance(c);
        accept(c, ZJS_TOK_SEMI);
        if (c->nbreaks < 32)
            c->breaks[c->nbreaks++] = emit_jump(c, ZJS_OP_JMP);
        else
            c_err(c);
        break;
    case ZJS_TOK_KW_CONTINUE:
        advance(c);
        accept(c, ZJS_TOK_SEMI);
        if (c->ncontinues < 32)
            c->continues[c->ncontinues++] = emit_jump(c, ZJS_OP_JMP);
        else
            c_err(c);
        break;
    case ZJS_TOK_KW_FUNCTION: {
        uint32_t name;
        advance(c);
        if (c->t.kind != ZJS_TOK_IDENT) {
            c_err(c);
            return 0;
        }
        name = (uint32_t)intern_tok(c);
        advance(c);
        compile_function(c, 0, 0);
        if (c->in_func) {
            int slot = local_find(c, name);
            if (slot < 0)
                slot = local_add(c, name);
            emit(c, ZJS_OP_SET_LOCAL);
            emit_u32(c, (uint32_t)slot);
        } else {
            emit(c, ZJS_OP_SET_GLOBAL);
            emit_u32(c, name);
        }
        emit(c, ZJS_OP_POP);
        break;
    }
    case ZJS_TOK_KW_CLASS: {
        uint32_t name;
        advance(c);
        if (c->t.kind != ZJS_TOK_IDENT) {
            c_err(c);
            return 0;
        }
        name = (uint32_t)intern_tok(c);
        advance(c);
        expect(c, ZJS_TOK_LBR);
        emit(c, ZJS_OP_NEW_OBJECT); /* prototype */
        {
            uint32_t ctor_name = (uint32_t)zjs_intern(c->j, "constructor", 11);
            int has_ctor = 0;
            while (c->t.kind != ZJS_TOK_RBR && !c->error) {
                uint32_t mname;
                if (c->t.kind != ZJS_TOK_IDENT) {
                    c_err(c);
                    return 0;
                }
                mname = (uint32_t)intern_tok(c);
                advance(c);
                if (mname == ctor_name)
                    has_ctor = 1;
                /* method: proto on stack under the function */
                emit(c, ZJS_OP_DUP);
                compile_function(c, mname, 1);
            }
            expect(c, ZJS_TOK_RBR);
            if (!has_ctor) {
                /* synthesize an empty constructor */
                uint32_t skip_j = emit_jump(c, ZJS_OP_JMP);
                uint32_t stub = c->j->code_len;
                uint32_t stub_end;
                emit(c, ZJS_OP_PUSH_UNDEF);
                emit(c, ZJS_OP_RET);
                stub_end = c->j->code_len;
                patch_u32(c, skip_j, c->j->code_len);
                emit(c, ZJS_OP_DUP);
                emit(c, ZJS_OP_PUSH_FUNC);
                emit_u32(c, stub);
                emit_u32(c, 0);
                emit_u32(c, 1);
                emit_u32(c, stub_end);
                emit(c, ZJS_OP_SET_PROP);
                emit_u32(c, ctor_name);
                emit(c, ZJS_OP_POP);
            }
        }
        /* [proto] on stack: build the class object */
        emit(c, ZJS_OP_DUP);
        emit(c, ZJS_OP_PUSH_STR);
        emit_u32(c, (uint32_t)zjs_intern(c->j, "constructor", 11));
        emit(c, ZJS_OP_GET_ELEM);      /* proto.constructor -> [proto, ctor] */
        emit(c, ZJS_OP_SWAP);          /* [ctor, proto] */
        emit(c, ZJS_OP_SET_PROP);      /* ctor.prototype = proto -> [proto] */
        emit_u32(c, (uint32_t)zjs_intern(c->j, "prototype", 9));
        emit(c, ZJS_OP_PUSH_STR);
        emit_u32(c, (uint32_t)zjs_intern(c->j, "constructor", 11));
        emit(c, ZJS_OP_GET_ELEM);      /* -> [ctor] */
        if (c->in_func) {
            int slot = local_find(c, name);
            if (slot < 0)
                slot = local_add(c, name);
            emit(c, ZJS_OP_SET_LOCAL);
            emit_u32(c, (uint32_t)slot);
        } else {
            emit(c, ZJS_OP_SET_GLOBAL);
            emit_u32(c, name);
        }
        emit(c, ZJS_OP_POP);
        break;
    }
    case ZJS_TOK_KW_RETURN:
        advance(c);
        if (c->t.kind != ZJS_TOK_SEMI && c->t.kind != ZJS_TOK_RBR &&
            c->t.kind != ZJS_TOK_EOF)
            parse_expr_bp(c, 1);
        else
            emit(c, ZJS_OP_PUSH_UNDEF);
        accept(c, ZJS_TOK_SEMI);
        emit(c, ZJS_OP_RET);
        break;
    default: {
        parse_expr_bp(c, 1);
        accept(c, ZJS_TOK_SEMI);
        return 1;
    }
    }
    return 0;
}

/* ============================= VM ============================= */

static int vm_run(struct zjs *j, struct zjs_val *result,
                  uint32_t stop_depth) {
    uint32_t ip = j->frames[j->frame_count - 1].ip;

#define PUSH(v)                                                                \
    do {                                                                       \
        if (j->sp >= ZJS_STACK)                                                \
            goto oops;                                                         \
        j->stack[j->sp++] = (v);                                               \
    } while (0)
#define POPP() (j->sp ? j->stack[--j->sp] : mk_undef())
    for (;;) {
        uint8_t op;
        if (j->intern_oom) { /* honest failure: engine pool exhausted */
            j->intern_oom = 0;
            j->stats.errors++;
            j->last_error = -ZD_ENOSPC;
            return -ZD_ENOSPC;
        }
        if (ip >= j->code_len)
            break;
        op = j->code[ip++];
        j->stats.vm_ops++;
        switch (op) {
        case ZJS_OP_NOP:
            break;
        case ZJS_OP_PUSH_UNDEF: PUSH(mk_undef()); break;
        case ZJS_OP_PUSH_NULL: PUSH(mk_obj(ZJS_T_NULL, 0)); break;
        case ZJS_OP_PUSH_TRUE: PUSH(mk_bool(1)); break;
        case ZJS_OP_PUSH_FALSE: PUSH(mk_bool(0)); break;
        case ZJS_OP_PUSH_NUM: {
            uint32_t k;
            if (ip + 4 > j->code_len)
                goto oops;
            k = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                ((uint32_t)j->code[ip + 2] << 16) |
                ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            PUSH(mk_num(k < 2048 ? j->numbers[k] : 0.0));
            break;
        }
        case ZJS_OP_PUSH_STR: {
            uint32_t k;
            if (ip + 4 > j->code_len)
                goto oops;
            k = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                ((uint32_t)j->code[ip + 2] << 16) |
                ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            PUSH(mk_str(k));
            break;
        }
        case ZJS_OP_POP:
            (void)POPP();
            break;
        case ZJS_OP_DUP: {
            struct zjs_val v = POPP();
            PUSH(v);
            PUSH(v);
            break;
        }
        case ZJS_OP_DUP2: {
            struct zjs_val a, b;
            if (j->sp < 2)
                goto oops;
            a = j->stack[j->sp - 2];
            b = j->stack[j->sp - 1];
            PUSH(a);
            PUSH(b);
            break;
        }
        case ZJS_OP_SWAP: {
            struct zjs_val a, b;
            if (j->sp < 2)
                goto oops;
            a = j->stack[j->sp - 2];
            j->stack[j->sp - 2] = j->stack[j->sp - 1];
            j->stack[j->sp - 1] = a;
            (void)b;
            break;
        }
        case ZJS_OP_GET_THIS: {
            uint32_t b = j->frames[j->frame_count - 1].base;
            PUSH(j->stack[b]);
            break;
        }
        case ZJS_OP_ADD:
        case ZJS_OP_SUB:
        case ZJS_OP_MUL:
        case ZJS_OP_DIV:
        case ZJS_OP_MOD:
        case ZJS_OP_EQ:
        case ZJS_OP_NE:
        case ZJS_OP_LT:
        case ZJS_OP_LE:
        case ZJS_OP_GT:
        case ZJS_OP_GE: {
            struct zjs_val b = POPP(), a = POPP();
            PUSH(zjs_vm_binop(j, op, a, b));
            break;
        }
        case ZJS_OP_NOT: {
            struct zjs_val a = POPP();
            int t = a.type == ZJS_T_STRING
                        ? (a.u.str < j->str_count
                               ? j->str_len[a.u.str] != 0
                               : 0)
                        : zjs_truthy(a);
            PUSH(mk_bool(!t));
            break;
        }
        case ZJS_OP_NEG: {
            struct zjs_val a = POPP();
            PUSH(mk_num(-zjs_number(j, a)));
            break;
        }
        case ZJS_OP_JMP:
        case ZJS_OP_JMP_IF_FALSE:
        case ZJS_OP_JMP_IF_TRUE:
        case ZJS_OP_JMP_IF_FALSE_KEEP:
        case ZJS_OP_JMP_IF_TRUE_KEEP: {
            uint32_t target;
            if (ip + 4 > j->code_len)
                goto oops;
            target = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                     ((uint32_t)j->code[ip + 2] << 16) |
                     ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            if (op == ZJS_OP_JMP) {
                ip = target;
                break;
            }
            {
                struct zjs_val v = j->sp ? j->stack[j->sp - 1] : mk_undef();
                int t = v.type == ZJS_T_STRING
                            ? (v.u.str < j->str_count
                                   ? j->str_len[v.u.str] != 0
                                   : 0)
                            : zjs_truthy(v);
                int keep = op == ZJS_OP_JMP_IF_FALSE_KEEP ||
                           op == ZJS_OP_JMP_IF_TRUE_KEEP;
                int take = (op == ZJS_OP_JMP_IF_FALSE ||
                            op == ZJS_OP_JMP_IF_FALSE_KEEP)
                               ? !t
                               : t;
                if (!keep)
                    (void)POPP();
                if (take)
                    ip = target;
            }
            break;
        }
        case ZJS_OP_CALL:
        case ZJS_OP_CALL_NEW: {
            uint32_t argc;
            struct zjs_val res;
            if (ip + 4 > j->code_len)
                goto oops;
            argc = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                   ((uint32_t)j->code[ip + 2] << 16) |
                   ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            if (zjs_vm_call(j, argc, op == ZJS_OP_CALL_NEW, &res) < 0)
                goto oops;
            (void)res;
            break;
        }
        case ZJS_OP_RET: {
            struct zjs_val v = POPP();
            uint32_t b;
            uint8_t was_new;
            if (!j->frame_count)
                goto oops;
            j->frame_count--;
            b = j->frames[j->frame_count].base;
            was_new = j->frames[j->frame_count].is_new;
            /* `new` yields the instance unless ctor returned an object */
            if (was_new && v.type != ZJS_T_OBJECT &&
                v.type != ZJS_T_FUNCTION && b < j->sp)
                v = j->stack[b];
            if (j->frame_count == stop_depth) {
                *result = v;
                j->sp = b;
                PUSH(v);
                return 0;
            }
            ip = j->frames[j->frame_count].ip;
            j->sp = b;
            PUSH(v);
            break;
        }
        case ZJS_OP_GET_LOCAL:
        case ZJS_OP_SET_LOCAL: {
            uint32_t slot;
            if (ip + 4 > j->code_len)
                goto oops;
            slot = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                   ((uint32_t)j->code[ip + 2] << 16) |
                   ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            if (op == ZJS_OP_GET_LOCAL) {
                uint32_t at = j->frames[j->frame_count - 1].base + 2 + slot;
                if (at >= j->sp)
                    goto oops;
                PUSH(j->stack[at]);
            } else {
                struct zjs_val v = POPP();
                uint32_t at = j->frames[j->frame_count - 1].base + 2 + slot;
                if (at >= ZJS_STACK)
                    goto oops;
                j->stack[at] = v;
                PUSH(v);
            }
            break;
        }
        case ZJS_OP_GET_GLOBAL:
        case ZJS_OP_SET_GLOBAL: {
            uint32_t name;
            if (ip + 4 > j->code_len)
                goto oops;
            name = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                   ((uint32_t)j->code[ip + 2] << 16) |
                   ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            if (op == ZJS_OP_GET_GLOBAL) {
                struct zjs_global *g = glob_find(j, name, 0);
                PUSH(g ? g->value : mk_undef());
            } else {
                struct zjs_val v = POPP();
                struct zjs_global *g = glob_find(j, name, 1);
                if (!g)
                    goto oops;
                g->value = v;
                PUSH(v);
            }
            break;
        }
        case ZJS_OP_GET_PROP:
        case ZJS_OP_SET_PROP: {
            uint32_t name;
            if (ip + 4 > j->code_len)
                goto oops;
            name = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                   ((uint32_t)j->code[ip + 2] << 16) |
                   ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            if (op == ZJS_OP_GET_PROP) {
                struct zjs_val o = POPP();
                struct zjs_val *slot = 0;
                int len_idx = zjs_intern(j, "length", 6);
                if (len_idx >= 0 && str_eq(j, name, (uint32_t)len_idx)) {
                    if (o.type == ZJS_T_ARRAY && o.u.obj < ZJS_OBJECTS) {
                        PUSH(mk_num((double)j->objects[o.u.obj].arr_len));
                        break;
                    }
                    if (o.type == ZJS_T_STRING && o.u.str < j->str_count) {
                        PUSH(mk_num((double)j->str_len[o.u.str]));
                        break;
                    }
                }
                /* builtin methods on string/array/object values */
                {
                    uint8_t rt = 0;
                    if (o.type == ZJS_T_STRING)
                        rt = ZJS_T_STRING;
                    else if (o.type == ZJS_T_ARRAY)
                        rt = ZJS_T_ARRAY;
                    else if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION)
                        rt = ZJS_T_OBJECT;
                    if (rt) {
                        uint32_t bm = bm_lookup(j, rt, name);
                        if (bm) {
                            PUSH(mk_bmethod(bm));
                            break;
                        }
                    }
                }
                if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
                    struct zjs_obj *ob = obj_get(j, o.u.obj);
                    if (ob)
                        slot = obj_slot(j, ob, name, 0);
                }
                PUSH(slot ? *slot : mk_undef());
            } else {
                struct zjs_val v = POPP(), o = POPP();
                if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
                    struct zjs_obj *ob = obj_get(j, o.u.obj);
                    struct zjs_val *slot = ob ? obj_slot(j, ob, name, 1)
                                              : 0;
                    if (slot)
                        *slot = v;
                }
                PUSH(v);
            }
            break;
        }
        case ZJS_OP_GET_ELEM:
        case ZJS_OP_SET_ELEM: {
            if (op == ZJS_OP_GET_ELEM) {
                struct zjs_val k = POPP(), o = POPP();
                struct zjs_val out = mk_undef();
                if (o.type == ZJS_T_ARRAY && o.u.obj < ZJS_OBJECTS) {
                    struct zjs_obj *arr = &j->objects[o.u.obj];
                    uint32_t idx = (uint32_t)zjs_number(j, k);
                    if (arr->used && idx < arr->arr_len)
                        out = j->arr_arena[arr->arr_off + idx];
                } else if (o.type == ZJS_T_OBJECT ||
                           o.type == ZJS_T_FUNCTION) {
                    char buf[32];
                    uint32_t n;
                    struct zjs_obj *ob = obj_get(j, o.u.obj);
                    if (k.type == ZJS_T_STRING)
                        n = k.u.str;
                    else {
                        n = (uint32_t)j_num_str(zjs_number(j, k), buf,
                                                sizeof(buf));
                        {
                            int idx = zjs_intern(j, buf, n);
                            n = idx < 0 ? 0xffffffffu : (uint32_t)idx;
                        }
                    }
                    if (ob && n != 0xffffffffu) {
                        struct zjs_val *slot = obj_slot(j, ob, n, 0);
                        if (slot)
                            out = *slot;
                    }
                } else if (o.type == ZJS_T_STRING &&
                           o.u.str < j->str_count) {
                    uint32_t idx = (uint32_t)zjs_number(j, k);
                    if (idx < j->str_len[o.u.str])
                        out = mk_str(zjs_intern(
                            j, j->str_arena + j->str_off[o.u.str] + idx, 1));
                }
                PUSH(out);
            } else {
                struct zjs_val v = POPP(), k = POPP(), o = POPP();
                if (o.type == ZJS_T_ARRAY && o.u.obj < ZJS_OBJECTS) {
                    struct zjs_obj *arr = &j->objects[o.u.obj];
                    uint32_t idx = (uint32_t)zjs_number(j, k);
if (arr->used && idx < ZJS_ARR_ARENA) {
                        if (arr->arr_len < idx + 1) {
                            uint32_t k2;
                            for (k2 = arr->arr_len; k2 <= idx; ++k2)
                                j->arr_arena[arr->arr_off + k2] = mk_undef();
                            arr->arr_len = idx + 1;
                        }
                        j->arr_arena[arr->arr_off + idx] = v;
                    }
                } else if (o.type == ZJS_T_OBJECT ||
                           o.type == ZJS_T_FUNCTION) {
                    char buf[32];
                    uint32_t n;
                    struct zjs_obj *ob = obj_get(j, o.u.obj);
                    if (k.type == ZJS_T_STRING)
                        n = k.u.str;
                    else {
                        int ix = zjs_intern(
                            j, buf,
                            j_num_str(zjs_number(j, k), buf, sizeof(buf)));
                        n = ix < 0 ? 0xffffffffu : (uint32_t)ix;
                    }
                    if (ob && n != 0xffffffffu) {
                        struct zjs_val *slot = obj_slot(j, ob, n, 1);
                        if (slot)
                            *slot = v;
                    }
                }
                PUSH(v);
            }
            break;
        }
        case ZJS_OP_NEW_OBJECT: {
            uint32_t idx;
            if (obj_new(j, ZJS_T_OBJECT, &idx) < 0)
                goto oops;
            PUSH(mk_obj(ZJS_T_OBJECT, idx));
            break;
        }
        case ZJS_OP_NEW_ARRAY: {
            uint32_t idx;
            if (obj_new(j, ZJS_T_ARRAY, &idx) < 0)
                goto oops;
            j->objects[idx].arr_off = j->arr_used;
            j->objects[idx].arr_len = 0;
            if (j->arr_used + 1024 <= ZJS_ARR_ARENA)
                j->arr_used += 1024; /* per-array element window */
            PUSH(mk_obj(ZJS_T_ARRAY, idx));
            break;
        }
        case ZJS_OP_PUSH_FUNC: {
            uint32_t code_off, arity, locals, code_end, idx;
            struct zjs_obj *f;
            if (ip + 16 > j->code_len)
                goto oops;
            code_off = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                       ((uint32_t)j->code[ip + 2] << 16) |
                       ((uint32_t)j->code[ip + 3] << 24);
            arity = j->code[ip + 4] | ((uint32_t)j->code[ip + 5] << 8) |
                    ((uint32_t)j->code[ip + 6] << 16) |
                    ((uint32_t)j->code[ip + 7] << 24);
            locals = j->code[ip + 8] | ((uint32_t)j->code[ip + 9] << 8) |
                     ((uint32_t)j->code[ip + 10] << 16) |
                     ((uint32_t)j->code[ip + 11] << 24);
            code_end = j->code[ip + 12] |
                       ((uint32_t)j->code[ip + 13] << 8) |
                       ((uint32_t)j->code[ip + 14] << 16) |
                       ((uint32_t)j->code[ip + 15] << 24);
            ip += 16;
            if (obj_new(j, ZJS_T_FUNCTION, &idx) < 0)
                goto oops;
            f = &j->objects[idx];
            f->code_off = code_off;
            f->code_end = code_end;
            f->arity = arity;
            f->locals = locals;
            PUSH(mk_obj(ZJS_T_FUNCTION, idx));
            break;
        }
        case ZJS_OP_HALT:
            *result = j->sp ? j->stack[j->sp - 1] : mk_undef();
            return 0;
        default:
            goto oops;
        }
    }
    *result = j->sp ? j->stack[j->sp - 1] : mk_undef();
    return 0;
oops:
    j->stats.errors++;
    j->last_error = -1;
    return -ZD_EBUSY;
}


/* =================== shared ops (VM + JIT slow paths) =================== */

struct zjs_val zjs_vm_binop(struct zjs *j, uint8_t op,
                            struct zjs_val a, struct zjs_val b) {
    if (op == ZJS_OP_ADD &&
        (a.type == ZJS_T_STRING || b.type == ZJS_T_STRING)) {
        char buf[64], out[4096]; /* honest: real strings are long */
        uint32_t n = 0, i;
        const char *sa = "";
        const char *sb = "";
        uint32_t la = 0, lb = 0;
        if (a.type == ZJS_T_STRING && a.u.str < j->str_count) {
            sa = j->str_arena + j->str_off[a.u.str];
            la = j->str_len[a.u.str];
        } else if (a.type == ZJS_T_NUMBER) {
            la = j_num_str(a.u.number, buf, sizeof(buf));
            sa = buf;
        } else if (a.type == ZJS_T_BOOL) {
            sa = a.u.boolean ? "true" : "false";
            la = a.u.boolean ? 4u : 5u;
        }
        if (b.type == ZJS_T_STRING && b.u.str < j->str_count) {
            sb = j->str_arena + j->str_off[b.u.str];
            lb = j->str_len[b.u.str];
        } else if (b.type == ZJS_T_NUMBER) {
            lb = j_num_str(b.u.number, buf, sizeof(buf));
            sb = buf;
        } else if (b.type == ZJS_T_BOOL) {
            sb = b.u.boolean ? "true" : "false";
            lb = b.u.boolean ? 4u : 5u;
        }
        if (la + lb + 1 > sizeof(out)) {
            /* honest failure: never truncate a long string silently */
            j->intern_oom = 1;
            return mk_undef();
        }
        for (i = 0; i < la && n + 1 < sizeof(out); ++i)
            out[n++] = sa[i];
        for (i = 0; i < lb && n + 1 < sizeof(out); ++i)
            out[n++] = sb[i];
        out[n] = 0;
        {
            int idx = zjs_intern(j, out, n);
            if (idx < 0) {
                j->intern_oom = 1;
                return mk_undef();
            }
            return mk_str((uint32_t)idx);
        }
    }
    if (op == ZJS_OP_EQ || op == ZJS_OP_NE) {
        int eq;
        if (a.type == ZJS_T_STRING && b.type == ZJS_T_STRING)
            eq = str_eq(j, a.u.str, b.u.str);
        else if ((a.type == ZJS_T_UNDEFINED || a.type == ZJS_T_NULL) &&
                 (b.type == ZJS_T_UNDEFINED || b.type == ZJS_T_NULL))
            eq = 1; /* JS loose equality: undefined == null is TRUE */
        else if (a.type != b.type)
            eq = 0;
        else
            switch (a.type) {
            case ZJS_T_NUMBER:
                eq = a.u.number == b.u.number;
                break;
            case ZJS_T_BOOL:
                eq = a.u.boolean == b.u.boolean;
                break;
            case ZJS_T_UNDEFINED:
            case ZJS_T_NULL:
                eq = 1;
                break;
            default:
                eq = a.u.obj == b.u.obj;
                break;
            }
        return mk_bool(op == ZJS_OP_NE ? !eq : eq);
    }
    if (op == ZJS_OP_LT || op == ZJS_OP_LE || op == ZJS_OP_GT ||
        op == ZJS_OP_GE) {
        if (a.type == ZJS_T_STRING && b.type == ZJS_T_STRING &&
            a.u.str < j->str_count && b.u.str < j->str_count) {
            uint32_t i = 0, la = j->str_len[a.u.str],
                     lb = j->str_len[b.u.str];
            const char *sa = j->str_arena + j->str_off[a.u.str];
            const char *sb = j->str_arena + j->str_off[b.u.str];
            int cmp = 0;
            while (i < la && i < lb && !cmp)
                cmp = (unsigned char)sa[i] - (unsigned char)sb[i], ++i;
            if (!cmp)
                cmp = la < lb ? -1 : (la > lb ? 1 : 0);
            return mk_bool(op == ZJS_OP_LT ? cmp < 0
                           : op == ZJS_OP_LE ? cmp <= 0
                           : op == ZJS_OP_GT ? cmp > 0
                                             : cmp >= 0);
        }
        {
            double x = zjs_number(j, a), y = zjs_number(j, b);
            return mk_bool(op == ZJS_OP_LT ? x < y
                           : op == ZJS_OP_LE ? x <= y
                           : op == ZJS_OP_GT ? x > y
                                             : x >= y);
        }
    }
    {
        double x = zjs_number(j, a), y = zjs_number(j, b), r = 0;
        switch (op) {
        case ZJS_OP_ADD:
            r = x + y;
            break;
        case ZJS_OP_SUB:
            r = x - y;
            break;
        case ZJS_OP_MUL:
            r = x * y;
            break;
        case ZJS_OP_DIV:
            r = y != 0 ? x / y : 0.0 / 0.0;
            break;
        default:
            r = y != 0 ? x - (double)(int64_t)(x / y) * y : 0.0 / 0.0;
            break;
        }
        return mk_num(r);
    }
}



/* ---- host-side value construction API -------------------------------- */

struct zjs_val zjs_new_object(struct zjs *j) {
    uint32_t idx;
    if (!j || obj_new(j, ZJS_T_OBJECT, &idx) < 0)
        return mk_undef();
    return mk_obj(ZJS_T_OBJECT, idx);
}

struct zjs_val zjs_new_array(struct zjs *j) {
    uint32_t idx;
    if (!j || obj_new(j, ZJS_T_ARRAY, &idx) < 0)
        return mk_undef();
    j->objects[idx].arr_off = j->arr_used;
    j->objects[idx].arr_len = 0;
    if (j->arr_used + 256 <= ZJS_ARR_ARENA)
        j->arr_used += 256;
    return mk_obj(ZJS_T_ARRAY, idx);
}

int zjs_obj_set(struct zjs *j, struct zjs_val obj, const char *name,
                struct zjs_val v) {
    struct zjs_obj *ob;
    struct zjs_val *slot;
    int idx;
    uint32_t nl = 0;
    if (!j || !name ||
        (obj.type != ZJS_T_OBJECT && obj.type != ZJS_T_FUNCTION) ||
        obj.u.obj >= ZJS_OBJECTS)
        return -1;
    while (name[nl])
        ++nl;
    ob = obj_get(j, obj.u.obj);
    if (!ob)
        return -1;
    idx = zjs_intern(j, name, nl);
    if (idx < 0)
        return -1;
    slot = obj_slot(j, ob, (uint32_t)idx, 1);
    if (!slot)
        return -1;
    *slot = v;
    return 0;
}

int zjs_arr_push(struct zjs *j, struct zjs_val arr, struct zjs_val v) {
    struct zjs_obj *ar;
    if (!j || arr.type != ZJS_T_ARRAY || arr.u.obj >= ZJS_OBJECTS)
        return -1;
    ar = &j->objects[arr.u.obj];
    if (!ar->used || ar->arr_len >= 1024 ||
        ar->arr_off + ar->arr_len >= ZJS_ARR_ARENA)
        return -1;
    j->arr_arena[ar->arr_off + ar->arr_len++] = v;
    return 0;
}

struct zjs_val zjs_str_val(struct zjs *j, const char *s) {
    int idx;
    uint32_t n = 0;
    if (!j || !s)
        return mk_undef();
    while (s[n])
        ++n;
    idx = zjs_intern(j, s, n);
    return idx < 0 ? mk_undef() : mk_str((uint32_t)idx);
}


static const char *bm_str(struct zjs *j, struct zjs_val v, uint32_t *len);
static uint32_t j_num_str(double d, char *out, uint32_t cap);

uint32_t zjs_arr_len(struct zjs *j, struct zjs_val arr) {
    if (!j || arr.type != ZJS_T_ARRAY || arr.u.obj >= ZJS_OBJECTS)
        return 0;
    if (!j->objects[arr.u.obj].used)
        return 0;
    return j->objects[arr.u.obj].arr_len;
}

struct zjs_val zjs_arr_get(struct zjs *j, struct zjs_val arr, uint32_t i) {
    if (!j || arr.type != ZJS_T_ARRAY || arr.u.obj >= ZJS_OBJECTS ||
        !j->objects[arr.u.obj].used || i >= j->objects[arr.u.obj].arr_len)
        return mk_undef();
    return j->arr_arena[j->objects[arr.u.obj].arr_off + i];
}

uint32_t zjs_obj_nprops(struct zjs *j, struct zjs_val obj) {
    if (!j || (obj.type != ZJS_T_OBJECT && obj.type != ZJS_T_FUNCTION) ||
        obj.u.obj >= ZJS_OBJECTS || !j->objects[obj.u.obj].used)
        return 0;
    return j->objects[obj.u.obj].prop_count;
}

int zjs_obj_prop_at(struct zjs *j, struct zjs_val obj, uint32_t i,
                    char *name_out, uint32_t cap, struct zjs_val *val_out) {
    struct zjs_obj *ob;
    uint32_t nl, q;
    if (!j || (obj.type != ZJS_T_OBJECT && obj.type != ZJS_T_FUNCTION) ||
        obj.u.obj >= ZJS_OBJECTS || !j->objects[obj.u.obj].used)
        return -1;
    ob = &j->objects[obj.u.obj];
    if (i >= ob->prop_count)
        return -1;
    nl = j->str_len[ob->props[i].name];
    if (name_out && cap) {
        if (nl >= cap)
            nl = cap - 1;
        for (q = 0; q < nl; ++q)
            name_out[q] = j->str_arena[j->str_off[ob->props[i].name] + q];
        name_out[nl] = 0;
    }
    if (val_out)
        *val_out = ob->props[i].value;
    return 0;
}

int zjs_val_as_str(struct zjs *j, struct zjs_val v, char *out, uint32_t cap) {
    uint32_t n = 0;
    if (!j || !out || !cap)
        return -1;
    out[0] = 0;
    switch (v.type) {
    case ZJS_T_STRING: {
        uint32_t len, q;
        const char *p = bm_str(j, v, &len);
        if (!p)
            return -1;
        if (len >= cap)
            len = cap - 1;
        for (q = 0; q < len; ++q)
            out[q] = p[q];
        out[len] = 0;
        return (int)len;
    }
    case ZJS_T_NUMBER: {
        n = j_num_str(v.u.number, out, cap);
        return (int)n;
    }
    case ZJS_T_BOOL: {
        const char *t = v.u.boolean ? "true" : "false";
        uint32_t q;
        for (q = 0; t[q] && q + 1 < cap; ++q)
            out[q] = t[q];
        out[q] = 0;
        return (int)q;
    }
    case ZJS_T_NULL: {
        if (cap > 4) {
            out[0] = 'n'; out[1] = 'u'; out[2] = 'l'; out[3] = 'l'; out[4] = 0;
            return 4;
        }
        return -1;
    }
    default:
        return -1;
    }
}

/* ---- builtin methods (string/array/object) ---------------------------- */

static struct zjs_val mk_bmethod(uint32_t meth) {
    struct zjs_val v = mk_undef();
    v.type = ZJS_T_BMETHOD;
    v.u.obj = meth;
    return v;
}

/* receiver text view: returns pointer into str_arena or NULL */
static const char *bm_str(struct zjs *j, struct zjs_val v, uint32_t *len) {
    if (v.type != ZJS_T_STRING || v.u.str >= j->str_count)
        return NULL;
    *len = j->str_len[v.u.str];
    return j->str_arena + j->str_off[v.u.str];
}

static struct zjs_val bm_intern(struct zjs *j, const char *p, uint32_t n) {
    int idx;
    if (n > 60000)
        n = 60000;
    idx = zjs_intern(j, p, n);
    return idx < 0 ? mk_undef() : mk_str((uint32_t)idx);
}

static int val_eq(struct zjs *j, struct zjs_val a, struct zjs_val b) {
    /* JS: undefined == null (and only that cross-type equality) */
    if ((a.type == ZJS_T_NULL && b.type == ZJS_T_UNDEFINED) ||
        (a.type == ZJS_T_UNDEFINED && b.type == ZJS_T_NULL))
        return 1;
    if (a.type != b.type)
        return 0;
    switch (a.type) {
    case ZJS_T_NUMBER:
        return a.u.number == b.u.number;
    case ZJS_T_BOOL:
        return a.u.boolean == b.u.boolean;
    case ZJS_T_STRING: {
        uint32_t la, lb;
        const char *pa = bm_str(j, a, &la);
        const char *pb = bm_str(j, b, &lb);
        return pa && pb && la == lb && !zd_memcmp(pa, pb, la);
    }
    case ZJS_T_NULL:
    case ZJS_T_UNDEFINED:
        return 1;
    case ZJS_T_OBJECT:
    case ZJS_T_FUNCTION:
    case ZJS_T_ARRAY:
        return a.u.obj == b.u.obj;
    default:
        return 0;
    }
}

/* find `needle` in `hay` starting at `from`; returns idx or -1 */
static int str_find(const char *hay, uint32_t hn, const char *needle,
                    uint32_t nn, uint32_t from) {
    uint32_t i;
    if (nn == 0)
        return from <= hn ? (int)from : -1;
    if (nn > hn)
        return -1;
    for (i = from; i + nn <= hn; ++i)
        if (!zd_memcmp(hay + i, needle, nn))
            return (int)i;
    return -1;
}

struct zjs_val zjs_builtin_method(struct zjs *j, uint32_t meth,
                                 struct zjs_val this_val,
                                 const struct zjs_val *args, uint32_t argc) {
    char buf[512];
    uint32_t n = 0, i;
    const char *p;
    uint32_t plen;

    switch (meth) {
    /* ---------------- string methods ---------------- */
    case ZJS_BM_STR_TOUPPER:
    case ZJS_BM_STR_TOLOWER: {
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        if (plen > sizeof(buf))
            plen = sizeof(buf);
        for (i = 0; i < plen; ++i) {
            char c = p[i];
            if (meth == ZJS_BM_STR_TOUPPER) {
                if (c >= 'a' && c <= 'z')
                    c = (char)(c - 32);
            } else {
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c + 32);
            }
            buf[i] = c;
        }
        return bm_intern(j, buf, plen);
    }
    case ZJS_BM_STR_CHARAT: {
        uint32_t k = (uint32_t)zjs_number(j, argc > 0 ? args[0] : mk_num(0));
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        if (k >= plen)
            return bm_intern(j, "", 0);
        return bm_intern(j, p + k, 1);
    }
    case ZJS_BM_STR_CHARCODEAT: {
        uint32_t k = (uint32_t)zjs_number(j, argc > 0 ? args[0] : mk_num(0));
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_num(-1);
        if (k >= plen)
            return mk_num(-1);
        return mk_num((double)(unsigned char)p[k]);
    }
    case ZJS_BM_STR_INDEXOF: {
        uint32_t nn, from = 0;
        const char *np;
        int r;
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_num(-1);
        np = bm_str(j, argc > 0 ? args[0] : mk_undef(), &nn);
        if (!np)
            return mk_num(-1);
        if (argc > 1) {
            double f = zjs_number(j, args[1]);
            if (f > 0)
                from = (uint32_t)f;
        }
        r = str_find(p, plen, np, nn, from);
        return mk_num((double)(r < 0 ? -1 : r));
    }
    case ZJS_BM_STR_SUBSTRING:
    case ZJS_BM_STR_SUBSTR:
    case ZJS_BM_STR_SLICE: {
        int64_t a, b;
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        a = argc > 0 ? (int64_t)zjs_number(j, args[0]) : 0;
        b = argc > 1 ? (int64_t)zjs_number(j, args[1]) : (int64_t)plen;
        if (meth == ZJS_BM_STR_SUBSTR) {
            int64_t len2 = b;
            if (a < 0) {
                a += (int64_t)plen;
                if (a < 0)
                    a = 0;
            }
            b = a + len2;
        } else if (meth == ZJS_BM_STR_SLICE) {
            if (a < 0)
                a += (int64_t)plen;
            if (b < 0)
                b += (int64_t)plen;
        } else { /* substring: clamp + swap */
            if (a < 0)
                a = 0;
            if (b < 0)
                b = 0;
            if (a > (int64_t)plen)
                a = (int64_t)plen;
            if (b > (int64_t)plen)
                b = (int64_t)plen;
            if (a > b) {
                int64_t t = a;
                a = b;
                b = t;
            }
        }
        if (a < 0)
            a = 0;
        if (b < 0)
            b = 0;
        if (a > (int64_t)plen)
            a = (int64_t)plen;
        if (b > (int64_t)plen)
            b = (int64_t)plen;
        if (b < a)
            b = a;
        return bm_intern(j, p + a, (uint32_t)(b - a));
    }
    case ZJS_BM_STR_SPLIT: {
        uint32_t sn = 1;
        const char *sp = " ";
        uint32_t aidx;
        struct zjs_val arr;
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        if (argc > 0 && args[0].type == ZJS_T_STRING)
            sp = bm_str(j, args[0], &sn);
        else
            sn = 0; /* no separator given: whole string */
        if (obj_new(j, ZJS_T_ARRAY, &aidx) < 0)
            return mk_undef();
        j->objects[aidx].arr_off = j->arr_used;
        j->objects[aidx].arr_len = 0;
        if (j->arr_used + 256 <= ZJS_ARR_ARENA)
            j->arr_used += 256;
        arr = mk_obj(ZJS_T_ARRAY, aidx);
        if (sn == 0) {
            j->arr_arena[j->objects[aidx].arr_off] = this_val;
            j->objects[aidx].arr_len = 1;
            return arr;
        }
        {
            uint32_t start = 0;
            for (;;) {
                uint32_t at;
                int r = sn ? str_find(p, plen, sp, sn, start) : -1;
                if (r < 0) {
                    if (j->objects[aidx].arr_len < 1024)
                        j->arr_arena[j->objects[aidx].arr_off +
                                     j->objects[aidx].arr_len++] =
                            bm_intern(j, p + start, plen - start);
                    break;
                }
                at = (uint32_t)r;
                if (j->objects[aidx].arr_len < 1024)
                    j->arr_arena[j->objects[aidx].arr_off +
                                 j->objects[aidx].arr_len++] =
                        bm_intern(j, p + start, at - start);
                start = at + sn;
                if (start > plen)
                    break;
            }
        }
        return arr;
    }
    case ZJS_BM_STR_REPLACE: {
        uint32_t an = 0, bn = 0;
        const char *ap, *bp;
        int r;
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        ap = bm_str(j, argc > 0 ? args[0] : mk_undef(), &an);
        bp = bm_str(j, argc > 1 ? args[1] : mk_str((uint32_t)zjs_intern(j, "", 0)), &bn);
        if (!ap || !bp)
            return this_val;
        r = str_find(p, plen, ap, an, 0);
        if (r < 0)
            return this_val;
        n = 0;
        for (i = 0; i < (uint32_t)r && n < sizeof(buf); ++i)
            buf[n++] = p[i];
        for (i = 0; i < bn && n < sizeof(buf); ++i)
            buf[n++] = bp[i];
        for (i = (uint32_t)r + an; i < plen && n < sizeof(buf); ++i)
            buf[n++] = p[i];
        return bm_intern(j, buf, n);
    }
    case ZJS_BM_STR_TRIM: {
        uint32_t a = 0, b;
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        b = plen;
        while (a < b && (p[a] == ' ' || p[a] == '\t' || p[a] == '\n' ||
                         p[a] == '\r'))
            ++a;
        while (b > a && (p[b - 1] == ' ' || p[b - 1] == '\t' ||
                         p[b - 1] == '\n' || p[b - 1] == '\r'))
            --b;
        return bm_intern(j, p + a, b - a);
    }
    case ZJS_BM_STR_CONCAT: {
        uint32_t k;
        if (!(p = bm_str(j, this_val, &plen)))
            return mk_undef();
        n = 0;
        for (i = 0; i < plen && n < sizeof(buf); ++i)
            buf[n++] = p[i];
        for (k = 0; k < argc; ++k) {
            uint32_t an;
            const char *ap = bm_str(j, args[k], &an);
            if (!ap) {
                an = (uint32_t)j_num_str(zjs_number(j, args[k]), buf + n,
                                         (uint32_t)(sizeof(buf) - n));
                n += an;
                continue;
            }
            for (i = 0; i < an && n < sizeof(buf); ++i)
                buf[n++] = ap[i];
        }
        return bm_intern(j, buf, n);
    }
    /* ---------------- array methods ---------------- */
    case ZJS_BM_ARR_PUSH: {
        struct zjs_obj *arr;
        uint32_t k;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used)
            return mk_undef();
        for (k = 0; k < argc; ++k) {
            if (arr->arr_len < 8192 && arr->arr_off + arr->arr_len < ZJS_ARR_ARENA)
                j->arr_arena[arr->arr_off + arr->arr_len++] = args[k];
        }
        return mk_num((double)arr->arr_len);
    }
    case ZJS_BM_ARR_POP: {
        struct zjs_obj *arr;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used || arr->arr_len == 0)
            return mk_undef();
        return j->arr_arena[arr->arr_off + --arr->arr_len];
    }
    case ZJS_BM_ARR_SHIFT: {
        struct zjs_obj *arr;
        struct zjs_val first;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used || arr->arr_len == 0)
            return mk_undef();
        first = j->arr_arena[arr->arr_off];
        for (i = 1; i < arr->arr_len; ++i)
            j->arr_arena[arr->arr_off + i - 1] =
                j->arr_arena[arr->arr_off + i];
        arr->arr_len--;
        return first;
    }
    case ZJS_BM_ARR_JOIN: {
        struct zjs_obj *arr;
        uint32_t sn = 1;
        const char *sp = ",";
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used)
            return mk_undef();
        if (argc > 0 && args[0].type == ZJS_T_STRING)
            sp = bm_str(j, args[0], &sn);
        n = 0;
        for (i = 0; i < arr->arr_len; ++i) {
            struct zjs_val e = j->arr_arena[arr->arr_off + i];
            uint32_t an;
            const char *ap = bm_str(j, e, &an);
            if (i > 0)
                for (uint32_t q = 0; q < sn && n < sizeof(buf); ++q)
                    buf[n++] = sp[q];
            if (ap) {
                for (uint32_t q = 0; q < an && n < sizeof(buf); ++q)
                    buf[n++] = ap[q];
            } else if (e.type == ZJS_T_NUMBER) {
                n += j_num_str(e.u.number, buf + n, (uint32_t)(sizeof(buf) - n));
            } else if (e.type == ZJS_T_BOOL) {
                const char *t = e.u.boolean ? "true" : "false";
                for (uint32_t q = 0; t[q] && n < sizeof(buf); ++q)
                    buf[n++] = t[q];
            }
        }
        return bm_intern(j, buf, n);
    }
    case ZJS_BM_ARR_SORT: {
        /* JS default sort: lexicographic by string conversion of each
         * element (numbers are stringified, exactly like real JS).
         * Stable insertion sort.  sort(comparator) is honestly not yet
         * supported - the default sort is used instead. */
        struct zjs_obj *arr;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used)
            return mk_undef();
        {
            uint32_t alen = arr->arr_len, ii;
            for (ii = 1; ii < alen; ++ii) {
                struct zjs_val key = j->arr_arena[arr->arr_off + ii];
                char kbuf[64];
                uint32_t kn = 0;
                const char *kp;
                int32_t q;
                kp = bm_str(j, key, &kn);
                if (!kp) {
                    if (key.type == ZJS_T_NUMBER)
                        kn = j_num_str(key.u.number, kbuf, sizeof(kbuf));
                    else if (key.type == ZJS_T_BOOL) {
                        const char *t = key.u.boolean ? "true" : "false";
                        while (t[kn]) { kbuf[kn] = t[kn]; kn++; }
                    } else if (key.type == ZJS_T_NULL) {
                        const char *t = "null";
                        while (t[kn]) { kbuf[kn] = t[kn]; kn++; }
                    } else {
                        const char *t = "undefined";
                        while (t[kn]) { kbuf[kn] = t[kn]; kn++; }
                    }
                    kp = kbuf;
                }
                q = (int32_t)ii - 1;
                while (q >= 0) {
                    struct zjs_val ev = j->arr_arena[arr->arr_off + (uint32_t)q];
                    char ebuf[64];
                    uint32_t en = 0;
                    const char *ep;
                    int less = 0;
                    ep = bm_str(j, ev, &en);
                    if (!ep) {
                        if (ev.type == ZJS_T_NUMBER)
                            en = j_num_str(ev.u.number, ebuf, sizeof(ebuf));
                        else if (ev.type == ZJS_T_BOOL) {
                            const char *t = ev.u.boolean ? "true" : "false";
                            while (t[en]) { ebuf[en] = t[en]; en++; }
                        } else if (ev.type == ZJS_T_NULL) {
                            const char *t = "null";
                            while (t[en]) { ebuf[en] = t[en]; en++; }
                        } else {
                            const char *t = "undefined";
                            while (t[en]) { ebuf[en] = t[en]; en++; }
                        }
                        ep = ebuf;
                    }
                    {
                        uint32_t m = kn < en ? kn : en, c2;
                        for (c2 = 0; c2 < m; ++c2) {
                            unsigned char a = (unsigned char)ep[c2],
                                          b = (unsigned char)kp[c2];
                            if (a != b) { less = a > b; break; }
                        }
                        if (c2 == m && en > kn)
                            less = 1;
                    }
                    if (!less)
                        break;
                    j->arr_arena[arr->arr_off + (uint32_t)q + 1] =
                        j->arr_arena[arr->arr_off + (uint32_t)q];
                    q--;
                }
                j->arr_arena[arr->arr_off + (uint32_t)(q + 1)] = key;
            }
        }
        return this_val;
    }
    case ZJS_BM_ARR_INDEXOF: {
        struct zjs_obj *arr;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_num(-1);
        arr = &j->objects[this_val.u.obj];
        if (!arr->used)
            return mk_num(-1);
        for (i = 0; i < arr->arr_len; ++i)
            if (val_eq(j, j->arr_arena[arr->arr_off + i],
                       argc > 0 ? args[0] : mk_undef()))
                return mk_num((double)i);
        return mk_num(-1);
    }
    case ZJS_BM_ARR_SLICE: {
        struct zjs_obj *arr, *na;
        uint32_t aidx;
        int64_t a, b;
        struct zjs_val nv;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used)
            return mk_undef();
        a = argc > 0 ? (int64_t)zjs_number(j, args[0]) : 0;
        b = argc > 1 ? (int64_t)zjs_number(j, args[1]) : (int64_t)arr->arr_len;
        if (a < 0)
            a += (int64_t)arr->arr_len;
        if (b < 0)
            b += (int64_t)arr->arr_len;
        if (a < 0)
            a = 0;
        if (b > (int64_t)arr->arr_len)
            b = (int64_t)arr->arr_len;
        if (obj_new(j, ZJS_T_ARRAY, &aidx) < 0)
            return mk_undef();
        na = &j->objects[aidx];
        na->arr_off = j->arr_used;
        na->arr_len = 0;
        if (j->arr_used + 256 <= ZJS_ARR_ARENA)
            j->arr_used += 256;
        nv = mk_obj(ZJS_T_ARRAY, aidx);
        for (i = (uint32_t)a; i < (uint32_t)b && na->arr_len < 1024; ++i)
            j->arr_arena[na->arr_off + na->arr_len++] =
                j->arr_arena[arr->arr_off + i];
        return nv;
    }
    case ZJS_BM_ARR_CONCAT: {
        struct zjs_obj *arr, *na;
        uint32_t aidx, k;
        struct zjs_val nv;
        if (this_val.type != ZJS_T_ARRAY || this_val.u.obj >= ZJS_OBJECTS)
            return mk_undef();
        arr = &j->objects[this_val.u.obj];
        if (!arr->used)
            return mk_undef();
        if (obj_new(j, ZJS_T_ARRAY, &aidx) < 0)
            return mk_undef();
        na = &j->objects[aidx];
        na->arr_off = j->arr_used;
        na->arr_len = 0;
        if (j->arr_used + 256 <= ZJS_ARR_ARENA)
            j->arr_used += 256;
        nv = mk_obj(ZJS_T_ARRAY, aidx);
        for (i = 0; i < arr->arr_len && na->arr_len < 1024; ++i)
            j->arr_arena[na->arr_off + na->arr_len++] =
                j->arr_arena[arr->arr_off + i];
        for (k = 0; k < argc; ++k) {
            if (args[k].type == ZJS_T_ARRAY && args[k].u.obj < ZJS_OBJECTS &&
                j->objects[args[k].u.obj].used) {
                struct zjs_obj *b = &j->objects[args[k].u.obj];
                for (i = 0; i < b->arr_len && na->arr_len < 1024; ++i)
                    j->arr_arena[na->arr_off + na->arr_len++] =
                        j->arr_arena[b->arr_off + i];
            } else if (na->arr_len < 1024) {
                j->arr_arena[na->arr_off + na->arr_len++] = args[k];
            }
        }
        return nv;
    }
    /* ---------------- object methods ---------------- */
    case ZJS_BM_OBJ_HASOWN: {
        uint32_t name;
        struct zjs_obj *ob;
        if ((this_val.type != ZJS_T_OBJECT && this_val.type != ZJS_T_FUNCTION) ||
            this_val.u.obj >= ZJS_OBJECTS)
            return mk_bool(0);
        ob = obj_get(j, this_val.u.obj);
        if (!ob)
            return mk_bool(0);
        if (argc > 0 && args[0].type == ZJS_T_STRING) {
            name = args[0].u.str;
        } else {
            char nb[32];
            int ix;
            uint32_t nn;
            if (argc == 0)
                return mk_bool(0);
            nn = (uint32_t)j_num_str(zjs_number(j, args[0]), nb, sizeof(nb));
            ix = zjs_intern(j, nb, nn);
            if (ix < 0)
                return mk_bool(0);
            name = (uint32_t)ix;
        }
        return mk_bool(obj_slot(j, ob, name, 0) != 0);
    }
    default:
        return mk_undef();
    }
}

/* name -> builtin method id for a receiver type (0 = none) */
static uint32_t bm_lookup(struct zjs *j, uint8_t rtype, uint32_t name) {
    static const struct {
        const char *n;
        uint8_t recv; /* ZJS_T_STRING / ZJS_T_ARRAY / ZJS_T_OBJECT */
        uint8_t bm;
    } tab[] = {
        {"toUpperCase", ZJS_T_STRING, ZJS_BM_STR_TOUPPER},
        {"toLowerCase", ZJS_T_STRING, ZJS_BM_STR_TOLOWER},
        {"charAt", ZJS_T_STRING, ZJS_BM_STR_CHARAT},
        {"charCodeAt", ZJS_T_STRING, ZJS_BM_STR_CHARCODEAT},
        {"indexOf", ZJS_T_STRING, ZJS_BM_STR_INDEXOF},
        {"substring", ZJS_T_STRING, ZJS_BM_STR_SUBSTRING},
        {"substr", ZJS_T_STRING, ZJS_BM_STR_SUBSTR},
        {"slice", ZJS_T_STRING, ZJS_BM_STR_SLICE},
        {"split", ZJS_T_STRING, ZJS_BM_STR_SPLIT},
        {"replace", ZJS_T_STRING, ZJS_BM_STR_REPLACE},
        {"trim", ZJS_T_STRING, ZJS_BM_STR_TRIM},
        {"concat", ZJS_T_STRING, ZJS_BM_STR_CONCAT},
        {"push", ZJS_T_ARRAY, ZJS_BM_ARR_PUSH},
        {"pop", ZJS_T_ARRAY, ZJS_BM_ARR_POP},
        {"join", ZJS_T_ARRAY, ZJS_BM_ARR_JOIN},
        {"indexOf", ZJS_T_ARRAY, ZJS_BM_ARR_INDEXOF},
        {"slice", ZJS_T_ARRAY, ZJS_BM_ARR_SLICE},
        {"shift", ZJS_T_ARRAY, ZJS_BM_ARR_SHIFT},
        {"concat", ZJS_T_ARRAY, ZJS_BM_ARR_CONCAT},
        {"sort", ZJS_T_ARRAY, ZJS_BM_ARR_SORT},
        {"hasOwnProperty", ZJS_T_OBJECT, ZJS_BM_OBJ_HASOWN},
    };
    uint32_t i;
    if (name >= j->str_count)
        return 0;
    for (i = 0; i < sizeof(tab) / sizeof(tab[0]); ++i) {
        uint32_t ln = 0;
        while (tab[i].n[ln])
            ++ln;
        if (tab[i].recv == rtype && j->str_len[name] == ln &&
            !zd_memcmp(j->str_arena + j->str_off[name], tab[i].n, ln))
            return tab[i].bm;
    }
    return 0;
}

int zjs_vm_call(struct zjs *j, uint32_t argc, int is_new,
                struct zjs_val *result) {
    uint32_t callee_idx, depth, slots, k;
    struct zjs_val callee, res = mk_undef();
    struct zjs_obj *f;

    if (!j || j->sp < argc + (is_new ? 1 : 2))
        return -ZD_EINVAL;
    callee_idx = j->sp - argc - (is_new ? 1 : 2);
    if (is_new) {
        /* [callee, args...] -> [this=inst, callee, args...] */
        struct zjs_val tmp[64];
        struct zjs_obj *ctor;
        uint32_t inst;
        if (argc > 64)
            return -ZD_EINVAL;
        callee = j->stack[callee_idx];
        if (callee.type != ZJS_T_FUNCTION)
            return -ZD_EINVAL;
        ctor = obj_get(j, callee.u.obj);
        if (!ctor || obj_new(j, ZJS_T_OBJECT, &inst) < 0)
            return -ZD_EBUSY;
        {
            struct zjs_val *proto =
                obj_slot(j, ctor, (uint32_t)zjs_intern(j, "prototype", 9), 0);
            if (proto && proto->type == ZJS_T_OBJECT)
                j->objects[inst].proto = proto->u.obj;
        }
        for (k = 0; k < argc; ++k)
            tmp[k] = j->stack[callee_idx + 1 + k];
        j->stack[callee_idx] = mk_obj(ZJS_T_OBJECT, inst);
        j->stack[callee_idx + 1] = callee;
        for (k = 0; k < argc; ++k)
            j->stack[callee_idx + 2 + k] = tmp[k];
        j->sp = callee_idx + 2 + argc;
    }
    callee = j->stack[callee_idx + 1];
    if (callee.type == ZJS_T_NATIVE) {
        if (callee.u.obj < ZJS_NATIVES && j->natives[callee.u.obj].used)
            res = j->natives[callee.u.obj].fn(j, &j->stack[callee_idx + 2],
                                              argc);
        j->sp = callee_idx;
        if (j->sp < ZJS_STACK)
            j->stack[j->sp++] = res;
        *result = res;
        if (j->intern_oom) { /* honest failure: string pool exhausted */
            j->intern_oom = 0;
            j->stats.errors++;
            j->last_error = -ZD_ENOSPC;
            return -ZD_ENOSPC;
        }
        return 0;
    }
    if (callee.type == ZJS_T_BMETHOD) {
        struct zjs_val this_val =
            callee_idx < j->sp ? j->stack[callee_idx] : mk_undef();
        res = zjs_builtin_method(j, callee.u.obj, this_val,
                                 &j->stack[callee_idx + 2], argc);
        j->sp = callee_idx;
        if (j->sp < ZJS_STACK)
            j->stack[j->sp++] = res;
        *result = res;
        if (j->intern_oom) { /* honest failure: string pool exhausted */
            j->intern_oom = 0;
            j->stats.errors++;
            j->last_error = -ZD_ENOSPC;
            return -ZD_ENOSPC;
        }
        return 0;
    }
    if (callee.type != ZJS_T_FUNCTION)
        return -ZD_EINVAL;
    f = obj_get(j, callee.u.obj);
    if (!f)
        return -ZD_EINVAL;
    f->call_count++;
    j->stats.calls++;
    /* type feedback: stamp observed argument types */
    if (argc <= ZJS_FB_ARGS) {
        for (k = 0; k < argc; ++k) {
            uint8_t t = (uint8_t)j->stack[callee_idx + 2 + k].type + 1u;
            if (!f->fb_sig[k])
                f->fb_sig[k] = t;
            else if (f->fb_sig[k] != t) {
                f->fb_sig[k] = 0; /* polymorphic slot */
                if (f->fb_mono) {
                    f->fb_mono = 0;
                    j->stats.fb_poly++;
                }
            }
        }
    } else if (f->fb_mono) {
        f->fb_mono = 0;
        j->stats.fb_poly++;
    }
    /* tier promotion: baseline once warm, specialized once hot + mono */
    if (j->jit_code && !j->jit_force_interp &&
        f->call_count >= ZJS_JIT_THRESHOLD) {
        if (f->jit_off < 0) {
            int32_t no;
            if (zjs_jit_compile(j, f->code_off, f->code_end, &no) == 0) {
                f->jit_off = no;
                f->tier = 1;
            }
        } else if (f->tier == 1 && f->fb_mono && f->arity <= ZJS_FB_ARGS &&
                   f->call_count >= ZJS_JIT_HOT_THRESHOLD) {
            int32_t no2;
            if (zjs_jit_compile_hot(j, f, &no2) == 0) {
                f->jit_off = no2;
                f->tier = 2;
                j->stats.jit_hot_compiles++;
            }
        }
    }
    depth = j->frame_count;
    if (depth >= ZJS_FRAMES)
        return -ZD_EBUSY;
    j->frames[depth].ip = f->code_off;
    j->frames[depth].base = callee_idx;
    j->frames[depth].is_new = (uint8_t)(is_new != 0);
    j->frame_count = depth + 1;
    slots = f->locals > f->arity ? f->locals : f->arity;
    for (k = argc; k < slots; ++k) {
        if (j->sp >= ZJS_STACK) {
            j->frame_count = depth;
            return -ZD_EBUSY;
        }
        j->stack[j->sp++] = mk_undef();
    }
    if (f->jit_off >= 0 && !j->jit_force_interp && j->jit_code &&
        zjs_jit_valid_entry(j, f->jit_off)) {
        zjs_jit_fn fn = (zjs_jit_fn)(void *)(j->jit_code + (uint32_t)f->jit_off);
        int rv;
        j->stats.jit_entries++;
        j->jit_deopt = 0;
        fn(j, &res);
        if (j->jit_deopt) {
            /* guard mismatch before any work: run the frame interpreted */
            j->jit_deopt = 0;
            j->stats.jit_deopts++;
            rv = vm_run(j, &res, depth);
            if (rv < 0) {
                j->frame_count = depth;
                j->sp = callee_idx;
                return rv;
            }
        }
    } else {
        int rv;
        if (f->jit_off >= 0 && j->jit_code && !j->jit_force_interp &&
            !zjs_jit_valid_entry(j, f->jit_off))
            j->stats.jit_cfi_rejects++;
        rv = vm_run(j, &res, depth);
        if (rv < 0) {
            j->frame_count = depth;
            j->sp = callee_idx;
            return rv;
        }
    }
    if (is_new && res.type != ZJS_T_OBJECT && res.type != ZJS_T_FUNCTION &&
        callee_idx < j->sp + 1)
        res = j->stack[callee_idx]; /* ctor return ignored: use instance */
    j->frame_count = depth;
    j->sp = callee_idx;
    if (j->sp < ZJS_STACK)
        j->stack[j->sp++] = res;
    *result = res;
    return 0;
}

/* ---- JIT slow-path helpers (exact VM opcode semantics) ---- */

static void jh_sync(struct zjs *j, struct zjs_val *top) {
    j->sp = (uint32_t)(top - j->stack);
}

void zjs_jh_binop(struct zjs *j, struct zjs_val *top, uint8_t op) {
    struct zjs_val a, b, r;
    jh_sync(j, top);
    if (j->sp < 2)
        return;
    b = j->stack[--j->sp];
    a = j->stack[--j->sp];
    r = zjs_vm_binop(j, op, a, b);
    j->stack[j->sp++] = r;
    j->stats.jit_slowcalls++;
}

void zjs_jh_neg(struct zjs *j, struct zjs_val *top) {
    struct zjs_val a;
    jh_sync(j, top);
    if (!j->sp)
        return;
    a = j->stack[j->sp - 1];
    j->stack[j->sp - 1] = mk_num(-zjs_number(j, a));
    j->stats.jit_slowcalls++;
}

void zjs_jh_not(struct zjs *j, struct zjs_val *top) {
    struct zjs_val a;
    int t;
    jh_sync(j, top);
    if (!j->sp)
        return;
    a = j->stack[j->sp - 1];
    t = a.type == ZJS_T_STRING
            ? (a.u.str < j->str_count ? j->str_len[a.u.str] != 0 : 0)
            : zjs_truthy(a);
    j->stack[j->sp - 1] = mk_bool(!t);
    j->stats.jit_slowcalls++;
}

int zjs_jh_truthy(struct zjs *j, struct zjs_val *slot) {
    int t = slot->type == ZJS_T_STRING
                ? (slot->u.str < j->str_count ? j->str_len[slot->u.str] != 0
                                              : 0)
                : zjs_truthy(*slot);
    j->stats.jit_slowcalls++;
    return t;
}

void zjs_jh_get_global(struct zjs *j, struct zjs_val *top, uint32_t name) {
    struct zjs_global *g;
    jh_sync(j, top);
    g = glob_find(j, name, 0);
    j->stack[j->sp++] = g ? g->value : mk_undef();
}

void zjs_jh_set_global(struct zjs *j, struct zjs_val *top, uint32_t name) {
    struct zjs_global *g;
    jh_sync(j, top);
    if (!j->sp)
        return;
    g = glob_find(j, name, 1);
    if (g)
        g->value = j->stack[j->sp - 1];
}

static void zjs_ic_fill(struct zjs *j, uint32_t slot, struct zjs_obj *ob,
                        uint32_t name) {
    uint32_t i;
    struct zjs_ic *ic = &j->ic[slot];
    struct zjs_shape *sh = (ob->shape < j->shape_count) ? &j->shapes[ob->shape]
                                                        : NULL;
    for (i = 0; i < ob->prop_count && i < ZJS_PROPS; ++i) {
        if (ob->props[i].name == name) {
            /* Cache only when the shape fully describes the entry: the fast
             * path treats (shape, idx) -> name as an invariant. Properties
             * added after the shape table filled up stay uncached (slow but
             * correct); the monomorphic miss path keeps working. */
            if (sh && i < sh->count && sh->names[i] == name) {
                ic->shape = (uint16_t)ob->shape;
                ic->idx = (uint8_t)i;
                ic->name = name;
                return;
            }
            ic->shape = 0xffffu;
            return;
        }
    }
    ic->shape = 0xffffu;
}

/* -- IC slow paths: exact ZJS_OP_GET_PROP / SET_PROP semantics plus cache
 * fills. The opcode reads own properties only (plus the length special
 * case), so the cache invariant "own prop at props[idx]" matches. */
void zjs_jh_get_prop_ic(struct zjs *j, struct zjs_val *top, uint32_t name,
                        uint32_t slot) {
    struct zjs_val o;
    struct zjs_val *s = NULL;
    int len_idx;
    jh_sync(j, top);
    if (!j->sp)
        return;
    j->stats.ic_misses++;
    slot %= ZJS_IC;
    o = j->stack[--j->sp];
    len_idx = zjs_intern(j, "length", 6);
    if (len_idx >= 0 && str_eq(j, name, (uint32_t)len_idx)) {
        if (o.type == ZJS_T_ARRAY && o.u.obj < ZJS_OBJECTS) {
            j->stack[j->sp++] =
                mk_num((double)j->objects[o.u.obj].arr_len);
            return;
        }
        if (o.type == ZJS_T_STRING && o.u.str < j->str_count) {
            j->stack[j->sp++] = mk_num((double)j->str_len[o.u.str]);
            return;
        }
    }
    if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
        struct zjs_obj *ob = obj_get(j, o.u.obj);
        if (ob) {
            s = obj_slot(j, ob, name, 0);
            if (s)
                zjs_ic_fill(j, slot, ob, name);
        }
    }
    j->stack[j->sp++] = s ? *s : mk_undef();
}

void zjs_jh_set_prop_ic(struct zjs *j, struct zjs_val *top, uint32_t name,
                        uint32_t slot) {
    struct zjs_val v, o;
    jh_sync(j, top);
    if (j->sp < 2)
        return;
    j->stats.ic_misses++;
    slot %= ZJS_IC;
    v = j->stack[--j->sp];
    o = j->stack[--j->sp];
    if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
        struct zjs_obj *ob = obj_get(j, o.u.obj);
        struct zjs_val *sl = ob ? obj_slot(j, ob, name, 1) : 0;
        if (sl) {
            *sl = v;
            zjs_ic_fill(j, slot, ob, name);
        }
    }
    j->stack[j->sp++] = v;
}

void zjs_jh_get_prop(struct zjs *j, struct zjs_val *top, uint32_t name) {
    struct zjs_val o;
    struct zjs_val *slot = 0;
    jh_sync(j, top);
    if (!j->sp)
        return;
    o = j->stack[--j->sp];
    if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
        struct zjs_obj *ob = obj_get(j, o.u.obj);
        if (ob)
            slot = obj_slot(j, ob, name, 0);
    }
    j->stack[j->sp++] = slot ? *slot : mk_undef();
}

void zjs_jh_set_prop(struct zjs *j, struct zjs_val *top, uint32_t name) {
    struct zjs_val v, o;
    jh_sync(j, top);
    if (j->sp < 2)
        return;
    v = j->stack[--j->sp];
    o = j->stack[--j->sp];
    if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
        struct zjs_obj *ob = obj_get(j, o.u.obj);
        struct zjs_val *slot = ob ? obj_slot(j, ob, name, 1) : 0;
        if (slot)
            *slot = v;
    }
    j->stack[j->sp++] = v;
}

void zjs_jh_get_elem(struct zjs *j, struct zjs_val *top) {
    struct zjs_val k, o, out = mk_undef();
    jh_sync(j, top);
    if (j->sp < 2)
        return;
    k = j->stack[--j->sp];
    o = j->stack[--j->sp];
    if (o.type == ZJS_T_ARRAY && o.u.obj < ZJS_OBJECTS) {
        struct zjs_obj *arr = &j->objects[o.u.obj];
        uint32_t idx = (uint32_t)zjs_number(j, k);
        if (arr->used && idx < arr->arr_len)
            out = j->arr_arena[arr->arr_off + idx];
    } else if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
        struct zjs_obj *ob = obj_get(j, o.u.obj);
        uint32_t n;
        if (k.type == ZJS_T_STRING) {
            n = k.u.str;
        } else {
            char buf[32];
            int ix = zjs_intern(
                j, buf, j_num_str(zjs_number(j, k), buf, sizeof(buf)));
            n = ix < 0 ? 0xffffffffu : (uint32_t)ix;
        }
        if (ob && n != 0xffffffffu) {
            struct zjs_val *slot = obj_slot(j, ob, n, 0);
            if (slot)
                out = *slot;
        }
    } else if (o.type == ZJS_T_STRING && o.u.str < j->str_count) {
        uint32_t idx = (uint32_t)zjs_number(j, k);
        if (idx < j->str_len[o.u.str]) {
            int ix = zjs_intern(
                j, j->str_arena + j->str_off[o.u.str] + idx, 1);
            if (ix >= 0)
                out = mk_str((uint32_t)ix);
        }
    }
    j->stack[j->sp++] = out;
}

void zjs_jh_set_elem(struct zjs *j, struct zjs_val *top) {
    struct zjs_val v, k, o;
    jh_sync(j, top);
    if (j->sp < 3)
        return;
    v = j->stack[--j->sp];
    k = j->stack[--j->sp];
    o = j->stack[--j->sp];
    if (o.type == ZJS_T_ARRAY && o.u.obj < ZJS_OBJECTS) {
        struct zjs_obj *arr = &j->objects[o.u.obj];
        uint32_t idx = (uint32_t)zjs_number(j, k);
        if (arr->used && idx < ZJS_ARR_ARENA) {
            if (arr->arr_len < idx + 1) {
                uint32_t k2;
                for (k2 = arr->arr_len; k2 <= idx; ++k2)
                    j->arr_arena[arr->arr_off + k2] = mk_undef();
                arr->arr_len = idx + 1;
            }
            j->arr_arena[arr->arr_off + idx] = v;
        }
    } else if (o.type == ZJS_T_OBJECT || o.type == ZJS_T_FUNCTION) {
        struct zjs_obj *ob = obj_get(j, o.u.obj);
        uint32_t n;
        if (k.type == ZJS_T_STRING) {
            n = k.u.str;
        } else {
            char buf[32];
            int ix = zjs_intern(
                j, buf, j_num_str(zjs_number(j, k), buf, sizeof(buf)));
            n = ix < 0 ? 0xffffffffu : (uint32_t)ix;
        }
        if (ob && n != 0xffffffffu) {
            struct zjs_val *slot = obj_slot(j, ob, n, 1);
            if (slot)
                *slot = v;
        }
    }
    j->stack[j->sp++] = v;
}

void zjs_jh_new_object(struct zjs *j, struct zjs_val *top) {
    uint32_t idx;
    jh_sync(j, top);
    if (obj_new(j, ZJS_T_OBJECT, &idx) < 0) {
        j->stats.errors++;
        return;
    }
    j->stack[j->sp++] = mk_obj(ZJS_T_OBJECT, idx);
}

void zjs_jh_new_array(struct zjs *j, struct zjs_val *top) {
    uint32_t idx;
    jh_sync(j, top);
    if (obj_new(j, ZJS_T_ARRAY, &idx) < 0) {
        j->stats.errors++;
        return;
    }
    j->objects[idx].arr_off = j->arr_used;
    j->objects[idx].arr_len = 0;
    if (j->arr_used + 256 <= ZJS_ARR_ARENA)
        j->arr_used += 256;
    j->stack[j->sp++] = mk_obj(ZJS_T_ARRAY, idx);
}

void zjs_jh_push_func(struct zjs *j, struct zjs_val *top,
                      uint32_t code_off, uint32_t arity,
                      uint32_t locals, uint32_t code_end) {
    uint32_t idx;
    struct zjs_obj *f;
    jh_sync(j, top);
    if (obj_new(j, ZJS_T_FUNCTION, &idx) < 0) {
        j->stats.errors++;
        return;
    }
    f = &j->objects[idx];
    f->code_off = code_off;
    f->code_end = code_end;
    f->arity = arity;
    f->locals = locals;
    j->stack[j->sp++] = mk_obj(ZJS_T_FUNCTION, idx);
}

void zjs_jh_call(struct zjs *j, struct zjs_val *top,
                 uint32_t argc, int is_new) {
    struct zjs_val res = mk_undef();
    int32_t callee_idx;

    jh_sync(j, top);
    callee_idx = (int32_t)j->sp - (int32_t)argc - (is_new ? 1 : 2);
    if (zjs_vm_call(j, argc, is_new, &res) < 0) {
        j->stats.errors++;
        /* keep the stack shape the native continuation expects */
        if (callee_idx >= 0 && (uint32_t)callee_idx < ZJS_STACK) {
            j->sp = (uint32_t)callee_idx;
            j->stack[j->sp++] = mk_undef();
        }
    }
}

void zjs_jh_get_this(struct zjs *j, struct zjs_val *top) {
    uint32_t b;
    struct zjs_val v;
    jh_sync(j, top);
    b = j->frames[j->frame_count - 1].base;
    v = b < j->sp ? j->stack[b] : mk_undef();
    j->stack[j->sp++] = v;
}

/* ============================= eval ============================= */


int zjs_eval(struct zjs *j, const char *src, uint32_t len,
             struct zjs_val *result) {
    struct zjs_c c;
    struct zjs_val res = mk_undef();
    uint32_t start, n0;
    int r;

    if (!j)
        return -ZD_EINVAL;
    if (result)
        *result = res;
    if (zjs_load(j, src, len) < 0)
        return -ZD_EINVAL;

    /* Append the new program's bytecode after any earlier evals: function
     * objects defined by previous scripts stay valid (the browser runs one
     * <script> at a time against one engine).  Parse errors roll the arena
     * back (fail closed); a full arena returns -ZD_ENOSPC rather than
     * corrupting earlier state. */
    start = j->code_len;
    n0 = j->number_count;
    /* compiler state (parser runs over j->src) */
    zd_memset(&c, 0, sizeof(c));
    c.j = j;
    c.scratch = (uint32_t)local_add(&c, (uint32_t)zjs_intern(j, "\x01pst", 4));

    advance(&c);
    {
        int has_val = 0;
        while (c.t.kind != ZJS_TOK_EOF && !c.error) {
            has_val = parse_stmt(&c);
            if (has_val && c.t.kind != ZJS_TOK_EOF)
                emit(&c, ZJS_OP_POP);
        }
    }
    emit(&c, ZJS_OP_HALT);
    if (c.error) {
        int overflow = (j->code_len >= ZJS_CODE_ARENA || j->number_count >= 2048);
        j->code_len = start;        /* roll back partial appends */
        j->number_count = n0;
        zjs_jit_invalidate(j);
        j->stats.errors++;
        return overflow ? -ZD_ENOSPC : -ZD_EINVAL;
    }
    /* runtime stack: [this, callee-slot, top-level locals...] */
    j->sp = 0;
    j->frame_count = 1;
    j->frames[0].ip = start;
    j->frames[0].base = 0;
    j->stack[j->sp++] = mk_undef(); /* top-level this */
    {
        uint32_t k;
        for (k = 0; k <= c.nlocals; ++k)
            j->stack[j->sp++] = mk_undef();
    }
    /* tier 2: compile + run the top level natively when possible */
    if (j->jit_code && !j->jit_force_interp) {
        int32_t no;
        zjs_jit_invalidate(j);
        if (zjs_jit_compile(j, start, j->code_len, &no) == 0) {
            zjs_jit_fn fn =
                (zjs_jit_fn)(void *)(j->jit_code + (uint32_t)no);
            j->stats.jit_entries++;
            fn(j, &res);
            if (result)
                *result = res;
            return 0;
        }
    }
    r = vm_run(j, &res, 0);
    if (result)
        *result = res;
    return r;
}
