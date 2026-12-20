#include "scheduler_stress.h"

#ifdef ZEROOS_TEST_SCHEDULER_SOAK

#ifndef ZEROOS_BOOT_CERTIFICATION
#error "ZEROOS_TEST_SCHEDULER_SOAK requires ZEROOS_BOOT_CERTIFICATION"
#endif

#include "cpu.h"
#include "scheduler.h"
#include "smp.h"
#include "sync.h"
#include "task.h"
#include "timer.h"

extern void serial_write_public(const char *text);
extern void serial_write_u64(uint64_t value);

#define ZEROOS_STAGE1_SOAK_BATCH 64ULL
#define ZEROOS_STAGE1_SOAK_PHASE_STARTING 1ULL
#define ZEROOS_STAGE1_SOAK_PHASE_YIELDING 2ULL
#define ZEROOS_STAGE1_SOAK_PHASE_VALIDATING 3ULL
#define ZEROOS_STAGE1_SOAK_PHASE_SLEEPING 4ULL
#define ZEROOS_STAGE1_SOAK_PHASE_DONE 5ULL
#define ZEROOS_STAGE1_SOAK_PHASE_FAILED 6ULL

static struct atomic_u64 scheduler_soak_stop;
static struct atomic_u64 scheduler_soak_workers_completed;
static struct atomic_u64 scheduler_soak_failures;
static struct atomic_u64 scheduler_soak_worker_iterations[
    ZEROOS_STAGE1_SOAK_WORKERS];
static struct atomic_u64 scheduler_soak_worker_phases[
    ZEROOS_STAGE1_SOAK_WORKERS];
static uint64_t scheduler_soak_worker_cpu_masks[ZEROOS_STAGE1_SOAK_WORKERS];
static uint64_t scheduler_soak_worker_task_ids[ZEROOS_STAGE1_SOAK_WORKERS];
static uint64_t scheduler_soak_start_tick;
static uint64_t scheduler_soak_stop_tick;
static int scheduler_soak_started;

static void scheduler_soak_worker_fail(uint32_t worker, const char *reason) {
    atomic_u64_fetch_add(&scheduler_soak_failures,1);
    atomic_u64_store(&scheduler_soak_stop,1);
    if (worker<ZEROOS_STAGE1_SOAK_WORKERS)
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_FAILED);
    serial_write_public("ZEROOS: scheduler SMP soak worker failure worker=");
    serial_write_u64(worker);
    serial_write_public(" reason=");
    serial_write_public(reason);
    serial_write_public(".\n");
}

static void scheduler_soak_worker(void *argument) {
    uint32_t worker=(uint32_t)(uintptr_t)argument;
    uint64_t pending_iterations=0;

    if (worker>=ZEROOS_STAGE1_SOAK_WORKERS) {
        scheduler_soak_worker_fail(worker,"invalid worker index");
        return;
    }
    {
        uint32_t cpu_id=cpu_current_id();
        if (cpu_id>=64U) {
            scheduler_soak_worker_fail(worker,"CPU index exceeds coverage mask");
            return;
        }
        __atomic_fetch_or(&scheduler_soak_worker_cpu_masks[worker],
                          1ULL<<cpu_id,__ATOMIC_ACQ_REL);
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_STARTING);
        serial_write_public("ZEROOS: scheduler SMP soak worker started worker=");
        serial_write_u64(worker);
        serial_write_public(" cpu=");
        serial_write_u64(cpu_id);
        serial_write_public(".\n");
    }

    for (;;) {
        uint32_t cpu_id;

        if (atomic_u64_load(&scheduler_soak_stop)!=0)
            break;

        ++pending_iterations;
        scheduler_yield();
        if ((pending_iterations % ZEROOS_STAGE1_SOAK_BATCH)!=0)
            continue;

        atomic_u64_fetch_add(&scheduler_soak_worker_iterations[worker],
                             ZEROOS_STAGE1_SOAK_BATCH);
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_YIELDING);
        pending_iterations=0;
        cpu_id=cpu_current_id();
        if (cpu_id>=64U) {
            scheduler_soak_worker_fail(worker,
                                       "CPU index exceeds coverage mask");
            break;
        }
        __atomic_fetch_or(&scheduler_soak_worker_cpu_masks[worker],
                          1ULL<<cpu_id,__ATOMIC_ACQ_REL);

        /* Revalidate task/context/stack/runqueue ownership under concurrent
         * SMP yields, then exercise the timed-wakeup path once per batch. */
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_VALIDATING);
        if (task_debug_validate()!=0) {
            scheduler_soak_worker_fail(worker,"task invariant validation failed");
            break;
        }
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_SLEEPING);
        if (scheduler_sleep_ticks(ZEROOS_STAGE1_SOAK_SLEEP_TICKS)!=0) {
            scheduler_soak_worker_fail(worker,"timed sleep failed");
            break;
        }
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_STARTING);
    }

    if (pending_iterations!=0)
        atomic_u64_fetch_add(&scheduler_soak_worker_iterations[worker],
                             pending_iterations);
    /* The worker's failure reason is part of the post-mortem.  Preserve it
     * while allowing other workers to report normal completion. */
    if (atomic_u64_load(&scheduler_soak_worker_phases[worker])!=
        ZEROOS_STAGE1_SOAK_PHASE_FAILED)
        atomic_u64_store(&scheduler_soak_worker_phases[worker],
                         ZEROOS_STAGE1_SOAK_PHASE_DONE);
    atomic_u64_fetch_add(&scheduler_soak_workers_completed,1);
}

int scheduler_stress_start(void) {
    if (scheduler_soak_started || smp_online_count()<2U)
        return -1;

    scheduler_soak_started=1;
    scheduler_soak_start_tick=timer_ticks();
    scheduler_soak_stop_tick=0;
    atomic_u64_init(&scheduler_soak_stop,0);
    atomic_u64_init(&scheduler_soak_workers_completed,0);
    atomic_u64_init(&scheduler_soak_failures,0);
    for (uint32_t i=0; i<ZEROOS_STAGE1_SOAK_WORKERS; ++i) {
        atomic_u64_init(&scheduler_soak_worker_iterations[i],0);
        atomic_u64_init(&scheduler_soak_worker_phases[i],0);
        __atomic_store_n(&scheduler_soak_worker_cpu_masks[i],0,
                         __ATOMIC_RELEASE);
        scheduler_soak_worker_task_ids[i]=0;
    }

    /* Emit the exact-line gate marker before workers are published; once
     * task_create() runs, AP worker diagnostics can be scheduled concurrently. */
    serial_write_public("ZEROOS: scheduler SMP soak started (workers=4, target_ticks=60000).\n");

    for (uint32_t i=0; i<ZEROOS_STAGE1_SOAK_WORKERS; ++i) {
        if (task_create(scheduler_soak_worker,(void *)(uintptr_t)i,
                        &scheduler_soak_worker_task_ids[i])!=0) {
            atomic_u64_fetch_add(&scheduler_soak_failures,1);
            atomic_u64_store(&scheduler_soak_stop,1);
            return -1;
        }
    }
    return 0;
}

int scheduler_stress_poll(struct scheduler_stress_result *result) {
    uint64_t now;
    uint64_t elapsed;
    uint64_t total_iterations=0;
    uint64_t minimum_iterations=~0ULL;
    uint64_t worker_cpu_mask=0;
    uint64_t completed;
    uint64_t failures;
    int all_workers_reaped=1;

    if (!result || !scheduler_soak_started)
        return -1;

    now=timer_ticks();
    elapsed=now-scheduler_soak_start_tick;
    failures=atomic_u64_load(&scheduler_soak_failures);

    if (elapsed>=ZEROOS_STAGE1_SOAK_TICKS &&
        atomic_u64_load(&scheduler_soak_stop)==0) {
        scheduler_soak_stop_tick=now;
        atomic_u64_store(&scheduler_soak_stop,1);
    }

    completed=atomic_u64_load(&scheduler_soak_workers_completed);
    for (uint32_t i=0; i<ZEROOS_STAGE1_SOAK_WORKERS; ++i) {
        uint64_t iterations=atomic_u64_load(
            &scheduler_soak_worker_iterations[i]);
        uint64_t worker_mask=__atomic_load_n(
            &scheduler_soak_worker_cpu_masks[i],__ATOMIC_ACQUIRE);

        result->worker_iterations[i]=iterations;
        result->worker_cpu_masks[i]=worker_mask;
        result->worker_phases[i]=atomic_u64_load(
            &scheduler_soak_worker_phases[i]);
        total_iterations+=iterations;
        if (iterations<minimum_iterations)
            minimum_iterations=iterations;
        worker_cpu_mask|=worker_mask;
        if (completed==ZEROOS_STAGE1_SOAK_WORKERS &&
            (!scheduler_soak_worker_task_ids[i] ||
             task_lookup(scheduler_soak_worker_task_ids[i])!=0))
            all_workers_reaped=0;
    }

    result->elapsed_ticks=elapsed;
    result->total_iterations=total_iterations;
    result->minimum_worker_iterations=minimum_iterations;
    result->worker_cpu_mask=worker_cpu_mask;
    result->completed_workers=completed;
    result->failures=failures;

    if (failures!=0)
        return -1;
    if (atomic_u64_load(&scheduler_soak_stop)!=0 &&
        completed<ZEROOS_STAGE1_SOAK_WORKERS &&
        now-scheduler_soak_stop_tick>ZEROOS_STAGE1_SOAK_DRAIN_TICKS)
        return -1;
    if (completed==ZEROOS_STAGE1_SOAK_WORKERS && !all_workers_reaped &&
        now-scheduler_soak_stop_tick>ZEROOS_STAGE1_SOAK_DRAIN_TICKS)
        return -1;
    if (completed==ZEROOS_STAGE1_SOAK_WORKERS && all_workers_reaped)
        return 1;
    return 0;
}

#endif
