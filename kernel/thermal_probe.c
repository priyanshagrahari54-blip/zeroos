/*
 * Thermal fault-injection guest probe. Compiled only under
 * ZEROOS_TEST_THERMAL_PROBE (make iso-thermal-probe).
 *
 * Phase 1 (WARNING): inject 75 C — above the 70 C warn threshold —
 * and prove the system keeps running in the WARNING state (timer
 * ticks keep advancing, no shutdown). Phase 2 (CRITICAL): inject
 * 95 C — above the 90 C critical threshold — thermal_report()
 * logs the transition and initiates the controlled S5 shutdown;
 * a successful shutdown powers the guest off inside the call, so
 * reaching the line after it means the transition was refused and
 * the probe reports failure.
 */
#ifdef ZEROOS_TEST_THERMAL_PROBE

#include "thermal_probe.h"

#include "kstring.h"
#include "task.h"
#include "thermal.h"
#include "timer.h"

static int thermal_probe_started;

static void thermal_probe_fail(const char *stage) {
    klog("ZEROOS: thermal0: probe failed stage=%s.", stage);
}

static void thermal_probe_task(void *argument) {
    uint64_t base;
    uint64_t advanced;
    int state;

    (void)argument;
    thermal_init();
    klog("ZEROOS: thermal0: fault injection probe started.");

    /* Baseline: a cool sample keeps the zone NORMAL. */
    thermal_test_inject(65000);
    (void)task_sleep_ticks(2U);

    /* Phase 1: WARNING must not stop the system. */
    base = timer_ticks();
    thermal_test_inject(75000);
    (void)task_sleep_ticks(20U);
    advanced = timer_ticks() - base;
    state = (int)thermal_zone0_state();
    if (state != ZEROOS_THERMAL_WARNING || advanced < 20ULL) {
        thermal_probe_fail("warning");
        task_exit();
        return;
    }
    klog("ZEROOS: thermal0: warning handled state=%d ticks=%u.",
         state, (unsigned)advanced);

    /* Phase 2: CRITICAL drives the controlled shutdown. */
    thermal_test_inject(95000);
    (void)task_sleep_ticks(20U);
    thermal_probe_fail("shutdown-refused");
    task_exit();
}

void thermal_probe_start(void) {
    uint64_t task_id = 0;

    if (thermal_probe_started)
        return;
    thermal_probe_started = 1;
    if (task_create(thermal_probe_task, 0, &task_id) != 0)
        klog("ZEROOS: thermal0: probe task creation failed.");
}

#endif /* ZEROOS_TEST_THERMAL_PROBE */
