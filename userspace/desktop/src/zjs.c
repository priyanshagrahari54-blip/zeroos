#include <zeroos/desktop/zjs.h>

/* Bounded JavaScript-subset interpreter.  See zjs.h for the language. */

enum zjs_tok_kind { T_EOF = 0, T_NUM, T_STR, T_IDENT, T_PUNCT };

enum zjs_punct {
    P_LPAREN = 1, P_RPAREN, P_LBRACE, P_RBRACE, P_SEMI, P_COMMA, P_ASSIGN,
    P_EQ, P_NE, P_SEQ, P_SNE, P_LT, P_LE, P_GT, P_GE,
    P_PLUS, P_MINUS, P_STAR, P_SLASH, P_PCT, P_BANG, P_AND, P_OR
};

enum zjs_node_kind {
    N_NUM = 1, N_STR, N_BOOL, N_NULL, N_UNDEF, N_IDENT, N_UNARY, N_BINARY, N_LOGICAL,
    N_CALL, N_VAR, N_ASSIGN, N_IF, N_WHILE, N_BLOCK, N_EXPR, N_EMPTY
};

enum zjs_type { V_UNDEF = 0, V_NULL, V_BOOL, V_NUM, V_STR };

/* ---- errors ---- */

static void fail(struct zjs_vm *vm, int status, uint32_t pos, const char *msg) {
    uint32_t i = 0;
    if (vm->failed) return;
    vm->failed = 1;
    vm->res->status = status;
    vm->res->pos = pos;
    while (msg[i] && i + 1 < ZJS_ERR_MAX) {
        vm->res->message[i] = msg[i];
        ++i;
    }
    vm->res->message[i] = 0;
}

/* ---- heap ---- */

static int heap_reserve(struct zjs_vm *vm, uint32_t n, uint32_t *off) {
    if (vm->failed) return -1;
    if (n > ZJS_HEAP - vm->heap_used) {
        fail(vm, ZJS_LIMIT, vm->pos, "heap exhausted");
        return -1;
    }
    *off = vm->heap_used;
    vm->heap_used += n;
    return 0;
}

/* ---- lexer ---- */

static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static int is_ident_char(char c) { return is_ident_start(c) || is_digit(c); }

static int word_is(const struct zjs_vm *vm, const char *w) {
    uint32_t i = 0;
    if (vm->tok_kind != T_IDENT) return 0;
    while (w[i]) ++i;
    if (vm->tok_len != i) return 0;
    for (i = 0; i < vm->tok_len; ++i)
        if (vm->src[vm->tok_off + i] != w[i]) return 0;
    return 1;
}

static int punct_is(const struct zjs_vm *vm, int op) {
    return vm->tok_kind == T_PUNCT && vm->tok_op == op;
}

static int is_reserved_word(const struct zjs_vm *vm) {
    return word_is(vm, "var") || word_is(vm, "let") || word_is(vm, "if") ||
           word_is(vm, "else") || word_is(vm, "while");
}

static void lex(struct zjs_vm *vm) {
    const char *s = vm->src;
    uint32_t n = vm->src_len, p = vm->pos;
    if (vm->failed) return;
    for (;;) {
        while (p < n && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
        if (p + 1 < n && s[p] == '/' && s[p + 1] == '/') {
            while (p < n && s[p] != '\n') ++p;
            continue;
        }
        break;
    }
    vm->tok_off = p;
    vm->tok_len = 0;
    if (p >= n) {
        vm->tok_kind = T_EOF;
        vm->pos = p;
        return;
    }
    {
        char c = s[p];
        if (is_digit(c)) {
            uint32_t start = p;
            int64_t v = 0;
            while (p < n && is_digit(s[p])) {
                int d = s[p] - '0';
                if (v > (INT64_MAX - d) / 10) {
                    fail(vm, ZJS_RANGE, start, "number too large");
                    return;
                }
                v = v * 10 + d;
                ++p;
            }
            if (p < n && (is_ident_char(s[p]) || s[p] == '.')) {
                fail(vm, ZJS_SYNTAX, start, "malformed number (only integers are supported)");
                return;
            }
            vm->tok_kind = T_NUM;
            vm->tok_num = v;
            vm->tok_len = p - start;
            vm->tok_off = start;
        } else if (is_ident_start(c)) {
            uint32_t start = p;
            while (p < n && is_ident_char(s[p])) ++p;
            vm->tok_kind = T_IDENT;
            vm->tok_len = p - start;
        } else if (c == '\'' || c == '"') {
            char q = c;
            uint32_t count = 0, off = vm->heap_used;
            ++p;
            for (;;) {
                char ch;
                if (p >= n) {
                    fail(vm, ZJS_SYNTAX, vm->tok_off, "unterminated string");
                    return;
                }
                ch = s[p];
                if (ch == q) {
                    ++p;
                    break;
                }
                if (ch == '\n' || ch == '\r') {
                    fail(vm, ZJS_SYNTAX, p, "newline in string literal");
                    return;
                }
                if (ch == '\\') {
                    char e = (p + 1 < n) ? s[p + 1] : 0;
                    switch (e) {
                    case 'n': ch = '\n'; break;
                    case 't': ch = '\t'; break;
                    case 'r': ch = '\r'; break;
                    case '0': ch = 0; break;
                    case '\\': ch = '\\'; break;
                    case '\'': ch = '\''; break;
                    case '"': ch = '"'; break;
                    default:
                        fail(vm, ZJS_SYNTAX, p, "unsupported escape sequence");
                        return;
                    }
                    p += 2;
                } else {
                    ++p;
                }
                {
                    uint32_t slot;
                    if (heap_reserve(vm, 1, &slot) != 0) return;
                    vm->heap[slot] = (uint8_t)ch;
                    ++count;
                }
            }
            vm->tok_kind = T_STR;
            vm->tok_str_off = off;
            vm->tok_num = (int64_t)count;
        } else {
            static const struct {
                const char *text;
                uint8_t op;
            } table[] = {
                {"===", P_SEQ}, {"!==", P_SNE}, {"==", P_EQ}, {"!=", P_NE}, {"<=", P_LE},
                {">=", P_GE},   {"&&", P_AND},  {"||", P_OR},  {"(", P_LPAREN}, {")", P_RPAREN},
                {"{", P_LBRACE}, {"}", P_RBRACE}, {";", P_SEMI}, {",", P_COMMA}, {"=", P_ASSIGN},
                {"<", P_LT},    {">", P_GT},    {"+", P_PLUS}, {"-", P_MINUS}, {"*", P_STAR},
                {"/", P_SLASH}, {"%", P_PCT},   {"!", P_BANG}};
            uint32_t i;
            int matched = 0;
            for (i = 0; i < sizeof(table) / sizeof(table[0]) && !matched; ++i) {
                const char *t = table[i].text;
                uint32_t k = 0;
                while (t[k] && p + k < n && s[p + k] == t[k]) ++k;
                if (t[k] == 0) {
                    vm->tok_kind = T_PUNCT;
                    vm->tok_op = table[i].op;
                    vm->tok_len = k;
                    p += k;
                    matched = 1;
                }
            }
            if (!matched) {
                fail(vm, ZJS_SYNTAX, p, "unexpected character");
                return;
            }
        }
    }
    vm->pos = p;
}

/* ---- parser ---- */

static int32_t new_node(struct zjs_vm *vm, uint8_t kind, uint32_t pos) {
    struct zjs_node *nd;
    if (vm->failed) return -1;
    if (vm->node_count >= ZJS_NODES) {
        fail(vm, ZJS_LIMIT, pos, "program too large");
        return -1;
    }
    nd = &vm->nodes[vm->node_count];
    zd_memset(nd, 0, sizeof(*nd));
    nd->kind = kind;
    nd->pos = pos;
    nd->a = nd->b = nd->c = nd->next = -1;
    return (int32_t)vm->node_count++;
}

static void advance(struct zjs_vm *vm) {
    lex(vm);
}

static int expect_punct(struct zjs_vm *vm, int op, const char *what) {
    if (vm->failed) return -1;
    if (!punct_is(vm, op)) {
        fail(vm, ZJS_SYNTAX, vm->tok_off, what);
        return -1;
    }
    advance(vm);
    return vm->failed ? -1 : 0;
}

static int enter(struct zjs_vm *vm) {
    if (vm->failed) return -1;
    if (vm->depth >= ZJS_MAX_DEPTH) {
        fail(vm, ZJS_LIMIT, vm->tok_off, "nesting too deep");
        return -1;
    }
    ++vm->depth;
    return 0;
}

static void leave(struct zjs_vm *vm) {
    --vm->depth;
}

static int32_t parse_expr(struct zjs_vm *vm);

static int32_t parse_primary(struct zjs_vm *vm) {
    int32_t n;
    if (vm->failed) return -1;
    if (vm->tok_kind == T_NUM) {
        n = new_node(vm, N_NUM, vm->tok_off);
        if (n >= 0) vm->nodes[n].num = vm->tok_num;
        advance(vm);
        return n;
    }
    if (vm->tok_kind == T_STR) {
        n = new_node(vm, N_STR, vm->tok_off);
        if (n >= 0) {
            vm->nodes[n].name_off = vm->tok_str_off;
            vm->nodes[n].name_len = (uint32_t)vm->tok_num;
        }
        advance(vm);
        return n;
    }
    if (vm->tok_kind == T_IDENT) {
        if (word_is(vm, "true") || word_is(vm, "false")) {
            n = new_node(vm, N_BOOL, vm->tok_off);
            if (n >= 0) vm->nodes[n].num = word_is(vm, "true") ? 1 : 0;
            advance(vm);
            return n;
        }
        if (word_is(vm, "null")) {
            n = new_node(vm, N_NULL, vm->tok_off);
            advance(vm);
            return n;
        }
        if (word_is(vm, "undefined")) {
            n = new_node(vm, N_UNDEF, vm->tok_off);
            advance(vm);
            return n;
        }
        if (is_reserved_word(vm)) {
            fail(vm, ZJS_SYNTAX, vm->tok_off, "unexpected keyword");
            return -1;
        }
        {
            uint32_t name_off = vm->tok_off, name_len = vm->tok_len, pos = vm->tok_off;
            advance(vm);
            if (vm->failed) return -1;
            if (punct_is(vm, P_LPAREN)) {
                int32_t head = -1, tail = -1;
                n = new_node(vm, N_CALL, pos);
                if (n < 0) return -1;
                vm->nodes[n].name_off = name_off;
                vm->nodes[n].name_len = name_len;
                advance(vm);
                while (!punct_is(vm, P_RPAREN)) {
                    int32_t arg = parse_expr(vm);
                    if (arg < 0) return -1;
                    if (head < 0) head = arg; else vm->nodes[tail].next = arg;
                    tail = arg;
                    if (punct_is(vm, P_COMMA)) {
                        advance(vm);
                        if (vm->failed) return -1;
                    } else if (!punct_is(vm, P_RPAREN)) {
                        fail(vm, ZJS_SYNTAX, vm->tok_off, "expected , or ) in call");
                        return -1;
                    }
                }
                advance(vm);
                vm->nodes[n].a = head;
                return n;
            }
            n = new_node(vm, N_IDENT, pos);
            if (n >= 0) {
                vm->nodes[n].name_off = name_off;
                vm->nodes[n].name_len = name_len;
            }
            return n;
        }
    }
    if (punct_is(vm, P_LPAREN)) {
        int32_t e;
        if (enter(vm) != 0) return -1;
        advance(vm);
        e = parse_expr(vm);
        if (e >= 0 && expect_punct(vm, P_RPAREN, "expected )") != 0) e = -1;
        leave(vm);
        return e;
    }
    fail(vm, ZJS_SYNTAX, vm->tok_off, "expected expression");
    return -1;
}

static int32_t parse_unary(struct zjs_vm *vm) {
    if (vm->failed) return -1;
    if (punct_is(vm, P_BANG) || punct_is(vm, P_MINUS)) {
        uint8_t op = vm->tok_op;
        uint32_t pos = vm->tok_off;
        int32_t n, operand;
        if (enter(vm) != 0) return -1;
        advance(vm);
        operand = parse_unary(vm);
        leave(vm);
        if (operand < 0) return -1;
        n = new_node(vm, N_UNARY, pos);
        if (n < 0) return -1;
        vm->nodes[n].op = op;
        vm->nodes[n].a = operand;
        return n;
    }
    return parse_primary(vm);
}

/* Binary precedence levels, loosest first.  Level 6 is unary. */
static int level_has(int level, int op) {
    switch (level) {
    case 0: return op == P_OR;
    case 1: return op == P_AND;
    case 2: return op == P_EQ || op == P_NE || op == P_SEQ || op == P_SNE;
    case 3: return op == P_LT || op == P_LE || op == P_GT || op == P_GE;
    case 4: return op == P_PLUS || op == P_MINUS;
    case 5: return op == P_STAR || op == P_SLASH || op == P_PCT;
    default: return 0;
    }
}

static int32_t parse_level(struct zjs_vm *vm, int level) {
    int32_t left;
    if (vm->failed) return -1;
    if (level == 6) return parse_unary(vm);
    left = parse_level(vm, level + 1);
    while (left >= 0 && vm->tok_kind == T_PUNCT && level_has(level, vm->tok_op)) {
        uint8_t op = vm->tok_op;
        uint32_t pos = vm->tok_off;
        int32_t right, n;
        advance(vm);
        if (vm->failed) return -1;
        right = parse_level(vm, level + 1);
        if (right < 0) return -1;
        n = new_node(vm, (level <= 1) ? N_LOGICAL : N_BINARY, pos);
        if (n < 0) return -1;
        vm->nodes[n].op = op;
        vm->nodes[n].a = left;
        vm->nodes[n].b = right;
        left = n;
    }
    return left;
}

static int32_t parse_expr(struct zjs_vm *vm) {
    return parse_level(vm, 0);
}

static int32_t parse_block(struct zjs_vm *vm);

static int32_t parse_stmt(struct zjs_vm *vm) {
    int32_t n = -1;
    if (vm->failed) return -1;
    if (enter(vm) != 0) return -1;
    if (punct_is(vm, P_LBRACE)) {
        n = parse_block(vm);
    } else if (punct_is(vm, P_SEMI)) {
        advance(vm);
        n = new_node(vm, N_EMPTY, vm->tok_off);
    } else if (word_is(vm, "var") || word_is(vm, "let")) {
        uint32_t pos = vm->tok_off;
        advance(vm);
        if (vm->failed) goto out;
        if (vm->tok_kind != T_IDENT || is_reserved_word(vm)) {
            fail(vm, ZJS_SYNTAX, vm->tok_off, "expected a name after var/let");
            goto out;
        }
        n = new_node(vm, N_VAR, pos);
        if (n < 0) goto out;
        vm->nodes[n].name_off = vm->tok_off;
        vm->nodes[n].name_len = vm->tok_len;
        advance(vm);
        if (vm->failed) { n = -1; goto out; }
        if (punct_is(vm, P_ASSIGN)) {
            advance(vm);
            vm->nodes[n].a = parse_expr(vm);
            if (vm->nodes[n].a < 0) { n = -1; goto out; }
        }
        if (expect_punct(vm, P_SEMI, "expected ; after declaration") != 0) n = -1;
    } else if (word_is(vm, "if")) {
        uint32_t pos = vm->tok_off;
        int32_t cond, then_b;
        advance(vm);
        if (expect_punct(vm, P_LPAREN, "expected ( after if") != 0) goto out;
        cond = parse_expr(vm);
        if (cond < 0) goto out;
        if (expect_punct(vm, P_RPAREN, "expected ) after condition") != 0) goto out;
        if (!punct_is(vm, P_LBRACE)) {
            fail(vm, ZJS_SYNTAX, vm->tok_off, "if body must be a { block }");
            goto out;
        }
        then_b = parse_block(vm);
        if (then_b < 0) goto out;
        n = new_node(vm, N_IF, pos);
        if (n < 0) goto out;
        vm->nodes[n].a = cond;
        vm->nodes[n].b = then_b;
        if (word_is(vm, "else")) {
            int32_t else_b;
            advance(vm);
            if (vm->failed) { n = -1; goto out; }
            if (word_is(vm, "if")) {
                else_b = parse_stmt(vm);
            } else if (punct_is(vm, P_LBRACE)) {
                else_b = parse_block(vm);
            } else {
                fail(vm, ZJS_SYNTAX, vm->tok_off, "else must be followed by if or a { block }");
                else_b = -1;
            }
            if (else_b < 0) { n = -1; goto out; }
            vm->nodes[n].c = else_b;
        }
    } else if (word_is(vm, "while")) {
        uint32_t pos = vm->tok_off;
        int32_t cond, body;
        advance(vm);
        if (expect_punct(vm, P_LPAREN, "expected ( after while") != 0) goto out;
        cond = parse_expr(vm);
        if (cond < 0) goto out;
        if (expect_punct(vm, P_RPAREN, "expected ) after condition") != 0) goto out;
        if (!punct_is(vm, P_LBRACE)) {
            fail(vm, ZJS_SYNTAX, vm->tok_off, "while body must be a { block }");
            goto out;
        }
        body = parse_block(vm);
        if (body < 0) goto out;
        n = new_node(vm, N_WHILE, pos);
        if (n < 0) goto out;
        vm->nodes[n].a = cond;
        vm->nodes[n].b = body;
    } else {
        int32_t e = parse_expr(vm);
        if (e < 0) goto out;
        if (punct_is(vm, P_ASSIGN)) {
            if (vm->nodes[e].kind != N_IDENT) {
                fail(vm, ZJS_SYNTAX, vm->nodes[e].pos, "invalid assignment target");
                goto out;
            }
            advance(vm);
            vm->nodes[e].kind = N_ASSIGN;
            vm->nodes[e].a = parse_expr(vm);
            if (vm->nodes[e].a < 0) goto out;
            n = e;
        } else {
            n = new_node(vm, N_EXPR, vm->nodes[e].pos);
            if (n < 0) goto out;
            vm->nodes[n].a = e;
        }
        if (expect_punct(vm, P_SEMI, "expected ;") != 0) n = -1;
    }
out:
    leave(vm);
    return vm->failed ? -1 : n;
}

static int32_t parse_block(struct zjs_vm *vm) {
    int32_t head = -1, tail = -1, n;
    uint32_t pos = vm->tok_off;
    if (expect_punct(vm, P_LBRACE, "expected {") != 0) return -1;
    while (!punct_is(vm, P_RBRACE)) {
        int32_t s;
        if (vm->tok_kind == T_EOF) {
            fail(vm, ZJS_SYNTAX, vm->tok_off, "missing }");
            return -1;
        }
        s = parse_stmt(vm);
        if (s < 0) return -1;
        if (head < 0) head = s; else vm->nodes[tail].next = s;
        tail = s;
    }
    advance(vm);
    if (vm->failed) return -1;
    n = new_node(vm, N_BLOCK, pos);
    if (n < 0) return -1;
    vm->nodes[n].a = head;
    return n;
}

static int32_t parse_program(struct zjs_vm *vm) {
    int32_t head = -1, tail = -1, n;
    advance(vm);
    while (!vm->failed && vm->tok_kind != T_EOF) {
        int32_t s = parse_stmt(vm);
        if (s < 0) return -1;
        if (head < 0) head = s; else vm->nodes[tail].next = s;
        tail = s;
    }
    if (vm->failed) return -1;
    n = new_node(vm, N_BLOCK, 0);
    if (n < 0) return -1;
    vm->nodes[n].a = head;
    return n;
}

/* ---- values ---- */

static struct zjs_val v_undef(void) {
    struct zjs_val v;
    zd_memset(&v, 0, sizeof(v));
    v.type = V_UNDEF;
    return v;
}

static struct zjs_val v_of(uint8_t type, int64_t num) {
    struct zjs_val v = v_undef();
    v.type = type;
    v.num = num;
    return v;
}

static int truthy(const struct zjs_val *v) {
    switch (v->type) {
    case V_BOOL:
    case V_NUM: return v->num != 0;
    case V_STR: return v->len != 0;
    default: return 0;
    }
}

/* Writes the decimal form of v into tmp (at least 24 bytes) and returns its
 * length.  Handles INT64_MIN. */
static uint32_t fmt_int(int64_t v, char *tmp) {
    char rev[24];
    uint32_t r = 0, n = 0;
    uint64_t u;
    if (v < 0) {
        tmp[n++] = '-';
        u = (uint64_t)(-(v + 1)) + 1u;
    } else {
        u = (uint64_t)v;
    }
    do {
        rev[r++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    } while (u);
    while (r) tmp[n++] = rev[--r];
    return n;
}

/* Text form of a value.  For strings the pointer aims into the heap; for
 * other values it aims into tmp. */
static uint32_t text_of(const struct zjs_vm *vm, const struct zjs_val *v, char tmp[24],
                        const char **p) {
    switch (v->type) {
    case V_STR:
        *p = (const char *)vm->heap + v->off;
        return v->len;
    case V_NUM:
        *p = tmp;
        return fmt_int(v->num, tmp);
    case V_BOOL:
        *p = tmp;
        if (v->num) { zd_memcpy(tmp, "true", 4); return 4; }
        zd_memcpy(tmp, "false", 5);
        return 5;
    case V_NULL:
        *p = tmp;
        zd_memcpy(tmp, "null", 4);
        return 4;
    default:
        *p = tmp;
        zd_memcpy(tmp, "undefined", 9);
        return 9;
    }
}

/* ---- variables ---- */

static int name_eq(const struct zjs_vm *vm, uint32_t off, uint32_t len, uint32_t off2,
                   uint32_t len2) {
    uint32_t i;
    if (len != len2) return 0;
    for (i = 0; i < len; ++i)
        if (vm->src[off + i] != vm->src[off2 + i]) return 0;
    return 1;
}

static int find_var(const struct zjs_vm *vm, uint32_t off, uint32_t len) {
    uint32_t i;
    for (i = 0; i < ZJS_VARS; ++i)
        if (vm->vars[i].used && name_eq(vm, vm->vars[i].name_off, vm->vars[i].name_len, off, len))
            return (int)i;
    return -1;
}

static int define_var(struct zjs_vm *vm, uint32_t off, uint32_t len, int has_init,
                      struct zjs_val init, uint32_t pos) {
    int idx = find_var(vm, off, len);
    uint32_t i;
    if (idx < 0) {
        for (i = 0; i < ZJS_VARS; ++i) {
            if (!vm->vars[i].used) {
                idx = (int)i;
                break;
            }
        }
        if (idx < 0) {
            fail(vm, ZJS_LIMIT, pos, "too many variables");
            return -1;
        }
        vm->vars[idx].used = 1;
        vm->vars[idx].name_off = off;
        vm->vars[idx].name_len = len;
        vm->vars[idx].value = v_undef();
    }
    if (has_init) vm->vars[idx].value = init;
    return 0;
}

/* ---- evaluation ---- */

static int exec_node(struct zjs_vm *vm, int32_t n);

static int exec_list(struct zjs_vm *vm, int32_t n) {
    while (n >= 0) {
        if (exec_node(vm, n) != 0) return -1;
        n = vm->nodes[n].next;
    }
    return 0;
}

/* Appends bytes to the output buffer. */
static int out_write(struct zjs_vm *vm, const char *p, uint32_t n, uint32_t pos) {
    if (vm->failed) return -1;
    if (!vm->out || n > vm->out_cap - vm->out_len) {
        fail(vm, ZJS_LIMIT, pos, "output limit reached");
        return -1;
    }
    zd_memcpy(vm->out + vm->out_len, p, n);
    vm->out_len += n;
    return 0;
}

static int checked_add(int64_t a, int64_t b, int64_t *r) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) return -1;
    *r = a + b;
    return 0;
}

static int checked_sub(int64_t a, int64_t b, int64_t *r) {
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) return -1;
    *r = a - b;
    return 0;
}

static int checked_mul(int64_t a, int64_t b, int64_t *r) {
    if (a == 0 || b == 0) {
        *r = 0;
        return 0;
    }
    if (a > 0) {
        if (b > 0) { if (a > INT64_MAX / b) return -1; }
        else { if (b < INT64_MIN / a) return -1; }
    } else {
        if (b > 0) { if (a < INT64_MIN / b) return -1; }
        else { if (a < INT64_MAX / b) return -1; }
    }
    *r = a * b;
    return 0;
}

static int same_value(const struct zjs_vm *vm, const struct zjs_val *a, const struct zjs_val *b) {
    if (a->type != b->type) return 0;
    switch (a->type) {
    case V_NUM:
    case V_BOOL: return a->num == b->num;
    case V_STR: return a->len == b->len && zd_memcmp(vm->heap + a->off, vm->heap + b->off, a->len) == 0;
    default: return 1;
    }
}

static int str_compare(const struct zjs_vm *vm, const struct zjs_val *a, const struct zjs_val *b) {
    uint32_t i, m = a->len < b->len ? a->len : b->len;
    for (i = 0; i < m; ++i) {
        uint8_t x = vm->heap[a->off + i], y = vm->heap[b->off + i];
        if (x != y) return x < y ? -1 : 1;
    }
    return a->len < b->len ? -1 : (a->len > b->len ? 1 : 0);
}

static int binop(struct zjs_vm *vm, uint8_t op, const struct zjs_val *l, const struct zjs_val *r,
                 struct zjs_val *out, uint32_t pos) {
    int64_t res = 0;
    switch (op) {
    case P_EQ: case P_SEQ:
        *out = v_of(V_BOOL, same_value(vm, l, r));
        return 0;
    case P_NE: case P_SNE:
        *out = v_of(V_BOOL, !same_value(vm, l, r));
        return 0;
    case P_PLUS:
        if (l->type == V_STR || r->type == V_STR) {
            char tl[24], tr[24];
            const char *pl, *pr;
            uint32_t nl = text_of(vm, l, tl, &pl), nr = text_of(vm, r, tr, &pr);
            uint32_t off;
            if (heap_reserve(vm, nl + nr, &off) != 0) return -1;
            /* operands sit below the new region, so copying them is safe */
            zd_memcpy(vm->heap + off, pl, nl);
            zd_memcpy(vm->heap + off + nl, pr, nr);
            *out = v_of(V_STR, 0);
            out->off = off;
            out->len = nl + nr;
            return 0;
        }
        break;
    case P_LT: case P_LE: case P_GT: case P_GE: {
        int c;
        if (l->type == V_NUM && r->type == V_NUM) {
            c = (l->num < r->num) ? -1 : (l->num > r->num ? 1 : 0);
        } else if (l->type == V_STR && r->type == V_STR) {
            c = str_compare(vm, l, r);
        } else {
            fail(vm, ZJS_TYPE, pos, "comparison needs two numbers or two strings");
            return -1;
        }
        switch (op) {
        case P_LT: *out = v_of(V_BOOL, c < 0); break;
        case P_LE: *out = v_of(V_BOOL, c <= 0); break;
        case P_GT: *out = v_of(V_BOOL, c > 0); break;
        default: *out = v_of(V_BOOL, c >= 0); break;
        }
        return 0;
    }
    default:
        break;
    }
    if (l->type != V_NUM || r->type != V_NUM) {
        fail(vm, ZJS_TYPE, pos, "arithmetic needs two numbers");
        return -1;
    }
    switch (op) {
    case P_PLUS:
        if (checked_add(l->num, r->num, &res) != 0) { fail(vm, ZJS_RANGE, pos, "integer overflow"); return -1; }
        break;
    case P_MINUS:
        if (checked_sub(l->num, r->num, &res) != 0) { fail(vm, ZJS_RANGE, pos, "integer overflow"); return -1; }
        break;
    case P_STAR:
        if (checked_mul(l->num, r->num, &res) != 0) { fail(vm, ZJS_RANGE, pos, "integer overflow"); return -1; }
        break;
    case P_SLASH:
    case P_PCT:
        if (r->num == 0) { fail(vm, ZJS_RANGE, pos, "division by zero"); return -1; }
        if (r->num == -1 && l->num == INT64_MIN) { fail(vm, ZJS_RANGE, pos, "integer overflow"); return -1; }
        res = (op == P_SLASH) ? l->num / r->num : l->num % r->num;
        break;
    default:
        fail(vm, ZJS_TYPE, pos, "unsupported operator");
        return -1;
    }
    *out = v_of(V_NUM, res);
    return 0;
}

static int eval(struct zjs_vm *vm, int32_t n, struct zjs_val *out) {
    struct zjs_node *nd;
    if (vm->failed) return -1;
    if (++vm->steps > ZJS_STEP_BUDGET) {
        fail(vm, ZJS_BUDGET, vm->nodes[n].pos, "step budget exceeded");
        return -1;
    }
    nd = &vm->nodes[n];
    switch (nd->kind) {
    case N_NUM: *out = v_of(V_NUM, nd->num); return 0;
    case N_BOOL: *out = v_of(V_BOOL, nd->num); return 0;
    case N_NULL: *out = v_of(V_NULL, 0); return 0;
    case N_UNDEF: *out = v_undef(); return 0;
    case N_STR:
        *out = v_of(V_STR, 0);
        out->off = nd->name_off;
        out->len = nd->name_len;
        return 0;
    case N_IDENT: {
        int idx = find_var(vm, nd->name_off, nd->name_len);
        if (idx < 0) {
            fail(vm, ZJS_REFERENCE, nd->pos, "name is not defined");
            return -1;
        }
        *out = vm->vars[idx].value;
        return 0;
    }
    case N_UNARY: {
        struct zjs_val v;
        if (eval(vm, nd->a, &v) != 0) return -1;
        if (nd->op == P_BANG) {
            *out = v_of(V_BOOL, !truthy(&v));
            return 0;
        }
        if (v.type != V_NUM) {
            fail(vm, ZJS_TYPE, nd->pos, "unary minus needs a number");
            return -1;
        }
        if (v.num == INT64_MIN) {
            fail(vm, ZJS_RANGE, nd->pos, "integer overflow");
            return -1;
        }
        *out = v_of(V_NUM, -v.num);
        return 0;
    }
    case N_LOGICAL: {
        struct zjs_val l;
        if (eval(vm, nd->a, &l) != 0) return -1;
        if (nd->op == P_AND) {
            if (!truthy(&l)) { *out = l; return 0; }
        } else {
            if (truthy(&l)) { *out = l; return 0; }
        }
        return eval(vm, nd->b, out);
    }
    case N_BINARY: {
        struct zjs_val l, r;
        if (eval(vm, nd->a, &l) != 0) return -1;
        if (eval(vm, nd->b, &r) != 0) return -1;
        return binop(vm, nd->op, &l, &r, out, nd->pos);
    }
    case N_CALL: {
        int32_t arg;
        int first = 1;
        if (!(nd->name_len == 5 && zd_memcmp(vm->src + nd->name_off, "print", 5) == 0)) {
            fail(vm, ZJS_TYPE, nd->pos, "only print() is available");
            return -1;
        }
        for (arg = nd->a; arg >= 0; arg = vm->nodes[arg].next) {
            struct zjs_val v;
            char tmp[24];
            const char *p;
            uint32_t len;
            if (eval(vm, arg, &v) != 0) return -1;
            if (!first && out_write(vm, " ", 1, nd->pos) != 0) return -1;
            first = 0;
            len = text_of(vm, &v, tmp, &p);
            if (out_write(vm, p, len, nd->pos) != 0) return -1;
        }
        if (out_write(vm, "\n", 1, nd->pos) != 0) return -1;
        *out = v_undef();
        return 0;
    }
    default:
        fail(vm, ZJS_SYNTAX, nd->pos, "not an expression");
        return -1;
    }
}

static int exec_node(struct zjs_vm *vm, int32_t n) {
    struct zjs_node *nd;
    if (vm->failed) return -1;
    if (++vm->steps > ZJS_STEP_BUDGET) {
        fail(vm, ZJS_BUDGET, vm->nodes[n].pos, "step budget exceeded");
        return -1;
    }
    nd = &vm->nodes[n];
    switch (nd->kind) {
    case N_EMPTY:
        return 0;
    case N_BLOCK:
        return exec_list(vm, nd->a);
    case N_EXPR: {
        struct zjs_val v;
        return eval(vm, nd->a, &v);
    }
    case N_VAR: {
        struct zjs_val v = v_undef();
        int has = nd->a >= 0;
        if (has && eval(vm, nd->a, &v) != 0) return -1;
        return define_var(vm, nd->name_off, nd->name_len, has, v, nd->pos);
    }
    case N_ASSIGN: {
        struct zjs_val v;
        int idx;
        if (eval(vm, nd->a, &v) != 0) return -1;
        idx = find_var(vm, nd->name_off, nd->name_len);
        if (idx < 0) {
            fail(vm, ZJS_REFERENCE, nd->pos, "assignment to an undeclared name");
            return -1;
        }
        vm->vars[idx].value = v;
        return 0;
    }
    case N_IF: {
        struct zjs_val c;
        if (eval(vm, nd->a, &c) != 0) return -1;
        if (truthy(&c)) return exec_node(vm, nd->b);
        if (nd->c >= 0) return exec_node(vm, nd->c);
        return 0;
    }
    case N_WHILE:
        for (;;) {
            struct zjs_val c;
            if (eval(vm, nd->a, &c) != 0) return -1;
            if (!truthy(&c)) return 0;
            if (exec_node(vm, nd->b) != 0) return -1;
        }
    default:
        fail(vm, ZJS_SYNTAX, nd->pos, "not a statement");
        return -1;
    }
}

int zjs_run(struct zjs_vm *vm, const char *src, uint32_t len, char *out, uint32_t out_cap,
            uint32_t *out_len, struct zjs_result *res) {
    int32_t root;
    uint32_t i;
    if (!vm || !res) return ZJS_LIMIT;
    zd_memset(res, 0, sizeof(*res));
    if (out_len) *out_len = 0;
    if (len > ZJS_SRC_MAX || (len && !src)) {
        res->status = ZJS_LIMIT;
        return ZJS_LIMIT;
    }
    vm->src = src;
    vm->src_len = len;
    vm->node_count = 0;
    vm->heap_used = 0;
    for (i = 0; i < ZJS_VARS; ++i) vm->vars[i].used = 0;
    vm->steps = 0;
    vm->depth = 0;
    vm->pos = 0;
    vm->failed = 0;
    vm->out = out;
    vm->out_cap = out ? out_cap : 0;
    vm->out_len = 0;
    vm->res = res;
    vm->tok_kind = T_EOF;

    root = parse_program(vm);
    if (!vm->failed && root >= 0) exec_list(vm, root);
    if (out_len) *out_len = vm->out_len;
    res->status = vm->failed ? vm->res->status : ZJS_OK;
    return res->status;
}
