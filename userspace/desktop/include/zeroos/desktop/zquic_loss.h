#ifndef ZEROOS_DESKTOP_ZQUIC_LOSS_H
#define ZEROOS_DESKTOP_ZQUIC_LOSS_H

/* QUIC loss detection for one packet number space (RFC 9002 sections 5, 6.1).
 * Tracks packets sent (fixed pool, no heap), processes ACK frames to mark
 * packets acknowledged, samples RTT, and declares packets lost by the packet
 * threshold (3) or the time threshold (9/8 of max(smoothed, latest) RTT).
 *
 * Time is an explicit input in microseconds; nothing here reads a clock.
 * Not covered yet: probe timeouts (PTO), persistent congestion, congestion
 * control, and key-phase or ECN validation. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic_frame.h>

#define ZQUIC_INFLIGHT_MAX 128u       /* packets in flight per space */
#define ZQUIC_PKT_THRESHOLD 3u        /* RFC 9002 6.1.1 */
#define ZQUIC_GRANULARITY_US 1000u    /* RFC 9002 6.1.2 kGranularity */
#define ZQUIC_INITIAL_RTT_US 333000u  /* RFC 9002 6.2.2 */

struct zquic_rtt {
    uint64_t smoothed_us;
    uint64_t rttvar_us;
    uint64_t min_us;
    uint64_t latest_us;
    int has_sample;
};

struct zquic_sent {
    uint64_t pn;
    uint64_t sent_us;
    uint32_t bytes;
    int ack_eliciting;
};

struct zquic_space {
    uint64_t next_pn;
    uint64_t largest_acked;
    int have_largest_acked;
    uint64_t bytes_in_flight;
    uint32_t count;
    struct zquic_sent sent[ZQUIC_INFLIGHT_MAX]; /* ascending by pn */
};

struct zquic_ack_outcome {
    uint64_t acked_bytes;
    uint32_t acked_count;
    int rtt_sampled;
};

void zquic_rtt_init(struct zquic_rtt *r);

/* RFC 9002 5.3.  latest_us is the RTT of the largest newly acknowledged
 * ack-eliciting packet; ack_delay_us is the decoded ACK Delay.  Returns 0. */
int zquic_rtt_sample(struct zquic_rtt *r, uint64_t latest_us, uint64_t ack_delay_us);

void zquic_space_init(struct zquic_space *s);

/* Records one packet about to be sent and returns its packet number in *pn.
 * -ZD_EOVERFLOW when ZQUIC_INFLIGHT_MAX packets are already in flight. */
int zquic_space_on_sent(struct zquic_space *s, uint64_t now_us, uint32_t bytes,
                        int ack_eliciting, uint64_t *pn);

/* Processes an ACK or ACK_ECN frame at time now_us.  ack_delay_exponent is the
 * transport parameter (default 3).  Acknowledged packets leave the in-flight
 * set.  An RTT sample is taken when the largest acknowledged packet is
 * ack-eliciting and newly acknowledged, and rtt is non-NULL.  Returns 0,
 * -ZD_EINVAL for a non-ACK frame or an ACK of a packet never sent, or
 * -ZD_EINVAL for an exponent above 20. */
int zquic_space_on_ack(struct zquic_space *s, const struct zquic_frame *ack,
                       uint64_t now_us, uint32_t ack_delay_exponent,
                       struct zquic_rtt *rtt, struct zquic_ack_outcome *out);

/* Declares packets lost (RFC 9002 6.1), removes them from the in-flight set and
 * writes their numbers to lost_pns (at most cap).  *n_lost is the count written.
 * If more packets are lost than cap fit, the rest stay in flight and are
 * reported by the next call.  rtt may be NULL (initial RTT is used). */
int zquic_space_detect_loss(struct zquic_space *s, uint64_t now_us, const struct zquic_rtt *rtt,
                            uint64_t *lost_pns, uint32_t cap, uint32_t *n_lost);

#endif
