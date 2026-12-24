/*
 * Physical Lenovo G560 measurement probe. Compiled only under
 * ZEROOS_TEST_G560_MEASURE_PROBE (make iso-g560-measure).
 *
 * Measures, inside the running system, the quantities the versioned
 * G560 benchmark protocol (tools/g560_benchmark.py) needs from the
 * guest itself and prints them as parseable serial markers for the
 * host-side collector (tools/g560_collect.py):
 *
 *   ZEROOS: g560measure0: measure probe begin.
 *   ZEROOS: g560measure0: session interactive boot_ms=<n>
 *       idle_used_pages=<n> total_pages=<n> free_pages=<n>.
 *   ZEROOS: g560measure0: session wait timeout polls=<n>.
 *   ZEROOS: g560measure0: thermal idle samples=<n> gaps=<n>
 *       mean_mc=<n> peak_mc=<n> min_mc=<n> state=<n>.
 *   ZEROOS: g560measure0: session desktop used_pages=<n>
 *       total_pages=<n> free_pages=<n>.
 *   ZEROOS: g560measure0: measure probe complete.
 *
 * Honesty rules, mirrored by the collector:
 * - boot_ms is the timer_monotonic_ns() stamp session_start()
 *   recorded (PIT/timer epoch to session-task launch). It is a
 *   kernel-side launch marker, not a frame-presented timestamp.
 * - memory figures are raw managed-page counts at the instant of
 *   reading; no conversion happens in the guest.
 * - a thermal sample counts only when the zone holds a genuine
 *   reading (temp_mc != 0; the zone sits at exactly 0 mC until a
 *   sensor feed calls thermal_report(), which no production path
 *   does yet). Every other 1 s tick is a counted gap, never a
 *   fabricated sample. A genuinely critical reading (temp_mc at or
 *   above the critical threshold) is a valid sample, not a gap.
 * - the desktop reading is taken after the 60 s idle sampling
 *   window so it reflects a settled desktop, and is skipped
 *   entirely when the session never launched.
 *
 * The probe powers the machine off when done (S5 via
 * power_shutdown), so an unattended physical run is one boot.
 * QEMU runs it for CI execution evidence only: QEMU has no thermal
 * sensor feed here, so the thermal line reports gaps and the
 * collector refuses the data — by design.
 */
#ifdef ZEROOS_TEST_G560_MEASURE_PROBE

#include "g560_measure_probe.h"

#include "g560_measure_core.h"
#include "kstring.h"
#include "memory.h"
#include "power.h"
#include "session.h"
#include "syscall.h"
#include "task.h"
#include "thermal.h"
#include "timer.h"

static int g560_measure_started;

/* Session-launch wait: poll every 5 ticks (50 ms at PIT_HZ=100) for
 * up to 300 s, well past any plausible boot, then report timeout. */
#define G560_MEASURE_POLL_TICKS 5U
#define G560_MEASURE_POLL_LIMIT 6000U
/* Idle thermal sampling: one tick-set per second for 60 seconds. */
#define G560_MEASURE_SAMPLE_TICKS 100U
#define G560_MEASURE_SAMPLES 60U

static void g560_measure_fail(const char *stage)
{
    klog("ZEROOS: g560measure0: probe failed stage=%s.", stage);
}

static void g560_measure_task(void *argument)
{
    struct zeroos_g560_measure_gauge gauge;
    uint64_t interactive_ns;
    uint64_t total_pages;
    uint64_t free_pages;
    uint32_t polls;
    uint32_t index;
    int session_seen;

    (void)argument;
    zeroos_g560_gauge_init(&gauge);
    klog("ZEROOS: g560measure0: measure probe begin.");

    /* Wait for the kernel-side interactive-desktop marker. */
    session_seen = 0;
    interactive_ns = 0;
    for (polls = 0; polls < G560_MEASURE_POLL_LIMIT; polls++) {
        interactive_ns = session_interactive_ns();
        if (interactive_ns != 0) {
            session_seen = 1;
            break;
        }
        if (task_sleep_ticks(G560_MEASURE_POLL_TICKS) != 0)
            break;
    }
    if (session_seen) {
        total_pages = memory_total_pages();
        free_pages = memory_free_pages();
        klog("ZEROOS: g560measure0: session interactive boot_ms=%llu "
             "idle_used_pages=%llu total_pages=%llu free_pages=%llu.",
             (unsigned long long)(interactive_ns / 1000000ULL),
             (unsigned long long)(total_pages - free_pages),
             (unsigned long long)total_pages,
             (unsigned long long)free_pages);
    } else {
        klog("ZEROOS: g560measure0: session wait timeout polls=%u.",
             (unsigned)polls);
    }

    /* Idle thermal window: 60 one-second samples of zone 0. */
    for (index = 0; index < G560_MEASURE_SAMPLES; index++) {
        int32_t temp_mc = thermal_zone0_temp_mc();
        zeroos_g560_gauge_sample(&gauge, temp_mc != 0, temp_mc);
        if (task_sleep_ticks(G560_MEASURE_SAMPLE_TICKS) != 0)
            break;
    }
    klog("ZEROOS: g560measure0: thermal idle samples=%llu gaps=%llu "
         "mean_mc=%d peak_mc=%d min_mc=%d state=%d.",
         (unsigned long long)gauge.samples,
         (unsigned long long)gauge.gaps,
         (int)zeroos_g560_gauge_mean_mc(&gauge),
         (int)gauge.peak_mc, (int)gauge.min_mc,
         (int)thermal_zone0_state());

    /* Settled-desktop memory reading (only with a live session). */
    if (session_seen) {
        total_pages = memory_total_pages();
        free_pages = memory_free_pages();
        klog("ZEROOS: g560measure0: session desktop "
             "used_pages=%llu total_pages=%llu free_pages=%llu.",
             (unsigned long long)(total_pages - free_pages),
             (unsigned long long)total_pages,
             (unsigned long long)free_pages);
    }

    klog("ZEROOS: g560measure0: measure probe complete.");
    if (power_shutdown(ZEROOS_POWER_ACTION_POWEROFF) != 0)
        g560_measure_fail("poweroff-refused");
    task_exit();
}

void g560_measure_probe_start(void)
{
    uint64_t task_id = 0;

    if (g560_measure_started)
        return;
    g560_measure_started = 1;
    if (task_create(g560_measure_task, 0, &task_id) != 0)
        g560_measure_fail("task-create");
}

#endif /* ZEROOS_TEST_G560_MEASURE_PROBE */
