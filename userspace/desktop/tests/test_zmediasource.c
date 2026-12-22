#include "zeroos/desktop/zmediasource.h"
#include "test_harness.h"

/* zmediasource: SourceBuffer range/memory logic + ABR ladder controller. */

static void test_zms_ranges(void) {
    struct zms_sourcebuffer sb;
    struct zms_range out[8];
    int n;

    zms_sb_init(&sb, 1024 * 1024);
    ZD_CHECK_ERR(zms_sb_append(&sb, 100, 100, 10), ZMS_EINVAL);
    ZD_CHECK_ERR(zms_sb_append(&sb, 200, 100, 10), ZMS_EINVAL);

    /* merge adjacent */
    ZD_CHECK_OK(zms_sb_append(&sb, 0, 100, 100));
    ZD_CHECK_OK(zms_sb_append(&sb, 100, 200, 100));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 1);
    ZD_CHECK_EQ(out[0].start_ms, 0);
    ZD_CHECK_EQ(out[0].end_ms, 200);

    /* overlap folds in */
    ZD_CHECK_OK(zms_sb_append(&sb, 50, 150, 50));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 1);
    ZD_CHECK_EQ(out[0].end_ms, 200);

    /* gap -> second range, sorted */
    ZD_CHECK_OK(zms_sb_append(&sb, 300, 400, 100));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 2);
    ZD_CHECK_EQ(out[0].start_ms, 0);
    ZD_CHECK_EQ(out[1].start_ms, 300);

    /* out-of-order insert keeps sorting */
    ZD_CHECK_OK(zms_sb_append(&sb, 220, 260, 40));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 3);
    ZD_CHECK_EQ(out[1].start_ms, 220);
    ZD_CHECK_EQ(out[2].start_ms, 300);

    /* bridging insert merges all three */
    ZD_CHECK_OK(zms_sb_append(&sb, 150, 320, 10));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 1);
    ZD_CHECK_EQ(out[0].start_ms, 0);
    ZD_CHECK_EQ(out[0].end_ms, 400);

    /* remove the middle of a range -> two pieces */
    ZD_CHECK_OK(zms_sb_remove(&sb, 100, 200));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 2);
    ZD_CHECK_EQ(out[0].start_ms, 0);
    ZD_CHECK_EQ(out[0].end_ms, 100);
    ZD_CHECK_EQ(out[1].start_ms, 200);
    ZD_CHECK_EQ(out[1].end_ms, 400);

    /* remove a spanning range */
    ZD_CHECK_OK(zms_sb_remove(&sb, 0, 400));
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 0);
    ZD_CHECK_ERR(zms_sb_buffered(&sb, out, 0), ZMS_EINVAL);
}

static void test_zms_memory(void) {
    struct zms_sourcebuffer sb;
    struct zms_range out[8];
    int n;

    zms_sb_init(&sb, 1000);
    /* one segment bigger than the budget never lands */
    ZD_CHECK_ERR(zms_sb_append(&sb, 0, 10, 2000), ZMS_ENOSPC);

    ZD_CHECK_OK(zms_sb_append(&sb, 0, 100, 600));
    ZD_CHECK_OK(zms_sb_append(&sb, 200, 300, 600));
    /* oldest range evicted to fit */
    n = zms_sb_buffered(&sb, out, 8);
    ZD_CHECK_EQ(n, 1);
    ZD_CHECK_EQ(out[0].start_ms, 200);
    ZD_CHECK_EQ(sb.mem_used, 600u);
}

static void test_zms_abr_ladder(void) {
    static const int ladder[4] = {500, 1000, 2000, 4000};
    struct zms_abr a;
    int i, r;

    zms_abr_init(&a, ladder, 4, 0);
    ZD_CHECK_EQ(a.cur, 0);
    ZD_CHECK(!zms_abr_switch_pending(&a));

    /* 6000 kbps segments: step-up needs 3 stable + keyframe commit */
    for (i = 0; i < 3; i++) {
        r = zms_abr_on_segment(&a, 6000 * 1000 / 8, 1000, 0);
        ZD_CHECK_EQ(r, 0); /* still on rung 0 */
    }
    ZD_CHECK(zms_abr_switch_pending(&a));
    r = zms_abr_on_segment(&a, 6000 * 1000 / 8, 1000, 1); /* keyframe */
    ZD_CHECK_EQ(r, 3); /* committed to the 4000 kbps rung */
    ZD_CHECK(!zms_abr_switch_pending(&a));

    /* throughput crash: step-down is fast (EWMA + keyframe commit) */
    {
        int prev = 3;
        for (i = 0; i < 6; i++) {
            r = zms_abr_on_segment(&a, 20 * 1000 / 8, 1000, 1);
            ZD_CHECK(r <= prev); /* never steps up on a crash */
            prev = r;
        }
        ZD_CHECK_EQ(r, 0); /* bottom rung after the crash */
    }
}

static void test_zms_abr_noise(void) {
    static const int ladder[3] = {500, 1000, 2000};
    struct zms_abr a;
    int i, r, last;

    zms_abr_init(&a, ladder, 3, 1);
    last = a.cur;
    /* throughput jittering at 1500+/-5% (headroom over the 1000 kbps
     * rung past the 0.75 safety factor): no flapping */
    for (i = 0; i < 12; i++) {
        uint64_t bytes = ((i & 1) ? 1575 : 1425) * 1000 / 8;
        r = zms_abr_on_segment(&a, bytes, 1000, 1);
        ZD_CHECK_EQ(r, last);
    }
}

static void test_zms_abr_errors(void) {
    static const int ladder[2] = {500, 1000};
    struct zms_abr a;
    zms_abr_init(&a, ladder, 2, 5); /* clamped */
    ZD_CHECK_EQ(a.cur, 1);
    ZD_CHECK_ERR(zms_abr_on_segment(&a, 100, 0, 0), ZMS_EINVAL);
    ZD_CHECK_ERR(zms_abr_on_segment(&a, 100, -1, 0), ZMS_EINVAL);
    ZD_CHECK(!zms_abr_switch_pending(0));
}

static void suite(void) {
  ZD_RUN(test_zms_ranges);
  ZD_RUN(test_zms_memory);
  ZD_RUN(test_zms_abr_ladder);
  ZD_RUN(test_zms_abr_noise);
  ZD_RUN(test_zms_abr_errors);
}

void zd_test_zmediasource_suite(void) {
  zd_test_current = "zmediasource";
  suite();
}
