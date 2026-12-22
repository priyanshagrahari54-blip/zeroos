#include <zeroos/desktop/zquic_loss.h>

#define ACK_RANGES_TOTAL (ZQUIC_ACK_RANGES_MAX + 1u)

static uint64_t u64_min(uint64_t a, uint64_t b) { return a < b ? a : b; }
static uint64_t u64_max(uint64_t a, uint64_t b) { return a > b ? a : b; }

void zquic_rtt_init(struct zquic_rtt *r) {
    if (!r)
        return;
    zd_memset(r, 0, sizeof(*r));
    r->smoothed_us = ZQUIC_INITIAL_RTT_US;
    r->rttvar_us = ZQUIC_INITIAL_RTT_US / 2;
    r->min_us = 0;
    r->latest_us = 0;
}

int zquic_rtt_sample(struct zquic_rtt *r, uint64_t latest_us, uint64_t ack_delay_us) {
    uint64_t adjusted, var;
    if (!r)
        return -ZD_EINVAL;
    r->latest_us = latest_us;
    if (!r->has_sample) {
        /* RFC 9002 5.3: first sample initialises everything */
        r->smoothed_us = latest_us;
        r->rttvar_us = latest_us / 2;
        r->min_us = latest_us;
        r->has_sample = 1;
        return 0;
    }
    r->min_us = u64_min(r->min_us, latest_us);
    adjusted = latest_us;
    /* ack delay is only subtracted when it cannot push the sample below min */
    if (latest_us >= r->min_us + ack_delay_us)
        adjusted = latest_us - ack_delay_us;
    var = r->smoothed_us > adjusted ? r->smoothed_us - adjusted : adjusted - r->smoothed_us;
    r->rttvar_us = (3 * r->rttvar_us + var) / 4;
    r->smoothed_us = (7 * r->smoothed_us + adjusted) / 8;
    return 0;
}

void zquic_space_init(struct zquic_space *s) {
    if (!s)
        return;
    zd_memset(s, 0, sizeof(*s));
}

int zquic_space_on_sent(struct zquic_space *s, uint64_t now_us, uint32_t bytes,
                        int ack_eliciting, uint64_t *pn) {
    struct zquic_sent *e;
    if (!s || !pn)
        return -ZD_EINVAL;
    if (s->count == ZQUIC_INFLIGHT_MAX)
        return -ZD_EOVERFLOW;
    e = &s->sent[s->count++];
    e->pn = s->next_pn;
    e->sent_us = now_us;
    e->bytes = bytes;
    e->ack_eliciting = ack_eliciting ? 1 : 0;
    s->bytes_in_flight += bytes;
    *pn = s->next_pn++;
    return 0;
}

/* Removes entries[i] while keeping ascending order. */
static void remove_at(struct zquic_space *s, uint32_t i) {
    uint32_t j;
    s->bytes_in_flight -= s->sent[i].bytes;
    for (j = i; j + 1 < s->count; ++j)
        s->sent[j] = s->sent[j + 1];
    s->count--;
}

int zquic_space_on_ack(struct zquic_space *s, const struct zquic_frame *ack,
                       uint64_t now_us, uint32_t ack_delay_exponent,
                       struct zquic_rtt *rtt, struct zquic_ack_outcome *out) {
    struct { uint64_t lo, hi; } rs[ACK_RANGES_TOTAL];
    uint64_t largest, cur, ack_delay_us, latest = 0;
    uint32_t n = 0, i, k, idx;
    int got_latest = 0, latest_eliciting = 0;
    if (!s || !ack || !out)
        return -ZD_EINVAL;
    if (ack->type != ZQF_ACK && ack->type != ZQF_ACK_ECN)
        return -ZD_EINVAL;
    if (ack_delay_exponent > 20)
        return -ZD_EINVAL;
    zd_memset(out, 0, sizeof(*out));

    largest = ack->u.ack.largest;
    if (largest >= s->next_pn)
        return -ZD_EINVAL; /* acknowledges a packet never sent */
    if (ack->u.ack.first_range > largest)
        return -ZD_EINVAL;

    /* decode the ranges (RFC 9000 19.3.1), descending */
    rs[n].hi = largest;
    rs[n].lo = largest - ack->u.ack.first_range;
    n++;
    cur = rs[0].lo;
    for (i = 0; i < ack->u.ack.range_count && i < ZQUIC_ACK_RANGES_MAX; ++i) {
        uint64_t nl;
        if (cur < ack->u.ack.ranges[i].gap + 2)
            return -ZD_EINVAL;
        nl = cur - ack->u.ack.ranges[i].gap - 2;
        if (nl < ack->u.ack.ranges[i].length)
            return -ZD_EINVAL;
        rs[n].hi = nl;
        rs[n].lo = nl - ack->u.ack.ranges[i].length;
        n++;
        cur = rs[n - 1].lo;
    }

    /* mark acknowledged packets; sent[] is ascending so walk it once */
    idx = 0;
    while (idx < s->count) {
        struct zquic_sent *e = &s->sent[idx];
        int hit = 0;
        for (k = 0; k < n && !hit; ++k)
            if (e->pn >= rs[k].lo && e->pn <= rs[k].hi)
                hit = 1;
        if (!hit) {
            idx++;
            continue;
        }
        out->acked_bytes += e->bytes;
        out->acked_count++;
        if (e->pn == largest) {
            got_latest = 1;
            latest_eliciting = e->ack_eliciting;
            latest = now_us >= e->sent_us ? now_us - e->sent_us : 0;
        }
        remove_at(s, idx);
    }

    if (!s->have_largest_acked || largest > s->largest_acked) {
        s->largest_acked = largest;
        s->have_largest_acked = 1;
    }

    /* shift without overflow: a huge encoded delay saturates */
    ack_delay_us = ack->u.ack.delay > ((~(uint64_t)0) >> ack_delay_exponent)
                       ? (~(uint64_t)0)
                       : ack->u.ack.delay << ack_delay_exponent;
    if (rtt && got_latest && latest_eliciting) {
        zquic_rtt_sample(rtt, latest, ack_delay_us);
        out->rtt_sampled = 1;
    }
    return 0;
}

int zquic_space_detect_loss(struct zquic_space *s, uint64_t now_us, const struct zquic_rtt *rtt,
                            uint64_t *lost_pns, uint32_t cap, uint32_t *n_lost) {
    uint64_t max_rtt, loss_delay;
    uint32_t idx = 0, lost = 0;
    if (!s || (!lost_pns && cap) || !n_lost)
        return -ZD_EINVAL;
    *n_lost = 0;
    if (!s->have_largest_acked)
        return 0;

    if (rtt && rtt->has_sample)
        max_rtt = u64_max(rtt->smoothed_us, rtt->latest_us);
    else
        max_rtt = ZQUIC_INITIAL_RTT_US;
    loss_delay = max_rtt + max_rtt / 8; /* 9/8 */
    loss_delay = u64_max(loss_delay, ZQUIC_GRANULARITY_US);

    while (idx < s->count) {
        struct zquic_sent *e = &s->sent[idx];
        int by_packets, by_time;
        if (e->pn > s->largest_acked) {
            idx++;
            continue;
        }
        by_packets = s->largest_acked >= e->pn + ZQUIC_PKT_THRESHOLD;
        by_time = e->sent_us + loss_delay <= now_us;
        if (!by_packets && !by_time) {
            idx++;
            continue;
        }
        if (lost >= cap)
            break; /* the rest are reported by a later call */
        lost_pns[lost++] = e->pn;
        remove_at(s, idx);
    }
    *n_lost = lost;
    return 0;
}
