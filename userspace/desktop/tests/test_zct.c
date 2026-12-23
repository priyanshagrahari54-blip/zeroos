/* Certificate Transparency tests (zct).  Vectors come from tools/zct_vectors.py,
 * which signs with python `cryptography`: one P-256 log, one precertificate
 * SCT, one X.509-entry SCT, and a final certificate that embeds the list. */

#include <zeroos/desktop/zct.h>
#include "test_harness.h"
#include "test_zct_vec.h"

static const uint8_t SCT_OID_BYTES[12] = {0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0xd6, 0x79, 0x02, 0x04, 0x02};

/* Offsets inside a one-SCT TLS list: list len(2), sct len(2), then the
 * SCT body (version, log_id, timestamp, ext len, ext, alg bytes, sig). */
#define SCT_HASH_ALG 47
#define SCT_SIG_OFF 51

static struct zct_sct g_sct[ZCT_MAX_SCT];
static uint8_t g_tbs[sizeof(ZCT_PRE_TBS)];
static uint8_t g_cert[sizeof(ZCT_CERT_PLAIN)];
static uint8_t g_list[sizeof(ZCT_LIST_PRE)];

static void test_find_sct_list(void) {
    const uint8_t *list = NULL;
    uint32_t len = 0;
    ZD_CHECK_OK(zct_find_sct_list(ZCT_CERT_WITH_SCT, sizeof(ZCT_CERT_WITH_SCT), &list, &len));
    ZD_CHECK(len == sizeof(ZCT_LIST_PRE));
    ZD_CHECK(zd_memcmp(list, ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE)) == 0);
    /* a certificate without the extension: absent, not malformed */
    ZD_CHECK_ERR(zct_find_sct_list(ZCT_CERT_PLAIN, sizeof(ZCT_CERT_PLAIN), &list, &len), ZD_ENOENT);
    /* the extension cut off right after its OID: malformed */
    {
        uint32_t i, at = 0;
        for (i = 0; i + sizeof(SCT_OID_BYTES) <= sizeof(ZCT_CERT_WITH_SCT); ++i)
            if (zd_memcmp(ZCT_CERT_WITH_SCT + i, SCT_OID_BYTES, sizeof(SCT_OID_BYTES)) == 0) {
                at = i;
                break;
            }
        ZD_CHECK(at != 0);
        ZD_CHECK_ERR(zct_find_sct_list(ZCT_CERT_WITH_SCT, at + sizeof(SCT_OID_BYTES) + 1, &list, &len), ZD_EINVAL);
    }
    ZD_CHECK_ERR(zct_find_sct_list(NULL, 0, &list, &len), ZD_EINVAL);
}

static void test_parse_list(void) {
    int n = zct_parse_list(ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE), g_sct, ZCT_MAX_SCT);
    ZD_CHECK(n == 1);
    ZD_CHECK(g_sct[0].version == 0);
    ZD_CHECK(zd_memcmp(g_sct[0].log_id, ZCT_LOG_ID, 32) == 0);
    ZD_CHECK(g_sct[0].timestamp_ms == ZCT_PRE_TS_MS);
    ZD_CHECK(g_sct[0].hash_alg == 4 && g_sct[0].sig_alg == 3);
    ZD_CHECK(g_sct[0].ext_len == 0);
    ZD_CHECK(g_sct[0].sig_len >= 70 && g_sct[0].sig_len <= 72);

    ZD_CHECK(zct_parse_list(ZCT_LIST_TWO, sizeof(ZCT_LIST_TWO), g_sct, ZCT_MAX_SCT) == 2);
    ZD_CHECK(zct_parse_list(ZCT_LIST_TWO, sizeof(ZCT_LIST_TWO), g_sct, 1) == -ZD_EOVERFLOW);
    /* list length must match the buffer exactly */
    ZD_CHECK_ERR(zct_parse_list(ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE) - 1, g_sct, ZCT_MAX_SCT), ZD_EINVAL);
    ZD_CHECK_ERR(zct_parse_list(ZCT_LIST_PRE, 1, g_sct, ZCT_MAX_SCT), ZD_EINVAL);
    /* unsupported SCT version */
    zd_memcpy(g_list, ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE));
    g_list[4] = 1;
    ZD_CHECK_ERR(zct_parse_list(g_list, sizeof(g_list), g_sct, ZCT_MAX_SCT), ZD_EINVAL);
}

static void test_verify_precert(void) {
    static uint8_t bad_id[32];
    int n = zct_parse_list(ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE), g_sct, ZCT_MAX_SCT);
    ZD_CHECK(n == 1);
    ZD_CHECK_OK(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                   ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS));
    /* SCT dated in the future relative to now */
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_PRE_TS_MS - 1), ZD_EPERM);
    /* log id not the one that signed */
    zd_memcpy(bad_id, ZCT_LOG_ID, 32);
    bad_id[0] ^= 1;
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], bad_id, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EPERM);
    /* wrong issuer key hash, tampered TBS */
    bad_id[0] = ZCT_ISSUER_HASH[0] ^ 1;
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, bad_id,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EPERM);
    zd_memcpy(g_tbs, ZCT_PRE_TBS, sizeof(g_tbs));
    g_tbs[40] ^= 1;
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                    g_tbs, sizeof(g_tbs), ZCT_NOW_MS), ZD_EPERM);
    /* a valid P-256 key that is not the log's key: signature does not verify */
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_OTHER_X, ZCT_OTHER_Y, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EPERM);
    /* swapped coordinates are not on the curve: rejected as a bad key */
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_Y, ZCT_LOG_X, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EINVAL);
    ZD_CHECK_ERR(zct_verify_precert(NULL, ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EINVAL);
}

static void test_verify_x509(void) {
    int n = zct_parse_list(ZCT_LIST_X, sizeof(ZCT_LIST_X), g_sct, ZCT_MAX_SCT);
    ZD_CHECK(n == 1);
    ZD_CHECK(g_sct[0].timestamp_ms == ZCT_X_TS_MS);
    ZD_CHECK_OK(zct_verify_x509(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_CERT_PLAIN,
                                sizeof(ZCT_CERT_PLAIN), ZCT_NOW_MS));
    /* tampered certificate */
    zd_memcpy(g_cert, ZCT_CERT_PLAIN, sizeof(g_cert));
    g_cert[60] ^= 1;
    ZD_CHECK_ERR(zct_verify_x509(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, g_cert,
                                 sizeof(g_cert), ZCT_NOW_MS), ZD_EPERM);
    /* an X.509-entry SCT is not valid for a precertificate */
    ZD_CHECK(zct_parse_list(ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE), g_sct, ZCT_MAX_SCT) == 1);
    ZD_CHECK_ERR(zct_verify_x509(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_CERT_PLAIN,
                                 sizeof(ZCT_CERT_PLAIN), ZCT_NOW_MS), ZD_EPERM);
    /* the precert SCT over the final certificate DER does not verify either */
    ZD_CHECK_ERR(zct_verify_x509(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_CERT_WITH_SCT,
                                 sizeof(ZCT_CERT_WITH_SCT), ZCT_NOW_MS), ZD_EPERM);
}

static void test_unsupported_and_tampered_sct(void) {
    /* hash alg SHA-1 is not accepted */
    zd_memcpy(g_list, ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE));
    g_list[SCT_HASH_ALG] = 2;
    ZD_CHECK(zct_parse_list(g_list, sizeof(g_list), g_sct, ZCT_MAX_SCT) == 1);
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EINVAL);
    /* a flipped byte inside the DER signature */
    zd_memcpy(g_list, ZCT_LIST_PRE, sizeof(ZCT_LIST_PRE));
    g_list[SCT_SIG_OFF + 10] ^= 1;
    ZD_CHECK(zct_parse_list(g_list, sizeof(g_list), g_sct, ZCT_MAX_SCT) == 1);
    ZD_CHECK_ERR(zct_verify_precert(&g_sct[0], ZCT_LOG_ID, ZCT_LOG_X, ZCT_LOG_Y, ZCT_ISSUER_HASH,
                                    ZCT_PRE_TBS, sizeof(ZCT_PRE_TBS), ZCT_NOW_MS), ZD_EPERM);
}

void zd_test_zct_suite(void) {
    test_find_sct_list();
    test_parse_list();
    test_verify_precert();
    test_verify_x509();
    test_unsupported_and_tampered_sct();
}
