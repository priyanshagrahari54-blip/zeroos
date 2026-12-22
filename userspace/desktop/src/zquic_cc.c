#include <zeroos/desktop/zquic_cc.h>

#define ZQ_CC_ALL_ONES (~(uint64_t)0)

static uint64_t zq_min(uint64_t a, uint64_t b) { return a < b ? a : b; }
static uint64_t zq_max(uint64_t a, uint64_t b) { return a > b ? a : b; }

void zquic_cc_init(struct zquic_cc *cc) {
    zd_memset(cc, 0, sizeof(*cc));
    cc->max_datagram = ZQUIC_MAX_DATAGRAM;
    /* RFC 9002 7.2: min(10 * max_datagram, max(2 * max_datagram, 14720)) */
    cc->cwnd = zq_min(10u * cc->max_datagram,
                      zq_max(2u * cc->max_datagram, 14720u));
    cc->ssthresh = ZQ_CC_ALL_ONES;
}

uint64_t zquic_cc_available(const struct zquic_cc *cc) {
    return cc->cwnd > cc->bytes_in_flight ? cc->cwnd - cc->bytes_in_flight : 0;
}

void zquic_cc_on_sent(struct zquic_cc *cc, uint64_t bytes) {
    cc->bytes_in_flight += bytes;
}

void zquic_cc_on_ack(struct zquic_cc *cc, uint64_t acked_bytes, uint64_t largest_sent_us) {
    cc->bytes_in_flight = acked_bytes > cc->bytes_in_flight ? 0 : cc->bytes_in_flight - acked_bytes;
    if (cc->in_recovery) {
        /* packets sent before the recovery period began do not grow the window */
        if (largest_sent_us <= cc->recovery_start_us)
            return;
        cc->in_recovery = 0;
    }
    if (cc->cwnd < cc->ssthresh) {
        cc->cwnd += acked_bytes; /* slow start (RFC 9002 7.3.1) */
    } else {
        /* congestion avoidance: about one datagram per window (RFC 9002 7.3.3) */
        cc->cwnd += (uint64_t)cc->max_datagram * acked_bytes / cc->cwnd;
    }
}

void zquic_cc_on_loss(struct zquic_cc *cc, uint64_t lost_bytes, uint64_t largest_lost_sent_us,
                      uint64_t now_us) {
    cc->bytes_in_flight = lost_bytes > cc->bytes_in_flight ? 0 : cc->bytes_in_flight - lost_bytes;
    if (cc->in_recovery && largest_lost_sent_us <= cc->recovery_start_us)
        return; /* same congestion event */
    cc->in_recovery = 1;
    cc->recovery_start_us = now_us;
    cc->cwnd = zq_max(cc->cwnd / 2u, ZQUIC_MIN_WINDOW);
    cc->ssthresh = cc->cwnd;
}

void zquic_cc_on_persistent(struct zquic_cc *cc) {
    cc->cwnd = ZQUIC_MIN_WINDOW;
    cc->ssthresh = ZQUIC_MIN_WINDOW;
    cc->in_recovery = 0;
}

uint64_t zquic_pto_duration(const struct zquic_rtt *r, uint64_t max_ack_delay_us,
                            uint32_t pto_count) {
    uint64_t var = 4u * r->rttvar_us;
    uint64_t base, i;
    if (var < ZQUIC_GRANULARITY_US)
        var = ZQUIC_GRANULARITY_US;
    base = r->smoothed_us + var + max_ack_delay_us;
    for (i = 0; i < pto_count && i < 32u; ++i) {
        if (base > (ZQ_CC_ALL_ONES >> 1))
            return ZQ_CC_ALL_ONES;
        base <<= 1;
    }
    return base;
}

uint64_t zquic_pto_deadline(const struct zquic_rtt *r, uint64_t last_sent_us,
                            uint64_t max_ack_delay_us, uint32_t pto_count) {
    uint64_t d = zquic_pto_duration(r, max_ack_delay_us, pto_count);
    return d > ZQ_CC_ALL_ONES - last_sent_us ? ZQ_CC_ALL_ONES : last_sent_us + d;
}

int zquic_persistent_congestion(const struct zquic_rtt *r, uint64_t first_lost_us,
                                uint64_t last_lost_us, uint64_t max_ack_delay_us) {
    uint64_t var, dur;
    if (!r->has_sample || last_lost_us < first_lost_us)
        return 0;
    var = 4u * r->rttvar_us;
    if (var < ZQUIC_GRANULARITY_US)
        var = ZQUIC_GRANULARITY_US;
    /* RFC 9002 7.6.1: (smoothed + max(4*rttvar, granularity) + max_ack_delay) * 3 */
    dur = (r->smoothed_us + var + max_ack_delay_us) * ZQUIC_PERSISTENT_FACTOR;
    return last_lost_us - first_lost_us > dur;
}
