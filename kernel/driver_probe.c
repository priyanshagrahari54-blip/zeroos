/*
 * Driver failure-isolation guest probe. Compiled only under
 * ZEROOS_TEST_DRIVER_ISOLATION (make iso-driver-probe).
 *
 * Shape: a supervisor task owns a driver_core instance; the serving
 * worker runs in its own kernel task, beating a heartbeat counter.
 * Fault injection makes the worker stop serving and exit (the
 * cooperative driver-failure contract: there is no kernel task-kill
 * API, so a wedged task that never checks in again is detected by
 * the supervisor but cannot be force-terminated — see the bounded
 * claim in docs/ZEROOS_MASTER/HARDWARE.md). The supervisor detects
 * the stalled heartbeat, transitions the instance SERVING -> FAILED,
 * runs driver_cleanup (releasing every acquired resource through the
 * release callback), then brings a fresh instance to SERVING with a
 * new worker. An independent witness task beats every tick for the
 * whole run; its advance across the fault window proves unrelated
 * work was not stalled by the failure or the isolation.
 *
 * All instance transitions happen in the supervisor task (single
 * owner); workers only touch their own heartbeat/fault words.
 */
#ifdef ZEROOS_TEST_DRIVER_ISOLATION

#include "driver_probe.h"

#include "driver_core.h"
#include "driver_probe_core.h"
#include "kstring.h"
#include "task.h"
#include "timer.h"

static volatile uint32_t drv0_heartbeat;
static volatile uint32_t drv0_fault;
static volatile uint32_t witness_seq;
static uint32_t drv0_released;

static int driver_probe_started;

/* Simulated serving worker: beats, then exits for good once the
 * supervisor injects the fault. */
static void driver0_worker(void *argument) {
    (void)argument;
    for (;;) {
        if (drv0_fault)
            task_exit();
        drv0_heartbeat++;
        (void)task_sleep_ticks(2U);
    }
}

/* Unrelated service witness: never stops, never touches driver0. */
static void witness_worker(void *argument) {
    (void)argument;
    for (;;) {
        witness_seq++;
        (void)task_sleep_ticks(1U);
    }
}

static int drv0_release(void *context, uint32_t resource) {
    (void)resource;
    (*(uint32_t *)context)++;
    return 0;
}

static void driver_probe_fail(const char *stage) {
    klog("ZEROOS: driver0: probe failed stage=%s.", stage);
}

/* Walk one fresh instance NEW -> SERVING and acquire its resources. */
static int driver0_bring_up(struct driver_instance *inst) {
    static const enum driver_state walk[] = {
        DRIVER_DISCOVERED, DRIVER_MATCHED, DRIVER_PROBED, DRIVER_ACQUIRED,
        DRIVER_CONFIGURED, DRIVER_REGISTERED, DRIVER_SERVING
    };
    uint32_t i;

    inst->state = DRIVER_NEW;
    inst->resources = 0;
    inst->context = &drv0_released;
    inst->release = drv0_release;
    for (i = 0; i < sizeof(walk) / sizeof(walk[0]); i++) {
        if (driver_transition(inst, walk[i]) != 0)
            return -1;
        if (walk[i] == DRIVER_ACQUIRED) {
            uint32_t r;
            for (r = 0; r < 3U; r++) {
                if (driver_resource_acquire(inst, r) != 0)
                    return -2;
            }
        }
    }
    return 0;
}

/* Spawn the serving worker and wait until its heartbeat advances. */
static int driver0_spawn_serving(void) {
    uint64_t task_id = 0;
    uint32_t before;
    uint64_t deadline;

    drv0_fault = 0;
    drv0_heartbeat = 0;
    if (task_create(driver0_worker, 0, &task_id) != 0)
        return -1;
    before = drv0_heartbeat;
    deadline = timer_ticks() + 200ULL;
    while (drv0_heartbeat == before) {
        if (timer_ticks() > deadline)
            return -2;
        (void)task_sleep_ticks(2U);
    }
    return 0;
}

static void driver_probe_task(void *argument) {
    struct driver_instance inst;
    uint64_t task_id = 0;
    uint32_t witness_start;
    uint32_t witness_advanced;
    uint32_t released_before;
    uint64_t last_change;
    uint64_t deadline;
    uint32_t last_seq;
    int isolated = 0;
    int restarted = 0;
    int witness_ok = 0;

    (void)argument;

    if (task_create(witness_worker, 0, &task_id) != 0) {
        driver_probe_fail("witness-create");
        task_exit();
        return;
    }

    if (driver0_bring_up(&inst) != 0) {
        driver_probe_fail("bring-up");
        task_exit();
        return;
    }
    if (driver0_spawn_serving() != 0) {
        driver_probe_fail("spawn");
        task_exit();
        return;
    }
    klog("ZEROOS: driver0: serving heartbeat=%u.", (unsigned)drv0_heartbeat);

    /* Fault window: snapshot the witness, then stop the worker. */
    witness_start = witness_seq;
    drv0_fault = 1;
    klog("ZEROOS: driver0: fault injected.");

    /* Detect the stall: heartbeat frozen past the threshold. */
    last_seq = drv0_heartbeat;
    last_change = timer_ticks();
    deadline = last_change + 600ULL;
    while (!driver_probe_heartbeat_stalled(last_change, timer_ticks())) {
        if (drv0_heartbeat != last_seq) {
            last_seq = drv0_heartbeat;
            last_change = timer_ticks();
        }
        if (timer_ticks() > deadline) {
            driver_probe_fail("no-stall-detected");
            task_exit();
            return;
        }
        (void)task_sleep_ticks(2U);
    }

    /* Isolate: SERVING -> FAILED, then cleanup releases resources. */
    released_before = drv0_released;
    if (driver_transition(&inst, DRIVER_FAILED) != 0 ||
        driver_cleanup(&inst) != 0 ||
        (drv0_released - released_before) != 3U) {
        driver_probe_fail("isolate");
        task_exit();
        return;
    }
    isolated = 1;
    witness_advanced = driver_probe_advance(witness_start, witness_seq);
    witness_ok = driver_probe_witness_ok(witness_advanced);
    klog("ZEROOS: driver0: isolated resources_released=%u "
         "witness_advanced=%u.",
         (unsigned)(drv0_released - released_before),
         (unsigned)witness_advanced);

    /* Restart a fresh serving instance with a new worker. */
    if (driver0_bring_up(&inst) != 0 || driver0_spawn_serving() != 0) {
        driver_probe_fail("restart");
        task_exit();
        return;
    }
    restarted = 1;
    klog("ZEROOS: driver0: restarted serving heartbeat=%u.",
         (unsigned)drv0_heartbeat);

    if (!driver_probe_verdict(isolated, restarted, witness_ok)) {
        driver_probe_fail("verdict");
        task_exit();
        return;
    }
    klog("ZEROOS: driver0: driver isolation probe complete "
         "isolated=%d restarted=%d witness_ok=%d.",
         isolated, restarted, witness_ok);
    task_exit();
}

void driver_probe_start(void) {
    uint64_t task_id = 0;

    if (driver_probe_started)
        return;
    driver_probe_started = 1;
    if (task_create(driver_probe_task, 0, &task_id) != 0)
        klog("ZEROOS: driver0: probe task creation failed.");
}

#endif /* ZEROOS_TEST_DRIVER_ISOLATION */
