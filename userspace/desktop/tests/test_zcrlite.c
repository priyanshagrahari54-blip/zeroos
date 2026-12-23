/* CRLite cascade tests (zcrlite).  The blob and the revoked/valid universe come
 * from tools/zcrlite_build.py (48 revoked, 432 valid, 2 issuers, 3 levels). */

#include <zeroos/desktop/zcrlite.h>
#include "test_harness.h"
#include "test_zcrlite_vec.h"

static uint8_t g_blob[sizeof(ZCRL_BLOB)];

static void test_check_blob(void) {
    ZD_CHECK(zcrlite_check_blob(ZCRL_BLOB, sizeof(ZCRL_BLOB)) == 0);
    ZD_CHECK(ZCRL_LEVELS == 3);
    ZD_CHECK_ERR(zcrlite_check_blob(NULL, 0), ZD_EINVAL);
}

static const uint8_t *issuer_of(uint8_t idx) { return idx ? ZCRL_ISSUER_1 : ZCRL_ISSUER_0; }

static void test_universe_exact(void) {
    uint32_t i;
    uint8_t r = 9;
    /* every revoked certificate is reported revoked */
    for (i = 0; i < ZCRL_REV_N; ++i) {
        ZD_CHECK_OK(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), issuer_of(ZCRL_REV_ROWS[i][0]),
                                   ZCRL_REV_ROWS[i] + 1, 8, &r));
        ZD_CHECK(r == ZCRL_REVOKED);
    }
    /* every valid certificate is reported valid */
    for (i = 0; i < ZCRL_VAL_N; ++i) {
        ZD_CHECK_OK(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), issuer_of(ZCRL_VAL_ROWS[i][0]),
                                   ZCRL_VAL_ROWS[i] + 1, 8, &r));
        ZD_CHECK(r == ZCRL_VALID);
    }
}

static void test_serial_normalisation(void) {
    uint8_t r = 9;
    uint8_t padded[9];
    /* a leading zero byte does not change the certificate */
    padded[0] = 0;
    zd_memcpy(padded + 1, ZCRL_REV_ROWS[0] + 1, 8);
    ZD_CHECK_OK(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), ZCRL_ISSUER_0, padded, 9, &r));
    ZD_CHECK(r == ZCRL_REVOKED);
    /* a serial with no leading zero must not be padded to a different key */
    ZD_CHECK_OK(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), ZCRL_ISSUER_0, padded + 1, 8, &r));
    ZD_CHECK(r == ZCRL_REVOKED);
}

static void test_filter_decides(void) {
    /* zeroing level 0 makes every query miss there, so revoked certificates
     * now read as valid: the answer comes from the filter bits */
    uint8_t r = 9;
    uint32_t m0;
    uint32_t i;
    zd_memcpy(g_blob, ZCRL_BLOB, sizeof(ZCRL_BLOB));
    m0 = ((uint32_t)g_blob[8] << 24) | ((uint32_t)g_blob[9] << 16) | ((uint32_t)g_blob[10] << 8) | g_blob[11];
    zd_memset(g_blob + 16, 0, m0 / 8);
    ZD_CHECK_OK(zcrlite_check_blob(g_blob, sizeof(ZCRL_BLOB)));
    for (i = 0; i < ZCRL_REV_N; ++i) {
        ZD_CHECK_OK(zcrlite_lookup(g_blob, sizeof(ZCRL_BLOB), issuer_of(ZCRL_REV_ROWS[i][0]),
                                   ZCRL_REV_ROWS[i] + 1, 8, &r));
        ZD_CHECK(r == ZCRL_VALID);
    }
}

static void test_bad_inputs(void) {
    uint8_t r = 9;
    static const uint8_t none[1] = {0};
    uint8_t m[sizeof(ZCRL_BLOB)];
    /* magic, version, reserved bytes */
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    m[0] = 'X';
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    m[4] = 2;
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    m[6] = 1;
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    /* zero levels, too many levels */
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    m[5] = 0;
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    m[5] = 200;
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    /* truncated, trailing bytes */
    ZD_CHECK_ERR(zcrlite_check_blob(ZCRL_BLOB, sizeof(ZCRL_BLOB) - 1), ZD_EINVAL);
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    ZD_CHECK_ERR(zcrlite_check_blob(m, 8), ZD_EINVAL);
    /* a level with m = 0 */
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    m[8] = m[9] = m[10] = m[11] = 0;
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    /* a level with k = 0 */
    zd_memcpy(m, ZCRL_BLOB, sizeof(m));
    m[12] = 0;
    ZD_CHECK_ERR(zcrlite_check_blob(m, sizeof(m)), ZD_EINVAL);
    /* trailing bytes after a valid cascade are rejected by lookup too */
    zd_memcpy(m, ZCRL_BLOB, sizeof(ZCRL_BLOB));
    ZD_CHECK_ERR(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB) - 1, ZCRL_ISSUER_0, ZCRL_REV_ROWS[0] + 1, 8, &r),
                 ZD_EINVAL);
    /* serial and key argument checks */
    ZD_CHECK_ERR(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), ZCRL_ISSUER_0, none, 0, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), ZCRL_ISSUER_0, none, 1, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), ZCRL_ISSUER_0, m, 21, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zcrlite_lookup(ZCRL_BLOB, sizeof(ZCRL_BLOB), NULL, m, 8, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zcrlite_lookup(NULL, 0, ZCRL_ISSUER_0, m, 8, &r), ZD_EINVAL);
}

void zd_test_zcrlite_suite(void) {
    test_check_blob();
    test_universe_exact();
    test_serial_normalisation();
    test_filter_decides();
    test_bad_inputs();
}
