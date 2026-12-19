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
            *idx_out = i;
            return 0;
        }
    }
    return -ZD_ENOSPC;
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
    return &o->props[o->prop_count++].value;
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
    if (j->number_count >= 256) {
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
    c->scratch = (uint32_t)local_add(c, (uint32_t)zjs_intern(j, "__post", 6));
    parse_block(c);
    emit(c, ZJS_OP_PUSH_UNDEF);
    emit(c, ZJS_OP_RET);
    patch_u32(c, body_jmp, j->code_len);

    emit(c, ZJS_OP_PUSH_FUNC);
    emit_u32(c, code_off);
    emit_u32(c, argc);
    emit_u32(c, c->nlocals);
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
                emit(c, ZJS_OP_PUSH_UNDEF);
                emit(c, ZJS_OP_RET);
                patch_u32(c, skip_j, c->j->code_len);
                emit(c, ZJS_OP_DUP);
                emit(c, ZJS_OP_PUSH_FUNC);
                emit_u32(c, stub);
                emit_u32(c, 0);
                emit_u32(c, 1);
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

static int vm_run(struct zjs *j, struct zjs_val *result) {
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
            PUSH(mk_num(k < 256 ? j->numbers[k] : 0.0));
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
        case ZJS_OP_ADD: {
            struct zjs_val b = POPP(), a = POPP();
            if (a.type == ZJS_T_STRING || b.type == ZJS_T_STRING) {
                char buf[64];
                char out[160];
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
                for (i = 0; i < la && n + 1 < sizeof(out); ++i)
                    out[n++] = sa[i];
                if (b.type == ZJS_T_STRING && b.u.str < j->str_count) {
                    sb = j->str_arena + j->str_off[b.u.str];
                    lb = j->str_len[b.u.str];
                } else if (b.type == ZJS_T_BOOL) {
                    sb = b.u.boolean ? "true" : "false";
                    lb = b.u.boolean ? 4u : 5u;
                } else if (b.type == ZJS_T_NUMBER) {
                    char buf2[64];
                    lb = j_num_str(b.u.number, buf2, sizeof(buf2));
                    for (i = 0; i < lb && n + 1 < sizeof(out); ++i)
                        out[n++] = buf2[i];
                    out[n] = 0;
                    {
                        int idx = zjs_intern(j, out, n);
                        if (idx < 0)
                            goto oops;
                        PUSH(mk_str((uint32_t)idx));
                        break;
                    }
                }
                for (i = 0; i < lb && n + 1 < sizeof(out); ++i)
                    out[n++] = sb[i];
                out[n] = 0;
                {
                    int idx = zjs_intern(j, out, n);
                    if (idx < 0)
                        goto oops;
                    PUSH(mk_str((uint32_t)idx));
                }
            } else {
                PUSH(mk_num(zjs_number(j, a) + zjs_number(j, b)));
            }
            break;
        }
        case ZJS_OP_SUB:
        case ZJS_OP_MUL:
        case ZJS_OP_DIV:
        case ZJS_OP_MOD: {
            struct zjs_val b = POPP(), a = POPP();
            double x = zjs_number(j, a), y = zjs_number(j, b), r = 0;
            if (op == ZJS_OP_SUB)
                r = x - y;
            else if (op == ZJS_OP_MUL)
                r = x * y;
            else if (op == ZJS_OP_DIV)
                r = y != 0 ? x / y : 0.0 / 0.0;
            else
                r = y != 0 ? x - (double)(int64_t)(x / y) * y : 0.0 / 0.0;
            PUSH(mk_num(r));
            break;
        }
        case ZJS_OP_EQ:
        case ZJS_OP_NE: {
            struct zjs_val b = POPP(), a = POPP();
            int eq;
            if (a.type == ZJS_T_STRING && b.type == ZJS_T_STRING)
                eq = str_eq(j, a.u.str, b.u.str);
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
            if (op == ZJS_OP_NE)
                eq = !eq;
            PUSH(mk_bool(eq));
            break;
        }
        case ZJS_OP_LT:
        case ZJS_OP_LE:
        case ZJS_OP_GT:
        case ZJS_OP_GE: {
            struct zjs_val b = POPP(), a = POPP();
            double x, y;
            int r = 0;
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
                r = op == ZJS_OP_LT ? cmp < 0
                    : op == ZJS_OP_LE ? cmp <= 0
                    : op == ZJS_OP_GT ? cmp > 0
                                      : cmp >= 0;
                PUSH(mk_bool(r));
                break;
            }
            x = zjs_number(j, a);
            y = zjs_number(j, b);
            r = op == ZJS_OP_LT ? x < y
                : op == ZJS_OP_LE ? x <= y
                : op == ZJS_OP_GT ? x > y
                                  : x >= y;
            PUSH(mk_bool(r));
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
            if (ip + 4 > j->code_len)
                goto oops;
            argc = j->code[ip] | ((uint32_t)j->code[ip + 1] << 8) |
                   ((uint32_t)j->code[ip + 2] << 16) |
                   ((uint32_t)j->code[ip + 3] << 24);
            ip += 4;
            if (op == ZJS_OP_CALL_NEW) {
                /* [callee, args...] -> [this, callee, args...] */
                uint32_t callee_idx = j->sp - argc - 1;
                struct zjs_val callee, tmp[64];
                struct zjs_obj *ctor;
                uint32_t inst, k;
                if (argc > 64 || j->sp < argc + 1)
                    goto oops;
                callee = j->stack[callee_idx];
                if (callee.type != ZJS_T_FUNCTION)
                    goto oops;
                ctor = obj_get(j, callee.u.obj);
                if (!ctor || obj_new(j, ZJS_T_OBJECT, &inst) < 0)
                    goto oops;
                {
                    struct zjs_val *proto =
                        obj_slot(j, ctor, zjs_intern(j, "prototype", 9), 0);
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
                /* fall through to the normal call path below */
            }
            /* CALL: [this, callee, args...] */
            {
                uint32_t argc2 = argc;
                uint32_t callee_idx = j->sp - argc2 - 2;
                struct zjs_val callee;
                struct zjs_obj *f;
                if (j->sp < argc2 + 2)
                    goto oops;
                callee = j->stack[callee_idx + 1];
                if (callee.type == ZJS_T_NATIVE) {
                    struct zjs_val res = mk_undef();
                    if (callee.u.obj < ZJS_NATIVES &&
                        j->natives[callee.u.obj].used) {
                        res = j->natives[callee.u.obj].fn(
                            j, &j->stack[callee_idx + 2], argc2);
                    }
                    j->sp = callee_idx;
                    PUSH(res);
                    break;
                }
                if (callee.type != ZJS_T_FUNCTION)
                    goto oops;
                f = obj_get(j, callee.u.obj);
                if (!f)
                    goto oops;
                if (j->frame_count >= ZJS_FRAMES)
                    goto oops;
                j->frames[j->frame_count].ip = ip;
                j->frames[j->frame_count].base = callee_idx;
                j->frames[j->frame_count].is_new = (op == ZJS_OP_CALL_NEW);
                j->frame_count++;
                {
                    uint32_t slots =
                        f->locals > f->arity ? f->locals : f->arity;
                    uint32_t k;
                    for (k = argc2; k < slots; ++k)
                        PUSH(mk_undef());
                }
                ip = f->code_off;
                j->stats.calls++;
            }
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
            if (j->frame_count == 0) {
                *result = v;
                j->sp = 0;
                return 0;
            }
            /* `new` yields the instance unless ctor returned an object */
            if (was_new && v.type != ZJS_T_OBJECT &&
                v.type != ZJS_T_FUNCTION && b < j->sp)
                v = j->stack[b];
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
            if (j->arr_used + 256 <= ZJS_ARR_ARENA)
                j->arr_used += 256; /* per-array element window */
            PUSH(mk_obj(ZJS_T_ARRAY, idx));
            break;
        }
        case ZJS_OP_PUSH_FUNC: {
            uint32_t code_off, arity, locals, idx;
            struct zjs_obj *f;
            if (ip + 12 > j->code_len)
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
            ip += 12;
            if (obj_new(j, ZJS_T_FUNCTION, &idx) < 0)
                goto oops;
            f = &j->objects[idx];
            f->code_off = code_off;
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

/* ============================= eval ============================= */

int zjs_eval(struct zjs *j, const char *src, uint32_t len,
             struct zjs_val *result) {
    struct zjs_c c;
    struct zjs_val res = mk_undef();
    int r;

    if (!j)
        return -ZD_EINVAL;
    if (result)
        *result = res;
    j->number_count = 0;
    if (zjs_load(j, src, len) < 0)
        return -ZD_EINVAL;
    /* compiler state (parser runs over j->src) */
    zd_memset(&c, 0, sizeof(c));
    c.j = j;
    c.scratch = (uint32_t)local_add(&c, (uint32_t)zjs_intern(j, "__post", 6));
    j->code_len = 0;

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
        j->stats.errors++;
        return -ZD_EINVAL;
    }
    /* runtime stack: [this, callee-slot, top-level locals...] */
    j->sp = 0;
    j->frame_count = 1;
    j->frames[0].ip = 0;
    j->frames[0].base = 0;
    j->stack[j->sp++] = mk_undef(); /* top-level this */
    {
        uint32_t k;
        for (k = 0; k <= c.nlocals; ++k)
            j->stack[j->sp++] = mk_undef();
    }
    r = vm_run(j, &res);
    if (result)
        *result = res;
    return r;
}
