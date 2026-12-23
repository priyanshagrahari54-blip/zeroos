#include "zbench.h"

void zbench_reset(struct zbench_series *s) {
    if (!s)
        return;
    s->count = 0ULL;
    s->min_ns = 0ULL;
    s->max_ns = 0ULL;
    s->sum_ns = 0ULL;
    s->last_ns = 0ULL;
    s->overflow_count = 0ULL;
    for (uint32_t i = 0; i < ZBENCH_HIST_BUCKETS; ++i)
        s->buckets[i] = 0U;
}

static uint32_t bucket_for_ns(uint64_t delta_ns) {
    /* Bucket 0: <1us, 1: <2us, 2: <4us, ... 14: <16.384ms, 15: >=16.384ms */
    uint64_t bound = 1000ULL;
    for (uint32_t i = 0; i < ZBENCH_HIST_BUCKETS - 1U; ++i) {
        if (delta_ns < bound)
            return i;
        bound <<= 1;
    }
    return ZBENCH_HIST_BUCKETS - 1U;
}

int zbench_record_ns(struct zbench_series *s, uint64_t delta_ns) {
    if (!s)
        return -1;
    if (s->count == 0ULL) {
        s->min_ns = delta_ns;
        s->max_ns = delta_ns;
    } else {
        if (delta_ns < s->min_ns)
            s->min_ns = delta_ns;
        if (delta_ns > s->max_ns)
            s->max_ns = delta_ns;
    }
    if (s->sum_ns > (0xFFFFFFFFFFFFFFFFULL - delta_ns))
        s->overflow_count++;
    else
        s->sum_ns += delta_ns;
    s->last_ns = delta_ns;
    s->count++;
    uint32_t b = bucket_for_ns(delta_ns);
    if (s->buckets[b] < 0xFFFFFFFFU)
        s->buckets[b]++;
    return 0;
}

uint64_t zbench_avg_ns(const struct zbench_series *s) {
    if (!s || s->count == 0ULL || s->overflow_count > 0ULL)
        return 0ULL;
    return s->sum_ns / s->count;
}

uint64_t zbench_percentile_upper_ns(const struct zbench_series *s,
                                    uint32_t percentile) {
    if (!s || s->count == 0ULL || percentile == 0U || percentile > 100U)
        return 0ULL;
    uint64_t target = (s->count * (uint64_t)percentile + 99ULL) / 100ULL;
    if (target == 0ULL)
        target = 1ULL;
    uint64_t seen = 0ULL;
    for (uint32_t i = 0; i < ZBENCH_HIST_BUCKETS; ++i) {
        seen += (uint64_t)s->buckets[i];
        if (seen >= target) {
            if (i == ZBENCH_HIST_BUCKETS - 1U)
                return s->max_ns;
            return 1000ULL << i;
        }
    }
    return s->max_ns;
}

uint64_t zbench_cycles_to_ns(uint64_t cycles, uint64_t tsc_hz) {
    if (tsc_hz == 0ULL)
        return 0ULL;
    /* Split into whole seconds + remainder to avoid 64-bit multiply overflow. */
    uint64_t sec = cycles / tsc_hz;
    uint64_t rem = cycles % tsc_hz;
    if (sec > (0xFFFFFFFFFFFFFFFFULL / 1000000000ULL))
        return 0xFFFFFFFFFFFFFFFFULL;
    uint64_t base = sec * 1000000000ULL;
    uint64_t frac = (rem <= (0xFFFFFFFFFFFFFFFFULL / 1000000000ULL))
                        ? ((rem * 1000000000ULL) / tsc_hz)
                        : ((rem / (tsc_hz / 1000000000ULL + 1ULL)));
    if (base > (0xFFFFFFFFFFFFFFFFULL - frac))
        return 0xFFFFFFFFFFFFFFFFULL;
    return base + frac;
}
