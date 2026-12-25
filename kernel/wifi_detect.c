/*
 * Production Wi-Fi enumeration skeleton. See wifi_detect.h for the
 * contract: enumerate candidates, register them untested, claim
 * nothing.
 */
#include "wifi_detect.h"

#include "kstring.h"
#include "pci.h"
#include "task.h"
#include "wifi_core.h"

static struct wifi_registry production_registry;
static int detect_started;

uint32_t wifi_detect_registered(void) {
    return wifi_registered_count(&production_registry);
}

uint32_t wifi_detect_claimed(void) {
    return wifi_claimed_count(&production_registry);
}

static void wifi_detect_task(void *argument) {
    uint32_t attempts;
    uint32_t total;
    uint32_t i;
    uint32_t candidates = 0;
    uint32_t registered = 0;

    (void)argument;
    wifi_registry_init(&production_registry);

    /* pci_init() runs inside the storage task; wait (bounded) for
     * the table to appear before scanning it. */
    for (attempts = 0; attempts < 500U; ++attempts) {
        if (pci_device_count() > 0U)
            break;
        (void)task_sleep_ticks(10U);
    }

    total = pci_device_count();
    for (i = 0; i < total; ++i) {
        const struct pci_device *device = pci_device_at(i);

        if (!device)
            continue;
        if (!wifi_is_candidate(device->vendor, device->device,
                               device->class_code, device->subclass))
            continue;
        ++candidates;
        klog("ZEROOS: wifi0: wlan candidate bus=%u slot=%u func=%u "
             "vendor=0x%x device=0x%x (no driver bound).",
             (unsigned)device->bus, (unsigned)device->slot,
             (unsigned)device->function, (unsigned)device->vendor,
             (unsigned)device->device);
        if (wifi_register_adapter(&production_registry, device->vendor,
                                  device->device, 0) == 0)
            ++registered;
    }
    klog("ZEROOS: wifi0: pci devices=%u candidates=%u registered=%u "
         "claimed=%u (candidates are never claimed without a tested "
         "driver).",
         (unsigned)total, (unsigned)candidates, (unsigned)registered,
         (unsigned)wifi_claimed_count(&production_registry));
}

void wifi_detect_start(void) {
    uint64_t task_id;

    if (detect_started)
        return;
    if (task_create(wifi_detect_task, 0, &task_id) != 0) {
        klog("ZEROOS: wifi0: detect task create failed; no adapters "
             "registered.");
        return;
    }
    detect_started = 1;
}
