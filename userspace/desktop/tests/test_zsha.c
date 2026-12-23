/* Known-answer tests for zsha: SHA-256 (FIPS 180-4 / NIST CAVP short
 * messages), HMAC-SHA256 (RFC 4231 cases 1, 2, 3, 6), HKDF-SHA256 (RFC 5869
 * cases 1 and 3). Expected digests were cross-checked against an independent
 * implementation before being pasted here. */

#include <zeroos/desktop/zsha.h>
#include "test_harness.h"

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decode a hex string into out; returns the number of bytes written. */
static size_t unhex(const char *hex, uint8_t *out, size_t cap) {
    size_t n = 0;
    while (hex[0] && hex[1] && n < cap) {
        out[n++] = (uint8_t)((hexval(hex[0]) << 4) | hexval(hex[1]));
        hex += 2;
    }
    return n;
}

static int eq_hex(const uint8_t *got, size_t len, const char *hex) {
    uint8_t want[128];
    size_t n = unhex(hex, want, sizeof(want));
    return n == len && zd_memcmp(got, want, len) == 0;
}

static void test_sha256_vectors(void) {
    uint8_t d[ZSHA256_DIGEST];
    zsha256_hash((const uint8_t *)"", 0, d);
    ZD_CHECK(eq_hex(d, 32,
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    zsha256_hash((const uint8_t *)"abc", 3, d);
    ZD_CHECK(eq_hex(d, 32,
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    zsha256_hash((const uint8_t *)
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    ZD_CHECK(eq_hex(d, 32,
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

/* Streaming in odd-sized pieces must match the one-shot digest. Also covers
 * the 55/56/63/64 byte padding boundaries. */
static void test_sha256_streaming_boundaries(void) {
    static uint8_t msg[200];
    uint8_t one[ZSHA256_DIGEST], many[ZSHA256_DIGEST];
    size_t len, step, off;
    unsigned i;
    for (i = 0; i < sizeof(msg); ++i)
        msg[i] = (uint8_t)(i * 31u + 7u);
    for (len = 0; len <= 130; ++len) {
        zsha256_hash(msg, len, one);
        for (step = 1; step <= 9; step += 4) {
            struct zsha256 ctx;
            zsha256_init(&ctx);
            for (off = 0; off < len;) {
                size_t take = step < len - off ? step : len - off;
                zsha256_update(&ctx, msg + off, take);
                off += take;
            }
            zsha256_final(&ctx, many);
            ZD_CHECK(zd_memcmp(one, many, ZSHA256_DIGEST) == 0);
        }
    }
}

static void test_sha256_million_a(void) {
    static uint8_t chunk[1000];
    uint8_t d[ZSHA256_DIGEST];
    struct zsha256 ctx;
    unsigned i;
    zd_memset(chunk, 'a', sizeof(chunk));
    zsha256_init(&ctx);
    for (i = 0; i < 1000; ++i)
        zsha256_update(&ctx, chunk, sizeof(chunk));
    zsha256_final(&ctx, d);
    ZD_CHECK(eq_hex(d, 32,
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

static void test_sha256_null_and_zero_len(void) {
    /* zero-length update with NULL data must be a harmless no-op. */
    struct zsha256 ctx;
    uint8_t d[ZSHA256_DIGEST];
    zsha256_init(&ctx);
    zsha256_update(&ctx, NULL, 0);
    zsha256_final(&ctx, d);
    ZD_CHECK(eq_hex(d, 32,
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    /* NULL with nonzero length must be rejected silently (no OOB read). */
    zsha256_init(&ctx);
    zsha256_update(&ctx, NULL, 5);
    ZD_CHECK(ctx.total_len == 0);
}

static void test_hmac_rfc4231(void) {
    uint8_t key1[20], key3[20], data3[50], key6[131], out[32];
    zd_memset(key1, 0x0b, sizeof(key1));
    zhmac_sha256(key1, sizeof(key1), (const uint8_t *)"Hi There", 8, out);
    ZD_CHECK(eq_hex(out, 32,
        "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));

    zhmac_sha256((const uint8_t *)"Jefe", 4,
                 (const uint8_t *)"what do ya want for nothing?", 28, out);
    ZD_CHECK(eq_hex(out, 32,
        "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));

    zd_memset(key3, 0xaa, sizeof(key3));
    zd_memset(data3, 0xdd, sizeof(data3));
    zhmac_sha256(key3, sizeof(key3), data3, sizeof(data3), out);
    ZD_CHECK(eq_hex(out, 32,
        "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"));

    /* Case 6: 131-byte key is hashed before use (RFC 2104 section 2). */
    zd_memset(key6, 0xaa, sizeof(key6));
    zhmac_sha256(key6, sizeof(key6),
                 (const uint8_t *)"Test Using Larger Than Block-Size Key - "
                                  "Hash Key First",
                 54, out);
    ZD_CHECK(eq_hex(out, 32,
        "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));
}

static void test_hkdf_rfc5869(void) {
    static const uint8_t ikm[22] = {
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b};
    static const uint8_t salt1[13] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    static const uint8_t info1[10] = {0xf0, 0xf1, 0xf2, 0xf3, 0xf4,
                                      0xf5, 0xf6, 0xf7, 0xf8, 0xf9};
    uint8_t prk[ZSHA256_DIGEST], okm[42];

    /* Case 1 */
    zhkdf_extract(salt1, sizeof(salt1), ikm, sizeof(ikm), prk);
    ZD_CHECK(eq_hex(prk, 32,
        "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"));
    ZD_CHECK_OK(zhkdf_expand(prk, info1, sizeof(info1), okm, sizeof(okm)));
    ZD_CHECK(eq_hex(okm, 42,
        "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
        "34007208d5b887185865"));

    /* Case 3: zero-length salt and info */
    zhkdf_extract(NULL, 0, ikm, sizeof(ikm), prk);
    ZD_CHECK(eq_hex(prk, 32,
        "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04"));
    ZD_CHECK_OK(zhkdf_expand(prk, NULL, 0, okm, sizeof(okm)));
    ZD_CHECK(eq_hex(okm, 42,
        "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2"
        "d9d201395faa4b61a96c8"));
}

/* Fail-closed bounds: oversize requests and bad pointers must be rejected
 * without touching memory. */
static void test_hkdf_bounds(void) {
    uint8_t prk[ZSHA256_DIGEST] = {0};
    static uint8_t big[ZHKDF_MAX_OUT + 1];
    static uint8_t info[300];
    ZD_CHECK_ERR(zhkdf_expand(prk, NULL, 0, big, ZHKDF_MAX_OUT + 1), ZD_EINVAL);
    ZD_CHECK_ERR(zhkdf_expand(prk, info, sizeof(info), big, 16), ZD_EINVAL);
    ZD_CHECK_ERR(zhkdf_expand(NULL, NULL, 0, big, 16), ZD_EINVAL);
    ZD_CHECK_ERR(zhkdf_expand(prk, NULL, 0, NULL, 16), ZD_EINVAL);
    /* Maximum legal output length must succeed. */
    ZD_CHECK_OK(zhkdf_expand(prk, NULL, 0, big, ZHKDF_MAX_OUT));
    /* Zero-length output is legal and writes nothing. */
    ZD_CHECK_OK(zhkdf_expand(prk, NULL, 0, big, 0));
}

void zd_test_zsha_suite(void) {
    zd_test_current = "zsha";
    ZD_RUN(test_sha256_vectors);
    ZD_RUN(test_sha256_streaming_boundaries);
    ZD_RUN(test_sha256_million_a);
    ZD_RUN(test_sha256_null_and_zero_len);
    ZD_RUN(test_hmac_rfc4231);
    ZD_RUN(test_hkdf_rfc5869);
    ZD_RUN(test_hkdf_bounds);
}
