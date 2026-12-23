#ifndef ZEROOS_WIFI_PROBE_H
#define ZEROOS_WIFI_PROBE_H

/*
 * Wi-Fi capability-claim guest probe (Stage 4).
 *
 * The implementation in wifi_probe.c is compiled only under
 * ZEROOS_TEST_WIFI_PROBE (the `make iso-wifi-probe` gate image). It
 * exercises the kernel Wi-Fi driver core in the guest and proves the
 * claim discipline of the staging clause "Wi-Fi support is claimed
 * only for tested adapters": the capability report is explicit, an
 * untested adapter registration is refused by the claimed lookup,
 * and the claimed count stays zero. Production builds carry no probe
 * code and register no adapters.
 *
 * Idempotent: starts the probe task at most once.
 */
void wifi_probe_start(void);

#endif
