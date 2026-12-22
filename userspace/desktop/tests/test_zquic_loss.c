/* QUIC loss detection (zquic_loss).  Expected values come from the formulas in
 * RFC 9002 sections 5.3 and 6.1, worked out by hand in the comments below. */

#include <zeroos/desktop/zquic_loss.h>
#include "test_harness.h"

static struct zquic_space g_s;
static struct zquic_rtt g_r;
static struct zquic_frame g_ack;
static struct zquic_ack_outcome g_o;
static uint64_t g_lost[32];

static void mk_ack(struct zquic_frame *f, uint64_t largest, uint64_t first, uint32_t count,
                   const uint64_t *gaps, const uint64_t *lens) {
    uint32_t i;
    zd_memset(f, 0, sizeof(*f));
    f->type = ZQF_ACK;
    f->u.ack.largest = largest;
    f->u.ack.first_range = first;
    f->u.ack.range_count = count;
    for (i = 0; i < count; ++i) {
        f->u.ack.ranges[i].gap = gaps[i];
        f->u.ack.ranges[i].length = lens[i];
    }
}

static void send_n(struct zquic_space *s, uint32_t n, uint64_t t0, uint64_t step) {
    uint32_t i;
    uint64_t pn;
    for (i = 0; i < n; ++i)
        ZD_CHECK_OK(zquic_space_on_sent(s, t0 + i * step, 1200, 1, &pn));
}

static void test_rtt_estimator(void) {
    zquic_rtt_init(&g_r);
    ZD_CHECK(g_r.smoothed_us == ZQUIC_INITIAL_RTT_US && g_r.has_sample == 0);
    /* first sample: smoothed = latest, rttvar = latest / 2, min = latest */
    ZD_CHECK_OK(zquic_rtt_sample(&g_r, 100000, 0));
    ZD_CHECK(g_r.smoothed_us == 100000 && g_r.rttvar_us == 50000 && g_r.min_us == 100000);
    /* latest 120000, delay 10000: 120000 >= 100000 + 10000, so adjusted = 110000;
     * rttvar = (3*50000 + |100000 - 110000|) / 4 = 40000;
     * smoothed = (7*100000 + 110000) / 8 = 101250 */
    ZD_CHECK_OK(zquic_rtt_sample(&g_r, 120000, 10000));
    ZD_CHECK(g_r.smoothed_us == 101250 && g_r.rttvar_us == 40000 && g_r.min_us == 100000);
    /* latest 90000, delay 5000: new min 90000; 90000 < 90000 + 5000, so no
     * delay adjustment; rttvar = (3*40000 + |101250 - 90000|) / 4 = 32812;
     * smoothed = (7*101250 + 90000) / 8 = 99843 */
    ZD_CHECK_OK(zquic_rtt_sample(&g_r, 90000, 5000));
    ZD_CHECK(g_r.min_us == 90000 && g_r.smoothed_us == 99843 && g_r.rttvar_us == 32812);
    ZD_CHECK(zquic_rtt_sample(NULL, 1, 0) == -ZD_EINVAL);
}

static void test_send_and_ack_ranges(void) {
    uint64_t pn = 0, gaps[1] = {0}, lens[1] = {0};
    zquic_space_init(&g_s);
    send_n(&g_s, 5, 0, 1000);
    ZD_CHECK(g_s.count == 5 && g_s.bytes_in_flight == 6000);
    ZD_CHECK_OK(zquic_space_on_sent(&g_s, 5000, 100, 0, &pn));
    ZD_CHECK(pn == 5 && g_s.count == 6);
    /* ACK of packet 1 and packet 3: first range [3,3], then gap 0 len 0 -> [1,1] */
    mk_ack(&g_ack, 3, 0, 1, gaps, lens);
    ZD_CHECK_OK(zquic_space_on_ack(&g_s, &g_ack, 9000, 3, NULL, &g_o));
    ZD_CHECK(g_o.acked_count == 2 && g_o.acked_bytes == 2400);
    ZD_CHECK(g_s.count == 4 && g_s.bytes_in_flight == 6100 - 2400);
    ZD_CHECK(g_s.largest_acked == 3 && g_s.have_largest_acked == 1);
    ZD_CHECK(g_s.sent[0].pn == 0 && g_s.sent[1].pn == 2 && g_s.sent[2].pn == 4 && g_s.sent[3].pn == 5);
}

static void test_invalid_acks(void) {
    uint64_t gaps[1] = {0}, lens[1] = {0};
    zquic_space_init(&g_s);
    send_n(&g_s, 3, 0, 1000);
    /* acknowledges packet 3, which was never sent */
    mk_ack(&g_ack, 3, 0, 0, gaps, lens);
    ZD_CHECK_ERR(zquic_space_on_ack(&g_s, &g_ack, 5000, 3, NULL, &g_o), ZD_EINVAL);
    /* non-ACK frame */
    g_ack.type = ZQF_PING;
    ZD_CHECK_ERR(zquic_space_on_ack(&g_s, &g_ack, 5000, 3, NULL, &g_o), ZD_EINVAL);
    /* exponent above 20 */
    mk_ack(&g_ack, 1, 0, 0, gaps, lens);
    ZD_CHECK_ERR(zquic_space_on_ack(&g_s, &g_ack, 5000, 21, NULL, &g_o), ZD_EINVAL);
    ZD_CHECK(g_s.count == 3 && g_s.have_largest_acked == 0);
}

static void test_rtt_from_ack(void) {
    uint64_t gaps[1] = {0}, lens[1] = {0};
    zquic_rtt_init(&g_r);
    zquic_space_init(&g_s);
    send_n(&g_s, 1, 4000, 0);
    /* packet 0 sent at 4000, acked at 10000: latest RTT 6000, no delay */
    mk_ack(&g_ack, 0, 0, 0, gaps, lens);
    ZD_CHECK_OK(zquic_space_on_ack(&g_s, &g_ack, 10000, 3, &g_r, &g_o));
    ZD_CHECK(g_o.rtt_sampled == 1 && g_r.has_sample == 1 && g_r.smoothed_us == 6000);
    /* a non-ack-eliciting packet gives no RTT sample */
    zquic_space_init(&g_s);
    {
        uint64_t pn;
        ZD_CHECK_OK(zquic_space_on_sent(&g_s, 0, 100, 0, &pn));
    }
    zquic_rtt_init(&g_r);
    ZD_CHECK_OK(zquic_space_on_ack(&g_s, &g_ack, 9000, 3, &g_r, &g_o));
    ZD_CHECK(g_o.rtt_sampled == 0 && g_r.has_sample == 0);
}

static void test_loss_by_packet_threshold(void) {
    uint64_t gaps[1] = {0}, lens[1] = {0};
    uint32_t n = 0;
    zquic_space_init(&g_s);
    send_n(&g_s, 6, 0, 0);
    /* ack packet 4 only, at a time too early for the time threshold */
    mk_ack(&g_ack, 4, 0, 0, gaps, lens);
    ZD_CHECK_OK(zquic_space_on_ack(&g_s, &g_ack, 1000, 3, NULL, &g_o));
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 1000, NULL, g_lost, 32, &n));
    /* 4 >= 0 + 3 and 4 >= 1 + 3 are lost; 4 >= 2 + 3 is not */
    ZD_CHECK(n == 2 && g_lost[0] == 0 && g_lost[1] == 1);
    ZD_CHECK(g_s.count == 3 && g_s.sent[0].pn == 2);
    ZD_CHECK(g_s.bytes_in_flight == 3 * 1200);
}

static void test_loss_by_time(void) {
    uint64_t gaps[1] = {0}, lens[1] = {0};
    struct zquic_rtt r;
    uint64_t pn = 0;
    uint32_t n = 0;
    zquic_space_init(&g_s);
    zquic_rtt_init(&r);
    ZD_CHECK_OK(zquic_space_on_sent(&g_s, 0, 1200, 1, &pn));      /* packet 0 at t=0 */
    ZD_CHECK_OK(zquic_space_on_sent(&g_s, 50000, 1200, 1, &pn));  /* packet 1 at t=50000 */
    /* ack packet 1 at 60000: latest RTT 10000, so max(smoothed, latest) = 10000,
     * loss delay = 9/8 * 10000 = 11250 */
    mk_ack(&g_ack, 1, 0, 0, gaps, lens);
    ZD_CHECK_OK(zquic_space_on_ack(&g_s, &g_ack, 60000, 3, &r, &g_o));
    ZD_CHECK(g_o.rtt_sampled == 1);
    /* packet 0 is only 1 behind: not lost by packets, and not yet by time */
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 10000, &r, g_lost, 32, &n));
    ZD_CHECK(n == 0 && g_s.count == 1);
    /* at 60000, 0 + 11250 <= 60000 */
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 60000, &r, g_lost, 32, &n));
    ZD_CHECK(n == 1 && g_lost[0] == 0 && g_s.count == 0 && g_s.bytes_in_flight == 0);
}

static void test_loss_cap(void) {
    uint64_t gaps[1] = {0}, lens[1] = {0};
    uint32_t n = 0;
    zquic_space_init(&g_s);
    send_n(&g_s, 10, 0, 0);
    mk_ack(&g_ack, 9, 0, 0, gaps, lens);
    ZD_CHECK_OK(zquic_space_on_ack(&g_s, &g_ack, 1000, 3, NULL, &g_o));
    /* packets 0..6 are lost by the packet threshold; cap 3 reports them in batches */
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 1000, NULL, g_lost, 3, &n));
    ZD_CHECK(n == 3 && g_lost[0] == 0 && g_lost[2] == 2);
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 1000, NULL, g_lost, 3, &n));
    ZD_CHECK(n == 3 && g_lost[0] == 3 && g_lost[2] == 5);
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 1000, NULL, g_lost, 3, &n));
    ZD_CHECK(n == 1 && g_lost[0] == 6);
    ZD_CHECK_OK(zquic_space_detect_loss(&g_s, 1000, NULL, g_lost, 3, &n));
    ZD_CHECK(n == 0);
}

static void test_in_flight_limit(void) {
    uint64_t pn = 0;
    uint32_t i;
    zquic_space_init(&g_s);
    for (i = 0; i < ZQUIC_INFLIGHT_MAX; ++i)
        ZD_CHECK_OK(zquic_space_on_sent(&g_s, i, 10, 1, &pn));
    ZD_CHECK(g_s.count == ZQUIC_INFLIGHT_MAX && g_s.bytes_in_flight == 10 * ZQUIC_INFLIGHT_MAX);
    ZD_CHECK_ERR(zquic_space_on_sent(&g_s, 0, 10, 1, &pn), ZD_EOVERFLOW);
    ZD_CHECK(zquic_space_on_sent(&g_s, 0, 10, 1, NULL) == -ZD_EINVAL);
}

void zd_test_zquic_loss_suite(void) {
    ZD_RUN(test_rtt_estimator);
    ZD_RUN(test_send_and_ack_ranges);
    ZD_RUN(test_invalid_acks);
    ZD_RUN(test_rtt_from_ack);
    ZD_RUN(test_loss_by_packet_threshold);
    ZD_RUN(test_loss_by_time);
    ZD_RUN(test_loss_cap);
    ZD_RUN(test_in_flight_limit);
}
