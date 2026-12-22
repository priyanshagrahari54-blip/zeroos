/* HTTP message layer tests (webhttp).  Inputs are split at every position
 * and fed one byte at a time to exercise the incremental parser. */

#include <zeroos/desktop/webhttp.h>
#include "test_harness.h"

/* Feeds data in pieces of `piece` bytes, collecting body output.  Returns the
 * final parser result (WH_DONE, WH_NEED_MORE, or a negative error). */
static int feed_pieces(struct wh_parser *p, const uint8_t *data, uint32_t len,
                       uint32_t piece, uint8_t *body, uint32_t *body_len, uint32_t body_cap) {
    uint32_t off = 0;
    *body_len = 0;
    while (off < len) {
        uint32_t take = len - off;
        uint32_t used = 0, bn = 0;
        int r;
        if (take > piece) take = piece;
        r = wh_feed(p, data + off, take, &used, body + *body_len, body_cap - *body_len, &bn);
        *body_len += bn;
        if (r < 0) return r;
        off += used;
        if (r == WH_DONE) return WH_DONE;
        /* no progress with a non-empty piece: the body buffer is full */
        if (used == 0 && bn == 0) return WH_NEED_MORE;
    }
    return WH_NEED_MORE;
}

/* Feeds a string literal; the length comes from the string itself. */
static int feed_str(struct wh_parser *p, const char *s, uint32_t piece, uint8_t *body,
                    uint32_t *body_len, uint32_t body_cap) {
    return feed_pieces(p, (const uint8_t *)s, (uint32_t)zd_str_length(s), piece, body, body_len,
                       body_cap);
}

static void test_request_build(void) {
    uint8_t out[512];
    int n = wh_request_build(out, sizeof(out), WH_GET, "example.com", "/a?b=1", 1);
    static const char want[] =
        "GET /a?b=1 HTTP/1.1\r\nHost: example.com\r\n"
        "User-Agent: ZeroOS-webhttp/1\r\nAccept-Encoding: identity\r\n"
        "Connection: close\r\n\r\n";
    ZD_CHECK(n == (int)(sizeof(want) - 1));
    ZD_CHECK(n > 0 && zd_memcmp(out, want, (size_t)n) == 0);

    n = wh_request_build(out, sizeof(out), WH_HEAD, "h.test:8443", "/", 0);
    ZD_CHECK(n > 0 && zd_memcmp(out, "HEAD / HTTP/1.1\r\nHost: h.test:8443\r\n", 36) == 0);
    ZD_CHECK(n > 0 && zd_memcmp(out + n - 4, "\r\n\r\n", 4) == 0);
}

static void test_request_rejects(void) {
    uint8_t out[512];
    /* CR/LF or space in a field would inject headers or split the request line */
    ZD_CHECK_ERR(wh_request_build(out, sizeof(out), WH_GET, "a.test\r\nX: y", "/", 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_request_build(out, sizeof(out), WH_GET, "a.test", "/x y", 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_request_build(out, sizeof(out), WH_GET, "a.test", "no-slash", 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_request_build(out, sizeof(out), WH_GET, "a.test", "/x#frag", 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_request_build(out, sizeof(out), WH_GET, "", "/", 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_request_build(out, sizeof(out), 9, "a.test", "/", 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_request_build(out, 10, WH_GET, "a.test", "/", 1), ZD_EOVERFLOW);
}

static void test_content_length(void) {
    static const char msg[] =
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 11\r\n\r\nhello world";
    uint8_t body[64];
    uint32_t bl = 0, split;
    for (split = 1; split <= 12; split += 11) { /* byte-at-a-time and one large piece */
        struct wh_parser p;
        const struct wh_response *r;
        const char *v = 0;
        uint32_t vl = 0;
        int rc;
        wh_parser_init(&p, 0);
        rc = feed_pieces(&p, (const uint8_t *)msg, sizeof(msg) - 1, split, body, &bl, sizeof(body));
        ZD_CHECK_EQ(rc, WH_DONE);
        ZD_CHECK_EQ(bl, 11u);
        ZD_CHECK(zd_memcmp(body, "hello world", 11) == 0);
        r = wh_parser_response(&p);
        ZD_CHECK(r != 0);
        if (r) {
            ZD_CHECK_EQ(r->status, 200);
            ZD_CHECK(r->has_length && r->content_length == 11);
            ZD_CHECK(!r->chunked && !r->connection_close);
            ZD_CHECK(wh_response_get(r, "content-type", &v, &vl) == 1);
            ZD_CHECK(vl == 10 && zd_memcmp(v, "text/plain", 10) == 0);
            ZD_CHECK(wh_response_get(r, "X-Missing", 0, 0) == 0);
        }
    }
    /* byte-by-byte */
    {
        struct wh_parser p;
        int rc;
        wh_parser_init(&p, 0);
        rc = feed_pieces(&p, (const uint8_t *)msg, sizeof(msg) - 1, 1, body, &bl, sizeof(body));
        ZD_CHECK_EQ(rc, WH_DONE);
        ZD_CHECK_EQ(bl, 11u);
    }
}

static void test_chunked(void) {
    /* extension, two chunks, zero chunk, trailer, hex size in upper case */
    static const char msg[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
        "5;name=val\r\nhello\r\n6\r\n world\r\nA\r\n0123456789\r\n0\r\nX-Trail: 1\r\n\r\n";
    uint8_t body[64];
    uint32_t bl = 0;
    uint32_t piece;
    for (piece = 1; piece <= 7; piece += 6) {
        struct wh_parser p;
        int rc;
        wh_parser_init(&p, 0);
        rc = feed_pieces(&p, (const uint8_t *)msg, sizeof(msg) - 1, piece, body, &bl, sizeof(body));
        ZD_CHECK_EQ(rc, WH_DONE);
        ZD_CHECK_EQ(bl, 5u + 6u + 10u);
        ZD_CHECK(zd_memcmp(body, "hello world0123456789", 21) == 0);
        ZD_CHECK(wh_parser_response(&p)->chunked);
        ZD_CHECK(wh_parser_response(&p)->connection_close);
    }
}

static void test_chunked_rejects(void) {
    uint8_t body[32];
    uint32_t bl = 0;
    struct wh_parser p;
    int rc;
    /* non-hex size */
    wh_parser_init(&p, 0);
    rc = feed_str(&p, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "zz\r\n", 64, body, &bl, sizeof(body));
    ZD_CHECK_ERR(rc, ZD_EINVAL);
    /* size with more digits than allowed */
    wh_parser_init(&p, 0);
    rc = feed_str(&p, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "1234567890123456\r\n", 64, body, &bl, sizeof(body));
    ZD_CHECK_ERR(rc, ZD_EOVERFLOW);
    /* size line without its LF */
    wh_parser_init(&p, 0);
    rc = feed_str(&p, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "5\rhello", 64, body, &bl, sizeof(body));
    ZD_CHECK_ERR(rc, ZD_EINVAL);
    /* chunk data not followed by CRLF */
    wh_parser_init(&p, 0);
    rc = feed_str(&p, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "2\r\nabXX0\r\n\r\n", 64, body, &bl, sizeof(body));
    ZD_CHECK_ERR(rc, ZD_EINVAL);
}

static void test_close_delimited(void) {
    static const char msg[] = "HTTP/1.0 200 OK\r\nServer: t\r\n\r\nstream until close";
    uint8_t body[64];
    uint32_t bl = 0;
    struct wh_parser p;
    int rc;
    wh_parser_init(&p, 0);
    rc = feed_pieces(&p, (const uint8_t *)msg, sizeof(msg) - 1, 5, body, &bl, sizeof(body));
    ZD_CHECK_EQ(rc, WH_NEED_MORE);
    ZD_CHECK_EQ(bl, 18u);
    ZD_CHECK(wh_eof(&p) == WH_DONE);
    ZD_CHECK_EQ(wh_eof(&p), 0);
    ZD_CHECK_EQ(wh_parser_response(&p)->version_minor, 0);
}

static void test_eof_truncated(void) {
    uint8_t body[64];
    uint32_t bl = 0;
    struct wh_parser p;
    wh_parser_init(&p, 0);
    feed_pieces(&p, (const uint8_t *)"HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nabc",
                (uint32_t)zd_str_length("HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nabc"),
                64, body, &bl, sizeof(body));
    ZD_CHECK_ERR(wh_eof(&p), ZD_EINVAL);

    wh_parser_init(&p, 0);
    feed_pieces(&p, (const uint8_t *)"HTTP/1.1 200 OK\r\nTransfer-Enc",
                (uint32_t)zd_str_length("HTTP/1.1 200 OK\r\nTransfer-Enc"), 64, body, &bl,
                sizeof(body));
    ZD_CHECK_ERR(wh_eof(&p), ZD_EINVAL);
    ZD_CHECK(wh_parser_response(&p) == 0);
}

static void test_no_body_statuses(void) {
    uint8_t body[16];
    uint32_t bl = 0;
    struct wh_parser p;
    int rc;
    wh_parser_init(&p, 0);
    rc = feed_str(&p, "HTTP/1.1 204 No Content\r\n\r\n", 64, body, &bl,
                     sizeof(body));
    ZD_CHECK_EQ(rc, WH_DONE);
    ZD_CHECK_EQ(bl, 0u);

    /* HEAD: the Content-Length describes the GET body, which is not sent */
    wh_parser_init(&p, 1);
    rc = feed_str(&p, "HTTP/1.1 200 OK\r\nContent-Length: 5000\r\n\r\n", 64,
                     body, &bl, sizeof(body));
    ZD_CHECK_EQ(rc, WH_DONE);
    ZD_CHECK_EQ(bl, 0u);
    ZD_CHECK(wh_parser_response(&p)->content_length == 5000);
}

static void test_informational_skipped(void) {
    static const char msg[] =
        "HTTP/1.1 103 Early Hints\r\nLink: </x>\r\n\r\n"
        "HTTP/1.1 100 Continue\r\n\r\n"
        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    uint8_t body[16];
    uint32_t bl = 0;
    struct wh_parser p;
    int rc;
    wh_parser_init(&p, 0);
    rc = feed_pieces(&p, (const uint8_t *)msg, sizeof(msg) - 1, 3, body, &bl, sizeof(body));
    ZD_CHECK_EQ(rc, WH_DONE);
    ZD_CHECK_EQ(wh_parser_response(&p)->status, 200);
    ZD_CHECK(bl == 2 && zd_memcmp(body, "ok", 2) == 0);
    /* 101 is an upgrade we did not ask for */
    wh_parser_init(&p, 0);
    rc = feed_str(&p, "HTTP/1.1 101 Switching Protocols\r\n\r\n", 64, body,
                     &bl, sizeof(body));
    ZD_CHECK_ERR(rc, ZD_EINVAL);
}

static void test_backpressure(void) {
    /* body buffer of 3 bytes: parser must stop consuming and resume without loss */
    static const char msg[] = "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123456789";
    uint8_t out[16], small[3];
    uint32_t total = 0, off = 0, used, bn;
    struct wh_parser p;
    int r;
    wh_parser_init(&p, 0);
    for (;;) {
        r = wh_feed(&p, (const uint8_t *)msg + off, (uint32_t)(sizeof(msg) - 1) - off, &used, small,
                    sizeof(small), &bn);
        if (bn) zd_memcpy(out + total, small, bn);
        total += bn;
        off += used;
        if (r == WH_DONE) break;
        ZD_CHECK_EQ(r, WH_NEED_MORE);
        if (r != WH_NEED_MORE || total > 10) break;
        if (used == 0 && bn == 0) break;
    }
    ZD_CHECK_EQ(r, WH_DONE);
    ZD_CHECK_EQ(total, 10u);
    ZD_CHECK(zd_memcmp(out, "0123456789", 10) == 0);
}

static void test_smuggling_rejects(void) {
    struct {
        const char *msg;
        int err;
    } cases[] = {
        /* Content-Length with Transfer-Encoding: classic smuggling */
        {"HTTP/1.1 200 OK\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n", ZD_EINVAL},
        /* conflicting Content-Length values */
        {"HTTP/1.1 200 OK\r\nContent-Length: 4\r\nContent-Length: 5\r\n\r\n", ZD_EINVAL},
        /* unsupported coding */
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n", ZD_EINVAL},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked, gzip\r\n\r\n", ZD_EINVAL},
        /* non-digit or signed length */
        {"HTTP/1.1 200 OK\r\nContent-Length: +4\r\n\r\n", ZD_EINVAL},
        {"HTTP/1.1 200 OK\r\nContent-Length: 4x\r\n\r\n", ZD_EINVAL},
        /* bare LF and bare CR */
        {"HTTP/1.1 200 OK\nContent-Length: 0\r\n\r\n", ZD_EINVAL},
        {"HTTP/1.1 200 OK\r\nX: a\rb\r\n\r\n", ZD_EINVAL},
        /* obs-fold continuation line */
        {"HTTP/1.1 200 OK\r\nX: a\r\n b\r\n\r\n", ZD_EINVAL},
        /* whitespace before the colon */
        {"HTTP/1.1 200 OK\r\nContent-Length : 0\r\n\r\n", ZD_EINVAL},
        /* control byte in a value */
        {"HTTP/1.1 200 OK\r\nX: a\x01b\r\n\r\n", ZD_EINVAL},
        /* bad status line */
        {"HTTP/2.0 200 OK\r\n\r\n", ZD_EINVAL},
        {"HTTP/1.1 999 X\r\n\r\n", ZD_EINVAL},
        {"HTTP/1.1 20 X\r\n\r\n", ZD_EINVAL},
        {"HTTP/1.1 200X\r\n\r\n", ZD_EINVAL},
        {"\r\nHTTP/1.1 200 OK\r\n\r\n", ZD_EINVAL},
        /* empty field name */
        {"HTTP/1.1 200 OK\r\n: v\r\n\r\n", ZD_EINVAL},
    };
    size_t i;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct wh_parser p;
        uint8_t body[8];
        uint32_t bl = 0;
        int rc;
        wh_parser_init(&p, 0);
        rc = feed_pieces(&p, (const uint8_t *)cases[i].msg, (uint32_t)zd_str_length(cases[i].msg),
                         64, body, &bl, sizeof(body));
        ZD_CHECK_ERR(rc, cases[i].err);
    }
}

static void test_header_limits(void) {
    /* 65 headers exceed WH_MAX_HEADERS */
    static uint8_t msg[4096];
    uint32_t n = 0, i;
    struct wh_parser p;
    uint8_t body[8];
    uint32_t bl = 0;
    const char *head = "HTTP/1.1 200 OK\r\n";
    zd_memcpy(msg, head, zd_str_length(head));
    n = (uint32_t)zd_str_length(head);
    for (i = 0; i < WH_MAX_HEADERS + 1; ++i) {
        msg[n++] = 'X';
        msg[n++] = (uint8_t)('a' + (i % 26));
        msg[n++] = ':';
        msg[n++] = ' ';
        msg[n++] = '1';
        msg[n++] = '\r';
        msg[n++] = '\n';
    }
    msg[n++] = '\r';
    msg[n++] = '\n';
    wh_parser_init(&p, 0);
    ZD_CHECK_ERR(feed_pieces(&p, msg, n, 4096, body, &bl, sizeof(body)), ZD_EOVERFLOW);

    /* oversize header block */
    {
        static uint8_t big[WH_BLOCK_MAX + 64];
        zd_memset(big, 'a', sizeof(big));
        zd_memcpy(big, head, zd_str_length(head));
        wh_parser_init(&p, 0);
        ZD_CHECK_ERR(feed_pieces(&p, big, sizeof(big), 4096, body, &bl, sizeof(body)),
                     ZD_EOVERFLOW);
    }
}

static void test_fields_map(void) {
    static const struct wh_field fields[] = {
        {":status", 7, "200", 3},
        {"content-type", 12, "text/html", 9},
        {"content-length", 14, "6", 1},
    };
    struct wh_response r;
    const char *v = 0;
    uint32_t vl = 0;
    ZD_CHECK_OK(wh_response_from_fields(&r, fields, 3));
    ZD_CHECK_EQ(r.status, 200);
    ZD_CHECK(r.has_length && r.content_length == 6);
    ZD_CHECK(wh_response_get(&r, "CONTENT-TYPE", &v, &vl) == 1 && vl == 9);
    ZD_CHECK(wh_body_check(&r, 6, 1) == 0);
    ZD_CHECK(wh_body_check(&r, 7, 0) == -ZD_EOVERFLOW);
    ZD_CHECK(wh_body_check(&r, 5, 1) == -ZD_EINVAL);
    ZD_CHECK(wh_body_check(&r, 5, 0) == 0);

    /* no content-length: any body length is accepted until END_STREAM */
    {
        static const struct wh_field nolen[] = {{":status", 7, "404", 3}};
        ZD_CHECK_OK(wh_response_from_fields(&r, nolen, 1));
        ZD_CHECK(r.status == 404 && !r.has_length);
        ZD_CHECK(wh_body_check(&r, 123456, 1) == 0);
    }
}

static void test_fields_rejects(void) {
    static const struct wh_field no_status[] = {{"content-type", 12, "x", 1}};
    static const struct wh_field bad_status[] = {{":status", 7, "20x", 3}};
    static const struct wh_field upper[] = {{":status", 7, "200", 3}, {"Content-Type", 12, "x", 1}};
    static const struct wh_field pseudo[] = {{":status", 7, "200", 3}, {":path", 5, "/", 1}};
    static const struct wh_field conn[] = {{":status", 7, "200", 3}, {"connection", 10, "close", 5}};
    static const struct wh_field te[] = {
        {":status", 7, "200", 3}, {"transfer-encoding", 17, "chunked", 7}};
    static const struct wh_field clash[] = {
        {":status", 7, "200", 3}, {"content-length", 14, "4", 1}, {"content-length", 14, "5", 1}};
    struct wh_response r;
    ZD_CHECK_ERR(wh_response_from_fields(&r, no_status, 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, bad_status, 1), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, upper, 2), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, pseudo, 2), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, conn, 2), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, te, 2), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, clash, 3), ZD_EINVAL);
    ZD_CHECK_ERR(wh_response_from_fields(&r, no_status, 0), ZD_EINVAL);
}

static void test_no_body_when_done_immediately(void) {
    /* a zero-length body completes at the end of the head */
    struct wh_parser p;
    uint8_t body[4];
    uint32_t used = 0, bn = 0;
    int r;
    static const char msg[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\nEXTRA";
    wh_parser_init(&p, 0);
    r = wh_feed(&p, (const uint8_t *)msg, (uint32_t)(sizeof(msg) - 1), &used, body, sizeof(body), &bn);
    ZD_CHECK_EQ(r, WH_DONE);
    ZD_CHECK_EQ(bn, 0u);
    /* pipelined bytes after the message are not consumed */
    ZD_CHECK_EQ(used, (uint32_t)(sizeof(msg) - 1 - 5));
}

static void test_version_selection(void) {
    enum wh_version v = 0;
    /* https: HTTP/3 when ready, else HTTP/2 when ALPN chose h2, else HTTP/1.1 */
    ZD_CHECK_OK(wh_select_version(1, 1, 1, &v)); ZD_CHECK(v == WH_V_3);
    ZD_CHECK_OK(wh_select_version(1, 1, 0, &v)); ZD_CHECK(v == WH_V_3);
    ZD_CHECK_OK(wh_select_version(1, 0, 1, &v)); ZD_CHECK(v == WH_V_2);
    ZD_CHECK_OK(wh_select_version(1, 0, 0, &v)); ZD_CHECK(v == WH_V_1_1);
    /* http: never HTTP/2 or HTTP/3, even when the flags say so */
    ZD_CHECK_OK(wh_select_version(0, 1, 1, &v)); ZD_CHECK(v == WH_V_1_1);
    ZD_CHECK_OK(wh_select_version(0, 0, 1, &v)); ZD_CHECK(v == WH_V_1_1);
    ZD_CHECK_ERR(wh_select_version(1, 0, 0, NULL), ZD_EINVAL);
}

void zd_test_webhttp_suite(void) {
    ZD_RUN(test_request_build);
    ZD_RUN(test_request_rejects);
    ZD_RUN(test_content_length);
    ZD_RUN(test_chunked);
    ZD_RUN(test_chunked_rejects);
    ZD_RUN(test_close_delimited);
    ZD_RUN(test_eof_truncated);
    ZD_RUN(test_no_body_statuses);
    ZD_RUN(test_informational_skipped);
    ZD_RUN(test_backpressure);
    ZD_RUN(test_smuggling_rejects);
    ZD_RUN(test_header_limits);
    ZD_RUN(test_fields_map);
    ZD_RUN(test_fields_rejects);
    ZD_RUN(test_no_body_when_done_immediately);
    ZD_RUN(test_version_selection);
}
