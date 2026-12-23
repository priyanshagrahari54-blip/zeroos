#include "thread.h"
#include "process.h"
#include "sync.h"
#include "vmm.h"
#include "user.h"

extern void serial_write_public(const char *text);
extern int user_thread_enter(struct thread *thread);

static void thread_write_u64(uint64_t value) {
    char buffer[21];
    int position=20;
    buffer[position]='\0';
    if (value==0) {
        serial_write_public("0");
        return;
    }
    while (value && position>0) {
        buffer[--position]=(char)('0'+(value%10ULL));
        value/=10ULL;
    }
    serial_write_public(&buffer[position]);
}

static int thread_create_failure(const char *stage,
                                 const struct process *process) {
    serial_write_public("ZEROOS: kernel thread creation rejected at ");
    serial_write_public(stage);
    serial_write_public(" (process_ptr=");
    thread_write_u64((uint64_t)(uintptr_t)process);
    serial_write_public(").\n");
    return -1;
}

#define ZEROOS_MAX_THREADS 32U
#define ZEROOS_THREAD_SLOT_BITS 16U
#define ZEROOS_THREAD_SLOT_MASK ((1ULL << ZEROOS_THREAD_SLOT_BITS) - 1ULL)

static struct thread threads[ZEROOS_MAX_THREADS];
static struct spinlock thread_lock;
static struct thread *thread_lookup_locked(thread_id_t tid);

int thread_pointer_valid(const struct thread *thread) {
    uintptr_t address=(uintptr_t)thread;
    uintptr_t base=(uintptr_t)&threads[0];
    uintptr_t end=(uintptr_t)&threads[ZEROOS_MAX_THREADS];

    return address>=base && address<end &&
           ((address-base)%sizeof(threads[0]))==0;
}

int thread_attachable_to_process(const struct thread *thread,
                                 const struct process *process) {
    uint64_t flags;
    int attachable=0;

    if (!thread_pointer_valid(thread) || !process)
        return 0;

    flags=spin_lock_irqsave(&thread_lock);
    if (thread_lookup_locked(thread->tid)==thread &&
        thread->state==THREAD_NEW &&
        thread->process==process &&
        thread->scheduler_task_id!=0)
        attachable=1;
    spin_unlock_irqrestore(&thread_lock,flags);
    return attachable;
}

static uint64_t thread_make_id(uint32_t slot, uint32_t generation) {
    return ((uint64_t)generation << ZEROOS_THREAD_SLOT_BITS) |
           ((uint64_t)slot + 1ULL);
}

static int thread_decode_id(thread_id_t tid,
                            uint32_t *slot_out,
                            uint32_t *generation_out) {
    uint64_t encoded_slot=tid & ZEROOS_THREAD_SLOT_MASK;
    uint64_t generation=tid >> ZEROOS_THREAD_SLOT_BITS;

    if (encoded_slot==0 || encoded_slot>ZEROOS_MAX_THREADS ||
        generation==0 || generation>0xffffffffULL)
        return -1;

    *slot_out=(uint32_t)(encoded_slot-1ULL);
    *generation_out=(uint32_t)generation;
    return 0;
}

static struct thread *thread_lookup_locked(thread_id_t tid) {
    uint32_t slot;
    uint32_t generation;

    if (thread_decode_id(tid,&slot,&generation)!=0)
        return 0;

    if (threads[slot].state==THREAD_UNUSED ||
        threads[slot].tid!=tid ||
        threads[slot].generation!=generation)
        return 0;

    return &threads[slot];
}

static void thread_reset_locked(struct thread *thread) {
    thread->tid=0;
    thread->state=THREAD_UNUSED;
    thread->process=0;
    thread->entry=0;
    thread->argument=0;
    thread->user_mode=0;
    thread->user_entry=0;
    thread->user_stack=0;
    thread->scheduler_task_id=0;
    thread->exit_status=0;
    thread->next_in_process=0;
}

static void thread_bootstrap(void *argument) {
    struct thread *thread=(struct thread *)argument;
    uint64_t flags;
    if (!thread || !thread->process ||
        (!thread->user_mode && !thread->entry) ||
        (thread->user_mode && (!thread->user_entry || !thread->user_stack))) {
        task_exit();
        return;
    }

    if (process_thread_started(thread)!=0) {
        task_exit();
        return;
    }
    flags=spin_lock_irqsave(&thread_lock);
    thread->state=THREAD_RUNNING;
    spin_unlock_irqrestore(&thread_lock,flags);

    if (thread->user_mode) {
        if (user_thread_enter(thread)!=0)
            (void)thread_exit(0x101ULL);
        for (;;) __asm__ volatile ("cli; hlt");
    }

    thread->entry(thread->argument);
    (void)thread_exit(0);

    for (;;) __asm__ volatile ("cli; hlt");
}

int thread_system_init(void) {
    spinlock_init(&thread_lock);
    for (uint32_t i=0;i<ZEROOS_MAX_THREADS;++i) {
        threads[i].tid=0;
        threads[i].generation=0;
        threads[i].state=THREAD_UNUSED;
        threads[i].process=0;
        threads[i].entry=0;
        threads[i].argument=0;
        threads[i].user_mode=0;
        threads[i].user_entry=0;
        threads[i].user_stack=0;
        threads[i].scheduler_task_id=0;
        threads[i].exit_status=0;
        threads[i].next_in_process=0;
    }
    return 0;
}

struct thread *thread_current(void) {
    struct task *task=task_current();
    return task ? task->thread : 0;
}

struct thread *thread_lookup(thread_id_t tid) {
    uint64_t flags=spin_lock_irqsave(&thread_lock);
    struct thread *thread=thread_lookup_locked(tid);
    spin_unlock_irqrestore(&thread_lock,flags);
    return thread;
}

int thread_is_user(const struct thread *thread) {
    return thread && thread->user_mode!=0;
}

int thread_exec_ready(const struct thread *thread,
                      const struct process *process) {
    uint64_t flags;
    int ready=0;
    if (!thread_pointer_valid(thread) || !process)
        return 0;
    flags=spin_lock_irqsave(&thread_lock);
    if (thread_lookup_locked(thread->tid)==thread &&
        thread->process==process && thread->state==THREAD_RUNNING &&
        thread->user_mode && thread->scheduler_task_id!=0)
        ready=1;
    spin_unlock_irqrestore(&thread_lock,flags);
    return ready;
}

int thread_exec_set_image(struct thread *thread, const struct process *process,
                          uint64_t user_entry, uint64_t user_stack) {
    uint64_t flags;
    if (!thread_pointer_valid(thread) || !process || !user_entry ||
        !user_stack)
        return -1;
    flags=spin_lock_irqsave(&thread_lock);
    if (thread_lookup_locked(thread->tid)!=thread ||
        thread->process!=process || thread->state!=THREAD_RUNNING ||
        !thread->user_mode || thread->scheduler_task_id==0) {
        spin_unlock_irqrestore(&thread_lock,flags);
        return -1;
    }
    thread->user_entry=user_entry;
    thread->user_stack=user_stack;
    spin_unlock_irqrestore(&thread_lock,flags);
    return 0;
}

struct vmm_space *thread_address_space(const struct thread *thread) {
    return thread && thread->user_mode && thread->process ?
           &thread->process->address_space : (struct vmm_space *)0;
}

static int thread_create_common(struct process *process,
                                 task_entry_t entry,
                                 void *argument,
                                 uint8_t user_mode,
                                 uint64_t user_entry,
                                 uint64_t user_stack,
                                 thread_id_t *tid_out) {
    uint64_t flags;
    int slot=-1;
    struct thread *thread;
    uint64_t task_id;

    if (!process || (!user_mode && !entry) ||
        (user_mode && (!user_entry || !user_stack)))
        return thread_create_failure("invalid arguments",process);
    if (process_thread_reserve(process)!=0)
        return thread_create_failure("process reservation",process);

    flags=spin_lock_irqsave(&thread_lock);
    for (uint32_t i=0;i<ZEROOS_MAX_THREADS;++i) {
        if (threads[i].state==THREAD_UNUSED &&
            threads[i].generation!=0xffffffffU) {
            slot=(int)i;
            break;
        }
    }

    if (slot<0) {
        spin_unlock_irqrestore(&thread_lock,flags);
        (void)process_thread_unreserve(process);
        return thread_create_failure("thread table capacity",process);
    }

    thread=&threads[slot];
    uint32_t generation=thread->generation+1U;
    if (generation==0) {
        spin_unlock_irqrestore(&thread_lock,flags);
        (void)process_thread_unreserve(process);
        return thread_create_failure("thread generation exhausted",process);
    }

    thread->generation=generation;
    thread->tid=thread_make_id((uint32_t)slot,generation);
    thread->state=THREAD_NEW;
    thread->process=process;
    thread->entry=entry;
    thread->argument=argument;
    thread->user_mode=user_mode;
    thread->user_entry=user_entry;
    thread->user_stack=user_stack;
    thread->scheduler_task_id=0;
    thread->exit_status=0;
    thread->next_in_process=0;
    spin_unlock_irqrestore(&thread_lock,flags);

    /*
     * Prevent a timer IRQ from running the newly created task before its
     * process/thread ownership links are complete. This API is intentionally
     * for already-running kernel threads; the bootstrap user-thread path will
     * get an explicit creation primitive later.
     */
    struct task *current=task_current();
    if (!current || current->id==0 || current->state!=TASK_RUNNING ||
        task_preempt_disable()!=0) {
        flags=spin_lock_irqsave(&thread_lock);
        thread_reset_locked(thread);
        spin_unlock_irqrestore(&thread_lock,flags);
        (void)process_thread_unreserve(process);
        return thread_create_failure("scheduler preemption boundary",process);
    }

    /* Keep the scheduler task staged until the process list owns the thread.
     * A local preemption disable cannot stop a remote CPU from dispatching a
     * newly runnable task on SMP. */
    if (task_create_owned_staged(thread_bootstrap,thread,thread,&task_id)!=0) {
        (void)task_preempt_enable();
        flags=spin_lock_irqsave(&thread_lock);
        thread_reset_locked(thread);
        spin_unlock_irqrestore(&thread_lock,flags);
        (void)process_thread_unreserve(process);
        return thread_create_failure("task resource capacity",process);
    }

    {
        uint64_t publish_flags=spin_lock_irqsave(&thread_lock);
        thread->scheduler_task_id=task_id;
        spin_unlock_irqrestore(&thread_lock,publish_flags);
    }

    /* The first user image is deliberately pinned to the BSP until the
     * secondary-CPU interrupt-return scheduler has a complete userspace
     * policy. This is a scheduling policy, not a privilege shortcut: it
     * still crosses the same private CR3, TSS.RSP0, IDT and syscall paths. */
    if (user_mode) {
        struct task *created=task_lookup(task_id);
        if (!created || task_set_affinity(created,1ULL)!=0) {
            serial_write_public("ZEROOS PANIC: failed to pin initial user thread.\n");
            for (;;) __asm__ volatile ("cli; hlt");
        }
    }

    if (process_thread_attach(process,thread)!=0) {
        /*
         * We cannot safely make task_exit() happen from this caller, so keep
         * the task out of the process model only on the impossible ownership
         * failure path and halt rather than creating an orphan runnable task.
         */
        serial_write_public("ZEROOS PANIC: failed to attach kernel thread.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }

    {
        uint64_t publish_flags=spin_lock_irqsave(&thread_lock);
        thread->state=THREAD_RUNNABLE;
        spin_unlock_irqrestore(&thread_lock,publish_flags);
    }
    if (task_publish_staged(task_id)!=0) {
        serial_write_public("ZEROOS PANIC: failed to publish kernel thread.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }

    if (tid_out)
        *tid_out=thread->tid;

    (void)task_preempt_enable();
    return 0;
}

int thread_create_kernel(struct process *process,
                         task_entry_t entry,
                         void *argument,
                         thread_id_t *tid_out) {
    return thread_create_common(process,entry,argument,0,0,0,tid_out);
}

int thread_create_user(struct process *process, uint64_t user_entry,
                       uint64_t user_stack, thread_id_t *tid_out) {
    if (!process || user_entry==0 || user_stack==0 ||
        (user_entry >> 48) != 0 || (user_stack >> 48) != 0 ||
        (user_stack & 0xfULL) != 0 ||
        user_stack<ZEROOS_USER_STACK_PAGE ||
        user_stack>ZEROOS_USER_STACK_PAGE+VMM_PAGE_SIZE ||
        !process_address_space_is_executable(process,user_entry,1) ||
        !process_address_space_is_user_range(process,user_stack-1ULL,1,1))
        return thread_create_failure("user entry/stack validation",process);
    return thread_create_common(process,0,0,1,user_entry,user_stack,tid_out);
}

int thread_publish_exit_state(struct thread *thread, uint64_t exit_status) {
    uint64_t flags;

    if (!thread_pointer_valid(thread))
        return -1;
    flags=spin_lock_irqsave(&thread_lock);
    if (thread_lookup_locked(thread->tid)!=thread ||
        thread->state==THREAD_ZOMBIE || thread->state==THREAD_UNUSED ||
        thread->scheduler_task_id==0) {
        spin_unlock_irqrestore(&thread_lock,flags);
        return -1;
    }
    thread->exit_status=exit_status;
    thread->state=THREAD_ZOMBIE;
    thread->scheduler_task_id=0;
    spin_unlock_irqrestore(&thread_lock,flags);
    return 0;
}

int thread_exit(uint64_t exit_status) {
    struct thread *thread=thread_current();

    if (!thread || thread->state==THREAD_ZOMBIE ||
        thread->state==THREAD_UNUSED)
        return -1;

    /*
     * Lifetime boundary: the task->thread link is valid only while the
     * thread is live. Clear it before the process layer publishes the thread
     * as reapable, so a concurrent parent cannot recycle this slot while the
     * exiting task still carries the pointer. The process layer then updates
     * thread and process exit state under process_lock -> thread_lock and
     * wakes child waiters only after the full reapability boundary.
     */
    task_detach_thread();
    if (process_thread_exited(thread,exit_status)!=0) {
        serial_write_public("ZEROOS PANIC: process thread exit publication failed.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }

    task_exit();
    return 0;
}


int thread_debug_validate(void) {
    uint64_t flags=spin_lock_irqsave(&thread_lock);

    for (uint32_t i=0;i<ZEROOS_MAX_THREADS;++i) {
        struct thread *thread=&threads[i];
        uint32_t slot;
        uint32_t generation;

        if (thread->state==THREAD_UNUSED) {
            if (thread->tid || thread->process || thread->entry ||
                thread->argument || thread->user_mode ||
                thread->user_entry || thread->user_stack ||
                thread->scheduler_task_id ||
                thread->exit_status || thread->next_in_process) {
                spin_unlock_irqrestore(&thread_lock,flags);
                return -1;
            }
            continue;
        }

        if (thread_decode_id(thread->tid,&slot,&generation)!=0 ||
            slot!=i || generation!=thread->generation ||
            thread_lookup_locked(thread->tid)!=thread ||
            !thread->process ||
            thread->process->state==PROCESS_UNUSED ||
            (!thread->user_mode && !thread->entry) ||
            (thread->user_mode && (!thread->user_entry ||
                                   !thread->user_stack))) {
            spin_unlock_irqrestore(&thread_lock,flags);
            return -1;
        }

        if ((thread->state==THREAD_RUNNING ||
             thread->state==THREAD_RUNNABLE ||
             thread->state==THREAD_BLOCKED) &&
            thread->scheduler_task_id==0) {
            spin_unlock_irqrestore(&thread_lock,flags);
            return -1;
        }

        if (thread->state==THREAD_ZOMBIE &&
            thread->scheduler_task_id!=0) {
            spin_unlock_irqrestore(&thread_lock,flags);
            return -1;
        }
    }

    spin_unlock_irqrestore(&thread_lock,flags);
    return 0;
}

int thread_reap(struct thread *thread, uint64_t *exit_status_out) {
    uint64_t flags;
    thread_id_t tid;
    uint64_t exit_status;
    struct process *owner;

    if (!thread) return -1;

    /* Lock order is process_lock -> thread_lock. Do not hold thread_lock
     * while detaching from the owning process: thread creation reserves the
     * process before taking the thread lock, so the old thread->process
     * order was an SMP deadlock cycle. */
    flags=spin_lock_irqsave(&thread_lock);
    if (thread_lookup_locked(thread->tid)!=thread ||
        thread->state!=THREAD_ZOMBIE ||
        thread->scheduler_task_id!=0) {
        spin_unlock_irqrestore(&thread_lock,flags);
        return -1;
    }
    tid=thread->tid;
    exit_status=thread->exit_status;
    spin_unlock_irqrestore(&thread_lock,flags);

    if (process_thread_reap_begin(thread,&owner)!=0)
        return -1;

    flags=spin_lock_irqsave(&thread_lock);
    if (thread_lookup_locked(tid)!=thread ||
        thread->state!=THREAD_ZOMBIE ||
        thread->scheduler_task_id!=0) {
        spin_unlock_irqrestore(&thread_lock,flags);
        (void)process_thread_reap_finish(owner);
        return -1;
    }

    if (exit_status_out)
        *exit_status_out=exit_status;

    thread_reset_locked(thread);
    spin_unlock_irqrestore(&thread_lock,flags);
    if (process_thread_reap_finish(owner)!=0) {
        serial_write_public("ZEROOS PANIC: process/thread reap transaction lost.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }
    return 0;
}
