/* Packet-number spaces, key lifecycle, short headers and the handshake-key
 * install (zquic_pkt).  The handshake runs over the QUIC-mode ztls13 vectors
 * from test_ztls13_vec.h, the same sequence as test_zquic_crypto.c, so the
 * Handshake and 1-RTT secrets come from a real handshake.  The RFC 9000
 * appendix A.2 packet-number example is checked directly. */

#include <zeroos/desktop/zquic_pkt.h>
#include <zeroos/desktop/zquic_crypto.h>
#include "test_harness.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "test_ztls13_vec.h"
#pragma GCC diagnostic pop

#define PT_LEN 20u
#define PKT_CAP 128u

static const uint8_t DCID[8] = {0x83, 0x94, 0xc8, 0xf0, 0x3e, 0x51, 0x57, 0x08};
static const uint8_t PT[PT_LEN] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};

static struct ztls13_conn g_hs; /* ~45 KB: static, not stack */
static struct zquic_crypto_rx g_rx_init;
static struct zquic_crypto_rx g_rx_hs;
static uint8_t g_scratch[ZQC_WINDOW];
static uint8_t g_fin[ZTLS13_FIN_MAX];
static uint8_t g_copy[PKT_CAP];
static uint8_t g_out[PKT_CAP];
static uint8_t g_pt[PKT_CAP];

/* Seals PT in space s with a short header; the packet number and encoding come
 * from zquic_kspace_next_pn().  Returns the packet length or a negative code. */
static int seal_short(struct zquic_kspace *s, uint8_t *out, size_t cap, uint64_t *pn_out) {
    uint8_t hdr[1 + sizeof(DCID)];
    uint64_t pn = 0;
    uint32_t pn_len = 0;
    int hl = zquic_short_hdr_put(hdr, sizeof(hdr), DCID, sizeof(DCID));
    int r;
    if (hl < 0)
        return hl;
    r = zquic_kspace_next_pn(s, &pn, &pn_len);
    if (r != 0)
        return r;
    if (pn_out)
        *pn_out = pn;
    return zquic_kspace_seal(s, hdr, (size_t)hl, pn, pn_len, PT, PT_LEN, out, cap);
}

/* Opens a copy of a sealed short-header packet of length len with rx. */
static int open_short(struct zquic_kspace *rx, const uint8_t *sealed, size_t len, uint64_t *pn) {
    size_t pn_off = 0, pt_len = 0;
    int r;
    zd_memcpy(g_copy, sealed, len);
    r = zquic_short_parse(g_copy, len, sizeof(DCID), &pn_off);
    if (r != 0)
        return r;
    return zquic_kspace_open(rx, g_copy, len, pn_off, pn, g_pt, sizeof(g_pt), &pt_len);
}

static void test_pn_len(void) {
    uint32_t n = 0;
    uint64_t pn = 0;
    struct zquic_kspace s;
    zquic_kspace_init(&s);
    ZD_CHECK_ERR(zquic_kspace_next_pn(&s, &pn, &n), ZD_ESTATE);
    ZD_CHECK_OK(zquic_kspace_install_initial(&s, DCID, sizeof(DCID), 1));
    /* RFC 9000 A.2: largest acked 0xa82f30ea, sending 0xa82f9b32 -> 2 bytes */
    s.next_tx = 0xa82f9b32ull;
    ZD_CHECK_OK(zquic_kspace_on_acked(&s, 0xa82f30eaull));
    ZD_CHECK_OK(zquic_kspace_next_pn(&s, &pn, &n));
    ZD_CHECK(pn == 0xa82f9b32ull && n == 2);
    /* gap 1 needs 1 byte; gap 256 needs 2 bytes */
    s.next_tx = 1;
    s.largest_acked = 0;
    ZD_CHECK_OK(zquic_kspace_next_pn(&s, &pn, &n));
    ZD_CHECK(n == 1);
    s.next_tx = 0x100;
    ZD_CHECK_OK(zquic_kspace_next_pn(&s, &pn, &n));
    ZD_CHECK(n == 2);
    /* a gap beyond 2^31 is refused */
    s.next_tx = (1ull << 32);
    ZD_CHECK_ERR(zquic_kspace_next_pn(&s, &pn, &n), ZD_EOVERFLOW);
    /* acking a packet we never sent is an error */
    ZD_CHECK_ERR(zquic_kspace_on_acked(&s, s.next_tx), ZD_EINVAL);
    ZD_CHECK_ERR(zquic_kspace_next_pn(NULL, &pn, &n), ZD_EINVAL);
}

static void test_lifecycle(void) {
    static const uint8_t sec[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                    17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
    struct zquic_kspace s;
    uint8_t hdr[1 + sizeof(DCID)];
    int n;
    zquic_kspace_init(&s);
    /* no keys: nothing can be sealed */
    ZD_CHECK(seal_short(&s, g_out, sizeof(g_out), NULL) == -ZD_ESTATE);
    ZD_CHECK_OK(zquic_kspace_install(&s, sec, sec));
    ZD_CHECK_ERR(zquic_kspace_install(&s, sec, sec), ZD_ESTATE);
    /* a packet number other than next_tx is refused and sends nothing */
    hdr[0] = 0x40;
    zd_memcpy(hdr + 1, DCID, sizeof(DCID));
    ZD_CHECK_ERR(zquic_kspace_seal(&s, hdr, sizeof(hdr), 5, 1, PT, PT_LEN, g_out, sizeof(g_out)), ZD_EINVAL);
    ZD_CHECK(s.next_tx == 0);
    /* discard: keys are gone and the space cannot be used or reinstalled */
    ZD_CHECK_OK(zquic_kspace_discard(&s));
    ZD_CHECK(s.have_keys == 0);
    ZD_CHECK(seal_short(&s, g_out, sizeof(g_out), NULL) == -ZD_ESTATE);
    ZD_CHECK_ERR(zquic_kspace_install(&s, sec, sec), ZD_ESTATE);
    ZD_CHECK_ERR(zquic_kspace_install_initial(&s, DCID, sizeof(DCID), 1), ZD_ESTATE);
    /* short-header build and parse */
    ZD_CHECK_ERR(zquic_short_hdr_put(g_out, 4, DCID, sizeof(DCID)), ZD_EOVERFLOW);
    ZD_CHECK(zquic_short_hdr_put(g_out, sizeof(g_out), DCID, sizeof(DCID)) == 9 && g_out[0] == 0x40);
    {
        size_t pn_off = 0;
        n = zquic_short_parse(g_out, 9 + 4 + 16 - 1, sizeof(DCID), &pn_off);
        ZD_CHECK(n == -ZD_EINVAL);
        n = zquic_short_parse(g_out, 9 + 4 + 16, sizeof(DCID), &pn_off);
        ZD_CHECK(n == 0 && pn_off == 9);
        g_out[0] = 0x80; /* long form */
        ZD_CHECK(zquic_short_parse(g_out, 9 + 4 + 16, sizeof(DCID), &pn_off) == -ZD_EINVAL);
    }
}

static void test_loopback_and_rejects(void) {
    static const uint8_t sec[32] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 9, 8, 7, 6, 5, 4,
                                    3, 2, 1, 0, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 9, 8};
    static const uint8_t other[32] = {1};
    struct zquic_kspace tx, rx, wrong;
    uint64_t pn = 0;
    int len;
    zquic_kspace_init(&tx);
    zquic_kspace_init(&rx);
    zquic_kspace_init(&wrong);
    ZD_CHECK_OK(zquic_kspace_install(&tx, sec, other));
    ZD_CHECK_OK(zquic_kspace_install(&rx, other, sec)); /* peer: tx other, rx sec */
    ZD_CHECK_OK(zquic_kspace_install(&wrong, sec, other)); /* rx is other */
    len = seal_short(&tx, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0 && pn == 0 && tx.next_tx == 1);
    ZD_CHECK(g_out[0] & 0x40 && !(g_out[0] & 0x80));
    /* peer with the matching keys opens it */
    ZD_CHECK(open_short(&rx, g_out, (size_t)len, &pn) == 0);
    ZD_CHECK(pn == 0 && rx.largest_rx == 0 && zd_memcmp(g_pt, PT, PT_LEN) == 0);
    /* the other direction's keys cannot authenticate it: no state changes */
    ZD_CHECK(open_short(&wrong, g_out, (size_t)len, &pn) == -ZD_EPERM);
    ZD_CHECK(wrong.have_rx == 0);
    /* a tampered byte in the ciphertext fails authentication */
    g_out[len - 1] ^= 1;
    ZD_CHECK(open_short(&rx, g_out, (size_t)len, &pn) == -ZD_EPERM);
    g_out[len - 1] ^= 1;
    /* reserved bit (0x08) set in the protected first byte: rejected after decrypt */
    {
        uint8_t hdr[1 + sizeof(DCID)];
        uint64_t p2 = 0;
        uint32_t pl = 0;
        int hl = zquic_short_hdr_put(hdr, sizeof(hdr), DCID, sizeof(DCID));
        hdr[0] |= 0x08;
        ZD_CHECK_OK(zquic_kspace_next_pn(&tx, &p2, &pl));
        len = zquic_kspace_seal(&tx, hdr, (size_t)hl, p2, pl, PT, PT_LEN, g_out, sizeof(g_out));
        ZD_CHECK(len > 0);
        ZD_CHECK(open_short(&rx, g_out, (size_t)len, &pn) == -ZD_EINVAL);
        ZD_CHECK(rx.largest_rx == 0 && rx.rx_win == 1);
    }
    /* key phase bit (0x04) set: key update is not supported */
    {
        uint8_t hdr[1 + sizeof(DCID)];
        uint64_t p2 = 0;
        uint32_t pl = 0;
        int hl = zquic_short_hdr_put(hdr, sizeof(hdr), DCID, sizeof(DCID));
        hdr[0] |= 0x04;
        ZD_CHECK_OK(zquic_kspace_next_pn(&tx, &p2, &pl));
        len = zquic_kspace_seal(&tx, hdr, (size_t)hl, p2, pl, PT, PT_LEN, g_out, sizeof(g_out));
        ZD_CHECK(len > 0);
        ZD_CHECK(open_short(&rx, g_out, (size_t)len, &pn) == -ZD_EINVAL);
    }
    /* a buffer too small for the plaintext */
    len = seal_short(&tx, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0);
    zd_memcpy(g_copy, g_out, (size_t)len);
    {
        size_t pn_off = 0, pt_len = 0;
        ZD_CHECK_OK(zquic_short_parse(g_copy, (size_t)len, sizeof(DCID), &pn_off));
        ZD_CHECK(zquic_kspace_open(&rx, g_copy, (size_t)len, pn_off, &pn, g_pt, 4, &pt_len) == -ZD_EOVERFLOW);
    }
}

static void test_replay_window(void) {
    static const uint8_t sec[32] = {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
                                    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4};
    static const uint8_t other[32] = {5};
    struct zquic_kspace tx, rx;
    static uint8_t p0[PKT_CAP], p10[PKT_CAP], p70[PKT_CAP];
    int len0 = 0, len10 = 0, len70 = 0;
    uint64_t i, pn = 0;
    zquic_kspace_init(&tx);
    zquic_kspace_init(&rx);
    ZD_CHECK_OK(zquic_kspace_install(&tx, sec, other));
    ZD_CHECK_OK(zquic_kspace_install(&rx, other, sec));
    /* seal packets 0..70 in order and keep copies of 0, 10 and 70 */
    for (i = 0; i <= 70; ++i) {
        int len = seal_short(&tx, g_out, sizeof(g_out), &pn);
        ZD_CHECK(len > 0 && pn == i);
        if (i == 0) { zd_memcpy(p0, g_out, (size_t)len); len0 = len; }
        if (i == 10) { zd_memcpy(p10, g_out, (size_t)len); len10 = len; }
        if (i == 70) { zd_memcpy(p70, g_out, (size_t)len); len70 = len; }
    }
    ZD_CHECK(len0 > 0 && len10 > 0 && len70 > 0);
    /* 70 first, then an unseen 10 (inside the window), its duplicate, and 0
     * (64 or more behind the largest, so too old) */
    ZD_CHECK(open_short(&rx, p70, (size_t)len70, &pn) == 0 && pn == 70);
    ZD_CHECK(open_short(&rx, p10, (size_t)len10, &pn) == 0 && pn == 10);
    ZD_CHECK(open_short(&rx, p10, (size_t)len10, &pn) == 1);
    ZD_CHECK(open_short(&rx, p0, (size_t)len0, &pn) == 1);
    ZD_CHECK(rx.largest_rx == 70);
}

static void test_initial_loopback(void) {
    struct zquic_kspace c, s;
    uint64_t pn = 0;
    int len;
    zquic_kspace_init(&c);
    zquic_kspace_init(&s);
    ZD_CHECK_OK(zquic_kspace_install_initial(&c, DCID, sizeof(DCID), 1));
    ZD_CHECK_OK(zquic_kspace_install_initial(&s, DCID, sizeof(DCID), 0));
    len = seal_short(&c, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0);
    /* the server's Initial rx is the client's Initial tx */
    ZD_CHECK(open_short(&s, g_out, (size_t)len, &pn) == 0 && pn == 0);
    /* a server Initial does not open with the server's own tx keys */
    len = seal_short(&s, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0);
    ZD_CHECK(open_short(&s, g_out, (size_t)len, &pn) == -ZD_EPERM);
}

static void test_ack_tracking(void) {
    static const uint8_t sec[32] = {0};
    struct zquic_kspace s;
    uint64_t pn = 0;
    int i;
    zquic_kspace_init(&s);
    ZD_CHECK_OK(zquic_kspace_install(&s, sec, sec));
    for (i = 0; i < 3; ++i)
        ZD_CHECK(seal_short(&s, g_out, sizeof(g_out), &pn) > 0 && pn == (uint64_t)i);
    ZD_CHECK_OK(zquic_kspace_on_acked(&s, 2));
    ZD_CHECK_OK(zquic_kspace_on_acked(&s, 1)); /* older ack does not lower it */
    ZD_CHECK(s.have_acked && s.largest_acked == 2);
}

/* Drives the QUIC-mode client handshake to CONNECTED.  The Handshake secrets
 * are installed as soon as ServerHello is processed, which is the earliest
 * they are available, and they are checked against both peers.  The 1-RTT
 * secrets are only available once the handshake is complete. */
static void test_handshake_keys(void) {
    struct zquic_kspace hs_c, hs_s, hs_wrong, app_c, app_s;
    uint64_t hs_off = 0, pn = 0;
    size_t fin_len = 0;
    int len;

    zquic_crypto_rx_init(&g_rx_init);
    zquic_crypto_rx_init(&g_rx_hs);
    ZD_CHECK_OK(ztls13_client_init(&g_hs, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK_OK(ztls13_enable_quic(&g_hs));
    ZD_CHECK_OK(ztls13_set_quic_tp(&g_hs, ZT13_QTP_CLIENT, sizeof(ZT13_QTP_CLIENT)));
    ZD_CHECK(ztls13_client_hello(&g_hs, g_scratch, sizeof(g_scratch)) == (int)(5 + sizeof(ZT13_QUIC_CH)));

    /* app secrets are not available before the handshake completes */
    zquic_kspace_init(&app_c);
    ZD_CHECK_ERR(zquic_kspace_install_app(&app_c, &g_hs, 1), ZD_ESTATE);

    ZD_CHECK_OK(zquic_crypto_rx_insert(&g_rx_init, 10, ZT13_QUIC_PT_SH + 10, sizeof(ZT13_QUIC_PT_SH) - 10));
    ZD_CHECK_OK(zquic_crypto_pump(&g_rx_init, &g_hs, g_scratch, sizeof(g_scratch), g_fin, sizeof(g_fin), &fin_len));
    ZD_CHECK_OK(zquic_crypto_rx_insert(&g_rx_init, 0, ZT13_QUIC_PT_SH, 10));
    ZD_CHECK_OK(zquic_crypto_pump(&g_rx_init, &g_hs, g_scratch, sizeof(g_scratch), g_fin, sizeof(g_fin), &fin_len));
    ZD_CHECK(ztls13_state(&g_hs) == ZTLS13_WAIT_EE);

    /* Handshake keys from ServerHello: client and server views agree */
    zquic_kspace_init(&hs_c);
    zquic_kspace_init(&hs_s);
    zquic_kspace_init(&hs_wrong);
    ZD_CHECK_OK(zquic_kspace_install_hs(&hs_c, &g_hs, 1));
    ZD_CHECK_OK(zquic_kspace_install_hs(&hs_s, &g_hs, 0));
    ZD_CHECK_ERR(zquic_kspace_install_hs(&hs_c, &g_hs, 1), ZD_ESTATE);
    ZD_CHECK(zd_memcmp(&hs_c.tx, &hs_s.rx, sizeof(hs_c.tx)) == 0);
    /* a client packet opens at the server, and the server's own tx does not
     * open at the client's own rx (keys are direction-separated) */
    len = seal_short(&hs_c, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0 && open_short(&hs_s, g_out, (size_t)len, &pn) == 0 && pn == 0);
    len = seal_short(&hs_s, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0 && open_short(&hs_c, g_out, (size_t)len, &pn) == 0);
    ZD_CHECK(open_short(&hs_c, g_out, (size_t)len, &pn) == 1); /* duplicate */
    /* a space holding the client's own rx keys cannot open client packets */
    zquic_kspace_init(&hs_wrong);
    ZD_CHECK_OK(zquic_kspace_install_hs(&hs_wrong, &g_hs, 1));
    len = seal_short(&hs_c, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0 && open_short(&hs_wrong, g_out, (size_t)len, &pn) == -ZD_EPERM);

    /* finish the handshake: server CV, then server Finished */
    ZD_CHECK_OK(zquic_crypto_rx_insert(&g_rx_hs, 0, ZT13_QUIC_PT_EE_CERT, sizeof(ZT13_QUIC_PT_EE_CERT)));
    ZD_CHECK_OK(zquic_crypto_pump(&g_rx_hs, &g_hs, g_scratch, sizeof(g_scratch), g_fin, sizeof(g_fin), &fin_len));
    hs_off = sizeof(ZT13_QUIC_PT_EE_CERT);
    ZD_CHECK_OK(zquic_crypto_rx_insert(&g_rx_hs, hs_off, ZT13_QUIC_PT_CV, sizeof(ZT13_QUIC_PT_CV)));
    ZD_CHECK_OK(zquic_crypto_pump(&g_rx_hs, &g_hs, g_scratch, sizeof(g_scratch), g_fin, sizeof(g_fin), &fin_len));
    hs_off += sizeof(ZT13_QUIC_PT_CV);
    ZD_CHECK_OK(zquic_crypto_rx_insert(&g_rx_hs, hs_off, ZT13_QUIC_PT_SFIN, sizeof(ZT13_QUIC_PT_SFIN)));
    ZD_CHECK_OK(zquic_crypto_pump(&g_rx_hs, &g_hs, g_scratch, sizeof(g_scratch), g_fin, sizeof(g_fin), &fin_len));
    ZD_CHECK(ztls13_state(&g_hs) == ZTLS13_CONNECTED && fin_len == sizeof(ZT13_QUIC_PT_CFIN));

    /* after CONNECTED: handshake secrets are gone, 1-RTT secrets are present */
    zquic_kspace_init(&hs_wrong);
    ZD_CHECK_ERR(zquic_kspace_install_hs(&hs_wrong, &g_hs, 1), ZD_ESTATE);
    zquic_kspace_init(&app_c);
    zquic_kspace_init(&app_s);
    ZD_CHECK_OK(zquic_kspace_install_app(&app_c, &g_hs, 1));
    ZD_CHECK_OK(zquic_kspace_install_app(&app_s, &g_hs, 0));
    len = seal_short(&app_c, g_out, sizeof(g_out), &pn);
    ZD_CHECK(len > 0 && open_short(&app_s, g_out, (size_t)len, &pn) == 0);
    /* 1-RTT packets do not open under handshake keys */
    ZD_CHECK(open_short(&hs_s, g_out, (size_t)len, &pn) == -ZD_EPERM);

    /* discarding the Handshake keys after the handshake (RFC 9001 4.9.2) */
    ZD_CHECK_OK(zquic_kspace_discard(&hs_c));
    ZD_CHECK(seal_short(&hs_c, g_out, sizeof(g_out), &pn) == -ZD_ESTATE);
}

void zd_test_zquic_pkt_suite(void) {
    ZD_RUN(test_pn_len);
    ZD_RUN(test_lifecycle);
    ZD_RUN(test_loopback_and_rejects);
    ZD_RUN(test_replay_window);
    ZD_RUN(test_initial_loopback);
    ZD_RUN(test_ack_tracking);
    ZD_RUN(test_handshake_keys);
}
