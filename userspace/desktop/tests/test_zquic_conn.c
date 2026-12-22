/* QUIC client connection (zquic_conn) against a scripted server.  The server
 * side is built here from the same keys a real server would hold: Initial
 * keys from the original DCID, Handshake and 1-RTT keys from the TLS secrets
 * (zquic_kspace_install_hs/app with client = 0).  The handshake messages are
 * the QUIC-mode ztls13 vectors (test_ztls13_vec.h).  The stream and loss
 * checks follow the RFC 9000 and RFC 9002 rules the module claims to follow. */

#include <zeroos/desktop/zquic_conn.h>
#include "test_harness.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "test_ztls13_vec.h"
#pragma GCC diagnostic pop

static const uint8_t ORIG[8] = {0x83, 0x94, 0xc8, 0xf0, 0x3e, 0x51, 0x57, 0x08};
static const uint8_t CLI_CID[8] = {0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8};
static const uint8_t SRV_CID[8] = {0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8};

static struct ztls13_conn g_tls;     /* ~45 KB: static */
static struct zquic_conn g_c;        /* static: holds self-pointers */
static struct zquic_kspace srv_init, srv_hs, srv_app;
static uint8_t g_dgram[ZQC_DGRAM_MAX * 2];
static uint8_t g_pkt[ZQC_DGRAM_MAX * 2];
static uint8_t g_out[ZQC_DGRAM_MAX * 2];

/* Writes one frame into buf at *pos; returns 0 or -1. */
static int put_frame(uint8_t *buf, size_t cap, size_t *pos, const struct zquic_frame *f) {
    int w = zquic_frame_write(buf + *pos, cap - *pos, f);
    if (w <= 0)
        return -1;
    *pos += (size_t)w;
    return 0;
}

/* Seals payload as one long-header packet (Initial = 0, Handshake = 2) from
 * the server to the client, appended at out[*pos]. */
static int srv_long(struct zquic_kspace *ks, uint8_t type, const uint8_t *pl, size_t plen,
                    uint8_t *out, size_t cap, size_t *pos) {
    uint64_t pn = 0;
    uint32_t pn_len = 0;
    uint8_t hdr[64];
    uint8_t body[ZQC_DGRAM_MAX];
    size_t hp = 0, bl = plen;
    int r, sealed;
    if (zquic_kspace_next_pn(ks, &pn, &pn_len) != 0)
        return -1;
    if (pn_len + bl < 4) {
        zd_memset(body, 0, sizeof(body));
        zd_memcpy(body, pl, plen);
        bl = 4 - pn_len;
        pl = body;
    }
    hdr[hp++] = (uint8_t)(0xc0 | ((uint32_t)type << 4));
    hdr[hp++] = 0; hdr[hp++] = 0; hdr[hp++] = 0; hdr[hp++] = 1;
    hdr[hp++] = (uint8_t)sizeof(CLI_CID);
    zd_memcpy(hdr + hp, CLI_CID, sizeof(CLI_CID));
    hp += sizeof(CLI_CID);
    hdr[hp++] = (uint8_t)sizeof(SRV_CID);
    zd_memcpy(hdr + hp, SRV_CID, sizeof(SRV_CID));
    hp += sizeof(SRV_CID);
    if (type == 0)
        hdr[hp++] = 0; /* token */
    r = zquic_varint_put(hdr + hp, sizeof(hdr) - hp, pn_len + bl + ZQUIC_TAG_LEN);
    if (r < 0)
        return -1;
    hp += (size_t)r;
    sealed = zquic_kspace_seal(ks, hdr, hp, pn, pn_len, pl, bl, out + *pos, cap - *pos);
    if (sealed < 0)
        return -1;
    *pos += (size_t)sealed;
    return 0;
}

/* Seals payload as one short-header (1-RTT) packet to the client. */
static int srv_short(struct zquic_kspace *ks, const uint8_t *pl, size_t plen, uint8_t *out,
                     size_t cap, size_t *pos) {
    uint64_t pn = 0;
    uint32_t pn_len = 0;
    uint8_t hdr[1 + sizeof(CLI_CID)];
    uint8_t body[ZQC_DGRAM_MAX];
    size_t bl = plen;
    int sealed;
    if (zquic_kspace_next_pn(ks, &pn, &pn_len) != 0)
        return -1;
    if (pn_len + bl < 4) {
        zd_memset(body, 0, sizeof(body));
        zd_memcpy(body, pl, plen);
        bl = 4 - pn_len;
        pl = body;
    }
    hdr[0] = 0x40;
    zd_memcpy(hdr + 1, CLI_CID, sizeof(CLI_CID));
    sealed = zquic_kspace_seal(ks, hdr, sizeof(hdr), pn, pn_len, pl, bl, out + *pos, cap - *pos);
    if (sealed < 0)
        return -1;
    *pos += (size_t)sealed;
    return 0;
}

/* Opens the packet at buf (in place) with ks.  Returns 0 and sets pn and the
 * plaintext length; negative on failure. */
static int open_long(struct zquic_kspace *ks, uint8_t *buf, size_t len, uint8_t *pt, size_t *pt_len,
                     uint64_t *pn, size_t *consumed, uint8_t *type) {
    size_t pn_off = 0, pkt_len = 0;
    int r = zquic_parse_long(buf, len, type, &pn_off, &pkt_len);
    if (r != 1)
        return -1;
    r = zquic_kspace_open(ks, buf, pkt_len, pn_off, pn, pt, ZQC_DGRAM_MAX, pt_len);
    if (r != 0)
        return -1;
    *consumed = pkt_len;
    return 0;
}

static int open_short(struct zquic_kspace *ks, uint8_t *buf, size_t len, uint8_t *pt, size_t *pt_len,
                      uint64_t *pn) {
    size_t pn_off = 0;
    if (zquic_short_parse(buf, len, sizeof(CLI_CID), &pn_off) != 0)
        return -1;
    return zquic_kspace_open(ks, buf, len, pn_off, pn, pt, ZQC_DGRAM_MAX, pt_len) == 0 ? 0 : -1;
}

/* Finds the first STREAM frame for stream id in pt. */
static int find_stream(const uint8_t *pt, size_t pt_len, uint64_t id, struct zquic_frame *out) {
    size_t pos = 0;
    while (pos < pt_len) {
        struct zquic_frame f;
        int n = zquic_frame_parse(pt + pos, pt_len - pos, &f);
        if (n <= 0)
            return 0;
        if (f.type == ZQF_STREAM && f.u.stream.stream == id) {
            *out = f;
            return 1;
        }
        pos += (size_t)n;
    }
    return 0;
}

/* Finds the first frame of type want in pt; returns its length or 0. */
static int find_frame(const uint8_t *pt, size_t pt_len, uint64_t want, struct zquic_frame *out) {
    size_t pos = 0;
    while (pos < pt_len) {
        struct zquic_frame f;
        int n = zquic_frame_parse(pt + pos, pt_len - pos, &f);
        if (n <= 0)
            return 0;
        if (f.type == want) {
            *out = f;
            return 1;
        }
        pos += (size_t)n;
    }
    return 0;
}

static void start_client(void) {
    ZD_CHECK_OK(ztls13_client_init(&g_tls, ZT13_HOST, ZT13_ROOT_DER, ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    ZD_CHECK_OK(zqc_start(&g_c, &g_tls, ORIG, sizeof(ORIG), CLI_CID, sizeof(CLI_CID), ZT13_QTP_CLIENT,
                          sizeof(ZT13_QTP_CLIENT)));
}

static void test_start_and_initial(void) {
    size_t n = 0;
    uint8_t type = 0;
    uint8_t pt[ZQC_DGRAM_MAX];
    size_t pt_len = 0, consumed = 0;
    uint64_t pn = 0;
    struct zquic_frame f;
    struct zquic_kspace tmp;
    static struct ztls13_conn bad_tls;
    zquic_kspace_init(&tmp);
    ZD_CHECK_ERR(zqc_start(&g_c, &bad_tls, ORIG, 0, CLI_CID, sizeof(CLI_CID), NULL, 0), ZD_EINVAL);
    start_client();
    ZD_CHECK(zqc_state(&g_c) == ZQC_HANDSHAKE);
    ZD_CHECK_OK(zquic_kspace_install_initial(&srv_init, ORIG, sizeof(ORIG), 0));
    ZD_CHECK_OK(zqc_send(&g_c, 1000, g_out, sizeof(g_out), &n));
    /* the first datagram is a client Initial padded to 1200 bytes, with the
     * ClientHello in CRYPTO at offset 0 */
    ZD_CHECK(n >= ZQC_INITIAL_MIN && n <= ZQC_DGRAM_MAX);
    zd_memcpy(g_pkt, g_out, n);
    ZD_CHECK(open_long(&srv_init, g_pkt, n, pt, &pt_len, &pn, &consumed, &type) == 0);
    ZD_CHECK(type == 0 && pn == 0);
    ZD_CHECK(find_frame(pt, pt_len, ZQF_CRYPTO, &f));
    ZD_CHECK(f.u.crypto.offset == 0 && f.u.crypto.len == sizeof(ZT13_QUIC_CH));
    ZD_CHECK(zd_memcmp(f.u.crypto.data, ZT13_QUIC_CH, sizeof(ZT13_QUIC_CH)) == 0);
    /* the rest of the datagram is padding only */
    ZD_CHECK(consumed == n);
    /* nothing else to send until the server speaks */
    ZD_CHECK_OK(zqc_send(&g_c, 1000, g_out, sizeof(g_out), &n));
    ZD_CHECK(n == 0);
}

/* ServerHello (Initial), then the server's Handshake flight (EE+Cert, CV,
 * Finished), installs the keys as the handshake progresses. */
static void test_server_handshake(void) {
    size_t pos = 0, pl;
    uint8_t *p = g_dgram;
    /* ServerHello in an Initial packet, as a CRYPTO frame at offset 0 */
    {
        struct zquic_frame f;
        uint8_t body[ZQC_DGRAM_MAX];
        size_t bp = 0;
        f.type = ZQF_CRYPTO;
        f.u.crypto.offset = 0;
        f.u.crypto.data = ZT13_QUIC_PT_SH;
        f.u.crypto.len = sizeof(ZT13_QUIC_PT_SH);
        ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
        ZD_CHECK_OK(srv_long(&srv_init, 0, body, bp, p, sizeof(g_dgram), &pos));
    }
    ZD_CHECK_OK(zqc_recv(&g_c, 2000, p, pos));
    ZD_CHECK(ztls13_state(&g_tls) == ZTLS13_WAIT_EE);
    ZD_CHECK(g_c.hs_installed == 1 && g_c.server_cid_known == 1);
    ZD_CHECK(g_c.dcid_len == sizeof(SRV_CID) && zd_memcmp(g_c.dcid, SRV_CID, sizeof(SRV_CID)) == 0);
    /* the server's Handshake keys are the other half of the same secrets */
    ZD_CHECK_OK(zquic_kspace_install_hs(&srv_hs, &g_tls, 0));

    /* EncryptedExtensions+Certificate, CertificateVerify, server Finished,
     * in three Handshake packets coalesced into one datagram */
    pos = 0;
    pl = sizeof(ZT13_QUIC_PT_EE_CERT);
    {
        struct zquic_frame f;
        uint8_t body[ZQC_DGRAM_MAX];
        size_t bp = 0;
        f.type = ZQF_CRYPTO;
        f.u.crypto.offset = 0;
        f.u.crypto.data = ZT13_QUIC_PT_EE_CERT;
        f.u.crypto.len = pl;
        ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
        ZD_CHECK_OK(srv_long(&srv_hs, 2, body, bp, p, sizeof(g_dgram), &pos));
        bp = 0;
        f.u.crypto.offset = pl;
        f.u.crypto.data = ZT13_QUIC_PT_CV;
        f.u.crypto.len = sizeof(ZT13_QUIC_PT_CV);
        ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
        ZD_CHECK_OK(srv_long(&srv_hs, 2, body, bp, p, sizeof(g_dgram), &pos));
        bp = 0;
        f.u.crypto.offset = pl + sizeof(ZT13_QUIC_PT_CV);
        f.u.crypto.data = ZT13_QUIC_PT_SFIN;
        f.u.crypto.len = sizeof(ZT13_QUIC_PT_SFIN);
        ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
        ZD_CHECK_OK(srv_long(&srv_hs, 2, body, bp, p, sizeof(g_dgram), &pos));
    }
    ZD_CHECK_OK(zqc_recv(&g_c, 3000, p, pos));
    ZD_CHECK(ztls13_state(&g_tls) == ZTLS13_CONNECTED);
    ZD_CHECK(zqc_state(&g_c) == ZQC_ESTABLISHED && g_c.app_installed == 1);
}

/* Client Finished goes out in a Handshake packet; sending it discards the
 * Initial keys (RFC 9001 4.9.1). */
static void test_client_finished(void) {
    size_t n = 0, consumed = 0;
    uint8_t type = 0;
    uint8_t pt[ZQC_DGRAM_MAX];
    size_t pt_len = 0;
    uint64_t pn = 0;
    struct zquic_frame f;
    ZD_CHECK_OK(zqc_send(&g_c, 4000, g_out, sizeof(g_out), &n));
    ZD_CHECK(n > 0);
    /* the datagram: an Initial ACK, then the Handshake packet with Finished */
    zd_memcpy(g_pkt, g_out, n);
    ZD_CHECK(open_long(&srv_init, g_pkt, n, pt, &pt_len, &pn, &consumed, &type) == 0);
    ZD_CHECK(type == 0 && find_frame(pt, pt_len, ZQF_ACK, &f));
    ZD_CHECK(g_c.lv[0].ks.have_keys == 0); /* sent a Handshake packet: Initial keys gone */
    {
        size_t off = consumed;
        ZD_CHECK(open_long(&srv_hs, g_pkt + off, n - off, pt, &pt_len, &pn, &consumed, &type) == 0);
        ZD_CHECK(type == 2 && find_frame(pt, pt_len, ZQF_CRYPTO, &f));
        ZD_CHECK(f.u.crypto.offset == 0 && f.u.crypto.len == sizeof(ZT13_QUIC_PT_CFIN));
        ZD_CHECK(zd_memcmp(f.u.crypto.data, ZT13_QUIC_PT_CFIN, sizeof(ZT13_QUIC_PT_CFIN)) == 0);
    }
    /* ack-eliciting packets were all sent: nothing more at this moment */
    ZD_CHECK_OK(zqc_send(&g_c, 4000, g_out, sizeof(g_out), &n));
    ZD_CHECK(n == 0);
}

static void test_app_streams_and_flow_control(void) {
    static const uint8_t hello[5] = {'h', 'e', 'l', 'l', 'o'};
    size_t pos = 0, n = 0;
    uint8_t *p = g_dgram;
    uint8_t body[256];
    size_t bp = 0;
    uint8_t out[32];
    size_t got = 0;
    int fin = 0;
    struct zquic_frame f;
    uint8_t pt[ZQC_DGRAM_MAX];
    size_t pt_len = 0;
    uint64_t pn = 0;
    ZD_CHECK_OK(zquic_kspace_install_app(&srv_app, &g_tls, 0));
    /* the server opens its stream 1, sends HANDSHAKE_DONE, and then data */
    f.type = ZQF_HANDSHAKE_DONE;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    f.type = ZQF_STREAM;
    f.u.stream.stream = 1;
    f.u.stream.offset = 0;
    f.u.stream.data = hello;
    f.u.stream.len = sizeof(hello);
    f.u.stream.fin = 0;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    ZD_CHECK_OK(srv_short(&srv_app, body, bp, p, sizeof(g_dgram), &pos));
    ZD_CHECK_OK(zqc_recv(&g_c, 5000, p, pos));
    ZD_CHECK(g_c.hs_done == 1);
    /* Handshake keys are gone after HANDSHAKE_DONE (RFC 9001 4.9.2) */
    ZD_CHECK(g_c.lv[1].ks.have_keys == 0);
    ZD_CHECK_OK(zqc_stream_read(&g_c, 1, out, sizeof(out), &got, &fin));
    ZD_CHECK(got == 5 && zd_memcmp(out, hello, 5) == 0 && !fin);
    /* the client's ACK for the server's 1-RTT packet goes out now */
    ZD_CHECK_OK(zqc_send(&g_c, 5100, g_out, sizeof(g_out), &n));
    ZD_CHECK(n > 0);
    zd_memcpy(g_pkt, g_out, n);
    ZD_CHECK(open_short(&srv_app, g_pkt, n, pt, &pt_len, &pn) == 0);
    ZD_CHECK(find_frame(pt, pt_len, ZQF_ACK, &f));

    /* stream 0 is blocked: the peer gave no stream limit (RFC 9000 18.2
     * defaults to 0), so nothing is sent on it yet */
    ZD_CHECK(zqc_stream_write(&g_c, 0, (const uint8_t *)"ping", 4, 1) == 4);
    ZD_CHECK_OK(zqc_send(&g_c, 5200, g_out, sizeof(g_out), &n));
    ZD_CHECK(n == 0);
    /* MAX_DATA and MAX_STREAM_DATA open it */
    pos = 0;
    bp = 0;
    f.type = ZQF_MAX_DATA;
    f.u.max_data.value = 100000;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    f.type = ZQF_MAX_STREAM_DATA;
    f.u.max_stream_data.stream = 0;
    f.u.max_stream_data.value = 1000;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    ZD_CHECK_OK(srv_short(&srv_app, body, bp, p, sizeof(g_dgram), &pos));
    ZD_CHECK_OK(zqc_recv(&g_c, 5300, p, pos));
    ZD_CHECK_OK(zqc_send(&g_c, 5400, g_out, sizeof(g_out), &n));
    ZD_CHECK(n > 0);
    zd_memcpy(g_pkt, g_out, n);
    ZD_CHECK(open_short(&srv_app, g_pkt, n, pt, &pt_len, &pn) == 0);
    ZD_CHECK(find_frame(pt, pt_len, ZQF_STREAM, &f));
    ZD_CHECK(f.u.stream.stream == 0 && f.u.stream.offset == 0 && f.u.stream.len == 4);
    ZD_CHECK(f.u.stream.fin == 1 && zd_memcmp(f.u.stream.data, "ping", 4) == 0);
}

/* Sends one datagram from the client and opens its single 1-RTT packet with
 * the server's app rx keys.  Returns 0 and the packet number, or -1 when
 * nothing was sent. */
static int client_send_1rtt(uint64_t now, uint64_t *pn, uint8_t *pt, size_t *pt_len) {
    size_t n = 0;
    if (zqc_send(&g_c, now, g_out, sizeof(g_out), &n) != 0 || n == 0)
        return -1;
    zd_memcpy(g_pkt, g_out, n);
    return open_short(&srv_app, g_pkt, n, pt, pt_len, pn) == 0 ? 0 : -1;
}

/* Five stream writes, each in its own packet; the server acknowledges only the
 * last one.  Packet threshold (RFC 9002 6.1.1) declares the earlier packets
 * lost, and their stream bytes go out again as one contiguous frame.  Stream 4
 * is used because stream 0 already carries a FIN from the earlier test. */
static void test_loss_retransmit(void) {
    static const uint8_t chunk[5][10] = {
        "AAAAAAAAAA", "BBBBBBBBBB", "CCCCCCCCCC", "DDDDDDDDDD", "EEEEEEEEEE"};
    uint64_t pns[5];
    uint8_t pt[ZQC_DGRAM_MAX];
    size_t pt_len = 0, pos = 0, bp = 0;
    struct zquic_frame f;
    uint8_t body[128];
    uint8_t *p = g_dgram;
    uint8_t expect[20];
    int i;
    /* the stream exists once the application writes to it; the peer's
     * MAX_STREAM_DATA then opens its send limit (the peer gave none) */
    ZD_CHECK(zqc_stream_write(&g_c, 4, chunk[0], 10, 0) == 10);
    f.type = ZQF_MAX_STREAM_DATA;
    f.u.max_stream_data.stream = 4;
    f.u.max_stream_data.value = 1000;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    ZD_CHECK_OK(srv_short(&srv_app, body, bp, p, sizeof(g_dgram), &pos));
    ZD_CHECK_OK(zqc_recv(&g_c, 5950, p, pos));
    ZD_CHECK(client_send_1rtt(6100, &pns[0], pt, &pt_len) == 0);
    ZD_CHECK(find_frame(pt, pt_len, ZQF_STREAM, &f) && f.u.stream.len == 10 && f.u.stream.offset == 0);
    for (i = 1; i < 5; ++i) {
        ZD_CHECK(zqc_stream_write(&g_c, 4, chunk[i], 10, 0) == 10);
        ZD_CHECK(client_send_1rtt(6100 + (uint64_t)i, &pns[i], pt, &pt_len) == 0);
        ZD_CHECK(find_frame(pt, pt_len, ZQF_STREAM, &f) && f.u.stream.len == 10);
    }
    /* ACK: largest = pns[4], nothing else.  pns[0] and pns[1] are lost. */
    bp = 0;
    pos = 0;
    f.type = ZQF_ACK;
    f.u.ack.largest = pns[4];
    f.u.ack.delay = 0;
    f.u.ack.first_range = 0;
    f.u.ack.range_count = 0;
    f.u.ack.has_ecn = 0;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    ZD_CHECK_OK(srv_short(&srv_app, body, bp, p, sizeof(g_dgram), &pos));
    ZD_CHECK_OK(zqc_recv(&g_c, 6200, p, pos));
    /* the lost bytes come back as one frame, offsets 0..20.  The "ping" on
     * stream 0 was lost too, so its retransmission may go out first. */
    {
        int found = 0, k;
        for (k = 0; k < 4 && !found; ++k) {
            ZD_CHECK(client_send_1rtt(6300 + (uint64_t)k, &pns[0], pt, &pt_len) == 0);
            found = find_stream(pt, pt_len, 4, &f);
        }
        ZD_CHECK(found);
    }
    zd_memcpy(expect, chunk[0], 10);
    zd_memcpy(expect + 10, chunk[1], 10);
    ZD_CHECK(f.u.stream.stream == 4 && f.u.stream.offset == 0 && f.u.stream.len == 20);
    ZD_CHECK(zd_memcmp(f.u.stream.data, expect, 20) == 0);
    ZD_CHECK(f.u.stream.fin == 0);
}

/* The server closes the connection with a transport error. */
/* A write that the server never acknowledges.  The probe timeout (RFC 9002
 * 6.2) fires at the computed deadline, not before, and the next datagram
 * carries a PING probe that the server can see.  Stream 8 is fresh. */
static void test_pto_probe(void) {
    static const uint8_t data[10] = "PROBEDATA!";
    uint8_t pt[ZQC_DGRAM_MAX];
    size_t pt_len = 0;
    uint64_t pn = 0, t0 = 8000000, d;
    struct zquic_frame f;
    uint8_t *p = g_dgram;
    size_t pos = 0, bp = 0;
    uint8_t body[64];
    /* the server acknowledges 0..last sent, so the window is open again (the
     * earlier tests left packets unacknowledged, and the window gates new data) */
    zd_memset(&f, 0, sizeof(f));
    f.type = ZQF_ACK;
    f.u.ack.largest = g_c.lv[2].loss.next_pn - 1;
    f.u.ack.delay = 0;
    f.u.ack.first_range = f.u.ack.largest;
    f.u.ack.range_count = 0;
    f.u.ack.has_ecn = 0;
    ZD_CHECK(zqc_stream_write(&g_c, 8, data, sizeof(data), 0) == (int)sizeof(data));
    /* the stream has no send credit yet: the same packet carries the ACK and
     * MAX_STREAM_DATA for stream 8, opening it */
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    zd_memset(&f, 0, sizeof(f));
    f.type = ZQF_MAX_STREAM_DATA;
    f.u.max_stream_data.stream = 8;
    f.u.max_stream_data.value = 1000;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    ZD_CHECK_OK(srv_short(&srv_app, body, bp, p, sizeof(g_dgram), &pos));
    ZD_CHECK_OK(zqc_recv(&g_c, t0 - 1, p, pos));
    ZD_CHECK(zquic_cc_available(&g_c.cc) >= ZQUIC_MAX_DATAGRAM);
    ZD_CHECK(client_send_1rtt(t0, &pn, pt, &pt_len) == 0);
    ZD_CHECK(find_frame(pt, pt_len, ZQF_STREAM, &f) && f.u.stream.stream == 8);
    d = zqc_timeout(&g_c);
    ZD_CHECK(d > t0);
    ZD_CHECK(zqc_on_timeout(&g_c, d - 1) == 0);
    ZD_CHECK(zqc_on_timeout(&g_c, d) == 1);
    ZD_CHECK(client_send_1rtt(d + 1, &pn, pt, &pt_len) == 0);
    ZD_CHECK(find_frame(pt, pt_len, ZQF_PING, &f));
    /* the probe is ack-eliciting and in flight: a new deadline exists, and
     * the backoff doubles the duration, so it lies later than the first one */
    ZD_CHECK(zqc_timeout(&g_c) > d);
}

static void test_peer_close(void) {
    size_t pos = 0, bp = 0;
    uint8_t body[64];
    uint8_t *p = g_dgram;
    uint64_t code = 0;
    struct zquic_frame f;
    f.type = ZQF_CONNECTION_CLOSE_TRANSPORT;
    f.u.close.error = ZQC_ERR_PROTOCOL;
    f.u.close.frame_type = 0;
    f.u.close.reason = NULL;
    f.u.close.reason_len = 0;
    ZD_CHECK_OK(put_frame(body, sizeof(body), &bp, &f));
    ZD_CHECK_OK(srv_short(&srv_app, body, bp, p, sizeof(g_dgram), &pos));
    ZD_CHECK_OK(zqc_recv(&g_c, 7000, p, pos));
    ZD_CHECK(zqc_state(&g_c) == ZQC_CLOSED);
    ZD_CHECK(zqc_closed_by_peer(&g_c, &code) == 1 && code == ZQC_ERR_PROTOCOL);
    /* a closed connection sends nothing and takes no more stream writes */
    {
        size_t n = 99;
        ZD_CHECK_OK(zqc_send(&g_c, 7100, g_out, sizeof(g_out), &n));
        ZD_CHECK(n == 0);
    }
    ZD_CHECK(zqc_stream_write(&g_c, 0, (const uint8_t *)"x", 1, 0) == -ZD_ESTATE);
}

void zd_test_zquic_conn_suite(void) {
    ZD_RUN(test_start_and_initial);
    ZD_RUN(test_server_handshake);
    ZD_RUN(test_client_finished);
    ZD_RUN(test_app_streams_and_flow_control);
    ZD_RUN(test_loss_retransmit);
    ZD_RUN(test_pto_probe);
    ZD_RUN(test_peer_close);
}
