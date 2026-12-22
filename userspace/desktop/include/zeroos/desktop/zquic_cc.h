#ifndef ZEROOS_DESKTOP_ZQUIC_CC_H
#define ZEROOS_DESKTOP_ZQUIC_CC_H

/* QUIC congestion control and probe timeout arithmetic (RFC 9002 sections
 * 6.2, 7, 7.6).  NewReno-style window: slow start, congestion avoidance, one
 * halving per recovery period, and collapse to the minimum window on
 * persistent congestion.  Sans-IO: all times are explicit microseconds, and
 * nothing here allocates or reads a clock. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic_loss.h>

#define ZQUIC_MAX_DATAGRAM 1200u         /* RFC 9000 14.1 minimum */
#define ZQUIC_MIN_WINDOW (2u * ZQUIC_MAX_DATAGRAM)
#define ZQUIC_PERSISTENT_FACTOR 3u       /* RFC 9002 7.6.1 kPersistentCongestionThreshold */

struct zquic_cc {
    uint64_t cwnd;
    uint64_t ssthresh;
    uint64_t bytes_in_flight;
    uint64_t recovery_start_us; /* send time of the newest packet at congestion */
    int in_recovery;
    uint32_t max_datagram;
};

void zquic_cc_init(struct zquic_cc *cc);

/* Bytes that may still be sent: cwnd minus bytes in flight, clamped at 0. */
uint64_t zquic_cc_available(const struct zquic_cc *cc);

/* A packet of bytes was sent (ack-eliciting or not). */
void zquic_cc_on_sent(struct zquic_cc *cc, uint64_t bytes);

/* Newly acknowledged bytes.  largest_sent_us is the send time of the largest
 * newly acknowledged packet.  Growth is suppressed for packets sent before the
 * current recovery period started (RFC 9002 7.3.2). */
void zquic_cc_on_ack(struct zquic_cc *cc, uint64_t acked_bytes, uint64_t largest_sent_us);

/* Bytes declared lost.  largest_lost_sent_us is the send time of the newest
 * lost packet.  Opens a new recovery period (one halving) unless that packet
 * was sent inside the current one (RFC 9002 7.3.2). */
void zquic_cc_on_loss(struct zquic_cc *cc, uint64_t lost_bytes, uint64_t largest_lost_sent_us,
                      uint64_t now_us);

/* Persistent congestion declared (RFC 9002 7.6.2): window = minimum window. */
void zquic_cc_on_persistent(struct zquic_cc *cc);

/* Probe timeout duration (RFC 9002 6.2.1): smoothed + max(4*rttvar, granularity)
 * + max_ack_delay, doubled pto_count times.  Saturates at UINT64_MAX-like cap. */
uint64_t zquic_pto_duration(const struct zquic_rtt *r, uint64_t max_ack_delay_us,
                            uint32_t pto_count);

/* Absolute PTO deadline for the last ack-eliciting packet sent at last_sent_us. */
uint64_t zquic_pto_deadline(const struct zquic_rtt *r, uint64_t last_sent_us,
                            uint64_t max_ack_delay_us, uint32_t pto_count);

/* Persistent congestion test (RFC 9002 7.6.2) over the span from the earliest
 * to the latest lost ack-eliciting packet.  Requires an RTT sample.  Returns 1
 * when the span exceeds the persistent congestion duration, else 0. */
int zquic_persistent_congestion(const struct zquic_rtt *r, uint64_t first_lost_us,
                                uint64_t last_lost_us, uint64_t max_ack_delay_us);

#endif
