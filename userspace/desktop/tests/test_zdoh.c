/* DNS wire-format tests for DoH (zdoh).  Golden bytes follow RFC 1035:
 * query for example.com A (ID 0, RD=1), and a response with one A answer
 * 93.184.216.34 whose owner name is the compression pointer C00C (offset 12). */

#include <zeroos/desktop/zdoh.h>
#include <zeroos/desktop/zhttp3.h>
#include <zeroos/desktop/zhpack.h>
#include "test_harness.h"

/* 12-byte header, QNAME 7example3com0, QTYPE A, QCLASS IN = 29 bytes */
static const uint8_t QUERY_A[29] = {
    0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0x03, 'c', 'o', 'm', 0x00,
    0x00, 0x01, 0x00, 0x01};

/* QR|RD|RA, 1 question, 1 answer; answer owner C00C, type A, class IN,
 * TTL 3600 (0x0e10), RDLENGTH 4, RDATA 5d b8 d8 22.  45 bytes. */
static const uint8_t RESP_A[45] = {
    0x00, 0x00, 0x81, 0x80, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0x03, 'c', 'o', 'm', 0x00,
    0x00, 0x01, 0x00, 0x01,
    0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x0e, 0x10, 0x00, 0x04,
    0x5d, 0xb8, 0xd8, 0x22};

static void test_query_golden(void) {
    uint8_t q[64];
    int n = zdoh_build_query("example.com", ZDOH_TYPE_A, q, sizeof(q));
    ZD_CHECK(n == 29);
    ZD_CHECK(zd_memcmp(q, QUERY_A, 29) == 0);
    /* root name is a single zero label */
    n = zdoh_build_query("", ZDOH_TYPE_A, q, sizeof(q));
    ZD_CHECK(n == 17 && q[12] == 0);
}

static void test_query_rejects(void) {
    uint8_t q[300];
    char long_label[70];
    char long_name[300];
    uint32_t i;
    for (i = 0; i < 69; ++i) long_label[i] = 'a';
    long_label[69] = 0;
    ZD_CHECK_ERR(zdoh_build_query(long_label, ZDOH_TYPE_A, q, sizeof(q)), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_build_query("a..b", ZDOH_TYPE_A, q, sizeof(q)), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_build_query("example.com.", ZDOH_TYPE_A, q, sizeof(q)), ZD_EINVAL);
    /* 4 labels of 63 bytes = 256 bytes on the wire: over 255 */
    for (i = 0; i < 299; ++i) long_name[i] = (i % 64 == 63) ? '.' : 'b';
    long_name[299] = 0;
    ZD_CHECK_ERR(zdoh_build_query(long_name, ZDOH_TYPE_A, q, sizeof(q)), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_build_query("example.com", ZDOH_TYPE_A, q, 20), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zdoh_build_query(NULL, ZDOH_TYPE_A, q, sizeof(q)), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_build_query("example.com", ZDOH_TYPE_A, NULL, 64), ZD_EINVAL);
}

static void test_response_golden(void) {
    struct zdoh_response r;
    ZD_CHECK_OK(zdoh_parse_response(RESP_A, sizeof(RESP_A), &r));
    ZD_CHECK(r.rcode == 0 && r.ancount == 1 && r.stored == 1);
    ZD_CHECK(r.rr[0].type == ZDOH_TYPE_A && r.rr[0].ttl == 3600);
    ZD_CHECK(r.rr[0].data_len == 4 && r.rr[0].data[0] == 93 && r.rr[0].data[3] == 34);
}

/* Every strict prefix is a truncated message and must be rejected. */
static void test_truncation(void) {
    struct zdoh_response r;
    uint32_t i;
    for (i = 0; i < sizeof(RESP_A); ++i)
        ZD_CHECK_ERR(zdoh_parse_response(RESP_A, i, &r), ZD_EINVAL);
}

static void test_response_negatives(void) {
    struct zdoh_response r;
    uint8_t m[sizeof(RESP_A)];
    /* not a response (QR clear) */
    zd_memcpy(m, RESP_A, sizeof(RESP_A));
    m[2] &= 0x7f;
    ZD_CHECK_ERR(zdoh_parse_response(m, sizeof(RESP_A), &r), ZD_EINVAL);
    /* rdlength claims more than the message holds */
    zd_memcpy(m, RESP_A, sizeof(RESP_A));
    m[39] = 0xff; /* RDLENGTH lives at offsets 39-40 */
    m[40] = 0xff;
    ZD_CHECK_ERR(zdoh_parse_response(m, sizeof(RESP_A), &r), ZD_EINVAL);
    /* ancount far larger than the records present */
    zd_memcpy(m, RESP_A, sizeof(RESP_A));
    m[6] = 0xff;
    m[7] = 0xff;
    ZD_CHECK_ERR(zdoh_parse_response(m, sizeof(RESP_A), &r), ZD_EINVAL);
    /* self-pointer in the question name: C00C at offset 12 points to itself */
    zd_memcpy(m, RESP_A, sizeof(RESP_A));
    m[12] = 0xc0;
    m[13] = 0x0c;
    ZD_CHECK_ERR(zdoh_parse_response(m, sizeof(RESP_A), &r), ZD_EINVAL);
    /* reserved label type 0x40 */
    zd_memcpy(m, RESP_A, sizeof(RESP_A));
    m[12] = 0x40;
    ZD_CHECK_ERR(zdoh_parse_response(m, sizeof(RESP_A), &r), ZD_EINVAL);
    /* NULL / short arguments */
    ZD_CHECK_ERR(zdoh_parse_response(NULL, 45, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_parse_response(RESP_A, 45, NULL), ZD_EINVAL);
}

/* NXDOMAIN with no answers is a successful parse with rcode 3. */
static void test_nxdomain_and_aaaa(void) {
    struct zdoh_response r;
    static uint8_t nx[29];
    static uint8_t aaaa[57];
    uint32_t i;
    zd_memcpy(nx, QUERY_A, 29);
    nx[2] = 0x81;
    nx[3] = 0x83;
    ZD_CHECK_OK(zdoh_parse_response(nx, 29, &r));
    ZD_CHECK(r.rcode == 3 && r.ancount == 0 && r.stored == 0);

    /* AAAA answer: same as RESP_A but type 28 and 16 bytes of address */
    zd_memcpy(aaaa, RESP_A, 45);
    aaaa[2] = 0x81;
    aaaa[3] = 0x80;
    /* rebuild: header(12) question(17) answer(12+16=28) */
    {
        uint8_t body[57];
        zd_memcpy(body, RESP_A, 29);
        body[29] = 0xc0;
        body[30] = 0x0c;
        body[31] = 0x00;
        body[32] = 0x1c; /* AAAA */
        body[33] = 0x00;
        body[34] = 0x01;
        body[35] = 0x00;
        body[36] = 0x00;
        body[37] = 0x0e;
        body[38] = 0x10;
        body[39] = 0x00;
        body[40] = 0x10;
        for (i = 0; i < 16; ++i)
            body[41 + i] = (uint8_t)(0x20 + i);
        zd_memcpy(aaaa, body, 57);
        aaaa[2] = 0x81;
        aaaa[3] = 0x80;
    }
    ZD_CHECK_OK(zdoh_parse_response(aaaa, 57, &r));
    ZD_CHECK(r.stored == 1 && r.rr[0].type == ZDOH_TYPE_AAAA && r.rr[0].data_len == 16);
    ZD_CHECK(r.rr[0].data[0] == 0x20 && r.rr[0].data[15] == 0x2f);
}


/* HTTP/3 DoH transport: request and response streams built and parsed with
 * zhttp3 (RFC 8484 over RFC 9114). */
static uint8_t g_h3[1024];
static uint8_t g_h3_scratch[512];
static struct zhttp3_field g_h3_fields[8];

static void test_h3_request(void) {
    static const uint8_t q[5] = {1, 2, 3, 4, 5};
    uint64_t type = 0, plen = 0;
    size_t count = 0, off;
    int n, h, h2;
    n = zdoh_h3_post_request(g_h3, sizeof(g_h3), "dns.example", q, sizeof(q));
    ZD_CHECK(n > 0);
    h = zhttp3_frame_get(g_h3, (size_t)n, &type, &plen);
    ZD_CHECK(h > 0 && type == ZH3_FRAME_HEADERS);
    ZD_CHECK(zhttp3_qpack_decode(g_h3 + h, (size_t)plen, g_h3_fields, 8, &count, g_h3_scratch, sizeof(g_h3_scratch)) == 0);
    ZD_CHECK(count == 7);
    ZD_CHECK(count == 7 && g_h3_fields[0].value_len == 4 && zd_memcmp(g_h3_fields[0].value, "POST", 4) == 0);
    ZD_CHECK(count == 7 && g_h3_fields[2].value_len == 11 && zd_memcmp(g_h3_fields[2].value, "dns.example", 11) == 0);
    ZD_CHECK(count == 7 && g_h3_fields[3].value_len == 10 && zd_memcmp(g_h3_fields[3].value, "/dns-query", 10) == 0);
    ZD_CHECK(count == 7 && g_h3_fields[6].value_len == 1 && g_h3_fields[6].value[0] == '5');
    /* the DATA frame follows and carries the query exactly */
    off = (size_t)h + (size_t)plen;
    h2 = zhttp3_frame_get(g_h3 + off, (size_t)n - off, &type, &plen);
    ZD_CHECK(h2 > 0 && type == ZH3_FRAME_DATA && plen == sizeof(q));
    ZD_CHECK(off + (size_t)h2 + (size_t)plen == (size_t)n);
    ZD_CHECK(zd_memcmp(g_h3 + off + (size_t)h2, q, sizeof(q)) == 0);
    /* refusals */
    ZD_CHECK_ERR(zdoh_h3_post_request(g_h3, sizeof(g_h3), "", q, sizeof(q)), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_h3_post_request(g_h3, sizeof(g_h3), NULL, q, sizeof(q)), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_h3_post_request(g_h3, sizeof(g_h3), "dns.example", q, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zdoh_h3_post_request(g_h3, 10, "dns.example", q, sizeof(q)), ZD_ENOSPC);
}

static void test_h3_response(void) {
    /* HEADERS with :status 200 (static index 25, block 00 00 d9), an unknown
     * frame to skip, then DATA "he" and "llo" */
    static const uint8_t block[3] = {0x00, 0x00, 0xd9};
    static const uint8_t junk[2] = {9, 9};
    uint8_t body[16];
    size_t n = 0, m, bl = 0;
    uint16_t st = 0;
    int r;
    r = zhttp3_frame_put(g_h3, sizeof(g_h3), ZH3_FRAME_HEADERS, block, sizeof(block));
    ZD_CHECK(r > 0);
    n += (size_t)r;
    r = zhttp3_frame_put(g_h3 + n, sizeof(g_h3) - n, 0x21u, junk, sizeof(junk));
    ZD_CHECK(r > 0);
    n += (size_t)r;
    r = zhttp3_frame_put(g_h3 + n, sizeof(g_h3) - n, ZH3_FRAME_DATA, (const uint8_t *)"he", 2);
    ZD_CHECK(r > 0);
    n += (size_t)r;
    r = zhttp3_frame_put(g_h3 + n, sizeof(g_h3) - n, ZH3_FRAME_DATA, (const uint8_t *)"llo", 3);
    ZD_CHECK(r > 0);
    n += (size_t)r;
    ZD_CHECK_OK(zdoh_h3_response(g_h3, n, &st, body, sizeof(body), &bl));
    ZD_CHECK(st == 200 && bl == 5 && zd_memcmp(body, "hello", 5) == 0);
    /* a cut stream is a frame error */
    ZD_CHECK(zdoh_h3_response(g_h3, n - 1, &st, body, sizeof(body), &bl) == ZH3_ERR_FRAME_ERROR);
    /* body buffer too small */
    ZD_CHECK_ERR(zdoh_h3_response(g_h3, n, &st, body, 4, &bl), ZD_ENOSPC);
    /* DATA before HEADERS */
    m = 0;
    r = zhttp3_frame_put(g_h3 + m, sizeof(g_h3), ZH3_FRAME_DATA, (const uint8_t *)"x", 1);
    ZD_CHECK(zdoh_h3_response(g_h3, (size_t)r, &st, body, sizeof(body), &bl) == ZH3_ERR_FRAME_UNEXPECTED);
    /* no :status (the block is :method GET), and an empty stream */
    {
        static const uint8_t nostatus[3] = {0x00, 0x00, 0xd1};
        r = zhttp3_frame_put(g_h3, sizeof(g_h3), ZH3_FRAME_HEADERS, nostatus, sizeof(nostatus));
        ZD_CHECK(zdoh_h3_response(g_h3, (size_t)r, &st, body, sizeof(body), &bl) == ZH3_ERR_MESSAGE_ERROR);
        ZD_CHECK(zdoh_h3_response(g_h3, 0, &st, body, sizeof(body), &bl) == ZH3_ERR_MESSAGE_ERROR);
    }
    /* a non-numeric status */
    {
        static const uint8_t bad[] = {0x00, 0x00, 0x5f, 0x0a, 0x03, '2', 'x', '0'};
        r = zhttp3_frame_put(g_h3, sizeof(g_h3), ZH3_FRAME_HEADERS, bad, sizeof(bad));
        ZD_CHECK(zdoh_h3_response(g_h3, (size_t)r, &st, body, sizeof(body), &bl) == ZH3_ERR_MESSAGE_ERROR);
    }
    /* a Huffman-coded :status ("200", RFC 7541 Huffman code) is accepted:
     * 00 00 (prefix), 5f 0a (:status, index 25), 8x (H=1, length), value */
    {
        uint8_t blk[16];
        int hl = zhpack_huff_encode(blk + 5, sizeof(blk) - 5, (const uint8_t *)"200", 3);
        ZD_CHECK(hl > 0 && hl < 0x7f);
        blk[0] = 0x00;
        blk[1] = 0x00;
        blk[2] = 0x5f;
        blk[3] = 0x0a;
        blk[4] = (uint8_t)(0x80u | (unsigned)hl);
        r = zhttp3_frame_put(g_h3, sizeof(g_h3), ZH3_FRAME_HEADERS, blk, 5 + (size_t)hl);
        ZD_CHECK(r > 0);
        ZD_CHECK(zdoh_h3_response(g_h3, (size_t)r, &st, body, sizeof(body), &bl) == 0);
        ZD_CHECK(st == 200 && bl == 0);
    }
    ZD_CHECK_ERR(zdoh_h3_response(NULL, 0, &st, body, sizeof(body), &bl), ZD_EINVAL);
}

void zd_test_zdoh_suite(void) {
    zd_test_current = "zdoh";
    ZD_RUN(test_query_golden);
    ZD_RUN(test_query_rejects);
    ZD_RUN(test_response_golden);
    ZD_RUN(test_truncation);
    ZD_RUN(test_response_negatives);
    ZD_RUN(test_nxdomain_and_aaaa);
    ZD_RUN(test_h3_request);
    ZD_RUN(test_h3_response);
}
