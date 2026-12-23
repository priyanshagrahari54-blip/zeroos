/* zreader — reader-mode article extraction + clean DOM rebuild.
 * Zero heap; bounded walks only. */

#include <zeroos/desktop/zreader.h>

static uint32_t r_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int r_tag_is(uint16_t tag, uint16_t want) {
    return tag == want;
}

/* junk containers: never part of the article */
static int junk_elem(const struct zd_webdom_node *n) {
    if (n->flags & ZD_WEBDOM_F_INERT)
        return 1;
    return r_tag_is(n->tag, ZD_TAG_NAV) || r_tag_is(n->tag, ZD_TAG_HEADER) ||
           r_tag_is(n->tag, ZD_TAG_FOOTER) || r_tag_is(n->tag, ZD_TAG_ASIDE) ||
           r_tag_is(n->tag, ZD_TAG_SCRIPT) || r_tag_is(n->tag, ZD_TAG_STYLE);
}

/* subtree text length + paragraph-ish text node count (iterative DFS,
 * visits each node at most once per call). */
static void subtree_score(const struct zd_webdom *d, uint16_t root,
                          uint32_t *out_len, uint32_t *out_paras) {
    uint16_t stack[ZD_WEBDOM_DEPTH];
    uint32_t sp = 0, len = 0, paras = 0, guard = 0;
    stack[sp++] = root;
    while (sp > 0 && guard++ < ZD_WEBDOM_NODES * 2u) {
        uint16_t idx = stack[--sp];
        const struct zd_webdom_node *n = &d->nodes[idx];
        if (idx != root && n->kind == ZD_WEBDOM_ELEMENT && junk_elem(n))
            continue;
        if (n->kind == ZD_WEBDOM_TEXT) {
            len += n->text_len;
            if (n->text_len >= 24)
                ++paras;
        }
        {
            uint16_t c = n->first_child;
            while (c != ZD_WEBDOM_NIL && c < ZD_WEBDOM_NODES &&
                   sp < ZD_WEBDOM_DEPTH) {
                stack[sp++] = c;
                c = d->nodes[c].next;
            }
        }
    }
    *out_len = len;
    *out_paras = paras;
}

static void copy_trim(char *dst, uint32_t cap, const char *src,
                      uint32_t len) {
    uint32_t a = 0, b = len, k = 0;
    while (a < b && (src[a] == ' ' || src[a] == '\t' || src[a] == '\n' ||
                     src[a] == '\r'))
        ++a;
    while (b > a && (src[b - 1] == ' ' || src[b - 1] == '\t' ||
                     src[b - 1] == '\n' || src[b - 1] == '\r'))
        --b;
    while (a < b && k + 1 < cap) {
        dst[k] = src[a];
        ++k;
        ++a;
    }
    dst[k] = 0;
}

static uint32_t count_words(const char *s) {
    uint32_t n = 0, i = 0, in = 0;
    while (s[i]) {
        if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') {
            in = 0;
        } else if (!in) {
            ++n;
            in = 1;
        }
        ++i;
    }
    return n;
}

int zd_reader_extract(const struct zd_webdom *dom,
                      struct zd_reader_doc *out) {
    uint32_t i, best_len = 0, best_paras = 0, best = ZD_WEBDOM_NIL;
    uint16_t root = ZD_WEBDOM_NIL;
    uint16_t stack[ZD_WEBDOM_DEPTH];
    uint32_t sp = 0, guard = 0;
    if (!dom || !out)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_READER_TITLE; ++i)
        out->title[i] = 0;
    out->block_count = 0;
    out->words = 0;

    /* best scoring container (elements only, junk skipped) */
    for (i = 0; i < dom->node_count && i < ZD_WEBDOM_NODES; ++i) {
        const struct zd_webdom_node *n = &dom->nodes[i];
        uint32_t len, paras;
        if (n->kind != ZD_WEBDOM_ELEMENT || junk_elem(n))
            continue;
        subtree_score(dom, (uint16_t)i, &len, &paras);
        if (len > best_len ||
            (len == best_len && paras > best_paras)) {
            best_len = len;
            best_paras = paras;
            best = (uint16_t)i;
        }
    }
    if (best == ZD_WEBDOM_NIL || best_len < 40)
        return -ZD_ENOENT;
    root = (uint16_t)best;

    /* title: first <title> text, else first heading text */
    out->title[0] = 0;
    {
        uint16_t want[2];
        uint32_t w;
        want[0] = ZD_TAG_TITLE;
        want[1] = ZD_TAG_H1;
        for (w = 0; w < 2 && out->title[0] == 0; ++w) {
            for (i = 0; i < dom->node_count && i < ZD_WEBDOM_NODES; ++i) {
                const struct zd_webdom_node *n = &dom->nodes[i];
                if (n->kind != ZD_WEBDOM_ELEMENT || !r_tag_is(n->tag, want[w]))
                    continue;
                if (n->first_child != ZD_WEBDOM_NIL) {
                    const struct zd_webdom_node *t =
                        &dom->nodes[n->first_child];
                    if (t->kind == ZD_WEBDOM_TEXT && t->text_len > 0) {
                        copy_trim(out->title, ZD_READER_TITLE,
                                  dom->text + t->text_off, t->text_len);
                        break;
                    }
                }
            }
        }
        if (out->title[0] == 0) {
            const char *untitled = "Untitled";
            uint32_t k = 0;
            while (untitled[k]) {
                out->title[k] = untitled[k];
                ++k;
            }
            out->title[k] = 0;
        }
    }

    /* blocks: walk article subtree, emit text crumbs >= 8 chars */
    sp = 0;
    stack[sp++] = root;
    guard = 0;
    while (sp > 0 && guard++ < ZD_WEBDOM_NODES * 2u) {
        uint16_t idx = stack[--sp];
        const struct zd_webdom_node *n = &dom->nodes[idx];
        if (idx != root && n->kind == ZD_WEBDOM_ELEMENT && junk_elem(n))
            continue;
        if (n->kind == ZD_WEBDOM_TEXT && n->text_len >= 8 &&
            out->block_count < ZD_READER_BLOCKS) {
            struct zd_reader_block *b = &out->blocks[out->block_count];
            /* heading flag comes from the parent element */
            b->heading = 0;
            if (n->parent < ZD_WEBDOM_NODES &&
                (dom->nodes[n->parent].flags & ZD_WEBDOM_F_HEADING))
                b->heading = 1;
            copy_trim(b->text, ZD_READER_BLOCK_CAP, dom->text + n->text_off,
                      n->text_len);
            if (b->text[0]) {
                out->words += count_words(b->text);
                out->block_count++;
            }
        }
        {
            /* DFS order preserved: push children right-to-left */
            uint16_t kids[ZD_WEBDOM_DEPTH];
            uint32_t kc = 0, k;
            uint16_t c = n->first_child;
            while (c != ZD_WEBDOM_NIL && c < ZD_WEBDOM_NODES &&
                   kc < ZD_WEBDOM_DEPTH) {
                kids[kc++] = c;
                c = dom->nodes[c].next;
            }
            for (k = kc; k > 0 && sp < ZD_WEBDOM_DEPTH; --k)
                stack[sp++] = kids[k - 1];
        }
    }
    return 0;
}

int zd_reader_to_dom(const struct zd_reader_doc *doc,
                     struct zd_webdom *dom) {
    uint32_t i;
    uint16_t prev = ZD_WEBDOM_NIL;
    if (!doc || !dom)
        return -ZD_EINVAL;
    zd_webdom_init(dom);

    /* helper node builder state lives in dom: node 0 is root */
    dom->node_count = 1;
    dom->nodes[0].kind = ZD_WEBDOM_ROOT;
    dom->nodes[0].first_child = ZD_WEBDOM_NIL;
    dom->nodes[0].last_child = ZD_WEBDOM_NIL;
    dom->nodes[0].next = ZD_WEBDOM_NIL;
    dom->nodes[0].parent = ZD_WEBDOM_NIL;
    dom->nodes[0].attr_first = ZD_WEBDOM_NIL;

    for (i = 0; i <= doc->block_count && i <= ZD_READER_BLOCKS; ++i) {
        const char *txt;
        uint32_t tlen;
        uint16_t el, tx;
        uint8_t heading;
        if (i == 0) {
            txt = doc->title;
            heading = 1;
        } else {
            txt = doc->blocks[i - 1].text;
            heading = doc->blocks[i - 1].heading;
        }
        tlen = r_len(txt);
        if (tlen == 0)
            continue;
        if (dom->node_count + 2 > ZD_WEBDOM_NODES)
            return -ZD_EOVERFLOW;
        if (dom->text_len + tlen + 1 > ZD_WEBDOM_TEXT_CAP)
            break; /* text arena full: remaining blocks dropped */
        el = dom->node_count++;
        tx = dom->node_count++;
        {
            struct zd_webdom_node *en = &dom->nodes[el];
            struct zd_webdom_node *tn = &dom->nodes[tx];
            en->kind = ZD_WEBDOM_ELEMENT;
            en->tag = heading ? (uint16_t)ZD_TAG_H1 : (uint16_t)ZD_TAG_P;
            en->flags = ZD_WEBDOM_F_BLOCK |
                        (heading ? ZD_WEBDOM_F_HEADING : 0);
            en->parent = 0;
            en->first_child = tx;
            en->last_child = tx;
            en->next = ZD_WEBDOM_NIL;
            en->attr_first = ZD_WEBDOM_NIL;
            tn->kind = ZD_WEBDOM_TEXT;
            tn->flags = 0;
            tn->tag = ZD_TAG_UNKNOWN;
            tn->parent = el;
            tn->first_child = ZD_WEBDOM_NIL;
            tn->last_child = ZD_WEBDOM_NIL;
            tn->next = ZD_WEBDOM_NIL;
            tn->attr_first = ZD_WEBDOM_NIL;
            tn->text_off = dom->text_len;
            tn->text_len = tlen;
            for (uint32_t k = 0; k < tlen; ++k)
                dom->text[dom->text_len + k] = txt[k];
            dom->text_len += tlen;
            dom->text[dom->text_len] = 0;
            dom->text_len += 1;
        }
        /* link into root child list */
        if (prev == ZD_WEBDOM_NIL)
            dom->nodes[0].first_child = el;
        else
            dom->nodes[prev].next = el;
        dom->nodes[0].last_child = el;
        prev = el;
    }
    return 0;
}
