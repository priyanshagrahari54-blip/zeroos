/*
 * Host checks for the driver isolation probe verdict helpers
 * (kernel/driver_probe_core.c): heartbeat stall detection, wrap-safe
 * beat deltas, witness progress grading and the combined verdict.
 */
#include <assert.h>
#include <stdio.h>

#include "../kernel/driver_probe_core.h"

static int checks;

#define CHECK(cond) do { ++checks; assert(cond); } while (0)

int main(void) {
    /* Stall detection at the 100 Hz tick (threshold 50 ticks). */
    CHECK(driver_probe_heartbeat_stalled(1000ULL, 1000ULL) == 0);
    CHECK(driver_probe_heartbeat_stalled(1000ULL, 1049ULL) == 0);
    CHECK(driver_probe_heartbeat_stalled(1000ULL, 1050ULL) == 0);
    CHECK(driver_probe_heartbeat_stalled(1000ULL, 1051ULL) == 1);
    CHECK(driver_probe_heartbeat_stalled(1000ULL, 999ULL) == 0);

    /* Wrap-safe beat deltas. */
    CHECK(driver_probe_advance(10U, 25U) == 15U);
    CHECK(driver_probe_advance(25U, 25U) == 0U);
    CHECK(driver_probe_advance(0xFFFFFFF0U, 5U) == 21U);

    /* Witness grading (minimum advance 20). */
    CHECK(driver_probe_witness_ok(0U) == 0);
    CHECK(driver_probe_witness_ok(19U) == 0);
    CHECK(driver_probe_witness_ok(20U) == 1);
    CHECK(driver_probe_witness_ok(500U) == 1);

    /* Combined verdict: every leg must hold. */
    CHECK(driver_probe_verdict(1, 1, 1) == 1);
    CHECK(driver_probe_verdict(0, 1, 1) == 0);
    CHECK(driver_probe_verdict(1, 0, 1) == 0);
    CHECK(driver_probe_verdict(1, 1, 0) == 0);
    CHECK(driver_probe_verdict(0, 0, 0) == 0);

    printf("driver-probe-test: %d checks passed\n", checks);
    return 0;
}
