/* Private HTTP cache tests (webcache).  Time is injected, so every freshness
 * edge is checked exactly at the boundary second. */

#include <zeroos/desktop/webcache.h>
#include "test_harness.h"

static const char DATE_1994[] = "Sun, 06 Nov 1994 08:49:37 GMT";
#define T0 784111777ull /* DATE_1994 as unix seconds */

static struct wc_meta meta_cc(uint16_t status, const char *cc) {
    struct wc_meta m;
    zd_memset(&m, 0, sizeof(m));
    m.status = status;
    m.cache_control = cc;
    m.cache_control_len = cc ? (uint32_t)zd_str_length(cc) : 0;
    return m;
}

static void test_http_date(void) {
    uint64_t t = 0;
    ZD_CHECK_OK(wc_parse_http_date(DATE_1994, 29, &t));
    ZD_CHECK(t == T0);
    /* epoch and a leap day */
    ZD_CHECK_OK(wc_parse_http_date("Thu, 01 Jan 1970 00:00:00 GMT", 29, &t));
    ZD_CHECK(t == 0);
    ZD_CHECK_OK(wc_parse_http_date("Tue, 29 Feb 2028 12:00:00 GMT", 29, &t));
    ZD_CHECK(t == 1835438400ull);
    /* obsolete forms and bad fields are rejected */
    ZD_CHECK_ERR(wc_parse_http_date("Sunday, 06-Nov-94 08:49:37 GMT", 29, &t), ZD_EINVAL);
    ZD_CHECK_ERR(wc_parse_http_date("Sun Nov  6 08:49:37 1994", 24, &t), ZD_EINVAL);
    ZD_CHECK_ERR(wc_parse_http_date("Sun, 06 Xyz 1994 08:49:37 GMT", 29, &t), ZD_EINVAL);
    ZD_CHECK_ERR(wc_parse_http_date("Sun, 06 Nov 1994 08:49:37 PST", 29, &t), ZD_EINVAL);
    ZD_CHECK_ERR(wc_parse_http_date("Sun, 06 Nov 1969 08:49:37 GMT", 29, &t), ZD_EINVAL);
    ZD_CHECK_ERR(wc_parse_http_date("Sun, 06 Nov 1994 25:49:37 GMT", 29, &t), ZD_EINVAL);
    ZD_CHECK_ERR(wc_parse_http_date(DATE_1994, 28, &t), ZD_EINVAL);
}

static void test_max_age_boundary(void) {
    struct wc_cache c;
    struct wc_meta m = meta_cc(200, "public, max-age=60");
    struct wc_view v;
    static const uint8_t body[] = "payload";
    wc_init(&c);
    ZD_CHECK_OK(wc_store(&c, "https://a.test/x", &m, body, sizeof(body) - 1, 1000));
    ZD_CHECK_EQ(wc_lookup(&c, "https://a.test/x", 1059, &v), WC_FRESH);
    ZD_CHECK(v.status == 200 && v.body_len == 7 && zd_memcmp(v.body, "payload", 7) == 0);
    /* at exactly max-age the entry is stale; it has no validator, so a full fetch */
    ZD_CHECK_EQ(wc_lookup(&c, "https://a.test/x", 1060, &v), WC_STALE);
    ZD_CHECK_EQ(wc_lookup(&c, "https://other.test/", 1000, &v), WC_MISS);
}

static void test_expires_and_bad_max_age(void) {
    struct wc_cache c;
    struct wc_view v;
    struct wc_meta m;
    wc_init(&c);
    /* Expires 120 s after Date */
    zd_memset(&m, 0, sizeof(m));
    m.status = 200;
    m.date = DATE_1994;
    m.date_len = 29;
    m.expires = "Sun, 06 Nov 1994 08:51:37 GMT";
    m.expires_len = 29;
    ZD_CHECK_OK(wc_store(&c, "k1", &m, (const uint8_t *)"x", 1, T0));
    ZD_CHECK_EQ(wc_lookup(&c, "k1", T0 + 119, &v), WC_FRESH);
    ZD_CHECK_EQ(wc_lookup(&c, "k1", T0 + 120, &v), WC_STALE);

    /* max-age wins over Expires */
    m.cache_control = "max-age=10";
    m.cache_control_len = 10;
    ZD_CHECK_OK(wc_store(&c, "k2", &m, (const uint8_t *)"x", 1, T0));
    ZD_CHECK_EQ(wc_lookup(&c, "k2", T0 + 9, &v), WC_FRESH);
    ZD_CHECK_EQ(wc_lookup(&c, "k2", T0 + 10, &v), WC_STALE);

    /* a malformed max-age gives no lifetime: with a validator it revalidates */
    m.cache_control = "max-age=abc";
    m.cache_control_len = 11;
    m.etag = "\"v1\"";
    m.etag_len = 4;
    ZD_CHECK_OK(wc_store(&c, "k3", &m, (const uint8_t *)"x", 1, T0));
    ZD_CHECK_EQ(wc_lookup(&c, "k3", T0, &v), WC_REVALIDATE);
}

static void test_not_storable(void) {
    struct wc_cache c;
    struct wc_meta m;
    struct wc_view v;
    wc_init(&c);
    /* no-store: never kept, and it drops an older copy */
    m = meta_cc(200, "max-age=60");
    ZD_CHECK_OK(wc_store(&c, "u", &m, (const uint8_t *)"a", 1, 0));
    ZD_CHECK_EQ(wc_lookup(&c, "u", 0, &v), WC_FRESH);
    m = meta_cc(200, "no-store, max-age=60");
    ZD_CHECK_EQ(wc_store(&c, "u", &m, (const uint8_t *)"b", 1, 0), 1);
    ZD_CHECK_EQ(wc_lookup(&c, "u", 0, &v), WC_MISS);

    /* Vary: request headers are not tracked, so not stored */
    m = meta_cc(200, "max-age=60");
    m.has_vary = 1;
    ZD_CHECK_EQ(wc_store(&c, "v", &m, (const uint8_t *)"c", 1, 0), 1);

    /* uncacheable status */
    m = meta_cc(500, "max-age=60");
    ZD_CHECK_EQ(wc_store(&c, "s", &m, (const uint8_t *)"d", 1, 0), 1);

    /* no lifetime and no validator: storing would only force a full fetch */
    m = meta_cc(200, 0);
    ZD_CHECK_EQ(wc_store(&c, "n", &m, (const uint8_t *)"e", 1, 0), 1);
    ZD_CHECK_EQ(wc_count(&c), 0u);

    /* bad inputs */
    m = meta_cc(200, "max-age=60");
    ZD_CHECK_ERR(wc_store(&c, "", &m, (const uint8_t *)"e", 1, 0), ZD_EINVAL);
    ZD_CHECK_ERR(wc_store(&c, 0, &m, (const uint8_t *)"e", 1, 0), ZD_EINVAL);
    ZD_CHECK_ERR(wc_store(&c, "k", &m, 0, 1, 0), ZD_EINVAL);
}

static void test_revalidation(void) {
    struct wc_cache c;
    struct wc_meta m;
    struct wc_view v;
    char hdr[256];
    int n;
    wc_init(&c);
    /* validator-only entry: stale at once, revalidates with conditional headers */
    zd_memset(&m, 0, sizeof(m));
    m.status = 200;
    m.etag = "\"abc\"";
    m.etag_len = 5;
    m.last_modified = DATE_1994;
    m.last_modified_len = 29;
    m.cache_control = "no-cache";
    m.cache_control_len = 8;
    ZD_CHECK_OK(wc_store(&c, "r", &m, (const uint8_t *)"body", 4, T0));
    /* no-cache forces revalidation even inside the (absent) lifetime */
    ZD_CHECK_EQ(wc_lookup(&c, "r", T0, &v), WC_REVALIDATE);
    n = wc_conditional_headers(&c, "r", hdr, sizeof(hdr));
    ZD_CHECK(n > 0);
    if (n > 0) {
        static const char want[] =
            "If-None-Match: \"abc\"\r\nIf-Modified-Since: Sun, 06 Nov 1994 08:49:37 GMT\r\n";
        ZD_CHECK_EQ(n, (int)(sizeof(want) - 1));
        ZD_CHECK(zd_memcmp(hdr, want, (size_t)n) == 0);
    }
    ZD_CHECK_ERR(wc_conditional_headers(&c, "missing", hdr, sizeof(hdr)), ZD_ENOENT);
    ZD_CHECK_ERR(wc_conditional_headers(&c, "r", hdr, 10), ZD_EOVERFLOW);

    /* 304 refresh: new lifetime, same body, validators kept */
    zd_memset(&m, 0, sizeof(m));
    m.status = 304;
    m.cache_control = "max-age=300";
    m.cache_control_len = 11;
    ZD_CHECK_OK(wc_refresh(&c, "r", &m, T0 + 50));
    ZD_CHECK_EQ(wc_lookup(&c, "r", T0 + 349, &v), WC_FRESH);
    ZD_CHECK_EQ(wc_lookup(&c, "r", T0 + 350, &v), WC_REVALIDATE);
    ZD_CHECK(v.body_len == 4 && zd_memcmp(v.body, "body", 4) == 0);
    ZD_CHECK_ERR(wc_refresh(&c, "nope", &m, T0), ZD_ENOENT);

    /* a 304 that says no-store drops the entry */
    zd_memset(&m, 0, sizeof(m));
    m.status = 304;
    m.cache_control = "no-store";
    m.cache_control_len = 8;
    ZD_CHECK_OK(wc_refresh(&c, "r", &m, T0 + 60));
    ZD_CHECK_EQ(wc_lookup(&c, "r", T0 + 60, &v), WC_MISS);
}

static void test_body_limits_and_replace(void) {
    struct wc_cache c;
    struct wc_meta m = meta_cc(200, "max-age=60");
    struct wc_view v;
    static uint8_t big[WC_BODY_MAX + 1];
    wc_init(&c);
    ZD_CHECK_OK(wc_store(&c, "b", &m, (const uint8_t *)"old", 3, 0));
    /* a response too large for a slot supersedes the old copy and leaves nothing */
    ZD_CHECK_ERR(wc_store(&c, "b", &m, big, sizeof(big), 0), ZD_ENOSPC);
    ZD_CHECK_EQ(wc_lookup(&c, "b", 0, &v), WC_MISS);

    /* replacing an entry in place keeps one slot */
    ZD_CHECK_OK(wc_store(&c, "same", &m, (const uint8_t *)"1", 1, 0));
    ZD_CHECK_OK(wc_store(&c, "same", &m, (const uint8_t *)"22", 2, 0));
    ZD_CHECK_EQ(wc_count(&c), 1u);
    ZD_CHECK_EQ(wc_lookup(&c, "same", 0, &v), WC_FRESH);
    ZD_CHECK(v.body_len == 2);
}

static void test_lru_eviction(void) {
    struct wc_cache c;
    struct wc_meta m = meta_cc(200, "max-age=60");
    struct wc_view v;
    char key[16];
    uint32_t i;
    wc_init(&c);
    for (i = 0; i < WC_SLOTS; ++i) {
        key[0] = 'k';
        key[1] = (char)('a' + (int)i);
        key[2] = 0;
        ZD_CHECK_OK(wc_store(&c, key, &m, (const uint8_t *)"v", 1, 0));
    }
    ZD_CHECK_EQ(wc_count(&c), (uint32_t)WC_SLOTS);
    /* touch "ka" so it is no longer least recently used */
    ZD_CHECK_EQ(wc_lookup(&c, "ka", 0, &v), WC_FRESH);
    ZD_CHECK_OK(wc_store(&c, "new", &m, (const uint8_t *)"n", 1, 0));
    ZD_CHECK_EQ(wc_count(&c), (uint32_t)WC_SLOTS);
    ZD_CHECK_EQ(wc_lookup(&c, "ka", 0, &v), WC_FRESH);
    ZD_CHECK_EQ(wc_lookup(&c, "kb", 0, &v), WC_MISS); /* the oldest untouched entry */
    ZD_CHECK_EQ(wc_lookup(&c, "new", 0, &v), WC_FRESH);
}

static void test_invalidate_and_clear(void) {
    struct wc_cache c;
    struct wc_meta m = meta_cc(200, "max-age=60");
    struct wc_view v;
    wc_init(&c);
    ZD_CHECK_OK(wc_store(&c, "p", &m, (const uint8_t *)"x", 1, 0));
    ZD_CHECK_OK(wc_store(&c, "q", &m, (const uint8_t *)"y", 1, 0));
    /* POST to p invalidates p only */
    ZD_CHECK_EQ(wc_invalidate(&c, "p"), 1);
    ZD_CHECK_EQ(wc_invalidate(&c, "p"), 0);
    ZD_CHECK_EQ(wc_lookup(&c, "p", 0, &v), WC_MISS);
    ZD_CHECK_EQ(wc_lookup(&c, "q", 0, &v), WC_FRESH);
    wc_clear(&c);
    ZD_CHECK_EQ(wc_count(&c), 0u);
    ZD_CHECK_EQ(wc_lookup(&c, "q", 0, &v), WC_MISS);
}

void zd_test_webcache_suite(void) {
    ZD_RUN(test_http_date);
    ZD_RUN(test_max_age_boundary);
    ZD_RUN(test_expires_and_bad_max_age);
    ZD_RUN(test_not_storable);
    ZD_RUN(test_revalidation);
    ZD_RUN(test_body_limits_and_replace);
    ZD_RUN(test_lru_eviction);
    ZD_RUN(test_invalidate_and_clear);
}
