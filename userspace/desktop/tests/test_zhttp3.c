/* HTTP/3 framing, SETTINGS, control-stream rules and static-only QPACK
 * (zhttp3).  The QPACK byte checks use the examples from RFC 9204 Appendix B.1
 * and hand-worked integer encodings (comments show the arithmetic). */

#include <zeroos/desktop/zhttp3.h>
#include "test_harness.h"

static uint8_t g_out[512];
static uint8_t g_scratch[512];
static struct zhttp3_field g_fields[16];

static struct zhttp3_field F(const char *n, const char *v) {
    struct zhttp3_field f;
    f.name = n;
    f.name_len = zd_str_length(n);
    f.value = v;
    f.value_len = zd_str_length(v);
    return f;
}

static int bytes_eq(const uint8_t *a, size_t n, const uint8_t *b) {
    return zd_memcmp(a, b, n) == 0;
}

static void test_frames(void) {
    static const uint8_t body[3] = {'a', 'b', 'c'};
    static const uint8_t wire[5] = {0x00, 0x03, 'a', 'b', 'c'};
    uint8_t big[300];
    uint64_t type = 99, plen = 99;
    int n;
    zd_memset(big, 7, sizeof(big));
    /* DATA with 3 bytes: type 0x00, length 0x03 */
    ZD_CHECK(zhttp3_frame_put(g_out, sizeof(g_out), ZH3_FRAME_DATA, body, 3) == 5);
    ZD_CHECK(bytes_eq(g_out, 5, wire));
    ZD_CHECK(zhttp3_frame_get(wire, 5, &type, &plen) == 2 && type == 0 && plen == 3);
    /* 300-byte payload: length needs a 2-byte varint: 0x40 | (300 >> 8) = 0x41,
     * then 300 & 0xff = 0x2c; the header is 1 + 2 = 3 bytes */
    n = zhttp3_frame_put(g_out, sizeof(g_out), ZH3_FRAME_DATA, big, sizeof(big));
    ZD_CHECK(n == 1 + 2 + 300 && g_out[0] == 0x00 && g_out[1] == 0x41 && g_out[2] == 0x2c);
    ZD_CHECK(zhttp3_frame_get(g_out, (size_t)n, &type, &plen) == 3 && plen == 300);
    /* the header may be cut anywhere: incomplete, not an error */
    ZD_CHECK_ERR(zhttp3_frame_get(wire, 0, &type, &plen), ZD_EAGAIN);
    ZD_CHECK_ERR(zhttp3_frame_get(g_out, 1, &type, &plen), ZD_EAGAIN);
    ZD_CHECK_ERR(zhttp3_frame_get(g_out, 2, &type, &plen), ZD_EAGAIN);
    ZD_CHECK(zhttp3_frame_get(g_out, 3, &type, &plen) == 3);
    /* output too small */
    ZD_CHECK_ERR(zhttp3_frame_put(g_out, 4, ZH3_FRAME_DATA, body, 3), ZD_ENOSPC);
    ZD_CHECK_ERR(zhttp3_frame_put(NULL, 0, ZH3_FRAME_DATA, body, 3), ZD_ENOSPC);
}

static void test_settings(void) {
    struct zhttp3_settings s;
    static const uint8_t payload[5] = {0x01, 0x00, 0x06, 0x50, 0x00};
    static const uint8_t frame[7] = {0x04, 0x05, 0x01, 0x00, 0x06, 0x50, 0x00};
    /* 4096 = 0x1000 in a 2-byte varint: 0x40 | 0x10, then 0x00 */
    struct zhttp3_setting set[2];
    int n;
    set[0].id = ZH3_SETTING_QPACK_MAX_TABLE_CAPACITY;
    set[0].value = 0;
    set[1].id = ZH3_SETTING_MAX_FIELD_SECTION_SIZE;
    set[1].value = 4096;
    n = zhttp3_settings_put(g_out, sizeof(g_out), set, 2);
    ZD_CHECK(n == 7 && bytes_eq(g_out, 7, frame));
    ZD_CHECK_ERR(zhttp3_settings_put(g_out, sizeof(g_out), &set[0], 0), ZD_EINVAL);
    set[0].id = 0x02; /* reserved (HTTP/2) identifier */
    ZD_CHECK_ERR(zhttp3_settings_put(g_out, sizeof(g_out), set, 1), ZD_EINVAL);

    ZD_CHECK_OK(zhttp3_settings_parse(payload, sizeof(payload), &s));
    ZD_CHECK(s.have_qpack_capacity && s.qpack_max_table_capacity == 0);
    ZD_CHECK(s.have_field_size && s.max_field_section_size == 4096 && !s.have_blocked);
    /* a repeated known identifier is SETTINGS_ERROR */
    ZD_CHECK(zhttp3_settings_parse((const uint8_t *)"\x01\x00\x01\x00", 4, &s) == ZH3_ERR_SETTINGS_ERROR);
    /* reserved HTTP/2 identifiers are SETTINGS_ERROR */
    ZD_CHECK(zhttp3_settings_parse((const uint8_t *)"\x04\x00", 2, &s) == ZH3_ERR_SETTINGS_ERROR);
    ZD_CHECK(zhttp3_settings_parse((const uint8_t *)"\x00\x00", 2, &s) == ZH3_ERR_SETTINGS_ERROR);
    /* unknown identifier 0x21 is ignored; blocked streams is read */
    ZD_CHECK_OK(zhttp3_settings_parse((const uint8_t *)"\x21\x05\x07\x03", 4, &s));
    ZD_CHECK(s.have_blocked && s.qpack_blocked_streams == 3 && !s.have_qpack_capacity);
    /* truncated: a value is missing */
    ZD_CHECK(zhttp3_settings_parse((const uint8_t *)"\x01", 1, &s) == ZH3_ERR_FRAME_ERROR);
    ZD_CHECK(zhttp3_settings_parse(NULL, 0, &s) == 0 && zhttp3_settings_parse(payload, 1, NULL) == -ZD_EINVAL);
}

static void test_control_stream(void) {
    struct zhttp3_ctrl c;
    zhttp3_ctrl_init(&c);
    /* the first frame must be SETTINGS */
    ZD_CHECK(zhttp3_ctrl_frame(&c, ZH3_FRAME_DATA) == ZH3_ERR_MISSING_SETTINGS);
    zhttp3_ctrl_init(&c);
    ZD_CHECK_OK(zhttp3_ctrl_frame(&c, ZH3_FRAME_SETTINGS));
    /* GOAWAY, MAX_PUSH_ID, CANCEL_PUSH and unknown frames are accepted */
    ZD_CHECK_OK(zhttp3_ctrl_frame(&c, ZH3_FRAME_GOAWAY));
    ZD_CHECK_OK(zhttp3_ctrl_frame(&c, ZH3_FRAME_MAX_PUSH_ID));
    ZD_CHECK_OK(zhttp3_ctrl_frame(&c, ZH3_FRAME_CANCEL_PUSH));
    ZD_CHECK_OK(zhttp3_ctrl_frame(&c, 0x21u));
    /* a second SETTINGS, or a request-stream frame, is FRAME_UNEXPECTED */
    ZD_CHECK(zhttp3_ctrl_frame(&c, ZH3_FRAME_SETTINGS) == ZH3_ERR_FRAME_UNEXPECTED);
    ZD_CHECK(zhttp3_ctrl_frame(&c, ZH3_FRAME_HEADERS) == ZH3_ERR_FRAME_UNEXPECTED);
    ZD_CHECK(zhttp3_ctrl_frame(&c, ZH3_FRAME_DATA) == ZH3_ERR_FRAME_UNEXPECTED);
    ZD_CHECK(zhttp3_ctrl_frame(&c, ZH3_FRAME_PUSH_PROMISE) == ZH3_ERR_FRAME_UNEXPECTED);
    /* HTTP/2-only frame types have no HTTP/3 meaning (RFC 9114 7.2.8, A.2.5) */
    ZD_CHECK(zhttp3_frame_reserved_h2(0x02u) && zhttp3_frame_reserved_h2(0x06u));
    ZD_CHECK(zhttp3_frame_reserved_h2(0x08u) && zhttp3_frame_reserved_h2(0x09u));
    ZD_CHECK(!zhttp3_frame_reserved_h2(0x03u) && !zhttp3_frame_reserved_h2(0x0du));
    ZD_CHECK(zhttp3_ctrl_frame(&c, 0x02u) == ZH3_ERR_FRAME_UNEXPECTED);
    ZD_CHECK(zhttp3_ctrl_frame(&c, 0x09u) == ZH3_ERR_FRAME_UNEXPECTED);
    /* the error code values of RFC 9114 section 8.1 */
    ZD_CHECK(ZH3_ERR_INTERNAL == 0x0102u && ZH3_ERR_STREAM_CREATION == 0x0103u);
    ZD_CHECK(ZH3_ERR_EXCESSIVE_LOAD == 0x0107u && ZH3_ERR_ID == 0x0108u);
    ZD_CHECK(ZH3_ERR_REQUEST_REJECTED == 0x010bu && ZH3_ERR_REQUEST_CANCELLED == 0x010cu);
    ZD_CHECK(ZH3_ERR_REQUEST_INCOMPLETE == 0x010du && ZH3_ERR_CONNECT == 0x010fu);
    ZD_CHECK(ZH3_ERR_VERSION_FALLBACK == 0x0110u);
    ZD_CHECK_ERR(zhttp3_ctrl_frame(NULL, ZH3_FRAME_SETTINGS), ZD_EINVAL);
}

static void test_qpack_rfc_example(void) {
    /* RFC 9204 Appendix B.1: ":path: /index.html" as a literal field line with
     * a static name reference (index 1).  Prefix 00 00; 0x51 = 0101 N0 T1
     * index 1; 0x0b = length 11; then the value. */
    static const uint8_t expect[15] = {0x00, 0x00, 0x51, 0x0b, '/', 'i', 'n', 'd', 'e', 'x', '.',
                                       'h', 't', 'm', 'l'};
    struct zhttp3_field f = F(":path", "/index.html");
    size_t count = 0;
    int n;
    n = zhttp3_qpack_encode(g_out, sizeof(g_out), &f, 1);
    ZD_CHECK(n == (int)sizeof(expect) && bytes_eq(g_out, sizeof(expect), expect));
    ZD_CHECK_OK(zhttp3_qpack_decode(expect, sizeof(expect), g_fields, 16, &count, g_scratch, sizeof(g_scratch)));
    ZD_CHECK(count == 1 && g_fields[0].name_len == 5 && zd_memcmp(g_fields[0].name, ":path", 5) == 0);
    ZD_CHECK(g_fields[0].value_len == 11 && zd_memcmp(g_fields[0].value, "/index.html", 11) == 0);
}

static void test_qpack_integers_and_forms(void) {
    struct zhttp3_field f;
    size_t count = 0;
    int n;
    /* :method GET is static index 17: indexed 1 1 000001 = 0xc0 | 17 = 0xd1 */
    f = F(":method", "GET");
    n = zhttp3_qpack_encode(g_out, sizeof(g_out), &f, 1);
    ZD_CHECK(n == 3 && g_out[2] == 0xd1);
    /* :method CONNECT is index 15: 0xc0 | 15 = 0xcf */
    f = F(":method", "CONNECT");
    n = zhttp3_qpack_encode(g_out, sizeof(g_out), &f, 1);
    ZD_CHECK(n == 3 && g_out[2] == 0xcf);
    /* x-frame-options: name index 97 (first match "deny") does not fit the
     * 4-bit prefix: 0x50 | 0x0f = 0x5f, then 97 - 15 = 82 = 0x52; value "x" */
    f = F("x-frame-options", "x");
    n = zhttp3_qpack_encode(g_out, sizeof(g_out), &f, 1);
    {
        static const uint8_t expect[] = {0x00, 0x00, 0x5f, 0x52, 0x01, 'x'};
        ZD_CHECK(n == (int)sizeof(expect) && bytes_eq(g_out, sizeof(expect), expect));
        ZD_CHECK_OK(zhttp3_qpack_decode(expect, sizeof(expect), g_fields, 16, &count, g_scratch, sizeof(g_scratch)));
        ZD_CHECK(count == 1 && g_fields[0].name_len == 15 && g_fields[0].value_len == 1 && g_fields[0].value[0] == 'x');
    }
    /* literal name "x-custom" (8 bytes): 0x20 | 7 = 0x27, then 8 - 7 = 1;
     * value "v" with the usual 1-byte length */
    f = F("x-custom", "v");
    n = zhttp3_qpack_encode(g_out, sizeof(g_out), &f, 1);
    {
        static const uint8_t expect[] = {0x00, 0x00, 0x27, 0x01, 'x', '-', 'c', 'u', 's', 't', 'o', 'm', 0x01, 'v'};
        ZD_CHECK(n == (int)sizeof(expect) && bytes_eq(g_out, sizeof(expect), expect));
        ZD_CHECK_OK(zhttp3_qpack_decode(expect, sizeof(expect), g_fields, 16, &count, g_scratch, sizeof(g_scratch)));
        ZD_CHECK(count == 1 && g_fields[0].name_len == 8 && zd_memcmp(g_fields[0].name, "x-custom", 8) == 0);
    }
    /* uppercase names are refused when encoding (RFC 9114 section 4.2) */
    f = F("X-Upper", "v");
    ZD_CHECK_ERR(zhttp3_qpack_encode(g_out, sizeof(g_out), &f, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp3_qpack_encode(g_out, 1, &f, 1), ZD_ENOSPC);
}

static void test_qpack_round_trip(void) {
    /* the request header block a DNS-over-HTTPS POST uses (RFC 8484 section 4.1) */
    struct zhttp3_field in[8];
    size_t count = 0, i;
    int n;
    in[0] = F(":method", "POST");
    in[1] = F(":scheme", "https");
    in[2] = F(":authority", "dns.example");
    in[3] = F(":path", "/dns-query");
    in[4] = F("accept", "application/dns-message");
    in[5] = F("content-type", "application/dns-message");
    in[6] = F("content-length", "33");
    in[7] = F("x-trace", "a=1; b=2");
    n = zhttp3_qpack_encode(g_out, sizeof(g_out), in, 8);
    ZD_CHECK(n > 0);
    ZD_CHECK_OK(zhttp3_qpack_decode(g_out, (size_t)n, g_fields, 16, &count, g_scratch, sizeof(g_scratch)));
    ZD_CHECK(count == 8);
    for (i = 0; i < count && i < 8; ++i) {
        ZD_CHECK(g_fields[i].name_len == in[i].name_len && zd_memcmp(g_fields[i].name, in[i].name, in[i].name_len) == 0);
        ZD_CHECK(g_fields[i].value_len == in[i].value_len && zd_memcmp(g_fields[i].value, in[i].value, in[i].value_len) == 0);
    }
    /* decoding into too few fields or too little scratch is refused */
    ZD_CHECK_ERR(zhttp3_qpack_decode(g_out, (size_t)n, g_fields, 4, &count, g_scratch, sizeof(g_scratch)), ZD_ENOSPC);
    ZD_CHECK_ERR(zhttp3_qpack_decode(g_out, (size_t)n, g_fields, 16, &count, g_scratch, 10), ZD_ENOSPC);
}

static void test_qpack_rejects(void) {
    size_t count = 0;
    /* Required Insert Count 1 needs the dynamic table */
    static const uint8_t ric[] = {0x01, 0x00, 0xd1};
    /* 0x80: indexed with T=0 (dynamic) */
    static const uint8_t dyn[] = {0x00, 0x00, 0x80};
    /* 0x10: post-base indexed */
    static const uint8_t postb[] = {0x00, 0x00, 0x10};
    /* index 63 + 42 = 105, beyond the 99-entry static table */
    static const uint8_t bigidx[] = {0x00, 0x00, 0xff, 0x2a};
    /* value length 11 but only 5 bytes follow */
    static const uint8_t trunc[] = {0x00, 0x00, 0x51, 0x0b, '/', 'i', 'n', 'd', 'e'};
    /* Huffman value with bad padding: '0' (00000) then 000 padding, not EOS ones */
    static const uint8_t badpad[] = {0x00, 0x00, 0x51, 0x81, 0x00};
    /* uppercase literal name */
    static const uint8_t upper[] = {0x00, 0x00, 0x23, 'A', 'b', 'c', 0x00};
    ZD_CHECK(zhttp3_qpack_decode(ric, sizeof(ric), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(dyn, sizeof(dyn), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(postb, sizeof(postb), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(bigidx, sizeof(bigidx), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(trunc, sizeof(trunc), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(badpad, sizeof(badpad), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(upper, sizeof(upper), g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == ZH3_ERR_QPACK_DECOMPRESSION_FAILED);
    ZD_CHECK(zhttp3_qpack_decode(NULL, 0, g_fields, 16, &count, g_scratch, sizeof(g_scratch)) == -ZD_EINVAL);
}

/* RFC 7541 C.4.1: "www.example.com" Huffman-coded (12 bytes) */
static void test_qpack_huffman(void) {
    static const uint8_t www[12] = {0xf1, 0xe3, 0xc2, 0xe5, 0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};
    /* literal with name reference :authority (index 0), Huffman value of 12 bytes */
    static const uint8_t block[] = {0x00, 0x00, 0x50, 0x8c, 0xf1, 0xe3, 0xc2, 0xe5, 0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};
    /* literal name "a" Huffman-coded (0x1f: 00011 + 111 padding), plain value "v" */
    static const uint8_t hname[] = {0x00, 0x00, 0x29, 0x1f, 0x01, 'v'};
    size_t count = 0;
    ZD_CHECK_OK(zhttp3_qpack_decode(block, sizeof(block), g_fields, 16, &count, g_scratch, sizeof(g_scratch)));
    ZD_CHECK(count == 1 && g_fields[0].name_len == 10 && zd_memcmp(g_fields[0].name, ":authority", 10) == 0);
    ZD_CHECK(g_fields[0].value_len == 15 && zd_memcmp(g_fields[0].value, "www.example.com", 15) == 0);
    ZD_CHECK(zd_memcmp(www, block + 4, 12) == 0);
    ZD_CHECK_OK(zhttp3_qpack_decode(hname, sizeof(hname), g_fields, 16, &count, g_scratch, sizeof(g_scratch)));
    ZD_CHECK(count == 1 && g_fields[0].name_len == 1 && g_fields[0].name[0] == 'a');
    ZD_CHECK(g_fields[0].value_len == 1 && g_fields[0].value[0] == 'v');
    /* decoded output larger than the scratch buffer is ENOSPC, not a fault */
    ZD_CHECK_ERR(zhttp3_qpack_decode(block, sizeof(block), g_fields, 16, &count, g_scratch, 8), ZD_ENOSPC);
}

void zd_test_zhttp3_suite(void) {
    ZD_RUN(test_frames);
    ZD_RUN(test_settings);
    ZD_RUN(test_control_stream);
    ZD_RUN(test_qpack_rfc_example);
    ZD_RUN(test_qpack_integers_and_forms);
    ZD_RUN(test_qpack_round_trip);
    ZD_RUN(test_qpack_rejects);
    ZD_RUN(test_qpack_huffman);
}
