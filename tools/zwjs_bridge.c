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

/* ---- natives -------------------------------------------------------- */

static struct zd_webdom *g_dom; /* current page DOM for natives */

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
    "function __mkEl(n){"
    "  if (n == null) return null;"
    "  var t = __dom_get_text(n);"
    "  if (t == null) return null;"
    "  var h = __dom_get_html(n);"
    "  var e = {__n: n, textContent: t, innerHTML: h,"
    "           __t0: t, __h0: h, value: '', onclick: null,"
    "           __next: __elist};"
    "  __elist = e;"
    "  return e;"
    "}"
    "function __getById(id){ return __mkEl(__dom_find(id)); }"
    "function __query(sel){ return __mkEl(__dom_query(sel)); }"
    "function __write(s){ __dom_append_body(s); }"
    "function __drain(){"
    "  var e = __elist;"
    "  while (e != null){"
    "    if (e.textContent != e.__t0){"
    "      __dom_set_text(e.__n, e.textContent); e.__t0 = e.textContent; }"
    "    if (e.innerHTML != e.__h0){"
    "      __dom_set_html(e.__n, e.innerHTML); e.__h0 = e.innerHTML; }"
    "    e = e.__next;"
    "  }"
    "}"
    "function __fire(n){"
    "  var e = __elist;"
    "  while (e != null){"
    "    if (e.__n == n){"
    "      if (e.onclick != null){ e.onclick(); return 1; }"
    "      return 0;"
    "    }"
    "    e = e.__next;"
    "  }"
    "  return 0;"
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
    "  __drain();"
    "}"
    "function __load_evt(){"
    "  if (window.onload != null){ window.onload(); }"
    "}"
    "var document = {title: __cur_title, __t0: __cur_title,"
    "                getElementById: __getById, querySelector: __query,"
    "                write: __write};"
    "var console = {log: __log, info: __log, warn: __log, error: __log};"
    "var location = {href: __cur_url, __h0: __cur_url};"
    "var alert = __alert;"
    "var window = {document: document, location: location, console: console,"
    "              alert: __alert, setTimeout: setTimeout, onload: null};";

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

    /* __cur_url / __cur_title globals used by the bootstrap */
    snprintf(cur_url, sizeof(cur_url), "%s", url ? url : "");
    snprintf(cur_title, sizeof(cur_title), "%s", title ? title : "");
    sv = mk_cstr(&g_js, cur_url);
    zjs_set_global(&g_js, "__cur_url", sv);
    sv = mk_cstr(&g_js, cur_title);
    zjs_set_global(&g_js, "__cur_title", sv);

    if (run_js(g_bootstrap) < 0) {
        g_live = 0;
        return -1;
    }
    g_live = 1;

    run_scripts_in_dom(dom, &scripts);
    /* window.onload then final drain (applies DOM mutations) */
    run_js("__load_evt();");
    run_js("__post();");
    return scripts;
}

int zwjs_active(void) {
    return g_live;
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
