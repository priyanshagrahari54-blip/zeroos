#include "scheduler_race_stress.h"

#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS

#ifndef ZEROOS_BOOT_CERTIFICATION
#error "ZEROOS_TEST_SCHEDULER_RACE_STRESS requires ZEROOS_BOOT_CERTIFICATION"
#endif

#include "acpi.h"
#include "cpu.h"
#include "process.h"
#include "scheduler.h"
#include "smp.h"
#include "sync.h"
#include "interrupts.h"
#include "task.h"
#include "thread.h"
#include "timer.h"
#include "vmm.h"
#include "wait.h"

extern void serial_write_public(const char *text);

#define ZEROOS_RACE_WAIT_TICKS 200ULL
#define ZEROOS_RACE_CHILD_SPIN_LIMIT 100000000ULL
#define ZEROOS_RACE_SLEEP_WAKE_DELAY 100ULL
#define ZEROOS_RACE_SLEEP_TIMEOUT_DELAY 3ULL
#define ZEROOS_RACE_SLEEP_EDGE_DELAY 3ULL
#define ZEROOS_RACE_TIMER_WRAP_DELAY 2000ULL
#define ZEROOS_RACE_TIMER_WRAP_START_MARGIN 1000ULL
#define ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS 1000ULL
#define ZEROOS_RACE_CONCURRENT_WAKE_SLEEP 1000ULL
#define ZEROOS_RACE_CONCURRENT_WAKE_SPIN_LIMIT 10000000ULL

#define ZEROOS_RACE_MODE_EARLY_WAKE 0ULL
#define ZEROOS_RACE_MODE_TIMEOUT 1ULL
#define ZEROOS_RACE_MODE_DEADLINE_EDGE 2ULL

#define ZEROOS_RACE_OUTCOME_WAKE 1ULL
#define ZEROOS_RACE_OUTCOME_TIMEOUT 2ULL

struct scheduler_race_sleep_state {
    struct atomic_u64 start_sequence;
    struct atomic_u64 call_sequence;
    struct atomic_u64 return_sequence;
    struct atomic_u64 done_sequence;
    struct atomic_u64 outcome_sequence;
    struct atomic_u64 mode;
    struct atomic_u64 deadline;
    struct atomic_u64 outcome;
    struct atomic_u64 wake_in_progress;
    struct atomic_u64 failures;
    struct atomic_u64 cpu_mask;
    struct atomic_u64 worker_finished;
    struct atomic_u64 last_sleep_result;
};

struct scheduler_race_wait_state {
    struct atomic_u64 start_sequence;
    struct atomic_u64 prepared_sequence;
    struct atomic_u64 wake_ack_sequence;
    struct atomic_u64 done_sequence;
    struct atomic_u64 failures;
    struct atomic_u64 cpu_mask;
    struct atomic_u64 worker_finished;
};

struct scheduler_race_timer_wrap_state {
    struct atomic_u64 start_sequence;
    struct atomic_u64 call_sequence;
    struct atomic_u64 worker_finished;
    struct atomic_u64 failures;
    struct atomic_u64 cpu_mask;
    struct atomic_u64 start_tick;
    struct atomic_u64 deadline;
    struct atomic_u64 observed_tick;
};

struct scheduler_race_concurrent_wake_state {
    struct atomic_u64 target_start_sequence;
    struct atomic_u64 target_call_sequence;
    struct atomic_u64 target_done_sequence;
    struct atomic_u64 target_finished;
    struct atomic_u64 caller_start_sequence;
    struct atomic_u64 caller_ready_sequence;
    struct atomic_u64 owner_locked_sequence;
    struct atomic_u64 caller_entered_sequence;
    struct atomic_u64 caller_done_sequence;
    struct atomic_u64 caller_finished;
    struct atomic_u64 caller_result;
    struct atomic_u64 failures;
    struct atomic_u64 target_cpu_mask;
    struct atomic_u64 caller_cpu_mask;
    struct task *target_task;
};

struct scheduler_race_child_context {
    struct atomic_u64 release_sequence;
    struct atomic_u64 cpu_mask;
    uint64_t expected_release;
};

struct scheduler_race_lifecycle_ids {
    process_id_t pid;
    thread_id_t tid;
    uint64_t task_id;
    uint64_t task_slot_address;
};

static struct wait_queue scheduler_race_wait_queue;
static struct scheduler_race_sleep_state scheduler_race_sleep;
static struct scheduler_race_wait_state scheduler_race_wait;
static struct scheduler_race_timer_wrap_state scheduler_race_timer_wrap;
static struct scheduler_race_concurrent_wake_state scheduler_race_concurrent_wake;

static void scheduler_race_write_u64(uint64_t value) {
    char digits[21];
    uint32_t count=0;
    char text[22];

    do {
        digits[count++]=(char)('0'+value%10ULL);
        value/=10ULL;
    } while (value && count<sizeof(digits)-1U);

    for (uint32_t i=0; i<count; ++i)
        text[i]=digits[count-1U-i];
    text[count]=0;
    serial_write_public(text);
}

static uint64_t scheduler_race_irq_save(void) {
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli"
                      : "=r"(flags)
                      :
                      : "memory");
    return flags;
}

static void scheduler_race_irq_restore(uint64_t flags) {
    __asm__ volatile ("pushq %0; popfq"
                      :
                      : "r"(flags)
                      : "memory", "cc");
}

static int scheduler_race_fail(const char *reason, uint64_t iteration) {
    serial_write_public("ZEROOS H4 FAILURE: ");
    serial_write_public(reason);
    serial_write_public(" iteration=");
    scheduler_race_write_u64(iteration);
    serial_write_public(".\n");
    return -1;
}

static void scheduler_race_record_cpu(struct atomic_u64 *mask) {
    uint32_t cpu=cpu_current_id();
    if (cpu<64U)
        __atomic_fetch_or(&mask->value,1ULL<<cpu,__ATOMIC_ACQ_REL);
}

static uint64_t scheduler_race_online_mask(void) {
    uint64_t mask=0;
    for (uint32_t cpu=0; cpu<ZEROOS_MAX_CPUS; ++cpu) {
        struct cpu_local *local=cpu_local_for_id(cpu);
        if (local && __atomic_load_n(&local->online,__ATOMIC_ACQUIRE))
            mask|=1ULL<<cpu;
    }
    return mask;
}

static int scheduler_race_deadline_reached(uint64_t deadline) {
    return (int64_t)(deadline-timer_ticks())<=0;
}

static int scheduler_race_wait_task_cpu(struct task *task,
                                        struct atomic_u64 *cpu_mask,
                                        uint32_t cpu_id) {
    uint64_t deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;
    (void)task;

    while (!(__atomic_load_n(&cpu_mask->value,__ATOMIC_ACQUIRE) &
             (1ULL<<cpu_id))) {
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
    return 0;
}

static int scheduler_race_wait_sequence(struct atomic_u64 *sequence,
                                        uint64_t expected) {
    uint64_t deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;
    while (atomic_u64_load(sequence)<expected) {
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
    return 0;
}

static int scheduler_race_wait_sequence_ticks(struct atomic_u64 *sequence,
                                              uint64_t expected,
                                              uint64_t timeout_ticks) {
    uint64_t deadline=timer_ticks()+timeout_ticks;
    while (atomic_u64_load(sequence)<expected) {
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
    return 0;
}

static int scheduler_race_wait_task_blocked(struct task *task,
                                            uint64_t timeout_ticks) {
    uint64_t deadline=timer_ticks()+timeout_ticks;
    while (__atomic_load_n(&task->state,__ATOMIC_ACQUIRE)!=TASK_BLOCKED ||
           !__atomic_load_n(&task->sleep_armed,__ATOMIC_ACQUIRE)) {
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
    return 0;
}

static int scheduler_race_wait_task_reaped(uint64_t task_id) {
    uint64_t deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;
    while (task_lookup(task_id)!=0) {
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
    return 0;
}

static uint64_t scheduler_race_child_cpu_mask(
    const struct scheduler_race_child_context *context) {
    return __atomic_load_n(&context->cpu_mask.value,__ATOMIC_ACQUIRE);
}

static void scheduler_race_child_entry(void *argument) {
    struct scheduler_race_child_context *context=
        (struct scheduler_race_child_context *)argument;

    if (!context)
        return;

    while (atomic_u64_load(&context->release_sequence)!=
           context->expected_release) {
        scheduler_race_record_cpu(&context->cpu_mask);
        cpu_relax();
    }
}

static void scheduler_race_sleep_worker(void *argument) {
    struct scheduler_race_sleep_state *state=
        (struct scheduler_race_sleep_state *)argument;

    if (!state)
        return;

    for (uint64_t iteration=1;
         iteration<=ZEROOS_STAGE1_RACE_ITERATIONS; ++iteration) {
        uint64_t mode;
        uint64_t deadline;
        uint64_t delay;
        uint64_t expected_outcome;
        int sleep_result;
        uint64_t wait_deadline;

        while (atomic_u64_load(&state->start_sequence)<iteration) {
            scheduler_race_record_cpu(&state->cpu_mask);
            scheduler_yield();
        }

        scheduler_race_record_cpu(&state->cpu_mask);
        mode=atomic_u64_load(&state->mode);
        if (mode==ZEROOS_RACE_MODE_EARLY_WAKE) {
            delay=ZEROOS_RACE_SLEEP_WAKE_DELAY;
            expected_outcome=ZEROOS_RACE_OUTCOME_WAKE;
        } else if (mode==ZEROOS_RACE_MODE_TIMEOUT) {
            delay=ZEROOS_RACE_SLEEP_TIMEOUT_DELAY;
            expected_outcome=ZEROOS_RACE_OUTCOME_TIMEOUT;
        } else if (mode==ZEROOS_RACE_MODE_DEADLINE_EDGE) {
            delay=ZEROOS_RACE_SLEEP_EDGE_DELAY;
            expected_outcome=0;
        } else {
            atomic_u64_fetch_add(&state->failures,1);
            atomic_u64_store(&state->worker_finished,1);
            return;
        }

        deadline=timer_ticks()+delay;
        atomic_u64_store(&state->deadline,deadline);
        atomic_u64_store(&state->call_sequence,iteration);
        sleep_result=task_sleep_until(deadline);
        atomic_u64_store(&state->last_sleep_result,(uint64_t)sleep_result);
        if (sleep_result!=0)
            atomic_u64_fetch_add(&state->failures,1);
        atomic_u64_store(&state->return_sequence,iteration);

        wait_deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;
        while (atomic_u64_load(&state->wake_in_progress)!=0) {
            if (scheduler_race_deadline_reached(wait_deadline)) {
                atomic_u64_fetch_add(&state->failures,1);
                atomic_u64_store(&state->worker_finished,1);
                return;
            }
            scheduler_yield();
        }
        while (atomic_u64_load(&state->outcome_sequence)<iteration) {
            if (scheduler_race_deadline_reached(wait_deadline)) {
                atomic_u64_fetch_add(&state->failures,1);
                atomic_u64_store(&state->worker_finished,1);
                return;
            }
            scheduler_yield();
        }

        uint64_t outcome=atomic_u64_load(&state->outcome);
        if ((expected_outcome && outcome!=expected_outcome) ||
            (outcome!=ZEROOS_RACE_OUTCOME_WAKE &&
             outcome!=ZEROOS_RACE_OUTCOME_TIMEOUT))
            atomic_u64_fetch_add(&state->failures,1);

        atomic_u64_store(&state->done_sequence,iteration);
    }

    atomic_u64_store(&state->worker_finished,1);
}

static int scheduler_race_wait_for_sleep_transition(struct task *task,
                                                    uint64_t iteration) {
    uint64_t deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;

    for (;;) {
        uint64_t returned=atomic_u64_load(&scheduler_race_sleep.return_sequence);
        uint8_t armed=__atomic_load_n(&task->sleep_armed,__ATOMIC_ACQUIRE);
        enum task_state task_state=__atomic_load_n(&task->state,
                                                   __ATOMIC_ACQUIRE);
        if (returned>=iteration)
            return 1;
        if (task_state==TASK_BLOCKED && armed)
            return 0;
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
}

static int scheduler_race_sleep_terminal(struct task *task,
                                        uint64_t iteration) {
    uint64_t deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;

    while (__atomic_load_n(&task->sleep_armed,__ATOMIC_ACQUIRE) &&
           __atomic_load_n(&task->state,__ATOMIC_ACQUIRE)==TASK_BLOCKED) {
        if (atomic_u64_load(&scheduler_race_sleep.return_sequence)>=iteration)
            break;
        if (scheduler_race_deadline_reached(deadline))
            return -1;
        scheduler_yield();
    }
    if (__atomic_load_n(&task->sleep_armed,__ATOMIC_ACQUIRE) ||
        __atomic_load_n(&task->state,__ATOMIC_ACQUIRE)==TASK_BLOCKED)
        return -1;
    return 0;
}

static void scheduler_race_publish_sleep_outcome(uint64_t iteration,
                                                 uint64_t outcome) {
    atomic_u64_store(&scheduler_race_sleep.outcome,outcome);
    atomic_u64_store(&scheduler_race_sleep.outcome_sequence,iteration);
    atomic_u64_store(&scheduler_race_sleep.wake_in_progress,0);
}

static int scheduler_race_sleep_test(uint32_t remote_cpu) {
    uint64_t worker_id=0;
    struct task *worker=0;
    uint64_t early_wakes=0;
    uint64_t forced_timeouts=0;
    uint64_t edge_attempts=0;
    uint64_t edge_wakes=0;
    uint64_t edge_timeouts=0;
    uint64_t duplicate_rejected=0;

    atomic_u64_init(&scheduler_race_sleep.start_sequence,0);
    atomic_u64_init(&scheduler_race_sleep.call_sequence,0);
    atomic_u64_init(&scheduler_race_sleep.return_sequence,0);
    atomic_u64_init(&scheduler_race_sleep.done_sequence,0);
    atomic_u64_init(&scheduler_race_sleep.outcome_sequence,0);
    atomic_u64_init(&scheduler_race_sleep.mode,0);
    atomic_u64_init(&scheduler_race_sleep.deadline,0);
    atomic_u64_init(&scheduler_race_sleep.outcome,0);
    atomic_u64_init(&scheduler_race_sleep.wake_in_progress,0);
    atomic_u64_init(&scheduler_race_sleep.failures,0);
    atomic_u64_init(&scheduler_race_sleep.cpu_mask,0);
    atomic_u64_init(&scheduler_race_sleep.worker_finished,0);
    atomic_u64_init(&scheduler_race_sleep.last_sleep_result,0);

    if (task_create(scheduler_race_sleep_worker,&scheduler_race_sleep,
                    &worker_id)!=0)
        return scheduler_race_fail("timed-sleep worker creation failed",0);
    worker=task_lookup(worker_id);
    if (!worker || task_set_affinity(worker,1ULL<<remote_cpu)!=0)
        return scheduler_race_fail("timed-sleep worker affinity failed",0);
    if (scheduler_race_wait_task_cpu(worker,
            &scheduler_race_sleep.cpu_mask,remote_cpu)!=0)
        return scheduler_race_fail("timed-sleep worker did not reach the AP",0);

    for (uint64_t iteration=1;
         iteration<=ZEROOS_STAGE1_RACE_ITERATIONS; ++iteration) {
        uint64_t mode=(iteration-1ULL)%3ULL;
        uint64_t deadline;
        uint64_t outcome=0;
        int wake_result;
        uint64_t wait_deadline;

        atomic_u64_store(&scheduler_race_sleep.mode,mode);
        atomic_u64_store(&scheduler_race_sleep.start_sequence,iteration);
        if (scheduler_race_wait_sequence(
                &scheduler_race_sleep.call_sequence,iteration)!=0)
            return scheduler_race_fail("timed-sleep worker start timed out",
                                       iteration);
        deadline=atomic_u64_load(&scheduler_race_sleep.deadline);
        wait_deadline=timer_ticks()+ZEROOS_RACE_WAIT_TICKS;

        if (mode==ZEROOS_RACE_MODE_EARLY_WAKE) {
            int transition=scheduler_race_wait_for_sleep_transition(worker,
                                                                      iteration);
            if (transition!=0)
                return scheduler_race_fail("early-wake sleeper failed to block",
                                           iteration);
            atomic_u64_store(&scheduler_race_sleep.wake_in_progress,1);
            wake_result=task_wake(worker);
            if (wake_result!=0)
                return scheduler_race_fail("early cancellation lost before deadline",
                                           iteration);
            outcome=ZEROOS_RACE_OUTCOME_WAKE;
            ++early_wakes;
        } else if (mode==ZEROOS_RACE_MODE_TIMEOUT) {
            int transition=scheduler_race_wait_for_sleep_transition(worker,
                                                                      iteration);
            if (transition!=0)
                return scheduler_race_fail("forced-timeout sleeper failed to block",
                                           iteration);
            while (!scheduler_race_deadline_reached(deadline) &&
                   atomic_u64_load(&scheduler_race_sleep.return_sequence)<
                       iteration) {
                if (scheduler_race_deadline_reached(wait_deadline))
                    return scheduler_race_fail("timeout deadline wait exceeded bound",
                                               iteration);
                scheduler_yield();
            }
            if (scheduler_race_sleep_terminal(worker,iteration)!=0)
                return scheduler_race_fail("timed sleep did not leave its queue at expiry",
                                           iteration);
            wake_result=task_wake(worker);
            if (wake_result!=-1)
                return scheduler_race_fail("wake was accepted after timeout won",
                                           iteration);
            outcome=ZEROOS_RACE_OUTCOME_TIMEOUT;
            ++forced_timeouts;
        } else {
            uint64_t edge_tick=deadline-1ULL;
            int transition=scheduler_race_wait_for_sleep_transition(worker,
                                                                      iteration);
            ++edge_attempts;
            if (transition<0)
                return scheduler_race_fail("deadline-edge sleeper state timed out",
                                           iteration);
            while (!scheduler_race_deadline_reached(edge_tick) &&
                   atomic_u64_load(&scheduler_race_sleep.return_sequence)<
                       iteration) {
                if (scheduler_race_deadline_reached(wait_deadline))
                    return scheduler_race_fail("deadline-edge wait exceeded bound",
                                               iteration);
                scheduler_yield();
            }

            if (atomic_u64_load(&scheduler_race_sleep.return_sequence)>=
                iteration) {
                if (scheduler_race_sleep_terminal(worker,iteration)!=0)
                    return scheduler_race_fail("deadline-edge timeout retained queue state",
                                               iteration);
                wake_result=task_wake(worker);
            } else {
                atomic_u64_store(&scheduler_race_sleep.wake_in_progress,1);
                wake_result=task_wake(worker);
            }

            if (wake_result==0) {
                outcome=ZEROOS_RACE_OUTCOME_WAKE;
                ++edge_wakes;
            } else if (wake_result==-1 &&
                       !__atomic_load_n(&worker->sleep_armed,
                                        __ATOMIC_ACQUIRE) &&
                       __atomic_load_n(&worker->state,
                                       __ATOMIC_ACQUIRE)!=TASK_BLOCKED) {
                outcome=ZEROOS_RACE_OUTCOME_TIMEOUT;
                ++edge_timeouts;
            } else {
                return scheduler_race_fail("deadline-edge race had no unique winner",
                                           iteration);
            }
        }

        scheduler_race_publish_sleep_outcome(iteration,outcome);
        if (scheduler_race_wait_sequence(&scheduler_race_sleep.done_sequence,
                                         iteration)!=0)
            return scheduler_race_fail("timed-sleep worker completion timed out",
                                       iteration);
        if (atomic_u64_load(&scheduler_race_sleep.last_sleep_result)!=0 ||
            __atomic_load_n(&worker->sleep_armed,__ATOMIC_ACQUIRE) ||
            worker->sleep_next || worker->wait_queue || worker->wait_next ||
            atomic_u64_load(&scheduler_race_sleep.failures)!=0)
            return scheduler_race_fail("timed-sleep terminal state invalid",
                                       iteration);

        if (task_wake(worker)!=-1)
            return scheduler_race_fail("duplicate timed-sleep wake was accepted",
                                       iteration);
        ++duplicate_rejected;

        if ((iteration%1000ULL)==0) {
            serial_write_public("ZEROOS: H4 timed-sleep progress completed=");
            scheduler_race_write_u64(iteration);
            serial_write_public("/10000.\n");
        }
    }

    if (scheduler_race_wait_sequence(&scheduler_race_sleep.worker_finished,1)!=0 ||
        atomic_u64_load(&scheduler_race_sleep.worker_finished)!=1 ||
        atomic_u64_load(&scheduler_race_sleep.done_sequence)!=
            ZEROOS_STAGE1_RACE_ITERATIONS ||
        atomic_u64_load(&scheduler_race_sleep.failures)!=0 ||
        scheduler_race_wait_task_reaped(worker_id)!=0)
        return scheduler_race_fail("timed-sleep worker did not finish and reap",
                                   ZEROOS_STAGE1_RACE_ITERATIONS);

    uint64_t total_wakes=early_wakes+edge_wakes;
    uint64_t total_timeouts=forced_timeouts+edge_timeouts;
    if (early_wakes!=3334ULL || forced_timeouts!=3333ULL ||
        edge_attempts!=3333ULL || edge_wakes+edge_timeouts!=edge_attempts ||
        total_wakes+total_timeouts!=ZEROOS_STAGE1_RACE_ITERATIONS ||
        duplicate_rejected!=ZEROOS_STAGE1_RACE_ITERATIONS)
        return scheduler_race_fail("timed-sleep outcome counters do not reconcile",
                                   ZEROOS_STAGE1_RACE_ITERATIONS);

    serial_write_public("ZEROOS: H4 timed sleep timeout/wake/cancel complete attempts=10000 early_wakes=");
    scheduler_race_write_u64(early_wakes);
    serial_write_public(" forced_timeouts=");
    scheduler_race_write_u64(forced_timeouts);
    serial_write_public(" edge_attempts=");
    scheduler_race_write_u64(edge_attempts);
    serial_write_public(" edge_wakes=");
    scheduler_race_write_u64(edge_wakes);
    serial_write_public(" edge_timeouts=");
    scheduler_race_write_u64(edge_timeouts);
    serial_write_public(" wake_wins=");
    scheduler_race_write_u64(total_wakes);
    serial_write_public(" timeout_wins=");
    scheduler_race_write_u64(total_timeouts);
    serial_write_public(" terminal=10000 duplicate_rejects=10000 failures=0.\n");
    return 0;
}

static void scheduler_race_timer_wrap_worker(void *argument) {
    struct scheduler_race_timer_wrap_state *state=
        (struct scheduler_race_timer_wrap_state *)argument;
    if (!state)
        return;

    while (atomic_u64_load(&state->start_sequence)<1ULL) {
        scheduler_race_record_cpu(&state->cpu_mask);
        scheduler_yield();
    }
    scheduler_race_record_cpu(&state->cpu_mask);

    timer_test_set_ticks(~0ULL-ZEROOS_RACE_TIMER_WRAP_START_MARGIN);
    uint64_t start=timer_ticks();
    uint64_t deadline=start+ZEROOS_RACE_TIMER_WRAP_DELAY;
    atomic_u64_store(&state->start_tick,start);
    atomic_u64_store(&state->deadline,deadline);
    if (deadline>=start)
        atomic_u64_fetch_add(&state->failures,1);
    atomic_u64_store(&state->call_sequence,1);

    int sleep_result=task_sleep_until(deadline);
    uint64_t observed=timer_ticks();
    atomic_u64_store(&state->observed_tick,observed);
    struct task *current=task_current();
    if (sleep_result!=0 || !current || current->state!=TASK_RUNNING ||
        current->sleep_armed || current->sleep_next ||
        (int64_t)(observed-deadline)<0)
        atomic_u64_fetch_add(&state->failures,1);
    atomic_u64_store(&state->worker_finished,1);
}

static int scheduler_race_timer_wrap_test(uint32_t remote_cpu) {
    uint64_t worker_id=0;
    struct task *worker=0;
    uint64_t start;
    uint64_t deadline;
    uint64_t observed;

    atomic_u64_init(&scheduler_race_timer_wrap.start_sequence,0);
    atomic_u64_init(&scheduler_race_timer_wrap.call_sequence,0);
    atomic_u64_init(&scheduler_race_timer_wrap.worker_finished,0);
    atomic_u64_init(&scheduler_race_timer_wrap.failures,0);
    atomic_u64_init(&scheduler_race_timer_wrap.cpu_mask,0);
    atomic_u64_init(&scheduler_race_timer_wrap.start_tick,0);
    atomic_u64_init(&scheduler_race_timer_wrap.deadline,0);
    atomic_u64_init(&scheduler_race_timer_wrap.observed_tick,0);

    if (task_create(scheduler_race_timer_wrap_worker,&scheduler_race_timer_wrap,
                    &worker_id)!=0)
        return scheduler_race_fail("timer-wrap worker creation failed",0);
    worker=task_lookup(worker_id);
    if (!worker || task_set_affinity(worker,1ULL<<remote_cpu)!=0 ||
        scheduler_race_wait_task_cpu(worker,&scheduler_race_timer_wrap.cpu_mask,
                                     remote_cpu)!=0)
        return scheduler_race_fail("timer-wrap worker did not reach the AP",0);

    atomic_u64_store(&scheduler_race_timer_wrap.start_sequence,1);
    if (scheduler_race_wait_sequence(&scheduler_race_timer_wrap.call_sequence,
                                     1)!=0)
        return scheduler_race_fail("timer-wrap sleeper did not start",0);
    start=atomic_u64_load(&scheduler_race_timer_wrap.start_tick);
    deadline=atomic_u64_load(&scheduler_race_timer_wrap.deadline);
    if (deadline>=start || deadline-start!=ZEROOS_RACE_TIMER_WRAP_DELAY)
        return scheduler_race_fail("timer-wrap deadline did not cross UINT64_MAX",0);
    if (scheduler_race_wait_task_blocked(worker,
            ZEROOS_RACE_WAIT_TICKS)!=0)
        return scheduler_race_fail("timer-wrap sleeper did not block",0);
    if (scheduler_race_wait_sequence_ticks(
            &scheduler_race_timer_wrap.worker_finished,1,
            ZEROOS_RACE_TIMER_WRAP_DELAY+ZEROOS_RACE_WAIT_TICKS*4ULL)!=0 ||
        atomic_u64_load(&scheduler_race_timer_wrap.worker_finished)!=1 ||
        atomic_u64_load(&scheduler_race_timer_wrap.failures)!=0 ||
        scheduler_race_wait_task_reaped(worker_id)!=0)
        return scheduler_race_fail("timer-wrap sleep did not expire and reap",0);
    observed=atomic_u64_load(&scheduler_race_timer_wrap.observed_tick);
    if ((int64_t)(observed-deadline)<0 ||
        !(atomic_u64_load(&scheduler_race_timer_wrap.cpu_mask)&
          (1ULL<<remote_cpu)))
        return scheduler_race_fail("timer-wrap expiry was not observed on the AP",0);

    serial_write_public("ZEROOS: H4 timed-sleep timer wrap complete start_tick=");
    scheduler_race_write_u64(start);
    serial_write_public(" deadline_tick=");
    scheduler_race_write_u64(deadline);
    serial_write_public(" observed_tick=");
    scheduler_race_write_u64(observed);
    serial_write_public(" delay_ticks=2000 wrapped=1 expired=1 task_reaped=1 failures=0.\n");
    return 0;
}

static int scheduler_race_probe_transition_irq(struct task *expected_task,
                                               enum task_state expected_state) {
    struct interrupt_frame frame={0};
    struct cpu_local *local;
    uint64_t runtime_before;
    uint64_t switches_before;
    uint64_t saved_stack_before;
    struct task *run_next_before;
    uint64_t runqueue_cpu_before;
    uint64_t flags;
    uint64_t resumed;
    uint8_t need_resched_before;

    if (!expected_task ||
        (expected_state!=TASK_BLOCKED && expected_state!=TASK_RUNNABLE) ||
        task_current()!=expected_task || expected_task->state!=expected_state ||
        !expected_task->scheduler_transition || expected_task->preempt_count ||
        expected_task->interrupt_frame)
        return -1;

    __asm__ volatile ("pushfq; popq %0" : "=r"(flags));
    if (flags&(1ULL<<9))
        return -1;

    local=cpu_local_for_id(cpu_current_id());
    if (!local)
        return -1;

    runtime_before=expected_task->runtime_ticks;
    switches_before=expected_task->context_switches;
    saved_stack_before=expected_task->saved_stack;
    run_next_before=expected_task->run_next;
    runqueue_cpu_before=expected_task->runqueue_cpu;
    need_resched_before=expected_task->need_resched;

    task_scheduler_tick();
    __asm__ volatile ("pushfq; popq %0" : "=r"(flags));
    if ((flags&(1ULL<<9)) || task_current()!=expected_task ||
        expected_task->state!=expected_state ||
        !expected_task->scheduler_transition || expected_task->preempt_count ||
        expected_task->interrupt_frame || expected_task->runtime_ticks!=runtime_before ||
        expected_task->context_switches!=switches_before ||
        expected_task->saved_stack!=saved_stack_before ||
        expected_task->run_next!=run_next_before ||
        expected_task->runqueue_cpu!=runqueue_cpu_before ||
        expected_task->need_resched!=need_resched_before ||
        local->scheduler_current!=expected_task)
        return -1;

    resumed=task_reschedule_from_interrupt(&frame);
    __asm__ volatile ("pushfq; popq %0" : "=r"(flags));
    if ((flags&(1ULL<<9)) || resumed!=(uint64_t)&frame ||
        task_current()!=expected_task || expected_task->state!=expected_state ||
        !expected_task->scheduler_transition || expected_task->preempt_count ||
        expected_task->interrupt_frame || expected_task->runtime_ticks!=runtime_before ||
        expected_task->context_switches!=switches_before ||
        expected_task->saved_stack!=saved_stack_before ||
        expected_task->run_next!=run_next_before ||
        expected_task->runqueue_cpu!=runqueue_cpu_before ||
        expected_task->need_resched!=need_resched_before ||
        local->scheduler_current!=expected_task)
        return -1;

    return 0;
}

static void scheduler_race_wait_worker(void *argument) {
    struct scheduler_race_wait_state *state=
        (struct scheduler_race_wait_state *)argument;

    if (!state)
        return;

    for (uint64_t iteration=1;
         iteration<=ZEROOS_STAGE1_RACE_ITERATIONS; ++iteration) {
        uint64_t flags=0;
        uint64_t spin_limit=ZEROOS_RACE_CHILD_SPIN_LIMIT;
        struct task *current=task_current();
        int blocked_transition_irq_probe_passed=0;

        while (atomic_u64_load(&state->start_sequence)<iteration) {
            scheduler_race_record_cpu(&state->cpu_mask);
            scheduler_yield();
        }
        if (!current || current->state!=TASK_RUNNING ||
            wait_queue_prepare(&scheduler_race_wait_queue,&flags)!=0) {
            atomic_u64_fetch_add(&state->failures,1);
            atomic_u64_store(&state->worker_finished,1);
            return;
        }

        uint64_t rflags;
        __asm__ volatile ("pushfq; popq %0" : "=r"(rflags));
        if (rflags&(1ULL<<9))
            atomic_u64_fetch_add(&state->failures,1);

        /* Probe the pre-wake BLOCKED state. The second probe below checks the
         * remote-woken RUNNABLE state before this owner commits/cancels. */
        if (iteration==1) {
            blocked_transition_irq_probe_passed=
                scheduler_race_probe_transition_irq(current,TASK_BLOCKED)==0;
            if (!blocked_transition_irq_probe_passed)
                atomic_u64_fetch_add(&state->failures,1);
        }

        scheduler_race_record_cpu(&state->cpu_mask);
        atomic_u64_store(&state->prepared_sequence,iteration);
        while (atomic_u64_load(&state->wake_ack_sequence)<iteration) {
            if (spin_limit--==0) {
                atomic_u64_fetch_add(&state->failures,1);
                atomic_u64_store(&state->worker_finished,1);
                return;
            }
            cpu_relax();
        }

        if (iteration==1) {
            int runnable_transition_irq_probe_passed=
                scheduler_race_probe_transition_irq(current,TASK_RUNNABLE)==0;
            uint64_t probe_failures=
                (blocked_transition_irq_probe_passed ? 0ULL : 1ULL)+
                (runnable_transition_irq_probe_passed ? 0ULL : 1ULL);

            if (!runnable_transition_irq_probe_passed)
                atomic_u64_fetch_add(&state->failures,1);

            serial_write_public("ZEROOS: H4 scheduler transition IRQ deferral verified blocked_probes=1 blocked_tick_skips=");
            scheduler_race_write_u64(blocked_transition_irq_probe_passed);
            serial_write_public(" blocked_reschedule_skips=");
            scheduler_race_write_u64(blocked_transition_irq_probe_passed);
            serial_write_public(" runnable_probes=1 runnable_tick_skips=");
            scheduler_race_write_u64(runnable_transition_irq_probe_passed);
            serial_write_public(" runnable_reschedule_skips=");
            scheduler_race_write_u64(runnable_transition_irq_probe_passed);
            serial_write_public(" failures=");
            scheduler_race_write_u64(probe_failures);
            serial_write_public(".\n");
        }

        if (wait_queue_commit(flags)!=0 ||
            current->state!=TASK_RUNNING || current->scheduler_transition ||
            current->wait_queue || current->wait_next ||
            current->sleep_armed || current->sleep_next) {
            atomic_u64_fetch_add(&state->failures,1);
            atomic_u64_store(&state->worker_finished,1);
            return;
        }
        atomic_u64_store(&state->done_sequence,iteration);
    }

    atomic_u64_store(&state->worker_finished,1);
}

static int scheduler_race_wait_prepare_commit_test(uint32_t remote_cpu) {
    uint64_t worker_id=0;
    struct task *worker=0;
    uint64_t woken=0;
    uint64_t committed=0;
    uint64_t duplicate_rejected=0;

    wait_queue_init(&scheduler_race_wait_queue);
    atomic_u64_init(&scheduler_race_wait.start_sequence,0);
    atomic_u64_init(&scheduler_race_wait.prepared_sequence,0);
    atomic_u64_init(&scheduler_race_wait.wake_ack_sequence,0);
    atomic_u64_init(&scheduler_race_wait.done_sequence,0);
    atomic_u64_init(&scheduler_race_wait.failures,0);
    atomic_u64_init(&scheduler_race_wait.cpu_mask,0);
    atomic_u64_init(&scheduler_race_wait.worker_finished,0);

    if (task_create(scheduler_race_wait_worker,&scheduler_race_wait,
                    &worker_id)!=0)
        return scheduler_race_fail("wait/commit worker creation failed",0);
    worker=task_lookup(worker_id);
    if (!worker || task_set_affinity(worker,1ULL<<remote_cpu)!=0)
        return scheduler_race_fail("wait/commit worker affinity failed",0);
    if (scheduler_race_wait_task_cpu(worker,&scheduler_race_wait.cpu_mask,
                                     remote_cpu)!=0)
        return scheduler_race_fail("wait/commit worker did not reach the AP",0);

    for (uint64_t iteration=1;
         iteration<=ZEROOS_STAGE1_RACE_ITERATIONS; ++iteration) {
        atomic_u64_store(&scheduler_race_wait.start_sequence,iteration);
        if (scheduler_race_wait_sequence(
                &scheduler_race_wait.prepared_sequence,iteration)!=0)
            return scheduler_race_fail("waiter prepare timed out",iteration);
        if (wait_queue_count(&scheduler_race_wait_queue)!=1 ||
            __atomic_load_n(&worker->state,__ATOMIC_ACQUIRE)!=TASK_BLOCKED ||
            !__atomic_load_n(&worker->scheduler_transition,__ATOMIC_ACQUIRE) ||
            worker->wait_queue!=&scheduler_race_wait_queue)
            return scheduler_race_fail("waiter prepare state was not published",
                                       iteration);

        /* Wake from the BSP after the AP has published the waiter but before
         * it commits the block. The AP keeps IF disabled until the matching
         * acknowledgement, making this SMP lost-wakeup boundary deterministic. */
        if (wait_queue_wake_one(&scheduler_race_wait_queue)!=1)
            return scheduler_race_fail("remote wake-before-commit was lost",
                                       iteration);
        ++woken;
        if (wait_queue_count(&scheduler_race_wait_queue)!=0 ||
            __atomic_load_n(&worker->state,__ATOMIC_ACQUIRE)!=TASK_RUNNABLE ||
            !__atomic_load_n(&worker->scheduler_transition,__ATOMIC_ACQUIRE) ||
            worker->wait_queue || worker->wait_next)
            return scheduler_race_fail("remote wake left stale wait state",
                                       iteration);
        if (wait_queue_wake_one(&scheduler_race_wait_queue)!=0)
            return scheduler_race_fail("duplicate wait-queue wake was accepted",
                                       iteration);
        ++duplicate_rejected;

        atomic_u64_store(&scheduler_race_wait.wake_ack_sequence,iteration);
        if (scheduler_race_wait_sequence(&scheduler_race_wait.done_sequence,
                                         iteration)!=0)
            return scheduler_race_fail("wait/commit worker completion timed out",
                                       iteration);
        ++committed;
        int invalid_terminal=wait_queue_count(&scheduler_race_wait_queue)!=0 ||
            atomic_u64_load(&scheduler_race_wait.failures)!=0;
        /* The worker's post-commit self-check is authoritative. For earlier
         * attempts it remains alive for the next barrier, so also inspect its
         * stable queue/block state. On the final attempt it exits immediately
         * after publishing completion; reading its task slot could race reap. */
        if (iteration<ZEROOS_STAGE1_RACE_ITERATIONS) {
            enum task_state worker_state=__atomic_load_n(&worker->state,
                                                          __ATOMIC_ACQUIRE);
            if ((worker_state!=TASK_RUNNING && worker_state!=TASK_RUNNABLE) ||
                __atomic_load_n(&worker->scheduler_transition,__ATOMIC_ACQUIRE) ||
                worker->wait_queue || worker->wait_next || worker->sleep_armed ||
                worker->sleep_next)
                invalid_terminal=1;
        }
        if (invalid_terminal)
            return scheduler_race_fail("wait/commit terminal state invalid",
                                       iteration);
        if ((iteration%1000ULL)==0 && task_debug_validate()!=0)
            return scheduler_race_fail("task invariant failed during wait race",
                                       iteration);
    }

    if (scheduler_race_wait_sequence(&scheduler_race_wait.worker_finished,1)!=0 ||
        atomic_u64_load(&scheduler_race_wait.worker_finished)!=1 ||
        atomic_u64_load(&scheduler_race_wait.done_sequence)!=
            ZEROOS_STAGE1_RACE_ITERATIONS ||
        atomic_u64_load(&scheduler_race_wait.failures)!=0 ||
        scheduler_race_wait_task_reaped(worker_id)!=0)
        return scheduler_race_fail("wait/commit worker did not finish and reap",
                                   ZEROOS_STAGE1_RACE_ITERATIONS);
    if (!(atomic_u64_load(&scheduler_race_wait.cpu_mask)&(1ULL<<remote_cpu)) ||
        woken!=ZEROOS_STAGE1_RACE_ITERATIONS ||
        committed!=ZEROOS_STAGE1_RACE_ITERATIONS ||
        duplicate_rejected!=ZEROOS_STAGE1_RACE_ITERATIONS)
        return scheduler_race_fail("wait/commit outcome counters do not reconcile",
                                   ZEROOS_STAGE1_RACE_ITERATIONS);

    serial_write_public("ZEROOS: H4 remote wait prepare/commit race complete attempts=10000 woken=10000 committed=10000 duplicate_rejects=10000 terminal=10000 failures=0.\n");
    return 0;
}

static void scheduler_race_concurrent_wake_target(void *argument) {
    struct scheduler_race_concurrent_wake_state *state=
        (struct scheduler_race_concurrent_wake_state *)argument;
    if (!state)
        return;

    for (uint64_t iteration=1;
         iteration<=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS; ++iteration) {
        while (atomic_u64_load(&state->target_start_sequence)<iteration) {
            scheduler_race_record_cpu(&state->target_cpu_mask);
            scheduler_yield();
        }
        scheduler_race_record_cpu(&state->target_cpu_mask);
        uint64_t deadline=timer_ticks()+ZEROOS_RACE_CONCURRENT_WAKE_SLEEP;
        atomic_u64_store(&state->target_call_sequence,iteration);
        int result=task_sleep_until(deadline);
        struct task *current=task_current();
        if (result!=0 || !current || current->state!=TASK_RUNNING ||
            current->sleep_armed || current->sleep_next)
            atomic_u64_fetch_add(&state->failures,1);
        atomic_u64_store(&state->target_done_sequence,iteration);
    }
    atomic_u64_store(&state->target_finished,1);
}

static void scheduler_race_concurrent_wake_caller(void *argument) {
    struct scheduler_race_concurrent_wake_state *state=
        (struct scheduler_race_concurrent_wake_state *)argument;
    if (!state)
        return;

    for (uint64_t iteration=1;
         iteration<=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS; ++iteration) {
        uint64_t irq_flags;
        uint64_t spin=0;
        int result;

        while (atomic_u64_load(&state->caller_start_sequence)<iteration) {
            scheduler_race_record_cpu(&state->caller_cpu_mask);
            scheduler_yield();
        }

        /* Publish readiness only after disabling local interrupts. The BSP
         * acquires task_lock next; keeping this AP task on-CPU prevents its
         * timer handler from blocking on that lock before it can contend. */
        irq_flags=scheduler_race_irq_save();
        scheduler_race_record_cpu(&state->caller_cpu_mask);
        atomic_u64_store(&state->caller_ready_sequence,iteration);
        while (atomic_u64_load(&state->owner_locked_sequence)<iteration &&
               spin<ZEROOS_RACE_CONCURRENT_WAKE_SPIN_LIMIT) {
            ++spin;
            __asm__ volatile ("pause" : : : "memory");
        }
        if (atomic_u64_load(&state->owner_locked_sequence)<iteration) {
            scheduler_race_irq_restore(irq_flags);
            atomic_u64_fetch_add(&state->failures,1);
            return;
        }
        result=task_wake(state->target_task);
        scheduler_race_irq_restore(irq_flags);
        atomic_u64_store(&state->caller_result,(uint64_t)(int64_t)result);
        atomic_u64_store(&state->caller_done_sequence,iteration);
    }
    atomic_u64_store(&state->caller_finished,1);
}

static int scheduler_race_concurrent_wake_test(uint32_t remote_cpu) {
    uint64_t target_id=0;
    uint64_t caller_id=0;
    struct task *target=0;
    uint64_t bsp_wins=0;
    uint64_t ap_wins=0;
    uint64_t confirmed_contenders=0;
    uint64_t rejected=0;

    atomic_u64_init(&scheduler_race_concurrent_wake.target_start_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.target_call_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.target_done_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.target_finished,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_start_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_ready_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.owner_locked_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_entered_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_done_sequence,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_finished,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_result,~0ULL);
    atomic_u64_init(&scheduler_race_concurrent_wake.failures,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.target_cpu_mask,0);
    atomic_u64_init(&scheduler_race_concurrent_wake.caller_cpu_mask,0);

    if (task_create(scheduler_race_concurrent_wake_target,
                    &scheduler_race_concurrent_wake,&target_id)!=0 ||
        task_create(scheduler_race_concurrent_wake_caller,
                    &scheduler_race_concurrent_wake,&caller_id)!=0)
        return scheduler_race_fail("concurrent-wake workers creation failed",0);
    target=task_lookup(target_id);
    if (!target || task_set_affinity(target,1ULL<<remote_cpu)!=0 ||
        task_set_affinity(task_lookup(caller_id),1ULL<<remote_cpu)!=0)
        return scheduler_race_fail("concurrent-wake worker affinity failed",0);
    scheduler_race_concurrent_wake.target_task=target;
    if (scheduler_race_wait_task_cpu(target,
            &scheduler_race_concurrent_wake.target_cpu_mask,remote_cpu)!=0 ||
        scheduler_race_wait_task_cpu(task_lookup(caller_id),
            &scheduler_race_concurrent_wake.caller_cpu_mask,remote_cpu)!=0)
        return scheduler_race_fail("concurrent-wake workers missed the AP",0);

    for (uint64_t iteration=1;
         iteration<=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS; ++iteration) {
        int bsp_result;
        int ap_result;

        atomic_u64_store(&scheduler_race_concurrent_wake.target_start_sequence,
                         iteration);
        if (scheduler_race_wait_sequence(
                &scheduler_race_concurrent_wake.target_call_sequence,
                iteration)!=0 ||
            scheduler_race_wait_task_blocked(target,
                ZEROOS_RACE_WAIT_TICKS)!=0)
            return scheduler_race_fail("concurrent-wake target did not block",
                                       iteration);

        task_test_concurrent_wake_arm(
            &scheduler_race_concurrent_wake.owner_locked_sequence,
            &scheduler_race_concurrent_wake.caller_entered_sequence,iteration);
        atomic_u64_store(&scheduler_race_concurrent_wake.caller_start_sequence,
                         iteration);
        if (scheduler_race_wait_sequence(
                &scheduler_race_concurrent_wake.caller_ready_sequence,
                iteration)!=0)
            return scheduler_race_fail("second task_wake caller did not become ready",
                                       iteration);
        bsp_result=task_wake(target);
        if (task_test_concurrent_wake_timed_out()!=0 ||
            atomic_u64_load(
                &scheduler_race_concurrent_wake.owner_locked_sequence)<iteration ||
            atomic_u64_load(
                &scheduler_race_concurrent_wake.caller_entered_sequence)<iteration) {
            serial_write_public("ZEROOS: H4 concurrent-wake barrier diagnostics timed_out=");
            scheduler_race_write_u64(task_test_concurrent_wake_timed_out());
            serial_write_public(" owner_locked=");
            scheduler_race_write_u64(atomic_u64_load(
                &scheduler_race_concurrent_wake.owner_locked_sequence));
            serial_write_public(" caller_ready=");
            scheduler_race_write_u64(atomic_u64_load(
                &scheduler_race_concurrent_wake.caller_ready_sequence));
            serial_write_public(" caller_entered=");
            scheduler_race_write_u64(atomic_u64_load(
                &scheduler_race_concurrent_wake.caller_entered_sequence));
            serial_write_public(".\n");
            return scheduler_race_fail("second task_wake caller missed the lock barrier",
                                       iteration);
        }
        task_test_concurrent_wake_disarm();

        if (scheduler_race_wait_sequence(
                &scheduler_race_concurrent_wake.caller_done_sequence,
                iteration)!=0 ||
            scheduler_race_wait_sequence(
                &scheduler_race_concurrent_wake.target_done_sequence,
                iteration)!=0)
            return scheduler_race_fail("concurrent-wake callers did not complete",
                                       iteration);
        ap_result=(int)(int64_t)atomic_u64_load(
            &scheduler_race_concurrent_wake.caller_result);
        if (!((bsp_result==0 && ap_result==-1) ||
              (bsp_result==-1 && ap_result==0)))
            return scheduler_race_fail("concurrent task_wake did not have one unique winner",
                                       iteration);
        if (bsp_result==0)
            ++bsp_wins;
        else
            ++ap_wins;
        ++rejected;
        ++confirmed_contenders;

        if (atomic_u64_load(&scheduler_race_concurrent_wake.failures)!=0)
            return scheduler_race_fail("concurrent-wake worker invariant failed",
                                       iteration);
        if ((iteration%100ULL)==0) {
            if (task_debug_validate()!=0)
                return scheduler_race_fail("task invariant failed during concurrent wake",
                                           iteration);
            serial_write_public("ZEROOS: H4 concurrent-wake progress completed=");
            scheduler_race_write_u64(iteration);
            serial_write_public("/1000.\n");
        }
    }

    if (scheduler_race_wait_sequence(
            &scheduler_race_concurrent_wake.target_finished,1)!=0 ||
        scheduler_race_wait_sequence(
            &scheduler_race_concurrent_wake.caller_finished,1)!=0 ||
        atomic_u64_load(&scheduler_race_concurrent_wake.failures)!=0 ||
        bsp_wins!=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS || ap_wins!=0 ||
        bsp_wins+ap_wins!=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS ||
        rejected!=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS ||
        confirmed_contenders!=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS ||
        scheduler_race_wait_task_reaped(target_id)!=0 ||
        scheduler_race_wait_task_reaped(caller_id)!=0)
        return scheduler_race_fail("concurrent-wake counters/workers did not reconcile",
                                   ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS);

    serial_write_public("ZEROOS: H4 concurrent task_wake callers complete attempts=1000 bsp_wins=");
    scheduler_race_write_u64(bsp_wins);
    serial_write_public(" ap_wins=");
    scheduler_race_write_u64(ap_wins);
    serial_write_public(" rejected=1000 contended=1000 failures=0.\n");
    return 0;
}

static int scheduler_race_process_child_iteration(
    struct process *parent, uint32_t remote_cpu, uint64_t iteration,
    const struct scheduler_race_lifecycle_ids *previous,
    struct scheduler_race_lifecycle_ids *current_ids) {
    process_id_t child_pid=0;
    thread_id_t tid=0;
    uint64_t task_id=0;
    uint64_t wait_flags=0;
    uint64_t exit_status=~0ULL;
    uint64_t child_task_mask=0;
    struct process *child=0;
    struct process *claimed=0;
    struct thread *thread=0;
    struct task *child_task=0;
    struct task *parent_task=task_current();
    struct scheduler_race_child_context context;
    uint8_t child_wake_completed=0;
    int wait_result;

    if (!parent || !parent_task || !current_ids)
        return scheduler_race_fail("process race arguments invalid",iteration);

    if (previous && previous->pid &&
        (process_lookup(previous->pid)!=0 ||
         thread_lookup(previous->tid)!=0 ||
         task_lookup(previous->task_id)!=0))
        return scheduler_race_fail("stale process/thread/task identifier survived reap",
                                   iteration);

    atomic_u64_init(&context.release_sequence,0);
    atomic_u64_init(&context.cpu_mask,0);
    context.expected_release=iteration+1ULL;

    if (process_create(parent,&child_pid)!=0)
        return scheduler_race_fail("child process creation failed",iteration);
    child=process_lookup(child_pid);
    if (!child || process_set_limits(child,1,1,4)!=0 ||
        thread_create_kernel(child,scheduler_race_child_entry,&context,&tid)!=0)
        return scheduler_race_fail("child process/thread setup failed",iteration);
    thread=thread_lookup(tid);
    if (!thread || !thread->scheduler_task_id)
        return scheduler_race_fail("child thread lookup failed",iteration);
    task_id=thread->scheduler_task_id;
    child_task=task_lookup(task_id);
    if (!child_task || task_set_affinity(child_task,1ULL<<remote_cpu)!=0)
        return scheduler_race_fail("child task AP affinity failed",iteration);
    if (scheduler_race_wait_task_cpu(child_task,&context.cpu_mask,
                                     remote_cpu)!=0)
        return scheduler_race_fail("child task did not execute on an AP",
                                   iteration);

    if (previous && previous->pid) {
        uint64_t old_pid_slot=previous->pid&0xffffULL;
        uint64_t old_tid_slot=previous->tid&0xffffULL;
        uint64_t new_pid_slot=child_pid&0xffffULL;
        uint64_t new_tid_slot=tid&0xffffULL;
        if (child_pid==previous->pid || new_pid_slot!=old_pid_slot ||
            (child_pid>>16)<= (previous->pid>>16) ||
            tid==previous->tid || new_tid_slot!=old_tid_slot ||
            (tid>>16)<= (previous->tid>>16) || task_id==previous->task_id ||
            (uint64_t)(uintptr_t)child_task!=previous->task_slot_address)
            return scheduler_race_fail("process/thread/task slot reuse failed",
                                       iteration);
    }

    wait_result=process_child_wait_prepare(parent,child_pid,&wait_flags);
    if (wait_result!=0 || wait_queue_count(&parent->child_waiters)!=1 ||
        __atomic_load_n(&parent_task->state,__ATOMIC_ACQUIRE)!=TASK_BLOCKED ||
        !__atomic_load_n(&parent_task->scheduler_transition,__ATOMIC_ACQUIRE) ||
        parent_task->wait_queue!=&parent->child_waiters)
        return scheduler_race_fail("child wait did not publish before commit",
                                   iteration);

    /* The child is held on a remote CPU until the parent has published its
     * wait. Releasing it before commit deterministically exercises wake while
     * the parent is in the split BLOCKED/current-owner transition. */
    atomic_u64_store(&context.release_sequence,context.expected_release);
    /* Process/thread zombie publication precedes queue wakeup so a waiter
     * cannot claim a partially exited child. The remote CPU may be observed
     * in that small publication-to-wake interval; wait for the complete wake
     * transition rather than treating the interval as a lost wakeup. */
    for (uint64_t spins=0; spins<ZEROOS_RACE_CHILD_SPIN_LIMIT; ++spins) {
        if (__atomic_load_n(&thread->state,__ATOMIC_ACQUIRE)==THREAD_ZOMBIE &&
            __atomic_load_n(&child->state,__ATOMIC_ACQUIRE)==PROCESS_ZOMBIE &&
            __atomic_load_n(&parent_task->state,__ATOMIC_ACQUIRE)==TASK_RUNNABLE &&
            __atomic_load_n(&parent_task->scheduler_transition,__ATOMIC_ACQUIRE)) {
            child_wake_completed=1;
            break;
        }
        cpu_relax();
    }
    if (!child_wake_completed ||
        wait_queue_count(&parent->child_waiters)!=0 ||
        parent_task->wait_queue || parent_task->wait_next)
        return scheduler_race_fail("child exit failed to wake prepared parent",
                                   iteration);

    if (wait_queue_commit(wait_flags)!=0 ||
        parent_task->state!=TASK_RUNNING || parent_task->scheduler_transition ||
        parent_task->wait_queue || parent_task->wait_next)
        return scheduler_race_fail("parent wait commit did not consume the wake",
                                   iteration);

    if (process_child_reap_claim(parent,child_pid,&claimed)!=1 ||
        claimed!=child || !child->reap_claimed ||
        child->state!=PROCESS_ZOMBIE)
        return scheduler_race_fail("child exit/reap claim was not exclusive",
                                   iteration);
    if (thread_reap(thread,&exit_status)!=0 || exit_status!=0 ||
        vmm_activate_kernel()!=0 || process_reap(child,&exit_status)!=0 ||
        exit_status!=0)
        return scheduler_race_fail("child process/thread reap failed",iteration);

    if (process_lookup(child_pid)!=0 || thread_lookup(tid)!=0 ||
        process_child_count(parent)!=0 ||
        wait_queue_count(&parent->child_waiters)!=0)
        return scheduler_race_fail("child identifiers or wait links survived reap",
                                   iteration);
    if (scheduler_race_wait_task_reaped(task_id)!=0 ||
        task_lookup(task_id)!=0)
        return scheduler_race_fail("zombie task was not reclaimed before reuse",
                                   iteration);

    child_task_mask=scheduler_race_child_cpu_mask(&context);
    if (!(child_task_mask&(1ULL<<remote_cpu)))
        return scheduler_race_fail("child lifecycle did not execute on remote CPU",
                                   iteration);

    current_ids->pid=child_pid;
    current_ids->tid=tid;
    current_ids->task_id=task_id;
    current_ids->task_slot_address=(uint64_t)(uintptr_t)child_task;
    return 0;
}

static int scheduler_race_process_lifecycle_test(uint32_t remote_cpu) {
    process_id_t parent_pid=0;
    struct process *parent=0;
    struct scheduler_race_lifecycle_ids previous={0};
    struct scheduler_race_lifecycle_ids current_ids={0};
    uint64_t attempts=0;
    uint64_t prepared=0;
    uint64_t exits=0;
    uint64_t wakeups=0;
    uint64_t reaped=0;
    uint64_t reused_pid_slots=0;
    uint64_t reused_tid_slots=0;
    uint64_t reused_task_slots=0;
    uint64_t stale_ids=0;
    uint64_t task_reaped=0;

    if (process_create(0,&parent_pid)!=0)
        return scheduler_race_fail("race parent process creation failed",0);
    parent=process_lookup(parent_pid);
    if (!parent || process_set_limits(parent,1,1,4)!=0)
        return scheduler_race_fail("race parent process setup failed",0);

    /* The uncounted warm-up establishes the process/thread generation and
     * slot that each of the 10,000 explicit reuse attempts must revisit. */
    if (scheduler_race_process_child_iteration(parent,remote_cpu,0,0,
                                               &previous)!=0)
        return -1;

    for (uint64_t attempt=1;
         attempt<=ZEROOS_STAGE1_RACE_ITERATIONS; ++attempt) {
        if (process_lookup(previous.pid)!=0 ||
            thread_lookup(previous.tid)!=0 ||
            task_lookup(previous.task_id)!=0)
            return scheduler_race_fail("previous generation remained visible",
                                       attempt);
        ++stale_ids;

        if (scheduler_race_process_child_iteration(parent,remote_cpu,attempt,
                                                   &previous,&current_ids)!=0)
            return -1;

        ++attempts;
        ++prepared;
        ++exits;
        ++wakeups;
        ++reaped;
        ++reused_pid_slots;
        ++reused_tid_slots;
        ++reused_task_slots;
        ++task_reaped;
        previous=current_ids;

        if ((attempt%1000ULL)==0) {
            if (process_debug_validate()!=0 || thread_debug_validate()!=0 ||
                task_debug_validate()!=0)
                return scheduler_race_fail("lifecycle table invariant failed",
                                           attempt);
            serial_write_public("ZEROOS: H4 process race progress completed=");
            scheduler_race_write_u64(attempt);
            serial_write_public("/10000.\n");
        }
    }

    if (attempts!=ZEROOS_STAGE1_RACE_ITERATIONS ||
        prepared!=attempts || exits!=attempts || wakeups!=attempts ||
        reaped!=attempts || reused_pid_slots!=attempts ||
        reused_tid_slots!=attempts || reused_task_slots!=attempts ||
        stale_ids!=attempts ||
        task_reaped!=attempts || process_child_count(parent)!=0 ||
        process_abort_new(parent)!=0 || process_lookup(parent_pid)!=0)
        return scheduler_race_fail("process lifecycle/reuse counters do not reconcile",
                                   ZEROOS_STAGE1_RACE_ITERATIONS);

    serial_write_public("ZEROOS: H4 child exit/wait/reap complete attempts=10000 prepared=10000 exits=10000 wakeups=10000 reaped=10000 failures=0.\n");
    serial_write_public("ZEROOS: H4 process/thread/task reuse complete attempts=10000 pid_slot_reused=10000 tid_slot_reused=10000 task_slot_reused=10000 stale_ids=10000 task_reaped=10000 failures=0.\n");
    return 0;
}

static __attribute__((noreturn)) void scheduler_race_qemu_exit_with_code(
    uint32_t code) {
    __asm__ volatile ("outl %0, %1"
                      :
                      : "a"(code), "Nd"((uint16_t)0x00f4U));
    for (;;)
        __asm__ volatile ("cli; hlt" : : : "memory");
}

static __attribute__((noreturn)) void scheduler_race_qemu_exit_failure(void) {
    /* isa-debug-exit returns (value << 1) | 1, so 0x11 is distinct from the
     * success status and fails the host runner immediately with status 35. */
    scheduler_race_qemu_exit_with_code(0x11U);
}

int scheduler_race_stress_run(void) {
    uint32_t parent_cpu=cpu_current_id();
    uint32_t online_count=smp_online_count();
    struct task *monitor=task_current();
    uint64_t online_mask=scheduler_race_online_mask();
    uint64_t remote_mask;
    uint32_t remote_cpu=ZEROOS_MAX_CPUS;

    if (parent_cpu!=0 || (online_count!=2U && online_count!=4U) ||
        !monitor || monitor->state!=TASK_RUNNING) {
        serial_write_public("ZEROOS: H4 precondition diagnostics cpu=");
        scheduler_race_write_u64(parent_cpu);
        serial_write_public(" online=");
        scheduler_race_write_u64(online_count);
        serial_write_public(" discovered=");
        scheduler_race_write_u64(smp_discovered_count());
        const struct acpi_info *firmware=acpi_info();
        serial_write_public(" acpi_valid=");
        scheduler_race_write_u64(firmware->valid);
        serial_write_public(" acpi_error=");
        scheduler_race_write_u64(firmware->error);
        serial_write_public(" acpi_processors=");
        scheduler_race_write_u64(firmware->processor_count);
        for (uint32_t i=0; i<firmware->processor_count && i<4U; ++i) {
            serial_write_public(" apic");
            scheduler_race_write_u64(i);
            serial_write_public("=");
            scheduler_race_write_u64(firmware->processors[i].apic_id);
            serial_write_public("/");
            scheduler_race_write_u64(firmware->processors[i].flags);
        }
        serial_write_public(" monitor_id=");
        scheduler_race_write_u64(monitor ? monitor->id : 0);
        serial_write_public(" monitor_state=");
        scheduler_race_write_u64(monitor ? (uint64_t)monitor->state :
                                  (uint64_t)TASK_UNUSED);
        serial_write_public(".\n");
        (void)scheduler_race_fail(
            "H4 requires the BSP monitor and exactly two or four online CPUs",0);
        scheduler_race_qemu_exit_failure();
    }

    remote_mask=online_mask & ~(1ULL<<parent_cpu);
    for (uint32_t cpu=0; cpu<ZEROOS_MAX_CPUS; ++cpu)
        if (remote_mask&(1ULL<<cpu)) {
            remote_cpu=cpu;
            break;
        }
    if (remote_cpu>=ZEROOS_MAX_CPUS)
        return scheduler_race_fail("no online AP is available for H4 races",0);

    serial_write_public("ZEROOS: H4 scheduler race stress started vcpus=");
    scheduler_race_write_u64(smp_online_count());
    serial_write_public(" attempts_per_class=10000 schedule=early-wake,timeout,deadline-edge,timer-wrap,concurrent-wake.\n");

    if (scheduler_race_wait_prepare_commit_test(remote_cpu)!=0 ||
        scheduler_race_sleep_test(remote_cpu)!=0 ||
        scheduler_race_timer_wrap_test(remote_cpu)!=0 ||
        scheduler_race_concurrent_wake_test(remote_cpu)!=0 ||
        scheduler_race_process_lifecycle_test(remote_cpu)!=0)
        scheduler_race_qemu_exit_failure();

    if (task_debug_validate()!=0 || process_debug_validate()!=0 ||
        thread_debug_validate()!=0) {
        (void)scheduler_race_fail("final H4 invariant validation failed",
                                  ZEROOS_STAGE1_RACE_ITERATIONS);
        scheduler_race_qemu_exit_failure();
    }

    serial_write_public("ZEROOS: H4 scheduler race certification PASSED vcpus=");
    scheduler_race_write_u64(smp_online_count());
    serial_write_public(" iterations_per_class=10000 failures=0.\n");
    serial_write_public("ZEROOS: H4 QEMU debug-exit success code=0x10.\n");
    scheduler_race_qemu_exit_with_code(0x10U);
    return -1;
}

#endif
