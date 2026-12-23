/*
 * Kernel thermal-zone glue. See thermal.h for the contract. Zone0
 * thresholds: WARNING at 70 C, CRITICAL at 90 C; entering CRITICAL
 * initiates a controlled S5 shutdown (once).
 */
#include "thermal.h"

#include "kstring.h"
#include "power.h"
#include "syscall.h"

#define THERMAL_ZONE0_WARN_MC 70000
#define THERMAL_ZONE0_CRIT_MC 90000

static struct zeroos_thermal_zone zone0;
static int zone0_ready;
static int shutdown_initiated;

static const char *thermal_state_name(int state) {
    switch (state) {
    case ZEROOS_THERMAL_WARNING:
        return "warning";
    case ZEROOS_THERMAL_CRITICAL:
        return "critical";
    case ZEROOS_THERMAL_NORMAL:
    default:
        return "normal";
    }
}

void thermal_init(void) {
    if (zone0_ready)
        return;
    if (thermal_zone_init(&zone0, THERMAL_ZONE0_WARN_MC,
                          THERMAL_ZONE0_CRIT_MC) == 0)
        zone0_ready = 1;
}

int thermal_report(int sample_valid, int32_t temp_mc) {
    int previous;
    int state;

    thermal_init();
    if (!zone0_ready)
        return ZEROOS_THERMAL_CRITICAL;
    previous = (int)zone0.state;
    state = thermal_zone_update(&zone0, sample_valid, temp_mc);
    if (state < 0)
        state = ZEROOS_THERMAL_CRITICAL;
    if (state != previous) {
        klog("ZEROOS: thermal0: state %s temperature_mc=%d.",
             thermal_state_name(state), (int)zone0.temp_mc);
    }
    if (state == ZEROOS_THERMAL_CRITICAL && previous != ZEROOS_THERMAL_CRITICAL &&
        !shutdown_initiated) {
        shutdown_initiated = 1;
        klog("ZEROOS: thermal0: critical; initiating controlled shutdown.");
        (void)power_shutdown(ZEROOS_POWER_ACTION_POWEROFF);
        /* Reached only when the transition was refused. */
        klog("ZEROOS: thermal0: controlled shutdown refused.");
    }
    return state;
}

enum zeroos_thermal_state thermal_zone0_state(void) {
    thermal_init();
    return zone0.state;
}

int32_t thermal_zone0_temp_mc(void) {
    thermal_init();
    return zone0.temp_mc;
}

#ifdef ZEROOS_TEST_THERMAL_PROBE
void thermal_test_inject(int32_t temp_mc) {
    (void)thermal_report(1, temp_mc);
}

void thermal_test_inject_invalid(void) {
    (void)thermal_report(0, 0);
}
#endif
