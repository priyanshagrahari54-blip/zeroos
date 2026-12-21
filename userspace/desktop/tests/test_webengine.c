/* Page pipeline tests (webengine): subresource policy, inline scripts under
 * CSP, and layout hand-off.  The engine is static: it is about 40 KB. */

#include <zeroos/desktop/webengine.h>
#include "test_harness.h"

static struct wen_engine g_e;

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int load(const char *url, const char *html, const char *csp, uint32_t vw) {
    wen_init(&g_e);
    return wen_load(&g_e, url, html, slen(html), csp, csp ? slen(csp) : 0, vw);
}

static void test_mixed_content_and_resolution(void) {
    const struct wen_stats *s;
    ZD_CHECK_OK(load("https://example.com/",
                     "<img src=\"http://t.test/a.gif\"><img src=\"/logo.png\">"
                     "<script src=\"https://x.test/s.js\"></script>"
                     "<link rel=\"stylesheet\" href=\"/s.css\">",
                     NULL, 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->subresources, 4u);
    ZD_CHECK_EQ(s->allowed, 3u);
    ZD_CHECK_EQ(s->blocked, 1u);    /* the http image on an https page */
}

static void test_csp_source_lists(void) {
    const struct wen_stats *s;
    ZD_CHECK_OK(load("https://example.com/",
                     "<img src=\"https://cdn.test/a.png\"><img src=\"/b.png\">"
                     "<script src=\"https://cdn.test/s.js\"></script>",
                     "img-src 'self'; script-src 'self'", 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->subresources, 3u);
    ZD_CHECK_EQ(s->allowed, 1u);    /* only same-origin /b.png */
    ZD_CHECK_EQ(s->blocked, 2u);
}

static void test_protocol_relative_and_scheme(void) {
    const struct wen_stats *s;
    ZD_CHECK_OK(load("https://example.com/", "<img src=\"//cdn.test/x.png\">", NULL, 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->allowed, 1u);    /* https:// inherited from the page */

    ZD_CHECK_OK(load("https://example.com/", "<img src=\"javascript:alert(1)\">", NULL, 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->blocked, 1u);    /* non-http scheme is refused */
}

static void test_inline_scripts_run(void) {
    const struct wen_stats *s;
    uint32_t n = 0;
    const char *out;
    ZD_CHECK_OK(load("https://example.com/",
                     "<script>print(\"hi\", 1 + 2);</script><script>print(zz);</script>",
                     NULL, 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->inline_scripts, 2u);
    ZD_CHECK_EQ(s->scripts_run, 2u);
    ZD_CHECK_EQ(s->script_errors, 1u);   /* undeclared name */
    out = wen_script_output(&g_e, &n);
    ZD_CHECK_EQ(n, 5u);
    ZD_CHECK(n == 5 && zd_memcmp(out, "hi 3\n", 5) == 0);
}

static void test_inline_scripts_under_csp(void) {
    const struct wen_stats *s;
    uint32_t n = 0;
    ZD_CHECK_OK(load("https://example.com/", "<script>print(1);</script>",
                     "script-src 'self'", 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->inline_scripts, 1u);
    ZD_CHECK_EQ(s->scripts_blocked, 1u);
    ZD_CHECK_EQ(s->scripts_run, 0u);
    (void)wen_script_output(&g_e, &n);
    ZD_CHECK_EQ(n, 0u);

    /* 'unsafe-inline' under default-src is honoured as the fallback */
    ZD_CHECK_OK(load("https://example.com/", "<script>print(1);</script>",
                     "default-src 'self' 'unsafe-inline'", 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->scripts_run, 1u);
    ZD_CHECK_EQ(s->scripts_blocked, 0u);
}

static void test_external_script_is_checked_not_run(void) {
    const struct wen_stats *s;
    ZD_CHECK_OK(load("https://example.com/", "<script src=\"/app.js\">print(1);</script>",
                     NULL, 320));
    s = wen_stats(&g_e);
    ZD_CHECK_EQ(s->subresources, 1u);
    ZD_CHECK_EQ(s->inline_scripts, 0u);
    ZD_CHECK_EQ(s->scripts_run, 0u);
}

static void test_layout_handoff(void) {
    ZD_CHECK_OK(load("https://example.com/", "<p>hello world</p>", NULL, 80));
    ZD_CHECK(g_e.loaded);
    ZD_CHECK_EQ(g_e.layout.count, 4u);
    ZD_CHECK_EQ(g_e.layout.height, 48);
    ZD_CHECK_EQ(wl_hit_test(&g_e.layout, 10, 30), 3);
}

static void test_errors(void) {
    char long_csp[WEN_CSP_MAX + 2];
    uint32_t i;
    wen_init(&g_e);
    ZD_CHECK_ERR(wen_load(&g_e, "ftp://example.com/", "", 0, NULL, 0, 320), ZD_EINVAL);
    ZD_CHECK_ERR(wen_load(&g_e, NULL, "", 0, NULL, 0, 320), ZD_EINVAL);
    ZD_CHECK_ERR(wen_load(&g_e, "https://example.com/", "", 0, NULL, 4, 320), ZD_EINVAL);
    ZD_CHECK_ERR(wen_load(&g_e, "https://example.com/", "", 0, NULL, 0, 10), ZD_EINVAL);
    for (i = 0; i < WEN_CSP_MAX + 1; ++i) long_csp[i] = 'a';
    long_csp[WEN_CSP_MAX + 1] = '\0';
    ZD_CHECK_ERR(wen_load(&g_e, "https://example.com/", "", 0, long_csp, WEN_CSP_MAX + 1, 320),
                 ZD_EOVERFLOW);
}

void zd_test_webengine_suite(void) {
    ZD_RUN(test_mixed_content_and_resolution);
    ZD_RUN(test_csp_source_lists);
    ZD_RUN(test_protocol_relative_and_scheme);
    ZD_RUN(test_inline_scripts_run);
    ZD_RUN(test_inline_scripts_under_csp);
    ZD_RUN(test_external_script_is_checked_not_run);
    ZD_RUN(test_layout_handoff);
    ZD_RUN(test_errors);
}
