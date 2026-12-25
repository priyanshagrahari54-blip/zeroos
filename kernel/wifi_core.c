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

struct wifi_candidate_id {
    uint16_t vendor;
    uint16_t device;
};

/* Known WLAN PCI IDs (mainstream laptop adapters). Inclusion says
 * "this function is probably a radio worth enumerating", never
 * "supported": no driver binds these in production yet. */
static const struct wifi_candidate_id wifi_candidates[] = {
    /* Intel: 8265/8266, 3165/3168, AX200/AX210, AX201, AX211 */
    { 0x8086U, 0x24F3U },
    { 0x8086U, 0x24FBU }, { 0x8086U, 0x3165U }, { 0x8086U, 0x3168U },
    { 0x8086U, 0x2723U }, { 0x8086U, 0x2725U }, { 0x8086U, 0x02F0U },
    { 0x8086U, 0xA0F0U }, { 0x8086U, 0x51F0U }, { 0x8086U, 0x51F1U },
    { 0x8086U, 0x7AF0U },
    /* Broadcom: BCM4365/43A0/43B1/43D3/4357 families */
    { 0x14E4U, 0x4365U }, { 0x14E4U, 0x43A0U }, { 0x14E4U, 0x43B1U },
    { 0x14E4U, 0x43D3U }, { 0x14E4U, 0x4357U },
    /* Qualcomm Atheros: QCA9377, QCA61x4, AR9485 families */
    { 0x168CU, 0x003EU }, { 0x168CU, 0x0042U }, { 0x168CU, 0x0041U },
    { 0x168CU, 0x0046U }, { 0x168CU, 0x0032U },
    /* Realtek: RTL8188EE, RTL8821CE, RTL8852BE families */
    { 0x10ECU, 0x8188U }, { 0x10ECU, 0xC821U }, { 0x10ECU, 0x8852U },
    { 0x10ECU, 0xB822U },
    /* MediaTek: MT7662 / MT7921 families */
    { 0x14C3U, 0x0616U }, { 0x14C3U, 0x7961U },
};

int wifi_is_candidate(uint16_t vendor, uint16_t device, uint8_t class_code,
                      uint8_t subclass) {
    uint32_t i;

    for (i = 0; i < sizeof(wifi_candidates) / sizeof(wifi_candidates[0]);
         ++i) {
        if (wifi_candidates[i].vendor == vendor &&
            wifi_candidates[i].device == device)
            return 1;
    }
    /* Generic network-other controller (PCI class 02, subclass 80):
   * where most WLAN functions that lack a table entry land. */
    return class_code == 0x02U && subclass == 0x80U;
}
