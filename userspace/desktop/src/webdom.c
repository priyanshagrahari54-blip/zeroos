/* ZBrowser HTML tokenizer + DOM.  See webdom.h.
 * Resumable token-granular parser: tag tokens rewind at budget edges,
 * text appends incrementally with the collapse state kept in the DOM. */
#include <zeroos/desktop/webdom.h>

static uint32_t d_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static char d_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int d_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int d_is_name(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ':';
}

static void d_copy_n(char *dst, uint32_t cap, const char *src, uint32_t n) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    while (i < n && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int d_eq_ci_n(const char *a, const char *b, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        if (!a[i] || d_lower(a[i]) != d_lower(b[i]))
            return 0;
    return 1;
}

/* ---- tag table ---- */

struct d_tag_info {
    const char *name;
    uint16_t tag;
    uint8_t flags;
};

static const struct d_tag_info d_tags[] = {
    {"html", ZD_TAG_HTML, ZD_WEBDOM_F_BLOCK},
    {"head", ZD_TAG_HEAD, ZD_WEBDOM_F_BLOCK},
    {"body", ZD_TAG_BODY, ZD_WEBDOM_F_BLOCK},
    {"title", ZD_TAG_TITLE, 0},
    {"h1", ZD_TAG_H1, ZD_WEBDOM_F_BLOCK | ZD_WEBDOM_F_HEADING},
    {"h2", ZD_TAG_H2, ZD_WEBDOM_F_BLOCK | ZD_WEBDOM_F_HEADING},
    {"h3", ZD_TAG_H3, ZD_WEBDOM_F_BLOCK | ZD_WEBDOM_F_HEADING},
    {"h4", ZD_TAG_H4, ZD_WEBDOM_F_BLOCK | ZD_WEBDOM_F_HEADING},
    {"h5", ZD_TAG_H5, ZD_WEBDOM_F_BLOCK | ZD_WEBDOM_F_HEADING},
    {"h6", ZD_TAG_H6, ZD_WEBDOM_F_BLOCK | ZD_WEBDOM_F_HEADING},
    {"p", ZD_TAG_P, ZD_WEBDOM_F_BLOCK},
    {"div", ZD_TAG_DIV, ZD_WEBDOM_F_BLOCK},
    {"span", ZD_TAG_SPAN, 0},
    {"a", ZD_TAG_A, 0},
    {"ul", ZD_TAG_UL, ZD_WEBDOM_F_BLOCK},
    {"ol", ZD_TAG_OL, ZD_WEBDOM_F_BLOCK},
    {"li", ZD_TAG_LI, ZD_WEBDOM_F_BLOCK},
    {"img", ZD_TAG_IMG, ZD_WEBDOM_F_VOID},
    {"br", ZD_TAG_BR, ZD_WEBDOM_F_VOID},
    {"hr", ZD_TAG_HR, ZD_WEBDOM_F_VOID | ZD_WEBDOM_F_BLOCK},
    {"b", ZD_TAG_B, 0},
    {"strong", ZD_TAG_STRONG, 0},
    {"i", ZD_TAG_I, 0},
    {"em", ZD_TAG_EM, 0},
    {"u", ZD_TAG_U, 0},
    {"code", ZD_TAG_CODE, 0},
    {"pre", ZD_TAG_PRE, ZD_WEBDOM_F_BLOCK},
    {"blockquote", ZD_TAG_BLOCKQUOTE, ZD_WEBDOM_F_BLOCK},
    {"nav", ZD_TAG_NAV, ZD_WEBDOM_F_BLOCK},
    {"header", ZD_TAG_HEADER, ZD_WEBDOM_F_BLOCK},
    {"footer", ZD_TAG_FOOTER, ZD_WEBDOM_F_BLOCK},
    {"section", ZD_TAG_SECTION, ZD_WEBDOM_F_BLOCK},
    {"article", ZD_TAG_ARTICLE, ZD_WEBDOM_F_BLOCK},
    {"aside", ZD_TAG_ASIDE, ZD_WEBDOM_F_BLOCK},
    {"form", ZD_TAG_FORM, ZD_WEBDOM_F_BLOCK},
    {"input", ZD_TAG_INPUT, ZD_WEBDOM_F_VOID},
    {"button", ZD_TAG_BUTTON, 0},
    {"label", ZD_TAG_LABEL, 0},
    {"dl", ZD_TAG_DL, ZD_WEBDOM_F_BLOCK},
    {"dt", ZD_TAG_DT, ZD_WEBDOM_F_BLOCK},
    {"dd", ZD_TAG_DD, ZD_WEBDOM_F_BLOCK},
    {"script", ZD_TAG_SCRIPT, ZD_WEBDOM_F_INERT},
    {"style", ZD_TAG_STYLE, ZD_WEBDOM_F_INERT},
    {"meta", ZD_TAG_META, ZD_WEBDOM_F_VOID},
    {"link", ZD_TAG_LINK, ZD_WEBDOM_F_VOID},
    {"canvas", ZD_TAG_CANVAS, ZD_WEBDOM_F_BLOCK},
    {"video", ZD_TAG_VIDEO, ZD_WEBDOM_F_BLOCK},
    {"audio", ZD_TAG_AUDIO, ZD_WEBDOM_F_BLOCK}
};

static const struct d_tag_info *d_tag_lookup(const char *name, uint32_t n) {
    uint32_t i;
    for (i = 0; i < ZD_ARRAY_COUNT(d_tags); ++i) {
        const char *t = d_tags[i].name;
        uint32_t j = 0;
        while (j < n && t[j] && d_lower(name[j]) == d_lower(t[j]))
            ++j;
        if (j == n && !t[j])
            return &d_tags[i];
    }
    return 0;
}

/* ---- entity decoding ---- */

struct d_entity {
    const char *name;
    const char *value;
};

static const struct d_entity d_entities[] = {
    {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""},
    {"apos", "'"}, {"nbsp", " "}
};

/* Decode one entity at s[0..n).  Writes bytes to out, sets consumed.
 * Returns decoded length, or -1 when not an entity. */
static int d_entity_decode(const char *s, uint32_t n, char *out,
                           uint32_t *consumed) {
    uint32_t i = 1;
    if (n < 2 || s[0] != '&')
        return -1;
    if (s[1] == '#') {
        uint32_t v = 0;
        int hex = 0;
        i = 2;
        if (i < n && (s[i] == 'x' || s[i] == 'X')) {
            hex = 1;
            ++i;
        }
        {
            uint32_t start = i;
            while (i < n) {
                char c = s[i];
                uint32_t d;
                if (c >= '0' && c <= '9')
                    d = (uint32_t)(c - '0');
                else if (hex && c >= 'a' && c <= 'f')
                    d = (uint32_t)(c - 'a' + 10);
                else if (hex && c >= 'A' && c <= 'F')
                    d = (uint32_t)(c - 'A' + 10);
                else
                    break;
                if (v > 0x10ffffu)
                    return -1;
                v = v * (hex ? 16u : 10u) + d;
                ++i;
            }
            if (i == start || i >= n || s[i] != ';')
                return -1;
        }
        ++i;
        *consumed = i;
        if (v < 0x80u) {
            out[0] = (char)v;
            return 1;
        }
        if (v < 0x800u) {
            out[0] = (char)(0xc0u | (v >> 6));
            out[1] = (char)(0x80u | (v & 0x3fu));
            return 2;
        }
        if (v < 0x10000u) {
            out[0] = (char)(0xe0u | (v >> 12));
            out[1] = (char)(0x80u | ((v >> 6) & 0x3fu));
            out[2] = (char)(0x80u | (v & 0x3fu));
            return 3;
        }
        out[0] = (char)(0xf0u | (v >> 18));
        out[1] = (char)(0x80u | ((v >> 12) & 0x3fu));
        out[2] = (char)(0x80u | ((v >> 6) & 0x3fu));
        out[3] = (char)(0x80u | (v & 0x3fu));
        return 4;
    }
    {
        uint32_t e;
        for (e = 0; e < ZD_ARRAY_COUNT(d_entities); ++e) {
            uint32_t k = 0;
            while (k < 4 && i + k < n && s[i + k] &&
                   d_entities[e].name[k] &&
                   d_lower(s[i + k]) == d_lower(d_entities[e].name[k]))
                ++k;
            if (!d_entities[e].name[k] && i + k < n && s[i + k] == ';') {
                *consumed = i + k + 1;
                out[0] = d_entities[e].value[0];
                return 1;
            }
        }
    }
    return -1;
}

/* ---- DOM construction ---- */

static uint16_t d_node_new(struct zd_webdom *d, uint8_t kind, uint16_t tag,
                           uint16_t parent, uint8_t flags) {
    struct zd_webdom_node *n;
    if (d->node_count >= ZD_WEBDOM_NODES) {
        d->stats.truncated++;
        return ZD_WEBDOM_NIL;
    }
    n = &d->nodes[d->node_count];
    zd_memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->tag = tag;
    n->flags = flags;
    n->parent = parent;
    n->first_child = n->last_child = n->next = ZD_WEBDOM_NIL;
    n->attr_first = ZD_WEBDOM_NIL;
    if (parent != ZD_WEBDOM_NIL) {
        struct zd_webdom_node *p = &d->nodes[parent];
        if (p->first_child == ZD_WEBDOM_NIL) {
            p->first_child = d->node_count;
        } else {
            struct zd_webdom_node *sib = &d->nodes[p->last_child];
            sib->next = d->node_count;
        }
        p->last_child = d->node_count;
    }
    d->node_count++;
    d->stats.nodes_used = d->node_count;
    return (uint16_t)(d->node_count - 1);
}

static int d_text_append(struct zd_webdom *d, const char *s, uint32_t n,
                         uint16_t parent, int verbatim) {
    struct zd_webdom_node *p;
    uint32_t i;

    if (!n)
        return 0;
    if (parent == ZD_WEBDOM_NIL)
        return 0;
    p = &d->nodes[parent];
    /* extend an existing text child when possible */
    if (p->last_child != ZD_WEBDOM_NIL) {
        struct zd_webdom_node *last = &d->nodes[p->last_child];
        if (last->kind == ZD_WEBDOM_TEXT &&
            last->text_off + last->text_len == d->text_len)
            p = last; /* append in place */
        else
            p = 0;
    } else {
        p = 0;
    }
    if (!p) {
        uint16_t idx = d_node_new(d, ZD_WEBDOM_TEXT, ZD_TAG_UNKNOWN,
                                  parent, 0);
        if (idx == ZD_WEBDOM_NIL)
            return -ZD_ENOSPC;
        p = &d->nodes[idx];
        p->text_off = d->text_len;
        p->text_len = 0;
    }
    for (i = 0; i < n; ++i) {
        char c = s[i];
        if (!verbatim && d_is_ws(c)) {
            d->ws_pending = 1;
            continue;
        }
        if (d->ws_pending) {
            d->ws_pending = 0;
            if (p->text_len) {
                if (d->text_len >= ZD_WEBDOM_TEXT_CAP)
                    goto full;
                d->text[d->text_len++] = ' ';
                p->text_len++;
            }
        }
        if (d->text_len >= ZD_WEBDOM_TEXT_CAP)
            goto full;
        d->text[d->text_len++] = c;
        p->text_len++;
    }
    d->stats.text_used = d->text_len;
    return 0;
full:
    d->stats.text_used = d->text_len;
    d->stats.truncated++;
    return -ZD_ENOSPC;
}

/* URL-value safety: reject scheme smuggling. */
static int d_value_unsafe(const char *v) {
    uint32_t i = 0;
    while (v[i] && d_is_ws(v[i]))
        ++i;
    /* strip control characters that browsers ignore */
    while (v[i] == '\t' || v[i] == '\n' || v[i] == '\r')
        ++i;
    if (d_eq_ci_n(v + i, "javascript:", 11) ||
        d_eq_ci_n(v + i, "vbscript:", 9) ||
        d_eq_ci_n(v + i, "data:", 5) ||
        d_eq_ci_n(v + i, "file:", 5))
        return 1;
    return 0;
}

static void d_attr_add(struct zd_webdom *d, uint16_t node,
                       const char *name, uint32_t name_len,
                       const char *value, uint32_t value_len) {
    struct zd_webdom_attr *a;
    struct zd_webdom_node *n;
    uint16_t idx;

    /* security: drop event handlers; inline style is KEPT for the CSS
     * engine (zcss parses a safe property subset — colours/sizes only,
     * never URLs or expressions) */
    if (name_len >= 2 && d_lower(name[0]) == 'o' && d_lower(name[1]) == 'n') {
        d->stats.dropped_attrs++;
        return;
    }
    if (name_len == 5 && d_eq_ci_n(name, "style", 5) && 0) {
        d->stats.dropped_attrs++;
        return;
    }
    /* URL attributes: scheme policy */
    if ((name_len == 4 && d_eq_ci_n(name, "href", 4)) ||
        (name_len == 3 && d_eq_ci_n(name, "src", 3)) ||
        (name_len == 6 && d_eq_ci_n(name, "action", 6)) ||
        (name_len == 10 && d_eq_ci_n(name, "formaction", 10))) {
        char probe[ZD_WEBDOM_ATTR_VALUE];
        d_copy_n(probe, sizeof(probe), value, value_len);
        if (d_value_unsafe(probe)) {
            d->stats.dropped_attrs++;
            return;
        }
    }
    if (d->attr_count >= ZD_WEBDOM_ATTRS) {
        d->stats.dropped_attrs++;
        return;
    }
    idx = d->attr_count++;
    a = &d->attrs[idx];
    a->next = ZD_WEBDOM_NIL;
    d_copy_n(a->name, ZD_WEBDOM_ATTR_NAME, name, name_len);
    d_copy_n(a->value, ZD_WEBDOM_ATTR_VALUE, value, value_len);
    n = &d->nodes[node];
    if (n->attr_first == ZD_WEBDOM_NIL) {
        n->attr_first = idx;
    } else {
        struct zd_webdom_attr *tail = &d->attrs[n->attr_first];
        while (tail->next != ZD_WEBDOM_NIL)
            tail = &d->attrs[tail->next];
        tail->next = idx;
    }
    d->stats.attrs_used = d->attr_count;
}

static int d_in_pre(struct zd_webdom *d) {
    uint32_t i;
    for (i = 0; i < d->stack_len; ++i)
        if (d->nodes[d->stack[i]].tag == ZD_TAG_PRE)
            return 1;
    return 0;
}

static void d_pop(struct zd_webdom *d) {
    if (d->stack_len > 1)
        d->stack_len--;
}

static void d_pop_to(struct zd_webdom *d, uint16_t tag) {
    uint32_t i = d->stack_len;
    while (i > 1) {
        if (d->nodes[d->stack[i - 1]].tag == tag) {
            d->stack_len = (uint8_t)(i - 1);
            return;
        }
        --i;
    }
}

/* Auto-close: a new block-level element closes these. */
static void d_autoclose(struct zd_webdom *d, uint16_t tag) {
    switch (tag) {
    case ZD_TAG_P:
        d_pop_to(d, ZD_TAG_P);
        break;
    case ZD_TAG_LI:
        d_pop_to(d, ZD_TAG_LI);
        break;
    case ZD_TAG_DT:
    case ZD_TAG_DD:
        d_pop_to(d, ZD_TAG_DT);
        d_pop_to(d, ZD_TAG_DD);
        break;
    case ZD_TAG_H1:
    case ZD_TAG_H2:
    case ZD_TAG_H3:
    case ZD_TAG_H4:
    case ZD_TAG_H5:
    case ZD_TAG_H6:
        d_pop_to(d, ZD_TAG_H1);
        d_pop_to(d, ZD_TAG_H2);
        d_pop_to(d, ZD_TAG_H3);
        d_pop_to(d, ZD_TAG_H4);
        d_pop_to(d, ZD_TAG_H5);
        d_pop_to(d, ZD_TAG_H6);
        break;
    case ZD_TAG_A:
        d_pop_to(d, ZD_TAG_A);
        break;
    default:
        break;
    }
}

/* ---- lifecycle ---- */

void zd_webdom_init(struct zd_webdom *d) {
    if (!d)
        return;
    zd_webdom_reset(d);
}

void zd_webdom_reset(struct zd_webdom *d) {
    if (!d)
        return;
    zd_memset(d, 0, sizeof(*d));
    /* root node */
    d->node_count = 1;
    d->nodes[0].kind = ZD_WEBDOM_ROOT;
    d->nodes[0].parent = ZD_WEBDOM_NIL;
    d->nodes[0].first_child = d->nodes[0].last_child =
        d->nodes[0].next = ZD_WEBDOM_NIL;
    d->nodes[0].attr_first = ZD_WEBDOM_NIL;
    d->stack[0] = 0;
    d->stack_len = 1;
    d->state = ZD_WEBDOM_PARSING;
}

uint32_t zd_webdom_progress(const struct zd_webdom *d) {
    return d ? d->pos : 0;
}

const struct zd_webdom_node *zd_webdom_node(const struct zd_webdom *d,
                                           uint16_t index) {
    if (!d || index >= d->node_count)
        return 0;
    return &d->nodes[index];
}

uint16_t zd_webdom_root(const struct zd_webdom *d) {
    (void)d;
    return 0;
}

int zd_webdom_attr_get(const struct zd_webdom *d, uint16_t node,
                       const char *name, const char **value_out) {
    const struct zd_webdom_node *n;
    uint16_t a;
    uint32_t nl;

    if (value_out)
        *value_out = 0;
    if (!d || !name || node >= d->node_count)
        return -ZD_EINVAL;
    n = &d->nodes[node];
    if (n->kind != ZD_WEBDOM_ELEMENT)
        return -ZD_ENOENT;
    nl = d_len(name);
    a = n->attr_first;
    while (a != ZD_WEBDOM_NIL) {
        const struct zd_webdom_attr *at = &d->attrs[a];
        if (d_len(at->name) == nl && d_eq_ci_n(at->name, name, nl)) {
            if (value_out)
                *value_out = at->value;
            return 0;
        }
        a = at->next;
    }
    return -ZD_ENOENT;
}

const char *zd_webdom_text(const struct zd_webdom *d,
                           const struct zd_webdom_node *node,
                           uint32_t *len_out) {
    if (len_out)
        *len_out = 0;
    if (!d || !node || node->kind != ZD_WEBDOM_TEXT)
        return "";
    if (len_out)
        *len_out = node->text_len;
    return d->text + node->text_off;
}

int zd_webdom_title(const struct zd_webdom *d, char *out, uint32_t cap) {
    uint16_t i;
    uint32_t o = 0;

    if (!d || !out || !cap)
        return -ZD_EINVAL;
    out[0] = 0;
    for (i = 0; i < d->node_count; ++i) {
        if (d->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
            d->nodes[i].tag == ZD_TAG_TITLE) {
            uint16_t c = d->nodes[i].first_child;
            while (c != ZD_WEBDOM_NIL) {
                const struct zd_webdom_node *cn = &d->nodes[c];
                if (cn->kind == ZD_WEBDOM_TEXT) {
                    uint32_t k;
                    for (k = 0; k < cn->text_len && o + 1 < cap; ++k)
                        out[o++] = d->text[cn->text_off + k];
                }
                c = cn->next;
            }
            out[o] = 0;
            return 0;
        }
    }
    return -ZD_ENOENT;
}

uint32_t zd_webdom_link_count(const struct zd_webdom *d) {
    uint16_t i;
    uint32_t count = 0;
    if (!d)
        return 0;
    for (i = 0; i < d->node_count; ++i) {
        const struct zd_webdom_node *n = &d->nodes[i];
        const char *v;
        if (n->kind != ZD_WEBDOM_ELEMENT)
            continue;
        if (n->tag == ZD_TAG_A &&
            zd_webdom_attr_get(d, i, "href", &v) == 0)
            ++count;
        else if (n->tag == ZD_TAG_IMG &&
                 zd_webdom_attr_get(d, i, "src", &v) == 0)
            ++count;
    }
    return count;
}

uint16_t zd_webdom_link_at(const struct zd_webdom *d, uint32_t index) {
    uint16_t i;
    uint32_t count = 0;
    if (!d)
        return ZD_WEBDOM_NIL;
    for (i = 0; i < d->node_count; ++i) {
        const struct zd_webdom_node *n = &d->nodes[i];
        const char *v;
        if (n->kind != ZD_WEBDOM_ELEMENT)
            continue;
        if ((n->tag == ZD_TAG_A &&
             zd_webdom_attr_get(d, i, "href", &v) == 0) ||
            (n->tag == ZD_TAG_IMG &&
             zd_webdom_attr_get(d, i, "src", &v) == 0)) {
            if (count == index)
                return i;
            ++count;
        }
    }
    return ZD_WEBDOM_NIL;
}

uint32_t zd_webdom_memory_used(const struct zd_webdom *d) {
    if (!d)
        return 0;
    return (uint32_t)d->node_count * (uint32_t)sizeof(struct zd_webdom_node) +
           d->text_len +
           (uint32_t)d->attr_count * (uint32_t)sizeof(struct zd_webdom_attr);
}

/* ---- the parser ---- */

/* Append raw text (rawtext mode: no collapse, no entities). */
static int d_raw_append(struct zd_webdom *d, const char *s, uint32_t n,
                        uint16_t parent) {
    struct zd_webdom_node *p;
    uint32_t i;
    uint16_t idx;

    if (!n || parent == ZD_WEBDOM_NIL)
        return 0;
    idx = ZD_WEBDOM_NIL;
    if (d->nodes[parent].last_child != ZD_WEBDOM_NIL) {
        struct zd_webdom_node *last = &d->nodes[d->nodes[parent].last_child];
        if (last->kind == ZD_WEBDOM_TEXT &&
            last->text_off + last->text_len == d->text_len)
            idx = d->nodes[parent].last_child;
    }
    if (idx == ZD_WEBDOM_NIL) {
        idx = d_node_new(d, ZD_WEBDOM_TEXT, ZD_TAG_UNKNOWN, parent, 0);
        if (idx == ZD_WEBDOM_NIL)
            return -ZD_ENOSPC;
        d->nodes[idx].text_off = d->text_len;
        d->nodes[idx].text_len = 0;
    }
    p = &d->nodes[idx];
    for (i = 0; i < n; ++i) {
        if (d->text_len >= ZD_WEBDOM_TEXT_CAP) {
            d->stats.truncated++;
            return -ZD_ENOSPC;
        }
        d->text[d->text_len++] = s[i];
        p->text_len++;
    }
    d->stats.text_used = d->text_len;
    return 0;
}

/* Find ci "</tag" + optional ws + ">" starting at from.  Returns the
 * offset of '<' or -1.  close_end_out = offset past '>'. */
static int d_find_close(const char *html, uint32_t len, uint32_t from,
                        const char *tag, uint32_t *close_end_out) {
    uint32_t i = from;
    uint32_t tl = d_len(tag);

    while (i + tl + 2 < len) {
        if (html[i] == '<' && html[i + 1] == '/') {
            uint32_t j = i + 2, k = 0;
            while (k < tl && j < len && d_lower(html[j]) == d_lower(tag[k])) {
                ++j;
                ++k;
            }
            if (k == tl) {
                while (j < len && d_is_ws(html[j]))
                    ++j;
                if (j < len && html[j] == '>') {
                    *close_end_out = j + 1;
                    return (int)i;
                }
            }
        }
        ++i;
    }
    return -1;
}

int zd_webdom_parse(struct zd_webdom *d, const char *html, uint32_t len,
                    uint32_t budget) {
    uint32_t used = 0;

    if (!d || (!html && len))
        return -ZD_EINVAL;
    if (d->state == ZD_WEBDOM_DONE)
        return 1;

    while (used < budget && d->pos < len) {
        if (d->raw_tag) {
            /* rawtext: script/style body, captured inert */
            const char *tag = d->raw_tag == ZD_TAG_SCRIPT ? "script"
                                                          : "style";
            uint32_t close_end = 0;
            int at = d_find_close(html, len, d->pos, tag, &close_end);
            uint32_t chunk_end = at >= 0 ? (uint32_t)at : len;
            uint32_t take = chunk_end - d->pos;

            if (take > budget - used)
                take = budget - used;
            if (take) {
                if (d_raw_append(d, html + d->pos, take,
                                 d->stack[d->stack_len - 1]) < 0)
                    return 0; /* pools full: stop, keep state */
                d->pos += take;
                used += take;
            }
            if (at >= 0 && d->pos == chunk_end) {
                /* consume the close tag and pop */
                d->pos = close_end;
                d->raw_tag = 0;
                d_pop(d);
            } else if (at < 0 && d->pos >= len) {
                d->raw_tag = 0;
                d_pop(d);
            }
            if (used >= budget)
                return 0;
            continue;
        }

        {
            /* find next '<' */
            uint32_t lt = d->pos;
            while (lt < len && html[lt] != '<')
                ++lt;

            if (lt > d->pos) {
                /* text run [pos, lt) */
                uint32_t chunk = lt - d->pos;
                int verbatim = d_in_pre(d);
                if (chunk > budget - used) {
                    chunk = budget - used;
                    /* never cut an entity in half */
                    if (d->pos + chunk < lt) {
                        uint32_t tail = chunk > 12 ? chunk - 12 : 0;
                        uint32_t k;
                        for (k = tail; k < chunk; ++k) {
                            if (html[d->pos + k] == '&') {
                                chunk = k;
                                break;
                            }
                        }
                        if (!chunk && budget - used < 16) {
                            /* not enough room for an entity: wait */
                            return 0;
                        }
                    }
                }
                if (!verbatim) {
                    /* decode entities into the arena */
                    uint32_t i = 0;
                    while (i < chunk) {
                        if (html[d->pos + i] == '&') {
                            char dec[4];
                            uint32_t consumed = 0;
                            int n = d_entity_decode(html + d->pos + i,
                                                    chunk - i, dec,
                                                    &consumed);
                            if (n > 0) {
                                d_text_append(d, dec, (uint32_t)n,
                                              d->stack[d->stack_len - 1], 1);
                                d->stats.entities++;
                                i += consumed;
                                continue;
                            }
                        }
                        d_text_append(d, html + d->pos + i, 1,
                                      d->stack[d->stack_len - 1], 0);
                        ++i;
                    }
                } else {
                    d_text_append(d, html + d->pos, chunk,
                                  d->stack[d->stack_len - 1], 1);
                }
                d->pos += chunk;
                used += chunk;
                if (used >= budget && d->pos < lt)
                    return 0;
                if (used >= budget)
                    return 0;
                continue;
            }

            /* d->pos points at '<' (or lt == len: done) */
            if (lt >= len) {
                d->pos = len;
                break;
            }

            /* token scan: '<' ... '>' */
            {
                uint32_t gt = lt + 1;
                while (gt < len && html[gt] != '>')
                    ++gt;
                if (gt >= len) {
                    /* malformed tail: drop it */
                    d->pos = len;
                    break;
                }
                if ((gt - lt) + 1 > budget - used && used > 0) {
                    /* finish the current slice; next call takes the tag */
                    return 0;
                }

                if (html[lt + 1] == '!' || html[lt + 1] == '?') {
                    /* comment / doctype / PI: skipped (comment may span) */
                    if (lt + 4 <= len && html[lt + 1] == '!' &&
                        html[lt + 2] == '-' && html[lt + 3] == '-') {
                        uint32_t k = lt + 4;
                        while (k + 2 < len &&
                               !(html[k] == '-' && html[k + 1] == '-' &&
                                 html[k + 2] == '>'))
                            ++k;
                        if (k + 2 < len) {
                            used += (k + 3 - lt) > budget - used
                                        ? budget - used
                                        : k + 3 - lt;
                            d->pos = k + 3;
                        } else {
                            d->pos = len;
                        }
                    } else {
                        d->pos = gt + 1;
                    }
                    used += 1;
                    continue;
                }

                if (html[lt + 1] == '/') {
                    /* close tag */
                    uint32_t nstart = lt + 2, nend = nstart;
                    char name[ZD_WEBDOM_TAG_NAME];
                    while (nend < gt && d_is_name(html[nend]))
                        ++nend;
                    d_copy_n(name, sizeof(name), html + nstart, nend - nstart);
                    if (name[0]) {
                        const struct d_tag_info *info =
                            d_tag_lookup(name, d_len(name));
                        uint16_t tag = info ? info->tag : ZD_TAG_UNKNOWN;
                        if (tag == ZD_TAG_SCRIPT || tag == ZD_TAG_STYLE)
                            d->raw_tag = 0;
                        if (tag != ZD_TAG_UNKNOWN)
                            d_pop_to(d, tag);
                        else
                            d_pop(d);
                    }
                    d->pos = gt + 1;
                    used += gt + 1 - lt;
                    continue;
                }

                /* open tag */
                {
                    uint32_t nstart = lt + 1, nend = nstart;
                    char name[ZD_WEBDOM_TAG_NAME];
                    const struct d_tag_info *info;
                    uint16_t tag, node;
                    uint8_t flags;
                    int self_close = 0;

                    while (nend < gt && d_is_name(html[nend]))
                        ++nend;
                    d_copy_n(name, sizeof(name), html + nstart, nend - nstart);
                    if (!name[0]) {
                        d->pos = gt + 1;
                        used += gt + 1 - lt;
                        continue;
                    }
                    info = d_tag_lookup(name, d_len(name));
                    tag = info ? info->tag : ZD_TAG_UNKNOWN;
                    flags = info ? info->flags : 0;
                    if (html[gt - 1] == '/')
                        self_close = 1;

                    if (tag == ZD_TAG_HTML || tag == ZD_TAG_HEAD ||
                        tag == ZD_TAG_BODY) {
                        /* container noise: no node, keep parsing */
                        d->pos = gt + 1;
                        used += gt + 1 - lt;
                        continue;
                    }

                    d_autoclose(d, tag);
                    if (d->stack_len >= ZD_WEBDOM_DEPTH) {
                        d->stats.depth_rejects++;
                        d->pos = gt + 1;
                        used += gt + 1 - lt;
                        continue;
                    }
                    node = d_node_new(d, ZD_WEBDOM_ELEMENT, tag,
                                      d->stack[d->stack_len - 1], flags);
                    if (node == ZD_WEBDOM_NIL) {
                        d->pos = gt + 1;
                        used += gt + 1 - lt;
                        continue;
                    }

                    /* attributes */
                    {
                        uint32_t i = nend;
                        while (i < gt) {
                            char aname[ZD_WEBDOM_ATTR_NAME];
                            uint32_t astart, aend;
                            while (i < gt && (d_is_ws(html[i]) ||
                                              html[i] == '/'))
                                ++i;
                            if (i >= gt)
                                break;
                            astart = i;
                            while (i < gt && d_is_name(html[i]))
                                ++i;
                            aend = i;
                            if (aend == astart) {
                                ++i;
                                continue;
                            }
                            d_copy_n(aname, sizeof(aname), html + astart,
                                     aend - astart);
                            /* value */
                            {
                                char aval[ZD_WEBDOM_ATTR_VALUE];
                                uint32_t vlen = 0;
                                while (i < gt && d_is_ws(html[i]))
                                    ++i;
                                if (i < gt && html[i] == '=') {
                                    ++i;
                                    while (i < gt && d_is_ws(html[i]))
                                        ++i;
                                    if (i < gt &&
                                        (html[i] == '"' || html[i] == '\'')) {
                                        char q = html[i++];
                                        while (i < gt && html[i] != q) {
                                            if (vlen + 1 < sizeof(aval))
                                                aval[vlen++] = html[i];
                                            ++i;
                                        }
                                        if (i < gt)
                                            ++i;
                                    } else {
                                        while (i < gt && !d_is_ws(html[i]) &&
                                               html[i] != '/') {
                                            if (vlen + 1 < sizeof(aval))
                                                aval[vlen++] = html[i];
                                            ++i;
                                        }
                                    }
                                }
                                aval[vlen] = 0;
                                d_attr_add(d, node, aname, d_len(aname),
                                           aval, vlen);
                            }
                        }
                    }

                    if (self_close || (flags & ZD_WEBDOM_F_VOID)) {
                        /* void: no push */
                    } else {
                        d->stack[d->stack_len++] = node;
                        if (tag == ZD_TAG_SCRIPT || tag == ZD_TAG_STYLE)
                            d->raw_tag = (uint8_t)tag;
                    }
                    d->pos = gt + 1;
                    used += gt + 1 - lt;
                }
            }
        }
    }

    if (d->pos >= len) {
        d->state = ZD_WEBDOM_DONE;
        return 1;
    }
    return 0;
}
