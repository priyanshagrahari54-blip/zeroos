#ifndef ZEROOS_CONTROLLER_PROBE_H
#define ZEROOS_CONTROLLER_PROBE_H

/*
 * Controller capability-claim guest probe (Stage 8).
 *
 * The implementation in controller_probe.c is compiled only under
 * ZEROOS_TEST_CONTROLLER_PROBE (the `make iso-controller-probe`
 * gate image). It exercises the kernel controller driver core in
 * the guest and proves the claim discipline of the re-authorized
 * controller scope: the capability report is explicit, a synthetic
 * registration marked untested is refused by the claimed lookup
 * and by the input-report gate, and the claimed count stays zero.
 * Production builds carry no probe code and register no devices.
 *
 * Idempotent: starts the probe task at most once.
 */
void controller_probe_start(void);

#endif
