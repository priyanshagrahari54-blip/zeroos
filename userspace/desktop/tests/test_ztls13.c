/* TLS 1.3 client engine tests (ztls13).  The server flight in
 * test_ztls13_vec.h comes from tools/ztls13_vectors.py, an independent
 * reference built on python `cryptography`: fixed entropy, one certificate
 * chain, and byte-exact expected ClientHello and client Finished records. */

#include <zeroos/desktop/ztls13.h>
#include "test_harness.h"
#include "test_ztls13_vec.h"

static struct ztls13_conn g_conn;   /* ~45 KB: static, not stack */
static struct ztls13_conn g_conn2;
static uint8_t g_buf[1024];
static uint8_t g_pt[256];

static int start(struct ztls13_conn *c, const char *host) {
    int n;
    if (ztls13_client_init(c, host, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY) != 0)
        return -1;
    n = ztls13_client_hello(c, g_buf, sizeof(g_buf));
    return n;
}

static void test_client_hello_golden(void) {
    int n = start(&g_conn, ZT13_HOST);
    ZD_CHECK(n == 5 + (int)sizeof(ZT13_CLIENT_HELLO));
    ZD_CHECK(g_buf[0] == 0x16 && g_buf[1] == 3 && g_buf[2] == 1);
    ZD_CHECK(zd_memcmp(g_buf + 5, ZT13_CLIENT_HELLO, sizeof(ZT13_CLIENT_HELLO)) == 0);
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_WAIT_SH);
    /* a second ClientHello in the same state is refused */
    ZD_CHECK_ERR(ztls13_client_hello(&g_conn, g_buf, sizeof(g_buf)), ZD_ESTATE);
}

static void test_client_hello_limits(void) {
    struct ztls13_conn c;
    uint8_t small[64];
    ZD_CHECK_OK(ztls13_client_init(&c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK_ERR(ztls13_client_hello(&c, small, sizeof(small)), ZD_EOVERFLOW);
    ZD_CHECK(ztls13_state(&c) == ZTLS13_INIT);
    ZD_CHECK_ERR(ztls13_client_init(&c, "", ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY), ZD_EINVAL);
    ZD_CHECK_ERR(ztls13_client_init(&c, "ztls.test.", ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY), ZD_EINVAL);
    ZD_CHECK_ERR(ztls13_client_init(&c, NULL, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY), ZD_EINVAL);
    ZD_CHECK_ERR(ztls13_client_init(&c, ZT13_HOST, NULL, 0, ZT13_NOW, ZT13_ENTROPY), ZD_EINVAL);
}

static void test_record_framing(void) {
    /* a record needs its full body before it is reported */
    ZD_CHECK(ztls13_record_len(ZT13_SH_REC, 3) == 0);
    ZD_CHECK(ztls13_record_len(ZT13_SH_REC, 5) == 0);
    ZD_CHECK(ztls13_record_len(ZT13_SH_REC, (uint32_t)sizeof(ZT13_SH_REC) - 1) == 0);
    ZD_CHECK(ztls13_record_len(ZT13_SH_REC, (uint32_t)sizeof(ZT13_SH_REC)) == (int)sizeof(ZT13_SH_REC));
    ZD_CHECK(ztls13_record_len(ZT13_CCS_REC, 6) == 6);
    {
        static const uint8_t bad_type[5] = {0x99, 3, 3, 0, 1};
        static const uint8_t bad_len[5] = {0x16, 3, 3, 0, 0};
        ZD_CHECK(ztls13_record_len(bad_type, 5) == -ZD_EINVAL);
        ZD_CHECK(ztls13_record_len(bad_len, 5) == -ZD_EINVAL);
    }
}

static void test_full_handshake(void) {
    static uint8_t fin[64];
    int r;
    ZD_CHECK(start(&g_conn, ZT13_HOST) > 0);
    ZD_CHECK_OK(ztls13_handshake_record(&g_conn, ZT13_SH_REC, sizeof(ZT13_SH_REC), fin, sizeof(fin)));
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_WAIT_EE);
    ZD_CHECK_OK(ztls13_handshake_record(&g_conn, ZT13_CCS_REC, sizeof(ZT13_CCS_REC), fin, sizeof(fin)));
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_WAIT_EE);
    ZD_CHECK_OK(ztls13_handshake_record(&g_conn, ZT13_REC1, sizeof(ZT13_REC1), fin, sizeof(fin)));
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_WAIT_CV);
    r = ztls13_handshake_record(&g_conn, ZT13_REC2, sizeof(ZT13_REC2), fin, sizeof(fin));
    ZD_CHECK(r == (int)sizeof(ZT13_CLIENT_FIN_REC));
    ZD_CHECK(zd_memcmp(fin, ZT13_CLIENT_FIN_REC, sizeof(ZT13_CLIENT_FIN_REC)) == 0);
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_CONNECTED);
    /* no handshake input is accepted once connected */
    ZD_CHECK_ERR(ztls13_handshake_record(&g_conn, ZT13_REC2, sizeof(ZT13_REC2), fin, sizeof(fin)), ZD_ESTATE);
}

static void test_app_data(void) {
    uint8_t rec[256];
    uint8_t type = 0;
    int n;
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_CONNECTED);
    n = ztls13_write(&g_conn, (const uint8_t *)ZT13_CLIENT_APP_PT, ZT13_CLIENT_APP_LEN, rec, sizeof(rec));
    ZD_CHECK(n == (int)sizeof(ZT13_CLIENT_APP_REC));
    ZD_CHECK(zd_memcmp(rec, ZT13_CLIENT_APP_REC, sizeof(ZT13_CLIENT_APP_REC)) == 0);
    /* server record decrypts to the expected plaintext and inner type */
    n = ztls13_read(&g_conn, ZT13_SERVER_APP_REC, sizeof(ZT13_SERVER_APP_REC), g_pt, sizeof(g_pt), &type);
    ZD_CHECK(n == ZT13_SERVER_APP_LEN);
    ZD_CHECK(type == 23);
    ZD_CHECK(zd_memcmp(g_pt, ZT13_SERVER_APP_PT, ZT13_SERVER_APP_LEN) == 0);
    /* replaying the same record fails: the sequence number moved on */
    ZD_CHECK_ERR(ztls13_read(&g_conn, ZT13_SERVER_APP_REC, sizeof(ZT13_SERVER_APP_REC), g_pt, sizeof(g_pt), &type), ZD_EPERM);
    /* capacity checks */
    ZD_CHECK_ERR(ztls13_write(&g_conn, (const uint8_t *)"x", 1, rec, 10), ZD_EOVERFLOW);
    ZD_CHECK_ERR(ztls13_write(&g_conn, rec, ZTLS13_MAX_PLAIN + 1, rec, sizeof(rec)), ZD_EINVAL);
}

static void test_app_tampered(void) {
    uint8_t rec[sizeof(ZT13_SERVER_APP_REC)];
    uint8_t type = 0;
    zd_memcpy(rec, ZT13_SERVER_APP_REC, sizeof(rec));
    rec[12] ^= 0x40;
    /* connection state is still CONNECTED after a bad record */
    ZD_CHECK_ERR(ztls13_read(&g_conn, rec, sizeof(rec), g_pt, sizeof(g_pt), &type), ZD_EPERM);
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_CONNECTED);
}

/* Sets up a connection up to the point where the server flight starts. */
static void expect_fail_at_flight(const char *host, uint32_t now, const uint8_t *rec2,
                                  uint32_t rec2_len, int want) {
    static uint8_t fin[64];
    struct ztls13_conn *c = &g_conn2;
    int r;
    ZD_CHECK_OK(ztls13_client_init(c, host, ZT13_ROOT_DER, ZT13_ROOT_LEN, now, ZT13_ENTROPY));
    ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) > 0);
    ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_SH_REC, sizeof(ZT13_SH_REC), fin, sizeof(fin)));
    ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_CCS_REC, sizeof(ZT13_CCS_REC), fin, sizeof(fin)));
    ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_REC1, sizeof(ZT13_REC1), fin, sizeof(fin)));
    r = ztls13_handshake_record(c, rec2, rec2_len, fin, sizeof(fin));
    ZD_CHECK(r == want);
    ZD_CHECK(ztls13_state(c) == ZTLS13_FAILED);
    ZD_CHECK_ERR(ztls13_write(c, (const uint8_t *)"x", 1, fin, sizeof(fin)), ZD_ESTATE);
}

static void test_negative_chain_and_identity(void) {
    /* SNI other.test: the server flight decrypts (same transcript) but its
     * leaf is only valid for ztls.test, so CertificateVerify fails the name
     * check and the connection fails there */
    {
        static uint8_t fin[64];
        struct ztls13_conn *c = &g_conn2;
        ZD_CHECK_OK(ztls13_client_init(c, "other.test", ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
        ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) == (int)(5 + sizeof(ZT13_OTHER_CH)));
        ZD_CHECK(zd_memcmp(g_buf + 5, ZT13_OTHER_CH, sizeof(ZT13_OTHER_CH)) == 0);
        ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_SH_REC, sizeof(ZT13_SH_REC), fin, sizeof(fin)));
        ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_CCS_REC, sizeof(ZT13_CCS_REC), fin, sizeof(fin)));
        ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_OTHER_REC1, sizeof(ZT13_OTHER_REC1), fin, sizeof(fin)));
        ZD_CHECK_ERR(ztls13_handshake_record(c, ZT13_OTHER_REC2, sizeof(ZT13_OTHER_REC2), fin, sizeof(fin)), ZD_EPERM);
        ZD_CHECK(ztls13_state(c) == ZTLS13_FAILED);
    }
    /* validity window: certificate expires 2029-01-01, check in 2031 */
    expect_fail_at_flight(ZT13_HOST, 1924992000u, ZT13_REC2, sizeof(ZT13_REC2), -ZD_EPERM);
    /* before not_before (2026-01-01 = 1767225600) */
    expect_fail_at_flight(ZT13_HOST, 1767225599u, ZT13_REC2, sizeof(ZT13_REC2), -ZD_EPERM);
}

static void test_negative_signatures(void) {
    /* CertificateVerify with one flipped signature bit */
    expect_fail_at_flight(ZT13_HOST, ZT13_NOW, ZT13_REC2_BADSIG, sizeof(ZT13_REC2_BADSIG), -ZD_EPERM);
    /* server Finished MAC is wrong */
    expect_fail_at_flight(ZT13_HOST, ZT13_NOW, ZT13_REC2_BADFIN, sizeof(ZT13_REC2_BADFIN), -ZD_EPERM);
}

static void test_negative_tampered_record(void) {
    uint8_t rec[sizeof(ZT13_REC2)];
    zd_memcpy(rec, ZT13_REC2, sizeof(rec));
    rec[9] ^= 1; /* inside the AEAD ciphertext */
    expect_fail_at_flight(ZT13_HOST, ZT13_NOW, rec, sizeof(rec), -ZD_EPERM);
}

static void test_negative_server_hello(void) {
    uint8_t sh[sizeof(ZT13_SH_REC)];
    uint8_t out[64];
    struct ztls13_conn *c = &g_conn2;

    /* cipher suite 0x1302 (not offered) */
    zd_memcpy(sh, ZT13_SH_REC, sizeof(sh));
    sh[44] = 0x13;
    sh[45] = 0x02;
    ZD_CHECK_OK(ztls13_client_init(c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) > 0);
    ZD_CHECK_ERR(ztls13_handshake_record(c, sh, sizeof(sh), out, sizeof(out)), ZD_EINVAL);
    ZD_CHECK(ztls13_state(c) == ZTLS13_FAILED);

    /* HelloRetryRequest random (RFC 8446 4.1.3) is not supported */
    zd_memcpy(sh, ZT13_SH_REC, sizeof(sh));
    {
        /* RFC 8446 4.1.3 HelloRetryRequest random, all 32 bytes */
        static const uint8_t hrr[32] = {
            0xcf, 0x21, 0xad, 0x74, 0xe5, 0x9a, 0x61, 0x11, 0xbe, 0x1d, 0x8c, 0x02, 0x1e, 0x65, 0xb8, 0x91,
            0xc2, 0xa2, 0x11, 0x16, 0x7a, 0xbb, 0x8c, 0x5e, 0x07, 0x9e, 0x09, 0xe2, 0xc8, 0xa8, 0x33, 0x9c};
        zd_memcpy(sh + 11, hrr, 32);
    }
    ZD_CHECK_OK(ztls13_client_init(c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) > 0);
    ZD_CHECK_ERR(ztls13_handshake_record(c, sh, sizeof(sh), out, sizeof(out)), ZD_EINVAL);

    /* plaintext handshake that is not ServerHello, before ServerHello */
    {
        static const uint8_t fin_plain[9] = {0x16, 3, 3, 0, 4, 0x14, 0, 0, 0};
        ZD_CHECK_OK(ztls13_client_init(c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
        ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) > 0);
        ZD_CHECK_ERR(ztls13_handshake_record(c, fin_plain, sizeof(fin_plain), out, sizeof(out)), ZD_EINVAL);
    }

    /* a truncated ServerHello record is rejected by framing, not parsed */
    {
        ZD_CHECK_OK(ztls13_client_init(c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
        ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) > 0);
        ZD_CHECK_ERR(ztls13_handshake_record(c, ZT13_SH_REC, sizeof(ZT13_SH_REC) - 1, out, sizeof(out)), ZD_EINVAL);
    }
}

static void test_negative_states(void) {
    uint8_t out[64];
    struct ztls13_conn c;
    /* handshake input before the ClientHello was produced */
    ZD_CHECK_OK(ztls13_client_init(&c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK_ERR(ztls13_handshake_record(&c, ZT13_SH_REC, sizeof(ZT13_SH_REC), out, sizeof(out)), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_write(&c, (const uint8_t *)"x", 1, out, sizeof(out)), ZD_ESTATE);
    /* output capacity below the Finished record size */
    ZD_CHECK(ztls13_client_hello(&c, g_buf, sizeof(g_buf)) > 0);
    ZD_CHECK_ERR(ztls13_handshake_record(&c, ZT13_SH_REC, sizeof(ZT13_SH_REC), out, 16), ZD_EOVERFLOW);
    ZD_CHECK(ztls13_state(&c) == ZTLS13_WAIT_SH);
    ZD_CHECK(ztls13_state(NULL) == ZTLS13_FAILED);
    /* a bad CCS body */
    {
        static const uint8_t ccs_bad[6] = {0x14, 3, 3, 0, 1, 0x02};
        ZD_CHECK_ERR(ztls13_handshake_record(&c, ccs_bad, sizeof(ccs_bad), out, sizeof(out)), ZD_EINVAL);
    }
}

/* Same ClientHello, but the leaf is a P-256 key: CertificateVerify uses
 * ecdsa_secp256r1_sha256 and zx509 walks an ECDSA leaf under an RSA root. */
static int quic_start(struct ztls13_conn *c) {
    int n;
    ZD_CHECK_OK(ztls13_client_init(c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK_OK(ztls13_enable_quic(c));
    ZD_CHECK_OK(ztls13_set_quic_tp(c, ZT13_QTP_CLIENT, sizeof(ZT13_QTP_CLIENT)));
    n = ztls13_client_hello(c, g_buf, sizeof(g_buf));
    ZD_CHECK(n == (int)(5 + sizeof(ZT13_QUIC_CH)));
    ZD_CHECK(zd_memcmp(g_buf + 5, ZT13_QUIC_CH, sizeof(ZT13_QUIC_CH)) == 0);
    return 0;
}

static void test_quic_handshake(void) {
    static uint8_t cfin[64];
    uint8_t cs[32], ss[32], zero[32];
    const uint8_t *tp;
    uint32_t tp_len = 0;
    int r;
    zd_memset(zero, 0, sizeof(zero));
    /* QUIC must be enabled before the ClientHello, and record APIs refuse */
    ZD_CHECK_OK(ztls13_client_init(&g_conn, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK_ERR(ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_SH, sizeof(ZT13_QUIC_PT_SH), cfin, sizeof(cfin)), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_set_quic_tp(&g_conn, ZT13_QTP_CLIENT, sizeof(ZT13_QTP_CLIENT)), ZD_ESTATE);
    ZD_CHECK_OK(ztls13_enable_quic(&g_conn));
    ZD_CHECK_ERR(ztls13_enable_quic(&g_conn), ZD_ESTATE);
    /* a QUIC ClientHello without transport parameters is refused */
    ZD_CHECK_ERR(ztls13_client_hello(&g_conn, g_buf, sizeof(g_buf)), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_set_quic_tp(&g_conn, ZT13_QTP_CLIENT, 0), ZD_EINVAL);
    ZD_CHECK_OK(ztls13_set_quic_tp(&g_conn, ZT13_QTP_CLIENT, sizeof(ZT13_QTP_CLIENT)));
    ZD_CHECK(ztls13_client_hello(&g_conn, g_buf, sizeof(g_buf)) == (int)(5 + sizeof(ZT13_QUIC_CH)));
    ZD_CHECK(zd_memcmp(g_buf + 5, ZT13_QUIC_CH, sizeof(ZT13_QUIC_CH)) == 0);
    ZD_CHECK_ERR(ztls13_handshake_record(&g_conn, ZT13_SH_REC, sizeof(ZT13_SH_REC), cfin, sizeof(cfin)), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_app_secrets(&g_conn, cs, ss), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_hs_secrets(&g_conn, cs, ss), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_peer_quic_tp(&g_conn, &tp, &tp_len), ZD_ESTATE);
    /* ServerHello split across two CRYPTO deliveries: nothing is processed early */
    r = ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_SH, 10, cfin, sizeof(cfin));
    ZD_CHECK(r == 0 && ztls13_state(&g_conn) == ZTLS13_WAIT_SH);
    ZD_CHECK_OK(ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_SH + 10, sizeof(ZT13_QUIC_PT_SH) - 10, cfin, sizeof(cfin)));
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_WAIT_EE);
    /* handshake traffic secrets are exported and non-trivial */
    ZD_CHECK_OK(ztls13_hs_secrets(&g_conn, cs, ss));
    ZD_CHECK(zd_memcmp(cs, zero, 32) != 0 && zd_memcmp(ss, zero, 32) != 0 && zd_memcmp(cs, ss, 32) != 0);
    ZD_CHECK_ERR(ztls13_app_secrets(&g_conn, cs, ss), ZD_ESTATE);
    /* EncryptedExtensions (with transport parameters) + Certificate in one delivery */
    ZD_CHECK_OK(ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_EE_CERT, sizeof(ZT13_QUIC_PT_EE_CERT), cfin, sizeof(cfin)));
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_WAIT_CV);
    ZD_CHECK_OK(ztls13_peer_quic_tp(&g_conn, &tp, &tp_len));
    ZD_CHECK(tp_len == sizeof(ZT13_QTP_SERVER) && zd_memcmp(tp, ZT13_QTP_SERVER, tp_len) == 0);
    /* CertificateVerify, then server Finished: the client Finished comes back in plaintext */
    r = ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_CV, sizeof(ZT13_QUIC_PT_CV), cfin, sizeof(cfin));
    ZD_CHECK(r == 0 && ztls13_state(&g_conn) == ZTLS13_WAIT_FIN);
    r = ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_SFIN, sizeof(ZT13_QUIC_PT_SFIN), cfin, sizeof(cfin));
    ZD_CHECK(r == (int)sizeof(ZT13_QUIC_PT_CFIN));
    ZD_CHECK(zd_memcmp(cfin, ZT13_QUIC_PT_CFIN, sizeof(ZT13_QUIC_PT_CFIN)) == 0);
    ZD_CHECK(ztls13_state(&g_conn) == ZTLS13_CONNECTED);
    ZD_CHECK_OK(ztls13_app_secrets(&g_conn, cs, ss));
    ZD_CHECK(zd_memcmp(cs, zero, 32) != 0 && zd_memcmp(cs, ss, 32) != 0);
    ZD_CHECK_ERR(ztls13_hs_secrets(&g_conn, cs, ss), ZD_ESTATE);
    /* post-handshake: no more handshake bytes, no record API in QUIC mode */
    ZD_CHECK_ERR(ztls13_handshake_bytes(&g_conn, ZT13_QUIC_PT_SFIN, sizeof(ZT13_QUIC_PT_SFIN), cfin, sizeof(cfin)), ZD_ESTATE);
    ZD_CHECK_ERR(ztls13_write(&g_conn, (const uint8_t *)"x", 1, g_buf, sizeof(g_buf)), ZD_ESTATE);
}

static void test_quic_negative(void) {
    static uint8_t bad[sizeof(ZT13_QUIC_PT_CV)], cfin[64];
    uint32_t i;
    int r;
    /* EncryptedExtensions without quic_transport_parameters: refused in quic mode */
    ZD_CHECK_OK(quic_start(&g_conn2));
    ZD_CHECK_OK(ztls13_handshake_bytes(&g_conn2, ZT13_QUIC_PT_SH, sizeof(ZT13_QUIC_PT_SH), cfin, sizeof(cfin)));
    ZD_CHECK_ERR(ztls13_handshake_bytes(&g_conn2, ZT13_PT_EE_CERT, sizeof(ZT13_PT_EE_CERT), cfin, sizeof(cfin)), ZD_EINVAL);
    ZD_CHECK(ztls13_state(&g_conn2) == ZTLS13_FAILED);
    /* corrupted CertificateVerify signature must fail the connection */
    ZD_CHECK_OK(quic_start(&g_conn2));
    ZD_CHECK_OK(ztls13_handshake_bytes(&g_conn2, ZT13_QUIC_PT_SH, sizeof(ZT13_QUIC_PT_SH), cfin, sizeof(cfin)));
    ZD_CHECK_OK(ztls13_handshake_bytes(&g_conn2, ZT13_QUIC_PT_EE_CERT, sizeof(ZT13_QUIC_PT_EE_CERT), cfin, sizeof(cfin)));
    for (i = 0; i < sizeof(bad); ++i)
        bad[i] = ZT13_QUIC_PT_CV[i];
    bad[sizeof(bad) - 1] ^= 1;
    r = ztls13_handshake_bytes(&g_conn2, bad, sizeof(bad), cfin, sizeof(cfin));
    ZD_CHECK(r < 0);
    ZD_CHECK(ztls13_state(&g_conn2) == ZTLS13_FAILED);
    ZD_CHECK_ERR(ztls13_app_secrets(&g_conn2, g_pt, g_pt), ZD_ESTATE);
}

static void test_ec_leaf_handshake(void) {
    static uint8_t fin[64];
    struct ztls13_conn *c = &g_conn2;
    struct zx509_cert leaf;
    ZD_CHECK_OK(zx509_parse(&leaf, ZT13_EC_LEAF_DER, sizeof(ZT13_EC_LEAF_DER)));
    ZD_CHECK(leaf.key_is_ec == 1 && leaf.sig_is_ecdsa == 0);
    ZD_CHECK_OK(ztls13_client_init(c, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK(ztls13_client_hello(c, g_buf, sizeof(g_buf)) == (int)(5 + sizeof(ZT13_CLIENT_HELLO)));
    ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_SH_REC, sizeof(ZT13_SH_REC), fin, sizeof(fin)));
    ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_CCS_REC, sizeof(ZT13_CCS_REC), fin, sizeof(fin)));
    ZD_CHECK_OK(ztls13_handshake_record(c, ZT13_EC_REC1, sizeof(ZT13_EC_REC1), fin, sizeof(fin)));
    ZD_CHECK(ztls13_handshake_record(c, ZT13_EC_REC2, sizeof(ZT13_EC_REC2), fin, sizeof(fin)) == (int)sizeof(ZT13_CLIENT_FIN_REC));
    ZD_CHECK(ztls13_state(c) == ZTLS13_CONNECTED);
}

void zd_test_ztls13_suite(void) {
    zd_test_current = "ztls13";
    ZD_RUN(test_client_hello_golden);
    ZD_RUN(test_client_hello_limits);
    ZD_RUN(test_record_framing);
    ZD_RUN(test_full_handshake);
    ZD_RUN(test_app_data);
    ZD_RUN(test_app_tampered);
    ZD_RUN(test_negative_chain_and_identity);
    ZD_RUN(test_negative_signatures);
    ZD_RUN(test_negative_tampered_record);
    ZD_RUN(test_negative_server_hello);
    ZD_RUN(test_negative_states);
    ZD_RUN(test_ec_leaf_handshake);
    ZD_RUN(test_quic_handshake);
    ZD_RUN(test_quic_negative);
}
