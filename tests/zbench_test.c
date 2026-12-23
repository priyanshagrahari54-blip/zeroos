#include <assert.h>
#include <stdio.h>
#include "zbench.h"

int main(void) {
    struct zbench_series s;
    zbench_reset(&s);
    assert(s.count == 0ULL && zbench_avg_ns(&s) == 0ULL);
    assert(zbench_percentile_upper_ns(&s, 50U) == 0ULL);

    /* Record 100 latency samples: 95 samples at 5 us, 5 spikes at 500 us. */
    for (uint32_t i = 0; i < 95U; ++i)
        assert(zbench_record_ns(&s, 5000ULL) == 0);
    for (uint32_t i = 0; i < 5U; ++i)
        assert(zbench_record_ns(&s, 500000ULL) == 0);

    assert(s.count == 100ULL);
    assert(s.min_ns == 5000ULL);
    assert(s.max_ns == 500000ULL);
    assert(zbench_avg_ns(&s) == (95ULL * 5000ULL + 5ULL * 500000ULL) / 100ULL);

    /* Bucket 3 covers [4000, 8000) -> upper bound 8000 ns for p50 and p95. */
    assert(zbench_percentile_upper_ns(&s, 50U) == 8000ULL);
    assert(zbench_percentile_upper_ns(&s, 95U) == 8000ULL);
    /* p99 hits the 500 us spike bucket ([256000, 512000) -> 512000 ns). */
    assert(zbench_percentile_upper_ns(&s, 99U) == 512000ULL);

    /* Overflow-safe TSC conversion (2.4 GHz Core i3 Arrandale example). */
    assert(zbench_cycles_to_ns(2400ULL, 2400000000ULL) == 1000ULL);
    assert(zbench_cycles_to_ns(4800000000ULL, 2400000000ULL) == 2000000000ULL);
    assert(zbench_cycles_to_ns(1000ULL, 0ULL) == 0ULL);

    /* Sum overflow flagged cleanly without corrupting avg. */
    zbench_reset(&s);
    assert(zbench_record_ns(&s, 0xFFFFFFFFFFFFFFFFULL) == 0);
    assert(zbench_record_ns(&s, 10ULL) == 0);
    assert(s.overflow_count == 1ULL);
    assert(zbench_avg_ns(&s) == 0ULL);

    puts("zbench-test: PASS");
    return 0;
}
