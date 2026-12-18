#ifndef ZEROOS_PROCESS_H
#define ZEROOS_PROCESS_H

#include "types.h"
#include "vmm.h"
#include "wait.h"

#define ZEROOS_PROCESS_DEFAULT_MAX_THREADS 32ULL
#define ZEROOS_PROCESS_DEFAULT_MAX_CHILDREN 16ULL
#define ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES (~0ULL)
#define ZEROOS_PROCESS_FS_ROOT_MAX 256U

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

    uint64_t exit_status;

    /* Filesystem credentials (Stage 3). Inherited from the parent at
     * creation; kernel-created processes start as uid/gid 0. Only uid 0
     * may change them (SETCRED); the change is one-way for non-root. */
    uint32_t uid;
    uint32_t gid;

    /* Kernel-enforced sandbox policy. Syscall rights are monotonic and
     * inherited by descendants. An empty fs_root means no path confinement;
     * a non-empty root is installed before the first user thread and cannot
     * later be widened. */
    uint64_t syscall_allow_mask;
    uint32_t sandbox_denials;
    char sandbox_fs_root[ZEROOS_PROCESS_FS_ROOT_MAX];

    /* The process owns its private user address-space root. */
    struct vmm_space address_space;
};

int process_system_init(void);

int process_create(struct process *parent, process_id_t *pid_out);
struct process *process_lookup(process_id_t pid);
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
 * queue. Returns 1 when a matching zombie is already present, 0 after a
 * waiter is prepared, or a negative ZEROOS_E* value when no child/queue
 * transition is possible. The returned flags are committed by the caller. */
int process_child_wait_prepare(struct process *parent, process_id_t pid,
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
int process_get_limits(const struct process *process, uint64_t *max_threads,
                       uint64_t *max_children,
                       uint64_t *max_address_space_pages);
/* Syscall policy is fail-closed and monotonic: a process may only remove
 * syscall bits, and every child inherits the resulting mask. The restrict
 * endpoint itself is intentionally unmaskable because it can only shrink. */
int process_sandbox_restrict_syscalls(struct process *process, uint64_t mask);
int process_sandbox_check_syscall(struct process *process, uint32_t syscall_id);
void process_sandbox_note_denial(struct process *process);
/* Install an absolute, canonical filesystem root before any user thread is
 * published. Descendants inherit it; a later call may only narrow the root. */
int process_sandbox_set_fs_root(struct process *process, const char *root);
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
