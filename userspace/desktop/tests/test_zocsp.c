/* OCSP tests (zocsp).  Responses come from tools/zocsp_vectors.py: a basic
 * response signed by an ECDSA P-256 CA and one by an RSA-2048 CA, each with a
 * good, a revoked, and an unknown SingleResponse, plus an unauthorized
 * error response. */

#include <zeroos/desktop/zocsp.h>
#include "test_harness.h"
#include "test_zocsp_vec.h"

static struct zocsp_resp g_r;
static struct zrsa_pub g_pub;
static uint8_t g_copy[sizeof(ZOCSP_EC_RESP)];
static uint8_t g_rsa_copy[sizeof(ZOCSP_RSA_RESP)];

static void test_parse_ec(void) {
    uint8_t st = 9;
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP)));
    ZD_CHECK(g_r.response_status == 0);
    ZD_CHECK(g_r.sig_alg == 2);
    ZD_CHECK(g_r.n_single == 3);
    ZD_CHECK(g_r.single[0].serial_len == 2 && g_r.single[0].serial[0] == 0x10 && g_r.single[0].serial[1] == 0x01);
    ZD_CHECK(g_r.single[0].status == ZOCSP_GOOD);
    ZD_CHECK(g_r.single[1].status == ZOCSP_REVOKED);
    ZD_CHECK(g_r.single[2].status == ZOCSP_UNKNOWN);
    ZD_CHECK(g_r.single[0].this_update == ZOCSP_NOW - 3600);
    ZD_CHECK(g_r.single[0].next_update == ZOCSP_NOW + 86400);
    ZD_CHECK(zd_memcmp(g_r.single[0].issuer_key_hash, ZOCSP_EC_KEY_HASH, 32) == 0);
    ZD_CHECK(zd_memcmp(g_r.single[0].issuer_name_hash, ZOCSP_EC_NAME_HASH, 32) == 0);
    /* a parsed but unverified response must not yield a status */
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, (const uint8_t *)"\x10\x01", 2,
                              ZOCSP_NOW, &st), ZD_EPERM);
}

static void test_status_ec(void) {
    uint8_t st = 9;
    static const uint8_t good[2] = {0x10, 0x01}, rev[2] = {0x10, 0x02}, unk[2] = {0x10, 0x03},
                          other[2] = {0x10, 0x04};
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP)));
    ZD_CHECK_OK(zocsp_verify_ecdsa(&g_r, ZOCSP_EC_X, ZOCSP_EC_Y));
    ZD_CHECK(g_r.verified == 1);
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 2, ZOCSP_NOW, &st));
    ZD_CHECK(st == ZOCSP_GOOD);
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, rev, 2, ZOCSP_NOW, &st));
    ZD_CHECK(st == ZOCSP_REVOKED);
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, unk, 2, ZOCSP_NOW, &st));
    ZD_CHECK(st == ZOCSP_UNKNOWN);
    /* serial not covered by this response */
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, other, 2, ZOCSP_NOW, &st), ZD_ENOENT);
    /* same serial but the CertID's issuer hashes differ */
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_RSA_KEY_HASH, ZOCSP_EC_KEY_HASH, good, 2, ZOCSP_NOW, &st), ZD_ENOENT);
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_RSA_KEY_HASH, good, 2, ZOCSP_NOW, &st), ZD_ENOENT);
    /* the 2-byte serial is not a prefix match of a longer serial */
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 1, ZOCSP_NOW, &st), ZD_ENOENT);
}

static void test_validity_window(void) {
    uint8_t st = 9;
    static const uint8_t good[2] = {0x10, 0x01};
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP)));
    ZD_CHECK_OK(zocsp_verify_ecdsa(&g_r, ZOCSP_EC_X, ZOCSP_EC_Y));
    /* thisUpdate may lead the clock by ZOCSP_SKEW_S, no more */
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 2,
                             ZOCSP_NOW - 3600 - ZOCSP_SKEW_S, &st));
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 2,
                              ZOCSP_NOW - 3600 - ZOCSP_SKEW_S - 1, &st), ZD_EPERM);
    /* nextUpdate is exclusive */
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 2, ZOCSP_NOW + 86400, &st),
                 ZD_EPERM);
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 2, ZOCSP_NOW + 86399, &st));
}

static void test_tampered_ec(void) {
    uint8_t st = 9;
    static const uint8_t good[2] = {0x10, 0x01};
    uint32_t tbs_off;
    /* a bit flip in a digit of nextUpdate keeps the structure valid, so only
     * the signature check can reject it */
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP)));
    tbs_off = (uint32_t)(g_r.tbs - ZOCSP_EC_RESP) + g_r.tbs_len - 3;
    zd_memcpy(g_copy, ZOCSP_EC_RESP, sizeof(g_copy));
    g_copy[tbs_off] ^= 1;
    ZD_CHECK_OK(zocsp_parse(&g_r, g_copy, sizeof(g_copy)));
    ZD_CHECK_ERR(zocsp_verify_ecdsa(&g_r, ZOCSP_EC_X, ZOCSP_EC_Y), ZD_EPERM);
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, good, 2, ZOCSP_NOW, &st), ZD_EPERM);
    /* a flipped signature byte */
    zd_memcpy(g_copy, ZOCSP_EC_RESP, sizeof(g_copy));
    g_copy[sizeof(g_copy) - 3] ^= 0x10;
    ZD_CHECK_OK(zocsp_parse(&g_r, g_copy, sizeof(g_copy)));
    ZD_CHECK_ERR(zocsp_verify_ecdsa(&g_r, ZOCSP_EC_X, ZOCSP_EC_Y), ZD_EPERM);
}

static void test_rsa(void) {
    uint8_t st = 9;
    static const uint8_t good[2] = {0x20, 0x01}, rev[2] = {0x20, 0x02};
    ZD_CHECK_OK(zrsa_pub_init(&g_pub, ZOCSP_RSA_N, sizeof(ZOCSP_RSA_N), ZOCSP_RSA_E, sizeof(ZOCSP_RSA_E)));
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_RSA_RESP, sizeof(ZOCSP_RSA_RESP)));
    ZD_CHECK(g_r.sig_alg == 1 && g_r.n_single == 3);
    /* an RSA response is not accepted under the ECDSA verifier */
    ZD_CHECK_ERR(zocsp_verify_ecdsa(&g_r, ZOCSP_EC_X, ZOCSP_EC_Y), ZD_EINVAL);
    ZD_CHECK_OK(zocsp_verify_rsa(&g_r, &g_pub));
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_RSA_NAME_HASH, ZOCSP_RSA_KEY_HASH, good, 2, ZOCSP_NOW, &st));
    ZD_CHECK(st == ZOCSP_GOOD);
    ZD_CHECK_OK(zocsp_status(&g_r, ZOCSP_RSA_NAME_HASH, ZOCSP_RSA_KEY_HASH, rev, 2, ZOCSP_NOW, &st));
    ZD_CHECK(st == ZOCSP_REVOKED);
    /* a flipped signature byte */
    zd_memcpy(g_rsa_copy, ZOCSP_RSA_RESP, sizeof(g_rsa_copy));
    g_rsa_copy[sizeof(g_rsa_copy) - 5] ^= 1;
    ZD_CHECK_OK(zocsp_parse(&g_r, g_rsa_copy, sizeof(g_rsa_copy)));
    ZD_CHECK_ERR(zocsp_verify_rsa(&g_r, &g_pub), ZD_EPERM);
    /* EC response under the RSA verifier */
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP)));
    ZD_CHECK_ERR(zocsp_verify_rsa(&g_r, &g_pub), ZD_EINVAL);
}

static void test_unauthorized_and_malformed(void) {
    uint8_t st = 9;
    ZD_CHECK_OK(zocsp_parse(&g_r, ZOCSP_UNAUTH_RESP, sizeof(ZOCSP_UNAUTH_RESP)));
    ZD_CHECK(g_r.response_status == 6);
    ZD_CHECK(g_r.n_single == 0);
    ZD_CHECK_ERR(zocsp_verify_ecdsa(&g_r, ZOCSP_EC_X, ZOCSP_EC_Y), ZD_EINVAL);
    ZD_CHECK_ERR(zocsp_status(&g_r, ZOCSP_EC_NAME_HASH, ZOCSP_EC_KEY_HASH, (const uint8_t *)"\x10\x01", 2,
                              ZOCSP_NOW, &st), ZD_EINVAL);
    /* truncation and trailing bytes */
    ZD_CHECK_ERR(zocsp_parse(&g_r, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP) - 1), ZD_EINVAL);
    zd_memcpy(g_copy, ZOCSP_EC_RESP, sizeof(g_copy));
    g_copy[0] = 0x31; /* not a SEQUENCE */
    ZD_CHECK_ERR(zocsp_parse(&g_r, g_copy, sizeof(g_copy)), ZD_EINVAL);
    ZD_CHECK_ERR(zocsp_parse(&g_r, ZOCSP_EC_RESP, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zocsp_parse(NULL, ZOCSP_EC_RESP, sizeof(ZOCSP_EC_RESP)), ZD_EINVAL);
}

void zd_test_zocsp_suite(void) {
    test_parse_ec();
    test_status_ec();
    test_validity_window();
    test_tampered_ec();
    test_rsa();
    test_unauthorized_and_malformed();
}
