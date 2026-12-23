/* ECDSA P-256 verification tests (zecdsa).  Vectors come from the python
 * `cryptography` package via tools/zecdsa_vectors.py. */

#include <zeroos/desktop/zecdsa.h>
#include "test_harness.h"
#include "test_zecdsa_vec.h"

static void test_valid(void) {
    ZD_CHECK_OK(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_R, ZE_S));
    ZD_CHECK_OK(zecdsa_p256_verify_der(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_DER, ZE_DER_LEN));
    /* high-s is accepted by plain ECDSA verification */
    ZD_CHECK_OK(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_R, ZE_S_HIGH));
}

static void test_more_keys(void) {
    ZD_CHECK_OK(zecdsa_p256_verify(ZE_PUB_X1, ZE_PUB_Y1, ZE_DIGEST1, ZE_R1, ZE_S1));
    ZD_CHECK_OK(zecdsa_p256_verify(ZE_PUB_X2, ZE_PUB_Y2, ZE_DIGEST2, ZE_R2, ZE_S2));
    /* signature from key 1 does not verify under key 2 */
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X2, ZE_PUB_Y2, ZE_DIGEST1, ZE_R1, ZE_S1), ZD_EPERM);
}

static void test_tampered(void) {
    uint8_t d[32], r[32], s[32];
    zd_memcpy(d, ZE_DIGEST, 32);
    d[7] ^= 1;
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, d, ZE_R, ZE_S), ZD_EPERM);
    zd_memcpy(r, ZE_R, 32);
    r[31] ^= 0x10;
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, r, ZE_S), ZD_EPERM);
    zd_memcpy(s, ZE_S, 32);
    s[0] ^= 0x80;
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_R, s), ZD_EPERM);
}

static void test_range(void) {
    uint8_t zero[32];
    zd_memset(zero, 0, 32);
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, zero, ZE_S), ZD_EPERM);
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_R, zero), ZD_EPERM);
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_R, ZE_S_N), ZD_EPERM);
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_R_N, ZE_S), ZD_EPERM);
}

static void test_bad_key(void) {
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X, ZE_PUB_Y_OFF, ZE_DIGEST, ZE_R, ZE_S), ZD_EINVAL);
    ZD_CHECK_ERR(zecdsa_p256_verify(ZE_PUB_X_BIG, ZE_PUB_Y, ZE_DIGEST, ZE_R, ZE_S), ZD_EINVAL);
    ZD_CHECK_ERR(zecdsa_p256_verify(NULL, ZE_PUB_Y, ZE_DIGEST, ZE_R, ZE_S), ZD_EINVAL);
}

static void test_der_malformed(void) {
    ZD_CHECK_ERR(zecdsa_p256_verify_der(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_DER_TRAIL, ZE_DER_LEN + 1), ZD_EINVAL);
    ZD_CHECK_ERR(zecdsa_p256_verify_der(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_DER, ZE_DER_LEN - 1), ZD_EINVAL);
    ZD_CHECK_ERR(zecdsa_p256_verify_der(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_DER_NEG, sizeof(ZE_DER_NEG)), ZD_EINVAL);
    ZD_CHECK_ERR(zecdsa_p256_verify_der(ZE_PUB_X, ZE_PUB_Y, ZE_DIGEST, ZE_DER_NONMIN, sizeof(ZE_DER_NONMIN)), ZD_EINVAL);
}

void zd_test_zecdsa_suite(void) {
    zd_test_current = "zecdsa";
    ZD_RUN(test_valid);
    ZD_RUN(test_more_keys);
    ZD_RUN(test_tampered);
    ZD_RUN(test_range);
    ZD_RUN(test_bad_key);
    ZD_RUN(test_der_malformed);
}
