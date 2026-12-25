#ifndef ZEROOS_WIFI_CORE_H
#define ZEROOS_WIFI_CORE_H

#include "types.h"

/*
 * Pure Wi-Fi driver core (Stage 4): device abstraction, adapter
 * capability registry and scan/association lifecycle policy.
 *
 * The registry is the claim boundary for the staging clause "Wi-Fi
 * support is claimed only for tested adapters": an adapter counts as
 * claimed only when it is registered AND marked tested, and the
 * lookup fails closed for anything else. Production registers no
 * adapters (no WLAN device model exists in QEMU 8.2-10.0 to test
 * one against, and no hardware driver binds), so the capability
 * report honestly states zero claimed adapters until an adapter has
 * been guest- or hardware-tested and is registered with tested=1.
 *
 * The association lifecycle is a small validated state machine
 * (idle -> scanning -> associating -> associated, with failure and
 * disconnect returning to idle), and reconnect delay uses bounded
 * exponential backoff so a flapping AP cannot storm the radio.
 * Everything here is pure logic over caller-owned structs: no MMIO,
 * no globals, no I/O. The desktop service-model policy in
 * userspace/desktop/src/wifi.c (AP records, profiles) sits above
 * this core and is unchanged.
 */

#define WIFI_MAX_ADAPTERS 4U

enum wifi_assoc_state {
    WIFI_IDLE = 0,
    WIFI_SCANNING = 1,
    WIFI_ASSOCIATING = 2,
    WIFI_ASSOCIATED = 3
};

enum wifi_assoc_event {
    WIFI_EV_SCAN_START = 0,
    WIFI_EV_SCAN_DONE = 1,
    WIFI_EV_ASSOC_START = 2,
    WIFI_EV_ASSOC_OK = 3,
    WIFI_EV_ASSOC_FAIL = 4,
    WIFI_EV_DISCONNECT = 5
};

struct wifi_adapter {
    uint16_t vendor;
    uint16_t device;
    uint8_t tested;
    uint8_t present;
};

struct wifi_registry {
    struct wifi_adapter adapters[WIFI_MAX_ADAPTERS];
    uint32_t count;
};

struct wifi_capability {
    uint32_t registered;
    uint32_t claimed;
    uint32_t state;
};

void wifi_registry_init(struct wifi_registry *registry);

/* Record one adapter. Returns 0 on success, -1 on a null registry, a
 * full table, or a duplicate vendor/device pair. tested must be 1
 * only for an adapter that has actually been tested; untested
 * registrations are recorded but never claimed. */
int wifi_register_adapter(struct wifi_registry *registry, uint16_t vendor,
                          uint16_t device, int tested);

uint32_t wifi_registered_count(const struct wifi_registry *registry);

/* Count of adapters that may be claimed (registered AND tested). */
uint32_t wifi_claimed_count(const struct wifi_registry *registry);

/* 1 only when the adapter is registered and marked tested; 0 in
 * every other case (unknown, untested, or null registry). */
int wifi_adapter_claimed(const struct wifi_registry *registry,
                         uint16_t vendor, uint16_t device);

/* Fill the explicit capability report. Returns 0 on success, -1 on a
 * null argument. */
int wifi_capability_report(const struct wifi_registry *registry,
                           enum wifi_assoc_state state,
                           struct wifi_capability *out);

/* Next lifecycle state for (state, event), or -1 when the transition
 * is not part of the lifecycle. */
int wifi_assoc_next(enum wifi_assoc_state state, enum wifi_assoc_event event);

/* Bounded exponential reconnect backoff in milliseconds:
 * 100 ms doubling per attempt, capped at 30000 ms. */
uint32_t wifi_reconnect_backoff_ms(uint32_t attempt);

/* 1 when a PCI function looks like a WLAN adapter: a known
 * vendor/device pair from the candidate table, or the generic
 * "other network controller" class (02/80). Candidate means only
 * "worth registering for diagnostics": registration still records
 * tested=0 and wifi_adapter_claimed() keeps refusing the adapter
 * until a real driver binds and is tested. Pure and host-testable. */
int wifi_is_candidate(uint16_t vendor, uint16_t device, uint8_t class_code,
                      uint8_t subclass);

#endif
