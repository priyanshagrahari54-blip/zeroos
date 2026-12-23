#ifndef ZEROOS_PROCESS_H
#define ZEROOS_PROCESS_H

#include "types.h"
#include "vmm.h"
#include "wait.h"

#define ZEROOS_PROCESS_DEFAULT_MAX_THREADS 32ULL
#define ZEROOS_PROCESS_DEFAULT_MAX_CHILDREN 16ULL
#define ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES (~0ULL)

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
    /* In-place exec holds the process image transition while staging a new
     * root. New threads and incoming lifetime-pinned grants are rejected. */
    uint8_t execing;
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

    /* The process owns its private user address-space root. */
    struct vmm_space address_space;
};

int process_system_init(void);

int process_create(struct process *parent, process_id_t *pid_out);
/* Serialize a single-threaded Ring-3 process image replacement. Begin marks
 * the process execing; commit swaps a fully built staging address space and
 * updates the current thread's first-entry metadata. Finish clears the gate. */
int process_exec_begin(struct process *process, struct thread *thread);
int process_exec_commit(struct process *process, struct vmm_space *staging,
                        struct vmm_space *old_space_out,
                        struct thread *thread, uint64_t entry,
                        uint64_t stack_pointer);
int process_exec_finish(struct process *process);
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
