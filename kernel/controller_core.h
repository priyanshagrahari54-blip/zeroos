#ifndef ZEROOS_CONTROLLER_CORE_H
#define ZEROOS_CONTROLLER_CORE_H

#include "types.h"

/*
 * Pure game-controller driver core (Stage 8; controller scope was
 * re-authorized 2026-12-17 and is implemented here as an executable
 * claim gate, replacing the former scope statement).
 *
 * The registry is the claim boundary for controller support: a
 * device counts as claimed only when it is present (registered),
 * marked tested, and currently connected, and the lookup fails
 * closed for anything else. Production registers no devices and
 * the gate machine binds no gamepad bus driver, so the capability
 * report honestly states zero claimed controllers until a real
 * controller has been guest- or hardware-tested and is registered
 * with tested=1. Detection or enumeration alone never becomes a
 * support claim.
 *
 * Input reports follow the same discipline: a report is accepted
 * and stored only from a claimed device, with a bounded axis count,
 * a bounded button mask and a strictly increasing sequence number;
 * anything else is refused and nothing is stored. Axial deadzone
 * handling is a pure helper over int32 axis units.
 *
 * Everything here is pure logic over caller-owned structs: no MMIO,
 * no globals, no I/O. The desktop gaming policy in
 * userspace/desktop/src/gaming*.c sits above this core and is
 * unchanged.
 */

#define CTRL_MAX_DEVICES 4U
#define CTRL_MAX_AXES 6U
#define CTRL_BUTTON_MASK 0xFFFFU
#define CTRL_DEFAULT_DEADZONE 4096

struct controller_device {
    uint16_t vendor;
    uint16_t device;
    uint8_t tested;
    uint8_t present;
    uint8_t connected;
    uint32_t report_seq;       /* sequence of last accepted report */
    uint8_t report_pending;    /* an accepted report is stored */
    int16_t axes[CTRL_MAX_AXES];
    uint8_t axis_count;
    uint32_t buttons;
};

struct controller_registry {
    struct controller_device devices[CTRL_MAX_DEVICES];
    uint32_t count;
};

struct controller_capability {
    uint32_t registered;
    uint32_t claimed;
};

struct controller_report {
    uint32_t seq;
    uint8_t axis_count;
    int16_t axes[CTRL_MAX_AXES];
    uint32_t buttons;
};

void controller_registry_init(struct controller_registry *registry);

/* Record one controller. Returns 0 on success, -1 on a null
 * registry, a full table, or a duplicate vendor/device pair.
 * tested must be 1 only for a device that has actually been
 * tested; untested registrations are recorded but never claimed. */
int controller_register_device(struct controller_registry *registry,
                               uint16_t vendor, uint16_t device,
                               int connected, int tested);

uint32_t controller_registered_count(
    const struct controller_registry *registry);

/* Count of devices that may be claimed (present AND tested AND
 * connected). */
uint32_t controller_claimed_count(const struct controller_registry *registry);

/* 1 only when the device is registered, tested and connected; 0 in
 * every other case (unknown, untested, disconnected, null). */
int controller_device_claimed(const struct controller_registry *registry,
                              uint16_t vendor, uint16_t device);

/* Fill the explicit capability report. Returns 0 on success, -1 on
 * a null argument. */
int controller_capability_report(const struct controller_registry *registry,
                                 struct controller_capability *out);

/* Physical connect/disconnect of a registered device. Returns 0 on
 * success, -1 when the device is unknown or the registry is null.
 * Connection is a physical fact; it never upgrades the claim gate:
 * an untested device stays unclaimed while connected. */
int controller_connect(struct controller_registry *registry,
                       uint16_t vendor, uint16_t device);
int controller_disconnect(struct controller_registry *registry,
                          uint16_t vendor, uint16_t device);

/* Validate and store one input report. Accepted (0) only when the
 * device is claimed, the report is non-null, axis_count is in
 * 1..CTRL_MAX_AXES, buttons fit CTRL_BUTTON_MASK, and seq is
 * strictly greater than the last accepted sequence. Every other
 * submission is refused (-1) and stores nothing: reports from
 * unclaimed devices are never trusted. */
int controller_submit_report(struct controller_registry *registry,
                             uint16_t vendor, uint16_t device,
                             const struct controller_report *report);

/* Copy the last accepted report into *out. Returns 0 on success,
 * -1 when the device is unknown, no report has been accepted, or
 * an argument is null. */
int controller_read_report(const struct controller_registry *registry,
                           uint16_t vendor, uint16_t device,
                           struct controller_report *out);

/* Axial deadzone in raw axis units: values with |value| <= deadzone
 * read as 0 (stick drift suppression), larger values pass through
 * unchanged. A negative deadzone is treated as 0. */
int32_t controller_apply_deadzone(int32_t value, int32_t deadzone);

#endif
