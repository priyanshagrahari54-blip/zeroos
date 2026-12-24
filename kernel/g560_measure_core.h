#ifndef ZEROOS_G560_MEASURE_CORE_H
#define ZEROOS_G560_MEASURE_CORE_H

#include "types.h"

/* Pure measurement-gauge core for the physical G560 evidence probe.
 *
 * The probe runs inside ZEROOS on the Lenovo G560 and reports measured
 * values over the serial console so the host-side collector
 * (tools/g560_collect.py) can assemble a schema-v1 measurement report
 * for tools/g560_benchmark.py. This core only accumulates samples the
 * probe feeds it; it never invents a value:
 *
 * - a thermal sample is recorded only when the ACPI zone produced a
 *   genuine reading (valid == 1 and zone state normal/warning);
 * - every missing sample is counted as a gap, so a report assembled
 *   from this core can state exactly how many readings were absent
 *   instead of silently presenting fewer samples as complete data;
 * - all aggregates (sample count, peak, min, running mean) are exact
 *   integer arithmetic over the recorded samples.
 *
 * Host-testable (tests/g560_measure_core_test.c); the probe surface in
 * kernel/g560_measure_probe.c stays ZEROOS_TEST_G560_MEASURE_PROBE-only.
 */

struct zeroos_g560_measure_gauge {
    uint64_t samples;      /* valid samples recorded */
    uint64_t gaps;         /* samples the probe could not take */
    int32_t peak_mc;       /* highest valid sample, milli-Celsius */
    int32_t min_mc;        /* lowest valid sample, milli-Celsius */
    int64_t sum_mc;        /* exact sum of valid samples */
};

/* Reset the gauge to empty (no samples, no gaps). */
void zeroos_g560_gauge_init(struct zeroos_g560_measure_gauge *gauge);

/* Record one probe sample. valid == 0 (or a null gauge) counts a gap
 * and must not touch the aggregates. The first valid sample seeds
 * peak/min so an all-absent run reports samples == 0 rather than a
 * fabricated 0 mC. */
void zeroos_g560_gauge_sample(struct zeroos_g560_measure_gauge *gauge,
                              int valid, int32_t temp_mc);

/* Arithmetic mean of the valid samples in milli-Celsius; returns 0
 * when no valid sample was recorded (callers must check samples). */
int32_t zeroos_g560_gauge_mean_mc(const struct zeroos_g560_measure_gauge *gauge);

/* 1 when the gauge holds at least one valid sample, else 0. */
int zeroos_g560_gauge_has_data(const struct zeroos_g560_measure_gauge *gauge);

#endif
