#ifndef ZEROOS_SCHEDULER_STRESS_H
#define ZEROOS_SCHEDULER_STRESS_H

#include "types.h"

#define ZEROOS_STAGE1_SOAK_WORKERS 4U
#define ZEROOS_STAGE1_SOAK_SLEEP_TICKS 10ULL
#define ZEROOS_STAGE1_SOAK_TICKS 60000ULL
#define ZEROOS_STAGE1_SOAK_DRAIN_TICKS 500ULL
#define ZEROOS_STAGE1_SOAK_PROGRESS_TICKS 6000ULL
#define ZEROOS_STAGE1_SOAK_MIN_WORKER_ITERATIONS 100000ULL

struct scheduler_stress_result {
    uint64_t elapsed_ticks;
    uint64_t total_iterations;
    uint64_t minimum_worker_iterations;
    uint64_t worker_cpu_mask;
    uint64_t completed_workers;
    uint64_t failures;
    uint64_t worker_iterations[ZEROOS_STAGE1_SOAK_WORKERS];
    uint64_t worker_cpu_masks[ZEROOS_STAGE1_SOAK_WORKERS];
    uint64_t worker_phases[ZEROOS_STAGE1_SOAK_WORKERS];
};

#ifdef ZEROOS_TEST_SCHEDULER_SOAK
int scheduler_stress_start(void);
/* Returns 0 while active/draining, 1 after every worker has been reaped,
 * and -1 on an invariant failure or bounded-drain timeout. */
int scheduler_stress_poll(struct scheduler_stress_result *result);
#endif

#endif
