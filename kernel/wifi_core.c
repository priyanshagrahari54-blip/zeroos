/*
 * Pure Wi-Fi driver core. See wifi_core.h for the contract.
 */
#include "wifi_core.h"

void wifi_registry_init(struct wifi_registry *registry) {
    uint32_t i;

    if (!registry)
        return;
    for (i = 0; i < WIFI_MAX_ADAPTERS; i++) {
        registry->adapters[i].vendor = 0;
        registry->adapters[i].device = 0;
        registry->adapters[i].tested = 0;
        registry->adapters[i].present = 0;
    }
    registry->count = 0;
}

int wifi_register_adapter(struct wifi_registry *registry, uint16_t vendor,
                          uint16_t device, int tested) {
    uint32_t i;

    if (!registry || registry->count >= WIFI_MAX_ADAPTERS)
        return -1;
    for (i = 0; i < registry->count; i++) {
        if (registry->adapters[i].present &&
            registry->adapters[i].vendor == vendor &&
            registry->adapters[i].device == device)
            return -1;
    }
    registry->adapters[registry->count].vendor = vendor;
    registry->adapters[registry->count].device = device;
    registry->adapters[registry->count].tested = tested ? 1U : 0U;
    registry->adapters[registry->count].present = 1;
    registry->count++;
    return 0;
}

uint32_t wifi_registered_count(const struct wifi_registry *registry) {
    if (!registry)
        return 0;
    return registry->count;
}

uint32_t wifi_claimed_count(const struct wifi_registry *registry) {
    uint32_t i;
    uint32_t claimed = 0;

    if (!registry)
        return 0;
    for (i = 0; i < registry->count; i++) {
        if (registry->adapters[i].present && registry->adapters[i].tested)
            claimed++;
    }
    return claimed;
}

int wifi_adapter_claimed(const struct wifi_registry *registry,
                         uint16_t vendor, uint16_t device) {
    uint32_t i;

    if (!registry)
        return 0;
    for (i = 0; i < registry->count; i++) {
        if (registry->adapters[i].present && registry->adapters[i].tested &&
            registry->adapters[i].vendor == vendor &&
            registry->adapters[i].device == device)
            return 1;
    }
    return 0;
}

int wifi_capability_report(const struct wifi_registry *registry,
                           enum wifi_assoc_state state,
                           struct wifi_capability *out) {
    if (!registry || !out)
        return -1;
    out->registered = wifi_registered_count(registry);
    out->claimed = wifi_claimed_count(registry);
    out->state = (uint32_t)state;
    return 0;
}

int wifi_assoc_next(enum wifi_assoc_state state, enum wifi_assoc_event event) {
    switch (state) {
    case WIFI_IDLE:
        if (event == WIFI_EV_SCAN_START)
            return WIFI_SCANNING;
        if (event == WIFI_EV_ASSOC_START)
            return WIFI_ASSOCIATING;
        return -1;
    case WIFI_SCANNING:
        if (event == WIFI_EV_SCAN_DONE)
            return WIFI_IDLE;
        return -1;
    case WIFI_ASSOCIATING:
        if (event == WIFI_EV_ASSOC_OK)
            return WIFI_ASSOCIATED;
        if (event == WIFI_EV_ASSOC_FAIL)
            return WIFI_IDLE;
        return -1;
    case WIFI_ASSOCIATED:
        if (event == WIFI_EV_DISCONNECT)
            return WIFI_IDLE;
        if (event == WIFI_EV_SCAN_START)
            return WIFI_SCANNING;
        return -1;
    default:
        return -1;
    }
}

uint32_t wifi_reconnect_backoff_ms(uint32_t attempt) {
    if (attempt >= 9U)
        return 30000U;
    return 100U << attempt;
}
