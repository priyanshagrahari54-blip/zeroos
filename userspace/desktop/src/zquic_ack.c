#include <zeroos/desktop/zquic_ack.h>

void zquic_ack_init(struct zquic_ack_tracker *t) {
    if (!t)
        return;
    zd_memset(t, 0, sizeof(*t));
}

int zquic_ack_record(struct zquic_ack_tracker *t, uint64_t pn, int ack_eliciting) {
    uint32_t p = 0, i;
    int a, b;
    if (!t)
        return -ZD_EINVAL;
    if (pn > ZQUIC_VARINT_MAX)
        return -ZD_EINVAL;

    /* p = first range whose upper bound is below pn (ranges are descending);
     * ranges[p - 1], if it exists, is the one that may contain pn */
    while (p < t->count && t->ranges[p].hi >= pn)
        ++p;
    if (p > 0 && t->ranges[p - 1].lo <= pn)
        return ZQUIC_ACK_DUPLICATE;

    a = (p > 0 && t->ranges[p - 1].lo == pn + 1);
    b = (p < t->count && t->ranges[p].hi + 1 == pn);
    if (a && b) {
        t->ranges[p].hi = t->ranges[p - 1].hi;
        for (i = p - 1; i + 1 < t->count; ++i)
            t->ranges[i] = t->ranges[i + 1];
        t->count--;
    } else if (a) {
        t->ranges[p - 1].lo = pn;
    } else if (b) {
        t->ranges[p].hi = pn;
    } else {
        if (t->count == ZQUIC_ACK_TRACK_MAX) {
            /* table full: the lowest range is discarded (RFC 9000 13.2.4) */
            t->truncated = 1;
            if (p == t->count) {
                /* pn is below every tracked range: nothing to keep it against */
                goto bookkeeping;
            }
            t->count--;
        }
        for (i = t->count; i > p; --i)
            t->ranges[i] = t->ranges[i - 1];
        t->ranges[p].lo = pn;
        t->ranges[p].hi = pn;
        t->count++;
    }

bookkeeping:
    if (!t->have_largest || pn > t->largest) {
        t->largest = pn;
        t->have_largest = 1;
    }
    if (ack_eliciting)
        t->eliciting_pending++;
    return ZQUIC_ACK_NEW;
}

int zquic_ack_should_send(const struct zquic_ack_tracker *t, int force) {
    if (!t)
        return 0;
    return force || t->eliciting_pending >= ZQUIC_ACK_EVERY;
}

int zquic_ack_largest(const struct zquic_ack_tracker *t, uint64_t *largest) {
    if (!t || !largest)
        return -ZD_EINVAL;
    if (!t->have_largest)
        return -ZD_ESTATE;
    *largest = t->largest;
    return 0;
}

int zquic_ack_build(struct zquic_ack_tracker *t, uint64_t delay, int ecn,
                    uint64_t ect0, uint64_t ect1, uint64_t ce, struct zquic_frame *f) {
    uint32_t i;
    if (!t || !f)
        return -ZD_EINVAL;
    if (t->count == 0)
        return -ZD_ESTATE;
    zd_memset(f, 0, sizeof(*f));
    f->type = ecn ? ZQF_ACK_ECN : ZQF_ACK;
    f->u.ack.largest = t->ranges[0].hi;
    f->u.ack.delay = delay;
    f->u.ack.first_range = t->ranges[0].hi - t->ranges[0].lo;
    f->u.ack.range_count = t->count - 1;
    /* RFC 9000 19.3.1: gap = unacknowledged packets between ranges, minus one;
     * length = acknowledged packets in the range, minus one.  Adjacent ranges
     * are merged, so prev.lo >= cur.hi + 2 always holds here. */
    for (i = 1; i < t->count; ++i) {
        struct zquic_ack_range_pair prev = t->ranges[i - 1], cur = t->ranges[i];
        f->u.ack.ranges[i - 1].gap = prev.lo - cur.hi - 2;
        f->u.ack.ranges[i - 1].length = cur.hi - cur.lo;
    }
    if (ecn) {
        f->u.ack.has_ecn = 1;
        f->u.ack.ect0 = ect0;
        f->u.ack.ect1 = ect1;
        f->u.ack.ecn_ce = ce;
    }
    t->eliciting_pending = 0;
    return 0;
}
