#ifndef ZEROOS_DESKTOP_ZQUIC_ACK_H
#define ZEROOS_DESKTOP_ZQUIC_ACK_H

/* Receive-side packet number tracking for one packet number space (RFC 9000
 * section 13.2).  Keeps the received packet numbers as a fixed pool of ranges,
 * decides when an ACK should be sent (RFC 9002 section 6.1.2: every second
 * ack-eliciting packet, or sooner on demand) and builds the ACK frame.
 *
 * Memory is a fixed array (no heap).  When more than ZQUIC_ACK_TRACK_MAX
 * disjoint ranges are held, the lowest range is discarded and the tracker is
 * flagged `truncated`; RFC 9000 13.2.4 allows this, and a peer that depends on
 * the discarded ranges will retransmit. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zquic_frame.h>

#define ZQUIC_ACK_TRACK_MAX 64u /* ranges kept; the ACK frame can carry 1 + 63 */
#define ZQUIC_ACK_EVERY 2u      /* RFC 9002 6.1.2: ack every 2nd eliciting packet */

struct zquic_ack_range_pair {
    uint64_t lo, hi; /* inclusive */
};

struct zquic_ack_tracker {
    struct zquic_ack_range_pair ranges[ZQUIC_ACK_TRACK_MAX]; /* descending by packet number */
    uint32_t count;
    uint32_t eliciting_pending; /* ack-eliciting packets since the last ACK */
    int truncated;              /* lowest ranges were discarded at some point */
    int have_largest;
    uint64_t largest;
};

enum zquic_ack_result {
    ZQUIC_ACK_NEW = 0,       /* packet number recorded */
    ZQUIC_ACK_DUPLICATE = 1, /* already recorded: a duplicate packet */
};

void zquic_ack_init(struct zquic_ack_tracker *t);

/* Records a received packet number.  ack_eliciting is non-zero for packets
 * that carry anything other than ACK and PADDING (RFC 9002 2). */
int zquic_ack_record(struct zquic_ack_tracker *t, uint64_t pn, int ack_eliciting);

/* Non-zero when an ACK should go out now: ZQUIC_ACK_EVERY eliciting packets are
 * pending, or force is set (for example on a reordered packet that
 * creates a gap). */
int zquic_ack_should_send(const struct zquic_ack_tracker *t, int force);

/* Largest packet number received, or -ZD_ESTATE when none was recorded. */
int zquic_ack_largest(const struct zquic_ack_tracker *t, uint64_t *largest);

/* Fills f with an ACK frame covering every recorded range (f->type is ZQF_ACK,
 * or ZQF_ACK_ECN when ecn is non-zero, in which case the ECN counters are
 * taken from ect0/ect1/ce).  delay is the ACK Delay field, already scaled by
 * the caller.  Clears the pending count.  Returns 0, or -ZD_ESTATE when nothing
 * has been recorded. */
int zquic_ack_build(struct zquic_ack_tracker *t, uint64_t delay, int ecn,
                    uint64_t ect0, uint64_t ect1, uint64_t ce, struct zquic_frame *f);

#endif
