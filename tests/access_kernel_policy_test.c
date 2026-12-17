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
}
uint64_t spin_lock_irqsave(struct spinlock *lock) {
    (void)lock;
    return 0;
}
void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    (void)lock;
    (void)flags;
}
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
