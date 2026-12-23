/* Known-answer tests for zx25519 (RFC 7748).  Vectors: RFC 7748 section 5.2
 * (two scalar multiplications) plus three random key pairs cross-checked with
 * python cryptography (X25519 is symmetric: both sides must agree). */

#include <zeroos/desktop/zx25519.h>
#include "test_harness.h"

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t unhex(const char *hex, uint8_t *out, size_t cap) {
    size_t n = 0;
    while (hex[0] && hex[1] && n < cap) {
        int hi = hexval(hex[0]), lo = hexval(hex[1]);
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

struct x25_kat { const char *scalar, *u, *out; };
static const struct x25_kat X25_KAT[] = {
    {"a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
     "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c",
     "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"},
    {"4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
     "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493",
     "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957"},
    {"285554fec4c6c1537a49a6a3657042f7f4d669cd6b191fb17f16cfe599803441",
     "057674cb6d674d73d8d1a1def949d5c3f118051203c090a13f53f651be9ad606",
     "3ca29ee0a89813857cc99a989d0a657d5b4759e1502d9c7f3199a4dcdbecd873"},
    {"8038fd5d74e626725fa45213ea3399bbc63581b60d6b51bb941144c27e854154",
     "9ea153525f17329eb12bd5ad08dd8312e9a446dc6855dac380a280126361887b",
     "81cd84e56bd83bb1e18c2f81616c956ced06ca8a4632bb2a1cbf908fe7a6ff01"},
    {"58082d64cf8623578b1a502fef994efd3c6449a664e5bf03eebaf2b61b32e268",
     "7fc47a60c0acea0c2883131c769bf832859cda5f5af07a293d5895e3a0437573",
     "e203d0c0199402ba6f19cff32d06e5364fe43ae0b516b2b626802159ecc1411c"},
};

static void test_x25519_kat(void) {
    size_t i;
    for (i = 0; i < sizeof(X25_KAT) / sizeof(X25_KAT[0]); ++i) {
        uint8_t k[32], u[32], out[32], want[32];
        unhex(X25_KAT[i].scalar, k, 32);
        unhex(X25_KAT[i].u, u, 32);
        unhex(X25_KAT[i].out, want, 32);
        ZD_CHECK_OK(zx25519(out, k, u));
        ZD_CHECK(zd_memcmp(out, want, 32) == 0);
    }
}

/* RFC 7748 section 6.1: Alice/Bob public keys and shared secret. */
static void test_x25519_rfc7748_dh(void) {
    uint8_t a[32], b[32], pa[32], pb[32], sa[32], sb[32], want[32];
    static const char *ahex = "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a";
    static const char *bhex = "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb";
    static const char *shex = "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";
    unhex(ahex, a, 32);
    unhex(bhex, b, 32);
    ZD_CHECK_OK(zx25519_base(pa, a));
    ZD_CHECK_OK(zx25519_base(pb, b));
    unhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", want, 32);
    ZD_CHECK(zd_memcmp(pa, want, 32) == 0);
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", want, 32);
    ZD_CHECK(zd_memcmp(pb, want, 32) == 0);
    unhex(shex, want, 32);
    ZD_CHECK_OK(zx25519(sa, a, pb));
    ZD_CHECK_OK(zx25519(sb, b, pa));
    ZD_CHECK(zd_memcmp(sa, want, 32) == 0);
    ZD_CHECK(zd_memcmp(sb, want, 32) == 0);
}

/* Clamping is part of the function: bits 0-2 and 255 of the scalar and bit
 * 254 are forced by RFC 7748, so flipping them must not change the result. */
static void test_x25519_clamping(void) {
    uint8_t s[32], s2[32], u[32], o1[32], o2[32];
    unsigned i;
    for (i = 0; i < 32; ++i) { s[i] = (uint8_t)(i * 11 + 3); u[i] = (uint8_t)(i * 7 + 9); }
    u[31] &= 0x7f;
    zd_memcpy(s2, s, 32);
    s2[0] ^= 0x07;
    s2[31] ^= 0x80;
    s2[31] ^= 0x40;
    ZD_CHECK_OK(zx25519(o1, s, u));
    ZD_CHECK_OK(zx25519(o2, s2, u));
    ZD_CHECK(zd_memcmp(o1, o2, 32) == 0);
}

/* Low-order peer points (u = 0 and u = 1) give an all-zero or degenerate
 * secret; the all-zero output must be rejected, never returned as a key. */
static void test_x25519_low_order_reject(void) {
    uint8_t s[32], zero[32], out[32];
    unsigned i;
    for (i = 0; i < 32; ++i) s[i] = (uint8_t)(0x30 + i);
    zd_memset(zero, 0, 32);
    ZD_CHECK_ERR(zx25519(out, s, zero), ZD_EINVAL);
}

static void test_x25519_args(void) {
    uint8_t s[32] = {1}, u[32] = {9}, out[32];
    ZD_CHECK_ERR(zx25519(NULL, s, u), ZD_EINVAL);
    ZD_CHECK_ERR(zx25519(out, NULL, u), ZD_EINVAL);
    ZD_CHECK_ERR(zx25519(out, s, NULL), ZD_EINVAL);
    ZD_CHECK_ERR(zx25519_base(NULL, s), ZD_EINVAL);
    ZD_CHECK_ERR(zx25519_base(out, NULL), ZD_EINVAL);
}

void zd_test_zx25519_suite(void) {
    zd_test_current = "zx25519";
    ZD_RUN(test_x25519_kat);
    ZD_RUN(test_x25519_rfc7748_dh);
    ZD_RUN(test_x25519_clamping);
    ZD_RUN(test_x25519_low_order_reject);
    ZD_RUN(test_x25519_args);
}
