#include <zeroos/desktop/webdom.h>

/* Lenient HTML subset parser.  See webdom.h for the supported grammar. */

static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static int is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int is_digit(char c) {
    return c >= '0' && c <= '9';
}

static char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int is_name_char(char c) {
    return is_alpha(c) || is_digit(c) || c == '-' || c == '_' || c == ':';
}

static uint32_t cstr_len(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

/* Case-insensitive match of the name at src[pos..] against lowercase `name`
 * followed by a non-name character. */
static int match_name_ci(const char *src, uint32_t len, uint32_t pos, const char *name) {
    uint32_t i = 0;
    while (name[i]) {
        if (pos + i >= len || to_lower(src[pos + i]) != name[i]) return 0;
        ++i;
    }
    return pos + i >= len || !is_name_char(src[pos + i]);
}

int wd_is_void(const char *tag) {
    static const char *const names[] = {
        "area", "base", "br", "col", "embed", "hr", "img", "input", "link",
        "meta", "param", "source", "track", "wbr"
    };
    uint32_t i;
    for (i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (streq(tag, names[i])) return 1;
    return 0;
}

static int is_raw_text(const char *tag) {
    return streq(tag, "script") || streq(tag, "style");
}

void wd_init(struct wd_doc *d) {
    zd_memset(d, 0, sizeof *d);
    d->count = 1;
    d->nodes[0].kind = WD_ELEMENT;
    d->nodes[0].parent = WD_NONE;
    d->nodes[0].first_child = WD_NONE;
    d->nodes[0].last_child = WD_NONE;
    d->nodes[0].next = WD_NONE;
    zd_memcpy(d->nodes[0].tag, "#document", 10);
}

/* Appends a node under parent.  Returns its index or a negative error. */
static int32_t add_node(struct wd_doc *d, int32_t parent, uint8_t kind) {
    struct wd_node *n;
    struct wd_node *p = &d->nodes[parent];
    int32_t idx;
    if (d->count >= WD_NODES) return -ZD_ENOSPC;
    idx = (int32_t)d->count++;
    n = &d->nodes[idx];
    zd_memset(n, 0, sizeof *n);
    n->kind = kind;
    n->parent = parent;
    n->first_child = WD_NONE;
    n->last_child = WD_NONE;
    n->next = WD_NONE;
    if (p->last_child == WD_NONE) p->first_child = idx;
    else d->nodes[p->last_child].next = idx;
    p->last_child = idx;
    return idx;
}

/* Decodes the supported entities from src into out.  Returns the number of
 * bytes written, or -ZD_EOVERFLOW if out (cap bytes) is too small. */
static int decode(const char *src, uint32_t len, char *out, uint32_t cap) {
    static const struct { const char *name; char ch; } ents[] = {
        { "amp;", '&' }, { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' },
        { "apos;", '\'' }, { "#39;", '\'' }
    };
    uint32_t i = 0, o = 0, k;
    while (i < len) {
        char c = src[i];
        int matched = 0;
        if (c == '&') {
            for (k = 0; k < sizeof ents / sizeof ents[0]; ++k) {
                uint32_t n = cstr_len(ents[k].name), j;
                if (i + 1 + n > len) continue;
                for (j = 0; j < n && src[i + 1 + j] == ents[k].name[j]; ++j) { }
                if (j == n) {
                    if (o >= cap) return -ZD_EOVERFLOW;
                    out[o++] = ents[k].ch;
                    i += n + 1;
                    matched = 1;
                    break;
                }
            }
        }
        if (!matched) {
            if (o >= cap) return -ZD_EOVERFLOW;
            out[o++] = c;
            ++i;
        }
    }
    return (int)o;
}

/* Appends decoded text to the doc's text pool and returns its offset/length
 * through the out parameters. */
static int store_text(struct wd_doc *d, const char *src, uint32_t len, uint32_t *off,
                      uint32_t *out_len) {
    int n;
    if (d->text_used > WD_TEXT_MAX) return -ZD_EOVERFLOW;
    n = decode(src, len, d->text + d->text_used, WD_TEXT_MAX - d->text_used);
    if (n < 0) return -ZD_EOVERFLOW;
    *off = d->text_used;
    *out_len = (uint32_t)n;
    d->text_used += (uint32_t)n;
    return 0;
}

static int add_text(struct wd_doc *d, int32_t parent, const char *src, uint32_t len) {
    int32_t idx;
    uint32_t off, n;
    int rc;
    if (len == 0) return 0;
    rc = store_text(d, src, len, &off, &n);
    if (rc != 0) return rc;
    idx = add_node(d, parent, WD_TEXT);
    if (idx < 0) return idx;
    d->nodes[idx].text_off = off;
    d->nodes[idx].text_len = n;
    return 0;
}

/* Stores a NUL-terminated attribute value in the text pool. */
static int store_attr(struct wd_doc *d, int32_t node, const char *name, uint32_t nlen,
                      const char *val, uint32_t vlen) {
    struct wd_node *n = &d->nodes[node];
    struct wd_attr *a;
    uint32_t off, dl;
    int rc;
    if (nlen == 0 || nlen >= WD_ATTR_NAME_MAX) return -ZD_EOVERFLOW;
    if (n->nattrs >= WD_ATTRS) return -ZD_EOVERFLOW;
    rc = store_text(d, val, vlen, &off, &dl);
    if (rc != 0) return rc;
    if (d->text_used >= WD_TEXT_MAX) return -ZD_EOVERFLOW;
    d->text[d->text_used++] = '\0';
    a = &n->attrs[n->nattrs++];
    zd_memset(a->name, 0, sizeof a->name);
    zd_memcpy(a->name, name, nlen);
    a->val_off = off;
    a->val_len = dl;
    return 0;
}

struct cursor {
    const char *src;
    uint32_t len;
    uint32_t pos;
};

/* Finds the end tag "</tag" (case-insensitive) at or after from.  Returns its
 * position, or len when absent. */
static uint32_t find_end_tag(const struct cursor *c, uint32_t from, const char *tag) {
    uint32_t p = from;
    while (p + 1 < c->len) {
        if (c->src[p] == '<' && c->src[p + 1] == '/' && match_name_ci(c->src, c->len, p + 2, tag))
            return p;
        ++p;
    }
    return c->len;
}

/* Parses one start tag at c->pos (which points at '<').  Creates the element
 * under parent and pushes it on the open stack unless it is void or
 * self-closing.  Raw-text elements consume their content and end tag. */
static int open_tag(struct wd_doc *d, struct cursor *c, int32_t *stack, uint32_t *sp) {
    char tag[WD_TAG_MAX];
    uint32_t tl = 0;
    int32_t node;
    int self_close = 0;
    const char *s = c->src;
    uint32_t p = c->pos + 1;

    while (p < c->len && is_name_char(s[p])) {
        if (tl + 1 >= WD_TAG_MAX) return -ZD_EOVERFLOW;
        tag[tl++] = to_lower(s[p++]);
    }
    tag[tl] = '\0';

    node = add_node(d, stack[*sp - 1], WD_ELEMENT);
    if (node < 0) return node;
    zd_memcpy(d->nodes[node].tag, tag, tl + 1);

    for (;;) {
        char name[WD_ATTR_NAME_MAX];
        uint32_t nl = 0, vs = 0, ve = 0;
        int rc;
        while (p < c->len && is_space(s[p])) ++p;
        if (p >= c->len) break;
        if (s[p] == '>') { ++p; break; }
        if (s[p] == '/' && p + 1 < c->len && s[p + 1] == '>') { self_close = 1; p += 2; break; }
        if (!is_name_char(s[p])) { ++p; continue; }   /* junk byte: skip */
        while (p < c->len && is_name_char(s[p])) {
            if (nl + 1 >= WD_ATTR_NAME_MAX) return -ZD_EOVERFLOW;
            name[nl++] = to_lower(s[p++]);
        }
        name[nl] = '\0';
        while (p < c->len && is_space(s[p])) ++p;
        vs = ve = 0;
        if (p < c->len && s[p] == '=') {
            ++p;
            while (p < c->len && is_space(s[p])) ++p;
            if (p < c->len && (s[p] == '"' || s[p] == '\'')) {
                char q = s[p++];
                vs = p;
                while (p < c->len && s[p] != q) ++p;
                ve = p;
                if (p < c->len) ++p;
            } else {
                vs = p;
                while (p < c->len && !is_space(s[p]) && s[p] != '>') ++p;
                ve = p;
            }
        }
        rc = store_attr(d, node, name, nl, s + vs, ve - vs);
        if (rc != 0) return rc;
    }
    c->pos = p;

    if (self_close || wd_is_void(tag)) return 0;
    if (is_raw_text(tag)) {
        uint32_t end = find_end_tag(c, p, tag);
        int rc = add_text(d, node, s + p, end - p);
        if (rc != 0) return rc;
        p = end;
        if (p < c->len) {
            while (p < c->len && s[p] != '>') ++p;
            if (p < c->len) ++p;
        }
        c->pos = p;
        return 0;
    }
    if (*sp >= WD_DEPTH) return -ZD_EOVERFLOW;
    stack[(*sp)++] = node;
    return 0;
}

/* Handles an end tag at c->pos (pointing at "</").  Pops to the nearest open
 * element with that name; an end tag with no open match is ignored. */
static void close_tag(struct cursor *c, int32_t *stack, uint32_t *sp, struct wd_doc *d) {
    const char *s = c->src;
    uint32_t p = c->pos + 2, tl = 0, k;
    char tag[WD_TAG_MAX];
    while (p < c->len && is_name_char(s[p]) && tl + 1 < WD_TAG_MAX) tag[tl++] = to_lower(s[p++]);
    tag[tl] = '\0';
    while (p < c->len && s[p] != '>') ++p;
    if (p < c->len) ++p;
    c->pos = p;
    for (k = *sp; k > 1; --k) {
        if (streq(d->nodes[stack[k - 1]].tag, tag)) {
            *sp = k - 1;
            return;
        }
    }
}

int wd_parse(struct wd_doc *d, const char *src, uint32_t len) {
    struct cursor c;
    int32_t stack[WD_DEPTH];
    uint32_t sp = 1;
    if (!d || (!src && len)) return -ZD_EINVAL;
    wd_init(d);
    stack[0] = 0;
    c.src = src;
    c.len = len;
    c.pos = 0;

    while (c.pos < len) {
        const char *s = src;
        uint32_t p = c.pos;
        if (s[p] == '<' && p + 1 < len) {
            if (p + 3 < len && s[p + 1] == '!' && s[p + 2] == '-' && s[p + 3] == '-') {
                uint32_t q = p + 4;
                while (q + 2 < len && !(s[q] == '-' && s[q + 1] == '-' && s[q + 2] == '>')) ++q;
                c.pos = (q + 2 < len) ? q + 3 : len;
                continue;
            }
            if (s[p + 1] == '!' || s[p + 1] == '?') {
                while (p < len && s[p] != '>') ++p;
                c.pos = (p < len) ? p + 1 : len;
                continue;
            }
            if (s[p + 1] == '/' && p + 2 < len && is_alpha(s[p + 2])) {
                close_tag(&c, stack, &sp, d);
                continue;
            }
            if (is_alpha(s[p + 1])) {
                int rc = open_tag(d, &c, stack, &sp);
                if (rc != 0) return rc;
                continue;
            }
        }
        /* text run: at least one byte, then up to the next '<' */
        {
            uint32_t start = p;
            ++p;
            while (p < len && s[p] != '<') ++p;
            if (add_text(d, stack[sp - 1], s + start, p - start) != 0) return -ZD_EOVERFLOW;
            c.pos = p;
        }
    }
    return 0;
}

int32_t wd_find_tag(const struct wd_doc *d, const char *tag) {
    uint32_t i;
    for (i = 0; i < d->count; ++i)
        if (d->nodes[i].kind == WD_ELEMENT && streq(d->nodes[i].tag, tag)) return (int32_t)i;
    return WD_NONE;
}

const char *wd_attr(const struct wd_doc *d, int32_t node, const char *name) {
    const struct wd_node *n;
    uint32_t i;
    if (node < 0 || (uint32_t)node >= d->count) return NULL;
    n = &d->nodes[node];
    for (i = 0; i < n->nattrs; ++i)
        if (streq(n->attrs[i].name, name)) return d->text + n->attrs[i].val_off;
    return NULL;
}

int32_t wd_find_id(const struct wd_doc *d, const char *id) {
    uint32_t i;
    for (i = 0; i < d->count; ++i) {
        const char *v;
        if (d->nodes[i].kind != WD_ELEMENT) continue;
        v = wd_attr(d, (int32_t)i, "id");
        if (v && streq(v, id)) return (int32_t)i;
    }
    return WD_NONE;
}

static int collect(const struct wd_doc *d, int32_t node, char *out, uint32_t cap, uint32_t *o) {
    int32_t ch;
    const struct wd_node *n = &d->nodes[node];
    if (n->kind == WD_TEXT) {
        uint32_t i;
        for (i = 0; i < n->text_len; ++i) {
            if (*o + 1 >= cap) return -ZD_EOVERFLOW;
            out[(*o)++] = d->text[n->text_off + i];
        }
        return 0;
    }
    for (ch = n->first_child; ch != WD_NONE; ch = d->nodes[ch].next) {
        int rc = collect(d, ch, out, cap, o);
        if (rc != 0) return rc;
    }
    return 0;
}

int wd_text_content(const struct wd_doc *d, int32_t node, char *out, uint32_t cap) {
    uint32_t o = 0;
    int rc;
    if (!d || !out || cap == 0 || node < 0 || (uint32_t)node >= d->count) return -ZD_EINVAL;
    rc = collect(d, node, out, cap, &o);
    if (rc != 0) {
        out[0] = '\0';
        return rc;
    }
    out[o] = '\0';
    return (int)o;
}
