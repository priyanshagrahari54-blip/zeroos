/* Flow layout tests (weblayout).  Expected positions are worked out by hand
 * from the model in weblayout.h (8 px per character, 16 px lines). */

#include <zeroos/desktop/weblayout.h>
#include "test_harness.h"

static struct wd_doc g_doc;
static struct wl_layout g_lay;

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int layout(const char *html, uint32_t vw) {
    int rc = wd_parse(&g_doc, html, slen(html));
    if (rc != 0) return rc;
    return wl_layout_doc(&g_doc, vw, &g_lay);
}

static void test_wrap_and_margins(void) {
    /* viewport 80 px = 10 characters per line */
    ZD_CHECK_OK(layout("<p>hello world</p>", 80));
    ZD_CHECK_EQ(g_lay.count, 4u);
    ZD_CHECK_EQ(g_lay.boxes[1].kind, WL_BOX_BLOCK);
    ZD_CHECK_EQ(g_lay.boxes[1].y, 8);      /* top margin */
    ZD_CHECK_EQ(g_lay.boxes[1].h, 32);     /* two lines */
    ZD_CHECK_EQ(g_lay.boxes[2].x, 0);
    ZD_CHECK_EQ(g_lay.boxes[2].y, 8);
    ZD_CHECK_EQ(g_lay.boxes[2].w, 40);
    ZD_CHECK_EQ(g_lay.boxes[2].text_len, 5u);
    ZD_CHECK_EQ(g_lay.boxes[3].y, 24);     /* "world" wrapped */
    ZD_CHECK_EQ(g_lay.boxes[3].x, 0);
    ZD_CHECK_EQ(g_lay.height, 48);         /* 8 + 32 + bottom margin 8 */
}

static void test_adjacent_inline_no_space(void) {
    ZD_CHECK_OK(layout("<b>ab</b>cd", 80));
    ZD_CHECK_EQ(g_lay.boxes[1].x, 0);
    ZD_CHECK_EQ(g_lay.boxes[2].x, 16);    /* no whitespace, no gap */
    ZD_CHECK_EQ(g_lay.boxes[2].y, 0);
}

static void test_whitespace_and_wrap_positions(void) {
    ZD_CHECK_OK(layout("a    b", 80));
    ZD_CHECK_EQ(g_lay.count, 3u);          /* root block, "a", "b" */
    ZD_CHECK_EQ(g_lay.boxes[1].x, 0);
    ZD_CHECK_EQ(g_lay.boxes[2].x, 16);    /* collapsed to one space */

    ZD_CHECK_OK(layout("aaaa bbbb cccc", 80));
    ZD_CHECK_EQ(g_lay.count, 4u);
    ZD_CHECK_EQ(g_lay.boxes[3].x, 0);
    ZD_CHECK_EQ(g_lay.boxes[3].y, 16);
}

static void test_br_and_long_word(void) {
    ZD_CHECK_OK(layout("a<br>b", 80));
    ZD_CHECK_EQ(g_lay.boxes[1].y, 0);
    ZD_CHECK_EQ(g_lay.boxes[2].y, 16);

    /* 64 px = 8 characters: a 12-character word splits 8 + 4 */
    ZD_CHECK_OK(layout("abcdefghijkl", 64));
    ZD_CHECK_EQ(g_lay.count, 3u);
    ZD_CHECK_EQ(g_lay.boxes[1].w, 64);
    ZD_CHECK_EQ(g_lay.boxes[1].text_len, 8u);
    ZD_CHECK_EQ(g_lay.boxes[2].y, 16);
    ZD_CHECK_EQ(g_lay.boxes[2].w, 32);
    ZD_CHECK_EQ(g_lay.boxes[2].text_len, 4u);
}

static void test_replaced_and_rule(void) {
    ZD_CHECK_OK(layout("<img width=20 height=30>", 80));
    ZD_CHECK_EQ(g_lay.boxes[1].kind, WL_BOX_REPLACED);
    ZD_CHECK_EQ(g_lay.boxes[1].w, 20);
    ZD_CHECK_EQ(g_lay.boxes[1].h, 30);
    ZD_CHECK_EQ(g_lay.height, 30);

    /* missing or invalid dimensions fall back to 32 x 16 */
    ZD_CHECK_OK(layout("<img width=abc>", 80));
    ZD_CHECK_EQ(g_lay.boxes[1].w, WL_REPLACED_W);
    ZD_CHECK_EQ(g_lay.boxes[1].h, WL_REPLACED_H);

    ZD_CHECK_OK(layout("<hr>", 80));
    ZD_CHECK_EQ(g_lay.boxes[1].y, 8);
    ZD_CHECK_EQ(g_lay.boxes[1].h, 2);
    ZD_CHECK_EQ(g_lay.height, 18);
}

static void test_blocks_stack_with_margins(void) {
    ZD_CHECK_OK(layout("<p>a</p><p>b</p>", 80));
    ZD_CHECK_EQ(g_lay.boxes[1].y, 8);
    ZD_CHECK_EQ(g_lay.boxes[3].y, 40);     /* 24 + 8 margin + 8 margin */
    ZD_CHECK_EQ(g_lay.boxes[4].y, 40);
    ZD_CHECK_EQ(g_lay.height, 64);
}

static void test_list_indent(void) {
    ZD_CHECK_OK(layout("<ul><li>x</li></ul>", 200));
    ZD_CHECK_EQ(g_lay.boxes[1].kind, WL_BOX_BLOCK);
    ZD_CHECK_EQ(g_lay.boxes[1].x, WL_INDENT);
    ZD_CHECK_EQ(g_lay.boxes[3].x, WL_INDENT);   /* li is not indented again */
    ZD_CHECK_EQ(g_lay.boxes[3].y, 8);

    /* too narrow to indent: content keeps the full width */
    ZD_CHECK_OK(layout("<ul><li>x</li></ul>", 64));
    ZD_CHECK_EQ(g_lay.boxes[1].x, 0);
}

static void test_hidden_elements(void) {
    uint32_t i, texts = 0;
    int32_t first = -1;
    ZD_CHECK_OK(layout("<script>var x</script><title>T</title><style>p{}</style>p", 80));
    for (i = 0; i < g_lay.count; ++i)
        if (g_lay.boxes[i].kind == WL_BOX_TEXT) {
            ++texts;
            if (first < 0) first = (int32_t)i;
        }
    ZD_CHECK_EQ(texts, 1u);
    ZD_CHECK(first >= 0);
    ZD_CHECK_EQ(g_doc.nodes[g_lay.boxes[first].node].kind, WD_TEXT);
    ZD_CHECK_EQ(g_lay.boxes[first].text_len, 1u);
    ZD_CHECK_EQ(g_doc.text[g_lay.boxes[first].text_off], 'p');
}

static void test_hit_test(void) {
    int32_t hello, world;
    ZD_CHECK_OK(layout("<p>hello world</p>", 80));
    hello = 2;
    world = 3;
    ZD_CHECK_EQ(wl_hit_test(&g_lay, 10, 10), hello);
    ZD_CHECK_EQ(wl_hit_test(&g_lay, 10, 30), world);
    ZD_CHECK_EQ(wl_hit_test(&g_lay, 45, 30), -1);     /* past the word */
    ZD_CHECK_EQ(wl_hit_test(&g_lay, 500, 500), -1);
}

static void test_limits_and_errors(void) {
    uint32_t i, n = 0;
    static char big[4096];
    ZD_CHECK_ERR(wl_layout_doc(&g_doc, 10, &g_lay), ZD_EINVAL);
    ZD_CHECK_ERR(wl_layout_doc(&g_doc, WL_VIEW_MAX + 1, &g_lay), ZD_EINVAL);
    ZD_CHECK_ERR(wl_layout_doc(NULL, 80, &g_lay), ZD_EINVAL);

    /* 600 separate words need more than WL_BOXES boxes */
    for (i = 0; i < 600; ++i) {
        big[n++] = 'x';
        big[n++] = ' ';
    }
    ZD_CHECK_OK(wd_parse(&g_doc, big, n));
    ZD_CHECK_ERR(wl_layout_doc(&g_doc, 1024, &g_lay), ZD_ENOSPC);

    ZD_CHECK_EQ(wl_display_of("span"), WL_DISPLAY_INLINE);
    ZD_CHECK_EQ(wl_display_of("div"), WL_DISPLAY_BLOCK);
    ZD_CHECK_EQ(wl_display_of("script"), WL_DISPLAY_NONE);
    ZD_CHECK_EQ(wl_display_of("br"), WL_DISPLAY_BREAK);
}

void zd_test_weblayout_suite(void) {
    ZD_RUN(test_wrap_and_margins);
    ZD_RUN(test_adjacent_inline_no_space);
    ZD_RUN(test_whitespace_and_wrap_positions);
    ZD_RUN(test_br_and_long_word);
    ZD_RUN(test_replaced_and_rule);
    ZD_RUN(test_blocks_stack_with_margins);
    ZD_RUN(test_list_indent);
    ZD_RUN(test_hidden_elements);
    ZD_RUN(test_hit_test);
    ZD_RUN(test_limits_and_errors);
}
