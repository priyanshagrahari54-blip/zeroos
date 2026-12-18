/* HTML engine implementation — see html.h for the contract. */
#include <zeroos/desktop/html.h>

/* --- small helpers --------------------------------------------------- */

static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int str_eq(const char *a, const char *b) {
    while (*a && *b && *a == *b) {
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}

static int name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

/* Elements that never take children: the tree builder must not stack
 * them or every following sibling would nest forever. */
static int is_void(const char *name, uint32_t len) {
    static const char *const voids[] = {
        "area", "base", "br", "col", "embed", "hr", "img", "input",
        "link", "meta", "param", "source", "track", "wbr"
    };
    uint32_t i, j;

    for (i = 0; i < sizeof(voids) / sizeof(voids[0]); ++i) {
        const char *v = voids[i];
        for (j = 0; v[j] && j < len; ++j)
            if (v[j] != name[j])
                break;
        if (!v[j] && j == len)
            return 1;
    }
    return 0;
}

static int is_block(const char *name) {
    static const char *const blocks[] = {
        "html", "body", "div", "p", "h1", "h2", "h3", "h4", "h5", "h6",
        "ul", "ol", "li", "section", "article", "header", "footer",
        "main", "aside", "blockquote", "pre", "form", "table", "tr",
        "td", "th", "caption", "nav", "figure"
    };
    uint32_t i;

    for (i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i)
        if (str_eq(name, blocks[i]))
            return 1;
    return 0;
}

/* style="display:none" hides a subtree; tolerate whitespace around
 * the colon so both "display:none" and "display : none" count. */
static int ci_prefix(const char *s, const char *lit) {
    while (*lit) {
        char a = to_lower(*s), b = to_lower(*lit);
        if (!*s || a != b)
            return 0;
        ++s;
        ++lit;
    }
    return 1;
}

/* style="display:none" hides a subtree; tolerate whitespace around
 * the colon so both "display:none" and "display : none" count. */
static int style_hides(const char *style) {
    uint32_t i = 0;

    while (style[i]) {
        if (ci_prefix(style + i, "display")) {
            uint32_t k = i + 7;
            while (is_space(style[k]))
                ++k;
            if (style[k] == ':') {
                ++k;
                while (is_space(style[k]))
                    ++k;
                if (ci_prefix(style + k, "none")) {
                    char after = style[k + 4];
                    if (after == 0 || is_space(after) || after == ';' ||
                        after == '"')
                        return 1;
                }
            }
        }
        ++i;
    }
    return 0;
}

/* --- entity decoding ------------------------------------------------- */

/* Decode one entity at s[0]=='&'.  Returns bytes produced into out
 * (0 = not an entity, caller emits '&'), and *consumed covers the
 * whole "&...;" sequence when it was one.  ASCII-only engine: values
 * outside 0x20..0x7E decode to '?'. */
static uint32_t decode_entity(const char *s, uint32_t avail, char *out,
                              uint32_t *consumed) {
    uint32_t i;
    uint32_t value = 0;
    int numeric = 0, hex = 0;

    *consumed = 0;
    if (avail < 3 || s[0] != '&')
        return 0;
    for (i = 1; i < avail && i < 16 && s[i] != ';'; ++i) {
        if (s[i] == '&')
            return 0; /* second '&' before ';' : not an entity */
    }
    if (i >= avail || s[i] != ';' || i == 1)
        return 0; /* no terminator within the window */
    if (s[1] == '#') {
        numeric = 1;
        if (s[2] == 'x' || s[2] == 'X') {
            hex = 1;
            i = 3;
        } else {
            i = 2;
        }
    }
    /* named: keep i at the ';' the scan loop stopped on */
    if (numeric) {
        uint32_t digits = 0;
        for (; i < 16 && s[i] != ';'; ++i) {
            char c = s[i];
            uint32_t d;

            if (hex && c >= '0' && c <= '9')
                d = (uint32_t)(c - '0');
            else if (hex && c >= 'a' && c <= 'f')
                d = (uint32_t)(c - 'a' + 10);
            else if (hex && c >= 'A' && c <= 'F')
                d = (uint32_t)(c - 'A' + 10);
            else if (!hex && c >= '0' && c <= '9')
                d = (uint32_t)(c - '0');
            else
                return 0; /* malformed numeric entity: literal */
            value = value * (hex ? 16u : 10u) + d;
            if (value > 0x10FFFFu)
                return 0;
            ++digits;
        }
        if (digits == 0 || s[i] != ';')
            return 0;
        *consumed = i + 1;
        out[0] = (value >= 0x20 && value <= 0x7E) ? (char)value : '?';
        return 1;
    }
    /* named */
    {
        const char *p = s + 1;
        uint32_t n = i - 1; /* name length (i points at ';') */
        char c;

        if (n == 3 && p[0] == 'a' && p[1] == 'm' && p[2] == 'p')
            c = '&';
        else if (n == 2 && p[0] == 'l' && p[1] == 't')
            c = '<';
        else if (n == 2 && p[0] == 'g' && p[1] == 't')
            c = '>';
        else if (n == 4 && p[0] == 'q' && p[1] == 'u' && p[2] == 'o' &&
            p[3] == 't')
            c = '"';
        else if (n == 4 && p[0] == 'a' && p[1] == 'p' && p[2] == 'o' &&
            p[3] == 's')
            c = '\'';
        else if (n == 4 && p[0] == 'n' && p[1] == 'b' && p[2] == 's' &&
            p[3] == 'p')
            c = ' ';
        else
            return 0; /* unknown entity: literal */
        *consumed = i + 1;
        out[0] = c;
        return 1;
    }
}

/* --- document construction ------------------------------------------- */

static uint32_t alloc_node(struct zd_html_doc *doc, uint8_t type) {
    struct zd_html_node *n;

    if (doc->node_count >= ZD_HTML_MAX_NODES) {
        doc->stats.node_rejects++;
        return ZD_HTML_NONE;
    }
    n = &doc->nodes[doc->node_count];
    {
        uint32_t i;
        for (i = 0; i < sizeof(*n); ++i)
            ((uint8_t *)n)[i] = 0;
    }
    n->type = type;
    n->parent = ZD_HTML_NONE;
    n->first_child = ZD_HTML_NONE;
    n->next_sibling = ZD_HTML_NONE;
    return doc->node_count++;
}

static void append_child(struct zd_html_doc *doc, uint32_t parent,
                         uint32_t child) {
    struct zd_html_node *p = &doc->nodes[parent];
    uint32_t cur;

    doc->nodes[child].parent = parent;
    if (p->first_child == ZD_HTML_NONE) {
        p->first_child = child;
        return;
    }
    cur = p->first_child;
    while (doc->nodes[cur].next_sibling != ZD_HTML_NONE)
        cur = doc->nodes[cur].next_sibling;
    doc->nodes[cur].next_sibling = child;
}

static int append_text(struct zd_html_doc *doc, const char *bytes,
                       uint32_t len, uint32_t *off_out) {
    if (len == 0) {
        *off_out = 0;
        return 0;
    }
    if (doc->text_used > ZD_HTML_MAX_TEXT ||
        len > ZD_HTML_MAX_TEXT - doc->text_used) {
        doc->stats.text_rejects++;
        return -ZD_ENOSPC;
    }
    *off_out = doc->text_used;
    {
        uint32_t i;
        for (i = 0; i < len; ++i)
            doc->text[doc->text_used + i] = bytes[i];
    }
    doc->text_used += len;
    return 0;
}

/* Decode a raw run into out (cap bytes, NUL-terminated); returns the
 * produced length and, when entities were seen, bumps the counter. */
static uint32_t decode_run(const char *src, uint32_t len, char *out,
                           uint32_t cap, struct zd_html_stats *stats) {
    uint32_t i = 0, o = 0;

    while (i < len && o + 1 < cap) {
        if (src[i] == '&') {
            uint32_t consumed = 0;
            char ent[2];
            uint32_t n = decode_entity(src + i, len - i, ent, &consumed);

            if (n > 0) {
                out[o++] = ent[0];
                i += consumed;
                if (stats)
                    stats->entities_decoded++;
                continue;
            }
        }
        out[o++] = src[i++];
    }
    out[o] = 0;
    return o;
}

/* --- parser ----------------------------------------------------------- */

int zd_html_parse(struct zd_html_doc *doc, const char *html,
                  uint32_t len) {
    uint32_t stack[ZD_HTML_MAX_DEPTH + 1];
    uint32_t depth = 0;
    uint32_t i = 0;
    uint32_t k;
    int rc = 0;

    if (!doc || (!html && len))
        return -ZD_EINVAL;
    for (k = 0; k < sizeof(*doc); ++k)
        ((uint8_t *)doc)[k] = 0;
    doc->root = alloc_node(doc, ZD_HTML_DOCUMENT);
    if (doc->root == ZD_HTML_NONE)
        return -ZD_ENOSPC;
    stack[depth++] = doc->root;

    while (i < len) {
        if (html[i] == '<') {
            /* comment */
            if (len - i >= 4 && html[i + 1] == '!' && html[i + 2] == '-' &&
                html[i + 3] == '-') {
                uint32_t j = i + 4;
                while (j + 2 < len &&
                       !(html[j] == '-' && html[j + 1] == '-' &&
                         html[j + 2] == '>'))
                    ++j;
                if (j + 2 >= len) {
                    doc->stats.malformed++; /* unterminated comment */
                    i = len;
                    break;
                }
                {
                    uint32_t node = alloc_node(doc, ZD_HTML_COMMENT);
                    if (node == ZD_HTML_NONE) {
                        rc = -ZD_ENOSPC;
                        break;
                    }
                    append_child(doc, stack[depth - 1], node);
                    doc->stats.comments++;
                }
                i = j + 3;
                continue;
            }
            /* doctype / processing instruction: skipped, bounded */
            if (len - i >= 2 && (html[i + 1] == '!' || html[i + 1] == '?')) {
                uint32_t j = i + 1;
                while (j < len && html[j] != '>')
                    ++j;
                if (j >= len) {
                    doc->stats.malformed++;
                    i = len;
                    break;
                }
                if (!(len - i >= 9 &&
                      (html[i + 2] == 'D' || html[i + 2] == 'd')))
                    doc->stats.malformed++;
                i = j + 1;
                continue;
            }
            /* close tag */
            if (len - i >= 2 && html[i + 1] == '/') {
                uint32_t j = i + 2;
                char name[ZD_HTML_NAME];
                uint32_t nlen = 0;

                while (j < len && !is_space(html[j]) && html[j] != '>') {
                    if (nlen + 1 < sizeof(name))
                        name[nlen] = to_lower(html[j]);
                    ++nlen;
                    ++j;
                }
                name[nlen < sizeof(name) ? nlen : sizeof(name) - 1] = 0;
                /* pop to the matching open element, if any */
                if (nlen > 0) {
                    uint32_t s = depth;
                    while (s > 0 &&
                           !str_eq(doc->nodes[stack[s - 1]].name, name))
                        --s;
                    if (s > 0) {
                        /* Elements skipped by this close are implied
                         * closes: p/li are valid HTML5 implied end
                         * tags, anything else is recovered but
                         * recorded as malformed. */
                        uint32_t t;
                        for (t = s; t < depth; ++t) {
                            const char *nm = doc->nodes[stack[t]].name;
                            if (!str_eq(nm, "p") && !str_eq(nm, "li"))
                                doc->stats.malformed++;
                        }
                        depth = s - 1;
                    } else {
                        doc->stats.malformed++; /* stray close tag */
                    }
                }
                while (j < len && html[j] != '>')
                    ++j;
                if (j >= len) {
                    doc->stats.malformed++;
                    i = len;
                    break;
                }
                i = j + 1;
                continue;
            }
            /* open tag */
            {
                uint32_t j = i + 1;
                char name[ZD_HTML_NAME];
                uint32_t nlen = 0;
                uint32_t node;
                int is_void_tag;

                if (j >= len || !((html[j] >= 'a' && html[j] <= 'z') ||
                                  (html[j] >= 'A' && html[j] <= 'Z'))) {
                    /* '<' not starting a tag: literal text (browsers
                     * do the same) */
                    goto as_text;
                }
                /* HTML5 implied end tags (valid markup, not errors):
                 * a new block closes an open <p>, a new <li> closes an
                 * open <li>.  Only top-of-stack runs are popped; an
                 * element still open below them keeps its children. */
                while (j < len && nlen + 1 < sizeof(name) &&
                       name_char(to_lower(html[j]))) {
                    name[nlen++] = to_lower(html[j]);
                    ++j;
                }
                name[nlen] = 0;
                /* skip the rest of the tag name if overlong */
                while (j < len && name_char(to_lower(html[j])))
                    ++j;

                if (is_block(name) || str_eq(name, "p")) {
                    while (depth > 1 &&
                           str_eq(doc->nodes[stack[depth - 1]].name, "p"))
                        --depth;
                }
                if (str_eq(name, "li")) {
                    while (depth > 1 &&
                           str_eq(doc->nodes[stack[depth - 1]].name, "li"))
                        --depth;
                }
                node = alloc_node(doc, ZD_HTML_ELEMENT);
                if (node == ZD_HTML_NONE) {
                    rc = -ZD_ENOSPC;
                    break;
                }
                {
                    uint32_t t;
                    for (t = 0; t < nlen; ++t)
                        doc->nodes[node].name[t] = name[t];
                }
                is_void_tag = is_void(name, nlen);
                doc->nodes[node].void_element = (uint8_t)(is_void_tag ? 1 : 0);
                doc->stats.elements++;

                /* attributes */
                for (;;) {
                    char aname[ZD_HTML_ATTR_NAME];
                    char aval[ZD_HTML_ATTR_VALUE * 4];
                    uint32_t alen = 0, vlen = 0;
                    char quote = 0;

                    while (j < len && is_space(html[j]))
                        ++j;
                    if (j >= len) {
                        doc->stats.malformed++; /* tag never closed */
                        break;
                    }
                    if (html[j] == '>') {
                        ++j;
                        break;
                    }
                    if (html[j] == '/') {
                        ++j;
                        continue; /* '/>' handled via void or '>' */
                    }
                    /* attribute name */
                    while (j < len && alen + 1 < sizeof(aname) &&
                           !is_space(html[j]) && html[j] != '=' &&
                           html[j] != '>' && html[j] != '/')
                        aname[alen++] = to_lower(html[j++]);
                    while (j < len && !is_space(html[j]) && html[j] != '=' &&
                           html[j] != '>' && html[j] != '/')
                        ++j; /* consume overlong name */
                    aname[alen] = 0;
                    if (alen == 0)
                        continue;
                    while (j < len && is_space(html[j]))
                        ++j;
                    if (j < len && html[j] == '=') {
                        ++j;
                        while (j < len && is_space(html[j]))
                            ++j;
                        if (j < len && (html[j] == '"' || html[j] == '\'')) {
                            quote = html[j++];
                            while (j < len && html[j] != quote) {
                                if (vlen + 1 < sizeof(aval))
                                    aval[vlen] = html[j];
                                ++vlen;
                                ++j;
                            }
                            if (j < len)
                                ++j; /* closing quote */
                            else
                                doc->stats.malformed++;
                        } else {
                            while (j < len && !is_space(html[j]) &&
                                   html[j] != '>') {
                                if (vlen + 1 < sizeof(aval))
                                    aval[vlen] = html[j];
                                ++vlen;
                                ++j;
                            }
                        }
                    }
                    /* store (decode entities) or drop at the budget */
                    if (doc->nodes[node].attr_count < ZD_HTML_MAX_ATTRS) {
                        uint32_t slot = doc->nodes[node].attr_count++;
                        char decoded[ZD_HTML_ATTR_VALUE];
                        uint32_t n;

                        if (alen >= sizeof(aname))
                            alen = sizeof(aname) - 1;
                        for (n = 0; n < alen; ++n)
                            doc->nodes[node].attrs[slot].name[n] = aname[n];
                        doc->nodes[node].attrs[slot].name[alen] = 0;
                        n = decode_run(aval, vlen < sizeof(aval) ? vlen
                                                                 : sizeof(aval) - 1,
                                       decoded, sizeof(decoded), 0);
                        for (vlen = 0; vlen < n && vlen + 1 <
                             ZD_HTML_ATTR_VALUE; ++vlen)
                            doc->nodes[node].attrs[slot].value[vlen] =
                                decoded[vlen];
                        doc->nodes[node].attrs[slot].value[vlen] = 0;
                    } else {
                        doc->stats.attrs_dropped++;
                    }
                }

                append_child(doc, stack[depth - 1], node);
                if (!is_void_tag) {
                    if (depth >= ZD_HTML_MAX_DEPTH) {
                        doc->stats.depth_rejects++;
                        rc = -ZD_ENOSPC;
                        break;
                    }
                    stack[depth++] = node;
                }
                i = j;
                continue;
            }
        }
as_text: {
            uint32_t start = i;
            char decoded[ZD_HTML_MAX_TEXT];
            uint32_t n;
            uint32_t node;

            if (i < len && html[i] == '<')
                ++i; /* literal '<' (not a tag start) becomes text */
            while (i < len && html[i] != '<')
                ++i;
            n = decode_run(html + start, i - start, decoded,
                           sizeof(decoded), &doc->stats);
            if (n == 0)
                continue;
            /* Hard text budget: a run at/over the arena size, or a
             * decoded run larger than the remaining arena, fails the
             * parse with the budget named in stats. */
            if (i - start >= ZD_HTML_MAX_TEXT ||
                n > ZD_HTML_MAX_TEXT - doc->text_used) {
                doc->stats.text_rejects++;
                rc = -ZD_ENOSPC;
                break;
            }
            node = alloc_node(doc, ZD_HTML_TEXT);
            if (node == ZD_HTML_NONE) {
                rc = -ZD_ENOSPC;
                break;
            }
            if (append_text(doc, decoded, n,
                            &doc->nodes[node].text_off) != 0) {
                doc->node_count--; /* roll back the text node */
                rc = -ZD_ENOSPC;
                break;
            }
            doc->nodes[node].text_len = n;
            doc->stats.text_nodes++;
            append_child(doc, stack[depth - 1], node);
        }
    }

    doc->stats.unclosed_at_eof += depth - 1; /* root stays */
    return rc;
}

/* --- text extraction -------------------------------------------------- */

static int node_hidden(const struct zd_html_doc *doc, uint32_t idx) {
    uint32_t guard = 0;

    while (idx != ZD_HTML_NONE && guard++ < ZD_HTML_MAX_DEPTH) {
        const struct zd_html_node *n = &doc->nodes[idx];
        uint32_t a;

        if (n->type == ZD_HTML_ELEMENT) {
            for (a = 0; a < n->attr_count; ++a)
                if (str_eq(n->attrs[a].name, "style") &&
                    style_hides(n->attrs[a].value))
                    return 1;
        }
        idx = n->parent;
    }
    return 0;
}

uint32_t zd_html_text(const struct zd_html_doc *doc, char *out,
                      uint32_t cap) {
    uint32_t i, o = 0;

    if (!doc || !out || cap == 0)
        return 0;
    for (i = 0; i < doc->node_count; ++i) {
        const struct zd_html_node *n = &doc->nodes[i];
        uint32_t t;

        if (n->type != ZD_HTML_TEXT || node_hidden(doc, i))
            continue;
        for (t = 0; t < n->text_len && o + 1 < cap; ++t)
            out[o++] = doc->text[n->text_off + t];
    }
    out[o] = 0;
    return o;
}

/* --- layout ----------------------------------------------------------- */

struct lctx {
    const struct zd_html_doc *doc;
    int32_t width;
    uint32_t line_h;
    struct zd_html_layout_out *out;
    int32_t y;
    int32_t pending_px;
    int32_t cur_w;
};

static void flush_lines(struct lctx *c, int force) {
    if (c->pending_px > 0 && c->cur_w > 0) {
        int32_t lines = (c->pending_px + c->cur_w - 1) / c->cur_w;
        c->y += (int32_t)(lines * c->line_h);
        c->pending_px = 0;
    } else if (force && c->pending_px == 0) {
        c->y += (int32_t)c->line_h; /* <br> on an empty line */
    }
}

static void walk(struct lctx *c, uint32_t idx, int hidden, uint32_t depth) {
    const struct zd_html_node *n;
    int h;
    uint32_t child;

    if (idx == ZD_HTML_NONE || idx >= c->doc->node_count ||
        depth > ZD_HTML_MAX_DEPTH)
        return;
    n = &c->doc->nodes[idx];
    h = hidden;
    if (n->type == ZD_HTML_ELEMENT) {
        uint32_t a;
        for (a = 0; a < n->attr_count; ++a)
            if (str_eq(n->attrs[a].name, "style") &&
                style_hides(n->attrs[a].value))
                h = 1;
    }
    if (n->type == ZD_HTML_TEXT) {
        if (!h)
            c->pending_px += (int32_t)(n->text_len * 8u);
        return;
    }
    if (n->type != ZD_HTML_ELEMENT)
        return; /* comments do not paint */

    if (h) {
        if (depth > 0 && !hidden)
            c->out->hidden_subtrees++;
        return; /* whole subtree skipped */
    }

    if (is_block(n->name)) {
        int32_t saved_w = c->cur_w;
        int32_t indent = str_eq(n->name, "li") ? 16 : 0;
        int32_t new_w = saved_w - indent;
        uint32_t box = ZD_HTML_NONE;

        flush_lines(c, 0);
        if (new_w < 8)
            new_w = 8;
        if (c->out->box_count < ZD_HTML_MAX_BOXES) {
            box = c->out->box_count++;
            c->out->boxes[box].node = idx;
            c->out->boxes[box].rect.x = indent;
            c->out->boxes[box].rect.y = c->y;
            c->out->boxes[box].rect.w = new_w;
            c->out->boxes[box].rect.h = 0;
            c->out->boxes[box].hidden = 0;
        } else {
            c->out->box_rejects++;
        }
        c->cur_w = new_w;
        for (child = n->first_child; child != ZD_HTML_NONE;
             child = c->doc->nodes[child].next_sibling)
            walk(c, child, h, depth + 1);
        flush_lines(c, 0);
        if (box != ZD_HTML_NONE) {
            c->out->boxes[box].rect.h = c->y - c->out->boxes[box].rect.y;
            c->y = c->out->boxes[box].rect.y +
                   c->out->boxes[box].rect.h;
        }
        c->cur_w = saved_w;
        return;
    }

    /* inline element */
    if (str_eq(n->name, "br")) {
        flush_lines(c, 1);
        return;
    }
    if (str_eq(n->name, "img"))
        c->pending_px += 16;
    for (child = n->first_child; child != ZD_HTML_NONE;
         child = c->doc->nodes[child].next_sibling)
        walk(c, child, h, depth + 1);
}

int zd_html_layout(const struct zd_html_doc *doc, int32_t width,
                   uint32_t line_height,
                   struct zd_html_layout_out *out) {
    struct lctx c;
    uint32_t child;
    uint32_t k;

    if (!doc || !out || width <= 0 || line_height == 0 ||
        doc->node_count == 0 || doc->root >= doc->node_count)
        return -ZD_EINVAL;
    for (k = 0; k < sizeof(*out); ++k)
        ((uint8_t *)out)[k] = 0;
    c.doc = doc;
    c.width = width;
    c.line_h = line_height;
    c.out = out;
    c.y = 0;
    c.pending_px = 0;
    c.cur_w = width;

    for (child = doc->nodes[doc->root].first_child;
         child != ZD_HTML_NONE;
         child = doc->nodes[child].next_sibling)
        walk(&c, child, 0, 1);
    flush_lines(&c, 0);
    out->content_height = c.y;
    return out->box_rejects ? -ZD_ENOSPC : 0;
}
