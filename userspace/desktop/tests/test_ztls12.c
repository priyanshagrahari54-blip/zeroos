/* TLS 1.2 client engine tests (ztls12).  Server flights come from
 * tools/ztls12_vectors.py (independent reference on python `cryptography`):
 * flight A is ECDHE-ECDSA P-256 with an EC leaf, flight B is ECDHE-RSA with
 * an RSA leaf.  Each flight is fed record by record, as a real transport
 * would deliver it. */

#include <zeroos/desktop/ztls12.h>
#include "test_harness.h"
#include "test_ztls12_vec.h"

#define ZT12_HOST "ztls.test"

static struct ztls12_conn g_conn;   /* ~45 KB: static, not stack */
static struct ztls12_conn g_conn2;
static uint8_t g_buf[512];
static uint8_t g_out[256];
static uint8_t g_pt[256];

static int start(struct ztls12_conn *c, const char *host, uint32_t now) {
    if (ztls12_client_init(c, host, ZT12_ROOT_DER, sizeof(ZT12_ROOT_DER), now, ZT12_ENTROPY) != 0)
        return -1;
    return ztls12_client_hello(c, g_buf, sizeof(g_buf));
}

/* Feeds one record; returns its handshake_record result. */
static int feed(struct ztls12_conn *c, const uint8_t *rec, uint32_t len) {
    return ztls12_handshake_record(c, rec, len, g_out, sizeof(g_out));
}

/* Returns the byte length of the TLS record starting at p (5 + body). */
static uint32_t rec_len(const uint8_t *p) { return 5u + (((uint32_t)p[3] << 8) | p[4]); }

/* Feeds a flight of records, one at a time, and returns the result of the
 * last one. Stops at the first error. */
static int feed_flight(struct ztls12_conn *c, const uint8_t *flight, uint32_t total, int *last) {
    uint32_t off = 0;
    int r = 0;
    while (off < total) {
        uint32_t l = rec_len(flight + off);
        r = feed(c, flight + off, l);
        if (last)
            *last = r;
        if (r < 0)
            return r;
        off += l;
    }
    return r;
}

static void test_client_hello_golden(void) {
    int n = start(&g_conn, ZT12_HOST, ZT12_NOW);
    ZD_CHECK(n == 5 + (int)sizeof(ZT12_CLIENT_HELLO));
    ZD_CHECK(g_buf[0] == 0x16 && g_buf[1] == 3 && g_buf[2] == 1);
    ZD_CHECK(zd_memcmp(g_buf + 5, ZT12_CLIENT_HELLO, sizeof(ZT12_CLIENT_HELLO)) == 0);
    ZD_CHECK(ztls12_state(&g_conn) == ZTLS12_WAIT_SH);
    ZD_CHECK_ERR(ztls12_client_hello(&g_conn, g_buf, sizeof(g_buf)), ZD_ESTATE);
}

static void test_client_hello_limits(void) {
    struct ztls12_conn c;
    uint8_t small[64];
    ZD_CHECK_OK(ztls12_client_init(&c, ZT12_HOST, ZT12_ROOT_DER, sizeof(ZT12_ROOT_DER), ZT12_NOW, ZT12_ENTROPY));
    ZD_CHECK_ERR(ztls12_client_hello(&c, small, sizeof(small)), ZD_EOVERFLOW);
    ZD_CHECK(ztls12_state(&c) == ZTLS12_INIT);
    ZD_CHECK_ERR(ztls12_client_init(&c, "", ZT12_ROOT_DER, sizeof(ZT12_ROOT_DER), ZT12_NOW, ZT12_ENTROPY), ZD_EINVAL);
    ZD_CHECK_ERR(ztls12_client_init(&c, "ztls.test.", ZT12_ROOT_DER, sizeof(ZT12_ROOT_DER), ZT12_NOW, ZT12_ENTROPY), ZD_EINVAL);
    ZD_CHECK_ERR(ztls12_client_init(&c, NULL, ZT12_ROOT_DER, sizeof(ZT12_ROOT_DER), ZT12_NOW, ZT12_ENTROPY), ZD_EINVAL);
    ZD_CHECK_ERR(ztls12_client_init(&c, ZT12_HOST, NULL, 0, ZT12_NOW, ZT12_ENTROPY), ZD_EINVAL);
}

static void test_full_handshake_ecdsa(void) {
    int r = 0, last = 0;
    ZD_CHECK(start(&g_conn, ZT12_HOST, ZT12_NOW) > 0);
    /* the flight is SH, Certificate, SKE, SHD; SHD makes the client flight */
    r = feed_flight(&g_conn, ZT12_A_FLIGHT, sizeof(ZT12_A_FLIGHT), &last);
    ZD_CHECK(r == (int)sizeof(ZT12_A_CLIENT_OUT));
    ZD_CHECK(zd_memcmp(g_out, ZT12_A_CLIENT_OUT, sizeof(ZT12_A_CLIENT_OUT)) == 0);
    ZD_CHECK(ztls12_state(&g_conn) == ZTLS12_WAIT_CCS);
    /* server ChangeCipherSpec, then its encrypted Finished */
    ZD_CHECK_OK(feed(&g_conn, ZT12_A_SERVER_FIN, 6));
    ZD_CHECK(ztls12_state(&g_conn) == ZTLS12_WAIT_FIN);
    ZD_CHECK_OK(feed(&g_conn, ZT12_A_SERVER_FIN + 6, sizeof(ZT12_A_SERVER_FIN) - 6));
    ZD_CHECK(ztls12_state(&g_conn) == ZTLS12_CONNECTED);
    ZD_CHECK_ERR(feed(&g_conn, ZT12_A_SERVER_FIN, 6), ZD_ESTATE);
}

static void test_app_data_ecdsa(void) {
    uint8_t rec[128], type = 0;
    int n;
    ZD_CHECK(ztls12_state(&g_conn) == ZTLS12_CONNECTED);
    n = ztls12_write(&g_conn, (const uint8_t *)"GET / HTTP/1.1\r\n", 16, rec, sizeof(rec));
    ZD_CHECK(n == (int)sizeof(ZT12_A_CLI_APP));
    ZD_CHECK(zd_memcmp(rec, ZT12_A_CLI_APP, sizeof(ZT12_A_CLI_APP)) == 0);
    n = ztls12_read(&g_conn, ZT12_A_SRV_APP, sizeof(ZT12_A_SRV_APP), g_pt, sizeof(g_pt), &type);
    ZD_CHECK(n == 17);
    ZD_CHECK(type == 23);
    ZD_CHECK(zd_memcmp(g_pt, "hello from server", 17) == 0);
    /* replay of the same record: sequence number has moved on */
    ZD_CHECK_ERR(ztls12_read(&g_conn, ZT12_A_SRV_APP, sizeof(ZT12_A_SRV_APP), g_pt, sizeof(g_pt), &type), ZD_EINVAL);
    ZD_CHECK_ERR(ztls12_write(&g_conn, (const uint8_t *)"x", 1, rec, 10), ZD_EOVERFLOW);
    ZD_CHECK_ERR(ztls12_write(&g_conn, rec, ZTLS12_MAX_PLAIN + 1, rec, sizeof(rec)), ZD_EINVAL);
}

static void test_full_handshake_rsa(void) {
    int r;
    ZD_CHECK(start(&g_conn2, ZT12_HOST, ZT12_NOW) > 0);
    r = feed_flight(&g_conn2, ZT12_B_FLIGHT, sizeof(ZT12_B_FLIGHT), NULL);
    ZD_CHECK(r == (int)sizeof(ZT12_B_CLIENT_OUT));
    ZD_CHECK(zd_memcmp(g_out, ZT12_B_CLIENT_OUT, sizeof(ZT12_B_CLIENT_OUT)) == 0);
    ZD_CHECK_OK(feed_flight(&g_conn2, ZT12_B_SERVER_FIN, sizeof(ZT12_B_SERVER_FIN), NULL));
    ZD_CHECK(ztls12_state(&g_conn2) == ZTLS12_CONNECTED);
}

/* A fresh connection to the flight that is only valid for ztls.test: the
 * ServerKeyExchange signature is checked against the leaf, so a flipped SKE
 * byte fails there. */
static void test_negative_bad_ske(void) {
    struct ztls12_conn *c = &g_conn2;
    uint32_t off = 0, k;
    ZD_CHECK(start(c, ZT12_HOST, ZT12_NOW) > 0);
    for (k = 0; k < 2; ++k) { /* SH, Certificate */
        uint32_t l = rec_len(ZT12_A_BADSKE + off);
        ZD_CHECK_OK(feed(c, ZT12_A_BADSKE + off, l));
        off += l;
    }
    ZD_CHECK_ERR(feed(c, ZT12_A_BADSKE + off, rec_len(ZT12_A_BADSKE + off)), ZD_EPERM);
    ZD_CHECK(ztls12_state(c) == ZTLS12_FAILED);
    ZD_CHECK_ERR(ztls12_client_hello(c, g_buf, sizeof(g_buf)), ZD_ESTATE);
}

/* A server Finished with a flipped byte fails the verify_data check. */
static void test_negative_bad_finished(void) {
    struct ztls12_conn *c = &g_conn2;
    ZD_CHECK(start(c, ZT12_HOST, ZT12_NOW) > 0);
    ZD_CHECK(feed_flight(c, ZT12_A_FLIGHT, sizeof(ZT12_A_FLIGHT), NULL) >= 0);
    ZD_CHECK_OK(feed(c, ZT12_A_BADFIN, 6));
    ZD_CHECK_ERR(feed(c, ZT12_A_BADFIN + 6, sizeof(ZT12_A_BADFIN) - 6), ZD_EPERM);
    ZD_CHECK(ztls12_state(c) == ZTLS12_FAILED);
}

/* RSA-suite ServerHello paired with an EC leaf (suite and key type disagree). */
static void test_negative_suite_mismatch(void) {
    struct ztls12_conn *c = &g_conn2;
    ZD_CHECK(start(c, ZT12_HOST, ZT12_NOW) > 0);
    ZD_CHECK_OK(feed(c, ZT12_B_MISMATCH, rec_len(ZT12_B_MISMATCH)));
    ZD_CHECK_ERR(feed(c, ZT12_B_MISMATCH + rec_len(ZT12_B_MISMATCH),
                      rec_len(ZT12_B_MISMATCH + rec_len(ZT12_B_MISMATCH))), ZD_EINVAL);
    ZD_CHECK(ztls12_state(c) == ZTLS12_FAILED);
}

/* Validity window (not_after 2029-01-01, not_before 2026-01-01). */
static void test_negative_validity(void) {
    struct ztls12_conn *c = &g_conn2;
    ZD_CHECK(start(c, ZT12_HOST, 1924992000u) > 0);
    ZD_CHECK_ERR(feed_flight(c, ZT12_A_FLIGHT, sizeof(ZT12_A_FLIGHT), NULL), ZD_EPERM);
    ZD_CHECK(start(c, ZT12_HOST, 1767225599u) > 0);
    ZD_CHECK_ERR(feed_flight(c, ZT12_A_FLIGHT, sizeof(ZT12_A_FLIGHT), NULL), ZD_EPERM);
}

/* Chain built for ztls.test, client asks for other.test. */
static void test_negative_hostname(void) {
    struct ztls12_conn *c = &g_conn2;
    ZD_CHECK(start(c, "other.test", ZT12_NOW) > 0);
    ZD_CHECK_ERR(feed_flight(c, ZT12_A_FLIGHT, sizeof(ZT12_A_FLIGHT), NULL), ZD_EPERM);
    ZD_CHECK(ztls12_state(c) == ZTLS12_FAILED);
}

/* Tampered ciphertext in the encrypted server Finished. */
static void test_negative_tampered_record(void) {
    struct ztls12_conn *c = &g_conn2;
    uint8_t rec[sizeof(ZT12_A_SERVER_FIN)];
    uint32_t tail = sizeof(ZT12_A_SERVER_FIN) - 6;
    zd_memcpy(rec, ZT12_A_SERVER_FIN, sizeof(rec));
    rec[6 + 5 + 8 + 2] ^= 1; /* ciphertext byte, not the explicit nonce */
    ZD_CHECK(start(c, ZT12_HOST, ZT12_NOW) > 0);
    ZD_CHECK(feed_flight(c, ZT12_A_FLIGHT, sizeof(ZT12_A_FLIGHT), NULL) >= 0);
    ZD_CHECK_OK(feed(c, rec, 6));
    ZD_CHECK_ERR(feed(c, rec + 6, tail), ZD_EPERM);
    ZD_CHECK(ztls12_state(c) == ZTLS12_FAILED);
}

/* Unknown suite in ServerHello. */
static void test_negative_unknown_suite(void) {
    struct ztls12_conn *c = &g_conn2;
    uint8_t rec[sizeof(ZT12_A_FLIGHT)];
    zd_memcpy(rec, ZT12_A_FLIGHT, sizeof(rec));
    rec[5 + 4 + 2 + 32 + 1] = 0xc0;
    rec[5 + 4 + 2 + 32 + 2] = 0x2c; /* TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384: not offered */
    ZD_CHECK(start(c, ZT12_HOST, ZT12_NOW) > 0);
    ZD_CHECK_ERR(feed(c, rec, rec_len(rec)), ZD_EINVAL);
    ZD_CHECK(ztls12_state(c) == ZTLS12_FAILED);
}

void zd_test_ztls12_suite(void) {
    test_client_hello_golden();
    test_client_hello_limits();
    test_full_handshake_ecdsa();
    test_app_data_ecdsa();
    test_full_handshake_rsa();
    test_negative_bad_ske();
    test_negative_bad_finished();
    test_negative_suite_mismatch();
    test_negative_validity();
    test_negative_hostname();
    test_negative_tampered_record();
    test_negative_unknown_suite();
}
