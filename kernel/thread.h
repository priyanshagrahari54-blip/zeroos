#ifndef ZEROOS_THREAD_H
#define ZEROOS_THREAD_H

#include "types.h"
#include "task.h"

typedef uint64_t thread_id_t;

enum thread_state {
    THREAD_UNUSED=0,
    THREAD_NEW,
    THREAD_RUNNABLE,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_ZOMBIE
};

struct process;
struct vmm_space;

struct thread {
    thread_id_t tid;
    uint32_t generation;
    enum thread_state state;

    struct process *process;
    task_entry_t entry;
    void *argument;

    /* User threads enter through the architecture-owned iretq transition.
     * They do not reuse a kernel function pointer as a Ring-3 entry. */
    uint8_t user_mode;
    uint64_t user_entry;
    uint64_t user_stack;

    /* Low-level scheduler context owned by the task layer. */
    uint64_t scheduler_task_id;

    uint64_t exit_status;
    struct thread *next_in_process;
};

int thread_system_init(void);

struct thread *thread_current(void);
/* Validate table provenance before a caller dereferences a thread pointer. */
int thread_pointer_valid(const struct thread *thread);
/* True only for a staged NEW thread owned by process and ready to link. */
int thread_attachable_to_process(const struct thread *thread,
                                 const struct process *process);
struct thread *thread_lookup(thread_id_t tid);
int thread_is_user(const struct thread *thread);
/* process_lock -> thread_lock lifecycle helpers used by transactional exec. */
int thread_exec_ready(const struct thread *thread,
                      const struct process *process);
int thread_exec_set_image(struct thread *thread, const struct process *process,
                          uint64_t user_entry, uint64_t user_stack);
struct vmm_space *thread_address_space(const struct thread *thread);

int thread_create_kernel(struct process *process,
                         task_entry_t entry,
                         void *argument,
                         thread_id_t *tid_out);
int thread_create_user(struct process *process, uint64_t user_entry,
                       uint64_t user_stack, thread_id_t *tid_out);

/* Called by process_thread_exited() while process_lock is held, preserving
 * the global process_lock -> thread_lock order. */
int thread_publish_exit_state(struct thread *thread, uint64_t exit_status);
int thread_exit(uint64_t exit_status);
int thread_reap(struct thread *thread, uint64_t *exit_status_out);
int thread_debug_validate(void);

#endif
