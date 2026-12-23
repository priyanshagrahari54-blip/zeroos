#ifndef ZEROOS_THERMAL_PROBE_H
#define ZEROOS_THERMAL_PROBE_H

/*
 * Thermal fault-injection guest probe (Stage 4).
 *
 * The implementation in thermal_probe.c is compiled only under
 * ZEROOS_TEST_THERMAL_PROBE (the `make iso-thermal-probe` gate
 * image). It injects synthetic thermal faults through the production
 * thermal_report() path: a WARNING sample must be handled while the
 * system keeps running, and a CRITICAL sample must drive a
 * controlled ACPI S5 power-off (the guest exits QEMU itself).
 * Production builds carry no probe code and no sensor driver feeds
 * thermal_report() there.
 *
 * Idempotent: starts the probe task at most once.
 */
void thermal_probe_start(void);

#endif
