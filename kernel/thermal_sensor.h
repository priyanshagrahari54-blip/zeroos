#ifndef ZEROOS_THERMAL_SENSOR_H
#define ZEROOS_THERMAL_SENSOR_H

#include "types.h"

/*
 * Production thermal feeder: reads the Intel digital thermal sensor
 * (IA32_THERMAL_STATUS MSR) from a periodic kernel task and feeds
 * thermal zone0 through thermal_report().
 *
 * Honesty rules:
 *  - Only GenuineIntel CPUs reporting a DTS (CPUID.6 bit 0) are read;
 *    anything else (AMD, QEMU's qemu64, unknown parts) yields no
 *    sample at all.
 *  - An absent/invalid sample is NEVER reported to zone0 as an
 *    invalid reading: thermal_report(0, ...) forces CRITICAL and a
 *    controlled shutdown, which is the right response to a sensor
 *    that fails mid-run but the wrong response to "this machine has
 *    no DTS". Unknown temperature therefore keeps zone0 at its last
 *    state (NORMAL from boot) instead of shutting the machine down.
 *  - The first outcome (sensor feeding, or no sensor) is logged once.
 */
void thermal_sensor_start(void);

/* Take one DTS sample. Returns 0 and sets *temp_mc on a usable
 * reading, -1 when no usable reading exists on this machine. */
int thermal_sensor_sample(int32_t *temp_mc);

#endif
