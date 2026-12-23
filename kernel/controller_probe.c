/*
 * Controller capability-claim guest probe. Compiled only under
 * ZEROOS_TEST_CONTROLLER_PROBE (make iso-controller-probe).
 *
 * Proves in the guest that the re-authorized controller claim
 * boundary holds: the capability report is explicit, a synthetic
 * registration marked untested (but connected) is refused by
 * controller_device_claimed(), input reports from that unclaimed
 * device are refused at the report gate, the axial deadzone reads
 * drift as zero, and the claimed count remains zero. No device is
 * bound and no bus is touched: the gate machine binds no gamepad
 * driver and exposes no controller to test one against, so the
 * honest production claim is zero controllers (see
 * docs/ZEROOS_MASTER/HARDWARE.md) until one is actually tested.
 */
#ifdef ZEROOS_TEST_CONTROLLER_PROBE

#include "controller_probe.h"

#include "kstring.h"
#include "task.h"
#include "controller_core.h"

static int controller_probe_started;

static void controller_probe_fail(const char *stage) {
    klog("ZEROOS: ctrl0: probe failed stage=%s.", stage);
}

static void controller_probe_task(void *argument) {
    struct controller_registry registry;
    struct controller_capability cap;
    struct controller_report report;
    struct controller_report stored;
    int refused;
    int reports_refused = 0;

    (void)argument;
    controller_registry_init(&registry);

    if (controller_capability_report(&registry, &cap) != 0) {
        controller_probe_fail("report");
        task_exit();
        return;
    }
    klog("ZEROOS: ctrl0: capability controllers_registered=%u "
         "controllers_claimed=%u.",
         (unsigned)cap.registered, (unsigned)cap.claimed);

    /* Register a synthetic controller explicitly marked NOT tested
     * (physically connected): the claimed lookup must refuse it, the
     * claimed count must not move, and its input reports must be
     * refused at the report gate. Connection alone never claims. */
    if (controller_register_device(&registry, 0x045eU, 0x028eU, 1, 0) != 0) {
        controller_probe_fail("register");
        task_exit();
        return;
    }
    refused = !controller_device_claimed(&registry, 0x045eU, 0x028eU) &&
              controller_claimed_count(&registry) == 0U;
    klog("ZEROOS: ctrl0: untested controller refused vendor=0x%x "
         "device=0x%x claimed=%d.",
         0x045eU, 0x028eU,
         controller_device_claimed(&registry, 0x045eU, 0x028eU));
    if (!refused) {
        controller_probe_fail("claim-gate");
        task_exit();
        return;
    }

    /* Report gate: a well-formed report and a malformed-axis report
     * from the unclaimed device are both refused, and nothing is
     * stored. The deadzone helper must also read in-zone drift as
     * exactly zero while passing real deflection through. */
    report.seq = 1;
    report.axis_count = 4;
    report.axes[0] = 12000;
    report.axes[1] = -12000;
    report.axes[2] = 0;
    report.axes[3] = 32767;
    report.buttons = 0x0001U;
    if (controller_submit_report(&registry, 0x045eU, 0x028eU, &report) != 0)
        reports_refused++;
    report.axis_count = CTRL_MAX_AXES + 1U;
    if (controller_submit_report(&registry, 0x045eU, 0x028eU, &report) != 0)
        reports_refused++;
    if (reports_refused != 2 ||
        controller_read_report(&registry, 0x045eU, 0x028eU, &stored) == 0 ||
        controller_apply_deadzone(3000, CTRL_DEFAULT_DEADZONE) != 0 ||
        controller_apply_deadzone(9000, CTRL_DEFAULT_DEADZONE) != 9000) {
        controller_probe_fail("report-policy");
        task_exit();
        return;
    }
    klog("ZEROOS: ctrl0: input report policy verified accepted=0 "
         "refused=%d deadzone_axis=0.",
         reports_refused);

    if (controller_capability_report(&registry, &cap) != 0 ||
        cap.claimed != 0U) {
        controller_probe_fail("final-report");
        task_exit();
        return;
    }
    klog("ZEROOS: ctrl0: controller capability probe complete claimed=%u "
         "refused_untested=%d.",
         (unsigned)cap.claimed, refused);
    task_exit();
}

void controller_probe_start(void) {
    uint64_t task_id = 0;

    if (controller_probe_started)
        return;
    controller_probe_started = 1;
    if (task_create(controller_probe_task, 0, &task_id) != 0)
        klog("ZEROOS: ctrl0: probe task creation failed.");
}

#endif /* ZEROOS_TEST_CONTROLLER_PROBE */
