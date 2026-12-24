/* zwjs_bridge.c — ZeroBrowser DOM<->JavaScript bridge (see zwjs_bridge.h).
 *
 * One zjs engine per browser (fixed pools, no heap, freestanding).  The
 * bridge registers flat native primitives (__dom_*, __nav, __log, ...)
 * and evaluates a small JS bootstrap that builds the familiar
 * document / window / console / location / setTimeout surface on top.
 * Element objects are snapshots; after every script run a drain pass
 * pushes changed textContent/innerHTML properties back into the real
 * DOM and marks it dirty for re-layout.  Regression-tested on Linux by
 * tools/zwbrowser_test.c. */
#include "zwjs_bridge.h"
#include <stdio.h>
#include <string.h>
#include "zeroos/desktop/zjs.h"
#include "zeroos/desktop/common.h"
#include "zeroos/desktop/zcss.h"
#include "zeroos/desktop/zcanvas.h"
#include "zeroos/desktop/zsha.h"
#include "zwbwidevine.h"

/* ---- engine + page state ------------------------------------------- */

static struct zjs g_js;
static struct zwjs_host g_host;
static char g_page_url[1024]; /* for resolving <script src> */
static int g_live;          /* engine bootstrapped for current page */
static int g_dirty;         /* DOM changed since last take */
static char g_nav_pending[1024];
static int g_has_nav;
static char g_title_pending[128];
static int g_has_title;
static char g_js_log[512];  /* last console/alert output */

/* ---- small helpers -------------------------------------------------- */

static void j_status(const char *s) {
    if (g_host.status)
        g_host.status(s, g_host.ud);
}

static uint64_t j_now(void) {
    return g_host.now_ms ? g_host.now_ms(g_host.ud) : 0;
}

static struct zjs_val mk_undef(void) {
    struct zjs_val v;
    memset(&v, 0, sizeof(v));
    v.type = ZJS_T_UNDEFINED;
    return v;
}

static struct zjs_val mk_num(double d) {
    struct zjs_val v;
    memset(&v, 0, sizeof(v));
    v.type = ZJS_T_NUMBER;
    v.u.number = d;
    return v;
}

static struct zjs_val mk_bool(int b) {
    struct zjs_val v;
    memset(&v, 0, sizeof(v));
    v.type = ZJS_T_BOOL;
    v.u.boolean = b ? 1u : 0u;
    return v;
}

static struct zjs_val mk_str(uint32_t idx) {
    struct zjs_val v;
    zd_memset(&v, 0, sizeof(v));
    v.type = ZJS_T_STRING;
    v.u.str = idx;
    return v;
}

static struct zjs_val mk_null(void) {
    struct zjs_val v;
    memset(&v, 0, sizeof(v));
    v.type = ZJS_T_NULL;
    return v;
}

static struct zjs_val mk_str_idx(int idx) {
    struct zjs_val v;
    memset(&v, 0, sizeof(v));
    if (idx < 0) {
        v.type = ZJS_T_UNDEFINED;
        return v;
    }
    v.type = ZJS_T_STRING;
    v.u.str = (uint32_t)idx;
    return v;
}

static struct zjs_val mk_cstr(struct zjs *j, const char *s) {
    int idx = zjs_intern(j, s, (uint32_t)strlen(s));
    return mk_str_idx(idx);
}

/* val -> C string (bounded). Returns out. */
/* direct pointer + length of a string value (binary-safe, no copy) */
static const char *val_str_buf(struct zjs *j, struct zjs_val v,
                               uint32_t *len_out) {
    *len_out = 0;
    if (v.type == ZJS_T_STRING && v.u.str < j->str_count) {
        *len_out = j->str_len[v.u.str];
        return j->str_arena + j->str_off[v.u.str];
    }
    return 0;
}

static const char *val_str(struct zjs *j, struct zjs_val v, char *out,
                           size_t cap) {
    out[0] = 0;
    if (v.type == ZJS_T_STRING && v.u.str < j->str_count) {
        uint32_t n = j->str_len[v.u.str];
        if (n >= cap)
            n = (uint32_t)cap - 1;
        memcpy(out, j->str_arena + j->str_off[v.u.str], n);
        out[n] = 0;
    } else if (v.type == ZJS_T_NUMBER) {
        snprintf(out, cap, "%g", v.u.number);
    } else if (v.type == ZJS_T_BOOL) {
        snprintf(out, cap, "%s", v.u.boolean ? "true" : "false");
    } else if (v.type == ZJS_T_NULL) {
        snprintf(out, cap, "null");
    } else if (v.type == ZJS_T_UNDEFINED) {
        snprintf(out, cap, "undefined");
    } else {
        snprintf(out, cap, "[object]");
    }
    return out;
}

static int val_node(struct zjs_val v) {
    if (v.type != ZJS_T_NUMBER)
        return -1;
    if (v.u.number < 0 || v.u.number >= 65535.0)
        return -1;
    return (int)v.u.number;
}

/* ---- DOM helpers (direct fixed-pool access) ------------------------- */

static int dom_valid(const struct zd_webdom *d, int32_t n) {
    return d && n >= 0 && n < (int32_t)d->node_count;
}

static int32_t dom_find_id(struct zd_webdom *d, const char *id) {
    uint16_t i;
    size_t il;
    if (!d || !id || !id[0])
        return -1;
    il = strlen(id);
    for (i = 0; i < d->node_count; ++i) {
        const char *v = NULL;
        if (d->nodes[i].kind != ZD_WEBDOM_ELEMENT)
            continue;
        if (zd_webdom_attr_get(d, i, "id", &v) == 0 && v &&
            strlen(v) == il && !memcmp(v, id, il))
            return (int32_t)i;
    }
    return -1;
}

static int tag_matches(const struct zd_webdom *d, uint16_t n,
                       const char *name, size_t nl) {
    static const char *const names[ZD_TAG_COUNT] = {
        "", "html", "head", "body", "title", "h1", "h2", "h3", "h4", "h5",
        "h6", "p", "div", "span", "a", "ul", "ol", "li", "img", "br", "hr",
        "b", "strong", "i", "em", "u", "code", "pre", "blockquote", "nav",
        "header", "footer", "section", "article", "aside", "form", "input",
        "button", "label", "dl", "dt", "dd", "script", "style", "meta",
        "link"};
    if (n >= d->node_count || d->nodes[n].kind != ZD_WEBDOM_ELEMENT)
        return 0;
    if (d->nodes[n].tag >= ZD_TAG_COUNT)
        return 0;
    {
        const char *t = names[d->nodes[n].tag];
        return strlen(t) == nl && !memcmp(t, name, nl);
    }
}

/* very small selector engine: "#id", "tag", ".class" */
static int32_t dom_query(struct zd_webdom *d, const char *sel) {
    if (!d || !sel || !sel[0])
        return -1;
    if (sel[0] == '#')
        return dom_find_id(d, sel + 1);
    {
        uint16_t i;
        size_t sl = strlen(sel);
        if (sel[0] == '.') {
            for (i = 0; i < d->node_count; ++i) {
                const char *v = NULL;
                if (d->nodes[i].kind != ZD_WEBDOM_ELEMENT)
                    continue;
                if (zd_webdom_attr_get(d, i, "class", &v) == 0 && v &&
                    strstr(v, sel + 1))
                    return (int32_t)i;
            }
            return -1;
        }
        for (i = 0; i < d->node_count; ++i)
            if (tag_matches(d, i, sel, sl))
                return (int32_t)i;
    }
    return -1;
}

/* concatenated text of all descendant TEXT nodes (bounded). */
static void dom_text(struct zd_webdom *d, uint16_t n, char *out, size_t cap) {
    size_t o = 0;
    uint16_t stack[ZD_WEBDOM_DEPTH * 4];
    int sp = 0;
    out[0] = 0;
    if (!dom_valid(d, n))
        return;
    stack[sp++] = n;
    while (sp > 0) {
        uint16_t cur = stack[--sp];
        const struct zd_webdom_node *nd = &d->nodes[cur];
        if (nd->kind == ZD_WEBDOM_TEXT) {
            uint32_t tl = nd->text_len;
            const char *tp = d->text + nd->text_off;
            uint32_t k;
            for (k = 0; k < tl && o + 1 < cap; ++k)
                out[o++] = tp[k];
            out[o] = 0;
        } else {
            /* push children in reverse so they pop in order */
            uint16_t kids[64];
            int nk = 0;
            uint16_t c = nd->first_child;
            while (c != ZD_WEBDOM_NIL && nk < 64) {
                kids[nk++] = c;
                c = d->nodes[c].next;
            }
            while (nk > 0 && sp < (int)(sizeof(stack) / sizeof(stack[0])))
                stack[sp++] = kids[--nk];
        }
    }
}

/* create a TEXT node holding `s`; returns node index or NIL. */
static uint16_t dom_new_text(struct zd_webdom *d, uint16_t parent,
                             const char *s, size_t sl) {
    uint16_t nn;
    if (d->node_count >= ZD_WEBDOM_NODES)
        return ZD_WEBDOM_NIL;
    if (d->text_len + sl + 1 > ZD_WEBDOM_TEXT_CAP)
        return ZD_WEBDOM_NIL;
    nn = d->node_count++;
    memset(&d->nodes[nn], 0, sizeof(d->nodes[nn]));
    d->nodes[nn].kind = ZD_WEBDOM_TEXT;
    d->nodes[nn].parent = parent;
    d->nodes[nn].first_child = ZD_WEBDOM_NIL;
    d->nodes[nn].last_child = ZD_WEBDOM_NIL;
    d->nodes[nn].next = ZD_WEBDOM_NIL;
    d->nodes[nn].attr_first = ZD_WEBDOM_NIL;
    d->nodes[nn].text_off = d->text_len;
    d->nodes[nn].text_len = (uint32_t)sl;
    memcpy(d->text + d->text_len, s, sl);
    d->text_len += (uint32_t)sl;
    d->text[d->text_len++] = 0;
    return nn;
}

static void dom_set_text(struct zd_webdom *d, uint16_t n, const char *s) {
    uint16_t tn;
    if (!dom_valid(d, n) || d->nodes[n].kind != ZD_WEBDOM_ELEMENT)
        return;
    tn = dom_new_text(d, n, s, strlen(s));
    if (tn == ZD_WEBDOM_NIL)
        return;
    /* old children stay in the pool (bounded, page-lifetime) but are
     * detached from the tree */
    d->nodes[n].first_child = tn;
    d->nodes[n].last_child = tn;
    g_dirty = 1;
}

/* ---- HTML serialization (innerHTML get) ----------------------------- */

static int strcmp_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb)
            return 1;
        ++a;
        ++b;
    }
    return *a != *b;
}

static const char *tag_name_of(uint16_t tag) {
    static const char *const names[ZD_TAG_COUNT] = {
        "div", "html", "head", "body", "title", "h1", "h2", "h3", "h4",
        "h5", "h6", "p", "div", "span", "a", "ul", "ol", "li", "img", "br",
        "hr", "b", "strong", "i", "em", "u", "code", "pre", "blockquote",
        "nav", "header", "footer", "section", "article", "aside", "form",
        "input", "button", "label", "dl", "dt", "dd", "script", "style",
        "meta", "link"};
    return tag < ZD_TAG_COUNT ? names[tag] : "div";
}

static void dom_html_rec(struct zd_webdom *d, uint16_t n, char *out,
                         size_t cap, size_t *o, int depth) {
    const struct zd_webdom_node *nd;
    if (!dom_valid(d, n) || *o + 8 >= cap || depth > 24)
        return;
    nd = &d->nodes[n];
    if (nd->kind == ZD_WEBDOM_TEXT) {
        uint32_t tl = nd->text_len, k;
        const char *tp = d->text + nd->text_off;
        for (k = 0; k < tl && *o + 5 < cap; ++k) {
            char ch = tp[k];
            if (ch == '<') { memcpy(out + *o, "&lt;", 4); *o += 4; }
            else if (ch == '>') { memcpy(out + *o, "&gt;", 4); *o += 4; }
            else if (ch == '&') { memcpy(out + *o, "&amp;", 5); *o += 5; }
            else out[(*o)++] = ch;
        }
        out[*o] = 0;
        return;
    }
    if (nd->kind == ZD_WEBDOM_ELEMENT && n != zd_webdom_root(d)) {
        const char *tn = tag_name_of(nd->tag);
        int wrote = snprintf(out + *o, cap - *o, "<%s", tn);
        if (wrote > 0) *o += (size_t)wrote;
        {
            uint16_t a = nd->attr_first;
            while (a != ZD_WEBDOM_NIL && *o + 8 < cap) {
                wrote = snprintf(out + *o, cap - *o, " %s=\"%s\"",
                                 d->attrs[a].name, d->attrs[a].value);
                if (wrote > 0) *o += (size_t)wrote;
                a = d->attrs[a].next;
            }
        }
        if (*o + 3 < cap) {
            out[(*o)++] = '>';
            out[*o] = 0;
        }
    }
    {
        uint16_t c = nd->first_child;
        int guard = 0;
        while (c != ZD_WEBDOM_NIL && guard++ < 512) {
            dom_html_rec(d, c, out, cap, o, depth + 1);
            c = d->nodes[c].next;
        }
    }
    if (nd->kind == ZD_WEBDOM_ELEMENT && n != zd_webdom_root(d) &&
        !(nd->flags & ZD_WEBDOM_F_VOID) && *o + 16 < cap) {
        int wrote = snprintf(out + *o, cap - *o, "</%s>",
                             tag_name_of(nd->tag));
        if (wrote > 0)
            *o += (size_t)wrote;
    }
}

static void dom_inner_html(struct zd_webdom *d, uint16_t n, char *out,
                           size_t cap) {
    size_t o = 0;
    out[0] = 0;
    if (!dom_valid(d, n))
        return;
    /* serialize CHILDREN of n (innerHTML semantics) */
    {
        uint16_t c = d->nodes[n].first_child;
        int guard = 0;
        while (c != ZD_WEBDOM_NIL && guard++ < 512) {
            dom_html_rec(d, c, out, cap, &o, 0);
            c = d->nodes[c].next;
        }
    }
}

/* ---- innerHTML set / document.write: parse fragment + graft -------- */

static uint16_t graft_attrs(struct zd_webdom *d, struct zd_webdom *frag,
                            uint16_t af) {
    uint16_t head = ZD_WEBDOM_NIL, tail = ZD_WEBDOM_NIL;
    while (af != ZD_WEBDOM_NIL) {
        uint16_t na;
        if (d->attr_count >= ZD_WEBDOM_ATTRS)
            break;
        na = d->attr_count++;
        d->attrs[na] = frag->attrs[af];
        d->attrs[na].next = ZD_WEBDOM_NIL;
        if (head == ZD_WEBDOM_NIL)
            head = na;
        else
            d->attrs[tail].next = na;
        tail = na;
        af = frag->attrs[af].next;
    }
    return head;
}

/* Parse `html` as a fragment and append its top-level nodes as children
 * of `target`.  Returns 0 on success. */
static int graft_html(struct zd_webdom *d, uint16_t target, const char *html,
                      int replace_children) {
    static struct zd_webdom frag;
    int done = 0, rc;
    uint16_t i, base, first_top = ZD_WEBDOM_NIL, last_top = ZD_WEBDOM_NIL;

    if (!dom_valid(d, target))
        return -1;
    zd_webdom_init(&frag);
    while (!done) {
        rc = zd_webdom_parse(&frag, html, (uint32_t)strlen(html), 65536);
        if (rc < 0)
            return -1;
        done = rc;
    }
    if (frag.node_count <= 1)
        return 0; /* empty fragment */
    if ((uint32_t)d->node_count + frag.node_count > ZD_WEBDOM_NODES)
        return -1;
    if (replace_children) {
        d->nodes[target].first_child = ZD_WEBDOM_NIL;
        d->nodes[target].last_child = ZD_WEBDOM_NIL;
    }
    base = d->node_count;
    for (i = 1; i < frag.node_count; ++i) {
        struct zd_webdom_node n = frag.nodes[i];
        uint16_t nn = d->node_count++;
        if (n.parent == 0)
            n.parent = target;
        else
            n.parent = (uint16_t)(base + n.parent - 1);
        if (n.first_child != ZD_WEBDOM_NIL)
            n.first_child = (uint16_t)(base + n.first_child - 1);
        if (n.last_child != ZD_WEBDOM_NIL)
            n.last_child = (uint16_t)(base + n.last_child - 1);
        if (n.next != ZD_WEBDOM_NIL)
            n.next = (uint16_t)(base + n.next - 1);
        if (n.kind == ZD_WEBDOM_TEXT) {
            uint32_t off = n.text_off, len = n.text_len;
            if (d->text_len + len + 1 > ZD_WEBDOM_TEXT_CAP) {
                d->node_count--;
                return -1;
            }
            n.text_off = d->text_len;
            memcpy(d->text + d->text_len, frag.text + off, len);
            d->text_len += len;
            d->text[d->text_len++] = 0;
        }
        if (n.attr_first != ZD_WEBDOM_NIL)
            n.attr_first = graft_attrs(d, &frag, n.attr_first);
        if (n.parent == target) {
            if (first_top == ZD_WEBDOM_NIL)
                first_top = nn;
            last_top = nn;
        }
        d->nodes[nn] = n;
    }
    if (first_top != ZD_WEBDOM_NIL) {
        if (d->nodes[target].first_child == ZD_WEBDOM_NIL) {
            d->nodes[target].first_child = first_top;
        } else {
            uint16_t lc = d->nodes[target].last_child;
            if (lc != ZD_WEBDOM_NIL)
                d->nodes[lc].next = first_top;
        }
        if (last_top != ZD_WEBDOM_NIL)
            d->nodes[target].last_child = last_top;
    }
    g_dirty = 1;
    return 0;
}

static void dom_append_body(struct zd_webdom *d, const char *html) {
    uint16_t i, body = zd_webdom_root(d);
    for (i = 0; i < d->node_count; ++i)
        if (d->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
            d->nodes[i].tag == ZD_TAG_BODY) {
            body = i;
            break;
        }
    graft_html(d, body, html, 0);
}


static struct zd_webdom *g_dom; /* current page DOM for natives */

/* ---- DOM mutation natives (createElement / appendChild / attributes) -- */

static uint16_t tag_from_name(const char *name) {
    static const char *const names[ZD_TAG_COUNT] = {
        "div", "html", "head", "body", "title", "h1", "h2", "h3", "h4",
        "h5", "h6", "p", "div", "span", "a", "ul", "ol", "li", "img", "br",
        "hr", "b", "strong", "i", "em", "u", "code", "pre", "blockquote",
        "nav", "header", "footer", "section", "article", "aside", "form",
        "input", "button", "label", "dl", "dt", "dd", "script", "style",
        "meta", "link"};
    uint16_t i, k;
    for (k = 0; name[k]; ++k) {
        if (name[k] >= 'A' && name[k] <= 'Z')
            ((char *)name)[k] = (char)(name[k] + 32); /* in-place lower */
    }
    for (i = 1; i < ZD_TAG_COUNT; ++i) {
        uint32_t j = 0;
        while (names[i][j] && name[j] && names[i][j] == name[j])
            ++j;
        if (!names[i][j] && !name[j])
            return i;
    }
    return ZD_TAG_DIV;
}

static uint16_t dom_create_el(struct zd_webdom *d, const char *tagname) {
    uint16_t n;
    if (!d || d->node_count >= ZD_WEBDOM_NODES)
        return ZD_WEBDOM_NIL;
    n = d->node_count++;
    zd_memset(&d->nodes[n], 0, sizeof(d->nodes[n]));
    d->nodes[n].kind = ZD_WEBDOM_ELEMENT;
    d->nodes[n].tag = tag_from_name(tagname);
    d->nodes[n].parent = ZD_WEBDOM_NIL;
    d->nodes[n].first_child = ZD_WEBDOM_NIL;
    d->nodes[n].last_child = ZD_WEBDOM_NIL;
    d->nodes[n].next = ZD_WEBDOM_NIL;
    d->nodes[n].attr_first = ZD_WEBDOM_NIL;
    {
        uint16_t t = d->nodes[n].tag;
        /* void elements never take children */
        if (t == ZD_TAG_BR || t == ZD_TAG_HR || t == ZD_TAG_IMG ||
            t == ZD_TAG_INPUT || t == ZD_TAG_META || t == ZD_TAG_LINK)
            d->nodes[n].flags |= ZD_WEBDOM_F_VOID;
        /* block-level tags get the block flag (subset matching layout) */
        if ((t >= ZD_TAG_H1 && t <= ZD_TAG_H6) || t == ZD_TAG_P ||
            t == ZD_TAG_DIV || t == ZD_TAG_UL || t == ZD_TAG_OL ||
            t == ZD_TAG_LI || t == ZD_TAG_PRE || t == ZD_TAG_BLOCKQUOTE ||
            t == ZD_TAG_NAV || t == ZD_TAG_HEADER || t == ZD_TAG_FOOTER ||
            t == ZD_TAG_SECTION || t == ZD_TAG_ARTICLE || t == ZD_TAG_ASIDE ||
            t == ZD_TAG_FORM || t == ZD_TAG_DL || t == ZD_TAG_DT ||
            t == ZD_TAG_DD)
            d->nodes[n].flags |= ZD_WEBDOM_F_BLOCK;
        if (t >= ZD_TAG_H1 && t <= ZD_TAG_H6)
            d->nodes[n].flags |= ZD_WEBDOM_F_HEADING;
    }
    return n;
}

static void dom_detach(struct zd_webdom *d, uint16_t child) {
    uint16_t p, c;
    if (!dom_valid(d, child))
        return;
    p = d->nodes[child].parent;
    if (p == ZD_WEBDOM_NIL || !dom_valid(d, p))
        return;
    if (d->nodes[p].first_child == child) {
        d->nodes[p].first_child = d->nodes[child].next;
    } else {
        c = d->nodes[p].first_child;
        while (c != ZD_WEBDOM_NIL && d->nodes[c].next != child)
            c = d->nodes[c].next;
        if (c != ZD_WEBDOM_NIL)
            d->nodes[c].next = d->nodes[child].next;
    }
    if (d->nodes[p].last_child == child) {
        uint16_t l = d->nodes[p].first_child;
        while (l != ZD_WEBDOM_NIL && d->nodes[l].next != ZD_WEBDOM_NIL)
            l = d->nodes[l].next;
        d->nodes[p].last_child = l;
    }
    d->nodes[child].parent = ZD_WEBDOM_NIL;
    d->nodes[child].next = ZD_WEBDOM_NIL;
}

static void dom_append(struct zd_webdom *d, uint16_t parent, uint16_t child) {
    if (!dom_valid(d, parent) || !dom_valid(d, child) || parent == child)
        return;
    if (d->nodes[parent].flags & ZD_WEBDOM_F_VOID)
        return;
    dom_detach(d, child);
    d->nodes[child].parent = parent;
    d->nodes[child].next = ZD_WEBDOM_NIL;
    if (d->nodes[parent].first_child == ZD_WEBDOM_NIL) {
        d->nodes[parent].first_child = child;
        d->nodes[parent].last_child = child;
    } else {
        uint16_t lc = d->nodes[parent].last_child;
        if (lc == ZD_WEBDOM_NIL || !dom_valid(d, lc)) {
            lc = d->nodes[parent].first_child;
            while (d->nodes[lc].next != ZD_WEBDOM_NIL)
                lc = d->nodes[lc].next;
        }
        d->nodes[lc].next = child;
        d->nodes[parent].last_child = child;
    }
    g_dirty = 1;
}

static void dom_remove(struct zd_webdom *d, uint16_t child) {
    if (!dom_valid(d, child))
        return;
    dom_detach(d, child);
    g_dirty = 1;
}

static void dom_set_attr(struct zd_webdom *d, uint16_t node, const char *name,
                         const char *value) {
    uint16_t a, na;
    if (!dom_valid(d, node) || !name || !name[0])
        return;
    for (a = d->nodes[node].attr_first; a != ZD_WEBDOM_NIL;
         a = d->attrs[a].next) {
        if (!strcmp_ci(d->attrs[a].name, name)) {
            snprintf(d->attrs[a].value, ZD_WEBDOM_ATTR_VALUE, "%s",
                     value ? value : "");
            g_dirty = 1;
            return;
        }
    }
    if (d->attr_count >= ZD_WEBDOM_ATTRS)
        return;
    na = d->attr_count++;
    zd_memset(&d->attrs[na], 0, sizeof(d->attrs[na]));
    snprintf(d->attrs[na].name, ZD_WEBDOM_ATTR_NAME, "%s", name);
    snprintf(d->attrs[na].value, ZD_WEBDOM_ATTR_VALUE, "%s", value ? value : "");
    d->attrs[na].next = d->nodes[node].attr_first;
    d->nodes[node].attr_first = na;
    g_dirty = 1;
}

/* set one declaration inside the node's style attribute */
static void dom_set_style(struct zd_webdom *d, uint16_t node,
                          const char *prop, const char *value) {
    char cur[ZD_WEBDOM_ATTR_VALUE], out[ZD_WEBDOM_ATTR_VALUE];
    char want[48];
    const char *v = NULL;
    size_t o = 0;
    int found = 0;
    if (!dom_valid(d, node) || !prop || !prop[0])
        return;
    snprintf(want, sizeof(want), "%s:", prop);
    if (zd_webdom_attr_get(d, node, "style", &v) == 0 && v)
        snprintf(cur, sizeof(cur), "%s", v);
    else
        cur[0] = 0;
    /* rebuild: copy other declarations, replace/add ours */
    {
        const char *p2 = cur;
        while (*p2 && o + 8 < sizeof(out)) {
            const char *semi = p2;
            while (*semi && *semi != ';')
                ++semi;
            {
                size_t dl = (size_t)(semi - p2);
                while (dl && (p2[0] == ' '))
                    break;
                if (dl > 0 && dl < sizeof(out) - o) {
                    int match = (dl > strlen(want) &&
                                 !strncmp(p2, want, strlen(want)));
                    if (match) {
                        found = 1;
                        if (value && value[0]) {
                            int w = snprintf(out + o, sizeof(out) - o, "%s:%s;",
                                             prop, value);
                            if (w > 0)
                                o += (size_t)w;
                        }
                    } else if (value || 1) {
                        int w = snprintf(out + o, sizeof(out) - o, "%.*s;",
                                         (int)dl, p2);
                        if (w > 0)
                            o += (size_t)w;
                    }
                }
            }
            p2 = *semi ? semi + 1 : semi;
            while (*p2 == ' ')
                ++p2;
        }
    }
    if (!found && value && value[0]) {
        int w = snprintf(out + o, sizeof(out) - o, "%s:%s;", prop, value);
        if (w > 0)
            o += (size_t)w;
    }
    out[o] = 0;
    dom_set_attr(d, node, "style", out);
}

/* ---- fetch native (XHR / fetch()) ----------------------------------- */

static char g_fetch_out[ZJS_SRC_MAX];

static struct zjs_val nat_fetch(struct zjs *j, const struct zjs_val *args,
                                uint32_t argc) {
    char url[1024];
    int flen;
    if (!argc || !g_host.fetch)
        return mk_null();
    val_str(j, args[0], url, sizeof(url));
    flen = g_host.fetch(g_host.ud, g_page_url, url, g_fetch_out,
                        (uint32_t)sizeof(g_fetch_out) - 1);
    if (flen < 0)
        return mk_null();
    g_fetch_out[flen] = 0;
    {
        int idx = zjs_intern(j, g_fetch_out, (uint32_t)flen);
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
}

/* ---- JSON (bounded recursive descent) -------------------------------- */

static const char *jp_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        ++p;
    return p;
}

static struct zjs_val jp_value(struct zjs *j, const char **pp, const char *end,
                               int depth);
static double pow10(double e);

static int jp_hex(const char *p) {
    int v = 0, i;
    for (i = 0; i < 4; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= c - '0';
        else if (c >= 'a' && c <= 'f')
            v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            v |= c - 'A' + 10;
        else
            return -1;
    }
    return v;
}

static struct zjs_val jp_string(struct zjs *j, const char **pp,
                                const char *end) {
    char buf[512];
    size_t o = 0;
    const char *p = *pp;
    if (p >= end || *p != '"')
        return mk_undef();
    ++p;
    while (p < end && *p != '"') {
        char c = *p++;
        if (c == '\\' && p < end) {
            char e = *p++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'u':
                if (p + 4 <= end && jp_hex(p) >= 0) {
                    p += 4;
                    c = '?';
                } else
                    c = '?';
                break;
            default: c = e; break;
            }
        }
        if (o + 1 < sizeof(buf))
            buf[o++] = c;
    }
    if (p >= end)
        return mk_undef();
    ++p; /* closing quote */
    *pp = p;
    {
        int idx = zjs_intern(j, buf, (uint32_t)o);
        return idx < 0 ? mk_undef() : mk_str((uint32_t)idx);
    }
}

static struct zjs_val jp_value(struct zjs *j, const char **pp, const char *end,
                               int depth) {
    const char *p = jp_ws(*pp, end);
    if (depth > 12 || p >= end) {
        *pp = end;
        return mk_undef();
    }
    if (*p == '{') {
        struct zjs_val ov = zjs_new_object(j);
        ++p;
        p = jp_ws(p, end);
        if (p < end && *p == '}') {
            *pp = p + 1;
            return ov;
        }
        for (;;) {
            struct zjs_val key, val;
            char kbuf[64];
            p = jp_ws(p, end);
            key = jp_string(j, &p, end);
            if (key.type != ZJS_T_STRING) {
                *pp = end;
                return mk_undef();
            }
            val_str(j, key, kbuf, sizeof(kbuf));
            p = jp_ws(p, end);
            if (p >= end || *p != ':') {
                *pp = end;
                return mk_undef();
            }
            ++p;
            val = jp_value(j, &p, end, depth + 1);
            zjs_obj_set(j, ov, kbuf, val);
            p = jp_ws(p, end);
            if (p < end && *p == ',') {
                ++p;
                continue;
            }
            if (p < end && *p == '}') {
                ++p;
                break;
            }
            *pp = end;
            return mk_undef();
        }
        *pp = p;
        return ov;
    }
    if (*p == '[') {
        struct zjs_val av = zjs_new_array(j);
        ++p;
        p = jp_ws(p, end);
        if (p < end && *p == ']') {
            *pp = p + 1;
            return av;
        }
        for (;;) {
            struct zjs_val val = jp_value(j, &p, end, depth + 1);
            zjs_arr_push(j, av, val);
            p = jp_ws(p, end);
            if (p < end && *p == ',') {
                ++p;
                continue;
            }
            if (p < end && *p == ']') {
                ++p;
                break;
            }
            *pp = end;
            return mk_undef();
        }
        *pp = p;
        return av;
    }
    if (*p == '"') {
        struct zjs_val v = jp_string(j, &p, end);
        *pp = p;
        return v;
    }
    if (p + 4 <= end && !strncmp(p, "true", 4)) {
        *pp = p + 4;
        return mk_bool(1);
    }
    if (p + 5 <= end && !strncmp(p, "false", 5)) {
        *pp = p + 5;
        return mk_bool(0);
    }
    if (p + 4 <= end && !strncmp(p, "null", 4)) {
        *pp = p + 4;
        return mk_null();
    }
    if (*p == '-' || (*p >= '0' && *p <= '9')) {
        double sign = 1, v = 0;
        const char *q = p;
        if (*q == '-') {
            sign = -1;
            ++q;
        }
        while (q < end && *q >= '0' && *q <= '9')
            v = v * 10 + (*q++ - '0');
        if (q < end && *q == '.') {
            double f = 0.1;
            ++q;
            while (q < end && *q >= '0' && *q <= '9') {
                v += (*q++ - '0') * f;
                f /= 10;
            }
        }
        if (q < end && (*q == 'e' || *q == 'E')) {
            double e = 0, esign = 1;
            ++q;
            if (q < end && *q == '-') { esign = -1; ++q; }
            else if (q < end && *q == '+') ++q;
            while (q < end && *q >= '0' && *q <= '9')
                e = e * 10 + (*q++ - '0');
            v = v * (esign > 0 ? (e > 15 ? 1e15 : pow10(e)) : (1 / pow10(e)));
        }
        *pp = q;
        return mk_num(sign * v);
    }
    *pp = end;
    return mk_undef();
}

static double pow10(double e) {
    double r = 1;
    int i;
    for (i = 0; i < (int)e && i < 300; ++i)
        r *= 10;
    return r;
}

static struct zjs_val nat_json_parse(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    char src[2048];
    const char *p, *end;
    if (!argc)
        return mk_null();
    val_str(j, args[0], src, sizeof(src));
    p = src;
    end = src + strlen(src);
    return jp_value(j, &p, end, 0);
}

static void js_stringify(struct zjs *j, struct zjs_val v, char *out,
                         size_t cap, size_t *o, int depth);

static void js_str_out(struct zjs *j, struct zjs_val v, char *out, size_t cap,
                       size_t *o) {
    char tmp[512];
    int n = zjs_val_as_str(j, v, tmp, sizeof(tmp));
    int i;
    if (n < 0 || *o + 2 >= cap)
        return;
    out[(*o)++] = '"';
    for (i = 0; i < n && *o + 7 < cap; ++i) {
        char c = tmp[i];
        if (c == '"' || c == '\\') {
            out[(*o)++] = '\\';
            out[(*o)++] = c;
        } else if (c == '\n') {
            out[(*o)++] = '\\';
            out[(*o)++] = 'n';
        } else if (c == '\t') {
            out[(*o)++] = '\\';
            out[(*o)++] = 't';
        } else if (c == '\r') {
            out[(*o)++] = '\\';
            out[(*o)++] = 'r';
        } else if ((unsigned char)c < 0x20) {
            out[(*o)++] = '?';
        } else {
            out[(*o)++] = c;
        }
    }
    if (*o + 2 < cap)
        out[(*o)++] = '"';
}

static void js_stringify(struct zjs *j, struct zjs_val v, char *out,
                         size_t cap, size_t *o, int depth) {
    char tmp[512];
    int n;
    if (*o + 16 >= cap || depth > 12)
        return;
    switch (v.type) {
    case ZJS_T_STRING:
        js_str_out(j, v, out, cap, o);
        break;
    case ZJS_T_NUMBER:
        n = zjs_val_as_str(j, v, tmp, sizeof(tmp));
        {
            int i;
            for (i = 0; i < n && *o + 2 < cap; ++i)
                out[(*o)++] = tmp[i];
        }
        break;
    case ZJS_T_BOOL:
    case ZJS_T_NULL:
    case ZJS_T_UNDEFINED:
        n = zjs_val_as_str(j, v, tmp, sizeof(tmp));
        {
            int i;
            if (n < 0) {
                if (*o + 4 < cap) {
                    memcpy(out + *o, "null", 4);
                    *o += 4;
                }
            } else {
                for (i = 0; i < n && *o + 2 < cap; ++i)
                    out[(*o)++] = tmp[i];
            }
        }
        break;
    case ZJS_T_ARRAY: {
        uint32_t i, len = zjs_arr_len(j, v);
        if (*o + 2 >= cap)
            break;
        out[(*o)++] = '[';
        for (i = 0; i < len && *o + 8 < cap; ++i) {
            if (i && *o + 2 < cap)
                out[(*o)++] = ',';
            js_stringify(j, zjs_arr_get(j, v, i), out, cap, o, depth + 1);
        }
        if (*o + 2 < cap)
            out[(*o)++] = ']';
        break;
    }
    case ZJS_T_OBJECT:
    case ZJS_T_FUNCTION: {
        uint32_t i, nprop = zjs_obj_nprops(j, v), wrote = 0;
        if (*o + 2 >= cap)
            break;
        out[(*o)++] = '{';
        for (i = 0; i < nprop && *o + 8 < cap; ++i) {
            char name[64];
            struct zjs_val pv;
            if (zjs_obj_prop_at(j, v, i, name, sizeof(name), &pv) != 0)
                continue;
            if (pv.type == ZJS_T_UNDEFINED)
                continue;
            if (wrote++ && *o + 2 < cap)
                out[(*o)++] = ',';
            js_str_out(j, zjs_str_val(j, name), out, cap, o);
            if (*o + 2 < cap)
                out[(*o)++] = ':';
            js_stringify(j, pv, out, cap, o, depth + 1);
        }
        if (*o + 2 < cap)
            out[(*o)++] = '}';
        break;
    }
    default:
        break;
    }
}

static struct zjs_val nat_json_stringify(struct zjs *j,
                                         const struct zjs_val *args,
                                         uint32_t argc) {
    char out[2048];
    size_t o = 0;
    if (!argc)
        return mk_null();
    js_stringify(j, args[0], out, sizeof(out) - 1, &o, 0);
    out[o] = 0;
    {
        int idx = zjs_intern(j, out, (uint32_t)o);
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
}

static struct zjs_val nat_dom_create(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    char tag[32];
    uint16_t n;
    (void)j;
    if (!argc)
        return mk_null();
    val_str(j, args[0], tag, sizeof(tag));
    n = dom_create_el(g_dom, tag);
    return n == ZD_WEBDOM_NIL ? mk_null() : mk_num((double)n);
}

static struct zjs_val nat_dom_append(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    int32_t p, c;
    (void)j;
    if (argc < 2)
        return mk_bool(0);
    p = (int32_t)zjs_number(j, args[0]);
    c = (int32_t)zjs_number(j, args[1]);
    if (p < 0 || c < 0)
        return mk_bool(0);
    dom_append(g_dom, (uint16_t)p, (uint16_t)c);
    return mk_bool(1);
}

static struct zjs_val nat_dom_remove(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    int32_t c;
    (void)j;
    if (!argc)
        return mk_bool(0);
    c = (int32_t)zjs_number(j, args[0]);
    if (c < 0)
        return mk_bool(0);
    dom_remove(g_dom, (uint16_t)c);
    return mk_bool(1);
}

static struct zjs_val nat_dom_set_attr(struct zjs *j, const struct zjs_val *args,
                                       uint32_t argc) {
    int32_t n;
    char name[32], value[96];
    (void)j;
    if (argc < 3)
        return mk_bool(0);
    n = (int32_t)zjs_number(j, args[0]);
    if (n < 0)
        return mk_bool(0);
    val_str(j, args[1], name, sizeof(name));
    val_str(j, args[2], value, sizeof(value));
    dom_set_attr(g_dom, (uint16_t)n, name, value);
    return mk_bool(1);
}

static struct zjs_val nat_dom_get_attr(struct zjs *j, const struct zjs_val *args,
                                       uint32_t argc) {
    int32_t n;
    char name[32];
    const char *v = NULL;
    (void)j;
    if (argc < 2)
        return mk_null();
    n = (int32_t)zjs_number(j, args[0]);
    if (n < 0 || !dom_valid(g_dom, (uint16_t)n))
        return mk_null();
    val_str(j, args[1], name, sizeof(name));
    if (zd_webdom_attr_get(g_dom, (uint16_t)n, name, &v) != 0 || !v)
        return mk_null();
    {
        int idx = zjs_intern(j, v, (uint32_t)strlen(v));
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
}

static struct zjs_val nat_dom_set_style(struct zjs *j, const struct zjs_val *args,
                                        uint32_t argc) {
    int32_t n;
    char prop[32], value[64];
    (void)j;
    if (argc < 3)
        return mk_bool(0);
    n = (int32_t)zjs_number(j, args[0]);
    if (n < 0)
        return mk_bool(0);
    val_str(j, args[1], prop, sizeof(prop));
    val_str(j, args[2], value, sizeof(value));
    dom_set_style(g_dom, (uint16_t)n, prop, value);
    return mk_bool(1);
}

static struct zjs_val nat_dom_body(struct zjs *j, const struct zjs_val *args,
                                   uint32_t argc) {
    uint16_t i, body = zd_webdom_root(g_dom);
    (void)j;
    (void)args;
    (void)argc;
    if (!g_dom)
        return mk_null();
    for (i = 0; i < g_dom->node_count; ++i)
        if (g_dom->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
            g_dom->nodes[i].tag == ZD_TAG_BODY) {
            body = i;
            break;
        }
    return mk_num((double)body);
}


/* ---- canvas (2d + webgl) natives -------------------------------------- */

static uint32_t canvas_color_of(struct zjs *j, struct zjs_val v) {
    if (v.type == ZJS_T_STRING) {
        char buf[64];
        uint32_t col = 0;
        val_str(j, v, buf, sizeof(buf));
        if (zcss_parse_color(buf, &col) == 0)
            return col;
    } else if (v.type == ZJS_T_NUMBER) {
        return ((uint32_t)v.u.number) & 0x00ffffff;
    }
    return 0;
}

static struct zjs_val nat_c_parse_color(struct zjs *j, const struct zjs_val *args,
                                        uint32_t argc) {
    uint32_t col = 0;
    if (!argc || args[0].type != ZJS_T_STRING)
        return mk_num(0);
    {
        char buf[64];
        val_str(j, args[0], buf, sizeof(buf));
        if (zcss_parse_color(buf, &col) != 0)
            col = 0;
    }
    return mk_num((double)col);
}

static struct zjs_val nat_canvas_ctx(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    int32_t node;
    int is_gl, cid;
    int32_t w = 200, h = 100;
    if (argc < 2)
        return mk_num(-1);
    node = (int32_t)zjs_number(j, args[0]);
    is_gl = zjs_number(j, args[1]) != 0;
    if (!g_dom || !dom_valid(g_dom, node))
        return mk_num(-1);
    {
        const char *wa = NULL, *ha = NULL;
        zd_webdom_attr_get(g_dom, (uint16_t)node, "width", &wa);
        zd_webdom_attr_get(g_dom, (uint16_t)node, "height", &ha);
        if (wa) {
            int32_t v = 0;
            const char *p2 = wa;
            while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
            if (v >= 16 && v <= ZCANVAS_W) w = v;
        }
        if (ha) {
            int32_t v = 0;
            const char *p2 = ha;
            while (*p2 >= '0' && *p2 <= '9') { v = v * 10 + (*p2 - '0'); ++p2; }
            if (v >= 16 && v <= ZCANVAS_H) h = v;
        }
    }
    cid = zcanvas_by_node(node);
    if (cid < 0) {
        cid = zcanvas_create(is_gl, w, h);
        if (cid < 0)
            return mk_num(-1);
        zcanvas_set_owner(cid, node);
    }
    return mk_num((double)cid);
}

static int canvas_id_of(struct zjs *j, const struct zjs_val *args, uint32_t argc) {
    (void)j;
    if (!argc)
        return -1;
    return (int)zjs_number(j, args[0]);
}

static struct zjs_val nat_c_fill_rect(struct zjs *j, const struct zjs_val *args,
                                      uint32_t argc) {
    struct zcanvas *c;
    if (argc < 5)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    zcanvas_fill_rect(c, (int32_t)zjs_number(j, args[1]),
                      (int32_t)zjs_number(j, args[2]),
                      (int32_t)zjs_number(j, args[3]),
                      (int32_t)zjs_number(j, args[4]),
                      canvas_color_of(j, argc > 5 ? args[5] : mk_undef()));
    return mk_bool(1);
}

static struct zjs_val nat_c_stroke_rect(struct zjs *j, const struct zjs_val *args,
                                        uint32_t argc) {
    struct zcanvas *c;
    if (argc < 5)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    zcanvas_stroke_rect(c, (int32_t)zjs_number(j, args[1]),
                        (int32_t)zjs_number(j, args[2]),
                        (int32_t)zjs_number(j, args[3]),
                        (int32_t)zjs_number(j, args[4]),
                        canvas_color_of(j, argc > 5 ? args[5] : mk_undef()),
                        argc > 6 ? (int32_t)zjs_number(j, args[6]) : 1);
    return mk_bool(1);
}

static struct zjs_val nat_c_clear_rect(struct zjs *j, const struct zjs_val *args,
                                       uint32_t argc) {
    struct zcanvas *c;
    if (argc < 5)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    zcanvas_clear_rect(c, (int32_t)zjs_number(j, args[1]),
                       (int32_t)zjs_number(j, args[2]),
                       (int32_t)zjs_number(j, args[3]),
                       (int32_t)zjs_number(j, args[4]));
    return mk_bool(1);
}

static struct zjs_val nat_c_fill_text(struct zjs *j, const struct zjs_val *args,
                                      uint32_t argc) {
    struct zcanvas *c;
    char txt[128];
    if (argc < 4)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    val_str(j, args[3], txt, sizeof(txt));
    zcanvas_fill_text(c, (int32_t)zjs_number(j, args[1]),
                      (int32_t)zjs_number(j, args[2]), txt,
                      canvas_color_of(j, argc > 4 ? args[4] : mk_undef()),
                      argc > 5 ? (int32_t)zjs_number(j, args[5]) : 1);
    return mk_bool(1);
}

static struct zjs_val nat_c_gl_clearcolor(struct zjs *j, const struct zjs_val *args,
                                          uint32_t argc) {
    struct zcanvas *c;
    if (argc < 4)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    {
        double r = zjs_number(j, args[1]), g = zjs_number(j, args[2]),
               b = zjs_number(j, args[3]);
        int ri = (int)(r * 255), gi = (int)(g * 255), bi = (int)(b * 255);
        if (ri < 0) ri = 0;
        if (ri > 255) ri = 255;
        if (gi < 0) gi = 0;
        if (gi > 255) gi = 255;
        if (bi < 0) bi = 0;
        if (bi > 255) bi = 255;
        c->clear_color = ((uint32_t)ri << 16) | ((uint32_t)gi << 8) |
                         (uint32_t)bi;
    }
    return mk_bool(1);
}

static struct zjs_val nat_c_gl_clear(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    struct zcanvas *c;
    if (!argc)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    zcanvas_gl_clear(c);
    return mk_bool(1);
}

/* read a JS array of numbers into float out[] (capped) */
static uint32_t js_floats(struct zjs *j, struct zjs_val arr, float *out,
                          uint32_t cap) {
    uint32_t n = zjs_arr_len(j, arr), i;
    if (n > cap)
        n = cap;
    for (i = 0; i < n; ++i)
        out[i] = (float)zjs_number(j, zjs_arr_get(j, arr, i));
    return n;
}

static struct zjs_val nat_c_gl_matrix(struct zjs *j, const struct zjs_val *args,
                                      uint32_t argc) {
    struct zcanvas *c;
    float m[16];
    uint32_t n;
    if (argc < 3)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    n = js_floats(j, args[2], m, 16);
    if (n < 16)
        return mk_bool(0);
    zcanvas_gl_matrix(c, (int)zjs_number(j, args[1]), m);
    return mk_bool(1);
}

static struct zjs_val nat_c_gl_draw(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    static float pos[600], col[600];
    struct zcanvas *c;
    uint32_t np, nc, nv;
    if (argc < 3)
        return mk_bool(0);
    c = zcanvas_get((int)zjs_number(j, args[0]));
    if (!c)
        return mk_bool(0);
    np = js_floats(j, args[1], pos, 600);
    nc = js_floats(j, args[2], col, 600);
    nv = np / 3;
    if (nc < np) {
        /* pad missing colours with white */
        uint32_t i;
        for (i = nc; i < np && i < 600; ++i)
            col[i] = 1.0f;
    }
    zcanvas_gl_draw_tris(c, pos, col, nv);
    return mk_bool(1);
}


/* ---- web3/crypto natives (sha256 + keccak256 hex) ---------------------- */

static void hex_encode(const uint8_t *p, uint32_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    uint32_t i;
    for (i = 0; i < n; ++i) {
        out[i * 2] = hx[p[i] >> 4];
        out[i * 2 + 1] = hx[p[i] & 15];
    }
    out[n * 2] = 0;
}

static struct zjs_val nat_sha256hex(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    char buf[1024], out[65];
    uint8_t d[32];
    int idx;
    if (!argc)
        return mk_null();
    val_str(j, args[0], buf, sizeof(buf));
    zsha256_hash((const uint8_t *)buf, (uint32_t)strlen(buf), d);
    hex_encode(d, 32, out);
    idx = zjs_intern(j, out, 64);
    return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
}

static struct zjs_val nat_keccak256hex(struct zjs *j, const struct zjs_val *args,
                                       uint32_t argc) {
    char buf[1024], out[65];
    uint8_t d[32];
    int idx;
    if (!argc)
        return mk_null();
    val_str(j, args[0], buf, sizeof(buf));
    zkeccak256_hash((const uint8_t *)buf, (uint32_t)strlen(buf), d);
    hex_encode(d, 32, out);
    idx = zjs_intern(j, out, 64);
    return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
}

/* ---- Math natives (sites need these) ----------------------------------- */

static double zd_sin(double x) {
    double t, s2;
    int i;
    while (x > 3.14159265358979) x -= 6.28318530717959;
    while (x < -3.14159265358979) x += 6.28318530717959;
    t = x;
    s2 = x;
    for (i = 1; i <= 8; ++i) {
        t = -t * x * x / ((2 * i) * (2 * i + 1));
        s2 += t;
    }
    return s2;
}

static double zd_cos(double x) {
    return zd_sin(x + 1.5707963267948966);
}

static double zd_ln(double x) {
    int k = 0, i;
    double t, t2, term, s2 = 0;
    if (x <= 0)
        return 0;
    while (x > 2.718281828459045) { x /= 2.718281828459045; ++k; }
    while (x < 0.3678794411714423) { x *= 2.718281828459045; --k; }
    t = (x - 1) / (x + 1);
    t2 = t * t;
    term = t;
    for (i = 1; i <= 19; i += 2) {
        s2 += term / i;
        term *= t2;
    }
    return 2 * s2 + k;
}

static double zd_exp(double y) {
    int neg = y < 0, n = 0, i;
    double s2, term;
    if (neg) y = -y;
    while (y > 1.0) { y /= 2.0; ++n; }
    s2 = 1;
    term = 1;
    for (i = 1; i <= 17; ++i) {
        term *= y / i;
        s2 += term;
    }
    while (n-- > 0)
        s2 *= s2;
    return neg ? 1.0 / s2 : s2;
}

static struct zjs_val nat_m_sin(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    return mk_num(c ? zd_sin(zjs_number(j, a[0])) : 0);
}
static struct zjs_val nat_m_cos(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    return mk_num(c ? zd_cos(zjs_number(j, a[0])) : 1);
}
static struct zjs_val nat_m_abs(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    double v = c ? zjs_number(j, a[0]) : 0;
    return mk_num(v < 0 ? -v : v);
}
static struct zjs_val nat_m_floor(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    double v = c ? zjs_number(j, a[0]) : 0;
    double f = (double)(int64_t)v;
    return mk_num(v < 0 && f != v ? f - 1 : f);
}
static double zd_sqrt(double v) {
    double x = v > 0 ? v : 0;
    int i;
    if (x <= 0)
        return 0;
    for (i = 0; i < 24; ++i)
        x = (x + v / x) / 2;
    return x;
}
static struct zjs_val nat_m_sqrt(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    return mk_num(c ? zd_sqrt(zjs_number(j, a[0])) : 0);
}
static struct zjs_val nat_m_min(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    double v;
    uint32_t i;
    if (!c) return mk_undef();
    v = zjs_number(j, a[0]);
    for (i = 1; i < c; ++i) {
        double x = zjs_number(j, a[i]);
        if (x < v) v = x;
    }
    return mk_num(v);
}
static struct zjs_val nat_m_max(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    double v;
    uint32_t i;
    if (!c) return mk_undef();
    v = zjs_number(j, a[0]);
    for (i = 1; i < c; ++i) {
        double x = zjs_number(j, a[i]);
        if (x > v) v = x;
    }
    return mk_num(v);
}
static struct zjs_val nat_m_pow(struct zjs *j, const struct zjs_val *a, uint32_t c) {
    double b, e;
    if (c < 2) return mk_num(0);
    b = zjs_number(j, a[0]);
    e = zjs_number(j, a[1]);
    if (e == (double)(int64_t)e) {
        int64_t n = (int64_t)e;
        double r = 1;
        int neg = 0, i;
        if (n < 0) { neg = 1; n = -n; }
        for (i = 0; i < n && i < 64; ++i)
            r *= b;
        if (neg && r != 0)
            r = 1 / r;
        return mk_num(r);
    }
    if (e == 0.5)
        return mk_num(zd_sqrt(b));
    if (b <= 0)
        return mk_num(0);
    return mk_num(zd_exp(e * zd_ln(b)));
}

/* ---- keyboard dispatch (games) ----------------------------------------- */

int zwjs_key(int keycode) {
    char src[64];
    struct zjs_val r;
    int rc;
    if (!g_live)
        return 0;
    snprintf(src, sizeof(src), "__key(%d);", keycode);
    rc = zjs_eval(&g_js, src, (uint32_t)strlen(src), &r);
    if (rc == 0 && r.type == ZJS_T_NUMBER && r.u.number != 0)
        return 1;
    if (g_dirty) {
        g_dirty = 0;
        return 2;
    }
    return rc == 0 ? 1 : 0;
}


/* ---- site-compat natives (userAgent, cookies, CDM probe) -------------- */

static char g_ua[128] =
    "Mozilla/5.0 (Windows NT 6.1; Win32; x86) ZeroBrowser/0.4.0 (like Chrome)";

static struct zjs_val nat_ua(struct zjs *j, const struct zjs_val *args,
                             uint32_t argc) {
    int idx = zjs_intern(j, g_ua, (uint32_t)strlen(g_ua));
    (void)args;
    (void)argc;
    return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
}

/* host hooks for cookies: the bridge does not own the jar */
static struct zjs_val nat_cookie_get(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    char buf[1024];
    int n;
    (void)args;
    (void)argc;
    buf[0] = 0;
    if (g_host.cookie_get)
        n = g_host.cookie_get(g_host.ud, g_page_url, buf, sizeof(buf));
    else
        n = -1;
    if (n <= 0) {
        int idx = zjs_intern(j, "", 0);
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
    {
        int idx = zjs_intern(j, buf, (uint32_t)n);
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
}

static struct zjs_val nat_cookie_set(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    char buf[512];
    if (!argc || !g_host.cookie_set)
        return mk_bool(0);
    val_str(j, args[0], buf, sizeof(buf));
    if (!buf[0])
        return mk_bool(0);
    return mk_bool(g_host.cookie_set(g_host.ud, g_page_url, buf) == 0);
}

/* Widevine CDM probe: 1 when the browser found + loaded Google's own
 * widevinecdm.dll (from the user's Chrome install).  The stub build
 * reports 0; tests can flip g_cdm_fake. */
static int g_cdm_fake = -1; /* -1 = ask host, else forced */
int zwjs_cdm_probe_host = -1; /* set by the browser: 1 loaded, 0 no */
static struct zjs_val nat_cdm_available(struct zjs *j,
                                        const struct zjs_val *args,
                                        uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    if (g_cdm_fake >= 0)
        return mk_num((double)g_cdm_fake);
    return mk_num((double)(zwjs_cdm_probe_host == 1 ? 1 : 0));
}
void zwjs_cdm_fake_set(int v) { g_cdm_fake = v; }

/* ---- real Widevine CDM session natives (zwbwidevine.c) --------------
 * Binary-safe: zjs strings are length-tracked, so license challenges with
 * embedded NUL bytes survive the trip to the page. */
static struct zjs_val nat_cdm_ready(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    if (g_cdm_fake >= 0)
        return mk_num((double)(g_cdm_fake == 2 ? 1 : 0));
    return mk_num((double)(zwb_widevine_ready() ? 1 : 0));
}
static struct zjs_val nat_cdm_req(struct zjs *j, const struct zjs_val *args,
                                  uint32_t argc) {
    const char *d;
    uint32_t len = 0;
    if (!argc || g_cdm_fake >= 0)
        return mk_num(-1);
    d = val_str_buf(j, args[0], &len);
    if (!d || !len)
        return mk_num(-1);
    return mk_num(zwb_widevine_session_request((const uint8_t *)d, len));
}
static struct zjs_val nat_cdm_upd(struct zjs *j, const struct zjs_val *args,
                                  uint32_t argc) {
    char sid[128];
    const char *d;
    uint32_t len = 0;
    if (argc < 2 || g_cdm_fake >= 0)
        return mk_num(-1);
    val_str(j, args[0], sid, sizeof(sid));
    d = val_str_buf(j, args[1], &len);
    if (!sid[0] || !d || !len)
        return mk_num(-1);
    return mk_num(zwb_widevine_session_update(sid, (const uint8_t *)d, len));
}
static struct zjs_val nat_cdm_close(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    char sid[128];
    if (!argc || g_cdm_fake >= 0)
        return mk_num(-1);
    val_str(j, args[0], sid, sizeof(sid));
    if (!sid[0])
        return mk_num(-1);
    return mk_num(zwb_widevine_session_close(sid));
}
static struct zjs_val nat_cdm_ev_n(struct zjs *j, const struct zjs_val *args,
                                   uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    return mk_num(zwb_widevine_event_count());
}
static struct zjs_val nat_cdm_ev_type(struct zjs *j, const struct zjs_val *args,
                                      uint32_t argc) {
    struct zwb_cdm_event e;
    if (!argc || zwb_widevine_event_get((int)args[0].u.number, &e) != 0)
        return mk_num(0);
    return mk_num(e.type);
}
static struct zjs_val nat_cdm_ev_sid(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    struct zwb_cdm_event e;
    int idx;
    if (!argc || zwb_widevine_event_get((int)args[0].u.number, &e) != 0)
        return mk_cstr(j, "");
    idx = zjs_intern(j, e.session_id, (uint32_t)strlen(e.session_id));
    return idx < 0 ? mk_cstr(j, "") : mk_str((uint32_t)idx);
}
static struct zjs_val nat_cdm_ev_msg(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    struct zwb_cdm_event e;
    int idx;
    if (!argc || zwb_widevine_event_get((int)args[0].u.number, &e) != 0)
        return mk_cstr(j, "");
    idx = zjs_intern(j, (const char *)e.msg, e.msg_len);
    return idx < 0 ? mk_cstr(j, "") : mk_str((uint32_t)idx);
}
static struct zjs_val nat_cdm_ev_msgtype(struct zjs *j, const struct zjs_val *args,
                                         uint32_t argc) {
    struct zwb_cdm_event e;
    if (!argc || zwb_widevine_event_get((int)args[0].u.number, &e) != 0)
        return mk_num(0);
    return mk_num(e.msg_type);
}
static struct zjs_val nat_cdm_ev_key(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    struct zwb_cdm_event e;
    if (!argc || zwb_widevine_event_get((int)args[0].u.number, &e) != 0)
        return mk_num(0);
    return mk_num(e.has_usable_key);
}
static struct zjs_val nat_cdm_ev_exc(struct zjs *j, const struct zjs_val *args,
                                     uint32_t argc) {
    struct zwb_cdm_event e;
    if (!argc || zwb_widevine_event_get((int)args[0].u.number, &e) != 0)
        return mk_num(0);
    return mk_num(e.exception);
}
static struct zjs_val nat_cdm_ev_clear(struct zjs *j, const struct zjs_val *args,
                                       uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    zwb_widevine_events_clear();
    return mk_num(0);
}


/* ---- localStorage natives (per-origin, host-backed) ------------------- */

static struct zjs_val nat_ls_get(struct zjs *j, const struct zjs_val *args,
                                 uint32_t argc) {
    char buf[2048];
    int n = -1;
    buf[0] = 0;
    if (argc && g_host.ls_get) {
        char key[256];
        val_str(j, args[0], key, sizeof(key));
        if (key[0])
            n = g_host.ls_get(g_host.ud, g_page_url, key, buf, sizeof(buf));
    }
    if (n < 0)
        return mk_null();
    {
        int idx = zjs_intern(j, buf, (uint32_t)n);
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
}

static struct zjs_val nat_ls_set(struct zjs *j, const struct zjs_val *args,
                                 uint32_t argc) {
    char key[256], val[2048];
    if (argc < 2 || !g_host.ls_set)
        return mk_bool(0);
    val_str(j, args[0], key, sizeof(key));
    val_str(j, args[1], val, sizeof(val));
    if (!key[0])
        return mk_bool(0);
    return mk_bool(g_host.ls_set(g_host.ud, g_page_url, key, val) == 0);
}

static struct zjs_val nat_ls_del(struct zjs *j, const struct zjs_val *args,
                                 uint32_t argc) {
    char key[256];
    if (!argc || !g_host.ls_del)
        return mk_bool(0);
    val_str(j, args[0], key, sizeof(key));
    return mk_bool(g_host.ls_del(g_host.ud, g_page_url, key) == 0);
}

static struct zjs_val nat_ls_clear(struct zjs *j, const struct zjs_val *args,
                                   uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    return mk_bool(g_host.ls_clear &&
                   g_host.ls_clear(g_host.ud, g_page_url) == 0);
}

static struct zjs_val nat_ls_len(struct zjs *j, const struct zjs_val *args,
                                 uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    return mk_num((double)(g_host.ls_len ? g_host.ls_len(g_host.ud, g_page_url)
                                         : 0));
}

static struct zjs_val nat_ls_key(struct zjs *j, const struct zjs_val *args,
                                 uint32_t argc) {
    char buf[256];
    int n = -1;
    buf[0] = 0;
    if (argc && g_host.ls_key) {
        int idx = (int)args[0].u.number;
        n = g_host.ls_key(g_host.ud, g_page_url, idx, buf, sizeof(buf));
    }
    if (n <= 0)
        return mk_null();
    {
        int idx = zjs_intern(j, buf, (uint32_t)n);
        return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
    }
}


/* ---- MediaSource (MSE-lite) natives ----------------------------------- */

#define ZJS_MS_MAX 4
#define ZJS_MS_BUF_MAX (2u * 1024u * 1024u)
static uint8_t g_ms_buf[ZJS_MS_BUF_MAX];
static uint32_t g_ms_len;
static int g_ms_open_id = -1; /* ms id whose sourceopen must fire */
static int g_ms_next_id = 1;

static struct zjs_val nat_ms_new(struct zjs *j, const struct zjs_val *args,
                                 uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    g_ms_len = 0;
    return mk_num((double)(g_ms_next_id++));
}

static struct zjs_val nat_ms_open(struct zjs *j, const struct zjs_val *args,
                                  uint32_t argc) {
    (void)j;
    (void)argc;
    if (g_ms_open_id < 0) {
        g_ms_open_id = (int)args[0].u.number;
        g_dirty = 1;
    }
    return mk_bool(1);
}

/* appendBuffer(bytes as string) — binary string; may be called repeatedly */
static struct zjs_val nat_ms_append(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    uint32_t slen = 0;
    const char *st;
    if (argc < 2)
        return mk_bool(0);
    st = val_str_buf(j, args[1], &slen);
    if (!st || g_ms_len + slen > ZJS_MS_BUF_MAX)
        return mk_bool(0);
    memcpy(g_ms_buf + g_ms_len, st, slen);
    g_ms_len += slen;
    return mk_bool(1);
}

static struct zjs_val nat_ms_bytes(struct zjs *j, const struct zjs_val *args,
                                   uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    return mk_num((double)g_ms_len);
}

/* the browser calls this when a <video src="blob:..."> is clicked: writes
 * the accumulated fMP4 to a temp file and reports the path */
char g_ms_tmp_path[512];
int zwjs_ms_take_pending(void) {
    int v = g_ms_open_id;
    g_ms_open_id = -1;
    return v;
}
uint32_t zwjs_ms_data(const uint8_t **out) {
    *out = g_ms_buf;
    return g_ms_len;
}
void zwjs_ms_reset(void) { g_ms_len = 0; }

/* atob: base64 -> binary string (fMP4 init segments travel as base64 in
 * JS text form in this engine — no typed arrays) */
static struct zjs_val nat_atob(struct zjs *j, const struct zjs_val *args,
                               uint32_t argc) {
    static const char tbl[256] = {
        ['A'] = 0,  ['B'] = 1,  ['C'] = 2,  ['D'] = 3,  ['E'] = 4,
        ['F'] = 5,  ['G'] = 6,  ['H'] = 7,  ['I'] = 8,  ['J'] = 9,
        ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14,
        ['P'] = 15, ['Q'] = 16, ['R'] = 17, ['S'] = 18, ['T'] = 19,
        ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23, ['Y'] = 24,
        ['Z'] = 25, ['a'] = 26, ['b'] = 27, ['c'] = 28, ['d'] = 29,
        ['e'] = 30, ['f'] = 31, ['g'] = 32, ['h'] = 33, ['i'] = 34,
        ['j'] = 35, ['k'] = 36, ['l'] = 37, ['m'] = 38, ['n'] = 39,
        ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44,
        ['t'] = 45, ['u'] = 46, ['v'] = 47, ['w'] = 48, ['x'] = 49,
        ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53, ['2'] = 54,
        ['3'] = 55, ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59,
        ['8'] = 60, ['9'] = 61, ['+'] = 62, ['/'] = 63};
    char in[4096], out[3072];
    uint32_t slen = 0, o = 0, i, v = 0;
    const char *st;
    int nb = 0;
    int idx;
    if (!argc)
        return mk_null();
    st = val_str_buf(j, args[0], &slen);
    if (!st || slen >= sizeof(in))
        return mk_null();
    memcpy(in, st, slen);
    in[slen] = 0;
    for (i = 0; i < slen; ++i) {
        char c = in[i];
        int d;
        if (c == '=')
            break;
        if (c <= 0 || (c != '+' && c != '/' &&
                       !(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z') &&
                       !(c >= 'a' && c <= 'z')))
            continue;
        d = tbl[(unsigned char)c];
        v = (v << 6) | (uint32_t)d;
        nb += 6;
        if (nb >= 8) {
            nb -= 8;
            if (o < sizeof(out))
                out[o++] = (char)((v >> nb) & 0xff);
        }
    }
    idx = zjs_intern(j, out, o);
    return idx < 0 ? mk_null() : mk_str((uint32_t)idx);
}

/* ---- natives -------------------------------------------------------- */

static struct zjs_val nat_log(struct zjs *j, const struct zjs_val *args,
                              uint32_t argc) {
    char buf[256];
    size_t o = 0;
    uint32_t i;
    for (i = 0; i < argc && o + 32 < sizeof(buf); ++i) {
        if (i)
            buf[o++] = ' ';
        val_str(j, args[i], buf + o, sizeof(buf) - o);
        o = strlen(buf);
    }
    buf[o] = 0;
    snprintf(g_js_log, sizeof(g_js_log), "%s", buf);
    {
        char st[300];
        snprintf(st, sizeof(st), "JS: %s", buf);
        j_status(st);
    }
    return mk_undef();
}

static struct zjs_val nat_alert(struct zjs *j, const struct zjs_val *args,
                                uint32_t argc) {
    char buf[200];
    val_str(j, argc ? args[0] : mk_undef(), buf, sizeof(buf));
    snprintf(g_js_log, sizeof(g_js_log), "alert: %s", buf);
    {
        char st[300];
        snprintf(st, sizeof(st), "JS alert: %s", buf);
        j_status(st);
    }
    return mk_undef();
}

static struct zjs_val nat_dom_find(struct zjs *j, const struct zjs_val *args,
                                   uint32_t argc) {
    char id[128];
    (void)j;
    if (!argc)
        return mk_null();
    val_str(j, args[0], id, sizeof(id));
    {
        int32_t n = dom_find_id(g_dom, id);
        return n < 0 ? mk_null() : mk_num((double)n);
    }
}

static struct zjs_val nat_dom_query(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    char sel[128];
    if (!argc)
        return mk_null();
    val_str(j, args[0], sel, sizeof(sel));
    {
        int32_t n = dom_query(g_dom, sel);
        return n < 0 ? mk_null() : mk_num((double)n);
    }
}

static struct zjs_val nat_dom_get_text(struct zjs *j,
                                       const struct zjs_val *args,
                                       uint32_t argc) {
    static char buf[2048];
    int n;
    (void)j;
    if (!argc || !g_dom)
        return mk_null();
    n = val_node(args[0]);
    if (!dom_valid(g_dom, n))
        return mk_null();
    dom_text(g_dom, (uint16_t)n, buf, sizeof(buf));
    return mk_cstr(j, buf);
}

static struct zjs_val nat_dom_set_text(struct zjs *j,
                                       const struct zjs_val *args,
                                       uint32_t argc) {
    char buf[2048];
    int n;
    (void)j;
    if (argc < 2 || !g_dom)
        return mk_bool(0);
    n = val_node(args[0]);
    if (!dom_valid(g_dom, n))
        return mk_bool(0);
    val_str(j, args[1], buf, sizeof(buf));
    dom_set_text(g_dom, (uint16_t)n, buf);
    return mk_bool(1);
}

static struct zjs_val nat_dom_get_html(struct zjs *j,
                                       const struct zjs_val *args,
                                       uint32_t argc) {
    static char buf[4096];
    int n;
    (void)j;
    if (!argc || !g_dom)
        return mk_null();
    n = val_node(args[0]);
    if (!dom_valid(g_dom, n))
        return mk_null();
    dom_inner_html(g_dom, (uint16_t)n, buf, sizeof(buf));
    return mk_cstr(j, buf);
}

static struct zjs_val nat_dom_set_html(struct zjs *j,
                                       const struct zjs_val *args,
                                       uint32_t argc) {
    char buf[4096];
    int n;
    if (argc < 2 || !g_dom)
        return mk_bool(0);
    n = val_node(args[0]);
    if (!dom_valid(g_dom, n))
        return mk_bool(0);
    val_str(j, args[1], buf, sizeof(buf));
    return mk_bool(graft_html(g_dom, (uint16_t)n, buf, 1) == 0);
}

static struct zjs_val nat_dom_append_body(struct zjs *j,
                                          const struct zjs_val *args,
                                          uint32_t argc) {
    char buf[4096];
    if (!argc || !g_dom)
        return mk_bool(0);
    val_str(j, args[0], buf, sizeof(buf));
    dom_append_body(g_dom, buf);
    return mk_bool(1);
}

static struct zjs_val nat_dom_title(struct zjs *j, const struct zjs_val *args,
                                    uint32_t argc) {
    char buf[128];
    (void)args;
    (void)argc;
    if (!g_dom)
        return mk_cstr(j, "");
    buf[0] = 0;
    zd_webdom_title(g_dom, buf, sizeof(buf));
    return mk_cstr(j, buf);
}

static struct zjs_val nat_dom_set_title(struct zjs *j,
                                        const struct zjs_val *args,
                                        uint32_t argc) {
    (void)j;
    if (!argc)
        return mk_bool(0);
    val_str(j, args[0], g_title_pending, sizeof(g_title_pending));
    g_has_title = 1;
    return mk_bool(1);
}

static struct zjs_val nat_nav(struct zjs *j, const struct zjs_val *args,
                              uint32_t argc) {
    (void)j;
    if (!argc)
        return mk_bool(0);
    val_str(j, args[0], g_nav_pending, sizeof(g_nav_pending));
    g_has_nav = g_nav_pending[0] != 0;
    return mk_bool(1);
}

static struct zjs_val nat_now(struct zjs *j, const struct zjs_val *args,
                              uint32_t argc) {
    (void)j;
    (void)args;
    (void)argc;
    return mk_num((double)j_now());
}

/* ---- bootstrap JS ---------------------------------------------------
 * Builds document / window / console / location / setTimeout on top of
 * the natives above.  Plain ES5-subset that zjs fully supports.  NUL
 * terminator uses null throughout (the engine distinguishes null from
 * 0); functions are declared before use because the top level executes
 * in order. */
static const char g_bootstrap[] =
    "var __elist = null;"
    "var __tlist = null;"
    "var __doclist = null;"
    "function __mkEl(n){"
    "  if (n == null) return null;"
    "  var t = __dom_get_text(n);"
    "  if (t == null) t = '';"
    "  var h = __dom_get_html(n);"
    "  if (h == null) h = '';"
    "  var e = {__n: n, textContent: t, innerHTML: h,"
    "           __t0: t, __h0: h, value: '', onclick: null,"
    "           className: __dom_get_attr(n, 'class'),"
    "           __c0: __dom_get_attr(n, 'class'),"
    "           style: {color: '', backgroundColor: '', fontWeight: '',"
    "                   fontSize: '', textAlign: '', display: ''},"
    "           __s0: {color: '', backgroundColor: '', fontWeight: '',"
    "                  fontSize: '', textAlign: '', display: ''},"
    "           __l: null, __next: __elist};"
    "  e.addEventListener = function(tp, f){"
    "    this.__l = {t: tp, f: f, __next: this.__l};"
    "  };"
    "  e.removeEventListener = function(tp, f){"
    "    var l = this.__l; var prev = null;"
    "    while (l != null){"
    "      if (l.t == tp && l.f == f){"
    "        if (prev == null){ this.__l = l.__next; } else { prev.__next = l.__next; }"
    "        return 1;"
    "      }"
    "      prev = l; l = l.__next;"
    "    }"
    "    return 0;"
    "  };"
    "  e.appendChild = function(c){"
    "    if (c != null) { __dom_append(this.__n, c.__n); }"
    "    return c;"
    "  };"
    "  e.removeChild = function(c){"
    "    if (c != null) { __dom_remove(c.__n); }"
    "    return c;"
    "  };"
    "  e.setAttribute = function(k, v){ __dom_set_attr(this.__n, k, v); };"
    "  e.getAttribute = function(k){ return __dom_get_attr(this.__n, k); };"
    "  e.classList = {"
    "    add: function(c){"
    "      var cur = '' + __dom_get_attr(this.__n, 'class');"
    "      var parts = cur.split(' '); var i;"
    "      for (i = 0; i < parts.length; ++i){ if (parts[i] == c){ return 1; } }"
    "      __dom_set_attr(this.__n, 'class', cur == '' ? c : cur + ' ' + c);"
    "      return 1; },"
    "    remove: function(c){"
    "      var cur = '' + __dom_get_attr(this.__n, 'class');"
    "      var parts = cur.split(' '); var out = ''; var i;"
    "      for (i = 0; i < parts.length; ++i){"
    "        if (parts[i] != c && parts[i] != ''){ out = out == '' ? parts[i] : out + ' ' + parts[i]; }"
    "      }"
    "      __dom_set_attr(this.__n, 'class', out);"
    "      return 1; },"
    "    contains: function(c){"
    "      var cur = '' + __dom_get_attr(this.__n, 'class');"
    "      var parts = cur.split(' '); var i;"
    "      for (i = 0; i < parts.length; ++i){ if (parts[i] == c){ return true; } }"
    "      return false; },"
    "    toggle: function(c){"
    "      if (this.contains(c)){ this.remove(c); return false; }"
    "      this.add(c); return true; }};"
    "  e.classList.__n = n;"
    "  e.getContext = function(type){ return __getCtx(type, this); };"
    "  __elist = e;"
    "  return e;"
    "}"
    "function __getById(id){ return __mkEl(__dom_find(id)); }"
    "function __query(sel){ return __mkEl(__dom_query(sel)); }"
    "function __createEl(tag){ return __mkEl(__dom_create(tag)); }"
    "function __write(s){ __dom_append_body(s); }"
    "function __drain(){"
    "  var e = __elist;"
    "  while (e != null){"
    "    if (e.textContent != e.__t0){"
    "      __dom_set_text(e.__n, e.textContent); e.__t0 = e.textContent; }"
    "    if (e.innerHTML != e.__h0){"
    "      __dom_set_html(e.__n, e.innerHTML); e.__h0 = e.innerHTML; }"
    "    if (e.className != e.__c0){"
    "      __dom_set_attr(e.__n, 'class', e.className); e.__c0 = e.className; }"
    "    if (e.style.color != e.__s0.color){"
    "      __dom_set_style(e.__n, 'color', e.style.color); e.__s0.color = e.style.color; }"
    "    if (e.style.backgroundColor != e.__s0.backgroundColor){"
    "      __dom_set_style(e.__n, 'background-color', e.style.backgroundColor); e.__s0.backgroundColor = e.style.backgroundColor; }"
    "    if (e.style.fontWeight != e.__s0.fontWeight){"
    "      __dom_set_style(e.__n, 'font-weight', e.style.fontWeight); e.__s0.fontWeight = e.style.fontWeight; }"
    "    if (e.style.fontSize != e.__s0.fontSize){"
    "      __dom_set_style(e.__n, 'font-size', e.style.fontSize); e.__s0.fontSize = e.style.fontSize; }"
    "    if (e.style.textAlign != e.__s0.textAlign){"
    "      __dom_set_style(e.__n, 'text-align', e.style.textAlign); e.__s0.textAlign = e.style.textAlign; }"
    "    if (e.style.display != e.__s0.display){"
    "      __dom_set_style(e.__n, 'display', e.style.display); e.__s0.display = e.style.display; }"
    "    e = e.__next;"
    "  }"
    "}"
    "function __fire(n){"
    "  var e = __elist;"
    "  while (e != null){"
    "    if (e.__n == n){"
    "      var l = e.__l;"
    "      while (l != null){"
    "        if (l.t == 'click'){ l.f(); return 1; }"
    "        l = l.__next;"
    "      }"
    "      if (e.onclick != null){ e.onclick(); return 1; }"
    "      return 0;"
    "    }"
    "    e = e.__next;"
    "  }"
    "  return 0;"
    "}"
    "function __fire_doc(type){"
    "  var l = __doclist;"
    "  var n = 0;"
    "  while (l != null){"
    "    if (l.t == type){ l.f(); n = n + 1; }"
    "    l = l.__next;"
    "  }"
    "  return n;"
    "}"
    "function setTimeout(fn, ms){"
    "  __tlist = {fn: fn, at: __now() + ms, __next: __tlist};"
    "  return 0;"
    "}"
    "function __tick(){"
    "  var now = __now();"
    "  var due = null;"
    "  var rest = null;"
    "  var t = __tlist;"
    "  __tlist = null;"
    "  while (t != null){"
    "    if (t.at <= now){ due = {fn: t.fn, __next: due}; }"
    "    else { rest = {fn: t.fn, at: t.at, __next: rest}; }"
    "    t = t.__next;"
    "  }"
    "  while (rest != null){"
    "    __tlist = {fn: rest.fn, at: rest.at, __next: __tlist};"
    "    rest = rest.__next;"
    "  }"
    "  var n = 0;"
    "  while (due != null){"
    "    var f = due.fn;"
    "    due = due.__next;"
    "    f();"
    "    n = n + 1;"
    "  }"
    "  __post();"
    "  return n;"
    "}"
    "function __post(){"
    "  if (document.title != document.__t0){"
    "    __dom_set_title(document.title); document.__t0 = document.title; }"
    "  if (location.href != location.__h0){"
    "    __nav(location.href); location.__h0 = location.href; }"
    "  if (document.cookie != document.__ck0){"
    "    __cookie_set(document.cookie); document.__ck0 = document.cookie; }"
    "  __drain();"
    "}"
    "function __load_evt(){"
    "  if (window.onload != null){ window.onload(); }"
    "}"
    "function __docAdd(t, f){ __doclist = {t: t, f: f, __next: __doclist}; }"
    "var document = {title: __cur_title, __t0: __cur_title,"
    "                getElementById: __getById, querySelector: __query,"
    "                createElement: __createEl,"
    "                addEventListener: __docAdd,"
    "                write: __write, cookie: __cookie_get(),"
    "                readyState: 'complete'};"
    "document.__ck0 = document.cookie;"
    "document.body = __mkEl(__dom_body());"
    "var console = {log: __log, info: __log, warn: __log, error: __log};"
    "var location = {href: __cur_url, __h0: __cur_url,"
    "                reload: function(){ __nav(__cur_url); },"
    "                assign: function(u){ __nav(u); }};"
    "var navigator = {userAgent: __ua(), appName: 'Netscape',"
    "                language: 'en-US', languages: ['en-US'],"
    "                platform: 'Win32', cookieEnabled: true,"
    "                onLine: true, vendor: 'ZeroBrowser'};"
    "var screen = {width: 1024, height: 768, availWidth: 1024,"
    "              availHeight: 728, colorDepth: 24};"
    "var localStorage = {"
    "  getItem: function(k){ return __ls_get(k); },"
    "  setItem: function(k, v){ __ls_set(k, '' + v); this.length = __ls_len(); },"
    "  removeItem: function(k){ __ls_del(k); this.length = __ls_len(); },"
    "  clear: function(){ __ls_clear(); this.length = __ls_len(); },"
    "  key: function(i){ return __ls_key(i); },"
    "  length: __ls_len()};"
    "var sessionStorage = localStorage;"
    "var history = {length: 1, state: null,"
    "  pushState: function(s, t, u){ if (u != null){ __nav(u); } return 1; },"
    "  replaceState: function(s, t, u){ return 1; },"
    "  back: function(){ return 1; }, forward: function(){ return 1; },"
    "  go: function(n){ return 1; }};"
    "window.history = history;"
    "window.scrollTo = function(x, y){ return 1; };"
    "window.scrollBy = function(x, y){ return 1; };"
    "window.innerWidth = 1000; window.innerHeight = 600;"
    "window.pageXOffset = 0; window.pageYOffset = 0;"
    "function __thenable(v){"
    "  return {__v: v,"
    "    then: function(cb){ var r = cb(this.__v); return __thenable(r); },"
    "    catch: function(cb){ return this; }};"
    "}"
    "function __cdmFire(sess, t, ev){"
    "  if (t == 'message' && sess.onmessage != null){ sess.onmessage(ev); }"
    "  if (t == 'keystatuseschange' && sess.onkeystatuseschange != null){"
    "    sess.onkeystatuseschange(ev); }"
    "  var l = sess.__l;"
    "  while (l != null){"
    "    if (l.t == t){ l.f(ev); }"
    "    l = l.__next;"
    "  }"
    "}"
    "function __cdmDrain(sess){"
    "  var n = __cdm_ev_n(); var i;"
    "  for (i = 0; i < n; i++){"
    "    var t = __cdm_ev_type(i);"
    "    if (t == 1){ var sid = __cdm_ev_sid(i); if (sid != ''){ sess.sessionId = sid; } }"
    "    if (t == 2){"
    "      var ev = {type: 'message', messageType: 'license-request',"
    "                message: __cdm_ev_msg(i)};"
    "      var mt = __cdm_ev_msgtype(i);"
    "      if (mt == 1){ ev.messageType = 'license-renewal'; }"
    "      if (mt == 2){ ev.messageType = 'license-release'; }"
    "      if (mt == 3){ ev.messageType = 'individualization-request'; }"
    "      __cdmFire(sess, 'message', ev);"
    "    }"
    "    if (t == 5){ sess.keystatus = 'usable';"
    "      __cdmFire(sess, 'keystatuseschange', {type: 'keystatuseschange'}); }"
    "    if (t == 6){ sess.closed = true; }"
    "  }"
    "  __cdm_ev_clear();"
    "}"
    "function __mkSession(ks){"
    "  var real = __cdm_ready();"
    "  var s = {sessionId: 'zbsess', keySystem: ks, expiration: 0,"
    "    closed: false, onmessage: null, onkeystatuseschange: null,"
    "    keystatus: 'usable', __l: null,"
    "    addEventListener: function(t, f){ this.__l = {t: t, f: f, __next: this.__l}; },"
    "    removeEventListener: function(t, f){ return 0; },"
    "    generateRequest: function(initType, initData){"
    "      this.closed = false;"
    "      if (real){"
    "        __cdm_req(initData);"
    "        __cdmDrain(this);"
    "        return 1;"
    "      }"
    "      var ev = {type: 'message', messageType: 'license-request',"
    "                message: initData};"
    "      if (this.onmessage != null){ this.onmessage(ev); }"
    "      var l = this.__l;"
    "      while (l != null){"
    "        if (l.t == 'message'){ l.f(ev); }"
    "        l = l.__next;"
    "      }"
    "    },"
    "    update: function(resp){"
    "      if (real){"
    "        __cdm_upd(this.sessionId, resp);"
    "        __cdmDrain(this);"
    "        return 1;"
    "      }"
    "      if (this.onkeystatuseschange != null){ this.onkeystatuseschange({}); }"
    "    },"
    "    close: function(){ if (real){ __cdm_close(this.sessionId); } this.closed = true; },"
    "    remove: function(){ if (real){ __cdm_close(this.sessionId); } this.closed = true; }};"
    "  return s;"
    "}"
    "function __mkMediaKeys(ks){"
    "  return {__ks: ks,"
    "    setServerCertificate: function(c){ return __thenable(true); },"
    "    createSession: function(type){ return __mkSession(this.__ks); }};"
    "}"
    "navigator.requestMediaKeySystemAccess = function(ks, cfg){"
    "  if (ks == 'com.widevine.alpha' || ks == 'com.widevine.alpha.experiment'){"
    "    if (__cdm_available()){"
    "      var acc = {__ks: ks,"
    "        createMediaKeys: function(){ return __thenable(__mkMediaKeys(this.__ks)); }};"
    "      acc.keySystem = ks;"
    "      return __thenable(acc);"
    "    }"
    "  }"
    "  return {__v: null,"
    "    then: function(cb){ return this; },"
    "    catch: function(cb){ cb({name: 'NotSupportedError'}); return this; }};"
    "};"
    "navigator.mediaCapabilities = {"
    "  decodingInfo: function(cfg){"
    "    var vmime = '';"
    "    if (cfg != null && cfg.video != null && cfg.video.contentType != null){"
    "      vmime = '' + cfg.video.contentType; }"
    "    var ok = true;"
    "    if (vmime != ''){"
    "      var hit = 0;"
    "      if (vmime.indexOf('avc1') >= 0){ hit = 1; }"
    "      if (vmime.indexOf('vp8') >= 0){ hit = 1; }"
    "      if (vmime.indexOf('vp9') >= 0){ hit = 1; }"
    "      if (vmime.indexOf('av01') >= 0){ hit = 1; }"
    "      if (vmime.indexOf('mp4v') >= 0){ hit = 1; }"
    "      ok = (hit == 1);"
    "    }"
    "    return __thenable({supported: ok, smooth: ok, powerEfficient: false});"
    "  }};"
    "var MediaKeys = function(ks){ this.ks = ks; };"
    "var __ms_seq = 0;"
    "function __mkSourceBuffer(msid){"
    "  return {__ms: msid, updating: false, mode: 'segments',"
    "    buffered: {length: 0}, timestampOffset: 0, __l: null,"
    "    addEventListener: function(t, f){ this.__l = {t: t, f: f, __next: this.__l}; },"
    "    removeEventListener: function(t, f){ return 0; },"
    "    appendBuffer: function(data){"
    "      __ms_append(this.__ms, '' + data);"
    "      this.buffered.length = __ms_bytes(this.__ms);"
    "      this.updating = false;"
    "      var ev = {type: 'updateend'};"
    "      var l = this.__l;"
    "      while (l != null){"
    "        if (l.t == 'updateend'){ l.f(ev); }"
    "        l = l.__next;"
    "      }"
    "      if (this.onupdateend != null){ this.onupdateend(ev); }"
    "    },"
    "    remove: function(s, e){ return 1; },"
    "    abort: function(){ return 1; }};"
    "}"
    "function MediaSource(){"
    "  this.__id = __ms_new();"
    "  this.readyState = 'closed';"
    "  this.__l = null;"
    "  this.__bufs = null;"
    "  this.__sb = null;"
    "  this.addEventListener = function(t, f){"
    "    this.__l = {t: t, f: f, __next: this.__l};"
    "  };"
    "  this.removeEventListener = function(t, f){ return 0; };"
    "  this.addSourceBuffer = function(type){"
    "    this.__sb = __mkSourceBuffer(this.__id);"
    "    this.__sb.type = type;"
    "    if (this.__bufs == null){ this.__bufs = []; }"
    "    this.__bufs.push(this.__sb);"
    "    return this.__sb;"
    "  };"
    "  this.removeSourceBuffer = function(sb){ return 1; };"
    "  this.endOfStream = function(){ this.readyState = 'ended'; };"
    "}"
    "MediaSource.__fireOpen = function(ms){"
    "  ms.readyState = 'open';"
    "  var ev = {type: 'sourceopen'};"
    "  if (ms.onsourceopen != null){ ms.onsourceopen(ev); }"
    "  var l = ms.__l;"
    "  while (l != null){"
    "    if (l.t == 'sourceopen'){ l.f(ev); }"
    "    l = l.__next;"
    "  }"
    "};"
    "var URL = {createObjectURL: function(ms){"
    "  if (ms != null && ms.__id != null){"
    "    __ms_open(ms.__id);"
    "    window.__ms_last = ms;"
    "    return 'blob:zeroos-ms-' + ms.__id;"
    "  }"
    "  return 'blob:zeroos-obj';"
    "}, revokeObjectURL: function(u){ return 1; }};"
    "window.MediaSource = MediaSource; window.URL = URL;"
    "window.atob = function(s){ return __atob(s); };"
    "window.btoa = function(s){ return s; };"
    "window.Uint8Array = function(n){ this.length = n; };"
    "window.ArrayBuffer = function(n){ this.byteLength = n; };"
    "var alert = __alert;"
    "var window = {document: document, location: location, console: console,"
    "              alert: __alert, setTimeout: setTimeout, onload: null,"
    "              addEventListener: __docAdd};"
    "var JSON = {parse: __json_parse, stringify: __json_stringify};"
    "function XMLHttpRequest(){"
    "  this.readyState = 0;"
    "  this.status = 0;"
    "  this.responseText = '';"
    "  this.__m = 'GET';"
    "  this.__u = '';"
    "  this.onreadystatechange = null;"
    "  this.onload = null;"
    "}"
    "XMLHttpRequest.prototype = {"
    "  open: function(m, u){ this.__m = m; this.__u = u; this.readyState = 1; },"
    "  setRequestHeader: function(k, v){ },"
    "  getResponseHeader: function(k){ return null; },"
    "  send: function(){"
    "    var t = __fetch(this.__u);"
    "    if (t == null){ this.status = 0; this.responseText = ''; }"
    "    else { this.status = 200; this.responseText = t; }"
    "    this.readyState = 4;"
    "    if (this.onreadystatechange != null){ this.onreadystatechange(); }"
    "    if (this.onload != null){ this.onload(); }"
    "  }"
    "};"
    "function __key(k){"
    "  var n = 0;"
    "  if (window.onkeydown != null){ window.onkeydown({keyCode: k}); n = 1; }"
    "  var l = __doclist;"
    "  while (l != null){"
    "    if (l.t == 'keydown'){ l.f({keyCode: k}); n = n + 1; }"
    "    l = l.__next;"
    "  }"
    "  return n;"
    "}"
    "function fetch(u){ return __fetch(u); }"
    "function requestAnimationFrame(fn){ return setTimeout(fn, 16); }"
    "var Math = {sin: __m_sin, cos: __m_cos, abs: __m_abs, floor: __m_floor,"
    "            sqrt: __m_sqrt, min: __m_min, max: __m_max, pow: __m_pow,"
    "            PI: 3.14159265358979};"
    "var crypto = {sha256: __sha256hex, keccak256: __keccak256hex};"
    "var web3 = {sha3: __keccak256hex, keccak256: __keccak256hex,"
    "            sha256: __sha256hex};"
    "function __mkCtx2d(id){"
    "  var c = {__id: id, fillStyle: '#000000', strokeStyle: '#000000',"
    "           lineWidth: 1,"
    "           fillRect: function(x,y,w,h){"
    "             __c_fill_rect(this.__id, x, y, w, h, __c_parse_color(this.fillStyle)); },"
    "           strokeRect: function(x,y,w,h){"
    "             __c_stroke_rect(this.__id, x, y, w, h, __c_parse_color(this.strokeStyle), this.lineWidth); },"
    "           clearRect: function(x,y,w,h){"
    "             __c_clear_rect(this.__id, x, y, w, h); },"
    "           fillText: function(t,x,y){"
    "             __c_fill_text(this.__id, x, y, t, __c_parse_color(this.fillStyle), 1); },"
    "           setPixel: function(x,y,col){"
    "             __c_fill_rect(this.__id, x, y, 1, 1, __c_parse_color(col)); }"
    "  };"
    "  return c;"
    "}"
    "function __mkCtxGl(id){"
    "  var c = {__id: id,"
    "    clearColor: function(r,g,b){ __c_gl_clearcolor(this.__id, r, g, b); },"
    "    clear: function(){ __c_gl_clear(this.__id); },"
    "    uniformMatrix: function(which, arr){ __c_gl_matrix(this.__id, which, arr); },"
    "    drawArrays: function(pos, col){ __c_gl_draw(this.__id, pos, col); }"
    "  };"
    "  return c;"
    "}"
    "function __getCtx(type, e){"
    "  if (type == '2d'){"
    "    if (e.__c2 == null){ e.__c2 = __mkCtx2d(__canvas_ctx(e.__n, 0)); }"
    "    return e.__c2;"
    "  }"
    "  if (type == 'webgl' || type == 'experimental-webgl'){"
    "    if (e.__cg == null){ e.__cg = __mkCtxGl(__canvas_ctx(e.__n, 1)); }"
    "    return e.__cg;"
    "  }"
    "  return null;"
    "}";

/* ---- page runner ---------------------------------------------------- */

static int run_js(const char *src) {
    struct zjs_val r;
    int rc = zjs_eval(&g_js, src, (uint32_t)strlen(src), &r);
    if (rc < 0)
        g_js.stats.errors++;
    return rc;
}

static void run_scripts_in_dom(struct zd_webdom *d, int *count) {
    static char buf[ZJS_SRC_MAX];
    uint16_t i;
    uint32_t ext_count = 0;
    for (i = 0; i < d->node_count; ++i) {
        const struct zd_webdom_node *nd = &d->nodes[i];
        if (nd->kind != ZD_WEBDOM_ELEMENT || nd->tag != ZD_TAG_SCRIPT)
            continue;
        {
            const char *srcattr = NULL;
            if (zd_webdom_attr_get(d, i, "src", &srcattr) == 0 && srcattr &&
                srcattr[0]) {
                /* external script: fetch via the host hook, capped */
                int flen;
                if (!g_host.fetch) {
                    j_status("JS: external scripts need a fetch hook");
                    continue;
                }
                if (ext_count >= 8) {
                    j_status("JS: too many external scripts (8 max)");
                    continue;
                }
                ext_count++;
                flen = g_host.fetch(g_host.ud, g_page_url, srcattr, buf,
                                    (uint32_t)sizeof(buf) - 1);
                if (flen <= 0) {
                    j_status("JS: could not fetch an external script");
                    continue;
                }
                buf[flen] = 0;
                if (run_js(buf) == 0)
                    (*count)++;
                else
                    j_status("JS: an external script had an error");
                continue;
            }
        }
        dom_text(d, i, buf, sizeof(buf));
        if (!buf[0])
            continue;
        if (run_js(buf) == 0)
            (*count)++;
        else
            j_status("JS: a script on this page had an error");
    }
}

int zwjs_run_page(struct zd_webdom *dom, const char *url, const char *title,
                  const struct zwjs_host *host) {
    struct zjs_val sv;
    char cur_url[1024], cur_title[160];
    int scripts = 0;

    if (host)
        g_host = *host;
    snprintf(g_page_url, sizeof(g_page_url), "%s", url ? url : "");
    g_dom = dom;
    g_dirty = 0;
    g_has_nav = 0;
    g_has_title = 0;
    g_js_log[0] = 0;
    zjs_init(&g_js);
    if (!dom)
        return -1;

    /* natives */
    zjs_register_native(&g_js, "__log", nat_log);
    zjs_register_native(&g_js, "__alert", nat_alert);
    zjs_register_native(&g_js, "__dom_find", nat_dom_find);
    zjs_register_native(&g_js, "__dom_query", nat_dom_query);
    zjs_register_native(&g_js, "__dom_get_text", nat_dom_get_text);
    zjs_register_native(&g_js, "__dom_set_text", nat_dom_set_text);
    zjs_register_native(&g_js, "__dom_get_html", nat_dom_get_html);
    zjs_register_native(&g_js, "__dom_set_html", nat_dom_set_html);
    zjs_register_native(&g_js, "__dom_append_body", nat_dom_append_body);
    zjs_register_native(&g_js, "__dom_title", nat_dom_title);
    zjs_register_native(&g_js, "__dom_set_title", nat_dom_set_title);
    zjs_register_native(&g_js, "__nav", nat_nav);
    zjs_register_native(&g_js, "__now", nat_now);
    zjs_register_native(&g_js, "__dom_create", nat_dom_create);
    zjs_register_native(&g_js, "__dom_append", nat_dom_append);
    zjs_register_native(&g_js, "__dom_remove", nat_dom_remove);
    zjs_register_native(&g_js, "__dom_set_attr", nat_dom_set_attr);
    zjs_register_native(&g_js, "__dom_get_attr", nat_dom_get_attr);
    zjs_register_native(&g_js, "__dom_set_style", nat_dom_set_style);
    zjs_register_native(&g_js, "__dom_body", nat_dom_body);
    zjs_register_native(&g_js, "__fetch", nat_fetch);
    zjs_register_native(&g_js, "__json_parse", nat_json_parse);
    zjs_register_native(&g_js, "__json_stringify", nat_json_stringify);
    zjs_register_native(&g_js, "__c_parse_color", nat_c_parse_color);
    zjs_register_native(&g_js, "__canvas_ctx", nat_canvas_ctx);
    zjs_register_native(&g_js, "__c_fill_rect", nat_c_fill_rect);
    zjs_register_native(&g_js, "__c_stroke_rect", nat_c_stroke_rect);
    zjs_register_native(&g_js, "__c_clear_rect", nat_c_clear_rect);
    zjs_register_native(&g_js, "__c_fill_text", nat_c_fill_text);
    zjs_register_native(&g_js, "__c_gl_clearcolor", nat_c_gl_clearcolor);
    zjs_register_native(&g_js, "__c_gl_clear", nat_c_gl_clear);
    zjs_register_native(&g_js, "__c_gl_matrix", nat_c_gl_matrix);
    zjs_register_native(&g_js, "__c_gl_draw", nat_c_gl_draw);
    zjs_register_native(&g_js, "__sha256hex", nat_sha256hex);
    zjs_register_native(&g_js, "__keccak256hex", nat_keccak256hex);
    zjs_register_native(&g_js, "__m_sin", nat_m_sin);
    zjs_register_native(&g_js, "__m_cos", nat_m_cos);
    zjs_register_native(&g_js, "__m_abs", nat_m_abs);
    zjs_register_native(&g_js, "__m_floor", nat_m_floor);
    zjs_register_native(&g_js, "__m_sqrt", nat_m_sqrt);
    zjs_register_native(&g_js, "__m_min", nat_m_min);
    zjs_register_native(&g_js, "__m_max", nat_m_max);
    zjs_register_native(&g_js, "__m_pow", nat_m_pow);
    zjs_register_native(&g_js, "__ua", nat_ua);
    zjs_register_native(&g_js, "__cookie_get", nat_cookie_get);
    zjs_register_native(&g_js, "__cookie_set", nat_cookie_set);
    /* helper: every native registration must succeed — a silent drop
     * would disable page JS (the ZJS_NATIVES overflow bug class) */
#define REG_NATIVE(name, fn) do { \
        if (zjs_register_native(&g_js, name, fn) < 0) { \
            snprintf(g_js_log, sizeof(g_js_log), "native table full: %s", name); \
        } \
    } while (0)
    REG_NATIVE("__cdm_available", nat_cdm_available);
    REG_NATIVE("__cdm_ready", nat_cdm_ready);
    REG_NATIVE("__cdm_req", nat_cdm_req);
    REG_NATIVE("__cdm_upd", nat_cdm_upd);
    REG_NATIVE("__cdm_close", nat_cdm_close);
    REG_NATIVE("__cdm_ev_n", nat_cdm_ev_n);
    REG_NATIVE("__cdm_ev_type", nat_cdm_ev_type);
    REG_NATIVE("__cdm_ev_sid", nat_cdm_ev_sid);
    REG_NATIVE("__cdm_ev_msg", nat_cdm_ev_msg);
    REG_NATIVE("__cdm_ev_msgtype", nat_cdm_ev_msgtype);
    REG_NATIVE("__cdm_ev_key", nat_cdm_ev_key);
    REG_NATIVE("__cdm_ev_exc", nat_cdm_ev_exc);
    REG_NATIVE("__cdm_ev_clear", nat_cdm_ev_clear);
    REG_NATIVE("__ls_get", nat_ls_get);
    REG_NATIVE("__ls_set", nat_ls_set);
    REG_NATIVE("__ls_del", nat_ls_del);
    REG_NATIVE("__ls_clear", nat_ls_clear);
    REG_NATIVE("__ls_len", nat_ls_len);
    REG_NATIVE("__ls_key", nat_ls_key);
    REG_NATIVE("__ms_new", nat_ms_new);
    REG_NATIVE("__ms_open", nat_ms_open);
    REG_NATIVE("__ms_append", nat_ms_append);
    REG_NATIVE("__ms_bytes", nat_ms_bytes);
    REG_NATIVE("__atob", nat_atob);

    /* __cur_url / __cur_title globals used by the bootstrap */
    snprintf(cur_url, sizeof(cur_url), "%s", url ? url : "");
    snprintf(cur_title, sizeof(cur_title), "%s", title ? title : "");
    sv = mk_cstr(&g_js, cur_url);
    zjs_set_global(&g_js, "__cur_url", sv);
    sv = mk_cstr(&g_js, cur_title);
    zjs_set_global(&g_js, "__cur_title", sv);

    if (run_js(g_bootstrap) < 0) {
        g_live = 0;
        snprintf(g_js_log, sizeof(g_js_log), "bootstrap failed");
        return -1;
    }
    g_live = 1;
    run_scripts_in_dom(dom, &scripts);
    /* document/window event listeners, window.onload, final drain */
    run_js("__fire_doc('DOMContentLoaded');");
    run_js("__fire_doc('load');");
    run_js("__load_evt();");
    run_js("__post();");
    return scripts;
}

int zwjs_active(void) {
    return g_live;
}

/* Fire 'sourceopen' on the page's last MediaSource and drain the DOM.
 * Called by the browser when a <video src="blob:..."> is clicked. */
int zwjs_ms_fire_sourceopen(void) {
    if (!g_live)
        return -1;
    if (run_js("if (window.__ms_last != null){"
               "MediaSource.__fireOpen(window.__ms_last); }") < 0)
        return -1;
    run_js("__drain();");
    return 0;
}

int zwjs_take_dirty(void) {
    int d = g_dirty;
    g_dirty = 0;
    return d;
}

int zwjs_take_nav(char *out, size_t cap) {
    if (!g_has_nav || !out || !cap)
        return 0;
    snprintf(out, cap, "%s", g_nav_pending);
    g_has_nav = 0;
    return 1;
}

int zwjs_take_title(char *out, size_t cap) {
    if (!g_has_title || !out || !cap)
        return 0;
    snprintf(out, cap, "%s", g_title_pending);
    g_has_title = 0;
    return 1;
}

int zwjs_click(struct zd_webdom *dom, int32_t node) {
    char src[96];
    int32_t n = node;
    if (!g_live || !dom || !dom_valid(dom, node))
        return 0;
    g_dom = dom;
    /* walk from the clicked node up through ancestors; first element
     * with a registered onclick handler wins (bubbling-lite) */
    while (n >= 0) {
        snprintf(src, sizeof(src), "__fire(%d);", (int)n);
        {
            struct zjs_val r;
            if (zjs_eval(&g_js, src, (uint32_t)strlen(src), &r) == 0 &&
                r.type == ZJS_T_NUMBER && r.u.number == 1.0) {
                run_js("__post();");
                return 1;
            }
        }
        if (dom->nodes[n].parent == ZD_WEBDOM_NIL ||
            dom->nodes[n].parent == n)
            break;
        n = dom->nodes[n].parent;
    }
    return 0;
}

int zwjs_debug_eval(const char *src, double *out) {
    struct zjs_val r;
    int rc;
    if (!g_live)
        return -99;
    rc = zjs_eval(&g_js, src, (uint32_t)strlen(src), &r);
    if (out) {
        if (r.type == ZJS_T_NUMBER)
            *out = r.u.number;
        else if (r.type == ZJS_T_BOOL)
            *out = r.u.boolean ? 1.0 : 0.0;
        else
            *out = -777.0;
    }
    return rc;
}

int zwjs_pump_timers(struct zd_webdom *dom) {
    int before = g_js.stats.calls ? 0 : 0; /* silence pedantic warnings */
    (void)before;
    if (!g_live || !dom)
        return 0;
    g_dom = dom;
    {
        struct zjs_val r;
        const char *src = "__tick();";
        if (zjs_eval(&g_js, src, (uint32_t)strlen(src), &r) == 0 &&
            r.type == ZJS_T_NUMBER)
            return (int)r.u.number;
    }
    return 0;
}
