/* Origin, mixed-content, CSP and CORS policy tests (webpolicy). */

#include <zeroos/desktop/webpolicy.h>
#include "test_harness.h"

static int origin_of(const char *url, struct wp_origin *o) {
    return wp_origin_parse(url, o);
}

static void test_origin_parse(void) {
    struct wp_origin a, b;
    char buf[WP_URL_MAX];
    int n;
    ZD_CHECK_OK(origin_of("HTTPS://Example.COM/a?b#c", &a));
    ZD_CHECK(zd_str_equal(a.scheme, "https") && zd_str_equal(a.host, "example.com") && a.port == 443);
    ZD_CHECK_OK(origin_of("http://example.com:80/", &b));
    ZD_CHECK(!wp_same_origin(&a, &b)); /* scheme differs */
    ZD_CHECK_OK(origin_of("http://example.com", &b));
    ZD_CHECK(b.port == 80);
    ZD_CHECK_OK(origin_of("https://example.com:8443/x", &b));
    ZD_CHECK(b.port == 8443);
    n = wp_origin_serialize(&b, buf, sizeof(buf));
    ZD_CHECK(n > 0 && zd_memcmp(buf, "https://example.com:8443", (size_t)n) == 0 && n == 24);
    n = wp_origin_serialize(&a, buf, sizeof(buf));
    ZD_CHECK(n == 19 && zd_memcmp(buf, "https://example.com", 19) == 0);
    ZD_CHECK_OK(origin_of("https://[2001:db8::1]:444/", &b));
    ZD_CHECK(zd_str_equal(b.host, "[2001:db8::1]") && b.port == 444);
    ZD_CHECK_OK(origin_of("https://[::1]/", &b));
    ZD_CHECK(zd_str_equal(b.host, "[::1]") && b.port == 443);

    /* rejected: other schemes, userinfo, empty host, bad ports, control bytes */
    ZD_CHECK_ERR(origin_of("javascript:alert(1)", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("data:text/html,x", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("ftp://x.test/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://user@x.test/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https:///path", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://x.test:0/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://x.test:70000/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://x.test:abc/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://x_test/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://x.test /", &a), ZD_EINVAL);
    ZD_CHECK_ERR(origin_of("https://[::1/", &a), ZD_EINVAL);
    ZD_CHECK_ERR(wp_origin_serialize(&a, buf, 5), ZD_EOVERFLOW);
}

static void test_mixed_content(void) {
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "http://cdn.test/a.js", 0, 0, "script-src"),
                WP_BLOCK_MIXED);
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "https://cdn.test/a.js", 0, 0, "script-src"),
                WP_ALLOW);
    /* an http page may load http and https subresources */
    ZD_CHECK_EQ(wp_check_subresource("http://site.test/", "http://cdn.test/a.png", 0, 0, "img-src"),
                WP_ALLOW);
    ZD_CHECK_EQ(wp_check_subresource("http://site.test/", "https://cdn.test/a.png", 0, 0, "img-src"),
                WP_ALLOW);
    /* scheme allow-list */
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "data:image/png;base64,AA", 0, 0, "img-src"),
                WP_BLOCK_SCHEME);
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "file:///etc/passwd", 0, 0, "img-src"),
                WP_BLOCK_SCHEME);
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "http://", 0, 0, "img-src"),
                WP_BLOCK_SCHEME);
}

static void test_csp_sources(void) {
    static const char pol1[] = "default-src 'self' https://cdn.test; img-src *";
    static const char pol2[] = "default-src 'none'";
    static const char pol3[] = "script-src *.trusted.test:8443/lib/ 'self' 'unsafe-inline'";
    static const char pol4[] = "img-src https:; connect-src 'self'";
    static const char pol5[] = "default-src 'self'; script-src 'nonce-abc' 'sha256-x'";
    static const char pol7[] = "default-src 'self'; img-src";
    const char *page = "https://site.test/home";
    /* 'self' and host sources, falling back to default-src */
    ZD_CHECK(wp_csp_allows_url(pol1, sizeof(pol1) - 1, "script-src", page, "https://site.test/a.js"));
    ZD_CHECK(wp_csp_allows_url(pol1, sizeof(pol1) - 1, "script-src", page, "https://cdn.test/x.js"));
    ZD_CHECK(!wp_csp_allows_url(pol1, sizeof(pol1) - 1, "script-src", page, "https://evil.test/x.js"));
    /* '*' matches any host for img-src */
    ZD_CHECK(wp_csp_allows_url(pol1, sizeof(pol1) - 1, "img-src", page, "https://evil.test/i.png"));
    /* 'none' blocks everything, even same origin */
    ZD_CHECK(!wp_csp_allows_url(pol2, sizeof(pol2) - 1, "img-src", page, "https://site.test/a.png"));
    /* no policy directive at all: no restriction */
    ZD_CHECK(wp_csp_allows_url(pol4, sizeof(pol4) - 1, "script-src", page, "http://evil.test/x.js"));
    /* scheme source: https: allows any https host, not http */
    ZD_CHECK(wp_csp_allows_url(pol4, sizeof(pol4) - 1, "img-src", page, "https://any.test/i.png"));
    ZD_CHECK(!wp_csp_allows_url(pol4, sizeof(pol4) - 1, "img-src", page, "http://any.test/i.png"));
    /* connect-src 'self' with a different port is another origin */
    ZD_CHECK(wp_csp_allows_url(pol4, sizeof(pol4) - 1, "connect-src", page, "https://site.test/api"));
    ZD_CHECK(!wp_csp_allows_url(pol4, sizeof(pol4) - 1, "connect-src", page, "https://site.test:8443/api"));
    /* wildcard host, explicit port, path prefix */
    ZD_CHECK(wp_csp_allows_url(pol3, sizeof(pol3) - 1, "script-src", page,
                               "https://a.trusted.test:8443/lib/x.js"));
    ZD_CHECK(!wp_csp_allows_url(pol3, sizeof(pol3) - 1, "script-src", page,
                                "https://a.trusted.test/lib/x.js")); /* default port 443 != 8443 */
    ZD_CHECK(!wp_csp_allows_url(pol3, sizeof(pol3) - 1, "script-src", page,
                                "https://a.trusted.test:8443/other/x.js"));
    ZD_CHECK(!wp_csp_allows_url(pol3, sizeof(pol3) - 1, "script-src", page,
                                "https://trusted.test:8443/lib/x.js")); /* *. needs a subdomain */
    /* nonces and hashes do not grant URLs; a bare 'self' still does */
    ZD_CHECK(!wp_csp_allows_url(pol5, sizeof(pol5) - 1, "script-src", page, "https://evil.test/x.js"));
    /* script-src replaces default-src, so a nonce-only list does not inherit 'self' */
    ZD_CHECK(!wp_csp_allows_url(pol5, sizeof(pol5) - 1, "script-src", page, "https://site.test/x.js"));
    /* empty directive list means nothing is allowed */
    ZD_CHECK(!wp_csp_allows_url(pol7, sizeof(pol7) - 1, "img-src", page, "https://site.test/i.png"));
    /* http page: 'self' is http origin only */
    ZD_CHECK(!wp_csp_allows_url(pol1, sizeof(pol1) - 1, "script-src", "http://site.test/",
                                "https://site.test/a.js"));
}

static void test_csp_inline_and_check(void) {
    static const char pol1[] = "style-src 'unsafe-inline'; default-src 'self'";
    static const char pol2[] = "default-src 'self'; script-src 'nonce-abc'";
    ZD_CHECK(wp_csp_allows_inline(pol1, sizeof(pol1) - 1, "style-src"));
    ZD_CHECK(!wp_csp_allows_inline(pol1, sizeof(pol1) - 1, "script-src"));
    ZD_CHECK(!wp_csp_allows_inline(pol2, sizeof(pol2) - 1, "script-src")); /* nonce does not allow inline here */
    ZD_CHECK(wp_csp_allows_inline(0, 0, "script-src"));

    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "https://evil.test/x.js", pol2,
                                     sizeof(pol2) - 1, "script-src"),
                WP_BLOCK_CSP);
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "https://site.test/x.js", pol2,
                                     sizeof(pol2) - 1, "script-src"),
                WP_BLOCK_CSP);
    /* the same origin is allowed once script-src carries 'self' */
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "https://site.test/x.js",
                                     "default-src 'self'", 18, "script-src"),
                WP_ALLOW);
    /* mixed content is checked before CSP */
    ZD_CHECK_EQ(wp_check_subresource("https://site.test/", "http://evil.test/x.js", 0, 0, "script-src"),
                WP_BLOCK_MIXED);
}

static void test_cors(void) {
    /* exact origin match, with the default port omitted */
    ZD_CHECK(wp_cors_allows("https://site.test", 17, "https://site.test/x", 0));
    ZD_CHECK(wp_cors_allows("https://site.test", 17, "https://site.test:443/x", 0));
    ZD_CHECK(!wp_cors_allows("https://site.test", 17, "http://site.test/x", 0));
    ZD_CHECK(!wp_cors_allows("https://site.test", 17, "https://site.test:8443/x", 0));
    /* the wildcard is refused for credentialed requests */
    ZD_CHECK(wp_cors_allows("*", 1, "https://any.test/", 0));
    ZD_CHECK(!wp_cors_allows("*", 1, "https://any.test/", 1));
    /* absent header, the literal null, and a suffix match do not count */
    ZD_CHECK(!wp_cors_allows(0, 0, "https://site.test/", 0));
    ZD_CHECK(!wp_cors_allows("null", 4, "https://site.test/", 0));
    ZD_CHECK(!wp_cors_allows("https://site.test.evil", 22, "https://site.test/", 0));
}

void zd_test_webpolicy_suite(void) {
    ZD_RUN(test_origin_parse);
    ZD_RUN(test_mixed_content);
    ZD_RUN(test_csp_sources);
    ZD_RUN(test_csp_inline_and_check);
    ZD_RUN(test_cors);
}
