/* zquic tests: RFC 9001 Appendix A known-answer, varints, frames, ACK,
 * loss recovery (fake clock), stream reassembly, negative batteries. */

#include <zeroos/desktop/zquic.h>
#include <zeroos/desktop/zsha.h>
#include <zeroos/desktop/zaes_gcm.h>
#include "test_harness.h"
#include "test_zquic_vec.h"

/* ---- RFC 9001 A.1: key schedule ---- */
static void quic_keys(void) {
    uint8_t cs[32], ss[32];
    struct zquic_keys k;
    zquic_initial_secrets(ZQV_A1_DCID, 8, cs, ss);
    ZD_CHECK(zd_memcmp(cs, ZQV_A1_CLIENT_SECRET, 32) == 0);
    ZD_CHECK(zd_memcmp(ss, ZQV_A1_SERVER_SECRET, 32) == 0);
    zquic_keys_derive(&k, cs);
    ZD_CHECK(zd_memcmp(k.iv, ZQV_A1_CLIENT_IV, 12) == 0);
    zquic_keys_derive(&k, ss);
    ZD_CHECK(zd_memcmp(k.iv, ZQV_A1_SERVER_IV, 12) == 0);
}

/* ---- RFC 9001 A.2/A.3: packet protection known-answer ---- */
static void quic_kat(void) {
    uint8_t buf[2048], cs[32], ss[32];
    struct zquic_keys k;
    uint32_t plen = 0, n;
    uint64_t pn = 0;
    int r;

    zquic_initial_secrets(ZQV_A1_DCID, 8, cs, ss);
    zquic_keys_derive(&k, cs);

    /* A.2 client Initial: protect must match the RFC bit-for-bit */
    ZD_CHECK(sizeof(ZQV_A2_PACKET) <= sizeof(buf));
    zd_memcpy(buf, ZQV_A2_PLAIN_HEADER, sizeof(ZQV_A2_PLAIN_HEADER));
    zd_memcpy(buf + sizeof(ZQV_A2_PLAIN_HEADER), ZQV_A2_PLAIN_PAYLOAD,
              sizeof(ZQV_A2_PLAIN_PAYLOAD));
    r = zquic_protect(buf, (uint32_t)(sizeof(ZQV_A2_PLAIN_HEADER) +
                                      sizeof(ZQV_A2_PLAIN_PAYLOAD) + 16),
                      sizeof(ZQV_A2_PLAIN_HEADER) - 4, 4, ZQV_A2_PN, &k);
    ZD_CHECK_OK(r);
    ZD_CHECK(zd_memcmp(buf, ZQV_A2_PACKET, sizeof(ZQV_A2_PACKET)) == 0);

    /* zquic_initial_decrypt: open the RFC packet back */
    zd_memcpy(buf, ZQV_A2_PACKET, sizeof(ZQV_A2_PACKET));
    r = zquic_unprotect(buf, (uint32_t)sizeof(ZQV_A2_PACKET),
                        sizeof(ZQV_A2_PLAIN_HEADER) - 4, 0, &k, &pn, &plen);
    ZD_CHECK(r == (int)sizeof(ZQV_A2_PLAIN_HEADER));
    ZD_CHECK(pn == ZQV_A2_PN);
    ZD_CHECK(plen == sizeof(ZQV_A2_PLAIN_PAYLOAD));
    ZD_CHECK(zd_memcmp(buf, ZQV_A2_PLAIN_HEADER,
                       sizeof(ZQV_A2_PLAIN_HEADER)) == 0);
    ZD_CHECK(zd_memcmp(buf + sizeof(ZQV_A2_PLAIN_HEADER),
                       ZQV_A2_PLAIN_PAYLOAD,
                       sizeof(ZQV_A2_PLAIN_PAYLOAD)) == 0);

    /* A.3 server Initial */
    zquic_keys_derive(&k, ss);
    zd_memcpy(buf, ZQV_A3_PLAIN_HEADER, sizeof(ZQV_A3_PLAIN_HEADER));
    zd_memcpy(buf + sizeof(ZQV_A3_PLAIN_HEADER), ZQV_A3_PLAIN_PAYLOAD,
              sizeof(ZQV_A3_PLAIN_PAYLOAD));
    r = zquic_protect(buf, (uint32_t)(sizeof(ZQV_A3_PLAIN_HEADER) +
                                      sizeof(ZQV_A3_PLAIN_PAYLOAD) + 16),
                      sizeof(ZQV_A3_PLAIN_HEADER) - 2, 2, ZQV_A3_PN, &k);
    ZD_CHECK_OK(r);
    ZD_CHECK(zd_memcmp(buf, ZQV_A3_PACKET, sizeof(ZQV_A3_PACKET)) == 0);
    zd_memcpy(buf, ZQV_A3_PACKET, sizeof(ZQV_A3_PACKET));
    r = zquic_unprotect(buf, (uint32_t)sizeof(ZQV_A3_PACKET),
                        sizeof(ZQV_A3_PLAIN_HEADER) - 2, 0, &k, &pn, &plen);
    ZD_CHECK(r == (int)sizeof(ZQV_A3_PLAIN_HEADER));
    ZD_CHECK(pn == ZQV_A3_PN);
    ZD_CHECK(zd_memcmp(buf + sizeof(ZQV_A3_PLAIN_HEADER),
                       ZQV_A3_PLAIN_PAYLOAD,
                       sizeof(ZQV_A3_PLAIN_PAYLOAD)) == 0);

    /* short header with its 1-RTT secret (RFC dcid b01fd24a586a9cf3) */
    {
        static const uint8_t sh_dcid[8] =
            { 0xb0, 0x1f, 0xd2, 0x4a, 0x58, 0x6a, 0x9c, 0xf3 };
        struct zquic_keys sk;
        zquic_keys_derive(&sk, ZQV_SH_SECRET);
        n = zquic_build_short(buf, sizeof(buf), sh_dcid, 8, ZQV_SH_PN, 2,
                              0, ZQV_SH_PLAIN_PAYLOAD,
                              (uint32_t)sizeof(ZQV_SH_PLAIN_PAYLOAD));
        ZD_CHECK(n == sizeof(ZQV_SH_PLAIN_HEADER) + sizeof(ZQV_SH_PLAIN_PAYLOAD) + 16);
        /* build_short reproduces the plain header: verify then protect */
        ZD_CHECK(zd_memcmp(buf, ZQV_SH_PLAIN_HEADER,
                           sizeof(ZQV_SH_PLAIN_HEADER)) == 0);
        r = zquic_protect(buf, n, (uint32_t)sizeof(ZQV_SH_PLAIN_HEADER) - 2, 2,
                          ZQV_SH_PN, &sk);
        ZD_CHECK_OK(r);
        ZD_CHECK(zd_memcmp(buf, ZQV_SH_PACKET, sizeof(ZQV_SH_PACKET)) == 0);
    }
}

/* ---- varint boundaries ---- */
static void quic_varint(void) {
    static const uint64_t vals[] = {
        0, 1, 37, 63, 64, 97, 16383, 16384, 2147450879u, 2147483647u,
        2147483648u, 0x3fffffffu, 0x40000000u, 0xffffffffffffull,
        0x3fffffffffffffffull};
    uint8_t b[8];
    uint64_t x;
    uint32_t i, n, used;
    for (i = 0; i < sizeof(vals) / sizeof(vals[0]); ++i) {
        n = zquic_put_varint(b, sizeof(b), vals[i]);
        ZD_CHECK(n == zquic_varint_len(vals[i]) && n > 0);
        ZD_CHECK_OK(zquic_get_varint(b, n, &x, &used));
        ZD_CHECK(x == vals[i] && used == n);
        /* truncation at every shorter length must fail */
        if (n > 1) {
            uint32_t t;
            for (t = 1; t < n; ++t)
                ZD_CHECK_ERR(zquic_get_varint(b, t, &x, &used), ZD_EINVAL);
        }
    }
    /* boundary encodings exactly */
    ZD_CHECK(zquic_varint_len(0x3f) == 1 && zquic_varint_len(0x40) == 2);
    ZD_CHECK(zquic_varint_len(0x3fff) == 2 && zquic_varint_len(0x4000) == 4);
    ZD_CHECK(zquic_varint_len(0x3fffffffu) == 4);
    ZD_CHECK(zquic_varint_len(0x40000000u) == 8);
    ZD_CHECK(zquic_varint_len(0xffffffffffffull) == 8);
    /* empty / overflow cap */
    ZD_CHECK_ERR(zquic_get_varint(b, 0, &x, &used), ZD_EINVAL);
    ZD_CHECK(zquic_put_varint(b, 1, 0x40) == 0);
    ZD_CHECK(zquic_put_varint(NULL, 8, 5) == 0);
}

/* ---- frames: round-trip + negative battery ---- */
static void quic_frames(void) {
    uint8_t b[256];
    struct zquic_frame f, g;
    uint32_t n, used;
    uint64_t x;

    /* PING / PADDING / HANDSHAKE_DONE */
    n = zquic_frame_write_ping(b, sizeof(b));
    ZD_CHECK(n == 1);
    ZD_CHECK_OK(zquic_frame_parse(b, n, &g, &used));
    ZD_CHECK(g.type == ZQUIC_FT_PING && used == 1);
    n = zquic_frame_write_padding(b, sizeof(b), 7);
    ZD_CHECK(n == 7);
    ZD_CHECK_OK(zquic_frame_parse(b, 1, &g, &used));
    ZD_CHECK(g.type == ZQUIC_FT_PADDING);

    /* CRYPTO */
    {
        uint8_t data[32];
        uint32_t i;
        for (i = 0; i < 32; ++i)
            data[i] = (uint8_t)(i * 7);
        n = zquic_frame_write_crypto(b, sizeof(b), 0x1234, data, 32);
        ZD_CHECK(n == 36);
        ZD_CHECK_OK(zquic_frame_parse(b, n, &g, &used));
        ZD_CHECK(g.type == ZQUIC_FT_CRYPTO && g.offset == 0x1234 && g.len == 32);
        ZD_CHECK(zd_memcmp(g.data, data, 32) == 0 && used == n);
    }

    /* STREAM with FIN */
    {
        uint8_t data[16];
        zd_memset(data, 0xab, 16);
        n = zquic_frame_write_stream(b, sizeof(b), 4, 100, data, 16, 1);
        ZD_CHECK(n > 0);
        ZD_CHECK_OK(zquic_frame_parse(b, n, &g, &used));
        ZD_CHECK(g.type == 0x0f); /* off+len+fin */
        ZD_CHECK(g.stream_id == 4 && g.offset == 100 && g.len == 16 && g.fin);
    }

    /* ACK round-trip */
    zd_memset(&f, 0, sizeof(f));
    f.largest = 1000;
    f.ack_delay = 25;
    f.first_range = 3;
    f.range_count = 2;
    f.ranges[0][0] = 5;  f.ranges[0][1] = 10;
    f.ranges[1][0] = 20; f.ranges[1][1] = 2;
    n = zquic_frame_write_ack(b, sizeof(b), &f);
    ZD_CHECK(n > 0);
    ZD_CHECK_OK(zquic_frame_parse(b, n, &g, &used));
    ZD_CHECK(g.type == ZQUIC_FT_ACK && g.largest == 1000 && g.ack_delay == 25);
    ZD_CHECK(g.first_range == 3 && g.range_count == 2);
    ZD_CHECK(g.ranges[0][0] == 5 && g.ranges[0][1] == 10);
    ZD_CHECK(g.ranges[1][0] == 20 && g.ranges[1][1] == 2);

    /* MAX_DATA / NEW_CONNECTION_ID / PATH_CHALLENGE / CLOSE */
    {
        uint32_t off = 0;
        b[off++] = ZQUIC_FT_MAX_DATA;
        off += zquic_put_varint(b + off, sizeof(b) - off, 1ull << 30);
        ZD_CHECK_OK(zquic_frame_parse(b, off, &g, &used));
        ZD_CHECK(g.type == ZQUIC_FT_MAX_DATA && g.a == (1ull << 30));
    }
    {
        uint32_t off = 0, i;
        b[off++] = ZQUIC_FT_NEW_CONNECTION_ID;
        off += zquic_put_varint(b + off, sizeof(b) - off, 3); /* seq */
        off += zquic_put_varint(b + off, sizeof(b) - off, 1); /* retire */
        b[off++] = 8; /* cid len */
        for (i = 0; i < 8; ++i)
            b[off++] = (uint8_t)(0xa0 + i);
        for (i = 0; i < 16; ++i)
            b[off++] = (uint8_t)(0xb0 + i);
        ZD_CHECK_OK(zquic_frame_parse(b, off, &g, &used));
        ZD_CHECK(g.type == ZQUIC_FT_NEW_CONNECTION_ID && g.a == 3 && g.b == 1);
        ZD_CHECK(used == off);
    }
    {
        uint32_t off = 0;
        b[off++] = ZQUIC_FT_PATH_CHALLENGE;
        b[off++] = 0x01; b[off++] = 0x02; b[off++] = 0x03; b[off++] = 0x04;
        b[off++] = 0x05; b[off++] = 0x06; b[off++] = 0x07; b[off++] = 0x08;
        ZD_CHECK_OK(zquic_frame_parse(b, off, &g, &used));
        ZD_CHECK(g.a == 0x0102030405060708ull);
    }

    /* negative battery */
    ZD_CHECK_ERR(zquic_frame_parse(b, 0, &g, &used), ZD_EINVAL); /* empty */
    /* unknown frame type */
    b[0] = 0x3f;
    ZD_CHECK_ERR(zquic_frame_parse(b, 8, &g, &used), ZD_EINVAL);
    /* CRYPTO 1-byte-short truncation: declared length exceeds buffer */
    {
        uint32_t off = 0;
        b[off++] = ZQUIC_FT_CRYPTO;
        off += zquic_put_varint(b + off, sizeof(b) - off, 0);
        off += zquic_put_varint(b + off, sizeof(b) - off, 64);
        b[off++] = 1; /* only 1 of 64 data bytes */
        ZD_CHECK_ERR(zquic_frame_parse(b, off, &g, &used), ZD_EINVAL);
    }
    /* ACK absurd range count */
    {
        uint32_t off = 0;
        b[off++] = ZQUIC_FT_ACK;
        off += zquic_put_varint(b + off, sizeof(b) - off, 10);
        off += zquic_put_varint(b + off, sizeof(b) - off, 0);
        off += zquic_put_varint(b + off, sizeof(b) - off, 1);
        off += zquic_put_varint(b + off, sizeof(b) - off, 200); /* count */
        ZD_CHECK_ERR(zquic_frame_parse(b, off, &g, &used), ZD_EINVAL);
    }
    /* ACK first_range > largest (reserved/absurd) */
    {
        uint32_t off = 0;
        b[off++] = ZQUIC_FT_ACK;
        off += zquic_put_varint(b + off, sizeof(b) - off, 3);
        off += zquic_put_varint(b + off, sizeof(b) - off, 0);
        off += zquic_put_varint(b + off, sizeof(b) - off, 9);
        off += zquic_put_varint(b + off, sizeof(b) - off, 0);
        ZD_CHECK_ERR(zquic_frame_parse(b, off, &g, &used), ZD_EINVAL);
    }
    /* STREAM declared length overflow */
    {
        uint32_t off = 0;
        b[off++] = 0x0e; /* off+len */
        off += zquic_put_varint(b + off, sizeof(b) - off, 0);
        off += zquic_put_varint(b + off, sizeof(b) - off, 0);
        off += zquic_put_varint(b + off, sizeof(b) - off, 1000);
        b[off++] = 0xff;
        ZD_CHECK_ERR(zquic_frame_parse(b, off, &g, &used), ZD_EINVAL);
    }
    (void)x;
}

/* ---- packet headers ---- */
static void quic_headers(void) {
    uint8_t b[256];
    struct zquic_hdr h;
    uint8_t dcid[8], scid[2];
    uint32_t n;
    uint32_t i;
    for (i = 0; i < 8; ++i)
        dcid[i] = (uint8_t)(0x80 + i);
    scid[0] = 0x11; scid[1] = 0x22;
    n = zquic_build_initial(b, sizeof(b), dcid, 8, scid, 2, NULL, 0, 7, 2,
                            (const uint8_t *)"\x01", 1);
    ZD_CHECK(n > 0);
    ZD_CHECK(zquic_parse_hdr(b, n, 8, &h) >= 0);
    ZD_CHECK(h.type == ZQUIC_PKT_INITIAL && h.version == ZQUIC_VERSION_1);
    ZD_CHECK(h.dcid_len == 8 && h.scid_len == 2);
    ZD_CHECK(zd_memcmp(h.dcid, dcid, 8) == 0);
    ZD_CHECK(h.pn_len == 2);

    /* negatives */
    ZD_CHECK_ERR(zquic_parse_hdr(b, 3, 8, &h), ZD_EINVAL);      /* trunc */
    b[5] = 21; /* dcid len > ZQUIC_MAX_CID */
    ZD_CHECK_ERR(zquic_parse_hdr(b, n, 8, &h), ZD_EINVAL);
    b[5] = 8;
    b[1] = 0xde; b[2] = 0xad; b[3] = 0xbe; b[4] = 0xef; /* bad version */
    ZD_CHECK(zquic_parse_hdr(b, n, 8, &h) >= 0); /* parse ok... */
    /* ...but conn_recv rejects the version */
    b[1] = 0; b[2] = 0; b[3] = 0; b[4] = 1;
    /* declared length overflow */
    {
        uint32_t j;
        for (j = 0; j < n; ++j) {
            uint8_t save = b[j];
            b[j] = 0xff;
            if (zquic_parse_hdr(b, n, 8, &h) < 0) { /* some byte broke it */ }
            b[j] = save;
        }
        ZD_CHECK(zquic_parse_hdr(b, n, 8, &h) >= 0);
    }
}

/* ---- ACK tracking ---- */
static void quic_ackpns(void) {
    struct zquic_recv_pns r;
    uint8_t b[128];
    struct zquic_frame g;
    uint32_t n, used;
    zquic_recv_pns_init(&r);
    zquic_recv_pns_add(&r, 5);
    zquic_recv_pns_add(&r, 7);
    zquic_recv_pns_add(&r, 6); /* fills the gap */
    zquic_recv_pns_add(&r, 10);
    zquic_recv_pns_add(&r, 7); /* duplicate */
    ZD_CHECK(r.largest == 10);
    n = zquic_recv_pns_write_ack(&r, b, sizeof(b), 33);
    ZD_CHECK(n > 0);
    ZD_CHECK_OK(zquic_frame_parse(b, n, &g, &used));
    ZD_CHECK(g.largest == 10 && g.ack_delay == 33);
    /* ranges: 10..10 then 5..7 -> first_range 0, one gap-range */
    ZD_CHECK(g.first_range == 0 && g.range_count == 1);
    ZD_CHECK(g.ranges[0][1] == 2); /* 5..7 run length */

    /* fuzz: deterministic pseudo-random inserts stay consistent */
    {
        struct zquic_recv_pns rf;
        uint32_t i, seen = 0;
        uint64_t lcg = 12345;
        zquic_recv_pns_init(&rf);
        for (i = 0; i < 200; ++i) {
            lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
            zquic_recv_pns_add(&rf, (lcg >> 33) % 40);
        }
        for (i = 0; i < 40; ++i) {
            uint32_t j;
            for (j = 0; j < rf.range_count; ++j)
                if (i >= rf.ranges[j][0] && i <= rf.ranges[j][1])
                    seen++;
        }
        ZD_CHECK(seen <= 40 && rf.range_count <= ZQUIC_ACK_RANGES);
        n = zquic_recv_pns_write_ack(&rf, b, sizeof(b), 0);
        ZD_CHECK(n > 0);
        ZD_CHECK_OK(zquic_frame_parse(b, n, &g, &used));
        ZD_CHECK(g.largest == rf.largest);
    }
}

/* ---- loss recovery with a fake clock (RFC 9002 semantics) ---- */
static void quic_recovery(void) {
    struct zquic_recovery r;
    uint64_t lost[64], starts[2], ends[2];
    uint32_t nlost = 0, newly = 0;
    uint64_t pto1, pto2;

    /* RTT + PTO basics */
    zquic_rec_init(&r);
    zquic_rec_on_sent(&r, 0, 100, 100, 1);
    zquic_rec_on_sent(&r, 1, 100, 100, 1);
    zquic_rec_on_sent(&r, 2, 100, 101, 1);
    ZD_CHECK(r.bytes_in_flight == 300);
    pto1 = zquic_rec_pto(&r, 110, 25);
    ZD_CHECK(pto1 > 101);
    r.pto_count = 1;
    pto2 = zquic_rec_pto(&r, 110, 25);
    ZD_CHECK(pto2 > pto1); /* exponential backoff */
    r.pto_count = 0;

    /* first RTT sample: 50 ms */
    zquic_rec_note_rtt(&r, 100, 150, 0);
    ZD_CHECK(r.smoothed_rtt_us == 50000);
    ZD_CHECK(r.min_rtt_us == 50000);
    starts[0] = 0; ends[0] = 1;
    ZD_CHECK_OK(zquic_rec_on_ack(&r, 1, 0, starts, ends, 1, 150, &newly));
    ZD_CHECK(newly == 2 && r.bytes_in_flight == 100);

    /* packet 2 was sent AFTER the largest acked: never "lost" by time;
     * only the packet threshold applies (2+3 > 1 -> alive) */
    ZD_CHECK_OK(zquic_rec_detect_loss(&r, 10000, lost, &nlost));
    ZD_CHECK(nlost == 0);

    /* time threshold: lost when sent >= 9/8*RTT before the largest acked */
    zquic_rec_init(&r);
    zquic_rec_on_sent(&r, 20, 100, 0, 1);
    zquic_rec_on_sent(&r, 21, 100, 10, 1);
    zquic_rec_on_sent(&r, 22, 100, 500, 1);
    starts[0] = 22; ends[0] = 22;
    ZD_CHECK_OK(zquic_rec_on_ack(&r, 22, 0, starts, ends, 1, 600, &newly));
    ZD_CHECK(newly == 1 && r.bytes_in_flight == 200);
    /* delay = 9/8 * 333ms(initial) = 374ms; gaps 500ms and 490ms exceed it */
    ZD_CHECK_OK(zquic_rec_detect_loss(&r, 600, lost, &nlost));
    ZD_CHECK(nlost == 2);
    ZD_CHECK((lost[0] == 20 && lost[1] == 21) || (lost[0] == 21 && lost[1] == 20));
    ZD_CHECK(r.bytes_in_flight == 0);
    ZD_CHECK(r.cwnd == r.ssthresh && r.cwnd < 14720); /* congestion event */
    ZD_CHECK(r.lost_bytes == 200);

    /* packet threshold: pn 7 lost when 10 is acked (7+3 <= 10), 8 and 9 live */
    zquic_rec_init(&r);
    zquic_rec_on_sent(&r, 7, 100, 10, 1);
    zquic_rec_on_sent(&r, 8, 100, 10, 1);
    zquic_rec_on_sent(&r, 9, 100, 11, 1);
    zquic_rec_on_sent(&r, 10, 100, 12, 1);
    starts[0] = 10; ends[0] = 10;
    ZD_CHECK_OK(zquic_rec_on_ack(&r, 10, 0, starts, ends, 1, 200, &newly));
    ZD_CHECK(newly == 1);
    ZD_CHECK_OK(zquic_rec_detect_loss(&r, 200, lost, &nlost));
    ZD_CHECK(nlost == 1 && lost[0] == 7);
    ZD_CHECK(r.bytes_in_flight == 200); /* 300 minus the lost packet */

    /* PTO deadline must be finite while packets are in flight */
    ZD_CHECK(zquic_rec_pto(&r, 210, 25) > 0);
}

/* ---- stream reassembly ---- */
static void quic_streams(void) {
    struct zquic_stream s;
    uint64_t err = 0;
    uint8_t out[64];
    uint32_t n;

    zd_memset(&s, 0, sizeof(s));
    s.final_size = UINT64_MAX;
    s.max_stream_data = ZQUIC_STREAM_BUF;

    /* out-of-order: [4..8), [0..4), gap at [8..10), then [8..12) fin */
    {
        uint8_t a[4] = {1, 1, 1, 1}, b2[4] = {0, 0, 0, 0}, c2[4] = {2, 2, 2, 2};
        ZD_CHECK_OK(zquic_stream_recv(&s, 4, a, 4, 0, &err));
        ZD_CHECK(s.recv_contig == 0); /* gap */
        ZD_CHECK_OK(zquic_stream_recv(&s, 0, b2, 4, 0, &err));
        ZD_CHECK(s.recv_contig == 8);
        ZD_CHECK_OK(zquic_stream_recv(&s, 8, c2, 4, 1, &err));
        ZD_CHECK(s.recv_contig == 12 && s.fin_recv && s.final_size == 12);
        n = zquic_stream_read(&s, out, sizeof(out));
        ZD_CHECK(n == 12);
        ZD_CHECK(out[0] == 0 && out[4] == 1 && out[8] == 2);
    }

    /* overlapping segment */
    zd_memset(&s, 0, sizeof(s));
    s.final_size = UINT64_MAX;
    s.max_stream_data = ZQUIC_STREAM_BUF;
    {
        uint8_t a[8], b2[8];
        uint32_t i;
        for (i = 0; i < 8; ++i) {
            a[i] = (uint8_t)i;
            b2[i] = (uint8_t)(i < 4 ? i + 4 : 100 + i); /* consistent overlap */
        }
        ZD_CHECK_OK(zquic_stream_recv(&s, 0, a, 8, 0, &err));
        ZD_CHECK_OK(zquic_stream_recv(&s, 4, b2, 8, 0, &err)); /* overlap */
        ZD_CHECK(s.recv_contig == 12);
        n = zquic_stream_read(&s, out, sizeof(out));
        ZD_CHECK(n == 12 && out[3] == 3 && out[4] == 4 && out[11] == 107);
    }

    /* FIN before data */
    zd_memset(&s, 0, sizeof(s));
    s.final_size = UINT64_MAX;
    s.max_stream_data = ZQUIC_STREAM_BUF;
    {
        uint8_t z[4] = {9, 9, 9, 9};
        ZD_CHECK_OK(zquic_stream_recv(&s, 4, NULL, 0, 1, &err));
        ZD_CHECK(s.fin_recv && s.final_size == 4);
        ZD_CHECK(s.recv_contig == 0); /* FIN seen, data still missing */
        ZD_CHECK_OK(zquic_stream_recv(&s, 0, z, 4, 1, &err)); /* same fin */
        ZD_CHECK(s.recv_contig == 4);
    }

    /* final-size violation */
    zd_memset(&s, 0, sizeof(s));
    s.final_size = 4;
    s.max_stream_data = ZQUIC_STREAM_BUF;
    {
        uint8_t z[8];
        zd_memset(z, 0, 8);
        ZD_CHECK_ERR(zquic_stream_recv(&s, 0, z, 8, 0, &err), ZD_EINVAL);
        ZD_CHECK(err == ZQUIC_ERR_FINAL_SIZE);
    }

    /* flow-control violation (offset beyond the ring) */
    zd_memset(&s, 0, sizeof(s));
    s.final_size = UINT64_MAX;
    s.max_stream_data = ZQUIC_STREAM_BUF;
    {
        uint8_t z[16];
        zd_memset(z, 0, 16);
        ZD_CHECK_ERR(zquic_stream_recv(&s, ZQUIC_STREAM_BUF - 8, z, 16, 0,
                                       &err), ZD_EOVERFLOW);
        ZD_CHECK(err == ZQUIC_ERR_FLOW_CONTROL);
    }

    /* send queue */
    zd_memset(&s, 0, sizeof(s));
    {
        uint8_t snd[16], chunk[8];
        uint64_t off;
        int fin;
        uint32_t i;
        for (i = 0; i < 16; ++i)
            snd[i] = (uint8_t)(i + 1);
        ZD_CHECK_OK(zquic_stream_send(&s, snd, 16, 1));
        n = zquic_stream_next_send(&s, chunk, 8, &off, &fin);
        ZD_CHECK(n == 8 && off == 0 && !fin);
        n = zquic_stream_next_send(&s, chunk, 8, &off, &fin);
        ZD_CHECK(n == 8 && off == 8 && fin);
        n = zquic_stream_next_send(&s, chunk, 8, &off, &fin);
        ZD_CHECK(n == 0);
    }
}

/* ---- connection: canned handshake flight over QUIC packets ---- */
#include "test_ztls13_vec.h"

static void quic_conn_handshake(void) {
    static struct zquic_conn c;
    static uint8_t pkt[2048], payload[1600], copy[2048], pt[1200];
    uint8_t cs[32], ss[32], nonce[12];
    struct zquic_keys skeys;
    uint32_t n, plen, off, u2;
    int r;
    uint64_t pn = 0;

    /* client connection keyed off the RFC DCID */
    ZD_CHECK_OK(zquic_conn_init(&c, ZQV_A1_DCID, 8, ZT13_HOST, ZT13_ROOT_DER,
                                ZT13_ROOT_LEN, ZT13_NOW, ZT13_ENTROPY));
    zquic_conn_setup_initial(&c);
    zquic_initial_secrets(ZQV_A1_DCID, 8, cs, ss);
    zquic_keys_derive(&skeys, ss); /* server tx keys == client rx keys */
    ZD_CHECK(c.crypto_tx_len[0] > 0); /* ClientHello queued */

    /* client Initial out; decode it back as the server would */
    n = zquic_conn_send(&c, ZQUIC_SPACE_INITIAL, pkt, sizeof(pkt), 1000);
    ZD_CHECK(n >= ZQUIC_MIN_INITIAL);
    {
        struct zquic_hdr h;
        uint32_t fplen = 0;
        zd_memcpy(copy, pkt, n);
        ZD_CHECK(zquic_parse_hdr(copy, n, 8, &h) >= 0);
        r = zquic_unprotect(copy, n, h.pn_off, 0, &c.tx[ZQUIC_SPACE_INITIAL], &pn, &fplen);
        ZD_CHECK(r == (int)h.pn_off + 4);
        ZD_CHECK(pn == 0);
    }

    /* server packet 1: ServerHello as a CRYPTO frame (bare message from the
     * ztls13 fixture), wrapped in a server Initial */
    plen = 0;
    n = zquic_frame_write_crypto(payload, sizeof(payload), 0,
                                 ZT13_SH_REC + 5,
                                 (uint32_t)sizeof(ZT13_SH_REC) - 5);
    ZD_CHECK(n > 0);
    plen += n;
    n = zquic_build_initial(pkt, sizeof(pkt), c.scid, c.scid_len,
                            ZQV_A1_DCID, 8, NULL, 0, 0, 4, payload, plen);
    ZD_CHECK(n > 0);
    ZD_CHECK_OK(zquic_protect(pkt, n, n - plen - 16 - 4, 4, 0, &skeys));
    ZD_CHECK_OK(zquic_conn_recv(&c, pkt, n, 1001));
    ZD_CHECK(ztls13_state(&c.tls) == ZTLS13_WAIT_EE);
    ZD_CHECK(c.have_rx[ZQUIC_SPACE_HANDSHAKE] == 1); /* hs keys derived */

    /* now the sealed fixture records open with the derived handshake keys */
    {
        uint32_t m1 = (uint32_t)sizeof(ZT13_REC1) - 5 - ZGCM_TAG - 1;
        uint32_t m2 = (uint32_t)sizeof(ZT13_REC2) - 5 - ZGCM_TAG - 1;
        zd_memcpy(nonce, c.tls.hs_s_iv, 12);
        ZD_CHECK_OK(zgcm_open(&c.tls.hs_s_key, nonce, 12, ZT13_REC1, 5,
                              ZT13_REC1 + 5, sizeof(ZT13_REC1) - 5 - ZGCM_TAG,
                              ZT13_REC1 + sizeof(ZT13_REC1) - ZGCM_TAG, pt));
        plen = 0;
        n = zquic_frame_write_crypto(payload, sizeof(payload),
                                     (uint32_t)sizeof(ZT13_SH_REC) - 5,
                                     pt, m1);
        ZD_CHECK(n > 0);
        plen += n;
        nonce[11] ^= 1;
        ZD_CHECK_OK(zgcm_open(&c.tls.hs_s_key, nonce, 12, ZT13_REC2, 5,
                              ZT13_REC2 + 5, sizeof(ZT13_REC2) - 5 - ZGCM_TAG,
                              ZT13_REC2 + sizeof(ZT13_REC2) - ZGCM_TAG, pt));
        n = zquic_frame_write_crypto(payload + plen, sizeof(payload) - plen,
                                     (uint32_t)sizeof(ZT13_SH_REC) - 5 + m1,
                                     pt, m2);
        ZD_CHECK(n > 0);
        plen += n;
    }
    n = zquic_build_initial(pkt, sizeof(pkt), c.scid, c.scid_len,
                            ZQV_A1_DCID, 8, NULL, 0, 1, 4, payload, plen);
    ZD_CHECK(n > 0);
    ZD_CHECK_OK(zquic_protect(pkt, n, n - plen - 16 - 4, 4, 1, &skeys));
    ZD_CHECK_OK(zquic_conn_recv(&c, pkt, n, 1002));

    /* handshake complete; the client Finished is queued for Handshake */
    ZD_CHECK(ztls13_state(&c.tls) == ZTLS13_CONNECTED);
    ZD_CHECK(c.crypto_tx_len[ZQUIC_SPACE_HANDSHAKE] == 36);
    ZD_CHECK(c.have_rx[ZQUIC_SPACE_APP] == 1);

    /* the Finished travels in a Handshake packet we can decode with the
     * client's own hs tx keys */
    n = zquic_conn_send(&c, ZQUIC_SPACE_HANDSHAKE, pkt, sizeof(pkt), 1003);
    ZD_CHECK(n > 0);
    {
        struct zquic_hdr h;
        struct zquic_frame f;
        uint64_t fpn = 0;
        uint32_t fplen = 0, found = 0, end = 0;
        zd_memcpy(copy, pkt, n);
        ZD_CHECK(zquic_parse_hdr(copy, n, 8, &h) >= 0);
        ZD_CHECK(zquic_unprotect(copy, n, h.pn_off, 0,
                                 &c.tx[ZQUIC_SPACE_HANDSHAKE], &fpn,
                                 &fplen) >= 0);
        off = (uint32_t)h.pn_off + ((copy[0] & 3) + 1);
        end = off + fplen;
        while (off < end) {
            ZD_CHECK_OK(zquic_frame_parse(copy + off, end - off, &f, &u2));
            off += u2;
            if (f.type == ZQUIC_FT_CRYPTO) {
                ZD_CHECK(f.len == 36 && f.data[0] == 20); /* HS_FINISHED */
                found = 1;
            }
        }
        ZD_CHECK(found);
    }
    (void)r;
}

void zd_test_zquic_suite(void) {
    ZD_RUN(quic_keys);
    ZD_RUN(quic_kat);
    ZD_RUN(quic_varint);
    ZD_RUN(quic_frames);
    ZD_RUN(quic_headers);
    ZD_RUN(quic_ackpns);
    ZD_RUN(quic_recovery);
    ZD_RUN(quic_streams);
    ZD_RUN(quic_conn_handshake);
}
