#ifndef ZEROOS_WIFI_DETECT_H
#define ZEROOS_WIFI_DETECT_H

#include "types.h"

/*
 * Production Wi-Fi enumeration (skeleton slice).
 *
 * Scans the PCI table once enumeration is available, registers
 * every WLAN-looking function (wifi_is_candidate()) in the
 * production registry with tested=0, and logs the result. No
 * driver binds and no radio is touched: registered candidates are
 * diagnostics only, and the claimed count stays zero (the staging
 * clause in wifi_core.h) until a real driver is implemented and
 * tested against hardware. Enumeration runs in its own task
 * because pci_init() executes inside the storage task.
 */
void wifi_detect_start(void);

uint32_t wifi_detect_registered(void);
uint32_t wifi_detect_claimed(void);

#endif
