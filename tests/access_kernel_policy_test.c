/*
 * Host test for kernel/access.c: runs the kernel-side policy self-test
 * (access_system_init -> zeroos_access_core_self_test + the synthetic-process
 * session/grant/gating policy self-test + the shutdown ordering self-test)
 * with minimal stubs for the kernel services it calls.
 *
 * This exists because a bug in the policy self-test only surfaced on the
 * QEMU boot path: the boot fails closed (access_system_init returns -1 and
 * the kernel panics), which no pure-core test could see. Running the same
 * entry point here makes that fail-closed path a local gate.
 */
#include <stdio.h>
#include <string.h>

#include "access.h"
#include "process.h"
#include "sync.h"

static int checks;
static int failures;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        ++failures;
        printf("FAIL: %s\n", what);
    }
}

/* Minimal stubs for the kernel services access.c calls. */
void spinlock_init(struct spinlock *lock) {
    lock->value = 0;
    lock->contention = 0;
    lock->rank = LOCK_RANK_UNCLASSIFIED;
}
void spinlock_init_rank(struct spinlock *lock, uint32_t rank) {
    lock->value = 0;
    lock->contention = 0;
    lock->rank = (uint16_t)rank;
}
uint64_t spin_lock_irqsave(struct spinlock *lock) {
    (void)lock;
    return 0;
}
void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    (void)lock;
    (void)flags;
}
void spinlock_set_diagnostics(int enabled) { (void)enabled; }
int spinlock_diagnostics_active(void) { return 0; }
void spinlock_order_report(const char *message, uint32_t outer_rank,
                           uint32_t inner_rank) {
    (void)message;
    (void)outer_rank;
    (void)inner_rank;
}
uint64_t spinlock_order_report_count(void) { return 0; }
uint64_t spinlock_order_last_outer_rank(void) { return 0; }
uint64_t spinlock_order_last_inner_rank(void) { return 0; }
void spinlock_track_acquire(const struct spinlock *lock, int sleepable) {
    (void)lock;
    (void)sleepable;
}
void spinlock_track_release(const struct spinlock *lock) { (void)lock; }
void spinlock_bind_tracker(struct lock_tracker *tracker) { (void)tracker; }
struct lock_tracker *spinlock_active_tracker(void) { return 0; }
void spinlock_contention_note(void) {}
void spinlock_slow_note(void) {}
void spinlock_metrics(struct lock_metrics_snapshot *out) {
    if (out) {
        memset(out, 0, sizeof(*out));
    }
}
uint64_t spinlock_metrics_contentions(void) { return 0; }
uint64_t spinlock_metrics_slow_locks(void) { return 0; }
uint64_t spinlock_metrics_stall_reports(void) { return 0; }
void kmutex_track_acquire(const void *mutex, uint32_t rank) {
    (void)mutex;
    (void)rank;
}
void kmutex_track_release(const void *mutex) { (void)mutex; }
int spinlock_blocking_permitted(const char *site) { (void)site; return 1; }
int spinlock_spin_held(void) { return 0; }
uint32_t spinlock_tracker_depth(void) { return 0; }
uint64_t spinlock_tracker_violations(void) { return 0; }
uint64_t spinlock_tracker_acquisitions(void) { return 0; }
uint32_t spinlock_tracker_max_depth(void) { return 0; }
uint64_t spinlock_tracker_spin_held(void) { return 0; }
uint64_t spinlock_tracker_sleepable_held(void) { return 0; }
uint32_t spinlock_rank_of(const struct spinlock *lock) {
    return lock ? (uint32_t)lock->rank : 0;
}
int spinlock_rank_policy_self_test(void) { return 0; }
uint64_t timer_ticks(void) {
    return 5;
}
int shutdown_refusing_work(void) {
    return 0;
}
int ipc_process_revoke(struct process *owner) {
    (void)owner;
    return 0;
}
int shmem_process_revoke_handles(struct process *owner) {
    (void)owner;
    return 0;
}
/* No live process table in the host harness: the switch revocation sweep
 * finds no holders (and the synthetic processes are not in the table). */
uint32_t process_count(void) { return 0; }
struct process *process_at(uint32_t index) {
    (void)index;
    return 0;
}

int main(void) {
    /* The core self-test is pure and re-runnable. */
    check(zeroos_access_core_self_test() == 0, "core self-test");
    /* The kernel layer boots through access_system_init; it must succeed,
     * exactly as the boot path requires (a failure panics the kernel). */
    check(access_system_init() == 0, "access_system_init");
    /* Boot self-test denials must not leak into the runtime denial counter. */
    check(access_denied_count() == 0, "denial counter starts at zero");
    /* The policy self-test and debug validation are re-runnable after a
     * successful init and must keep passing. */
    check(access_kernel_policy_self_test() == 0, "policy self-test repeats");
    check(access_debug_validate() == 0, "debug validate");
    /* The shutdown self-test leaves the shutdown state at phase zero and
     * not complete, so a real power-off later runs all 8 phases. */
    check(access_shutdown_phase_attempts() == 0, "shutdown attempts reset");
    check(!zeroos_shutdown_complete(access_shutdown_state()),
          "shutdown not complete after boot self-test");
    check(zeroos_shutdown_next_phase(access_shutdown_state()) ==
          ZEROOS_SHUTDOWN_STOP_NEW_WORK, "shutdown starts at phase 0");
    /* A second init (simulating a re-init) still succeeds. */
    check(access_system_init() == 0, "access_system_init repeats");

    printf("access-kernel-policy-test: checks=%d failures=%d %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
