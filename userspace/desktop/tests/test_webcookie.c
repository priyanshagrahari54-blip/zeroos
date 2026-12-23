/* webcookie tests — RFC 6265 subset jar + cookie manager + the 6-case
 * negative battery. */

#include "test_harness.h"
#include <zeroos/desktop/webcookie.h>

static void ck_basic(void) {
    struct zd_cookiejar j;
    char hdr[1024];
    struct zd_cookie c;
    zd_cookiejar_init(&j, 0);
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    ZD_CHECK_OK(zd_cookiejar_set(&j, "example.com", "/",
                                 "sid=abc123", 1000));
    ZD_CHECK(zd_cookiejar_count(&j) == 1);
    ZD_CHECK(zd_cookiejar_header(&j, "example.com", "/", 0, 1000,
                                 hdr, sizeof(hdr)) == 10);
    ZD_CHECK(zd_str_equal(hdr, "sid=abc123"));
    /* same request: update value in place */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "example.com", "/",
                                 "sid=xyz", 1000));
    ZD_CHECK(zd_cookiejar_count(&j) == 1);
    zd_cookiejar_header(&j, "example.com", "/", 0, 1000, hdr, sizeof(hdr));
    ZD_CHECK(zd_str_equal(hdr, "sid=xyz"));
    ZD_CHECK_OK(zd_cookiejar_get(&j, "sid", "example.com", &c));
    ZD_CHECK(c.host_only == 1 && c.secure == 0 && c.http_only == 0);
    ZD_CHECK(c.expires_ms == 0); /* session cookie */
}

static void ck_attrs(void) {
    struct zd_cookiejar j;
    char hdr[1024];
    struct zd_cookie c;
    zd_cookiejar_init(&j, 0);
    ZD_CHECK_OK(zd_cookiejar_set(&j, "www.example.com", "/app/page",
        "tok=v1; Domain=.example.com; Path=/app; Secure; HttpOnly; Max-Age=60",
        1000));
    ZD_CHECK_OK(zd_cookiejar_get(&j, "tok", "example.com", &c));
    ZD_CHECK(zd_str_equal(c.domain, "example.com")); /* dot trimmed */
    ZD_CHECK(zd_str_equal(c.path, "/app"));
    ZD_CHECK(c.secure == 1 && c.http_only == 1 && c.host_only == 0);
    ZD_CHECK(c.expires_ms == 61000);
    /* secure: https only */
    ZD_CHECK(zd_cookiejar_header(&j, "www.example.com", "/app/x", 0, 1000,
                                 hdr, sizeof(hdr)) == 0);
    ZD_CHECK(zd_cookiejar_header(&j, "www.example.com", "/app/x", 1, 1000,
                                 hdr, sizeof(hdr)) == 6);
    /* path matching: /app/x ok, /ap no, / no */
    ZD_CHECK(zd_cookiejar_header(&j, "www.example.com", "/ap", 1, 1000,
                                 hdr, sizeof(hdr)) == 0);
    ZD_CHECK(zd_cookiejar_header(&j, "www.example.com", "/", 1, 1000,
                                 hdr, sizeof(hdr)) == 0);
    /* domain matching: sub ok, lookalike no */
    ZD_CHECK(zd_cookiejar_header(&j, "deep.www.example.com", "/app", 1, 1000,
                                 hdr, sizeof(hdr)) == 6);
    ZD_CHECK(zd_cookiejar_header(&j, "evilexample.com", "/app", 1, 1000,
                                 hdr, sizeof(hdr)) == 0);
}

static void ck_order_and_default_path(void) {
    struct zd_cookiejar j;
    char hdr[1024];
    zd_cookiejar_init(&j, 0);
    /* default Path from request: /a/b/c -> /a/b */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/a/b/c",
                                 "p=1", 1000));
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/a",
                                 "q=2; Path=/a/b", 1000));
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/",
                                 "r=3; Path=/", 1000));
    /* longest path first, ties keep insertion order */
    ZD_CHECK(zd_cookiejar_header(&j, "h.test", "/a/b/c", 0, 1000,
                                 hdr, sizeof(hdr)) == 13);
    ZD_CHECK(zd_str_equal(hdr, "p=1; q=2; r=3"));
}

static void ck_expiry(void) {
    struct zd_cookiejar j;
    char hdr[1024];
    struct zd_cookie c;
    zd_cookiejar_init(&j, 0);
    /* Max-Age=0 deletes immediately */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/", "a=1", 1000));
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/", "a=1; Max-Age=0", 2000));
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    /* Max-Age>0 sweeper removes after time */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/", "b=2; Max-Age=5", 1000));
    ZD_CHECK(zd_cookiejar_count(&j) == 1);
    ZD_CHECK(zd_cookiejar_sweep(&j, 3000) == 0);
    ZD_CHECK(zd_cookiejar_sweep(&j, 7000) == 1);
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    /* Expires in the past removes; in the future persists */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/",
        "c=3; Expires=Thu, 01 Jan 1970 00:00:02 GMT", 100000));
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/",
        "d=4; Expires=Tue, 09 Jan 2001 02:03:04 GMT", 900000000000ull));
    ZD_CHECK(zd_cookiejar_count(&j) == 1);
    ZD_CHECK_OK(zd_cookiejar_get(&j, "d", "h.test", &c));
    ZD_CHECK(c.expires_ms == 979005784000ull); /* 2001-01-09 02:03:04 GMT */
    /* -1 Max-Age deletes */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/", "d=4; Max-Age=-1",
                                 900000000000ull));
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    (void)hdr;
}

static void ck_manager(void) {
    struct zd_cookiejar j;
    zd_cookiejar_init(&j, 0);
    ZD_CHECK_OK(zd_cookiejar_set(&j, "a.test", "/", "x=1", 0));
    ZD_CHECK_OK(zd_cookiejar_set(&j, "b.test", "/", "y=2", 0));
    ZD_CHECK_OK(zd_cookiejar_set(&j, "b.test", "/", "z=3", 0));
    ZD_CHECK(zd_cookiejar_count(&j) == 3);
    ZD_CHECK_OK(zd_cookiejar_delete(&j, "y", "b.test"));
    ZD_CHECK_ERR(zd_cookiejar_delete(&j, "y", "b.test"), ZD_ENOENT);
    ZD_CHECK(zd_cookiejar_count(&j) == 2);
    ZD_CHECK(zd_cookiejar_clear(&j) == 2);
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    ZD_CHECK(zd_cookiejar_clear(&j) == 0);
}

static void ck_private(void) {
    struct zd_cookiejar j;
    char hdr[64];
    zd_cookiejar_init(&j, 1);
    ZD_CHECK(zd_cookiejar_set(&j, "h.test", "/", "a=1", 0) == 1);
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    ZD_CHECK(j.private_blocks == 1);
    ZD_CHECK(zd_cookiejar_header(&j, "h.test", "/", 0, 0, hdr, sizeof(hdr)) == 0);
    ZD_CHECK(hdr[0] == 0);
    /* runtime toggle: private wipes the jar and goes dark */
    zd_cookiejar_set_private(&j, 0);
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/", "b=2", 0));
    ZD_CHECK(zd_cookiejar_count(&j) == 1);
    ZD_CHECK(zd_cookiejar_header(&j, "h.test", "/", 0, 0, hdr, sizeof(hdr)) == 3);
    zd_cookiejar_set_private(&j, 1);
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    ZD_CHECK(zd_cookiejar_set(&j, "h.test", "/", "c=3", 0) == 1);
    ZD_CHECK(zd_cookiejar_header(&j, "h.test", "/", 0, 0, hdr, sizeof(hdr)) == 0);
}

static void ck_neg(void) {
    struct zd_cookiejar j;
    char hdr[64];
    zd_cookiejar_init(&j, 0);
    /* empty, no '=', empty name */
    ZD_CHECK_ERR(zd_cookiejar_set(&j, "h", "/", NULL, 0), ZD_EINVAL);
    ZD_CHECK(zd_cookiejar_set(&j, "h", "/", "", 0) == 1);
    ZD_CHECK(zd_cookiejar_set(&j, "h", "/", "=v", 0) == 1);
    ZD_CHECK(zd_cookiejar_set(&j, "h", "/", "novalue", 0) == 1);
    /* oversized name / value */
    ZD_CHECK(zd_cookiejar_set(&j, "h", "/",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa=1", 0) == 1); /* 37 */
    ZD_CHECK(zd_cookiejar_set(&j, "h", "/",
        "n=0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789",
        0) == 1); /* 97-byte value */
    /* super-cookie: Domain not matching host */
    ZD_CHECK(zd_cookiejar_set(&j, "h.test", "/",
        "s=1; Domain=other.com", 0) == 1);
    ZD_CHECK(j.rejected == 6); /* empty, =v, novalue, big name, big value, super */
    ZD_CHECK(zd_cookiejar_count(&j) == 0);
    /* unknown attribute ignored, cookie still stores */
    ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/",
        "k=1; SameSite=Lax; Priority=High", 0));
    ZD_CHECK(zd_cookiejar_count(&j) == 1);
    /* slot exhaustion: 32 then reject */
    {
        char line[48];
        int n;
        zd_cookiejar_init(&j, 0);
        for (n = 0; n < ZD_COOKIE_MAX; ++n) {
            line[0] = 'c';
            line[1] = (char)('0' + n / 10);
            line[2] = (char)('0' + n % 10);
            line[3] = '=';
            line[4] = '1';
            line[5] = 0;
            ZD_CHECK_OK(zd_cookiejar_set(&j, "h.test", "/", line, 0));
        }
        ZD_CHECK(zd_cookiejar_count(&j) == ZD_COOKIE_MAX);
        ZD_CHECK(zd_cookiejar_set(&j, "h.test", "/", "over=1", 0) == 1);
    }
    /* NULL arg surfaces */
    ZD_CHECK_ERR(zd_cookiejar_set(NULL, "h", "/", "a=1", 0), ZD_EINVAL);
    ZD_CHECK_ERR(zd_cookiejar_get(NULL, "a", "h", (struct zd_cookie *)hdr),
                 ZD_EINVAL);
    ZD_CHECK_ERR(zd_cookiejar_delete(&j, NULL, "h"), ZD_EINVAL);
    ZD_CHECK(zd_cookiejar_header(NULL, "h", "/", 0, 0, hdr, sizeof(hdr)) == 0);
    ZD_CHECK(zd_cookiejar_header(&j, "h", "/", 0, 0, NULL, 64) == 0);
}

void zd_test_webcookie_suite(void) {
    ZD_RUN(ck_basic);
    ZD_RUN(ck_attrs);
    ZD_RUN(ck_order_and_default_path);
    ZD_RUN(ck_expiry);
    ZD_RUN(ck_manager);
    ZD_RUN(ck_private);
    ZD_RUN(ck_neg);
}
