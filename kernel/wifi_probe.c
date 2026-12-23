/*
 * Wi-Fi capability-claim guest probe. Compiled only under
 * ZEROOS_TEST_WIFI_PROBE (make iso-wifi-probe).
 *
 * Proves in the guest that the staged Wi-Fi claim boundary holds:
 * the capability report is explicit, a synthetic registration marked
 * untested is refused by wifi_adapter_claimed(), and the claimed
 * count remains zero. It also walks the association lifecycle state
 * machine (success and failure paths) and checks that invalid
 * transitions are rejected. No adapter is bound and no radio is
 * touched: verified against QEMU 8.2-10.0, hw/net contains no WLAN
 * device model to test one against, so the honest production claim
 * is zero adapters (see docs/ZEROOS_MASTER/HARDWARE.md).
 */
#ifdef ZEROOS_TEST_WIFI_PROBE

#include "wifi_probe.h"

#include "kstring.h"
#include "task.h"
#include "wifi_core.h"

static int wifi_probe_started;

static void wifi_probe_fail(const char *stage) {
    klog("ZEROOS: wifi0: probe failed stage=%s.", stage);
}

static void wifi_probe_task(void *argument) {
    struct wifi_registry registry;
    struct wifi_capability cap;
    enum wifi_assoc_state state = WIFI_IDLE;
    int next;
    int refused;

    (void)argument;
    wifi_registry_init(&registry);

    if (wifi_capability_report(&registry, state, &cap) != 0) {
        wifi_probe_fail("report");
        task_exit();
        return;
    }
    klog("ZEROOS: wifi0: capability adapters_registered=%u "
         "adapters_claimed=%u.",
         (unsigned)cap.registered, (unsigned)cap.claimed);

    /* Register a synthetic adapter explicitly marked NOT tested: the
     * claimed lookup must refuse it and the claimed count must not
     * move. This is the staging clause enforced fail-closed. */
    if (wifi_register_adapter(&registry, 0x8086U, 0x24F3U, 0) != 0) {
        wifi_probe_fail("register");
        task_exit();
        return;
    }
    refused = !wifi_adapter_claimed(&registry, 0x8086U, 0x24F3U) &&
              wifi_claimed_count(&registry) == 0U;
    klog("ZEROOS: wifi0: untested adapter refused vendor=0x%x "
         "device=0x%x claimed=%d.",
         0x8086U, 0x24F3U,
         wifi_adapter_claimed(&registry, 0x8086U, 0x24F3U));
    if (!refused) {
        wifi_probe_fail("claim-gate");
        task_exit();
        return;
    }

    /* Lifecycle walk: scan, associate, fail back to idle, plus one
     * invalid transition that must be rejected. */
    next = wifi_assoc_next(state, WIFI_EV_SCAN_START);
    if (next != WIFI_SCANNING) {
        wifi_probe_fail("lifecycle");
        task_exit();
        return;
    }
    state = (enum wifi_assoc_state)next;
    next = wifi_assoc_next(state, WIFI_EV_SCAN_DONE);
    if (next != WIFI_IDLE) {
        wifi_probe_fail("lifecycle");
        task_exit();
        return;
    }
    state = (enum wifi_assoc_state)next;
    next = wifi_assoc_next(state, WIFI_EV_ASSOC_START);
    if (next != WIFI_ASSOCIATING) {
        wifi_probe_fail("lifecycle");
        task_exit();
        return;
    }
    state = (enum wifi_assoc_state)next;
    next = wifi_assoc_next(state, WIFI_EV_ASSOC_FAIL);
    if (next != WIFI_IDLE ||
        wifi_assoc_next(WIFI_IDLE, WIFI_EV_ASSOC_OK) != -1) {
        wifi_probe_fail("lifecycle");
        task_exit();
        return;
    }
    state = (enum wifi_assoc_state)next;
    klog("ZEROOS: wifi0: assoc lifecycle verified state=%d backoff_ms=%u.",
         (int)state, (unsigned)wifi_reconnect_backoff_ms(3U));

    if (wifi_capability_report(&registry, state, &cap) != 0 ||
        cap.claimed != 0U) {
        wifi_probe_fail("final-report");
        task_exit();
        return;
    }
    klog("ZEROOS: wifi0: wifi capability probe complete claimed=%u "
         "refused_untested=%d.",
         (unsigned)cap.claimed, refused);
    task_exit();
}

void wifi_probe_start(void) {
    uint64_t task_id = 0;

    if (wifi_probe_started)
        return;
    wifi_probe_started = 1;
    if (task_create(wifi_probe_task, 0, &task_id) != 0)
        klog("ZEROOS: wifi0: probe task creation failed.");
}

#endif /* ZEROOS_TEST_WIFI_PROBE */
