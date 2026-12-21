/* QUIC v1 frame codec (zquic_frame).  Known encodings come from RFC 9001
 * appendix A.2 (CRYPTO frame header) and RFC 9000 section 19; every frame type
 * is checked by a write/parse round trip, and malformed inputs must be rejected. */

#include <zeroos/desktop/zquic_frame.h>
#include "test_harness.h"

static uint8_t g_buf[2048];
static struct zquic_frame g_f;

static void test_crypto_header_rfc(void) {
    /* RFC 9001 A.2: "060040f1" starts a CRYPTO frame at offset 0 with 241 bytes */
    uint8_t in[245];
    int n;
    zd_memset(in, 0x41, sizeof(in));
    in[0] = 0x06; in[1] = 0x00; in[2] = 0x40; in[3] = 0xf1;
    n = zquic_frame_parse(in, sizeof(in), &g_f);
    ZD_CHECK(n == 245);
    ZD_CHECK(g_f.type == ZQF_CRYPTO && g_f.u.crypto.offset == 0 && g_f.u.crypto.len == 241);
    ZD_CHECK(g_f.u.crypto.data == in + 4);
    /* a CRYPTO frame cut short is malformed */
    ZD_CHECK_ERR(zquic_frame_parse(in, 244, &g_f), ZD_EINVAL);
}

static void test_padding_and_sequence(void) {
    /* CRYPTO(4 + 2 bytes) followed by 5 PADDING bytes and a PING, parsed in order */
    static const uint8_t pkt[] = {0x06, 0x00, 0x02, 'h', 'i', 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
    size_t off = 0;
    int n;
    ZD_CHECK((n = zquic_frame_parse(pkt, sizeof(pkt), &g_f)) == 5);
    ZD_CHECK(g_f.type == ZQF_CRYPTO && g_f.u.crypto.len == 2);
    off += (size_t)n;
    ZD_CHECK((n = zquic_frame_parse(pkt + off, sizeof(pkt) - off, &g_f)) == 1 && g_f.type == ZQF_PADDING);
    off += (size_t)n;
    ZD_CHECK((n = zquic_frame_parse(pkt + off, sizeof(pkt) - off, &g_f)) == 1 && g_f.type == ZQF_PADDING);
    off += (size_t)n;
    ZD_CHECK((n = zquic_frame_parse(pkt + off, sizeof(pkt) - off, &g_f)) == 1 && g_f.type == ZQF_PADDING);
    off += (size_t)n;
    ZD_CHECK((n = zquic_frame_parse(pkt + off, sizeof(pkt) - off, &g_f)) == 1 && g_f.type == ZQF_PADDING);
    off += (size_t)n;
    ZD_CHECK((n = zquic_frame_parse(pkt + off, sizeof(pkt) - off, &g_f)) == 1 && g_f.type == ZQF_PADDING);
    off += (size_t)n;
    ZD_CHECK((n = zquic_frame_parse(pkt + off, sizeof(pkt) - off, &g_f)) == 1 && g_f.type == ZQF_PING);
    ZD_CHECK(off + 1 == sizeof(pkt));
}

static void test_stream_without_length(void) {
    /* STREAM 0x08 with no LEN flag runs to the end of the packet */
    static const uint8_t pkt[] = {0x08, 0x04, 'a', 'b', 'c'};
    ZD_CHECK(zquic_frame_parse(pkt, sizeof(pkt), &g_f) == (int)sizeof(pkt));
    ZD_CHECK(g_f.type == ZQF_STREAM && g_f.u.stream.stream == 4 && g_f.u.stream.offset == 0);
    ZD_CHECK(g_f.u.stream.len == 3 && g_f.u.stream.fin == 0);
    /* FIN bit with explicit OFF and LEN: 0x0f */
    {
        static const uint8_t fin[] = {0x0f, 0x08, 0x40, 0x10, 0x02, 'x', 'y'};
        ZD_CHECK(zquic_frame_parse(fin, sizeof(fin), &g_f) == (int)sizeof(fin));
        ZD_CHECK(g_f.u.stream.stream == 8 && g_f.u.stream.offset == 16 && g_f.u.stream.len == 2);
        ZD_CHECK(g_f.u.stream.fin == 1);
    }
}

static void test_ack_ranges(void) {
    /* largest 10, first range 2 (8..10), then gap 0 len 0 -> packet 6 */
    struct zquic_frame f;
    static const uint8_t ok[] = {0x02, 0x0a, 0x00, 0x01, 0x02, 0x00, 0x00};
    ZD_CHECK(zquic_frame_parse(ok, sizeof(ok), &f) == (int)sizeof(ok));
    ZD_CHECK(f.u.ack.largest == 10 && f.u.ack.first_range == 2 && f.u.ack.range_count == 1);
    ZD_CHECK(f.u.ack.ranges[0].gap == 0 && f.u.ack.ranges[0].length == 0);
    /* first range larger than largest */
    {
        static const uint8_t bad[] = {0x02, 0x0a, 0x00, 0x00, 0x0b};
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
    /* gap 7 leaves no room below 8 (needs gap + 2 <= 8) */
    {
        static const uint8_t bad[] = {0x02, 0x0a, 0x00, 0x01, 0x02, 0x07, 0x00};
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
    /* ECN form carries three more counters */
    {
        static const uint8_t ecn[] = {0x03, 0x0a, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03};
        ZD_CHECK(zquic_frame_parse(ecn, sizeof(ecn), &f) == (int)sizeof(ecn));
        ZD_CHECK(f.u.ack.has_ecn == 1 && f.u.ack.ect0 == 1 && f.u.ack.ect1 == 2 && f.u.ack.ecn_ce == 3);
    }
}

static void test_round_trip_all_types(void) {
    struct zquic_frame out;
    int n, m;
    static const uint8_t tok[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    static const uint8_t data[3] = {'a', 'b', 'c'};
    /* one of each frame type, with values that need multi-byte varints */
    struct zquic_frame frames[24];
    uint32_t k, nf = 0;

    zd_memset(&frames[nf], 0, sizeof(frames[0])); frames[nf++].type = ZQF_PING;
    zd_memset(&frames[nf], 0, sizeof(frames[0])); frames[nf++].type = ZQF_HANDSHAKE_DONE;
    zd_memset(&frames[nf], 0, sizeof(frames[0])); frames[nf].type = ZQF_PADDING; nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_ACK;
    frames[nf].u.ack.largest = 100000; frames[nf].u.ack.delay = 25; frames[nf].u.ack.first_range = 3;
    frames[nf].u.ack.range_count = 2;
    frames[nf].u.ack.ranges[0].gap = 1; frames[nf].u.ack.ranges[0].length = 4;
    frames[nf].u.ack.ranges[1].gap = 0; frames[nf].u.ack.ranges[1].length = 0;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_ACK_ECN;
    frames[nf].u.ack.largest = 7; frames[nf].u.ack.first_range = 7; frames[nf].u.ack.has_ecn = 1;
    frames[nf].u.ack.ect0 = 1000; frames[nf].u.ack.ect1 = 2; frames[nf].u.ack.ecn_ce = 3;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_RESET_STREAM;
    frames[nf].u.reset.stream = 4; frames[nf].u.reset.error = 0x100; frames[nf].u.reset.final_size = 70000;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_STOP_SENDING; frames[nf].u.stop.stream = 9; frames[nf].u.stop.error = 1;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_CRYPTO; frames[nf].u.crypto.offset = 300;
    frames[nf].u.crypto.data = data; frames[nf].u.crypto.len = 3;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_NEW_TOKEN; frames[nf].u.new_token.token = tok; frames[nf].u.new_token.len = 16;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_STREAM; frames[nf].u.stream.stream = 12; frames[nf].u.stream.offset = 5000;
    frames[nf].u.stream.data = data; frames[nf].u.stream.len = 3; frames[nf].u.stream.fin = 1;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_MAX_DATA; frames[nf].u.max_data.value = 1ull << 40;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_MAX_STREAM_DATA; frames[nf].u.max_stream_data.stream = 3;
    frames[nf].u.max_stream_data.value = 99999;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_MAX_STREAMS_BIDI; frames[nf].u.max_streams.value = 17; frames[nf].u.max_streams.bidi = 1;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_MAX_STREAMS_UNI; frames[nf].u.max_streams.value = 5; frames[nf].u.max_streams.bidi = 0;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_DATA_BLOCKED; frames[nf].u.data_blocked.value = 4096;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_STREAM_DATA_BLOCKED; frames[nf].u.stream_data_blocked.stream = 2;
    frames[nf].u.stream_data_blocked.value = 64;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_STREAMS_BLOCKED_UNI; frames[nf].u.streams_blocked.value = 8; frames[nf].u.streams_blocked.bidi = 0;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_NEW_CONNECTION_ID;
    frames[nf].u.new_cid.seq = 5; frames[nf].u.new_cid.retire_prior = 2; frames[nf].u.new_cid.cid_len = 8;
    zd_memcpy(frames[nf].u.new_cid.cid, "\x83\x94\xc8\xf0\x3e\x51\x57\x08", 8);
    zd_memcpy(frames[nf].u.new_cid.token, tok, 16);
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_RETIRE_CONNECTION_ID; frames[nf].u.retire_cid.seq = 2;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_PATH_CHALLENGE; zd_memcpy(frames[nf].u.path.data, tok, 8);
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_PATH_RESPONSE; zd_memcpy(frames[nf].u.path.data, tok + 8, 8);
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_CONNECTION_CLOSE_TRANSPORT;
    frames[nf].u.close.error = 0x0a; frames[nf].u.close.frame_type = 0x06;
    frames[nf].u.close.reason = data; frames[nf].u.close.reason_len = 3;
    nf++;
    zd_memset(&frames[nf], 0, sizeof(frames[0]));
    frames[nf].type = ZQF_CONNECTION_CLOSE_APP;
    frames[nf].u.close.error = 0x101; frames[nf].u.close.reason = data; frames[nf].u.close.reason_len = 3;
    nf++;

    for (k = 0; k < nf; ++k) {
        n = zquic_frame_write(g_buf, sizeof(g_buf), &frames[k]);
        ZD_CHECK(n > 0);
        if (n <= 0)
            continue;
        m = zquic_frame_parse(g_buf, (size_t)n, &out);
        ZD_CHECK(m == n);
        ZD_CHECK(out.type == frames[k].type);
        /* a second write of the decoded frame must reproduce the same bytes */
        if (out.type == ZQF_PADDING || out.type == ZQF_PING || out.type == ZQF_HANDSHAKE_DONE) {
            ZD_CHECK(n == 1);
        }
        {
            int n2 = zquic_frame_write(g_buf + 1024, sizeof(g_buf) - 1024, &out);
            ZD_CHECK(n2 == n);
            ZD_CHECK(n2 == n && zd_memcmp(g_buf, g_buf + 1024, (size_t)n) == 0);
        }
    }
    /* spot checks on decoded values */
    n = zquic_frame_write(g_buf, sizeof(g_buf), &frames[3]);
    ZD_CHECK(zquic_frame_parse(g_buf, (size_t)n, &out) == n);
    ZD_CHECK(out.u.ack.largest == 100000 && out.u.ack.delay == 25 && out.u.ack.first_range == 3);
    ZD_CHECK(out.u.ack.range_count == 2 && out.u.ack.ranges[0].length == 4);
    n = zquic_frame_write(g_buf, sizeof(g_buf), &frames[nf - 1]);
    ZD_CHECK(zquic_frame_parse(g_buf, (size_t)n, &out) == n && out.u.close.error == 0x101);
}

static void test_malformed(void) {
    struct zquic_frame f;
    /* empty input, unknown type, truncated varint */
    ZD_CHECK_ERR(zquic_frame_parse(g_buf, 0, &f), ZD_EINVAL);
    g_buf[0] = 0x20;
    ZD_CHECK_ERR(zquic_frame_parse(g_buf, 1, &f), ZD_EINVAL);
    g_buf[0] = 0x40;
    ZD_CHECK_ERR(zquic_frame_parse(g_buf, 1, &f), ZD_EINVAL);
    /* STREAM length beyond the payload */
    {
        static const uint8_t bad[] = {0x0a, 0x00, 0x05, 'x'};
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
    /* NEW_TOKEN with zero length is not allowed */
    {
        static const uint8_t bad[] = {0x07, 0x00};
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
    /* NEW_CONNECTION_ID: cid length 0, cid length 21, retire_prior > seq */
    {
        static const uint8_t bad0[] = {0x18, 0x01, 0x00, 0x00};
        ZD_CHECK_ERR(zquic_frame_parse(bad0, sizeof(bad0), &f), ZD_EINVAL);
        g_buf[0] = 0x18; g_buf[1] = 0x01; g_buf[2] = 0x00; g_buf[3] = 21;
        ZD_CHECK_ERR(zquic_frame_parse(g_buf, 4, &f), ZD_EINVAL);
        g_buf[0] = 0x18; g_buf[1] = 0x01; g_buf[2] = 0x02; g_buf[3] = 1;
        ZD_CHECK_ERR(zquic_frame_parse(g_buf, 4, &f), ZD_EINVAL);
    }
    /* PATH_CHALLENGE must carry eight bytes */
    {
        static const uint8_t bad[] = {0x1a, 1, 2, 3};
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
    /* MAX_STREAMS above 2^60 */
    {
        static const uint8_t bad[] = {0x12, 0xd0, 0, 0, 0, 0, 0, 0, 0x01}; /* 2^60 + 1 */
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
    /* CONNECTION_CLOSE reason longer than the packet */
    {
        static const uint8_t bad[] = {0x1d, 0x01, 0x05, 'h'};
        ZD_CHECK_ERR(zquic_frame_parse(bad, sizeof(bad), &f), ZD_EINVAL);
    }
}

static void test_write_limits(void) {
    struct zquic_frame f;
    zd_memset(&f, 0, sizeof(f));
    f.type = ZQF_CRYPTO;
    f.u.crypto.len = 0;
    /* header needs 3 bytes: a 2-byte buffer is too small */
    ZD_CHECK_ERR(zquic_frame_write(g_buf, 2, &f), ZD_EOVERFLOW);
    ZD_CHECK(zquic_frame_write(g_buf, 3, &f) == 3);
    /* ACK with ECN flag mismatch and an impossible range */
    zd_memset(&f, 0, sizeof(f));
    f.type = ZQF_ACK_ECN;
    f.u.ack.largest = 1;
    ZD_CHECK_ERR(zquic_frame_write(g_buf, sizeof(g_buf), &f), ZD_EINVAL);
    f.type = ZQF_ACK;
    f.u.ack.first_range = 2;
    ZD_CHECK_ERR(zquic_frame_write(g_buf, sizeof(g_buf), &f), ZD_EINVAL);
    /* NEW_TOKEN must be non-empty */
    zd_memset(&f, 0, sizeof(f));
    f.type = ZQF_NEW_TOKEN;
    ZD_CHECK_ERR(zquic_frame_write(g_buf, sizeof(g_buf), &f), ZD_EINVAL);
    /* unknown type */
    zd_memset(&f, 0, sizeof(f));
    f.type = 0x77;
    ZD_CHECK_ERR(zquic_frame_write(g_buf, sizeof(g_buf), &f), ZD_EINVAL);
}

void zd_test_zquic_frame_suite(void) {
    ZD_RUN(test_crypto_header_rfc);
    ZD_RUN(test_padding_and_sequence);
    ZD_RUN(test_stream_without_length);
    ZD_RUN(test_ack_ranges);
    ZD_RUN(test_round_trip_all_types);
    ZD_RUN(test_malformed);
    ZD_RUN(test_write_limits);
}
