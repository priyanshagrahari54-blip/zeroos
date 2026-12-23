#ifndef ZEROOS_THERMAL_H
#define ZEROOS_THERMAL_H

#include "thermal_core.h"

/*
 * Kernel thermal-zone glue (Stage 4).
 *
 * Owns the zone0 instance (warn 70 C, critical 90 C) and applies the
 * pure policy in thermal_core to each reported sample. State
 * transitions are logged; entering CRITICAL initiates a controlled
 * ACPI S5 shutdown through power_shutdown(). No sensor driver feeds
 * this in production yet — production state therefore stays NORMAL
 * and the response path is exercised only by the test-only fault
 * injection below (ZEROOS_TEST_THERMAL_PROBE gate).
 *
 * thermal_report() must be called from a single producer in task
 * context (it may block in the shutdown quiesce path).
 */
void thermal_init(void);

/* Feed one sample (sample_valid == 0 forces CRITICAL, fail-safe).
 * Returns the resulting state as an enum zeroos_thermal_state value. */
int thermal_report(int sample_valid, int32_t temp_mc);

enum zeroos_thermal_state thermal_zone0_state(void);
int32_t thermal_zone0_temp_mc(void);

#ifdef ZEROOS_TEST_THERMAL_PROBE
/* Test-only fault injection: feed a synthetic temperature sample
 * through the exact production report path. */
void thermal_test_inject(int32_t temp_mc);
/* Test-only fault injection: feed an invalid (unreadable) sample. */
void thermal_test_inject_invalid(void);
#endif

#endif
