/* QUIC receive-side ACK tracking (zquic_ack).  The worked example follows the
 * RFC 9000 19.3.1 encoding: received {0, 4, 5, 8, 9, 10} gives ranges
 * [8,10], [4,5], [0,0]; the ACK frame carries first range 2, then
 * (gap 1, length 1) and (gap 2, length 0).  The frame is checked by a write and
 * parse round trip through zquic_frame. */

#include <zeroos/desktop/zquic_ack.h>
#include "test_harness.h"

static struct zquic_ack_tracker g_t;
static struct zquic_frame g_f, g_g;
static uint8_t g_buf[1024];

static void test_empty(void) {
    uint64_t v = 0;
    zquic_ack_init(&g_t);
    ZD_CHECK(g_t.count == 0 && g_t.truncated == 0);
    ZD_CHECK_ERR(zquic_ack_build(&g_t, 0, 0, 0, 0, 0, &g_f), ZD_ESTATE);
    ZD_CHECK_ERR(zquic_ack_largest(&g_t, &v), ZD_ESTATE);
    ZD_CHECK(zquic_ack_should_send(&g_t, 0) == 0);
    ZD_CHECK_ERR(zquic_ack_record(&g_t, ZQUIC_VARINT_MAX + 1, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zquic_ack_build(NULL, 0, 0, 0, 0, 0, &g_f), ZD_EINVAL);
}

static void test_worked_example(void) {
    int n, m;
    uint64_t order[6] = {9, 4, 10, 0, 8, 5};
    uint32_t i;
    zquic_ack_init(&g_t);
    for (i = 0; i < 6; ++i)
        ZD_CHECK(zquic_ack_record(&g_t, order[i], 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.count == 3);
    ZD_CHECK(g_t.ranges[0].lo == 8 && g_t.ranges[0].hi == 10);
    ZD_CHECK(g_t.ranges[1].lo == 4 && g_t.ranges[1].hi == 5);
    ZD_CHECK(g_t.ranges[2].lo == 0 && g_t.ranges[2].hi == 0);

    ZD_CHECK_OK(zquic_ack_build(&g_t, 7, 0, 0, 0, 0, &g_f));
    ZD_CHECK(g_f.type == ZQF_ACK && g_f.u.ack.largest == 10 && g_f.u.ack.delay == 7);
    ZD_CHECK(g_f.u.ack.first_range == 2 && g_f.u.ack.range_count == 2);
    ZD_CHECK(g_f.u.ack.ranges[0].gap == 1 && g_f.u.ack.ranges[0].length == 1);
    ZD_CHECK(g_f.u.ack.ranges[1].gap == 2 && g_f.u.ack.ranges[1].length == 0);

    /* the frame decodes back to the same values, and the ACK bookkeeping is reset */
    n = zquic_frame_write(g_buf, sizeof(g_buf), &g_f);
    ZD_CHECK(n > 0);
    m = zquic_frame_parse(g_buf, (size_t)n, &g_g);
    ZD_CHECK(m == n);
    ZD_CHECK(g_g.u.ack.largest == 10 && g_g.u.ack.first_range == 2 && g_g.u.ack.range_count == 2);
    ZD_CHECK(g_g.u.ack.ranges[1].gap == 2 && g_g.u.ack.ranges[1].length == 0);
    ZD_CHECK(g_t.eliciting_pending == 0);
}

static void test_merge_and_duplicates(void) {
    uint64_t lg = 0;
    zquic_ack_init(&g_t);
    ZD_CHECK(zquic_ack_record(&g_t, 3, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(zquic_ack_record(&g_t, 5, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.count == 2);
    /* 4 joins the two neighbours into one range [3,5] */
    ZD_CHECK(zquic_ack_record(&g_t, 4, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.count == 1 && g_t.ranges[0].lo == 3 && g_t.ranges[0].hi == 5);
    /* duplicates at both ends and in the middle */
    ZD_CHECK(zquic_ack_record(&g_t, 3, 1) == ZQUIC_ACK_DUPLICATE);
    ZD_CHECK(zquic_ack_record(&g_t, 5, 1) == ZQUIC_ACK_DUPLICATE);
    ZD_CHECK(zquic_ack_record(&g_t, 4, 1) == ZQUIC_ACK_DUPLICATE);
    /* extending downward and upward */
    ZD_CHECK(zquic_ack_record(&g_t, 2, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.ranges[0].lo == 2 && g_t.count == 1);
    ZD_CHECK(zquic_ack_record(&g_t, 6, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.ranges[0].hi == 6 && g_t.count == 1);
    ZD_CHECK_OK(zquic_ack_largest(&g_t, &lg));
    ZD_CHECK(lg == 6);
    /* a lower packet number in its own range */
    ZD_CHECK(zquic_ack_record(&g_t, 0, 0) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.count == 2 && g_t.ranges[1].lo == 0 && g_t.ranges[1].hi == 0);
    ZD_CHECK(lg == 6 && g_t.largest == 6);
}

static void test_eliciting_policy(void) {
    zquic_ack_init(&g_t);
    ZD_CHECK(zquic_ack_record(&g_t, 0, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(zquic_ack_should_send(&g_t, 0) == 0);
    ZD_CHECK(zquic_ack_should_send(&g_t, 1) == 1); /* forced, e.g. a gap appeared */
    ZD_CHECK(zquic_ack_record(&g_t, 1, 0) == ZQUIC_ACK_NEW); /* ACK-only does not count */
    ZD_CHECK(zquic_ack_should_send(&g_t, 0) == 0);
    ZD_CHECK(zquic_ack_record(&g_t, 2, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(zquic_ack_should_send(&g_t, 0) == 1); /* second eliciting packet */
    ZD_CHECK_OK(zquic_ack_build(&g_t, 0, 0, 0, 0, 0, &g_f));
    ZD_CHECK(zquic_ack_should_send(&g_t, 0) == 0);
}

static void test_ecn(void) {
    zquic_ack_init(&g_t);
    ZD_CHECK(zquic_ack_record(&g_t, 4, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK_OK(zquic_ack_build(&g_t, 1, 1, 10, 20, 30, &g_f));
    ZD_CHECK(g_f.type == ZQF_ACK_ECN && g_f.u.ack.has_ecn == 1);
    ZD_CHECK(g_f.u.ack.ect0 == 10 && g_f.u.ack.ect1 == 20 && g_f.u.ack.ecn_ce == 30);
    ZD_CHECK(g_f.u.ack.largest == 4 && g_f.u.ack.first_range == 0 && g_f.u.ack.range_count == 0);
}

static void test_overflow_truncates(void) {
    uint32_t i;
    int n, m;
    zquic_ack_init(&g_t);
    /* 70 isolated packet numbers 0, 2, ..., 138: more than the table holds */
    for (i = 0; i < 70; ++i)
        ZD_CHECK(zquic_ack_record(&g_t, 2ull * i, 1) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.count == ZQUIC_ACK_TRACK_MAX);
    ZD_CHECK(g_t.truncated == 1 && g_t.largest == 138);
    /* the highest ranges are kept; the lowest were discarded */
    ZD_CHECK(g_t.ranges[0].hi == 138);
    ZD_CHECK(g_t.ranges[ZQUIC_ACK_TRACK_MAX - 1].lo == 12);
    /* a packet below the kept window is not tracked any more */
    ZD_CHECK(zquic_ack_record(&g_t, 0, 0) == ZQUIC_ACK_NEW);
    ZD_CHECK(g_t.count == ZQUIC_ACK_TRACK_MAX);
    /* the frame is still encodable and decodes: 1 + 63 ranges */
    ZD_CHECK_OK(zquic_ack_build(&g_t, 0, 0, 0, 0, 0, &g_f));
    ZD_CHECK(g_f.u.ack.range_count == ZQUIC_ACK_TRACK_MAX - 1);
    n = zquic_frame_write(g_buf, sizeof(g_buf), &g_f);
    ZD_CHECK(n > 0);
    m = zquic_frame_parse(g_buf, (size_t)n, &g_g);
    ZD_CHECK(m == n && g_g.u.ack.range_count == ZQUIC_ACK_TRACK_MAX - 1);
}

void zd_test_zquic_ack_suite(void) {
    ZD_RUN(test_empty);
    ZD_RUN(test_worked_example);
    ZD_RUN(test_merge_and_duplicates);
    ZD_RUN(test_eliciting_policy);
    ZD_RUN(test_ecn);
    ZD_RUN(test_overflow_truncates);
}
