#ifndef ZEROOS_ZBENCH_H
#define ZEROOS_ZBENCH_H

#include "types.h"

/*
 * Z-Bench — Integer-Only Driver Latency & Micro-Benchmark Accumulator.
 *
 * Tracks count, min, max, avg (overflow-safe), last sample, and a 16-bucket
 * power-of-two histogram for approximate p50/p95/p99 reporting across IRQ,
 * DMA, framebuffer present, Z-CacheX, and task-wake probes. Zero heap, zero
 * floating point / SIMD instructions.
 */

#define ZBENCH_HIST_BUCKETS 16U

enum zbench_metric_id {
    ZBENCH_IRQ_WAKE = 0,
    ZBENCH_DMA_COMPLETE,
    ZBENCH_FB_PRESENT,
    ZBENCH_AHCI_READ,
    ZBENCH_NIC_RX,
    ZBENCH_HDA_PERIOD,
    ZBENCH_METRIC_COUNT
};

struct zbench_series {
    uint64_t count;
    uint64_t min_ns;
    uint64_t max_ns;
    uint64_t sum_ns;
    uint64_t last_ns;
    uint64_t overflow_count;
    uint32_t buckets[ZBENCH_HIST_BUCKETS]; /* [i]: < (1000ULL << i) ns */
};

void zbench_reset(struct zbench_series *s);
int zbench_record_ns(struct zbench_series *s, uint64_t delta_ns);
uint64_t zbench_avg_ns(const struct zbench_series *s);
/* Returns upper bound in ns of the bucket reaching `percentile` (1..100). */
uint64_t zbench_percentile_upper_ns(const struct zbench_series *s,
                                    uint32_t percentile);
/* Convert raw TSC cycle delta to ns using integer math without float. */
uint64_t zbench_cycles_to_ns(uint64_t cycles, uint64_t tsc_hz);

#endif
