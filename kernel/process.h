#ifndef ZEROOS_PROCESS_H
#define ZEROOS_PROCESS_H

#include "types.h"
#include "vmm.h"
#include "wait.h"
#include "proc_accounting.h"

#define ZEROOS_PROCESS_DEFAULT_MAX_THREADS 32ULL
#define ZEROOS_PROCESS_DEFAULT_MAX_CHILDREN 16ULL
#define ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES (~0ULL)
#define ZEROOS_MAX_PROCESSES 16U

typedef uint64_t process_id_t;

enum process_state {
    PROCESS_UNUSED=0,
    PROCESS_NEW,
    PROCESS_RUNNING,
    PROCESS_ZOMBIE
};

struct thread;

struct process {
    process_id_t pid;
    uint32_t generation;
    enum process_state state;

    struct process *parent;
    struct process *first_child;
    struct process *next_sibling;
    uint64_t child_count;
    struct wait_queue child_waiters;

    struct thread *first_thread;
    uint64_t thread_count;
    uint64_t live_thread_count;
    uint64_t creating_threads;
    /* A detached zombie remains process-owned until its thread object is
     * reset; this prevents process reap from racing thread-object reuse. */
    uint64_t reaping_threads;
    /* Temporary kernel pins prevent a target process from being reaped or
     * transitioning to zombie while a cross-process capability grant is
     * being published. */
    uint64_t lifetime_refs;
    /* Exclusive parent-wait reaper claim. A claimed zombie remains linked
     * and cannot be reaped by another concurrent waiter. */
    uint32_t reap_claimed;

    /* Explicit resource ceilings; zero is never interpreted as unlimited. */
    uint64_t max_threads;
    uint64_t max_children;
    uint64_t max_address_space_pages;
    uint64_t resident_pages;

    /* Section G: per-process resource accounting (pure core in
     * proc_accounting.h). Charges for CPU ticks, resident/virtual pages,
     * open descriptors, IPC/SHM handles and queued IPC bytes are kept here so
     * every limit check and every release goes through one overflow-safe
     * helper. A refused charge leaves the counter unchanged. */
    struct proc_accounting accounting;

    uint64_t exit_status;

    /* Filesystem credentials (Stage 3). Inherited from the parent at
     * creation; kernel-created processes start as uid/gid 0. Only uid 0
     * may change them (SETCRED); the change is one-way for non-root. */
    uint32_t uid;
    uint32_t gid;
    /* Login session binding (kernel/access.c): slot index in the kernel
     * session table, -1 when the process has no session, plus the session
     * generation for generation-checked revalidation. */
    int32_t session_slot;
    uint32_t session_generation;
    uint8_t session_owner;   /* 1 when this process opened the session */

    /* The process owns its private user address-space root. */
    struct vmm_space address_space;
};

int process_system_init(void);

int process_create(struct process *parent, process_id_t *pid_out);
struct process *process_lookup(process_id_t pid);
/* Enumerate live processes by slot (borrowed, not pinned): process_count()
 * returns the number of live slots and process_at(i) the i-th live slot
 * (NULL for an out-of-range index). Used by the shutdown capability/socket
 * revocation sweep. */
uint32_t process_count(void);
struct process *process_at(uint32_t index);
/* Acquire/release a generation-checked live-process pin. A pinned process
 * cannot be published as zombie or reaped until the release. */
int process_acquire_live(process_id_t pid, struct process **process_out);
int process_release_live(struct process *process);
/* Borrowed diagnostic lookup only; the returned pointer is not pinned after
 * process_lock is released. Never retain it across concurrent wait/reap. */
struct process *process_find_child(struct process *parent, process_id_t pid);
/* Claim a zombie process for exclusive reaping. The child form atomically
 * validates parent ownership and returns 1 with a stable claimed pointer,
 * 0 when a matching child is not yet reapable/already claimed, or -ECHILD
 * when no matching child exists. PID 0 selects any unclaimed zombie child. */
int process_reap_claim(struct process *process);
int process_child_reap_claim(struct process *parent, process_id_t pid,
                             struct process **child_out);
/* Release an unsuccessful reaper claim and wake parent waiters to retry. */
int process_reap_cancel(struct process *process);
/* Recheck child state while publishing the current task on the parent's wait
 * queue. Returns 1 when a fully reapable matching child is already present,
 * 0 after a waiter is prepared, or a negative ZEROOS_E* value when no
 * matching child/deadline/queue transition is possible. The returned flags
 * are committed by the caller. */
int process_child_wait_prepare(struct process *parent, process_id_t pid,
                               uint64_t *flags_out);
/* Timed counterpart using an absolute scheduler-tick deadline. Returns 1 if
 * a fully reapable child is already present, 0 after waiter publication,
 * -ETIMEDOUT for an expired deadline, or another negative ZEROOS_E*. */
int process_child_wait_prepare_until(struct process *parent, process_id_t pid,
                                     uint64_t deadline,
                                     uint64_t *flags_out);

int process_thread_reserve(struct process *process);
int process_thread_unreserve(struct process *process);
int process_thread_attach(struct process *process, struct thread *thread);
int process_thread_started(struct thread *thread);
int process_thread_exited(struct thread *thread, uint64_t exit_status);
int process_thread_detach(struct thread *thread);
int process_thread_reap_begin(struct thread *thread,
                              struct process **owner_out);
int process_thread_reap_finish(struct process *process);

int process_reap(struct process *process, uint64_t *exit_status_out);
/* Destroy a process that has never published a thread. This is the
 * transactional rollback path for exec/spawn setup failures. */
int process_abort_new(struct process *process);
int process_set_limits(struct process *process, uint64_t max_threads,
                       uint64_t max_children,
                       uint64_t max_address_space_pages);
/* Section G: accounting accessors. process_account_* operate on the process's
 * proc_accounting table under process_lock; the limit variants mirror
 * process_set_limits()'s locking. All return 0 on success, a negative
 * ZEROOS_E* on refusal (accounting unchanged, see proc_accounting.h). */
int process_account_charge(struct process *process,
                           enum proc_acct_kind kind, uint64_t amount);
int process_account_release(struct process *process,
                            enum proc_acct_kind kind, uint64_t amount);
uint64_t process_account_get(const struct process *process,
                             enum proc_acct_kind kind);
int process_account_set_limit(struct process *process,
                              enum proc_acct_kind kind, uint64_t limit);
uint64_t process_account_limit(const struct process *process,
                               enum proc_acct_kind kind);
/* Lock-free variants: the accounting core is CAS-based, so these add no
 * lock-order edge and are safe while any other kernel lock is held (fd, IPC
 * and shared-memory tables use them). They still validate the process
 * pointer against the process table's address range. */
int process_account_charge_nolock(struct process *process,
                                  enum proc_acct_kind kind, uint64_t amount);
int process_account_release_nolock(struct process *process,
                                   enum proc_acct_kind kind, uint64_t amount);
/* Scheduler-tick accounting: charges one CPU tick to the process and raises
 * the containment flag when its CPU ceiling is reached. Lock-free. */
void process_account_cpu_tick(struct process *process);

/* Per-user ceiling: caps the sum of every live process's charge for a kind.
 * A zero ceiling means no ceiling. process_account_charge() enforces it in
 * addition to the per-process limit: a charge that would exceed the user
 * ceiling returns -EBUSY and is not recorded. */
uint64_t process_user_usage(uint32_t uid, enum proc_acct_kind kind);
int process_user_set_limit(uint32_t uid, enum proc_acct_kind kind,
                           uint64_t ceiling);
uint64_t process_user_limit(uint32_t uid, enum proc_acct_kind kind);
/* Credential change (SETCRED): re-books this process's outstanding charges
 * from the old uid's per-user aggregate to the new uid's, then switches the
 * identity. Returns 0 on success, -ZEROOS_EBUSY when the new user's per-user
 * ceiling would be exceeded (credentials unchanged), -ZEROOS_EINVAL on a
 * bad process pointer or state. */
int process_set_credentials(struct process *process, uint32_t uid,
                            uint32_t gid);
/* Runaway containment: a process whose CPU tick charge reaches its
 * PROC_ACCT_CPU_TICKS limit is flagged for termination at the next Ring-3
 * scheduling boundary (timer tick), so a spinning user process cannot
 * consume the CPU without bound. Kernel threads are trusted: they are only
 * preempted. process_quota_exceeded() reads the flag, and the boot selftest
 * clears it with process_cpu_quota_reset(). */
int process_set_cpu_quota_preempt(struct process *process, uint64_t ticks);
int process_quota_exceeded(const struct process *process);
int process_cpu_quota_reset(struct process *process);
int process_get_limits(const struct process *process, uint64_t *max_threads,
                       uint64_t *max_children,
                       uint64_t *max_address_space_pages);
int process_address_space_map_page(struct process *process,
                                   uint64_t virtual_address,
                                   uint64_t physical_address,
                                   uint64_t flags);
int process_address_space_unmap_page(struct process *process,
                                     uint64_t virtual_address);
/* Atomically preflight and unmap a set of expected physical pages while the
 * process accounting lock is held. Used by shared-memory rollback/teardown so
 * a concurrent address-space mutation cannot leave a half-unmapped record. */
int process_address_space_unmap_range(struct process *process,
                                      uint64_t virtual_address,
                                      const uint64_t *physical_pages,
                                      uint64_t page_count);
uint64_t process_address_space_mapped_pages(const struct process *process);
int process_address_space_is_user_range(const struct process *process,
                                        uint64_t virtual_address,
                                        uint64_t length, uint64_t write);
/* Copy user bytes while the process lock keeps the validated mappings stable. */
int process_address_space_copy_from(const struct process *process,
                                    uint64_t source, void *destination,
                                    uint64_t length);
int process_address_space_copy_to(struct process *process,
                                  uint64_t destination, const void *source,
                                  uint64_t length);
int process_address_space_is_executable(const struct process *process,
                                        uint64_t virtual_address,
                                        uint64_t length);

uint64_t process_child_count(const struct process *process);
uint64_t process_thread_count(const struct process *process);
uint64_t process_live_thread_count(const struct process *process);
int process_debug_child_chain_selftest(struct process *parent,
                                           struct process *child);
int process_debug_validate(void);

#endif
