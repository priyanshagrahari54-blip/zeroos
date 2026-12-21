#include <zeroos/desktop/weblayout.h>

/* Flow layout.  See weblayout.h for the model. */

struct lctx {
    const struct wd_doc *d;
    struct wl_layout *out;
    int32_t cy;             /* top of the current line */
    int32_t left, right;    /* content edges of the current block */
    int32_t line_x;         /* next free x on the current line */
    int32_t line_h;         /* tallest item on the current line (0 if empty) */
    int line_has;           /* 1 when the line holds at least one item */
    int pending_space;      /* whitespace seen before the next word */
};

static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

int wl_display_of(const char *tag) {
    static const char *const none[] = {
        "none", "head", "title", "meta", "link", "script", "style", "template", "noscript"
    };
    static const char *const block[] = {
        "#document", "html", "body", "div", "p", "h1", "h2", "h3", "h4", "h5", "h6",
        "ul", "ol", "li", "pre", "blockquote", "section", "article", "header", "footer",
        "nav", "main", "form", "hr", "table"
    };
    uint32_t i;
    if (streq(tag, "br")) return WL_DISPLAY_BREAK;
    if (streq(tag, "img")) return WL_DISPLAY_REPLACED;
    for (i = 0; i < sizeof none / sizeof none[0]; ++i)
        if (streq(tag, none[i])) return WL_DISPLAY_NONE;
    for (i = 0; i < sizeof block / sizeof block[0]; ++i)
        if (streq(tag, block[i])) return WL_DISPLAY_BLOCK;
    return WL_DISPLAY_INLINE;
}

static int has_margin(const char *tag) {
    static const char *const names[] = {
        "p", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "pre", "blockquote", "hr"
    };
    uint32_t i;
    for (i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (streq(tag, names[i])) return 1;
    return 0;
}

static int indents(const char *tag) {
    return streq(tag, "ul") || streq(tag, "ol") || streq(tag, "blockquote");
}

static int32_t emit(struct lctx *c, uint8_t kind, int32_t node, uint32_t toff, uint32_t tlen,
                    int32_t x, int32_t y, int32_t w, int32_t h) {
    struct wl_box *b;
    if (c->out->count >= WL_BOXES) return -ZD_ENOSPC;
    b = &c->out->boxes[c->out->count];
    b->kind = kind;
    b->node = node;
    b->text_off = toff;
    b->text_len = tlen;
    b->x = x;
    b->y = y;
    b->w = w;
    b->h = h;
    return (int32_t)c->out->count++;
}

static void flush(struct lctx *c) {
    if (c->line_has) c->cy += c->line_h;
    c->line_x = c->left;
    c->line_h = 0;
    c->line_has = 0;
}

static int32_t place(struct lctx *c, uint8_t kind, int32_t node, uint32_t toff, uint32_t tlen,
                     int32_t w, int32_t h) {
    int32_t rc = emit(c, kind, node, toff, tlen, c->line_x, c->cy, w, h);
    if (rc < 0) return rc;
    c->line_x += w;
    if (h > c->line_h) c->line_h = h;
    if (c->line_h < WL_LINE_H && kind == WL_BOX_TEXT) c->line_h = WL_LINE_H;
    c->line_has = 1;
    return 0;
}

static int is_ws(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

/* Places one word (length len, at text offset off), preceded by a space when
 * space is set and the line is not empty.  A word that does not fit is split
 * by character. */
static int32_t place_word(struct lctx *c, int32_t node, uint32_t off, uint32_t len, int space) {
    int32_t avail = c->right - c->left;
    int32_t space_needed = (space && c->line_has) ? WL_CHAR_W : 0;
    int32_t rc;
    if (c->line_has && c->right - c->line_x < space_needed + (int32_t)len * WL_CHAR_W) {
        /* the whole word does not fit after the space: wrap first */
        flush(c);
        space_needed = 0;
    }
    if (space_needed) c->line_x += space_needed;
    while (len > 0) {
        int32_t room = (c->right - c->line_x) / WL_CHAR_W;
        uint32_t n;
        if (room <= 0) {
            flush(c);
            room = avail / WL_CHAR_W;
            if (room <= 0) room = 1;
        }
        n = (uint32_t)room < len ? (uint32_t)room : len;
        rc = place(c, WL_BOX_TEXT, node, off, n, (int32_t)n * WL_CHAR_W, WL_LINE_H);
        if (rc != 0) return rc;
        off += n;
        len -= n;
        if (len > 0) flush(c);
    }
    return 0;
}

static int32_t layout_text(struct lctx *c, int32_t idx) {
    const struct wd_node *n = &c->d->nodes[idx];
    uint32_t i = 0;
    while (i < n->text_len) {
        uint32_t start;
        while (i < n->text_len && is_ws(c->d->text[n->text_off + i])) {
            c->pending_space = 1;
            ++i;
        }
        if (i >= n->text_len) break;
        start = i;
        while (i < n->text_len && !is_ws(c->d->text[n->text_off + i])) ++i;
        {
            int32_t rc = place_word(c, idx, n->text_off + start, i - start, c->pending_space);
            if (rc != 0) return rc;
        }
        c->pending_space = 0;
    }
    return 0;
}

static int32_t layout_node(struct lctx *c, int32_t idx);

static int32_t parse_dim(const struct wd_doc *d, int32_t idx, const char *name, int32_t dflt,
                         int32_t max) {
    const char *v = wd_attr(d, idx, name);
    int32_t n = 0;
    if (!v || !v[0]) return dflt;
    while (*v >= '0' && *v <= '9') {
        n = n * 10 + (*v - '0');
        if (n > max) return dflt;
        ++v;
    }
    if (*v != '\0' || n <= 0) return dflt;
    return n;
}

static int32_t layout_children(struct lctx *c, int32_t idx) {
    int32_t ch;
    for (ch = c->d->nodes[idx].first_child; ch != WD_NONE; ch = c->d->nodes[ch].next) {
        int32_t rc = layout_node(c, ch);
        if (rc != 0) return rc;
    }
    return 0;
}

static int32_t layout_node(struct lctx *c, int32_t idx) {
    const struct wd_node *n = &c->d->nodes[idx];
    int display;
    if (n->kind == WD_TEXT) return layout_text(c, idx);
    display = wl_display_of(n->tag);
    if (display == WL_DISPLAY_NONE) return 0;
    if (display == WL_DISPLAY_BREAK) {
        flush(c);
        c->pending_space = 0;
        return 0;
    }
    if (display == WL_DISPLAY_REPLACED) {
        int32_t w = parse_dim(c->d, idx, "width", WL_REPLACED_W, WL_VIEW_MAX);
        int32_t h = parse_dim(c->d, idx, "height", WL_REPLACED_H, WL_VIEW_MAX);
        if (c->right - c->line_x < w && c->line_has) flush(c);
        return place(c, WL_BOX_REPLACED, idx, 0, 0, w, h);
    }
    if (display == WL_DISPLAY_INLINE) return layout_children(c, idx);

    /* block */
    {
        int margin = has_margin(n->tag) ? WL_MARGIN : 0;
        int32_t save_left = c->left, save_right = c->right, bi, start;
        int32_t rc;
        flush(c);
        c->pending_space = 0;
        c->cy += margin;
        if (indents(n->tag) && (c->right - c->left) - WL_INDENT >= WL_VIEW_MIN)
            c->left += WL_INDENT;
        c->line_x = c->left;
        bi = emit(c, WL_BOX_BLOCK, idx, 0, 0, c->left, c->cy, c->right - c->left, 0);
        if (bi < 0) return bi;
        start = c->cy;
        if (streq(n->tag, "hr")) {
            c->out->boxes[bi].h = 2;
            c->cy += 2;
        } else {
            rc = layout_children(c, idx);
            if (rc != 0) return rc;
            flush(c);
            c->pending_space = 0;
            c->out->boxes[bi].h = c->cy - start;
        }
        c->cy += margin;
        c->left = save_left;
        c->right = save_right;
        c->line_x = c->left;
        return 0;
    }
}

int wl_layout_doc(const struct wd_doc *d, uint32_t viewport_w, struct wl_layout *out) {
    struct lctx c;
    int32_t rc;
    if (!d || !out || viewport_w < WL_VIEW_MIN || viewport_w > WL_VIEW_MAX) return -ZD_EINVAL;
    zd_memset(out, 0, sizeof *out);
    zd_memset(&c, 0, sizeof c);
    c.d = d;
    c.out = out;
    c.left = 0;
    c.right = (int32_t)viewport_w;
    c.line_x = 0;
    rc = layout_node(&c, 0);
    if (rc != 0) return rc;
    flush(&c);
    out->height = c.cy;
    return 0;
}

int32_t wl_hit_test(const struct wl_layout *l, int32_t x, int32_t y) {
    int32_t i, found = -1;
    for (i = 0; i < (int32_t)l->count; ++i) {
        const struct wl_box *b = &l->boxes[i];
        if (b->kind == WL_BOX_BLOCK) continue;
        if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) found = i;
    }
    return found;
}
