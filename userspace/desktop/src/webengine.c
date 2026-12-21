#include <zeroos/desktop/webengine.h>

/* Page pipeline.  See webengine.h. */

static uint32_t cstr_len(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int has_prefix(const char *s, const char *p) {
    while (*p) {
        if (*s != *p) return 0;
        ++s;
        ++p;
    }
    return 1;
}

void wen_init(struct wen_engine *e) {
    zd_memset(e, 0, sizeof *e);
    wd_init(&e->doc);
}

/* Resolves a reference against the page origin.  URLs with a scheme (and any
 * other scheme URL) are kept as they are, so webpolicy can refuse them.
 * Returns the length, or -ZD_EOVERFLOW. */
static int resolve(const struct wen_engine *e, const char *ref, char *out, uint32_t cap) {
    uint32_t i, rl = cstr_len(ref), k = 0, j;
    int has_scheme = 0;
    for (i = 0; i < rl && ref[i] != '/'; ++i)
        if (ref[i] == ':') { has_scheme = 1; break; }
    if (has_scheme) {
        if (rl >= cap) return -ZD_EOVERFLOW;
        zd_memcpy(out, ref, rl + 1);
        return (int)rl;
    }
    if (has_prefix(ref, "//")) {
        /* protocol-relative: take the page scheme */
        for (j = 0; e->origin.scheme[j]; ++j) {
            if (k + 1 >= cap) return -ZD_EOVERFLOW;
            out[k++] = e->origin.scheme[j];
        }
        if (k + 1 + rl >= cap) return -ZD_EOVERFLOW;
        out[k++] = ':';
        zd_memcpy(out + k, ref, rl + 1);
        return (int)(k + rl);
    }
    {
        int n = wp_origin_serialize(&e->origin, out, cap);
        if (n < 0) return -ZD_EOVERFLOW;
        k = (uint32_t)n;
    }
    if (ref[0] == '/') {
        if (k + rl >= cap) return -ZD_EOVERFLOW;
        zd_memcpy(out + k, ref, rl + 1);
        return (int)(k + rl);
    }
    if (k + 1 + rl >= cap) return -ZD_EOVERFLOW;
    out[k++] = '/';
    zd_memcpy(out + k, ref, rl + 1);
    return (int)(k + rl);
}

static void count_decision(struct wen_engine *e, int decision) {
    e->stats.subresources++;
    if (decision == WP_ALLOW) e->stats.allowed++;
    else e->stats.blocked++;
}

static void check_reference(struct wen_engine *e, const char *ref, const char *directive) {
    char url[WEN_RESOLVED_MAX];
    int n = resolve(e, ref, url, sizeof url);
    if (n < 0) {
        /* too long to check: refused, which is the safe outcome */
        count_decision(e, WP_BLOCK_SCHEME);
        return;
    }
    count_decision(e, wp_check_subresource(e->url, url,
                                           e->csp_len ? e->csp : NULL, e->csp_len, directive));
}

static void subresources(struct wen_engine *e) {
    int32_t i;
    for (i = 0; i < (int32_t)e->doc.count; ++i) {
        const struct wd_node *n = &e->doc.nodes[i];
        const char *ref;
        if (n->kind != WD_ELEMENT) continue;
        if (streq(n->tag, "img")) {
            ref = wd_attr(&e->doc, i, "src");
            if (ref && ref[0]) check_reference(e, ref, "img-src");
        } else if (streq(n->tag, "script")) {
            ref = wd_attr(&e->doc, i, "src");
            if (ref && ref[0]) check_reference(e, ref, "script-src");
        } else if (streq(n->tag, "link")) {
            const char *rel = wd_attr(&e->doc, i, "rel");
            ref = wd_attr(&e->doc, i, "href");
            if (rel && streq(rel, "stylesheet") && ref && ref[0])
                check_reference(e, ref, "style-src");
        }
    }
}

static void inline_scripts(struct wen_engine *e) {
    int32_t i;
    for (i = 0; i < (int32_t)e->doc.count; ++i) {
        static char src[ZJS_SRC_MAX];
        const struct wd_node *n = &e->doc.nodes[i];
        int len;
        struct zjs_result res;
        uint32_t out_len = 0;
        int rc;
        if (n->kind != WD_ELEMENT || !streq(n->tag, "script")) continue;
        if (wd_attr(&e->doc, i, "src")) continue;   /* external: not run here */
        e->stats.inline_scripts++;
        if (!wp_csp_allows_inline(e->csp_len ? e->csp : NULL, e->csp_len, "script-src")) {
            e->stats.scripts_blocked++;
            continue;
        }
        len = wd_text_content(&e->doc, i, src, sizeof src);
        if (len < 0) {
            e->stats.script_errors++;
            continue;
        }
        if (e->script_out_len >= WEN_SCRIPT_OUT) {
            rc = zjs_run(&e->vm, src, (uint32_t)len, NULL, 0, &out_len, &res);
        } else {
            rc = zjs_run(&e->vm, src, (uint32_t)len, e->script_out + e->script_out_len,
                         WEN_SCRIPT_OUT - e->script_out_len, &out_len, &res);
        }
        e->stats.scripts_run++;
        if (rc != ZJS_OK) {
            e->stats.script_errors++;
            continue;
        }
        e->script_out_len += out_len;
    }
}

int wen_load(struct wen_engine *e, const char *url, const char *html, uint32_t html_len,
             const char *csp, uint32_t csp_len, uint32_t viewport_w) {
    uint32_t ul;
    int rc;
    if (!e || !url || (!html && html_len)) return -ZD_EINVAL;
    if (csp_len && !csp) return -ZD_EINVAL;
    ul = cstr_len(url);
    if (ul >= WEN_URL_MAX) return -ZD_EOVERFLOW;
    if (wp_origin_parse(url, &e->origin) != 0) return -ZD_EINVAL;
    if (csp_len >= WEN_CSP_MAX) return -ZD_EOVERFLOW;

    /* reset per-page state, keeping the caller's storage */
    zd_memset(&e->stats, 0, sizeof e->stats);
    e->loaded = 0;
    e->script_out_len = 0;
    zd_memcpy(e->url, url, ul + 1);
    zd_memset(e->csp, 0, sizeof e->csp);
    if (csp_len) zd_memcpy(e->csp, csp, csp_len);
    e->csp_len = csp_len;

    rc = wd_parse(&e->doc, html, html_len);
    if (rc != 0) return rc;
    subresources(e);
    inline_scripts(e);
    rc = wl_layout_doc(&e->doc, viewport_w, &e->layout);
    if (rc != 0) return rc;
    e->loaded = 1;
    return 0;
}

const struct wen_stats *wen_stats(const struct wen_engine *e) {
    return &e->stats;
}

const char *wen_script_output(const struct wen_engine *e, uint32_t *len) {
    if (len) *len = e->script_out_len;
    return e->script_out;
}
