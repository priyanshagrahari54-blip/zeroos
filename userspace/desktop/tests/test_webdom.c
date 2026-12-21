/* Document tree tests (webdom). */

#include <zeroos/desktop/webdom.h>
#include "test_harness.h"

static struct wd_doc g_doc;
static char g_buf[512];

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int parse(const char *html) {
    return wd_parse(&g_doc, html, slen(html));
}

static void test_basic_tree(void) {
    int32_t p, b;
    ZD_CHECK_OK(parse("<html><body><p class=\"lead\">Hi <b>there</b>!</p></body></html>"));
    p = wd_find_tag(&g_doc, "p");
    b = wd_find_tag(&g_doc, "b");
    ZD_CHECK(p != WD_NONE);
    ZD_CHECK(b != WD_NONE);
    ZD_CHECK_EQ(g_doc.nodes[b].parent, p);
    ZD_CHECK_EQ(g_doc.nodes[p].kind, WD_ELEMENT);
    ZD_CHECK(wd_attr(&g_doc, p, "class") != NULL);
    ZD_CHECK_EQ(wd_text_content(&g_doc, p, g_buf, sizeof g_buf), 9);
    ZD_CHECK(slen(g_buf) == 9 && g_buf[0] == 'H' && g_buf[8] == '!');
    ZD_CHECK_EQ(wd_find_tag(&g_doc, "table"), WD_NONE);
}

static void test_attributes(void) {
    int32_t n;
    ZD_CHECK_OK(parse("<a href='/x?a=1' ID=main data-k=bare disabled>go</a>"));
    n = wd_find_tag(&g_doc, "a");
    ZD_CHECK(n != WD_NONE);
    ZD_CHECK(wd_attr(&g_doc, n, "href") != NULL && slen(wd_attr(&g_doc, n, "href")) == 6);
    ZD_CHECK(wd_attr(&g_doc, n, "href") != NULL && wd_attr(&g_doc, n, "href")[0] == '/');
    ZD_CHECK_EQ(wd_find_id(&g_doc, "main"), n);
    ZD_CHECK(wd_attr(&g_doc, n, "data-k") != NULL && wd_attr(&g_doc, n, "data-k")[0] == 'b');
    ZD_CHECK(wd_attr(&g_doc, n, "disabled") != NULL && wd_attr(&g_doc, n, "disabled")[0] == '\0');
    ZD_CHECK(wd_attr(&g_doc, n, "missing") == NULL);
    ZD_CHECK_EQ(wd_find_id(&g_doc, "none"), WD_NONE);
}

static void test_entities(void) {
    int32_t p;
    ZD_CHECK_OK(parse("<p title=\"a&amp;b\">1 &lt; 2 &amp;&amp; &quot;x&quot; &#39;y&#39; &copy;</p>"));
    p = wd_find_tag(&g_doc, "p");
    ZD_CHECK(wd_attr(&g_doc, p, "title") != NULL && slen(wd_attr(&g_doc, p, "title")) == 3);
    ZD_CHECK(wd_attr(&g_doc, p, "title") != NULL && wd_attr(&g_doc, p, "title")[1] == '&');
    ZD_CHECK(wd_text_content(&g_doc, p, g_buf, sizeof g_buf) > 0);
    ZD_CHECK(slen(g_buf) == 23);
    ZD_CHECK(slen(g_buf) >= 2 && g_buf[2] == '<');
    /* the unknown entity is kept literally */
    ZD_CHECK(slen(g_buf) >= 4 && g_buf[slen(g_buf) - 1] == ';');
}

static void test_void_and_self_closing(void) {
    int32_t p;
    ZD_CHECK_OK(parse("<div><img src=a.png><br>text<hr/><span/>tail</div>"));
    p = wd_find_tag(&g_doc, "div");
    ZD_CHECK(p != WD_NONE);
    /* img, br, hr and span are children of div; the text after them too */
    ZD_CHECK(wd_find_tag(&g_doc, "img") != WD_NONE);
    ZD_CHECK_EQ(g_doc.nodes[wd_find_tag(&g_doc, "img")].parent, p);
    ZD_CHECK_EQ(g_doc.nodes[wd_find_tag(&g_doc, "br")].parent, p);
    ZD_CHECK_EQ(g_doc.nodes[wd_find_tag(&g_doc, "span")].parent, p);
    ZD_CHECK_EQ(wd_text_content(&g_doc, p, g_buf, sizeof g_buf), 8);
    ZD_CHECK(slen(g_buf) == 8 && g_buf[4] == 't' && g_buf[7] == 'l');
}

static void test_raw_text_and_skips(void) {
    int32_t s;
    ZD_CHECK_OK(parse("<!DOCTYPE html><!-- <p>hidden</p> --><script>if (a < b) x = '</p>';</script>"
                      "<?pi x?><p>shown</p>"));
    ZD_CHECK_EQ(wd_find_tag(&g_doc, "p") == WD_NONE, 0);
    s = wd_find_tag(&g_doc, "script");
    ZD_CHECK(s != WD_NONE);
    ZD_CHECK_EQ(wd_text_content(&g_doc, s, g_buf, sizeof g_buf) > 0, 1);
    ZD_CHECK(slen(g_buf) == 22);
    /* the comment's <p> is not an element: only one p exists */
    {
        int32_t first = wd_find_tag(&g_doc, "p");
        uint32_t i, count = 0;
        for (i = 0; i < g_doc.count; ++i)
            if (g_doc.nodes[i].kind == WD_ELEMENT && slen(g_doc.nodes[i].tag) == 1 &&
                g_doc.nodes[i].tag[0] == 'p')
                ++count;
        ZD_CHECK_EQ(count, 1u);
        ZD_CHECK(first != WD_NONE);
    }
}

static void test_tolerant_end_tags(void) {
    int32_t d;
    /* unmatched end tags are ignored; unclosed elements close at end of input */
    ZD_CHECK_OK(parse("<div><span>a</i></span></div></p><em>b"));
    d = wd_find_tag(&g_doc, "em");
    ZD_CHECK(d != WD_NONE);
    ZD_CHECK_EQ(g_doc.nodes[d].parent, 0);   /* child of the root, after div */
    ZD_CHECK(wd_find_tag(&g_doc, "span") != WD_NONE);
}

static void test_limits(void) {
    static char big[2000];
    uint32_t i;
    ZD_CHECK_ERR(wd_parse(&g_doc, NULL, 4), ZD_EINVAL);
    ZD_CHECK_ERR(wd_text_content(&g_doc, 0, NULL, 0), ZD_EINVAL);

    /* nesting beyond WD_DEPTH is refused */
    {
        uint32_t n = 0;
        for (i = 0; i < WD_DEPTH + 2; ++i) { big[n++] = '<'; big[n++] = 'i'; big[n++] = '>'; }
        ZD_CHECK_ERR(wd_parse(&g_doc, big, n), ZD_EOVERFLOW);
    }
    /* a node pool that is full is refused, not truncated silently */
    {
        uint32_t n = 0;
        for (i = 0; i < WD_NODES + 4; ++i) { big[n++] = '<'; big[n++] = 'b'; big[n++] = '>';
                                             big[n++] = '<'; big[n++] = '/'; big[n++] = 'b';
                                             big[n++] = '>'; }
        ZD_CHECK_ERR(wd_parse(&g_doc, big, n), ZD_ENOSPC);
    }
    /* text_content reports overflow rather than truncating */
    ZD_CHECK_OK(parse("<p>abcdef</p>"));
    ZD_CHECK_ERR(wd_text_content(&g_doc, wd_find_tag(&g_doc, "p"), g_buf, 4), ZD_EOVERFLOW);
    /* a tag name longer than the limit is refused */
    ZD_CHECK_ERR(parse("<abcdefghijklmnopqrstu>x</abcdefghijklmnopqrstu>"), ZD_EOVERFLOW);
}

static void test_void_list(void) {
    ZD_CHECK_EQ(wd_is_void("br"), 1);
    ZD_CHECK_EQ(wd_is_void("img"), 1);
    ZD_CHECK_EQ(wd_is_void("div"), 0);
}

void zd_test_webdom_suite(void) {
    ZD_RUN(test_basic_tree);
    ZD_RUN(test_attributes);
    ZD_RUN(test_entities);
    ZD_RUN(test_void_and_self_closing);
    ZD_RUN(test_raw_text_and_skips);
    ZD_RUN(test_tolerant_end_tags);
    ZD_RUN(test_limits);
    ZD_RUN(test_void_list);
}
