/* HTTP/2 client connection tests (zh2conn).  Frames are built by hand from
 * RFC 7540 section 4 and checked byte for byte where the layout is fixed by
 * the RFC (preface, SETTINGS, PING ACK, WINDOW_UPDATE, RST_STREAM, GOAWAY).
 * Request header blocks are checked by decoding them with a separate HPACK
 * decoder, which also proves the encoder output is valid HPACK. */

#include <zeroos/desktop/zh2conn.h>
#include "test_harness.h"

static struct zh2c_conn g_c;   /* ~30 KB: static, not stack */
static struct zh2c_conn g_c2;
static struct zhpack_dec g_peer_dec;
static struct zhpack_out g_dec_out;
static uint8_t g_out[70000 + 512];

static uint32_t mkframe(uint8_t *b, uint8_t type, uint8_t flags, uint32_t stream, const uint8_t *p, uint32_t n) {
    int r = zhttp2_write_frame_header(b, n, type, flags, stream);
    if (r != 0)
        return 0;
    if (n)
        zd_memcpy(b + 9, p, n);
    return 9 + n;
}

/* Reads frame k of a buffer; advances *off.  Returns 0 when parsed. */
static int next_frame(const uint8_t *buf, uint32_t total, uint32_t *off, struct zhttp2_frame *f) {
    if (*off >= total)
        return -1;
    if (zhttp2_parse_frame_header(buf + *off, total - *off, 1u << 24, f) != 0)
        return -1;
    if (*off + 9 + f->len > total)
        return -1;
    *off += 9 + f->len;
    return 0;
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Feeds one complete frame to the connection. */
static int input(struct zh2c_conn *c, const uint8_t *frame, uint32_t len, struct zh2c_event *ev, uint32_t *outn) {
    return zh2c_input(c, frame, len, g_out, sizeof(g_out), outn, ev);
}

static uint32_t build_resp_block(uint8_t *b) {
    int n;
    b[0] = 0x88; /* :status 200 (static table index 8) */
    n = zhpack_encode_literal(b + 1, 200, (const uint8_t *)"content-type", 12,
                              (const uint8_t *)"text/plain", 10);
    return 1 + (uint32_t)n;
}

/* Starts a connection and opens one request on stream 1. */
static void open_one(struct zh2c_conn *c, int end_stream) {
    static const struct zh2c_hdr req[4] = {
        {(const uint8_t *)":method", 7, (const uint8_t *)"GET", 3},
        {(const uint8_t *)":scheme", 7, (const uint8_t *)"https", 5},
        {(const uint8_t *)":authority", 10, (const uint8_t *)"ztls.test", 9},
        {(const uint8_t *)":path", 5, (const uint8_t *)"/", 1},
    };
    uint32_t n = 0, sid = 0, len;
    struct zh2c_event ev;
    uint8_t set[9];
    ZD_CHECK_OK(zh2c_init(c));
    ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
    /* the server's SETTINGS must come first (RFC 7540 3.5) */
    len = mkframe(set, ZHTTP2_T_SETTINGS, 0, 0, NULL, 0);
    ZD_CHECK_OK(input(c, set, len, &ev, &n));
    ZD_CHECK_OK(zh2c_open_request(c, req, 4, end_stream, g_out, sizeof(g_out), &n, &sid));
    ZD_CHECK(sid == 1);
}

static void test_start_bytes(void) {
    struct zh2c_conn c;
    uint32_t n = 0, off = 0;
    struct zhttp2_frame f;
    ZD_CHECK_OK(zh2c_init(&c));
    ZD_CHECK(zh2c_state(&c) == ZH2C_NEW);
    ZD_CHECK_ERR(zh2c_start(&c, g_out, 63, &n), ZD_EOVERFLOW);
    ZD_CHECK_OK(zh2c_start(&c, g_out, sizeof(g_out), &n));
    ZD_CHECK(n == 24 + 9 + 24);
    ZD_CHECK(zd_memcmp(g_out, zhttp2_preface, 24) == 0);
    off = 24;
    ZD_CHECK(next_frame(g_out, n, &off, &f) == 0);
    ZD_CHECK(f.type == ZHTTP2_T_SETTINGS && f.flags == 0 && f.stream == 0 && f.len == 24);
    /* HEADER_TABLE_SIZE 4096, ENABLE_PUSH 0, INITIAL_WINDOW 65535, MAX_HEADER_LIST 8192 */
    ZD_CHECK(g_out[33] == 0x00 && g_out[34] == 0x01 && be32(g_out + 35) == 4096);
    ZD_CHECK(g_out[39] == 0x00 && g_out[40] == 0x02 && be32(g_out + 41) == 0);
    ZD_CHECK(g_out[45] == 0x00 && g_out[46] == 0x04 && be32(g_out + 47) == 65535);
    ZD_CHECK(g_out[51] == 0x00 && g_out[52] == 0x06 && be32(g_out + 53) == 8192);
    ZD_CHECK(zh2c_state(&c) == ZH2C_READY);
    ZD_CHECK_ERR(zh2c_start(&c, g_out, sizeof(g_out), &n), ZD_ESTATE);
    ZD_CHECK_ERR(zh2c_init(NULL), ZD_EINVAL);
}

static void test_first_frame_must_be_settings(void) {
    struct zh2c_conn *c = &g_c2;
    struct zh2c_event ev;
    uint8_t f[9 + 8];
    uint32_t n = 0, len;
    ZD_CHECK_OK(zh2c_init(c));
    ZD_CHECK_ERR(input(c, f, 9, &ev, &n), ZD_ESTATE); /* before start */
    ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
    len = mkframe(f, ZHTTP2_T_PING, 0, 0, (const uint8_t *)"12345678", 8);
    ZD_CHECK(input(c, f, len, &ev, &n) == -ZD_EINVAL);
    ZD_CHECK(zh2c_state(c) == ZH2C_FAILED);
    /* the GOAWAY carries PROTOCOL_ERROR */
    ZD_CHECK(n == 17 && g_out[3] == ZHTTP2_T_GOAWAY && be32(g_out + 9 + 4) == ZH2C_E_PROTOCOL);
    ZD_CHECK_ERR(input(c, f, len, &ev, &n), ZD_ESTATE);
}

static void test_server_settings_and_ack(void) {
    struct zh2c_conn *c = &g_c2;
    struct zh2c_event ev;
    uint8_t f[9 + 6];
    uint32_t n = 0, len;
    ZD_CHECK_OK(zh2c_init(c));
    ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
    len = mkframe(f, ZHTTP2_T_SETTINGS, 0, 0, NULL, 0);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(n == 9 && g_out[3] == ZHTTP2_T_SETTINGS && g_out[4] == ZHTTP2_F_ACK && be32(g_out + 5) == 0);
    ZD_CHECK(ev.type == ZH2C_EV_NONE);
    /* ENABLE_PUSH may only be 0 or 1 */
    {
        uint8_t bad[6] = {0x00, 0x02, 0, 0, 0, 2};
        len = mkframe(f, ZHTTP2_T_SETTINGS, 0, 0, bad, 6);
        ZD_CHECK_OK(zh2c_init(c));
        ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
        ZD_CHECK(input(c, f, len, &ev, &n) == -ZD_EINVAL);
        ZD_CHECK(zh2c_state(c) == ZH2C_FAILED);
    }
    /* INITIAL_WINDOW above 2^31-1 is a flow-control error */
    {
        uint8_t big[6] = {0x00, 0x04, 0x80, 0, 0, 0};
        len = mkframe(f, ZHTTP2_T_SETTINGS, 0, 0, big, 6);
        ZD_CHECK_OK(zh2c_init(c));
        ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
        ZD_CHECK(input(c, f, len, &ev, &n) == -ZD_EPERM);
    }
}

static void test_request_frame(void) {
    uint32_t off = 0, sid = 0, n = 0;
    struct zhttp2_frame f;
    struct zh2c_conn *c = &g_c;
    static const struct zh2c_hdr req[4] = {
        {(const uint8_t *)":method", 7, (const uint8_t *)"GET", 3},
        {(const uint8_t *)":scheme", 7, (const uint8_t *)"https", 5},
        {(const uint8_t *)":authority", 10, (const uint8_t *)"ztls.test", 9},
        {(const uint8_t *)":path", 5, (const uint8_t *)"/", 1},
    };
    ZD_CHECK_OK(zh2c_init(c));
    ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
    ZD_CHECK_ERR(zh2c_open_request(c, req, 4, 1, g_out, 32, &n, &sid), ZD_EOVERFLOW);
    ZD_CHECK_OK(zh2c_open_request(c, req, 4, 1, g_out, sizeof(g_out), &n, &sid));
    ZD_CHECK(sid == 1);
    ZD_CHECK(zh2c_state(c) == ZH2C_READY);
    off = 0;
    ZD_CHECK(next_frame(g_out, n, &off, &f) == 0);
    ZD_CHECK(f.type == ZHTTP2_T_HEADERS && f.flags == (ZHTTP2_F_END_STREAM | ZHTTP2_F_END_HEADERS) && f.stream == 1);
    /* the block decodes back to the same four pseudo-headers */
    zhpack_dec_init(&g_peer_dec, 4096);
    ZD_CHECK_OK(zhpack_decode(&g_peer_dec, g_out + 9, f.len, &g_dec_out));
    ZD_CHECK(g_dec_out.count == 4);
    ZD_CHECK(g_dec_out.hdrs[0].name_len == 7 && zd_memcmp(g_dec_out.hdrs[0].name, ":method", 7) == 0);
    ZD_CHECK(g_dec_out.hdrs[0].value_len == 3 && zd_memcmp(g_dec_out.hdrs[0].value, "GET", 3) == 0);
    ZD_CHECK(g_dec_out.hdrs[3].value_len == 1 && g_dec_out.hdrs[3].value[0] == '/');
    /* second request gets the next odd id */
    ZD_CHECK_OK(zh2c_open_request(c, req, 4, 0, g_out, sizeof(g_out), &n, &sid));
    ZD_CHECK(sid == 3);
    ZD_CHECK(zh2c_send_data(c, 99, NULL, 0, 0, g_out, sizeof(g_out), &off, &n) == -ZD_ENOENT);
}

static void test_response_and_release(void) {
    struct zh2c_conn *c = &g_c;
    struct zh2c_event ev;
    uint8_t blk[64], body[] = "hello";
    uint8_t f[9 + 64];
    uint32_t n = 0, len, bl;
    open_one(c, 1);
    bl = build_resp_block(blk);
    len = mkframe(f, ZHTTP2_T_HEADERS, ZHTTP2_F_END_HEADERS, 1, blk, bl);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(ev.type == ZH2C_EV_HEADERS && ev.stream == 1 && ev.end_stream == 0);
    ZD_CHECK(ev.headers->count == 2);
    ZD_CHECK(ev.headers->hdrs[0].name_len == 7 && zd_memcmp(ev.headers->hdrs[0].name, ":status", 7) == 0);
    ZD_CHECK(ev.headers->hdrs[0].value_len == 3 && zd_memcmp(ev.headers->hdrs[0].value, "200", 3) == 0);
    ZD_CHECK(ev.headers->hdrs[1].value_len == 10 && zd_memcmp(ev.headers->hdrs[1].value, "text/plain", 10) == 0);
    /* DATA with END_STREAM closes the stream (we already sent END_STREAM) */
    len = mkframe(f, ZHTTP2_T_DATA, ZHTTP2_F_END_STREAM, 1, body, 5);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(ev.type == ZH2C_EV_DATA && ev.len == 5 && ev.end_stream == 1);
    ZD_CHECK(zd_memcmp(ev.data, "hello", 5) == 0);
    ZD_CHECK(n == 0);
    ZD_CHECK_ERR(zh2c_send_data(c, 1, NULL, 0, 0, g_out, sizeof(g_out), &bl, &n), ZD_ENOENT);
    /* release: the stream is closed, so only the connection gets credit */
    ZD_CHECK_OK(zh2c_release(c, 1, 5, g_out, sizeof(g_out), &n));
    ZD_CHECK(n == 13 && g_out[3] == ZHTTP2_T_WINDOW_UPDATE && g_out[5] == 0 && be32(g_out + 9) == 5);
    ZD_CHECK_OK(zh2c_release(c, 1, 0, g_out, sizeof(g_out), &n));
    ZD_CHECK(n == 0);
}

static void test_continuation_and_padding(void) {
    struct zh2c_conn *c = &g_c;
    struct zh2c_event ev;
    uint8_t blk[64], f[9 + 64];
    uint32_t n = 0, len, bl;
    uint8_t pad_body[] = {2, 'h', 'i', 0, 0};
    open_one(c, 0);
    /* request is not finished on the server side: stream 1 open */
    bl = build_resp_block(blk);
    len = mkframe(f, ZHTTP2_T_HEADERS, 0, 1, blk, 1);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(ev.type == ZH2C_EV_NONE);
    len = mkframe(f, ZHTTP2_T_CONTINUATION, ZHTTP2_F_END_HEADERS, 1, blk + 1, bl - 1);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(ev.type == ZH2C_EV_HEADERS && ev.headers->count == 2);
    /* PADDED DATA: the padding is stripped */
    len = mkframe(f, ZHTTP2_T_DATA, ZHTTP2_F_PADDED | ZHTTP2_F_END_STREAM, 1, pad_body, 5);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(ev.type == ZH2C_EV_DATA && ev.len == 2 && zd_memcmp(ev.data, "hi", 2) == 0);
    /* padding longer than the payload is a protocol error */
    {
        uint8_t bad[] = {9, 'x'};
        struct zh2c_conn *d = &g_c2;
        open_one(d, 0);
        len = mkframe(f, ZHTTP2_T_HEADERS, ZHTTP2_F_END_HEADERS, 1, blk, bl);
        ZD_CHECK_OK(input(d, f, len, &ev, &n));
        len = mkframe(f, ZHTTP2_T_DATA, ZHTTP2_F_PADDED, 1, bad, 2);
        ZD_CHECK(input(d, f, len, &ev, &n) == -ZD_EINVAL);
        ZD_CHECK(zh2c_state(d) == ZH2C_FAILED);
    }
}

static void test_continuation_interleave(void) {
    struct zh2c_conn *c = &g_c;
    struct zh2c_event ev;
    uint8_t f[9 + 16];
    uint32_t n = 0, len;
    open_one(c, 0);
    len = mkframe(f, ZHTTP2_T_HEADERS, 0, 1, (const uint8_t *)"\x88", 1);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    /* a PING while a header block is open is not allowed */
    len = mkframe(f, ZHTTP2_T_PING, 0, 0, (const uint8_t *)"12345678", 8);
    ZD_CHECK(input(c, f, len, &ev, &n) == -ZD_EINVAL);
    ZD_CHECK(zh2c_state(c) == ZH2C_FAILED);
}

static void test_ping_goaway_rst(void) {
    struct zh2c_conn *c = &g_c;
    struct zh2c_event ev;
    uint8_t f[9 + 8], blk[64];
    uint32_t n = 0, len, bl;
    open_one(c, 0);
    len = mkframe(f, ZHTTP2_T_PING, 0, 0, (const uint8_t *)"abcdefgh", 8);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(n == 17 && g_out[3] == ZHTTP2_T_PING && g_out[4] == ZHTTP2_F_ACK);
    ZD_CHECK(zd_memcmp(g_out + 9, "abcdefgh", 8) == 0);
    /* PING ACK is not answered */
    len = mkframe(f, ZHTTP2_T_PING, ZHTTP2_F_ACK, 0, (const uint8_t *)"abcdefgh", 8);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(n == 0);
    /* RST_STREAM closes stream 1 with the code the server sent */
    {
        uint8_t code[4] = {0, 0, 0, 8};
        len = mkframe(f, ZHTTP2_T_RST_STREAM, 0, 1, code, 4);
        ZD_CHECK_OK(input(c, f, len, &ev, &n));
        ZD_CHECK(ev.type == ZH2C_EV_RST && ev.stream == 1 && ev.code == 8);
    }
    ZD_CHECK_ERR(zh2c_send_data(c, 1, NULL, 0, 0, g_out, sizeof(g_out), &bl, &n), ZD_ENOENT);
    /* DATA on the reset stream: STREAM_CLOSED reset, connection stays up */
    len = mkframe(f, ZHTTP2_T_DATA, 0, 1, (const uint8_t *)"zz", 2);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(ev.type == ZH2C_EV_NONE);
    ZD_CHECK(n == 13 && g_out[3] == ZHTTP2_T_RST_STREAM && be32(g_out + 9) == ZH2C_E_STREAM_CLOSED);
    ZD_CHECK(zh2c_state(c) == ZH2C_READY);
    /* GOAWAY: draining, new requests refused, existing ones still receive */
    {
        uint8_t ga[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        static const struct zh2c_hdr req[1] = {{(const uint8_t *)":path", 5, (const uint8_t *)"/", 1}};
        len = mkframe(f, ZHTTP2_T_GOAWAY, 0, 0, ga, 8);
        ZD_CHECK_OK(input(c, f, len, &ev, &n));
        ZD_CHECK(ev.type == ZH2C_EV_GOAWAY && ev.code == 0);
        ZD_CHECK(zh2c_state(c) == ZH2C_GOAWAY_RECV);
        ZD_CHECK_ERR(zh2c_open_request(c, req, 1, 1, g_out, sizeof(g_out), &n, &bl), ZD_ESTATE);
    }
    (void)blk;
}

static void test_send_flow_control(void) {
    struct zh2c_conn *c = &g_c2;
    static uint8_t body[70000];
    struct zh2c_event ev;
    uint8_t f[9 + 8];
    uint32_t n = 0, consumed = 0, len;
    uint32_t i;
    for (i = 0; i < sizeof(body); ++i)
        body[i] = (uint8_t)i;
    open_one(c, 0);
    /* the connection and stream windows are 65535: the rest waits */
    ZD_CHECK_OK(zh2c_send_data(c, 1, body, sizeof(body), 1, g_out, sizeof(g_out), &consumed, &n));
    ZD_CHECK(consumed == 65535);
    ZD_CHECK(n == 65535 + 4 * 9);
    /* a window credit on the stream and on the connection frees 1000 bytes */
    {
        uint8_t inc[4] = {0, 0, 3, 232}; /* 1000 */
        len = mkframe(f, ZHTTP2_T_WINDOW_UPDATE, 0, 1, inc, 4);
        ZD_CHECK_OK(input(c, f, len, &ev, &n));
        len = mkframe(f, ZHTTP2_T_WINDOW_UPDATE, 0, 0, inc, 4);
        ZD_CHECK_OK(input(c, f, len, &ev, &n));
    }
    ZD_CHECK_OK(zh2c_send_data(c, 1, body + 65535, sizeof(body) - 65535, 1, g_out, sizeof(g_out), &consumed, &n));
    ZD_CHECK(consumed == 1000);
    ZD_CHECK(n == 1000 + 9);
    /* window now zero: nothing is consumed, no error */
    ZD_CHECK_OK(zh2c_send_data(c, 1, body + 66535, 10, 0, g_out, sizeof(g_out), &consumed, &n));
    ZD_CHECK(consumed == 0 && n == 0);
    /* a zero increment is a protocol error */
    {
        uint8_t zero[4] = {0, 0, 0, 0};
        len = mkframe(f, ZHTTP2_T_WINDOW_UPDATE, 0, 0, zero, 4);
        ZD_CHECK(input(c, f, len, &ev, &n) == -ZD_EINVAL);
        ZD_CHECK(zh2c_state(c) == ZH2C_FAILED);
    }
}

static void test_settings_window_change(void) {
    struct zh2c_conn *c = &g_c2;
    struct zh2c_event ev;
    uint8_t f[9 + 6], body[200];
    uint32_t n = 0, consumed = 0, len;
    uint8_t set[6] = {0x00, 0x04, 0, 0, 0, 100};
    zd_memset(body, 7, sizeof(body));
    open_one(c, 0);
    len = mkframe(f, ZHTTP2_T_SETTINGS, 0, 0, set, 6);
    ZD_CHECK_OK(input(c, f, len, &ev, &n));
    ZD_CHECK(n == 9 && g_out[4] == ZHTTP2_F_ACK);
    /* the new initial window (100) applies to the open stream */
    ZD_CHECK_OK(zh2c_send_data(c, 1, body, sizeof(body), 0, g_out, sizeof(g_out), &consumed, &n));
    ZD_CHECK(consumed == 100);
}

static void test_recv_flow_control(void) {
    struct zh2c_conn *c = &g_c2;
    struct zh2c_event ev;
    static uint8_t chunk[16384];
    uint8_t f[9 + 16384];
    uint32_t n = 0, len, i;
    zd_memset(chunk, 1, sizeof(chunk));
    open_one(c, 0);
    /* three full frames fit in the 65535-byte window */
    for (i = 0; i < 3; ++i) {
        len = mkframe(f, ZHTTP2_T_DATA, 0, 1, chunk, 16384);
        ZD_CHECK_OK(input(c, f, len, &ev, &n));
        ZD_CHECK(ev.type == ZH2C_EV_DATA && ev.len == 16384);
    }
    /* the next frame overruns the stream window: FLOW_CONTROL_ERROR */
    len = mkframe(f, ZHTTP2_T_DATA, 0, 1, chunk, 16384);
    ZD_CHECK(input(c, f, len, &ev, &n) == -ZD_EPERM);
    ZD_CHECK(zh2c_state(c) == ZH2C_FAILED);
    ZD_CHECK(n == 17 && be32(g_out + 9 + 4) == ZH2C_E_FLOW);
}

static void test_frame_errors(void) {
    struct zh2c_event ev;
    uint8_t f[9 + 8];
    uint32_t n = 0, len;
    /* DATA on stream 0 */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_DATA, 0, 0, (const uint8_t *)"x", 1);
    ZD_CHECK(input(&g_c2, f, len, &ev, &n) == -ZD_EINVAL);
    /* PUSH_PROMISE with push disabled */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_PUSH_PROMISE, ZHTTP2_F_END_HEADERS, 1, (const uint8_t *)"\0\0\0\2\x88", 5);
    ZD_CHECK(input(&g_c2, f, len, &ev, &n) == -ZD_EINVAL);
    /* a server HEADERS on an even (server-initiated) stream */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_HEADERS, ZHTTP2_F_END_HEADERS, 2, (const uint8_t *)"\x88", 1);
    ZD_CHECK(input(&g_c2, f, len, &ev, &n) == -ZD_EINVAL);
    /* DATA on an idle stream (never opened) */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_DATA, 0, 9, (const uint8_t *)"x", 1);
    ZD_CHECK(input(&g_c2, f, len, &ev, &n) == -ZD_EINVAL);
    /* malformed HPACK: index 0 is never valid */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_HEADERS, ZHTTP2_F_END_HEADERS, 1, (const uint8_t *)"\x80", 1);
    ZD_CHECK(input(&g_c2, f, len, &ev, &n) == -ZD_EINVAL);
    ZD_CHECK(g_out[3] == ZHTTP2_T_GOAWAY && be32(g_out + 9 + 4) == ZH2C_E_COMPRESSION);
    /* RST_STREAM must be exactly 4 bytes */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_RST_STREAM, 0, 1, (const uint8_t *)"abc", 3);
    ZD_CHECK(input(&g_c2, f, len, &ev, &n) == -ZD_EINVAL);
    ZD_CHECK(be32(g_out + 9 + 4) == ZH2C_E_FRAME_SIZE);
    /* header length not matching the buffer */
    open_one(&g_c2, 0);
    len = mkframe(f, ZHTTP2_T_PING, 0, 0, (const uint8_t *)"12345678", 8);
    ZD_CHECK(input(&g_c2, f, len - 1, &ev, &n) == -ZD_EINVAL);
    /* a frame longer than our max frame size: FRAME_SIZE_ERROR */
    open_one(&g_c2, 0);
    {
        uint8_t hdr[9];
        zhttp2_write_frame_header(hdr, 16385, ZHTTP2_T_DATA, 0, 1);
        ZD_CHECK(input(&g_c2, hdr, 9, &ev, &n) == -ZD_EOVERFLOW);
        ZD_CHECK(be32(g_out + 9 + 4) == ZH2C_E_FRAME_SIZE);
    }
}

static void test_stream_table_limit(void) {
    struct zh2c_conn *c = &g_c2;
    static const struct zh2c_hdr req[1] = {{(const uint8_t *)":path", 5, (const uint8_t *)"/", 1}};
    uint32_t i, n = 0, sid = 0;
    ZD_CHECK_OK(zh2c_init(c));
    ZD_CHECK_OK(zh2c_start(c, g_out, sizeof(g_out), &n));
    for (i = 0; i < 8; ++i)
        ZD_CHECK_OK(zh2c_open_request(c, req, 1, 0, g_out, sizeof(g_out), &n, &sid));
    ZD_CHECK(sid == 15);
    /* the local table has 8 streams: the ninth is refused, not queued */
    ZD_CHECK_ERR(zh2c_open_request(c, req, 1, 0, g_out, sizeof(g_out), &n, &sid), ZD_EPERM);
    ZD_CHECK_ERR(zh2c_open_request(c, NULL, 0, 0, g_out, sizeof(g_out), &n, &sid), ZD_EINVAL);
}

void zd_test_zh2conn_suite(void) {
    test_start_bytes();
    test_first_frame_must_be_settings();
    test_server_settings_and_ack();
    test_request_frame();
    test_response_and_release();
    test_continuation_and_padding();
    test_continuation_interleave();
    test_ping_goaway_rst();
    test_send_flow_control();
    test_settings_window_change();
    test_recv_flow_control();
    test_frame_errors();
    test_stream_table_limit();
}
