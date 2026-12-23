/*
 * Pure game-controller driver core. See controller_core.h for the
 * contract.
 */
#include "controller_core.h"

void controller_registry_init(struct controller_registry *registry) {
    uint32_t i;
    uint32_t a;

    if (!registry)
        return;
    for (i = 0; i < CTRL_MAX_DEVICES; i++) {
        registry->devices[i].vendor = 0;
        registry->devices[i].device = 0;
        registry->devices[i].tested = 0;
        registry->devices[i].present = 0;
        registry->devices[i].connected = 0;
        registry->devices[i].report_seq = 0;
        registry->devices[i].report_pending = 0;
        registry->devices[i].axis_count = 0;
        registry->devices[i].buttons = 0;
        for (a = 0; a < CTRL_MAX_AXES; a++)
            registry->devices[i].axes[a] = 0;
    }
    registry->count = 0;
}

static struct controller_device *find_device(
    struct controller_registry *registry, uint16_t vendor,
    uint16_t device) {
    uint32_t i;

    if (!registry)
        return 0;
    for (i = 0; i < registry->count; i++) {
        if (registry->devices[i].present &&
            registry->devices[i].vendor == vendor &&
            registry->devices[i].device == device)
            return &registry->devices[i];
    }
    return 0;
}

static const struct controller_device *find_device_const(
    const struct controller_registry *registry, uint16_t vendor,
    uint16_t device) {
    uint32_t i;

    if (!registry)
        return 0;
    for (i = 0; i < registry->count; i++) {
        if (registry->devices[i].present &&
            registry->devices[i].vendor == vendor &&
            registry->devices[i].device == device)
            return &registry->devices[i];
    }
    return 0;
}

static int device_claimable(const struct controller_device *dev) {
    return dev && dev->present && dev->tested && dev->connected;
}

int controller_register_device(struct controller_registry *registry,
                               uint16_t vendor, uint16_t device,
                               int connected, int tested) {
    struct controller_device *dev;

    if (!registry || registry->count >= CTRL_MAX_DEVICES)
        return -1;
    if (find_device(registry, vendor, device))
        return -1;
    dev = &registry->devices[registry->count];
    dev->vendor = vendor;
    dev->device = device;
    dev->tested = tested ? 1U : 0U;
    dev->present = 1;
    dev->connected = connected ? 1U : 0U;
    dev->report_seq = 0;
    dev->report_pending = 0;
    dev->axis_count = 0;
    dev->buttons = 0;
    registry->count++;
    return 0;
}

uint32_t controller_registered_count(
    const struct controller_registry *registry) {
    if (!registry)
        return 0;
    return registry->count;
}

uint32_t controller_claimed_count(
    const struct controller_registry *registry) {
    uint32_t i;
    uint32_t claimed = 0;

    if (!registry)
        return 0;
    for (i = 0; i < registry->count; i++) {
        if (device_claimable(&registry->devices[i]))
            claimed++;
    }
    return claimed;
}

int controller_device_claimed(const struct controller_registry *registry,
                              uint16_t vendor, uint16_t device) {
    return device_claimable(find_device_const(registry, vendor, device));
}

int controller_capability_report(const struct controller_registry *registry,
                                 struct controller_capability *out) {
    if (!registry || !out)
        return -1;
    out->registered = controller_registered_count(registry);
    out->claimed = controller_claimed_count(registry);
    return 0;
}

int controller_connect(struct controller_registry *registry,
                       uint16_t vendor, uint16_t device) {
    struct controller_device *dev = find_device(registry, vendor, device);

    if (!dev)
        return -1;
    dev->connected = 1;
    return 0;
}

int controller_disconnect(struct controller_registry *registry,
                          uint16_t vendor, uint16_t device) {
    struct controller_device *dev = find_device(registry, vendor, device);

    if (!dev)
        return -1;
    dev->connected = 0;
    dev->report_pending = 0; /* stale input is dropped, never replayed */
    return 0;
}

int controller_submit_report(struct controller_registry *registry,
                             uint16_t vendor, uint16_t device,
                             const struct controller_report *report) {
    struct controller_device *dev;
    uint32_t a;

    if (!report)
        return -1;
    dev = find_device(registry, vendor, device);
    if (!device_claimable(dev))
        return -1; /* unclaimed devices cannot feed input, ever */
    if (report->axis_count == 0 || report->axis_count > CTRL_MAX_AXES)
        return -1;
    if (report->buttons & ~CTRL_BUTTON_MASK)
        return -1;
    if (dev->report_pending && report->seq <= dev->report_seq)
        return -1; /* stale or replayed report */
    for (a = 0; a < CTRL_MAX_AXES; a++)
        dev->axes[a] = a < report->axis_count ? report->axes[a] : 0;
    dev->axis_count = report->axis_count;
    dev->buttons = report->buttons;
    dev->report_seq = report->seq;
    dev->report_pending = 1;
    return 0;
}

int controller_read_report(const struct controller_registry *registry,
                           uint16_t vendor, uint16_t device,
                           struct controller_report *out) {
    const struct controller_device *dev;
    uint32_t a;

    if (!out)
        return -1;
    dev = find_device_const(registry, vendor, device);
    if (!dev || !dev->report_pending)
        return -1;
    out->seq = dev->report_seq;
    out->axis_count = dev->axis_count;
    out->buttons = dev->buttons;
    for (a = 0; a < CTRL_MAX_AXES; a++)
        out->axes[a] = dev->axes[a];
    return 0;
}

int32_t controller_apply_deadzone(int32_t value, int32_t deadzone) {
    if (deadzone < 0)
        deadzone = 0;
    if (value >= -deadzone && value <= deadzone)
        return 0;
    return value;
}
