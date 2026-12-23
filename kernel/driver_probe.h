#ifndef ZEROOS_DRIVER_PROBE_H
#define ZEROOS_DRIVER_PROBE_H

/*
 * Driver failure-isolation guest probe (Stage 4).
 *
 * The implementation in driver_probe.c is compiled only under
 * ZEROOS_TEST_DRIVER_ISOLATION (the `make iso-driver-probe` gate
 * image). A supervisor task owns a driver_core instance whose serving
 * worker runs in its own kernel task; injected worker failure is
 * detected by heartbeat stall, isolated through driver_core
 * (SERVING -> FAILED -> cleanup releasing every resource), and a
 * fresh serving instance is restarted while an unrelated witness
 * task keeps advancing. Production builds carry no probe code.
 *
 * Idempotent: starts the probe task at most once.
 */
void driver_probe_start(void);

#endif
