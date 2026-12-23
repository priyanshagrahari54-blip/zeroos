/* ZBrowser stack host tests: webhttp + webcache + webdom + weblayout +
 * webpolicy + webengine end-to-end (fake transport). */
#include <string.h>
#include "test_harness.h"
#include <zeroos/desktop/zreader.h>
#include <zeroos/desktop/zsession.h>
#include <zeroos/desktop/webhttp.h>
#include <zeroos/desktop/webcache.h>
#include <zeroos/desktop/webdom.h>
#include <zeroos/desktop/weblayout.h>
#include <zeroos/desktop/webpolicy.h>
#include <zeroos/desktop/webengine.h>
#include <zeroos/desktop/compositor.h>

/* ---- fake transport: scripted responses per connection ---- */

#define FAKE_MAX_RESP 8
#define FAKE_RESP_LEN 4096

struct fake_io {
    char resp[FAKE_MAX_RESP][FAKE_RESP_LEN];
    uint32_t resp_len[FAKE_MAX_RESP];
    uint32_t read_pos[FAKE_MAX_RESP];
    int resp_count;
    int cur_resp;          /* response index for the live connection */
    char captured[1024];   /* last request written */
    int connects, closes, resolves;
    int fail_resolve;
};

static int fake_connect(void *ctx, const char *host, uint16_t port) {
    struct fake_io *f = (struct fake_io *)ctx;
    (void)host;
    (void)port;
    f->connects++;
    return f->connects - 1; /* conn id */
}

static int fake_write(void *ctx, int conn, const void *buf, uint32_t len) {
    struct fake_io *f = (struct fake_io *)ctx;
    uint32_t n = len < 1000 ? len : 1000;
    (void)conn;
    memcpy(f->captured, buf, n);
    f->captured[n] = 0;
    return (int)len;
}

static int fake_read(void *ctx, int conn, void *buf, uint32_t cap) {
    struct fake_io *f = (struct fake_io *)ctx;
    const char *src;
    uint32_t left, take, want = 40; /* small chunks: stress the parser */
    (void)conn;
    if (f->cur_resp >= f->resp_count)
        return -2; /* EOF */
    src = f->resp[f->cur_resp];
    left = f->resp_len[f->cur_resp] - f->read_pos[f->cur_resp];
    if (!left)
        return -2;
    take = want < cap ? want : cap;
    if (take > left)
        take = left;
    memcpy(buf, src + f->read_pos[f->cur_resp], take);
    f->read_pos[f->cur_resp] += take;
    return (int)take;
}

static void fake_close(void *ctx, int conn) {
    struct fake_io *f = (struct fake_io *)ctx;
    (void)conn;
    f->closes++;
}

static int fake_resolve(void *ctx, const char *host, uint32_t *addr) {
    struct fake_io *f = (struct fake_io *)ctx;
    (void)host;
    f->resolves++;
    if (f->fail_resolve)
        return -1;
    *addr = 0x7f000001u;
    return 0;
}

static void fake_add(struct fake_io *f, const char *resp) {
    if (f->resp_count < FAKE_MAX_RESP) {
        strncpy(f->resp[f->resp_count], resp, FAKE_RESP_LEN - 1);
        f->resp[f->resp_count][FAKE_RESP_LEN - 1] = 0;
        f->resp_len[f->resp_count] = (uint32_t)strlen(f->resp[f->resp_count]);
        f->resp_count++;
    }
}

/* binary-safe scripted response (e.g. DNS wire bodies with NUL bytes) */
static void fake_add_bin(struct fake_io *f, const void *data, uint32_t len) {
    if (f->resp_count < FAKE_MAX_RESP && len < FAKE_RESP_LEN) {
        memcpy(f->resp[f->resp_count], data, len);
        f->resp_len[f->resp_count] = len;
        f->resp_count++;
    }
}

static int pump_until_done(struct zd_webhttp *h, uint64_t *now) {
    int r, guard = 0;
    do {
        r = zd_webhttp_pump(h, *now);
        *now += 1;
    } while (r == 0 && ++guard < 10000);
    return r;
}

/* ---- suites ---- */

static void zt_http_basics(void) {
    struct fake_io f;
    struct zd_webhttp h;
    struct zd_webhttp_request req;
    char body[256];
    uint64_t now = 1000;

    memset(&f, 0, sizeof(f));
    fake_add(&f, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                 "Content-Type: text/html\r\nConnection: keep-alive\r\n"
                 "\r\nhello");
    zd_webhttp_init(&h, fake_connect, fake_read, fake_write, fake_close,
                    fake_resolve, &f);
    memset(&req, 0, sizeof(req));
    req.url = "http://example.com/page";
    req.sink = (uint8_t *)body;
    req.sink_cap = sizeof(body);
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    ZD_CHECK_EQ(h.status, 200u);
    ZD_CHECK_EQ(h.sink_len, 5u);
    ZD_CHECK(memcmp(body, "hello", 5) == 0);
    ZD_CHECK(strstr(h.request, "GET /page HTTP/1.1") != 0);
    ZD_CHECK(strstr(h.request, "Host: example.com") != 0);
    /* keep-alive: connection pooled, not closed */
    ZD_CHECK_EQ(f.connects, 1);
    ZD_CHECK_EQ(f.closes, 0);

    /* second request reuses the pooled connection */
    fake_add(&f, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                 "Connection: close\r\n\r\nhi");
    f.cur_resp = 1;
    req.url = "http://example.com/next";
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    ZD_CHECK_EQ(h.sink_len, 2u);
    ZD_CHECK_EQ(f.connects, 1);          /* reused! */
    ZD_CHECK_EQ(h.stats.conn_reuses, 1u);
    ZD_CHECK_EQ(f.closes, 1);            /* "Connection: close" honoured */
}

static void zt_http_chunked_and_redirect(void) {
    struct fake_io f;
    struct zd_webhttp h;
    struct zd_webhttp_request req;
    char body[256];
    uint64_t now = 5000;

    memset(&f, 0, sizeof(f));
    fake_add(&f, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                 "\r\n5\r\nhello\r\n3\r\n123\r\n0\r\n\r\n");
    fake_add(&f, "HTTP/1.1 302 Found\r\nLocation: /moved\r\n"
                 "Content-Length: 0\r\n\r\n");
    zd_webhttp_init(&h, fake_connect, fake_read, fake_write, fake_close,
                    fake_resolve, &f);
    memset(&req, 0, sizeof(req));
    req.url = "http://example.com/chunk";
    req.sink = (uint8_t *)body;
    req.sink_cap = sizeof(body);
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    ZD_CHECK_EQ(h.sink_len, 8u);
    ZD_CHECK(memcmp(body, "hello123", 8) == 0);

    f.cur_resp = 1;
    req.url = "http://example.com/r";
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_REDIRECT);
    ZD_CHECK(strcmp(zd_webhttp_location(&h), "/moved") == 0);

    /* relative resolution + downgrade policy */
    {
        char out[256];
        ZD_CHECK_OK(zd_webhttp_resolve_relative("http://a.com/x/y",
                                                "/z", out, sizeof(out)));
        ZD_CHECK(strcmp(out, "http://a.com/z") == 0);
        ZD_CHECK_OK(zd_webhttp_resolve_relative("https://a.com/x/y",
                                                "p", out, sizeof(out)));
        ZD_CHECK(strcmp(out, "https://a.com/x/p") == 0);
        ZD_CHECK_ERR(zd_webhttp_redirect_allowed("https://a.com/", "http://b.com/", 1, 0), ZD_EPERM);
        ZD_CHECK_ERR(zd_webhttp_redirect_allowed("http://a.com/", "http://b.com/", 9, 0), ZD_ENOSPC);
        ZD_CHECK_OK(zd_webhttp_redirect_allowed("http://a.com/", "http://b.com/", 1, 0));
    }
    /* DNS cache: one resolve, then hits */
    {
        uint32_t addr = 0;
        ZD_CHECK_OK(zd_webhttp_dns_lookup(&h, "example.com", &addr, now));
        ZD_CHECK_OK(zd_webhttp_dns_lookup(&h, "example.com", &addr, now));
        ZD_CHECK_EQ(f.resolves, 1); /* one resolve; everything else is cache hits */
    }
}

static void zt_cache(void) {
    struct zd_webcache c;
    struct zd_webcache_store_req sr;
    const struct zd_webcache_entry *e = 0;
    uint32_t len = 0;
    const uint8_t *body;

    zd_webcache_init(&c);
    ZD_CHECK_EQ(zd_webcache_probe(&c, "http://a/1", 10, 0),
                ZD_WEBCACHE_MISS);
    memset(&sr, 0, sizeof(sr));
    sr.url = "http://a/1";
    sr.status = 200;
    sr.etag = "\"v1\"";
    sr.max_age_secs = 60;
    sr.body = (const uint8_t *)"page-body";
    sr.body_len = 9;
    sr.now_ms = 10;
    ZD_CHECK_OK(zd_webcache_store(&c, &sr, &e));
    ZD_CHECK_EQ(zd_webcache_probe(&c, "http://a/1", 11, 0),
                ZD_WEBCACHE_FRESH);
    body = zd_webcache_body(&c, e, &len);
    ZD_CHECK_EQ(len, 9u);
    ZD_CHECK(memcmp(body, "page-body", 9) == 0);
    /* after max-age it goes stale */
    ZD_CHECK_EQ(zd_webcache_probe(&c, "http://a/1", 10 + 61000, 0),
                ZD_WEBCACHE_STALE);
    /* 304 revalidation refreshes */
    ZD_CHECK_OK(zd_webcache_revalidated(&c, "http://a/1", 60, "\"v2\"",
                                        0, 100000));
    ZD_CHECK_EQ(zd_webcache_probe(&c, "http://a/1", 100001, 0),
                ZD_WEBCACHE_FRESH);
    /* no-store is refused */
    sr.no_store = 1;
    ZD_CHECK_OK(zd_webcache_store(&c, &sr, 0));
    /* eviction: fill past the budget */
    {
        char big[40000];
        uint32_t i;
        memset(big, 'x', sizeof(big));
        for (i = 0; i < 4; ++i) {
            char url[64];
            sprintf(url, "http://a/big%u", i);
            sr.url = url;
            sr.no_store = 0;
            sr.body = (const uint8_t *)big;
            sr.body_len = sizeof(big);
            sr.now_ms = 100 + i;
            zd_webcache_store(&c, &sr, 0);
        }
        ZD_CHECK(c.stats.evictions >= 1);
    }
    /* control parsing */
    {
        uint32_t age = 0;
        uint8_t ns = 0;
        ZD_CHECK_EQ(zd_webcache_parse_control("max-age=42, private",
                                              &age, &ns), 1);
        ZD_CHECK_EQ(age, 42u);
        ZD_CHECK_EQ(ns, 1);
        ZD_CHECK_EQ(zd_webcache_parse_control("no-cache", &age, &ns), 0);
    }
    /* private mode disables */
    zd_webcache_set_disabled(&c, 1);
    ZD_CHECK_EQ(zd_webcache_probe(&c, "http://a/1", 200000, 0),
                ZD_WEBCACHE_MISS);
}

static void zt_dom(void) {
    struct zd_webdom d;
    const char *html =
        "<html><head><title>Hi &amp; Bye</title>"
        "<script>alert(1)</script></head><body>"
        "<h1 onclick=\"evil()\">Title</h1>"
        "<p>Hello <b>world</b> <a href=\"http://ok/\">link</a>"
        "<a href=\"javascript:evil()\">bad</a></p>"
        "<img src=\"http://img/x.png\" alt=\"pic\">"
        "<ul><li>one<li>two</ul>"
        "<p>broken <b>nesting</p></body></html>";
    char title[32];
    const char *v = 0;

    zd_webdom_init(&d);
    ZD_CHECK_EQ(zd_webdom_parse(&d, html, (uint32_t)strlen(html), 1u << 30), 1);
    ZD_CHECK_OK(zd_webdom_title(&d, title, sizeof(title)));
    ZD_CHECK(strcmp(title, "Hi & Bye") == 0);
    /* onclick dropped */
    {
        uint16_t i;
        int found_h1 = 0;
        for (i = 0; i < d.node_count; ++i) {
            const struct zd_webdom_node *n = zd_webdom_node(&d, i);
            if (n->kind == ZD_WEBDOM_ELEMENT && n->tag == ZD_TAG_H1) {
                found_h1 = 1;
                ZD_CHECK_ERR(zd_webdom_attr_get(&d, i, "onclick", &v),
                             ZD_ENOENT);
            }
        }
        ZD_CHECK(found_h1);
    }
    /* javascript: href dropped, http href kept */
    ZD_CHECK_EQ(zd_webdom_link_count(&d), 2u); /* a[href] + img[src] */
    {
        uint16_t a1 = zd_webdom_link_at(&d, 0);
        ZD_CHECK(zd_webdom_attr_get(&d, a1, "href", &v) == 0);
        ZD_CHECK(strcmp(v, "http://ok/") == 0);
    }
    /* script body is inert */
    {
        uint16_t i;
        for (i = 0; i < d.node_count; ++i) {
            const struct zd_webdom_node *n = zd_webdom_node(&d, i);
            if (n->kind == ZD_WEBDOM_ELEMENT && n->tag == ZD_TAG_SCRIPT)
                ZD_CHECK(n->flags & ZD_WEBDOM_F_INERT);
        }
    }
    ZD_CHECK(d.stats.dropped_attrs >= 2); /* onclick + javascript href */
    /* incremental parse equals one-shot */
    {
        struct zd_webdom inc;
        zd_webdom_init(&inc);
        while (zd_webdom_parse(&inc, html, (uint32_t)strlen(html), 24) == 0)
            ;
        ZD_CHECK_EQ(inc.node_count, d.node_count);
    }
}

static void zt_layout(void) {
    struct zd_webdom d;
    struct zd_weblayout lo;
    struct zd_weblayout_viewport vp;
    const char *html =
        "<h1>Head</h1><p>Some paragraph text that should wrap when the "
        "viewport is narrow enough to force wrapping behaviour.</p>"
        "<a href=\"http://x/\">click</a><hr><ul><li>item</li></ul>";

    zd_webdom_init(&d);
    ZD_CHECK_EQ(zd_webdom_parse(&d, html, (uint32_t)strlen(html), 1u << 30), 1);
    zd_weblayout_init(&lo);
    vp.width = 320;
    vp.height = 200;
    vp.base_scale = 1;
    ZD_CHECK_OK(zd_weblayout_run(&lo, &d, &vp));
    ZD_CHECK(lo.op_count > 4);
    ZD_CHECK(zd_weblayout_content_height(&lo) > 40);
    ZD_CHECK(lo.stats.wraps >= 1);
    /* find-in-page */
    ZD_CHECK_EQ(zd_weblayout_find(&lo, &d, "paragraph"), 1u);
    ZD_CHECK_EQ(zd_weblayout_find(&lo, &d, "zzz"), 0u);
    /* link hit test: click the link's box */
    {
        uint32_t i;
        int32_t hit = -2;
        for (i = 0; i < lo.op_count; ++i) {
            const struct zd_weblayout_op *op = &lo.ops[i];
            if (op->kind == ZD_WL_OP_TEXT && op->link >= 0) {
                hit = zd_weblayout_hit_test(&lo, op->x + 1, op->y + 1, 0);
                break;
            }
        }
        ZD_CHECK(hit >= 0);
    }
    /* themes differ */
    ZD_CHECK(zd_weblayout_theme_light().bg !=
             zd_weblayout_theme_aurora().bg);
}

static void zt_policy(void) {
    struct zd_webpolicy p;
    zd_webpolicy_init(&p);
    zd_webpolicy_load_defaults(&p);
    ZD_CHECK_EQ(zd_webpolicy_blocked(&p, "https://x.doubleclick.net/ad"), 1);
    ZD_CHECK_EQ(zd_webpolicy_blocked(&p, "https://site.com/pagead/js"), 1);
    ZD_CHECK_EQ(zd_webpolicy_blocked(&p, "https://ok.example.com/"), 0);
    /* mixed content */
    ZD_CHECK_ERR(zd_webpolicy_check_fetch(&p, "https://a.com",
                                          "http://cdn.com/x.js", -1, 1),
                 ZD_EPERM);
    ZD_CHECK_OK(zd_webpolicy_check_fetch(&p, "https://a.com",
                                         "https://cdn.com/x.js", -1, 1));
    /* permissions: ASK fails closed for popups */
    ZD_CHECK_ERR(zd_webpolicy_check_fetch(&p, "https://a.com",
                                          "https://a.com/pop", ZD_WP_POPUPS,
                                          1),
                 ZD_EPERM);
    ZD_CHECK_OK(zd_webpolicy_grant(&p, "https://a.com", ZD_WP_POPUPS,
                                   ZD_WP_ALLOW));
    ZD_CHECK_OK(zd_webpolicy_check_fetch(&p, "https://a.com",
                                         "https://a.com/pop", ZD_WP_POPUPS,
                                         1));
    /* private mode refuses grants */
    zd_webpolicy_set_private(&p, 1);
    ZD_CHECK_ERR(zd_webpolicy_grant(&p, "https://b.com", ZD_WP_COOKIES,
                                    ZD_WP_ALLOW),
                 ZD_EPERM);
}

static void zt_engine(void) {
    struct fake_io f;
    struct zd_webengine e;
    struct zd_webengine_config cfg;
    uint32_t slot = 0, slot2 = 0;
    uint64_t now = 10000;
    uint32_t guard = 0;

    memset(&f, 0, sizeof(f));
    {
        static const char *b1 =
            "<html><title>Test Page</title><body><p>hello engine</p></body></html>";
        static const char *b2 =
            "<html><title>Second</title><body>second</body></html>";
        char r1[640], r2[640];
        sprintf(r1,
                "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
                "Cache-Control: max-age=60\r\nContent-Length: %u\r\n\r\n%s",
                (unsigned)strlen(b1), b1);
        sprintf(r2,
                "HTTP/1.1 200 OK\r\nCache-Control: max-age=60\r\n"
                "Content-Length: %u\r\n\r\n%s",
                (unsigned)strlen(b2), b2);
        fake_add(&f, r1);
        fake_add(&f, r2);
    }

    memset(&cfg, 0, sizeof(cfg));
    cfg.connect = fake_connect;
    cfg.read = fake_read;
    cfg.write = fake_write;
    cfg.close = fake_close;
    cfg.resolve = fake_resolve;
    cfg.io_ctx = &f;
    zd_webengine_init(&e, &cfg);

    ZD_CHECK_OK(zd_webengine_new_tab(&e, &slot));
    ZD_CHECK_OK(zd_webengine_new_tab(&e, &slot2));
    ZD_CHECK(slot != slot2);
    ZD_CHECK_OK(zd_webengine_close_tab(&e, slot2));

    /* blocked tracker domain */
    ZD_CHECK_ERR(zd_webengine_navigate(&e, slot, "https://doubleclick.net/x",
                                       now),
                 ZD_EPERM);
    /* real fetch */
    ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://site.test/page",
                                      now));
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_READY);
    ZD_CHECK(strcmp(zd_webengine_title(&e, slot), "Test Page") == 0);
    ZD_CHECK(e.stats.layouts >= 1);

    /* cache hit: navigating away and back must not hit the network */
    {
        int connects_before = f.connects;
        f.cur_resp = 1;
        ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://site.test/other",
                                          now));
        guard = 0;
        while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
            now += 10;
        ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_READY);
        ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://site.test/page",
                                          now));
        guard = 0;
        while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
            now += 10;
        ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_READY);
        ZD_CHECK_EQ(f.connects, connects_before); /* served from cache */
        ZD_CHECK(e.stats.cache_hits >= 1);
    }
    /* back navigation */
    ZD_CHECK_OK(zd_webengine_back(&e, now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    /* zoom + scroll + find (current page after back() is the second) */
    zd_webengine_zoom(&e, 3);
    zd_webengine_scroll(&e, 100);
    ZD_CHECK_EQ(zd_webengine_find(&e, "second"), 1u);
    /* renderer crash + recovery */
    zd_webengine_renderer_crash(&e, now);
    ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_FAILED);
    ZD_CHECK_OK(zd_webengine_recover(&e, now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_READY);
    ZD_CHECK(e.stats.crashes == 1);
    ZD_CHECK(e.stats.recoveries == 1);
    /* paint does not crash */
    {
        uint32_t pixels[320 * 200];
        struct zd_bitmap bm;
        bm.pixels = pixels;
        bm.width = 320;
        bm.height = 200;
        bm.stride_px = 320;
        zd_webengine_paint(&e, &bm, 0);
    }
}

static void zt_h3_doh_flags(void) {
    uint32_t caps = zd_webhttp_caps();
    ZD_CHECK((caps & ZD_WEBHTTP_CAP_H3) != 0);
    ZD_CHECK((caps & ZD_WEBHTTP_CAP_DOH) != 0);
    ZD_CHECK(zd_webhttp_alt_svc_h3("h3=\":443\"; ma=86400") == 1);
    ZD_CHECK(zd_webhttp_alt_svc_h3("h2, h3") == 1);
    ZD_CHECK(zd_webhttp_alt_svc_h3("h3") == 1);
    ZD_CHECK(zd_webhttp_alt_svc_h3(" h3 ") == 1);
    ZD_CHECK(zd_webhttp_alt_svc_h3("h2") == 0);
    ZD_CHECK(zd_webhttp_alt_svc_h3("h30") == 0);
    ZD_CHECK(zd_webhttp_alt_svc_h3("") == 0);
    ZD_CHECK(zd_webhttp_alt_svc_h3(NULL) == 0);
}

static void zt_policy_transport(void) {
    struct fake_io f;
    struct zd_webhttp h;
    struct zd_webhttp_request req;
    struct zd_webpolicy pol;
    char body[64];
    uint64_t now;
    int i;

    memset(&f, 0, sizeof(f));
    for (i = 0; i < 4; ++i) {
        fake_add(&f, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                     "\r\nok");
    }
    zd_webhttp_init(&h, fake_connect, fake_read, fake_write, fake_close,
                    fake_resolve, &f);
    zd_webpolicy_init(&pol);
    ZD_CHECK(h.prefer_h3 == 0 && h.use_doh == 0);
    zd_webhttp_set_policy(&h, &pol);
    /* policy off: plain http request latches no flags */
    memset(&req, 0, sizeof(req));
    req.url = "http://example.com/";
    req.sink = (uint8_t *)body;
    req.sink_cap = sizeof(body);
    now = 1000;
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK(h.prefer_h3 == 0 && h.use_doh == 0);
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    f.cur_resp++;
    /* enable both knobs; https request latches h3 + DoH */
    pol.use_http3 = 1;
    memcpy(pol.doh_endpoint, "https://dns.example/dns-query", 29);
    pol.doh_endpoint[29] = 0;
    memset(&req, 0, sizeof(req));
    req.url = "https://example.com/";
    req.sink = (uint8_t *)body;
    req.sink_cap = sizeof(body);
    now = 2000;
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK(h.prefer_h3 == 1 && h.use_doh == 1);
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    f.cur_resp++;
    /* h3 gating is https-only */
    memset(&req, 0, sizeof(req));
    req.url = "http://example.com/";
    req.sink = (uint8_t *)body;
    req.sink_cap = sizeof(body);
    now = 3000;
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK(h.prefer_h3 == 0 && h.use_doh == 1);
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    f.cur_resp++;
    /* caller flags OR in */
    req.url = "http://example.com/";
    req.prefer_h3 = 1;
    now = 4000;
    ZD_CHECK_OK(zd_webhttp_begin(&h, &req, now));
    ZD_CHECK(h.prefer_h3 == 1);
    ZD_CHECK_EQ(pump_until_done(&h, &now), ZD_WEBHTTP_P_DONE);
    f.cur_resp++;
}

static void zt_doh_resolve(void) {
    /* DNS response for test.example A 1.2.3.4 (query ID is deterministic
     * 0x0000: zdoh_build_query zeroes the header ID) */
    static const uint8_t dns_resp[] = {
        0x00, 0x00, 0x81, 0x80, 0x00, 0x01, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x00,
        0x04, 't', 'e', 's', 't', 0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
        0x00, 0x00, 0x01, 0x00, 0x01,
        0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3c,
        0x00, 0x04, 0x01, 0x02, 0x03, 0x04
    };
    struct fake_io f;
    struct zd_webhttp h;
    struct zd_webpolicy pol;
    uint8_t msg[128];
    uint32_t addr = 0;
    int i;

    for (i = 0; i < 52; ++i)
        msg[i] = 0;
    /* http head + binary dns body */
    {
        static const char head[] =
            "HTTP/1.1 200 OK\r\nContent-Type: application/dns-message\r\n"
            "Content-Length: 46\r\n\r\n";
        uint32_t hl = (uint32_t)strlen(head);
        for (i = 0; i < (int)hl; ++i)
            msg[i] = (uint8_t)head[i];
        for (i = 0; i < (int)sizeof(dns_resp); ++i)
            msg[hl + i] = dns_resp[i];
        memset(&f, 0, sizeof(f));
        fake_add_bin(&f, msg, hl + (uint32_t)sizeof(dns_resp));
        fake_add_bin(&f, msg, hl + (uint32_t)sizeof(dns_resp));
    }
    zd_webhttp_init(&h, fake_connect, fake_read, fake_write, fake_close,
                    fake_resolve, &f);
    zd_webpolicy_init(&pol);
    memcpy(pol.doh_endpoint, "https://dns.example/dns-query", 29);
    pol.doh_endpoint[29] = 0;
    zd_webhttp_set_policy(&h, &pol);
    /* not latched yet: use_doh is set at begin; the helper checks it */
    ZD_CHECK_ERR(zd_webhttp_doh_resolve(&h, "test.example", &addr, 5000),
                 ZD_EPERM);
    h.use_doh = 1; /* as a begin() with the policy would latch */
    ZD_CHECK_OK(zd_webhttp_doh_resolve(&h, "test.example", &addr, 5000));
    ZD_CHECK(addr == 0x04030201u); /* little-endian 1.2.3.4 */
    /* the request carried the base64url query + the DoH Accept header */
    ZD_CHECK(strstr(f.captured, "GET /dns-query?dns=") != 0);
    ZD_CHECK(strstr(f.captured, "Accept: application/dns-message") != 0);
    /* second resolve consumes the next scripted response cleanly */
    f.cur_resp++;
    addr = 0;
    ZD_CHECK_OK(zd_webhttp_doh_resolve(&h, "test.example", &addr, 6000));
    ZD_CHECK(addr == 0x04030201u);
}

static void zt_get_context(void) {
    struct zd_browser b;
    uint32_t id = 0;
    zd_browser_init(&b, 10, 20, 30);
    ZD_CHECK_OK(zd_browser_open(&b, 100, &id));
    ZD_CHECK(zd_browser_get_context(&b, id, "webgl2") ==
             ZD_BROWSER_CTX_WEBGL2);
    /* idempotent */
    ZD_CHECK(zd_browser_get_context(&b, id, "webgl2") ==
             ZD_BROWSER_CTX_WEBGL2);
    /* rebinding to another kind fails */
    ZD_CHECK_ERR(zd_browser_get_context(&b, id, "2d"), ZD_ESTATE);
    /* unknown kind / unknown tab / no document */
    ZD_CHECK_ERR(zd_browser_get_context(&b, id, "webgpu2"), ZD_EINVAL);
    ZD_CHECK_ERR(zd_browser_get_context(&b, id + 100, "2d"), ZD_ENOENT);
    {
        struct zd_browser b2;
        uint32_t id2 = 0;
        zd_browser_init(&b2, 10, 20, 30);
        zd_browser_open(&b2, 10, &id2);
        ZD_CHECK_ERR(zd_browser_event(&b2, id2, ZD_TAB_EV_DISCARD_NOW, 5),
                     0);
        ZD_CHECK_ERR(zd_browser_get_context(&b2, id2, "2d"), ZD_ESTATE);
    }
}

static void zt_incognito(void) {
    struct fake_io f;
    struct zd_webengine e;
    struct zd_webengine_config cfg;
    uint32_t slot = 0;
    uint64_t now = 20000;
    uint32_t guard = 0, i, cached = 0;

    memset(&f, 0, sizeof(f));
    {
        static const char *b =
            "<html><title>Sec</title><body>shh</body></html>";
        char r[256];
        sprintf(r,
                "HTTP/1.1 200 OK\r\nCache-Control: max-age=60\r\n"
                "Content-Length: %u\r\n\r\n%s",
                (unsigned)strlen(b), b);
        fake_add(&f, r);
        fake_add(&f, r);
        fake_add(&f, r);
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.connect = fake_connect;
    cfg.read = fake_read;
    cfg.write = fake_write;
    cfg.close = fake_close;
    cfg.resolve = fake_resolve;
    cfg.io_ctx = &f;
    cfg.private_mode = 1;
    zd_webengine_init(&e, &cfg);
    ZD_CHECK_OK(zd_webengine_new_tab(&e, &slot));

    /* private navigate: fetch works, but nothing is remembered */
    ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://site.test/secret",
                                      now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_READY);
    ZD_CHECK(e.pages[slot].hist_count == 0);
    ZD_CHECK_ERR(zd_webengine_back(&e, now), ZD_ESTATE);
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i)
        cached += e.cache.entries[i].used;
    ZD_CHECK(cached == 0); /* no-store forced while private */

    /* leaving incognito re-enables history + cache */
    zd_webengine_set_private(&e, 0);
    f.cur_resp = 1;
    ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://site.test/pub",
                                      now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    ZD_CHECK_EQ(zd_webengine_stage(&e, slot), ZD_WE_READY);
    ZD_CHECK(e.pages[slot].hist_count == 1);
    cached = 0;
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i)
        cached += e.cache.entries[i].used;
    ZD_CHECK(cached == 1);

    /* re-entering incognito wipes every trace */
    zd_webengine_set_private(&e, 1);
    ZD_CHECK(e.pages[slot].hist_count == 0);
    ZD_CHECK(e.pages[slot].hist[0][0] == 0);
    cached = 0;
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i)
        cached += e.cache.entries[i].used;
    ZD_CHECK(cached == 0);
    ZD_CHECK(e.policy.private_mode == 1);
}

static void zt_reader(void) {
    struct zd_webdom dom;
    struct zd_reader_doc doc;
    struct zd_weblayout lo;
    struct zd_weblayout_viewport vp;
    int r;
    uint32_t i, junk = 0;
    static const char *page =
        "<html><head><title>Reader Test Page</title></head><body>"
        "<nav><a href=\"/\">Home</a><a href=\"/a\">About</a></nav>"
        "<article>"
        "<h1>Big Headline Worth Reading</h1>"
        "<p>First paragraph of the article body which is long enough to "
        "matter for extraction scoring purposes in the reader.</p>"
        "<p>Second paragraph also with plenty of prose text so the scorer "
        "picks this container as the article root for the reader.</p>"
        "</article>"
        "<aside><p>Related junk links that must never appear in the "
        "extracted reader document output at all.</p></aside>"
        "<footer><p>Copyright junk that must not be selected ever.</p>"
        "</footer>"
        "<script>var secret = \"deadbeef\";</script>"
        "</body></html>";

    zd_webdom_init(&dom);
    r = zd_webdom_parse(&dom, page, (uint32_t)strlen(page), 1u << 20);
    ZD_CHECK(r == 1);

    ZD_CHECK_ERR(zd_reader_extract(NULL, &doc), ZD_EINVAL);
    ZD_CHECK_ERR(zd_reader_extract(&dom, NULL), ZD_EINVAL);
    ZD_CHECK_OK(zd_reader_extract(&dom, &doc));
    ZD_CHECK(zd_str_equal(doc.title, "Reader Test Page"));
    ZD_CHECK(doc.block_count == 3); /* h1 heading + two paragraphs */
    ZD_CHECK(doc.blocks[0].heading == 1);
    ZD_CHECK(doc.blocks[1].heading == 0);
    ZD_CHECK(zd_str_equal(doc.blocks[0].text, "Big Headline Worth Reading"));
    for (i = 0; i < doc.block_count; ++i) {
        if (zd_str_equal(doc.blocks[i].text,
                         "Copyright junk that must not be selected ever."))
            ++junk;
        if (zd_str_equal(doc.blocks[i].text,
                         "Related junk links that must never appear in the "
                         "extracted reader document output at all."))
            ++junk;
        if (zd_str_equal(doc.blocks[i].text, "deadbeef"))
            ++junk;
    }
    ZD_CHECK(junk == 0);
    ZD_CHECK(doc.words >= 20);

    /* clean DOM rebuild feeds the normal layout pipeline */
    ZD_CHECK_ERR(zd_reader_to_dom(NULL, &dom), ZD_EINVAL);
    ZD_CHECK_OK(zd_reader_to_dom(&doc, &dom));
    ZD_CHECK(dom.node_count == 9); /* root + (title + 3 blocks) x (el + text) */
    zd_weblayout_init(&lo);
    vp.width = 800;
    vp.height = 600;
    vp.base_scale = 2;
    ZD_CHECK_OK(zd_weblayout_run(&lo, &dom, &vp));
    ZD_CHECK(zd_weblayout_content_height(&lo) > 0);

    /* no article -> -ENOENT */
    zd_webdom_init(&dom);
    ZD_CHECK_ERR(zd_reader_extract(&dom, &doc), ZD_ENOENT);
    {
        static const char *tiny =
            "<html><body><p>too small</p></body></html>";
        zd_webdom_init(&dom);
        ZD_CHECK(zd_webdom_parse(&dom, tiny, (uint32_t)strlen(tiny),
                                 1u << 20) == 1);
        ZD_CHECK_ERR(zd_reader_extract(&dom, &doc), ZD_ENOENT);
    }
}

static uint32_t t_put16(uint8_t *b, uint32_t o, uint32_t v) {
    b[o] = (uint8_t)(v & 0xffu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xffu);
    return o + 2;
}

static uint32_t t_put32(uint8_t *b, uint32_t o, uint32_t v) {
    b[o] = (uint8_t)(v & 0xffu);
    b[o + 1] = (uint8_t)((v >> 8) & 0xffu);
    b[o + 2] = (uint8_t)((v >> 16) & 0xffu);
    b[o + 3] = (uint8_t)((v >> 24) & 0xffu);
    return o + 4;
}

static void zt_session(void) {
    struct fake_io f;
    struct zd_webengine e, e2;
    struct zd_webengine_config cfg;
    uint32_t slot = 0, slot2 = 0, blen = 0;
    uint64_t now = 30000;
    uint32_t guard = 0;
    static uint8_t blob[4096]; /* static: survives engine inits */

    memset(&f, 0, sizeof(f));
    {
        static const char *b =
            "<html><title>S</title><body>session</body></html>";
        char r[192];
        sprintf(r,
                "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n\r\n%s",
                (unsigned)strlen(b), b);
        fake_add(&f, r);
        fake_add(&f, r);
        fake_add(&f, r);
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.connect = fake_connect;
    cfg.read = fake_read;
    cfg.write = fake_write;
    cfg.close = fake_close;
    cfg.resolve = fake_resolve;
    cfg.io_ctx = &f;
    zd_webengine_init(&e, &cfg);
    ZD_CHECK_OK(zd_webengine_new_tab(&e, &slot));
    ZD_CHECK_OK(zd_webengine_new_tab(&e, &slot2));
    ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://a.test/one", now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    ZD_CHECK_OK(zd_webengine_navigate(&e, slot, "http://a.test/two", now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    ZD_CHECK_OK(zd_webengine_navigate(&e, slot2, "http://b.test/three",
                                      now));
    guard = 0;
    while (zd_webengine_tick(&e, now) != 0 && ++guard < 1000)
        now += 10;
    e.pages[slot2].scroll_y = -40;
    e.pages[slot2].zoom = 3;
    ZD_CHECK(e.pages[slot].hist_count == 2);

    /* save */
    ZD_CHECK_ERR(zd_session_save(&e, blob, 16, &blen), ZD_EOVERFLOW);
    ZD_CHECK_OK(zd_session_save(&e, blob, sizeof(blob), &blen));
    ZD_CHECK(blen > 32);

    /* restore into a fresh engine */
    zd_webengine_init(&e2, &cfg);
    ZD_CHECK_EQ(zd_session_restore(&e2, blob, blen), 2);
    ZD_CHECK(e2.focused == 0);
    ZD_CHECK(strcmp(e2.pages[0].url, "http://a.test/two") == 0);
    ZD_CHECK(e2.pages[0].hist_count == 2 && e2.pages[0].hist_pos == 1);
    ZD_CHECK(strcmp(e2.pages[0].hist[0], "http://a.test/one") == 0);
    ZD_CHECK(strcmp(e2.pages[1].url, "http://b.test/three") == 0);
    ZD_CHECK(e2.pages[1].scroll_y == -40 && e2.pages[1].zoom == 3);
    ZD_CHECK(e2.pages[1].tab_id == 0);
    ZD_CHECK(zd_webengine_stage(&e2, 0) == ZD_WE_IDLE);

    /* private engines refuse both ways */
    {
        struct zd_webengine pe;
        struct zd_webengine_config pc = cfg;
        uint32_t n = 0;
        pc.private_mode = 1;
        zd_webengine_init(&pe, &pc);
        ZD_CHECK_ERR(zd_session_save(&pe, blob, sizeof(blob), &n),
                     ZD_EPERM);
        ZD_CHECK_ERR(zd_session_restore(&pe, blob, blen), ZD_EPERM);
    }

    /* forged / malformed blobs */
    {
        uint8_t bad[256];
        uint32_t o;
        uint32_t n;
        ZD_CHECK_ERR(zd_session_restore(&e2, blob, 0), ZD_EINVAL);
        zd_memcpy(bad, blob, blen > 256 ? 256 : blen);
        bad[0] ^= 0xff; /* bad magic */
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, blen), ZD_EINVAL);
        zd_memcpy(bad, blob, 256);
        o = t_put32(bad, 0, ZD_SESSION_MAGIC);
        o = t_put16(bad, o, 99); /* bad version */
        o = t_put16(bad, o, 1);
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, 8), ZD_EINVAL);
        o = t_put32(bad, 0, ZD_SESSION_MAGIC);
        o = t_put16(bad, o, ZD_SESSION_VERSION);
        o = t_put16(bad, o, 9); /* page_count over cap */
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, 8), ZD_EOVERFLOW);
        o = t_put32(bad, 0, ZD_SESSION_MAGIC);
        o = t_put16(bad, o, ZD_SESSION_VERSION);
        o = t_put16(bad, o, 1);
        o = t_put16(bad, o, 0xffffu); /* url_len forged */
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, o + 2), ZD_EOVERFLOW);
        /* truncation mid-page */
        ZD_CHECK_ERR(zd_session_restore(&e2, blob, blen - 1), ZD_EINVAL);
        /* handcrafted page: hist_count forged */
        o = t_put32(bad, 0, ZD_SESSION_MAGIC);
        o = t_put16(bad, o, ZD_SESSION_VERSION);
        o = t_put16(bad, o, 1);
        bad[o++] = 'u'; o = t_put16(bad, o - 1, 1); /* url_len=1 */
        bad[o++] = 'u';
        o = t_put16(bad, o, 0); /* title_len=0 */
        o = t_put32(bad, o, 0); /* scroll */
        bad[o++] = 1;           /* zoom */
        bad[o++] = 0;           /* pad */
        o = t_put16(bad, o, 9); /* hist_count over cap */
        o = t_put16(bad, o, 0);
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, o), ZD_EOVERFLOW);
        /* zoom forged */
        o = t_put32(bad, 0, ZD_SESSION_MAGIC);
        o = t_put16(bad, o, ZD_SESSION_VERSION);
        o = t_put16(bad, o, 1);
        o = t_put16(bad, o, 1);
        bad[o++] = 'u';
        o = t_put16(bad, o, 0);
        o = t_put32(bad, o, 0);
        bad[o++] = 9; /* zoom > 4 */
        bad[o++] = 0;
        o = t_put16(bad, o, 0);
        o = t_put16(bad, o, 0);
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, o), ZD_EINVAL);
        /* hist_pos nonzero with empty hist */
        o = t_put32(bad, 0, ZD_SESSION_MAGIC);
        o = t_put16(bad, o, ZD_SESSION_VERSION);
        o = t_put16(bad, o, 1);
        o = t_put16(bad, o, 1);
        bad[o++] = 'u';
        o = t_put16(bad, o, 0);
        o = t_put32(bad, o, 0);
        bad[o++] = 1;
        bad[o++] = 0;
        o = t_put16(bad, o, 0); /* hist_count 0 */
        o = t_put16(bad, o, 1); /* hist_pos 1 -> inconsistent */
        ZD_CHECK_ERR(zd_session_restore(&e2, bad, o), ZD_EINVAL);
        /* NULL args */
        ZD_CHECK_ERR(zd_session_save(NULL, bad, 64, &n), ZD_EINVAL);
        ZD_CHECK_ERR(zd_session_save(&e, NULL, 64, &n), ZD_EINVAL);
        ZD_CHECK_ERR(zd_session_save(&e, bad, 64, NULL), ZD_EINVAL);
        ZD_CHECK_ERR(zd_session_restore(NULL, bad, 64), ZD_EINVAL);
        ZD_CHECK_ERR(zd_session_restore(&e, NULL, 64), ZD_EINVAL);
    }
}

void zd_test_zbrowser_suite(void) {
    ZD_RUN(zt_http_basics);
    ZD_RUN(zt_http_chunked_and_redirect);
    ZD_RUN(zt_cache);
    ZD_RUN(zt_dom);
    ZD_RUN(zt_layout);
    ZD_RUN(zt_policy);
    ZD_RUN(zt_engine);
    ZD_RUN(zt_incognito);
    ZD_RUN(zt_reader);
    ZD_RUN(zt_session);
    ZD_RUN(zt_h3_doh_flags);
    ZD_RUN(zt_policy_transport);
    ZD_RUN(zt_doh_resolve);
    ZD_RUN(zt_get_context);
}
