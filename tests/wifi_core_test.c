/*
 * Host checks for the pure Wi-Fi driver core (kernel/wifi_core.c):
 * the tested-only claim gate, capability reporting, the validated
 * scan/association lifecycle, and bounded reconnect backoff.
 */
#include <assert.h>
#include <stdio.h>

#include "../kernel/wifi_core.h"

static int checks;

#define CHECK(cond) do { ++checks; assert(cond); } while (0)

int main(void) {
    struct wifi_registry reg;
    struct wifi_capability cap;

    /* Empty registry: nothing registered, nothing claimed, fail-closed. */
    wifi_registry_init(&reg);
    CHECK(wifi_registered_count(&reg) == 0U);
    CHECK(wifi_claimed_count(&reg) == 0U);
    CHECK(wifi_adapter_claimed(&reg, 0x8086U, 0x24F3U) == 0);
    CHECK(wifi_adapter_claimed(0, 0x8086U, 0x24F3U) == 0);
    CHECK(wifi_registered_count(0) == 0U);
    CHECK(wifi_claimed_count(0) == 0U);

    /* An untested registration is recorded but never claimed. */
    CHECK(wifi_register_adapter(&reg, 0x8086U, 0x24F3U, 0) == 0);
    CHECK(wifi_registered_count(&reg) == 1U);
    CHECK(wifi_claimed_count(&reg) == 0U);
    CHECK(wifi_adapter_claimed(&reg, 0x8086U, 0x24F3U) == 0);

    /* A tested registration is claimed; unknown ids are not. */
    CHECK(wifi_register_adapter(&reg, 0x168CU, 0x002BU, 1) == 0);
    CHECK(wifi_registered_count(&reg) == 2U);
    CHECK(wifi_claimed_count(&reg) == 1U);
    CHECK(wifi_adapter_claimed(&reg, 0x168CU, 0x002BU) == 1);
    CHECK(wifi_adapter_claimed(&reg, 0x168CU, 0x9999U) == 0);
    CHECK(wifi_adapter_claimed(&reg, 0x9999U, 0x002BU) == 0);

    /* Duplicates, a null registry and a full table are rejected. */
    CHECK(wifi_register_adapter(&reg, 0x168CU, 0x002BU, 1) == -1);
    CHECK(wifi_register_adapter(0, 0x1U, 0x2U, 1) == -1);
    CHECK(wifi_register_adapter(&reg, 0x14E4U, 0x43A0U, 0) == 0);
    CHECK(wifi_register_adapter(&reg, 0x10ECU, 0x8188U, 0) == 0);
    CHECK(wifi_register_adapter(&reg, 0x1234U, 0x5678U, 1) == -1);
    CHECK(wifi_registered_count(&reg) == 4U);
    CHECK(wifi_claimed_count(&reg) == 1U);

    /* Explicit capability report mirrors the registry exactly. */
    CHECK(wifi_capability_report(&reg, WIFI_IDLE, &cap) == 0);
    CHECK(cap.registered == 4U);
    CHECK(cap.claimed == 1U);
    CHECK(cap.state == (uint32_t)WIFI_IDLE);
    CHECK(wifi_capability_report(0, WIFI_IDLE, &cap) == -1);
    CHECK(wifi_capability_report(&reg, WIFI_IDLE, 0) == -1);

    /* Lifecycle: every valid transition. */
    CHECK(wifi_assoc_next(WIFI_IDLE, WIFI_EV_SCAN_START) == WIFI_SCANNING);
    CHECK(wifi_assoc_next(WIFI_SCANNING, WIFI_EV_SCAN_DONE) == WIFI_IDLE);
    CHECK(wifi_assoc_next(WIFI_IDLE, WIFI_EV_ASSOC_START) ==
          WIFI_ASSOCIATING);
    CHECK(wifi_assoc_next(WIFI_ASSOCIATING, WIFI_EV_ASSOC_OK) ==
          WIFI_ASSOCIATED);
    CHECK(wifi_assoc_next(WIFI_ASSOCIATING, WIFI_EV_ASSOC_FAIL) ==
          WIFI_IDLE);
    CHECK(wifi_assoc_next(WIFI_ASSOCIATED, WIFI_EV_DISCONNECT) ==
          WIFI_IDLE);
    CHECK(wifi_assoc_next(WIFI_ASSOCIATED, WIFI_EV_SCAN_START) ==
          WIFI_SCANNING);

    /* Lifecycle: transitions outside the machine are rejected. */
    CHECK(wifi_assoc_next(WIFI_IDLE, WIFI_EV_ASSOC_OK) == -1);
    CHECK(wifi_assoc_next(WIFI_IDLE, WIFI_EV_DISCONNECT) == -1);
    CHECK(wifi_assoc_next(WIFI_SCANNING, WIFI_EV_ASSOC_OK) == -1);
    CHECK(wifi_assoc_next(WIFI_ASSOCIATED, WIFI_EV_ASSOC_OK) == -1);
    CHECK(wifi_assoc_next((enum wifi_assoc_state)99, WIFI_EV_SCAN_START) ==
          -1);

    /* Bounded exponential backoff: 100 ms doubling, capped, no overflow. */
    CHECK(wifi_reconnect_backoff_ms(0U) == 100U);
    CHECK(wifi_reconnect_backoff_ms(1U) == 200U);
    CHECK(wifi_reconnect_backoff_ms(2U) == 400U);
    CHECK(wifi_reconnect_backoff_ms(3U) == 800U);
    CHECK(wifi_reconnect_backoff_ms(8U) == 25600U);
    CHECK(wifi_reconnect_backoff_ms(9U) == 30000U);
    CHECK(wifi_reconnect_backoff_ms(100U) == 30000U);
    CHECK(wifi_reconnect_backoff_ms(0xFFFFFFFFU) == 30000U);

    /* Candidate matcher: known IDs and the generic 02/80 class match;
     * known non-WLAN functions do not, and candidates never claim. */
    CHECK(wifi_is_candidate(0x8086U, 0x24F3U, 0x02U, 0x80U) == 1);
    CHECK(wifi_is_candidate(0x168CU, 0x003EU, 0x02U, 0x80U) == 1);
    CHECK(wifi_is_candidate(0x10ECU, 0x8852U, 0xFFU, 0x00U) == 1);
    CHECK(wifi_is_candidate(0x1234U, 0x5678U, 0x02U, 0x80U) == 1);
    CHECK(wifi_is_candidate(0x8086U, 0x100EU, 0x02U, 0x00U) == 0);
    CHECK(wifi_is_candidate(0x8086U, 0x100EU, 0x03U, 0x00U) == 0);
    CHECK(wifi_is_candidate(0x0000U, 0x0000U, 0xFFU, 0xFFU) == 0);

    printf("wifi-core-test: %d checks passed\n", checks);
    return 0;
}
