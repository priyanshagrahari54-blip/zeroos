#ifndef ZEROOS_ACCESS_H
#define ZEROOS_ACCESS_H

/*
 * Kernel access-control layer: wires the pure policy in kernel/access_core.c
 * into the kernel's identity, IPC/shmem grant, session and shutdown paths.
 *
 * Policy summary:
 *  - Every process carries a user identity (uid/gid, inherited at creation)
 *    and a login-session binding (slot + generation) that starts unbound.
 *  - An unbound process behaves as before (kernel-created boot services and
 *    certification probes): all capabilities are available. A process that
 *    has opened a session is restricted to the session's effective capability
 *    mask, which is zero while the session is locked and permanently zero
 *    after logout.
 *  - Cross-identity capability grants are refused at the syscall boundary:
 *    a handle owned by uid A cannot be granted into uid B (confused-deputy
 *    defence), and IPC messages carry the sender uid so a mismatched peer
 *    delivery is rejected as defence in depth.
 *  - A shutdown orchestrator runs the fixed order: stop new work -> drain
 *    workers -> cancel timers -> flush storage -> close network -> stop
 *    display -> revoke capabilities -> power off.
 */

#include "types.h"
#include "access_core.h"

struct process;
struct zeroos_session_info;

/* Boot-time initialisation: run the pure core self-test, the shutdown
 * ordering self-test and the kernel-side policy self-test. Returns 0 on
 * success, -1 when any self-test fails (fatal at boot). */
int access_system_init(void);
int access_self_test(void);
int access_kernel_policy_self_test(void);
int access_debug_validate(void);

/* Login sessions (kernel table guarded by an IRQ-saving spinlock). */
int access_session_open(struct process *owner, const char *name,
                        uint32_t name_len, uint32_t uid, uint32_t gid,
                        uint64_t capabilities, uint64_t *handle_out);
int access_session_ctl(struct process *owner, uint64_t handle, uint32_t action);
int access_session_info(struct process *owner,
                        struct zeroos_session_info *info_out);
/* Release the process's session binding when it is being reaped/reset: the
 * session slot is revoked (if bound) and the binding fields are cleared. Safe
 * to call for an unbound process (no-op). Never fails. Caller must not hold
 * access_lock. */
void access_process_release(struct process *owner);

/* Capability gate: 0 when the process may use `capability`, -ZEROOS_EPERM
 * when its bound session does not grant it. Unbound processes pass. */
int access_session_cap(const struct process *process, uint64_t capability);
int access_process_is_bound(const struct process *process);

/* Revoke every delegated IPC/shared-memory capability a process holds (used
 * on logout and session lock). Returns the count of IPC entries revoked, or
 * -1 on a bad argument. */
int access_revoke_process_caps(struct process *owner);

/* Cross-identity grant policy. */
int access_check_ipc_grant(const struct process *owner,
                           const struct process *target);
int access_check_manage(const struct process *actor,
                        const struct process *target);
uint32_t access_denied_count(void);

/* Shutdown orchestration. phase_fn returns 0 (done), 1 (retry) or anything
 * else (failure -> escalated, later phases still mandatory). Returns 0 when
 * every phase has been recorded complete. */
int access_shutdown_run(int (*phase_fn)(uint32_t phase, void *context),
                        void *context, uint32_t max_attempts);
int access_shutdown_self_test(void);
int access_shutdown_run_selftest_hook_only(void);
uint32_t access_shutdown_phase_attempts(void);
uint32_t access_shutdown_escalations(void);
const struct zeroos_shutdown_state *access_shutdown_state(void);

#endif
