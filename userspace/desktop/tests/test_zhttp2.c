/* HTTP/2 framing tests (zhttp2).  Byte examples follow RFC 7540: the
 * connection preface (3.5), frame header layout (4.1), per-type rules (6),
 * SETTINGS (6.5), WINDOW_UPDATE (6.9) and CONTINUATION (6.10). */

#include <zeroos/desktop/zhttp2.h>
#include "test_harness.h"

static void test_preface(void) {
    static const char want[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    ZD_CHECK(ZHTTP2_PREFACE_LEN == 24);
    ZD_CHECK(zd_memcmp(zhttp2_preface, want, 24) == 0);
}

static void test_frame_header(void) {
    /* DATA, length 5, END_STREAM, stream 3 */
    static const uint8_t d[9] = {0x00, 0x00, 0x05, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03};
    /* reserved high bit set on stream 1: must be ignored */
    static const uint8_t r[9] = {0x00, 0x00, 0x00, 0x04, 0x00, 0x80, 0x00, 0x00, 0x01};
    struct zhttp2_frame f;
    uint8_t out[9];
    ZD_CHECK_OK(zhttp2_parse_frame_header(d, 9, ZHTTP2_DEFAULT_MAX_FRAME, &f));
    ZD_CHECK(f.len == 5 && f.type == ZHTTP2_T_DATA && f.flags == 1 && f.stream == 3);
    ZD_CHECK_OK(zhttp2_parse_frame_header(r, 9, ZHTTP2_DEFAULT_MAX_FRAME, &f));
    ZD_CHECK(f.stream == 1 && f.type == ZHTTP2_T_SETTINGS);
    ZD_CHECK_OK(zhttp2_write_frame_header(out, 5, ZHTTP2_T_DATA, 1, 3));
    ZD_CHECK(zd_memcmp(out, d, 9) == 0);
    /* writer refuses reserved bit and oversize lengths */
    ZD_CHECK_ERR(zhttp2_write_frame_header(out, 5, 0, 0, 0x80000001u), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_write_frame_header(out, 0x01000000u, 0, 0, 1), ZD_EINVAL);
}

static void test_frame_header_negatives(void) {
    static const uint8_t big[9] = {0x00, 0x40, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}; /* 16385 */
    static const uint8_t max[9] = {0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}; /* 16384 */
    struct zhttp2_frame f;
    ZD_CHECK_ERR(zhttp2_parse_frame_header(big, 9, ZHTTP2_DEFAULT_MAX_FRAME, &f), ZD_EOVERFLOW);
    ZD_CHECK_OK(zhttp2_parse_frame_header(max, 9, ZHTTP2_DEFAULT_MAX_FRAME, &f));
    ZD_CHECK(f.len == 16384);
    ZD_CHECK_ERR(zhttp2_parse_frame_header(max, 8, ZHTTP2_DEFAULT_MAX_FRAME, &f), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_parse_frame_header(NULL, 9, ZHTTP2_DEFAULT_MAX_FRAME, &f), ZD_EINVAL);
}

static void test_frame_rules(void) {
    struct zhttp2_frame f;
    f.len = 5; f.type = ZHTTP2_T_DATA; f.flags = 0; f.stream = 0;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);   /* DATA on stream 0 */
    f.stream = 1;
    ZD_CHECK_OK(zhttp2_check_frame_rules(&f));
    f.type = ZHTTP2_T_PING; f.len = 8; f.stream = 0;
    ZD_CHECK_OK(zhttp2_check_frame_rules(&f));
    f.len = 7;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);
    f.len = 8; f.stream = 1;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);   /* PING must be stream 0 */
    f.type = ZHTTP2_T_SETTINGS; f.stream = 0; f.len = 5;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);   /* not a multiple of 6 */
    f.len = 6; f.flags = ZHTTP2_F_ACK;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);   /* ACK must be empty */
    f.type = ZHTTP2_T_WINDOW_UPDATE; f.len = 3; f.flags = 0; f.stream = 0;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);
    f.type = ZHTTP2_T_RST_STREAM; f.len = 4; f.stream = 0;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);
    f.type = ZHTTP2_T_GOAWAY; f.len = 7; f.stream = 0;
    ZD_CHECK_ERR(zhttp2_check_frame_rules(&f), ZD_EINVAL);
    f.type = 0xfa; f.len = 1000; f.stream = 1; /* unknown type: ignored */
    ZD_CHECK_OK(zhttp2_check_frame_rules(&f));
}

static void test_settings(void) {
    /* MAX_FRAME_SIZE=32768 (0x5), ENABLE_PUSH=0 (0x2), INITIAL_WINDOW=65535 (0x4) */
    static const uint8_t ok[18] = {0x00, 0x05, 0x00, 0x00, 0x80, 0x00,
                                   0x00, 0x02, 0x00, 0x00, 0x00, 0x00,
                                   0x00, 0x04, 0x00, 0x00, 0xff, 0xff};
    static const uint8_t push2[6] = {0x00, 0x02, 0x00, 0x00, 0x00, 0x02};
    static const uint8_t unknown[6] = {0x00, 0x99, 0x00, 0x00, 0x00, 0x07};
    static const uint8_t frame_small[6] = {0x00, 0x05, 0x00, 0x00, 0x3f, 0xff};
    static const uint8_t frame_huge[6] = {0x00, 0x05, 0x01, 0x00, 0x00, 0x00};
    static const uint8_t win_huge[6] = {0x00, 0x04, 0x80, 0x00, 0x00, 0x00};
    struct zhttp2_settings s;
    zhttp2_settings_default(&s);
    ZD_CHECK_OK(zhttp2_apply_settings(&s, ok, sizeof(ok)));
    ZD_CHECK(s.max_frame == 32768 && s.enable_push == 0 && s.initial_window == 65535);
    ZD_CHECK_OK(zhttp2_apply_settings(&s, unknown, sizeof(unknown)));
    ZD_CHECK_ERR(zhttp2_apply_settings(&s, push2, sizeof(push2)), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_apply_settings(&s, frame_small, sizeof(frame_small)), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_apply_settings(&s, frame_huge, sizeof(frame_huge)), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_apply_settings(&s, win_huge, sizeof(win_huge)), ZD_EPERM);
    ZD_CHECK_ERR(zhttp2_apply_settings(&s, ok, 7), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_apply_settings(NULL, ok, 6), ZD_EINVAL);
}

static void test_windows(void) {
    struct zhttp2_window w;
    w.value = 65535;
    ZD_CHECK_OK(zhttp2_window_credit(&w, 1000));
    ZD_CHECK(w.value == 66535);
    ZD_CHECK_ERR(zhttp2_window_credit(&w, 0), ZD_EINVAL);   /* zero increment */
    w.value = ZHTTP2_WINDOW_MAX - 5;
    ZD_CHECK_ERR(zhttp2_window_credit(&w, 6), ZD_EPERM);    /* exceeds 2^31-1 */
    ZD_CHECK_OK(zhttp2_window_credit(&w, 5));
    ZD_CHECK(w.value == ZHTTP2_WINDOW_MAX);
    w.value = 100;
    ZD_CHECK_OK(zhttp2_window_consume(&w, 100));
    ZD_CHECK(w.value == 0);
    ZD_CHECK_ERR(zhttp2_window_consume(&w, 1), ZD_EPERM);   /* sent past the window */
    ZD_CHECK(w.value == 0);
}

static void test_continuation(void) {
    struct zhttp2_cont_guard g;
    struct zhttp2_frame hdr_open = {10, ZHTTP2_T_HEADERS, 0, 1};
    struct zhttp2_frame hdr_end = {10, ZHTTP2_T_HEADERS, ZHTTP2_F_END_HEADERS, 3};
    struct zhttp2_frame cont = {10, ZHTTP2_T_CONTINUATION, 0, 1};
    struct zhttp2_frame cont_end = {10, ZHTTP2_T_CONTINUATION, ZHTTP2_F_END_HEADERS, 1};
    struct zhttp2_frame data = {10, ZHTTP2_T_DATA, 0, 1};
    struct zhttp2_frame cont_other = {10, ZHTTP2_T_CONTINUATION, 0, 5};
    int i;
    zd_memset(&g, 0, sizeof(g));
    /* HEADERS + 4 CONTINUATION + END_HEADERS: allowed */
    ZD_CHECK_OK(zhttp2_cont_step(&g, &hdr_open));
    for (i = 0; i < 3; ++i)
        ZD_CHECK_OK(zhttp2_cont_step(&g, &cont));
    ZD_CHECK_OK(zhttp2_cont_step(&g, &cont_end));
    ZD_CHECK(!g.active);
    /* a single HEADERS with END_HEADERS needs no continuation */
    ZD_CHECK_OK(zhttp2_cont_step(&g, &hdr_end));
    /* flood: more than the policy limit of CONTINUATION frames */
    zd_memset(&g, 0, sizeof(g));
    ZD_CHECK_OK(zhttp2_cont_step(&g, &hdr_open));
    for (i = 0; i < ZHTTP2_MAX_CONTINUATIONS; ++i)
        ZD_CHECK_OK(zhttp2_cont_step(&g, &cont));
    ZD_CHECK_ERR(zhttp2_cont_step(&g, &cont), ZD_EINVAL);
    /* other frames may not interleave an open header block */
    zd_memset(&g, 0, sizeof(g));
    ZD_CHECK_OK(zhttp2_cont_step(&g, &hdr_open));
    ZD_CHECK_ERR(zhttp2_cont_step(&g, &data), ZD_EINVAL);
    ZD_CHECK_ERR(zhttp2_cont_step(&g, &cont_other), ZD_EINVAL);
    /* a CONTINUATION with no open header block is a protocol error */
    zd_memset(&g, 0, sizeof(g));
    ZD_CHECK_ERR(zhttp2_cont_step(&g, &cont), ZD_EINVAL);
}

void zd_test_zhttp2_suite(void) {
    zd_test_current = "zhttp2";
    ZD_RUN(test_preface);
    ZD_RUN(test_frame_header);
    ZD_RUN(test_frame_header_negatives);
    ZD_RUN(test_frame_rules);
    ZD_RUN(test_settings);
    ZD_RUN(test_windows);
    ZD_RUN(test_continuation);
}
