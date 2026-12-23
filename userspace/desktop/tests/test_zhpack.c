/* HPACK tests (zhpack).  Reference vectors:
 *  - "basic": three header blocks encoded with Huffman and incremental
 *    indexing.  The first two blocks are RFC 7541 C.4.1/C.4.2 byte-for-byte;
 *    block 3 is C.4.3's request shape.  Expected headers come from the python
 *    'hpack' reference implementation.
 *  - "evict": three blocks with a 128-byte table (size update, eviction).
 * Plus RFC 7541 integer examples (C.1), Huffman round-trips of all 256
 * byte values, and fail-closed negatives (bad index, bad padding, EOS in a
 * string, size update after a field, oversize table size, truncated and
 * overlong lengths, output and header-count overflow). */

#include <zeroos/desktop/zhpack.h>
#include "test_harness.h"

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint32_t unhex(const char *hex, uint8_t *out, uint32_t cap) {
    uint32_t n = 0;
    while (hex[0] && hex[1] && n < cap) {
        int hi = hexval(hex[0]), lo = hexval(hex[1]);
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

static uint32_t cstrlen(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

/* Checks header i of out against expected name/value strings. */
static int hdr_is(const struct zhpack_out *out, uint32_t i, const char *n, const char *v) {
    uint32_t nl = cstrlen(n), vl = cstrlen(v);
    if (i >= out->count) return 0;
    if (out->hdrs[i].name_len != nl || out->hdrs[i].value_len != vl) return 0;
    return zd_memcmp(out->hdrs[i].name, n, nl) == 0 && zd_memcmp(out->hdrs[i].value, v, vl) == 0;
}

struct blk { const char *hex; uint32_t count; const char *expect[10][2]; };

static const struct blk BASIC[] = {
    {"828684418cf1e3c2e5f23a6ba0ab90f4ff", 4,
     {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "www.example.com"}}},
    {"828684be5886a8eb10649cbf", 5,
     {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "www.example.com"}, {"cache-control", "no-cache"}}},
    {"828785bf408825a849e95ba97d7f8925a849e95bb8e8b4bf", 5,
     {{":method", "GET"}, {":scheme", "https"}, {":path", "/index.html"}, {":authority", "www.example.com"}, {"custom-key", "custom-value"}}},
};

static const struct blk EVICT[] = {
    {"3f614003782d610f616c7068612d76616c75652d6f6e654003782d620e626574612d76616c75652d74776f", 2,
     {{"x-a", "alpha-value-one"}, {"x-b", "beta-value-two"}}},
    {"bf4003782d631667616d6d612d76616c75652d74687265652d6c6f6e67", 2,
     {{"x-a", "alpha-value-one"}, {"x-c", "gamma-value-three-long"}}},
    {"bf4003782d610f616c7068612d76616c75652d6f6e65", 2,
     {{"x-b", "beta-value-two"}, {"x-a", "alpha-value-one"}}},
};

static void run_sequence(const struct blk *seq, uint32_t n, uint32_t limit) {
    struct zhpack_dec d;
    static struct zhpack_out out;
    uint32_t i, j;
    zhpack_dec_init(&d, limit);
    for (i = 0; i < n; ++i) {
        uint8_t raw[512];
        uint32_t rl = unhex(seq[i].hex, raw, sizeof(raw));
        ZD_CHECK_OK(zhpack_decode(&d, raw, rl, &out));
        ZD_CHECK(out.count == seq[i].count);
        for (j = 0; j < seq[i].count && j < 10; ++j)
            ZD_CHECK(hdr_is(&out, j, seq[i].expect[j][0], seq[i].expect[j][1]));
    }
}

static void test_rfc_c4_sequence(void) {
    run_sequence(BASIC, sizeof(BASIC) / sizeof(BASIC[0]), 4096);
}

static void test_eviction_sequence(void) {
    run_sequence(EVICT, sizeof(EVICT) / sizeof(EVICT[0]), 4096);
}

/* RFC 7541 C.1.1 (10 in 5 bits) and C.1.2 (1337 in 5 bits): exercised through
 * a dynamic table size update block, 0x3f 0x9a 0x0a = 31 + 26 + 10*128 = 1337. */
static void test_integers(void) {
    struct zhpack_dec d;
    static struct zhpack_out out;
    static const uint8_t c12[] = {0x3f, 0x9a, 0x0a, 0x82};
    static const uint8_t c11[] = {0x2a, 0x82}; /* 10 with 5-bit prefix is 0x0a; 0x2a = 001 01010 => size 10 */
    zhpack_dec_init(&d, 4096);
    ZD_CHECK_OK(zhpack_decode(&d, c12, sizeof(c12), &out));
    ZD_CHECK(out.count == 1 && hdr_is(&out, 0, ":method", "GET"));
    ZD_CHECK_OK(zhpack_decode(&d, c11, sizeof(c11), &out));
    ZD_CHECK(out.count == 1);
    /* 2^32 overflow in the continuation is rejected */
    {
        static const uint8_t ovf[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};
        static const uint8_t inc_size[] = {0x3f, 0xe9, 0x26}; /* size 5000 > 4096 */
        ZD_CHECK_ERR(zhpack_decode(&d, ovf, sizeof(ovf), &out), ZD_EINVAL);
        ZD_CHECK_ERR(zhpack_decode(&d, inc_size, sizeof(inc_size), &out), ZD_EINVAL);
    }
}

static void test_huffman_roundtrip(void) {
    uint32_t b;
    for (b = 0; b < 256; ++b) {
        uint8_t in[1], enc[16], dec[16];
        uint32_t dl = 0;
        int n;
        in[0] = (uint8_t)b;
        n = zhpack_huff_encode(enc, sizeof(enc), in, 1);
        ZD_CHECK(n >= 1 && n <= 4);
        ZD_CHECK_OK(zhpack_huff_decode(dec, sizeof(dec), enc, (uint32_t)n, &dl));
        ZD_CHECK(dl == 1 && dec[0] == (uint8_t)b);
    }
    {
        /* RFC 7541 C.4.1 and C.6.1 literal values */
        static const uint8_t www[] = {0xf1, 0xe3, 0xc2, 0xe5, 0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};
        uint8_t dec[64];
        uint32_t dl = 0;
        ZD_CHECK_OK(zhpack_huff_decode(dec, sizeof(dec), www, sizeof(www), &dl));
        ZD_CHECK(dl == 15 && zd_memcmp(dec, "www.example.com", 15) == 0);
        ZD_CHECK_ERR(zhpack_huff_decode(dec, 4, www, sizeof(www), &dl), ZD_EOVERFLOW);
    }
}

static void test_huffman_bad_padding(void) {
    uint8_t dec[8];
    uint32_t dl = 0;
    /* 'a' is 00011 (5 bits); correct EOS padding is 111, zero padding is bad */
    static const uint8_t good[] = {0x1f};
    static const uint8_t zero_pad[] = {0x18};
    static const uint8_t eight_ones[] = {0xff};        /* 8 bits of 1s: > 7 pad bits */
    static const uint8_t eos[] = {0xff, 0xff, 0xff, 0xff}; /* EOS symbol in a string */
    ZD_CHECK_OK(zhpack_huff_decode(dec, sizeof(dec), good, 1, &dl));
    ZD_CHECK(dl == 1 && dec[0] == 'a');
    ZD_CHECK_ERR(zhpack_huff_decode(dec, sizeof(dec), zero_pad, 1, &dl), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_huff_decode(dec, sizeof(dec), eight_ones, 1, &dl), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_huff_decode(dec, sizeof(dec), eos, 4, &dl), ZD_EINVAL);
}

/* Malformed blocks: every case must fail closed with the documented error. */
static void test_block_negatives(void) {
    struct zhpack_dec d;
    static struct zhpack_out out;
    static const uint8_t idx0[] = {0x80};
    static const uint8_t idx_past[] = {0xbe}; /* 62: first dynamic slot, empty table */
    static const uint8_t idx_huge[] = {0xff, 0xff, 0xff, 0xff, 0x0f};
    static const uint8_t trunc_int[] = {0x7f, 0x80};
    static const uint8_t strlen_over[] = {0x40, 0x05, 0x61};
    static const uint8_t late_size[] = {0x82, 0x20};
    static const uint8_t bad_huff[] = {0x40, 0x81, 0x18, 0x00};
    zhpack_dec_init(&d, 4096);
    ZD_CHECK_ERR(zhpack_decode(&d, idx0, sizeof(idx0), &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(&d, idx_past, sizeof(idx_past), &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(&d, idx_huge, sizeof(idx_huge), &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(&d, trunc_int, sizeof(trunc_int), &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(&d, strlen_over, sizeof(strlen_over), &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(&d, late_size, sizeof(late_size), &out), ZD_ESTATE);
    ZD_CHECK_ERR(zhpack_decode(&d, bad_huff, sizeof(bad_huff), &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(&d, NULL, 3, &out), ZD_EINVAL);
    ZD_CHECK_ERR(zhpack_decode(NULL, idx0, 1, &out), ZD_EINVAL);
    /* empty block is a valid (empty) header list */
    ZD_CHECK_OK(zhpack_decode(&d, idx0, 0, &out));
    ZD_CHECK(out.count == 0);
}

static void test_limits(void) {
    struct zhpack_dec d;
    static struct zhpack_out out;
    static uint8_t many[65];
    static uint8_t big[3 * (6 + 3000) + 16];
    uint32_t i;
    zhpack_dec_init(&d, 4096);
    /* 65 indexed fields exceed the 64-entry header list */
    for (i = 0; i < 65; ++i) many[i] = 0x82;
    ZD_CHECK_ERR(zhpack_decode(&d, many, 65, &out), ZD_EOVERFLOW);
    /* three literals of 3000 bytes overflow the 8 KB output buffer */
    {
        uint32_t p = 0, k;
        for (k = 0; k < 3; ++k) {
            big[p++] = 0x00;
            big[p++] = 0x01;
            big[p++] = 'n';
            big[p++] = 0x7f; /* raw (no Huffman), 7-bit prefix; 3000 = 127 + 2873 */
            big[p++] = (uint8_t)((3000 - 127) & 127) | 0x80;
            big[p++] = (uint8_t)((3000 - 127) >> 7);
            zd_memset(big + p, 'v', 3000);
            p += 3000;
        }
        ZD_CHECK_ERR(zhpack_decode(&d, big, p, &out), ZD_EOVERFLOW);
    }
}

/* Lookup into the dynamic table after an incremental-indexing insert. */
static void test_dynamic_insert(void) {
    struct zhpack_dec d;
    static struct zhpack_out out;
    /* 0x40: literal, incremental indexing, new name "x-k" value "v" */
    static const uint8_t ins[] = {0x40, 0x03, 'x', '-', 'k', 0x01, 'v'};
    static const uint8_t ref[] = {0xbe}; /* index 62 = newest dynamic entry */
    zhpack_dec_init(&d, 4096);
    ZD_CHECK_OK(zhpack_decode(&d, ins, sizeof(ins), &out));
    ZD_CHECK(out.count == 1 && hdr_is(&out, 0, "x-k", "v"));
    ZD_CHECK_OK(zhpack_decode(&d, ref, sizeof(ref), &out));
    ZD_CHECK(out.count == 1 && hdr_is(&out, 0, ":method", "GET") == 0);
    ZD_CHECK(out.count == 1 && out.hdrs[0].name_len == 3 && zd_memcmp(out.hdrs[0].name, "x-k", 3) == 0);
    /* a table size of 0 evicts everything */
    ZD_CHECK_OK(zhpack_dec_set_limit(&d, 0));
    {
        static const uint8_t zero[] = {0x20};
        ZD_CHECK_OK(zhpack_decode(&d, zero, sizeof(zero), &out));
        ZD_CHECK_ERR(zhpack_decode(&d, ref, sizeof(ref), &out), ZD_EINVAL);
    }
}

static void test_encode_roundtrip(void) {
    struct zhpack_dec d;
    static struct zhpack_out out;
    uint8_t enc[256];
    int n;
    zhpack_dec_init(&d, 4096);
    n = zhpack_encode_literal(enc, sizeof(enc), (const uint8_t *)"custom-key", 10,
                              (const uint8_t *)"custom-value", 12);
    ZD_CHECK(n > 0);
    ZD_CHECK_OK(zhpack_decode(&d, enc, (uint32_t)n, &out));
    ZD_CHECK(out.count == 1 && hdr_is(&out, 0, "custom-key", "custom-value"));
    /* small output capacity fails cleanly */
    ZD_CHECK_ERR(zhpack_encode_literal(enc, 3, (const uint8_t *)"custom-key", 10,
                                       (const uint8_t *)"custom-value", 12), ZD_EOVERFLOW);
    /* HTTP/2 forbids empty names */
    ZD_CHECK_ERR(zhpack_encode_literal(enc, sizeof(enc), (const uint8_t *)"", 0,
                                       (const uint8_t *)"v", 1), ZD_EINVAL);
    /* RFC 7541 C.6-style check: huffman-coded bytes match the reference */
    {
        uint8_t h[32];
        int hn = zhpack_huff_encode(h, sizeof(h), (const uint8_t *)"custom-key", 10);
        ZD_CHECK(hn == 8);
        ZD_CHECK(zd_memcmp(h, "\x25\xa8\x49\xe9\x5b\xa9\x7d\x7f", 8) == 0);
    }
}

void zd_test_zhpack_suite(void) {
    zd_test_current = "zhpack";
    ZD_RUN(test_rfc_c4_sequence);
    ZD_RUN(test_eviction_sequence);
    ZD_RUN(test_integers);
    ZD_RUN(test_huffman_roundtrip);
    ZD_RUN(test_huffman_bad_padding);
    ZD_RUN(test_block_negatives);
    ZD_RUN(test_limits);
    ZD_RUN(test_dynamic_insert);
    ZD_RUN(test_encode_roundtrip);
}
