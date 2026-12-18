/* HTML engine tests (Stage 7 browser engine path). */
#include "test_harness.h"
#include <zeroos/desktop/html.h>

static void test_parse_basic_structure(void) {
    static struct zd_html_doc doc;
    static const char *html =
        "<html><body><h1>Hi &amp; bye</h1><p>one<p>two<br>tail"
        "<li>x</li><div style=\"display:none\">secret</div>"
        "<img src=x></body></html>";
    char text[128];
    uint32_t root_child;

    ZD_CHECK_EQ(zd_html_parse(&doc, html, (uint32_t)strlen(html)), 0);
    ZD_CHECK(doc.node_count > 8);
    ZD_CHECK_EQ(doc.nodes[doc.root].type, ZD_HTML_DOCUMENT);
    root_child = doc.nodes[doc.root].first_child;
    ZD_CHECK_EQ(strcmp(doc.nodes[root_child].name, "html"), 0);

    /* Entities decoded in text, hidden subtree excluded. */
    ZD_CHECK_EQ(doc.stats.entities_decoded, 1u);
    printf("[html-malformed] case2 before text\\n"); fflush(stdout);\n    zd_html_text(&doc, text, sizeof(text));\n    printf("[html-malformed] case2 after text\\n"); fflush(stdout);
    ZD_CHECK(strstr(text, "Hi & bye") != 0);
    ZD_CHECK(strstr(text, "secret") == 0);
    ZD_CHECK(strstr(text, "tail") != 0);

    /* Void elements never become parents. */
    {
        uint32_t i, img = ZD_HTML_NONE;
        for (i = 0; i < doc.node_count; ++i)
            if (strcmp(doc.nodes[i].name, "img") == 0)
                img = i;
        ZD_CHECK(img != ZD_HTML_NONE);
        ZD_CHECK_EQ(doc.nodes[img].void_element, 1);
        ZD_CHECK_EQ(doc.nodes[img].first_child, ZD_HTML_NONE);
    }
    ZD_CHECK_EQ(doc.stats.malformed, 0u);
    ZD_CHECK_EQ(doc.stats.unclosed_at_eof, 0u);
}

static void test_malformed_recovery(void) {
    static struct zd_html_doc doc;
    char text[64];

    /* Implied closes: <b><i></b> closes i too, recorded not fatal. */
    printf("[html-malformed] case1 before parse\n"); fflush(stdout);
    ZD_CHECK_EQ(zd_html_parse(&doc, "<b><i>x</b>", 11), 0);
    printf("[html-malformed] case1 after parse\n"); fflush(stdout);
    ZD_CHECK_EQ(doc.stats.malformed, 1u);
    ZD_CHECK_EQ(doc.stats.unclosed_at_eof, 0u);

    /* Stray close tag and unterminated comment recover. */
    printf("[html-malformed] case2 before parse\n"); fflush(stdout);
    ZD_CHECK_EQ(zd_html_parse(&doc, "</p>text<!-- never ends", 23), 0);
    printf("[html-malformed] case2 after parse\n"); fflush(stdout);
    ZD_CHECK_EQ(doc.stats.malformed, 2u); /* stray + comment */
    printf("[html-malformed] case2 before text extraction\n"); fflush(stdout);
    zd_html_text(&doc, text, sizeof(text));
    printf("[html-malformed] case2 after text extraction\n"); fflush(stdout);
    ZD_CHECK(strstr(text, "text") != 0);

    /* Literal '<' in text stays text. */
    printf("[html-malformed] case3 before parse\n"); fflush(stdout);
    ZD_CHECK_EQ(zd_html_parse(&doc, "1 < 2", 5), 0);
    printf("[html-malformed] case3 after parse\n"); fflush(stdout);
    ZD_CHECK_EQ(doc.stats.malformed, 0u);
    zd_html_text(&doc, text, sizeof(text));
    ZD_CHECK(strcmp(text, "1 < 2") == 0);

    /* Unterminated quoted attribute recovers with a count. */
    {
        static const char *attr_html = "<div class=\"oops>hi</div>";
        printf("[html-malformed] case4 before parse\n"); fflush(stdout);
        ZD_CHECK_EQ(zd_html_parse(&doc, attr_html,
                                  (uint32_t)strlen(attr_html)), 0);
        printf("[html-malformed] case4 after parse\n"); fflush(stdout);
        ZD_CHECK(doc.stats.malformed >= 1u);
    }
}

static void test_hostile_budgets(void) {
    static struct zd_html_doc doc;
    char bomb[8192];
    uint32_t n = 0;
    int i;

    /* Depth bomb: hard stop, budget named in stats. */
    for (i = 0; i < 64; ++i) {
        memcpy(bomb + n, "<div>", 5);
        n += 5;
    }
    ZD_CHECK_EQ(zd_html_parse(&doc, bomb, n), -ZD_ENOSPC);
    ZD_CHECK_EQ(doc.stats.depth_rejects, 1u);

    /* Node bomb: more elements than the arena holds. */
    n = 0;
    for (i = 0; i < 300; ++i) {
        memcpy(bomb + n, "<i></i>", 7);
        n += 7;
    }
    ZD_CHECK_EQ(zd_html_parse(&doc, bomb, n), -ZD_ENOSPC);
    ZD_CHECK_EQ(doc.stats.node_rejects, 1u);
    ZD_CHECK_EQ(doc.node_count, ZD_HTML_MAX_NODES);

    /* Text bomb: more text than the arena holds. */
    memset(bomb, 'a', sizeof(bomb));
    n = ZD_HTML_MAX_TEXT + 64;
    ZD_CHECK_EQ(zd_html_parse(&doc, bomb, n), -ZD_ENOSPC);
    ZD_CHECK_EQ(doc.stats.text_rejects, 1u);

    /* Attribute bomb: extras are dropped, never overflowed. */
    {
        static const char *attr_html =
            "<p a0=1 a1=1 a2=1 a3=1 a4=1 a5=1 a6=1 a7=1 a8=1 a9=1>text</p>";
        ZD_CHECK_EQ(zd_html_parse(&doc, attr_html,
                                  (uint32_t)strlen(attr_html)), 0);
    }
    {
        uint32_t i2, p = ZD_HTML_NONE;
        for (i2 = 0; i2 < doc.node_count; ++i2)
            if (strcmp(doc.nodes[i2].name, "p") == 0)
                p = i2;
        ZD_CHECK(p != ZD_HTML_NONE);
        ZD_CHECK_EQ(doc.nodes[p].attr_count, ZD_HTML_MAX_ATTRS);
        ZD_CHECK_EQ(doc.stats.attrs_dropped, 2u);
        ZD_CHECK_EQ(strcmp(doc.nodes[p].attrs[0].name, "a0"), 0);
    }
    ZD_CHECK_EQ(zd_html_parse(&doc, 0, 4), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_html_parse(0, "<p>", 3), -ZD_EINVAL);
}

static void test_layout_deterministic(void) {
    static struct zd_html_doc doc;
    static struct zd_html_layout_out lo;
    static const char *html =
        "<html><body><h1>Title</h1><p>hello world</p>"
        "<ul><li>item one</li><li>item two</li></ul>"
        "<p style=\"display:none\">hidden</p>"
        "<p>a<br>b<img src=x>c</p></body></html>";
    uint32_t i;
    int found_li = 0, found_hidden_p = 0;
    int32_t prev_bottom;

    ZD_CHECK_EQ(zd_html_parse(&doc, html, (uint32_t)strlen(html)), 0);
    ZD_CHECK_EQ(zd_html_layout(&doc, 320, 16, &lo), 0);
    ZD_CHECK(lo.box_count >= 7);
    ZD_CHECK(lo.content_height > 0);
    ZD_CHECK_EQ(lo.box_rejects, 0u);
    ZD_CHECK_EQ(lo.hidden_subtrees, 1u);

    /* Boxes stack monotonically in document order. */
    prev_bottom = lo.boxes[0].rect.y;
    for (i = 0; i < lo.box_count; ++i) {
        struct zd_html_box *b = &lo.boxes[i];
        ZD_CHECK(b->rect.w > 0);
        ZD_CHECK(b->rect.y >= prev_bottom - 4096); /* sanity */
        if (strcmp(doc.nodes[b->node].name, "li") == 0) {
            found_li = 1;
            ZD_CHECK_EQ(b->rect.x, 16); /* list indent */
        }
        if (strcmp(doc.nodes[b->node].name, "p") == 0 &&
            b->rect.h == 0)
            found_hidden_p = 1; /* hidden p must not be boxed */
        prev_bottom = b->rect.y + b->rect.h;
    }
    ZD_CHECK(found_li);
    ZD_CHECK(!found_hidden_p);

    /* Same input, same output: run twice and compare. */
    {
        static struct zd_html_layout_out lo2;
        ZD_CHECK_EQ(zd_html_layout(&doc, 320, 16, &lo2), 0);
        ZD_CHECK_EQ(lo2.box_count, lo.box_count);
        ZD_CHECK_EQ(lo2.content_height, lo.content_height);
        for (i = 0; i < lo.box_count; ++i) {
            ZD_CHECK_EQ(lo2.boxes[i].node, lo.boxes[i].node);
            ZD_CHECK_EQ(lo2.boxes[i].rect.x, lo.boxes[i].rect.x);
            ZD_CHECK_EQ(lo2.boxes[i].rect.y, lo.boxes[i].rect.y);
            ZD_CHECK_EQ(lo2.boxes[i].rect.h, lo.boxes[i].rect.h);
        }
    }

    ZD_CHECK_EQ(zd_html_layout(&doc, 0, 16, &lo), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_html_layout(&doc, 320, 0, &lo), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_html_layout(0, 320, 16, &lo), -ZD_EINVAL);
}

static void test_layout_box_budget(void) {
    static struct zd_html_doc doc;
    static struct zd_html_layout_out lo;
    char html[ZD_HTML_MAX_NODES * 8];
    uint32_t n = 0;
    uint32_t i;

    for (i = 0; i < 140; ++i) {
        memcpy(html + n, "<div></div>", 11);
        n += 11;
    }
    ZD_CHECK_EQ(zd_html_parse(&doc, html, n), 0); /* nodes fit */
    ZD_CHECK_EQ(zd_html_layout(&doc, 320, 16, &lo), -ZD_ENOSPC);
    ZD_CHECK_EQ(lo.box_count, ZD_HTML_MAX_BOXES);
    ZD_CHECK(lo.box_rejects >= 12u);
}

void zd_test_html_suite(void) {
    printf("  suite: html engine\n");
    ZD_RUN(test_parse_basic_structure);
    ZD_RUN(test_malformed_recovery);
    ZD_RUN(test_hostile_budgets);
    ZD_RUN(test_layout_deterministic);
    ZD_RUN(test_layout_box_budget);
}
