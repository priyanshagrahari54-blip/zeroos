/* QUIC congestion control and PTO (zquic_cc).  Expected values follow
 * RFC 9002 sections 6.2, 7.2, 7.3, 7.6 and are worked out in the comments. */

#include <zeroos/desktop/zquic_cc.h>
#include "test_harness.h"

static struct zquic_cc g_cc;
static struct zquic_rtt g_r;

static void test_initial_window(void) {
    zquic_cc_init(&g_cc);
    /* min(10*1200, max(2*1200, 14720)) = min(12000, 14720) = 12000 */
    ZD_CHECK(g_cc.cwnd == 12000);
    ZD_CHECK(g_cc.ssthresh == (~(uint64_t)0));
    ZD_CHECK(zquic_cc_available(&g_cc) == 12000);
    zquic_cc_on_sent(&g_cc, 1200);
    ZD_CHECK(zquic_cc_available(&g_cc) == 10800);
}

static void test_slow_start(void) {
    zquic_cc_init(&g_cc);
    zquic_cc_on_sent(&g_cc, 2400);
    /* ack 2400 bytes in slow start: cwnd grows by the acked bytes */
    zquic_cc_on_ack(&g_cc, 2400, 1000);
    ZD_CHECK(g_cc.cwnd == 14400);
    ZD_CHECK(g_cc.bytes_in_flight == 0);
}

static void test_loss_halves_once_per_event(void) {
    zquic_cc_init(&g_cc);
    zquic_cc_on_sent(&g_cc, 6000);
    /* loss of a packet sent at t=5000 opens recovery at now=9000: 12000/2 = 6000 */
    zquic_cc_on_loss(&g_cc, 1200, 5000, 9000);
    ZD_CHECK(g_cc.cwnd == 6000 && g_cc.ssthresh == 6000);
    ZD_CHECK(g_cc.bytes_in_flight == 4800);
    ZD_CHECK(g_cc.in_recovery == 1 && g_cc.recovery_start_us == 9000);
    /* a second loss of a packet sent before recovery began: same event, no halving */
    zquic_cc_on_loss(&g_cc, 1200, 8000, 9500);
    ZD_CHECK(g_cc.cwnd == 6000);
    ZD_CHECK(g_cc.recovery_start_us == 9000);
}

static void test_no_growth_in_recovery(void) {
    zquic_cc_init(&g_cc);
    zquic_cc_on_sent(&g_cc, 2400);
    zquic_cc_on_loss(&g_cc, 0, 1000, 9000); /* cwnd 6000, in recovery from 9000 */
    ZD_CHECK(g_cc.cwnd == 6000);
    /* acked packet was sent before recovery started: window must not grow */
    zquic_cc_on_ack(&g_cc, 1200, 8000);
    ZD_CHECK(g_cc.cwnd == 6000);
    /* acked packet sent after recovery started: growth resumes, recovery ends.
     * cwnd == ssthresh (6000), so congestion avoidance: 1200*1200/6000 = 240 */
    zquic_cc_on_sent(&g_cc, 1200);
    zquic_cc_on_ack(&g_cc, 1200, 9500);
    ZD_CHECK(g_cc.cwnd == 6240 && g_cc.in_recovery == 0);
}

static void test_congestion_avoidance(void) {
    zquic_cc_init(&g_cc);
    g_cc.cwnd = 12000;
    g_cc.ssthresh = 6000; /* above ssthresh: linear growth */
    zquic_cc_on_sent(&g_cc, 1200);
    /* 1200 * 1200 / 12000 = 120 bytes per acked packet */
    zquic_cc_on_ack(&g_cc, 1200, 1000);
    ZD_CHECK(g_cc.cwnd == 12120);
}

static void test_floor_and_persistent(void) {
    zquic_cc_init(&g_cc);
    g_cc.cwnd = 2400;
    zquic_cc_on_loss(&g_cc, 0, 100, 200);
    /* halving 2400 gives 1200, but the floor is 2*1200 */
    ZD_CHECK(g_cc.cwnd == ZQUIC_MIN_WINDOW);
    g_cc.cwnd = 50000;
    zquic_cc_on_persistent(&g_cc);
    ZD_CHECK(g_cc.cwnd == ZQUIC_MIN_WINDOW && g_cc.in_recovery == 0);
}

static void test_pto(void) {
    zquic_rtt_init(&g_r);
    /* no sample yet: smoothed 333000, rttvar 166500, 4*rttvar = 666000,
     * duration = 333000 + 666000 + 25000 max_ack_delay = 1024000 */
    ZD_CHECK(zquic_pto_duration(&g_r, 25000, 0) == 1024000);
    ZD_CHECK(zquic_pto_duration(&g_r, 25000, 1) == 2048000);
    ZD_CHECK(zquic_pto_deadline(&g_r, 1000000, 25000, 0) == 2024000);
    /* a sample of 100000 (rttvar 50000): 100000 + 200000 + 0 = 300000 */
    ZD_CHECK_OK(zquic_rtt_sample(&g_r, 100000, 0));
    ZD_CHECK(zquic_pto_duration(&g_r, 0, 0) == 300000);
    /* rttvar tiny: granularity floor applies to the variance term */
    g_r.rttvar_us = 10;
    ZD_CHECK(zquic_pto_duration(&g_r, 0, 0) == 100000 + ZQUIC_GRANULARITY_US);
}

static void test_persistent_congestion(void) {
    zquic_rtt_init(&g_r);
    /* no sample: never persistent */
    ZD_CHECK(zquic_persistent_congestion(&g_r, 0, ~(uint64_t)0 >> 2, 0) == 0);
    ZD_CHECK_OK(zquic_rtt_sample(&g_r, 100000, 0)); /* smoothed 100000, rttvar 50000 */
    /* duration = (100000 + 200000 + 0) * 3 = 900000 */
    ZD_CHECK(zquic_persistent_congestion(&g_r, 0, 900000, 0) == 0);
    ZD_CHECK(zquic_persistent_congestion(&g_r, 0, 900001, 0) == 1);
    /* inverted span is rejected */
    ZD_CHECK(zquic_persistent_congestion(&g_r, 500, 100, 0) == 0);
}

void zd_test_zquic_cc_suite(void) {
    ZD_RUN(test_initial_window);
    ZD_RUN(test_slow_start);
    ZD_RUN(test_loss_halves_once_per_event);
    ZD_RUN(test_no_growth_in_recovery);
    ZD_RUN(test_congestion_avoidance);
    ZD_RUN(test_floor_and_persistent);
    ZD_RUN(test_pto);
    ZD_RUN(test_persistent_congestion);
}
