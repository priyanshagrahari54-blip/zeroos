/* ZBrowser JS engine — Sprint 1: value arena + ES2024 lexer. */
#include <zeroos/desktop/zjs.h>

static int j_is_id_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '_' || c == '$';
}

static int j_is_id(char c) {
    return j_is_id_start(c) || (c >= '0' && c <= '9');
}

static int j_is_digit(char c) {
    return c >= '0' && c <= '9';
}

void zjs_init(struct zjs *j) {
    if (!j)
        return;
    zd_memset(j, 0, sizeof(*j));
}

int zjs_load(struct zjs *j, const char *src, uint32_t len) {
    if (!j || (!src && len) || len >= ZJS_SRC_MAX)
        return -ZD_EINVAL;
    j->src_len = len;
    j->pos = 0;
    j->line = 1;
    if (len)
        zd_memcpy(j->src, src, len);
    j->src[len] = 0;
    return 0;
}

int zjs_intern(struct zjs *j, const char *s, uint32_t len) {
    uint32_t i;

    if (!j || (!s && len))
        return -ZD_EINVAL;
    /* dedupe */
    for (i = 0; i < j->str_count; ++i) {
        if (j->str_len[i] == len) {
            uint32_t k = 0;
            while (k < len && j->str_arena[j->str_off[i] + k] == s[k])
                ++k;
            if (k == len)
                return (int)i;
        }
    }
    if (j->str_count >= ZJS_STRINGS ||
        j->str_used + len + 1 > ZJS_STR_ARENA) {
        j->intern_oom = 1; /* honest failure: never return silent garbage */
        return -ZD_ENOSPC;
    }
    i = j->str_count++;
    j->str_off[i] = j->str_used;
    j->str_len[i] = (uint16_t)len;
    {
        uint32_t k;
        for (k = 0; k < len; ++k)
            j->str_arena[j->str_used + k] = s[k];
    }
    j->str_used += len;
    j->str_arena[j->str_used++] = 0;
    return (int)i;
}

/* keyword lookup over an identifier span */
static int j_keyword(const char *s, uint32_t n, uint16_t *kind) {
    struct kw { const char *w; uint16_t k; };
    static const struct kw kws[] = {
        {"var", ZJS_TOK_KW_VAR}, {"let", ZJS_TOK_KW_LET},
        {"const", ZJS_TOK_KW_CONST}, {"if", ZJS_TOK_KW_IF},
        {"else", ZJS_TOK_KW_ELSE}, {"while", ZJS_TOK_KW_WHILE},
        {"for", ZJS_TOK_KW_FOR}, {"break", ZJS_TOK_KW_BREAK},
        {"continue", ZJS_TOK_KW_CONTINUE},
        {"function", ZJS_TOK_KW_FUNCTION}, {"return", ZJS_TOK_KW_RETURN},
        {"true", ZJS_TOK_KW_TRUE}, {"false", ZJS_TOK_KW_FALSE},
        {"null", ZJS_TOK_KW_NULL}, {"undefined", ZJS_TOK_KW_UNDEF},
        {"class", ZJS_TOK_KW_CLASS}, {"new", ZJS_TOK_KW_NEW},
        {"this", ZJS_TOK_KW_THIS}
    };
    uint32_t i;
    for (i = 0; i < ZD_ARRAY_COUNT(kws); ++i) {
        uint32_t k = 0;
        const char *w = kws[i].w;
        while (k < n && w[k] && s[k] == w[k])
            ++k;
        if (k == n && !w[k]) {
            *kind = kws[i].k;
            return 1;
        }
    }
    return 0;
}

static void j_skip_ws(struct zjs *j) {
    while (j->pos < j->src_len) {
        char c = j->src[j->pos];
        if (c == '\n') {
            j->line++;
            j->pos++;
        } else if (c == ' ' || c == '\t' || c == '\r') {
            j->pos++;
        } else if (c == '/' && j->pos + 1 < j->src_len &&
                   j->src[j->pos + 1] == '/') {
            while (j->pos < j->src_len && j->src[j->pos] != '\n')
                j->pos++;
        } else if (c == '/' && j->pos + 1 < j->src_len &&
                   j->src[j->pos + 1] == '*') {
            j->pos += 2;
            while (j->pos + 1 < j->src_len &&
                   !(j->src[j->pos] == '*' && j->src[j->pos + 1] == '/'))
                ++j->pos;
            j->pos = j->pos + 2 <= j->src_len ? j->pos + 2 : j->src_len;
        } else {
            break;
        }
    }
}

int zjs_next(struct zjs *j, struct zjs_token *tok) {
    char c;

    if (!j || !tok)
        return -ZD_EINVAL;
    zd_memset(tok, 0, sizeof(*tok));
    j_skip_ws(j);
    if (j->pos >= j->src_len) {
        tok->kind = ZJS_TOK_EOF;
        return 0;
    }
    tok->start = j->pos;
    c = j->src[j->pos];

    if (j_is_id_start(c)) {
        uint32_t n = 0;
        int idx;
        while (j->pos + n < j->src_len && j_is_id(j->src[j->pos + n]))
            ++n;
        j->pos += n;
        tok->len = n;
        if (j_keyword(j->src + tok->start, n, &tok->kind)) {
            j->stats.lex_tokens++;
            return 0;
        }
        idx = zjs_intern(j, j->src + tok->start, n);
        if (idx < 0) {
            tok->kind = ZJS_TOK_ERROR;
            return -ZD_ENOSPC;
        }
        tok->kind = ZJS_TOK_IDENT;
        tok->str_idx = (uint32_t)idx;
        j->stats.lex_tokens++;
        return 0;
    }
    if (j_is_digit(c) || (c == '.' && j->pos + 1 < j->src_len &&
                          j_is_digit(j->src[j->pos + 1]))) {
        double v = 0;
        while (j->pos < j->src_len && j_is_digit(j->src[j->pos])) {
            v = v * 10.0 + (double)(j->src[j->pos] - '0');
            j->pos++;
        }
        if (j->pos < j->src_len && j->src[j->pos] == '.') {
            double scale = 0.1;
            j->pos++;
            while (j->pos < j->src_len && j_is_digit(j->src[j->pos])) {
                v += (double)(j->src[j->pos] - '0') * scale;
                scale *= 0.1;
                j->pos++;
            }
        }
        tok->kind = ZJS_TOK_NUM;
        tok->len = j->pos - tok->start;
        tok->number = v;
        if (j->number_count < ZD_ARRAY_COUNT(j->numbers))
            tok->str_idx = j->number_count++;
        j->numbers[tok->str_idx < ZD_ARRAY_COUNT(j->numbers)
                       ? tok->str_idx : 0] = v;
        j->stats.lex_tokens++;
        return 0;
    }
    if (c == '"' || c == '\'') {
        char q = c;
        uint32_t n = 0;
        j->pos++;
        while (j->pos + n < j->src_len && j->src[j->pos + n] != q)
            ++n;
        {
            int idx = zjs_intern(j, j->src + j->pos, n);
            if (idx < 0) {
                tok->kind = ZJS_TOK_ERROR;
                return -ZD_ENOSPC;
            }
            tok->str_idx = (uint32_t)idx;
        }
        j->pos += n + (j->pos + n < j->src_len ? 1 : 0);
        tok->kind = ZJS_TOK_STR;
        tok->len = n;
        j->stats.lex_tokens++;
        return 0;
    }

    j->pos++;
    tok->len = 1;
    switch (c) {
    case '(': tok->kind = ZJS_TOK_LP; break;
    case ')': tok->kind = ZJS_TOK_RP; break;
    case '[': tok->kind = ZJS_TOK_LB; break;
    case ']': tok->kind = ZJS_TOK_RB; break;
    case '{': tok->kind = ZJS_TOK_LBR; break;
    case '}': tok->kind = ZJS_TOK_RBR; break;
    case ';': tok->kind = ZJS_TOK_SEMI; break;
    case ',': tok->kind = ZJS_TOK_COMMA; break;
    case '.': tok->kind = ZJS_TOK_DOT; break;
    case ':': tok->kind = ZJS_TOK_COLON; break;
    case '?': tok->kind = ZJS_TOK_QUESTION; break;
    case '+':
        if (j->pos < j->src_len && j->src[j->pos] == '+') {
            j->pos++;
            tok->kind = ZJS_TOK_INC;
            tok->len = 2;
        } else if (j->pos < j->src_len && j->src[j->pos] == '=') {
            j->pos++;
            tok->kind = ZJS_TOK_PLUS_ASSIGN;
            tok->len = 2;
        } else {
            tok->kind = ZJS_TOK_PLUS;
        }
        break;
    case '-':
        if (j->pos < j->src_len && j->src[j->pos] == '-') {
            j->pos++;
            tok->kind = ZJS_TOK_DEC;
            tok->len = 2;
        } else if (j->pos < j->src_len && j->src[j->pos] == '=') {
            j->pos++;
            tok->kind = ZJS_TOK_MINUS_ASSIGN;
            tok->len = 2;
        } else {
            tok->kind = ZJS_TOK_MINUS;
        }
        break;
    case '*': tok->kind = ZJS_TOK_STAR; break;
    case '/': tok->kind = ZJS_TOK_SLASH; break;
    case '%': tok->kind = ZJS_TOK_MOD; break;
    case '=':
        if (j->pos < j->src_len && j->src[j->pos] == '=') {
            j->pos++;
            tok->kind = ZJS_TOK_EQ;
            tok->len = 2;
        } else {
            tok->kind = ZJS_TOK_ASSIGN;
        }
        break;
    case '!':
        if (j->pos < j->src_len && j->src[j->pos] == '=') {
            j->pos++;
            tok->kind = ZJS_TOK_NE;
            tok->len = 2;
        } else {
            tok->kind = ZJS_TOK_NOT;
        }
        break;
    case '<':
        if (j->pos < j->src_len && j->src[j->pos] == '=') {
            j->pos++;
            tok->kind = ZJS_TOK_LE;
            tok->len = 2;
        } else {
            tok->kind = ZJS_TOK_LT;
        }
        break;
    case '>':
        if (j->pos < j->src_len && j->src[j->pos] == '=') {
            j->pos++;
            tok->kind = ZJS_TOK_GE;
            tok->len = 2;
        } else {
            tok->kind = ZJS_TOK_GT;
        }
        break;
    case '&':
        if (j->pos < j->src_len && j->src[j->pos] == '&') {
            j->pos++;
            tok->kind = ZJS_TOK_AND;
            tok->len = 2;
            break;
        }
        tok->kind = ZJS_TOK_ERROR;
        break;
    case '|':
        if (j->pos < j->src_len && j->src[j->pos] == '|') {
            j->pos++;
            tok->kind = ZJS_TOK_OR;
            tok->len = 2;
            break;
        }
        tok->kind = ZJS_TOK_ERROR;
        break;
    default:
        tok->kind = ZJS_TOK_ERROR;
        break;
    }
    j->stats.lex_tokens++;
    return tok->kind == ZJS_TOK_ERROR ? -ZD_EINVAL : 0;
}

int zjs_peek(struct zjs *j, struct zjs_token *tok) {
    uint32_t save_pos, save_line, save_nc, save_nu;
    int r;

    if (!j || !tok)
        return -ZD_EINVAL;
    save_pos = j->pos;
    save_line = j->line;
    save_nc = j->str_count;
    save_nu = j->str_used;
    r = zjs_next(j, tok);
    j->pos = save_pos;
    j->line = save_line;
    j->str_count = save_nc;
    j->str_used = save_nu;
    return r;
}
