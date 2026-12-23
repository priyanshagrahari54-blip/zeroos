/*
 * Host checks for the pure controller driver core
 * (kernel/controller_core.c): the tested-only claim gate, connect /
 * disconnect lifecycle, validated input-report policy, and axial
 * deadzone handling.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/controller_core.h"

static int checks;

#define CHECK(cond) do { ++checks; assert(cond); } while (0)

int main(void) {
    struct controller_registry reg;
    struct controller_capability cap;
    struct controller_report report;
    struct controller_report stored;

    memset(&report, 0, sizeof(report));
    memset(&stored, 0, sizeof(stored));

    /* Empty registry: nothing registered, nothing claimed, fail-closed. */
    controller_registry_init(&reg);
    CHECK(controller_registered_count(&reg) == 0U);
    CHECK(controller_claimed_count(&reg) == 0U);
    CHECK(controller_device_claimed(&reg, 0x045eU, 0x028eU) == 0);
    CHECK(controller_device_claimed(0, 0x045eU, 0x028eU) == 0);
    CHECK(controller_registered_count(0) == 0U);
    CHECK(controller_claimed_count(0) == 0U);
    CHECK(controller_connect(&reg, 0x045eU, 0x028eU) == -1);
    CHECK(controller_disconnect(&reg, 0x045eU, 0x028eU) == -1);
    CHECK(controller_read_report(&reg, 0x045eU, 0x028eU, &stored) == -1);

    /* Untested but connected: recorded, never claimed, reports refused. */
    CHECK(controller_register_device(&reg, 0x045eU, 0x028eU, 1, 0) == 0);
    CHECK(controller_registered_count(&reg) == 1U);
    CHECK(controller_claimed_count(&reg) == 0U);
    CHECK(controller_device_claimed(&reg, 0x045eU, 0x028eU) == 0);
    report.seq = 1;
    report.axis_count = 4;
    report.axes[0] = 12000;
    report.axes[1] = -12000;
    report.axes[2] = 0;
    report.axes[3] = 32767;
    report.buttons = 0x0001U;
    CHECK(controller_submit_report(&reg, 0x045eU, 0x028eU, &report) == -1);
    CHECK(controller_read_report(&reg, 0x045eU, 0x028eU, &stored) == -1);

    /* Tested but disconnected: still not claimed until connected. */
    CHECK(controller_register_device(&reg, 0x054cU, 0x0ce6U, 0, 1) == 0);
    CHECK(controller_registered_count(&reg) == 2U);
    CHECK(controller_claimed_count(&reg) == 0U);
    CHECK(controller_device_claimed(&reg, 0x054cU, 0x0ce6U) == 0);
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    CHECK(controller_connect(&reg, 0x054cU, 0x0ce6U) == 0);
    CHECK(controller_claimed_count(&reg) == 1U);
    CHECK(controller_device_claimed(&reg, 0x054cU, 0x0ce6U) == 1);
    CHECK(controller_device_claimed(&reg, 0x054cU, 0x9999U) == 0);
    CHECK(controller_device_claimed(&reg, 0x9999U, 0x0ce6U) == 0);

    /* Claimed device: a well-formed report is accepted and stored. */
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == 0);
    CHECK(controller_read_report(&reg, 0x054cU, 0x0ce6U, &stored) == 0);
    CHECK(stored.seq == 1U);
    CHECK(stored.axis_count == 4U);
    CHECK(stored.axes[0] == 12000);
    CHECK(stored.axes[1] == -12000);
    CHECK(stored.axes[3] == 32767);
    CHECK(stored.buttons == 0x0001U);

    /* Replayed / stale sequences are refused and store nothing. */
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    report.seq = 0;
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    CHECK(controller_read_report(&reg, 0x054cU, 0x0ce6U, &stored) == 0);
    CHECK(stored.seq == 1U);

    /* Malformed reports are refused before they can store. */
    report.seq = 2;
    report.axis_count = 0;
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    report.axis_count = CTRL_MAX_AXES + 1U;
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    report.axis_count = CTRL_MAX_AXES;
    report.buttons = CTRL_BUTTON_MASK + 1U;
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    report.buttons = CTRL_BUTTON_MASK;
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == 0);
    CHECK(controller_read_report(&reg, 0x054cU, 0x0ce6U, &stored) == 0);
    CHECK(stored.seq == 2U);
    CHECK(stored.axis_count == CTRL_MAX_AXES);
    CHECK(stored.buttons == CTRL_BUTTON_MASK);
    CHECK(controller_submit_report(0, 0x054cU, 0x0ce6U, &report) == -1);
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, 0) == -1);
    CHECK(controller_submit_report(&reg, 0x9999U, 0x9999U, &report) == -1);
    CHECK(controller_read_report(&reg, 0x054cU, 0x0ce6U, 0) == -1);

    /* Disconnect drops the claim and the stored report. */
    CHECK(controller_disconnect(&reg, 0x054cU, 0x0ce6U) == 0);
    CHECK(controller_claimed_count(&reg) == 0U);
    CHECK(controller_device_claimed(&reg, 0x054cU, 0x0ce6U) == 0);
    CHECK(controller_read_report(&reg, 0x054cU, 0x0ce6U, &stored) == -1);
    report.seq = 3;
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == -1);
    CHECK(controller_connect(&reg, 0x054cU, 0x0ce6U) == 0);
    CHECK(controller_submit_report(&reg, 0x054cU, 0x0ce6U, &report) == 0);

    /* Duplicates, a null registry and a full table are rejected. */
    CHECK(controller_register_device(&reg, 0x054cU, 0x0ce6U, 1, 1) == -1);
    CHECK(controller_register_device(0, 0x1U, 0x2U, 1, 1) == -1);
    CHECK(controller_register_device(&reg, 0x057eU, 0x2009U, 1, 0) == 0);
    CHECK(controller_register_device(&reg, 0x1209U, 0x0001U, 0, 0) == 0);
    CHECK(controller_register_device(&reg, 0x1234U, 0x5678U, 1, 1) == -1);
    CHECK(controller_registered_count(&reg) == 4U);
    CHECK(controller_claimed_count(&reg) == 1U);

    /* Explicit capability report mirrors the registry exactly. */
    CHECK(controller_capability_report(&reg, &cap) == 0);
    CHECK(cap.registered == 4U);
    CHECK(cap.claimed == 1U);
    CHECK(controller_capability_report(0, &cap) == -1);
    CHECK(controller_capability_report(&reg, 0) == -1);

    /* Axial deadzone: in-zone drift reads zero, deflection passes. */
    CHECK(controller_apply_deadzone(0, CTRL_DEFAULT_DEADZONE) == 0);
    CHECK(controller_apply_deadzone(3000, CTRL_DEFAULT_DEADZONE) == 0);
    CHECK(controller_apply_deadzone(-4096, CTRL_DEFAULT_DEADZONE) == 0);
    CHECK(controller_apply_deadzone(4096, CTRL_DEFAULT_DEADZONE) == 0);
    CHECK(controller_apply_deadzone(4097, CTRL_DEFAULT_DEADZONE) == 4097);
    CHECK(controller_apply_deadzone(-9000, CTRL_DEFAULT_DEADZONE) == -9000);
    CHECK(controller_apply_deadzone(1, 0) == 1);
    CHECK(controller_apply_deadzone(1, -5) == 1);
    CHECK(controller_apply_deadzone(32767, CTRL_DEFAULT_DEADZONE) == 32767);

    printf("controller-core-test: %d checks passed\n", checks);
    return 0;
}
