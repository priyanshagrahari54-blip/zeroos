/*
 * Production thermal feeder. See thermal_sensor.h for the contract
 * and the absent-sensor honesty rules.
 */
#include "thermal_sensor.h"

#include "cpu.h"
#include "kstring.h"
#include "task.h"
#include "thermal.h"
#include "thermal_core.h"

#define MSR_IA32_THERMAL_STATUS 0x19CU
#define THERMAL_FEED_PERIOD_TICKS 200U /* PIT runs at 100 Hz: ~2 s */

static int feeder_started;

int thermal_sensor_sample(int32_t *temp_mc) {
    uint32_t cpuid6_eax;
    uint64_t status;

    if (!temp_mc)
        return -1;
    if (!cpu_is_intel())
        return -1;
    cpuid6_eax = cpu_cpuid6_eax();
    if (!(cpuid6_eax & 1U))
        return -1;
    status = cpu_read_msr(MSR_IA32_THERMAL_STATUS);
    return thermal_dts_decode((uint32_t)status, cpuid6_eax, temp_mc);
}

static void thermal_feed_task(void *argument) {
    int announced = 0;

    (void)argument;
    for (;;) {
        int32_t temp_mc;

        if (thermal_sensor_sample(&temp_mc) == 0) {
            if (!announced) {
                klog("ZEROOS: thermal0: DTS sensor feeding zone0 "
                     "temperature_mc=%d.", (int)temp_mc);
                announced = 1;
            }
            (void)thermal_report(1, temp_mc);
        } else if (!announced) {
            klog("ZEROOS: thermal0: no digital temperature sensor on "
                 "this machine; zone0 unfed and stays NORMAL.");
            announced = 1;
        }
        (void)task_sleep_ticks(THERMAL_FEED_PERIOD_TICKS);
    }
}

void thermal_sensor_start(void) {
    uint64_t task_id;

    if (feeder_started)
        return;
    thermal_init();
    if (task_create(thermal_feed_task, 0, &task_id) != 0) {
        klog("ZEROOS: thermal0: feeder task create failed; zone0 unfed.");
        return;
    }
    feeder_started = 1;
}
