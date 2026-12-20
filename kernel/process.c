#include "process.h"
#include "access.h"
#include "sync.h"
#include "thread.h"
#include "ipc.h"
#include "shmem.h"
#include "syscall.h"
#include "net_socket_bridge.h"
#include "storage/fsyscall.h"

#define ZEROOS_PROCESS_THREAD_WALK_LIMIT 32U
#define ZEROOS_PROCESS_SLOT_BITS 16U
#define ZEROOS_PROCESS_SLOT_MASK ((1ULL << ZEROOS_PROCESS_SLOT_BITS) - 1ULL)

static struct process processes[ZEROOS_MAX_PROCESSES];
static struct spinlock process_lock;

/* Section G: per-user resource ceilings and usage totals. Lock-free (CAS
 * counters, see proc_accounting.h), so charging a process adds no lock-order
 * edge to the process/ipc/shmem lock graph. */
static struct proc_acct_table user_accounting_table;

static int process_pointer_valid(const struct process *process) {
    uint64_t address;
    uint64_t base;
    uint64_t end;

    if (!process) return 0;
    address=(uint64_t)process;
    base=(uint64_t)&processes[0];
    end=(uint64_t)&processes[ZEROOS_MAX_PROCESSES];
    return address>=base && address<end &&
           ((address-base) % sizeof(processes[0]))==0;
}

static uint64_t process_make_id(uint32_t slot, uint32_t generation) {
    return ((uint64_t)generation << ZEROOS_PROCESS_SLOT_BITS) |
           ((uint64_t)slot + 1ULL);
}

static int process_decode_id(process_id_t pid,
                             uint32_t *slot_out,
                             uint32_t *generation_out) {
    uint64_t encoded_slot = pid & ZEROOS_PROCESS_SLOT_MASK;
    uint64_t generation = pid >> ZEROOS_PROCESS_SLOT_BITS;

    if (encoded_slot == 0 || encoded_slot > ZEROOS_MAX_PROCESSES ||
        generation == 0 || generation > 0xffffffffULL)
        return -1;

    *slot_out=(uint32_t)(encoded_slot - 1ULL);
    *generation_out=(uint32_t)generation;
    return 0;
}

static struct process *process_lookup_locked(process_id_t pid) {
    uint32_t slot;
    uint32_t generation;

    if (process_decode_id(pid,&slot,&generation)!=0)
        return 0;

    if (processes[slot].state==PROCESS_UNUSED ||
        processes[slot].pid!=pid ||
        processes[slot].generation!=generation)
        return 0;

    return &processes[slot];
}

/* Caller holds process_lock. A child is waitable only after its process-level
 * exit, thread-zombie publication, and descendant cleanup have all completed.
 * Thread exit takes process_lock before thread_lock; thread reap unlinks a
 * thread under process_lock before resetting it, so this list/state snapshot
 * is stable under the process lock. */
static int process_child_reapable_locked(const struct process *child) {
    const struct thread *thread;
    uint64_t visited=0;

    if (!process_pointer_valid(child) ||
        child->state!=PROCESS_ZOMBIE || child->reap_claimed ||
        child->lifetime_refs!=0 || child->first_child ||
        child->live_thread_count!=0 || child->creating_threads!=0 ||
        child->reaping_threads!=0)
        return 0;

    thread=child->first_thread;
    while (thread && visited<ZEROOS_PROCESS_THREAD_WALK_LIMIT) {
        if (!thread_pointer_valid(thread) || thread->process!=child)
            return -1;
        if (thread->state!=THREAD_ZOMBIE || thread->scheduler_task_id!=0)
            return 0;
        thread=thread->next_in_process;
        ++visited;
    }
    if (thread || visited!=child->thread_count)
        return -1;
    return 1;
}

/* Validate the complete child/sibling chain while process_lock is held.
 * Every node is provenance-checked before any field dereference. The walk is
 * bounded by the fixed process table and the stored child_count must agree
 * with the actual chain. Returns -1 for corruption, 0 for no match, 1 found. */
static int process_child_link_locked(struct process *parent,
                                     process_id_t pid,
                                     int zombie_only,
                                     int reapable_only,
                                     struct process *target,
                                     struct process **child_out,
                                     struct process ***link_out) {
    struct process **cursor;
    struct process *match=0;
    struct process **match_link=0;
    uint32_t visited=0;

    if (!process_pointer_valid(parent) ||
        process_lookup_locked(parent->pid)!=parent)
        return -1;

    cursor=&parent->first_child;
    while (*cursor && visited<ZEROOS_MAX_PROCESSES) {
        struct process *child=*cursor;

        if (!process_pointer_valid(child))
            return -1;
        if (child==parent || process_lookup_locked(child->pid)!=child ||
            child->parent!=parent)
            return -1;

        if (!match) {
            if (target) {
                if (child==target) {
                    match=child;
                    match_link=cursor;
                }
            } else if ((pid==0 || child->pid==pid) &&
                       (!zombie_only || child->state==PROCESS_ZOMBIE)) {
                int selectable=1;
                if (reapable_only) {
                    selectable=process_child_reapable_locked(child);
                    if (selectable<0)
                        return -1;
                }
                if (selectable) {
                    match=child;
                    match_link=cursor;
                }
            }
        }

        cursor=&child->next_sibling;
        ++visited;
    }

    /* A non-NULL cursor is a cycle or an overlong chain. A count mismatch is
     * also corruption; callers must not continue with a partial child list. */
    if (*cursor || visited!=parent->child_count)
        return -1;

    if (child_out)
        *child_out=match;
    if (link_out)
        *link_out=match_link;
    return match ? 1 : 0;
}

/* Preflight parent unlink before any irreversible revoke/address-space work.
 * The returned link remains stable while process_lock is held. */
static int process_child_unlink_preflight_locked(struct process *process,
                                                 struct process **parent_out,
                                                 struct process ***link_out) {
    struct process *parent;
    struct process *found=0;
    struct process **link=0;

    if (parent_out)
        *parent_out=0;
    if (link_out)
        *link_out=0;
    if (!process_pointer_valid(process) ||
        process_lookup_locked(process->pid)!=process)
        return -1;

    parent=process->parent;
    if (!parent)
        return 0;
    if (!process_pointer_valid(parent) ||
        process_lookup_locked(parent->pid)!=parent ||
        process_child_link_locked(parent,0,0,0,process,&found,&link)!=1 ||
        found!=process || !link || *link!=process)
        return -1;

    if (parent_out)
        *parent_out=parent;
    if (link_out)
        *link_out=link;
    return 0;
}

static int process_thread_link_locked(struct process *process,
                                      struct thread *thread,
                                      struct thread ***link_out) {
    struct thread **cursor=&process->first_thread;
    uint32_t visited=0;

    while (*cursor && visited<ZEROOS_PROCESS_THREAD_WALK_LIMIT) {
        struct thread *current=*cursor;
        if (!thread_pointer_valid(current))
            return -1;
        if (current==thread) {
            if (current->process!=process)
                return -1;
            if (link_out)
                *link_out=cursor;
            return 1;
        }
        cursor=&current->next_in_process;
        ++visited;
    }
    /* A non-NULL cursor after the bound means a cycle or overlong list. */
    return *cursor ? -1 : 0;
}

static void process_account_dispose_locked(struct process *process);
static int process_account_charge_locked(struct process *process,
                                         enum proc_acct_kind kind,
                                         uint64_t amount);
static void process_account_release_locked_void(struct process *process,
                                                enum proc_acct_kind kind,
                                                uint64_t amount);

static void process_reset_locked(struct process *process) {
    process_account_dispose_locked(process);
    process->pid=0;
    process->state=PROCESS_UNUSED;
    process->parent=0;
    process->first_child=0;
    process->next_sibling=0;
    process->child_count=0;
    wait_queue_init(&process->child_waiters);
    process->first_thread=0;
    process->thread_count=0;
    process->live_thread_count=0;
    process->creating_threads=0;
    process->reaping_threads=0;
    process->lifetime_refs=0;
    process->reap_claimed=0;
    process->max_threads=0;
    process->max_children=0;
    process->max_address_space_pages=0;
    process->resident_pages=0;
    process->exit_status=0;
    process->uid=0;
    process->gid=0;
    process->session_slot=-1;
    process->session_generation=0;
    process->session_owner=0;
    process->address_space.root=0;
    process->address_space.root_physical=0;
    process->address_space.mapped_pages=0;
    process->address_space.max_pages=0;
}

int process_system_init(void) {
    spinlock_init_rank(&process_lock,LOCK_RANK_PROCESS);
    proc_acct_table_init(&user_accounting_table);
    for (uint32_t i=0;i<ZEROOS_MAX_PROCESSES;++i) {
        processes[i].pid=0;
        processes[i].generation=0;
        processes[i].state=PROCESS_UNUSED;
        processes[i].parent=0;
        processes[i].first_child=0;
        processes[i].next_sibling=0;
        processes[i].child_count=0;
        wait_queue_init(&processes[i].child_waiters);
        processes[i].first_thread=0;
        processes[i].thread_count=0;
        processes[i].live_thread_count=0;
        processes[i].creating_threads=0;
        processes[i].reaping_threads=0;
        processes[i].lifetime_refs=0;
        processes[i].reap_claimed=0;
        processes[i].max_threads=0;
        processes[i].max_children=0;
        processes[i].max_address_space_pages=0;
        processes[i].resident_pages=0;
        proc_acct_init(&processes[i].accounting);
        processes[i].exit_status=0;
        processes[i].uid=0;
        processes[i].gid=0;
        processes[i].session_slot=-1;
        processes[i].session_generation=0;
        processes[i].session_owner=0;
        processes[i].address_space.root=0;
        processes[i].address_space.root_physical=0;
        processes[i].address_space.mapped_pages=0;
        processes[i].address_space.max_pages=0;
    }
    return 0;
}

int process_create(struct process *parent, process_id_t *pid_out) {
    uint64_t flags=spin_lock_irqsave(&process_lock);
    int slot=-1;

    /* Validate the pointer's provenance before reading any parent fields.
     * process_create() is a kernel API, but a stale/corrupt caller pointer
     * must be rejected rather than turning a lifecycle error into a #PF. */
    if (parent && (!process_pointer_valid(parent) ||
                   parent->state==PROCESS_UNUSED ||
                   parent->state==PROCESS_ZOMBIE ||
                   process_lookup_locked(parent->pid)!=parent ||
                   parent->child_count>=parent->max_children ||
                   process_child_link_locked(parent,0,0,0,0,0,0)<0)) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    for (uint32_t i=0;i<ZEROOS_MAX_PROCESSES;++i) {
        if (processes[i].state!=PROCESS_UNUSED)
            continue;
        if (processes[i].generation==0xffffffffU)
            continue;
        slot=(int)i;
        break;
    }

    if (slot<0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    struct process *process=&processes[slot];
    uint32_t generation=process->generation+1U;
    if (generation==0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    if (vmm_space_create(&process->address_space)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    process->generation=generation;
    process->pid=process_make_id((uint32_t)slot,generation);
    process->state=PROCESS_NEW;
    process->parent=parent;
    process->uid=parent ? parent->uid : 0U;
    process->gid=parent ? parent->gid : 0U;
    process->session_slot=parent ? parent->session_slot : -1;
    process->session_generation=parent ? parent->session_generation : 0U;
    /* A child shares its parent's session for capability gating but never
     * owns it: only the opener may lock/logout/revoke it. */
    process->session_owner=0;
    process->first_child=0;
    process->next_sibling=0;
    process->child_count=0;
    wait_queue_init(&process->child_waiters);
    process->first_thread=0;
    process->thread_count=0;
    process->live_thread_count=0;
    process->creating_threads=0;
    process->reaping_threads=0;
    process->lifetime_refs=0;
    process->reap_claimed=0;
    process->max_threads=ZEROOS_PROCESS_DEFAULT_MAX_THREADS;
    process->max_children=ZEROOS_PROCESS_DEFAULT_MAX_CHILDREN;
    process->max_address_space_pages=ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES;
    process->resident_pages=0;
    proc_acct_init(&process->accounting);
    /* Section G defaults: the natural kernel ceilings become the accounting
     * limits, so a runaway descriptor/IPC/child leak is refused with a clean
     * error before it exhausts the shared table. */
    (void)proc_acct_set_limit(&process->accounting,PROC_ACCT_OPEN_FDS,
                              ZEROOS_MAX_FDS);
    (void)proc_acct_set_limit(&process->accounting,PROC_ACCT_IPC_HANDLES,
                              ZEROOS_IPC_MAX_CAPABILITIES);
    (void)proc_acct_set_limit(&process->accounting,PROC_ACCT_SHM_HANDLES,
                              ZEROOS_SHMEM_MAX_CAPABILITIES);
    (void)proc_acct_set_limit(&process->accounting,PROC_ACCT_CHILDREN,
                              ZEROOS_PROCESS_DEFAULT_MAX_CHILDREN);
    process->exit_status=0;

    if (parent) {
        if (process_account_charge_locked(parent,PROC_ACCT_CHILDREN,1)!=0) {
            (void)vmm_space_destroy(&process->address_space);
            process->address_space.root=0;
            process->address_space.root_physical=0;
            process->address_space.mapped_pages=0;
            process->address_space.max_pages=0;
            process->state=PROCESS_UNUSED;
            process->pid=0;
            process->parent=0;
            spin_unlock_irqrestore(&process_lock,flags);
            return -1;
        }
        process->next_sibling=parent->first_child;
        parent->first_child=process;
        ++parent->child_count;
    }

    if (pid_out)
        *pid_out=process->pid;

    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

uint32_t process_count(void) {
    uint64_t flags=spin_lock_irqsave(&process_lock);
    uint32_t count=0;
    for (uint32_t i=0;i<ZEROOS_MAX_PROCESSES;++i)
        if (processes[i].state!=PROCESS_UNUSED)
            ++count;
    spin_unlock_irqrestore(&process_lock,flags);
    return count;
}

struct process *process_at(uint32_t index) {
    uint64_t flags=spin_lock_irqsave(&process_lock);
    struct process *result=0;
    uint32_t seen=0;
    for (uint32_t i=0;i<ZEROOS_MAX_PROCESSES;++i) {
        if (processes[i].state==PROCESS_UNUSED)
            continue;
        if (seen==index) {
            result=&processes[i];
            break;
        }
        ++seen;
    }
    spin_unlock_irqrestore(&process_lock,flags);
    return result;
}

struct process *process_lookup(process_id_t pid) {
    uint64_t flags=spin_lock_irqsave(&process_lock);
    struct process *process=process_lookup_locked(pid);
    spin_unlock_irqrestore(&process_lock,flags);
    return process;
}

int process_acquire_live(process_id_t pid, struct process **process_out) {
    uint64_t flags;
    struct process *process;
    if (!process_out)
        return -1;
    *process_out=0;
    flags=spin_lock_irqsave(&process_lock);
    process=process_lookup_locked(pid);
    if (!process || (process->state!=PROCESS_NEW &&
                     process->state!=PROCESS_RUNNING) ||
        process->lifetime_refs==~0ULL) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    ++process->lifetime_refs;
    *process_out=process;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_release_live(struct process *process) {
    uint64_t flags;
    struct process *parent_to_wake=0;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->lifetime_refs==0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    --process->lifetime_refs;
    if (process->lifetime_refs==0 && process->state==PROCESS_RUNNING &&
        process->live_thread_count==0 && process->creating_threads==0) {
        process->state=PROCESS_ZOMBIE;
        parent_to_wake=process->parent;
    }
    spin_unlock_irqrestore(&process_lock,flags);
    if (parent_to_wake)
        (void)wait_queue_wake_all(&parent_to_wake->child_waiters);
    return 0;
}

/* Borrowed diagnostic lookup only. The returned pointer is not pinned
 * after process_lock is released and must not be used across concurrent
 * child wait/reap operations. Destructive callers use
 * process_child_reap_claim() instead. */
struct process *process_find_child(struct process *parent, process_id_t pid) {
    uint64_t flags;
    struct process *match=0;

    if (!process_pointer_valid(parent))
        return 0;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(parent->pid)!=parent ||
        parent->state==PROCESS_UNUSED || parent->state==PROCESS_ZOMBIE) {
        spin_unlock_irqrestore(&process_lock,flags);
        return 0;
    }
    if (process_child_link_locked(parent,pid,pid==0,0,0,&match,0)!=1)
        match=0;
    spin_unlock_irqrestore(&process_lock,flags);
    return match;
}

static int process_reap_claim_locked(struct process *process) {
    if (!process_pointer_valid(process) ||
        process_lookup_locked(process->pid)!=process ||
        process->state!=PROCESS_ZOMBIE ||
        process->lifetime_refs!=0 ||
        process->reap_claimed)
        return -1;
    process->reap_claimed=1;
    return 0;
}

int process_reap_claim(struct process *process) {
    uint64_t flags;
    int result;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);
    result=process_reap_claim_locked(process);
    spin_unlock_irqrestore(&process_lock,flags);
    return result;
}

/* Atomically claim a reapable child while it is still linked to parent.
 * Returns 1 with an exclusive stable child pointer, 0 when a matching child
 * exists but is not currently reapable/already claimed, or -ECHILD when no
 * matching child exists. PID 0 selects any unclaimed zombie child. */
int process_child_reap_claim(struct process *parent, process_id_t pid,
                             struct process **child_out) {
    uint64_t flags;
    struct process *child=0;
    struct process *any_child=0;
    int found;

    if (!child_out)
        return -ZEROOS_EINVAL;
    *child_out=0;
    if (!process_pointer_valid(parent))
        return -ZEROOS_EINVAL;

    flags=spin_lock_irqsave(&process_lock);
    /* A zombie parent can still own children that must be reaped before
     * the parent itself is eligible for process_reap(). Kernel cleanup may
     * therefore claim its child chain even though user wait is unavailable. */
    if (process_lookup_locked(parent->pid)!=parent ||
        parent->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_ECHILD;
    }

    if (pid==0) {
        found=process_child_link_locked(parent,0,0,0,0,&any_child,0);
        if (found<0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -ZEROOS_EINVAL;
        }
        if (found==0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -ZEROOS_ECHILD;
        }
        found=process_child_link_locked(parent,0,1,1,0,&child,0);
        if (found<0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -ZEROOS_EINVAL;
        }
        if (found==0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return 0;
        }
    } else {
        found=process_child_link_locked(parent,pid,0,0,0,&child,0);
        if (found<0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -ZEROOS_EINVAL;
        }
        if (found==0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -ZEROOS_ECHILD;
        }
        int reapable=process_child_reapable_locked(child);
        if (reapable<0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -ZEROOS_EINVAL;
        }
        if (!reapable) {
            spin_unlock_irqrestore(&process_lock,flags);
            return 0;
        }
    }

    if (process_reap_claim_locked(child)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return 0;
    }
    *child_out=child;
    spin_unlock_irqrestore(&process_lock,flags);
    return 1;
}

int process_reap_cancel(struct process *process) {
    uint64_t flags;
    struct process *parent=0;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state!=PROCESS_ZOMBIE || !process->reap_claimed) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    process->reap_claimed=0;
    if (process_pointer_valid(process->parent) &&
        process_lookup_locked(process->parent->pid)==process->parent)
        parent=process->parent;
    spin_unlock_irqrestore(&process_lock,flags);
    if (parent)
        (void)wait_queue_wake_all(&parent->child_waiters);
    return 0;
}

static int process_child_wait_prepare_common(struct process *parent,
                                             process_id_t pid, int timed,
                                             uint64_t deadline,
                                             uint64_t *flags_out) {
    struct process *child=0;
    uint64_t process_flags;
    uint64_t wait_flags;
    int found;
    int prepare_result;

    if (!process_pointer_valid(parent) || !flags_out)
        return -ZEROOS_EINVAL;
    process_flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(parent->pid)!=parent ||
        parent->state==PROCESS_UNUSED || parent->state==PROCESS_ZOMBIE) {
        spin_unlock_irqrestore(&process_lock,process_flags);
        return -ZEROOS_ECHILD;
    }

    if (pid==0) {
        found=process_child_link_locked(parent,0,0,0,0,&child,0);
        if (found<0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return -ZEROOS_EINVAL;
        }
        if (found==0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return -ZEROOS_ECHILD;
        }
        child=0;
        found=process_child_link_locked(parent,0,1,1,0,&child,0);
        if (found<0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return -ZEROOS_EINVAL;
        }
        if (found>0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return 1;
        }
    } else {
        found=process_child_link_locked(parent,pid,0,0,0,&child,0);
        if (found<0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return -ZEROOS_EINVAL;
        }
        if (found==0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return -ZEROOS_ECHILD;
        }
        int reapable=process_child_reapable_locked(child);
        if (reapable<0) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return -ZEROOS_EINVAL;
        }
        if (reapable) {
            spin_unlock_irqrestore(&process_lock,process_flags);
            return 1;
        }
    }

    if (timed)
        prepare_result=wait_queue_prepare_until(&parent->child_waiters,
                                                deadline,&wait_flags);
    else
        prepare_result=wait_queue_prepare(&parent->child_waiters,&wait_flags);
    if (prepare_result>0) {
        spin_unlock_irqrestore(&process_lock,process_flags);
        return -ZEROOS_ETIMEDOUT;
    }
    if (prepare_result<0) {
        spin_unlock_irqrestore(&process_lock,process_flags);
        return -ZEROOS_EBUSY;
    }
    /* Wait preparation intentionally leaves interrupts disabled. Release the
     * process lock without restoring them so the condition check and eventual
     * task_block remain one atomic publication boundary. */
    spin_unlock(&process_lock);
    /* wait_flags were sampled after process_lock already disabled IRQs, so
     * they carry IF=0. Commit with the caller's original process_flags. */
    (void)wait_flags;
    *flags_out=process_flags;
    return 0;
}

int process_child_wait_prepare(struct process *parent, process_id_t pid,
                               uint64_t *flags_out) {
    return process_child_wait_prepare_common(parent,pid,0,0,flags_out);
}

int process_child_wait_prepare_until(struct process *parent, process_id_t pid,
                                     uint64_t deadline,
                                     uint64_t *flags_out) {
    return process_child_wait_prepare_common(parent,pid,1,deadline,flags_out);
}

int process_thread_reserve(struct process *process) {
    uint64_t flags=spin_lock_irqsave(&process_lock);

    if (!process_pointer_valid(process) || process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_ZOMBIE) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    if (process->creating_threads==0xffffffffffffffffULL ||
        process->thread_count>process->max_threads ||
        process->creating_threads>process->max_threads-process->thread_count) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    ++process->creating_threads;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

static void process_thread_unreserve_locked(struct process *process) {
    if (process->creating_threads)
        --process->creating_threads;
}

int process_thread_unreserve(struct process *process) {
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (!process_pointer_valid(process) || process_lookup_locked(process->pid)!=process ||
        process->creating_threads==0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    process_thread_unreserve_locked(process);
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_thread_attach(struct process *process, struct thread *thread) {
    uint64_t flags=spin_lock_irqsave(&process_lock);

    /*
     * Lock order is process_lock -> thread_lock. Thread allocation and reap
     * paths release thread_lock before entering process lifecycle APIs.
     * Reject foreign, uninitialized, already-linked, or corrupt-list objects
     * before consuming the process reservation or changing any counters.
     */
    if (!process_pointer_valid(process) || !thread_pointer_valid(thread) ||
        process_lookup_locked(process->pid)!=process ||
        process_thread_link_locked(process,thread,0)!=0 ||
        !thread_attachable_to_process(thread,process) ||
        process->state==PROCESS_ZOMBIE ||
        process->creating_threads==0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    process_thread_unreserve_locked(process);
    thread->next_in_process=process->first_thread;
    process->first_thread=thread;
    ++process->thread_count;
    ++process->live_thread_count;
    if (process->state==PROCESS_NEW)
        process->state=PROCESS_RUNNING;

    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_thread_started(struct thread *thread) {
    struct process *process;
    uint64_t flags;

    if (!thread_pointer_valid(thread))
        return -1;
    process=thread->process;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);

    if (process_lookup_locked(process->pid)!=process ||
        process_thread_link_locked(process,thread,0)!=1 ||
        thread->state==THREAD_ZOMBIE || thread->state==THREAD_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    if (process->state==PROCESS_NEW)
        process->state=PROCESS_RUNNING;

    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_thread_exited(struct thread *thread, uint64_t exit_status) {
    struct process *process;
    struct process *parent_to_wake=0;
    uint64_t flags;

    if (!thread_pointer_valid(thread))
        return -1;
    process=thread->process;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);

    if (process_lookup_locked(process->pid)!=process ||
        process_thread_link_locked(process,thread,0)!=1 ||
        thread->state==THREAD_UNUSED ||
        thread->state==THREAD_ZOMBIE) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    /* Publish the thread-zombie boundary under the established
     * process_lock -> thread_lock order before any parent can claim/reap it. */
    if (thread_publish_exit_state(thread,exit_status)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    if (process->live_thread_count)
        --process->live_thread_count;
    if (process->live_thread_count==0 &&
        process->creating_threads==0) {
        process->exit_status=exit_status;
        if (process->lifetime_refs==0) {
            process->state=PROCESS_ZOMBIE;
            parent_to_wake=process->parent;
        }
    }

    spin_unlock_irqrestore(&process_lock,flags);
    if (parent_to_wake)
        (void)wait_queue_wake_all(&parent_to_wake->child_waiters);
    return 0;
}

int process_thread_detach(struct thread *thread) {
    struct process *process;
    struct thread **cursor;
    uint64_t flags;

    if (!thread_pointer_valid(thread))
        return -1;
    process=thread->process;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);

    if (process_lookup_locked(process->pid)!=process) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    if (process_thread_link_locked(process,thread,&cursor)!=1) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    *cursor=thread->next_in_process;
    thread->next_in_process=0;
    if (process->thread_count)
        --process->thread_count;

    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_thread_reap_begin(struct thread *thread,
                              struct process **owner_out) {
    struct process *process;
    struct thread **cursor;
    uint64_t flags;

    if (!thread_pointer_valid(thread))
        return -1;
    process=thread->process;
    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        (process->state==PROCESS_ZOMBIE && !process->reap_claimed) ||
        thread->state!=THREAD_ZOMBIE ||
        process->reaping_threads==~0ULL) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    if (process_thread_link_locked(process,thread,&cursor)!=1) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    *cursor=thread->next_in_process;
    thread->next_in_process=0;
    if (process->thread_count)
        --process->thread_count;
    ++process->reaping_threads;
    if (owner_out)
        *owner_out=process;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_thread_reap_finish(struct process *process) {
    uint64_t flags;
    if (!process_pointer_valid(process)) return -1;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->reaping_threads==0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    --process->reaping_threads;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_reap(struct process *process, uint64_t *exit_status_out) {
    uint64_t flags;
    struct process *parent=0;
    struct process *parent_to_wake=0;
    struct process **parent_link=0;

    if (!process_pointer_valid(process)) return -1;
    flags=spin_lock_irqsave(&process_lock);

    if (process_lookup_locked(process->pid)!=process ||
        process->state!=PROCESS_ZOMBIE ||
        !process->reap_claimed ||
        process->thread_count!=0 ||
        process->live_thread_count!=0 ||
        process->creating_threads!=0 ||
        process->reaping_threads!=0 ||
        process->lifetime_refs!=0 ||
        process->first_child!=0 ||
        process->resident_pages!=
            vmm_space_mapped_pages(&process->address_space) ||
        process_child_unlink_preflight_locked(process,&parent,
                                               &parent_link)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }

    if (exit_status_out)
        *exit_status_out=process->exit_status;
    process_id_t exited_pid=process->pid;
    uint32_t exited_generation=process->generation;

    /* Validate and retain the parent-list link before irreversible revoke or
     * address-space teardown. process_lock keeps that link stable until the
     * child is unlinked and reset. */
    if (ipc_process_revoke(process)<0 ||
        shmem_process_revoke(process)<0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    access_process_release(process);

    if (vmm_space_destroy(&process->address_space)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    if (parent) {
        *parent_link=process->next_sibling;
        --parent->child_count;
        process_account_release_locked_void(parent,PROC_ACCT_CHILDREN,1);
        parent_to_wake=parent;
    }
    process_reset_locked(process);
    spin_unlock_irqrestore(&process_lock,flags);
    if (parent_to_wake)
        (void)wait_queue_wake_all(&parent_to_wake->child_waiters);
    /* Outside process_lock: release any UDP sockets the process still owned
     * so the owner-bound handles can never outlive the process. */
    (void)net_socket_bridge_close_owner((uint32_t)(exited_pid & 0xffffffffULL));
    /* Outside process_lock: queue descriptor/mapping teardown for the
     * storage worker (non-blocking). */
    storage_process_exit(exited_pid,exited_generation);
    return 0;
}

int process_abort_new(struct process *process) {
    uint64_t flags;
    struct process *parent=0;
    struct process *parent_to_wake=0;
    struct process **parent_link=0;

    if (!process_pointer_valid(process))
        return -1;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state!=PROCESS_NEW || process->thread_count!=0 ||
        process->live_thread_count!=0 || process->creating_threads!=0 ||
        process->reaping_threads!=0 || process->lifetime_refs!=0 ||
        process->reap_claimed || process->first_child!=0 ||
        process_child_unlink_preflight_locked(process,&parent,
                                               &parent_link)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    if (ipc_process_revoke(process)<0 ||
        shmem_process_revoke(process)<0 ||
        vmm_space_destroy(&process->address_space)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    access_process_release(process);
    {
        process_id_t aborted_pid=process->pid;
        if (parent) {
            *parent_link=process->next_sibling;
            --parent->child_count;
            process_account_release_locked_void(parent,PROC_ACCT_CHILDREN,1);
            parent_to_wake=parent;
        }
        process_reset_locked(process);
        spin_unlock_irqrestore(&process_lock,flags);
        if (parent_to_wake)
            (void)wait_queue_wake_all(&parent_to_wake->child_waiters);
        (void)net_socket_bridge_close_owner(
            (uint32_t)(aborted_pid & 0xffffffffULL));
    }
    return 0;
}

int process_set_limits(struct process *process, uint64_t max_threads,
                       uint64_t max_children,
                       uint64_t max_address_space_pages) {
    if (!process_pointer_valid(process) || max_threads==0 || max_children==0 ||
        max_address_space_pages==0)
        return -1;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED ||
        process->thread_count>max_threads ||
        process->creating_threads>max_threads-process->thread_count ||
        process->child_count>max_children ||
        process->resident_pages>max_address_space_pages ||
        vmm_space_set_page_limit(&process->address_space,
                                  max_address_space_pages)!=0) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    process->max_threads=max_threads;
    process->max_children=max_children;
    process->max_address_space_pages=max_address_space_pages;
    if (proc_acct_set_limit(&process->accounting,PROC_ACCT_CHILDREN,
                            max_children)!=PROC_ACCT_OK ||
        proc_acct_set_limit(&process->accounting,PROC_ACCT_RESIDENT_PAGES,
                            max_address_space_pages)!=PROC_ACCT_OK) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_get_limits(const struct process *process, uint64_t *max_threads,
                       uint64_t *max_children,
                       uint64_t *max_address_space_pages) {
    if (!process_pointer_valid(process)) return -1;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -1;
    }
    if (max_threads) *max_threads=process->max_threads;
    if (max_children) *max_children=process->max_children;
    if (max_address_space_pages)
        *max_address_space_pages=process->max_address_space_pages;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Section G: process resource accounting                                     */
/* ------------------------------------------------------------------------- */

/* Charge under process_lock for internal callers that already hold it. The
 * core is lock-free, so this only adds the validation the public API does. */
static int process_account_charge_locked(struct process *process,
                                         enum proc_acct_kind kind,
                                         uint64_t amount) {
    int result=proc_acct_charge_user(&process->accounting,
                                     &user_accounting_table,process->uid,
                                     kind,amount);
    if (result==PROC_ACCT_ERR_LIMIT || result==PROC_ACCT_ERR_OVERFLOW)
        return -ZEROOS_EBUSY;
    if (result!=PROC_ACCT_OK)
        return -ZEROOS_EINVAL;
    return 0;
}

static int process_account_release_locked(struct process *process,
                                          enum proc_acct_kind kind,
                                          uint64_t amount) {
    int result=proc_acct_release_user(&process->accounting,
                                      &user_accounting_table,process->uid,
                                      kind,amount);
    if (result==PROC_ACCT_ERR_UNDERFLOW)
        return -ZEROOS_EINVAL;
    if (result!=PROC_ACCT_OK)
        return -ZEROOS_EINVAL;
    return 0;
}

int process_account_charge(struct process *process,
                           enum proc_acct_kind kind, uint64_t amount) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return -ZEROOS_EINVAL;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED || process->state==PROCESS_ZOMBIE) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_EINVAL;
    }
    int result=process_account_charge_locked(process,kind,amount);
    spin_unlock_irqrestore(&process_lock,flags);
    return result;
}

int process_account_release(struct process *process,
                            enum proc_acct_kind kind, uint64_t amount) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return -ZEROOS_EINVAL;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    /* A zombie's charges are still released during teardown; an unused slot
     * has no owner and is never a valid accounting target. */
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_EINVAL;
    }
    int result=process_account_release_locked(process,kind,amount);
    spin_unlock_irqrestore(&process_lock,flags);
    return result;
}

int process_account_charge_nolock(struct process *process,
                                  enum proc_acct_kind kind, uint64_t amount) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return -ZEROOS_EINVAL;
    int result=proc_acct_charge_user(&process->accounting,
                                     &user_accounting_table,process->uid,
                                     kind,amount);
    if (result==PROC_ACCT_ERR_LIMIT || result==PROC_ACCT_ERR_OVERFLOW)
        return -ZEROOS_EBUSY;
    if (result!=PROC_ACCT_OK)
        return -ZEROOS_EINVAL;
    return 0;
}

int process_account_release_nolock(struct process *process,
                                   enum proc_acct_kind kind, uint64_t amount) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return -ZEROOS_EINVAL;
    int result=proc_acct_release_user(&process->accounting,
                                      &user_accounting_table,process->uid,
                                      kind,amount);
    return result==PROC_ACCT_OK ? 0 : -ZEROOS_EINVAL;
}

void process_account_cpu_tick(struct process *process) {
    if (!process_pointer_valid(process))
        return;
    /* The core raises quota_exceeded itself when the CPU ceiling is reached;
     * the scheduling/trap path reads it to contain the process. */
    (void)proc_acct_charge_user(&process->accounting,
                                &user_accounting_table,process->uid,
                                PROC_ACCT_CPU_TICKS,1);
}

/* Process-locked variant for internal callers (e.g. teardown of IPC handles
 * while process_lock is held). */
static void process_account_release_locked_void(struct process *process,
                                                enum proc_acct_kind kind,
                                                uint64_t amount) {
    (void)process_account_release_locked(process,kind,amount);
}

/* Teardown: return every outstanding charge to the per-user aggregate before
 * the process slot is reset, so a user ceiling can never leak usage from a
 * process that exited without closing everything. Runs under process_lock
 * with the process's uid still valid. */
static void process_account_dispose_locked(struct process *process) {
    for (uint32_t kind=0; kind<PROC_ACCT_KIND_COUNT; ++kind) {
        uint64_t charge=proc_acct_get(&process->accounting,
                                      (enum proc_acct_kind)kind);
        if (charge)
            (void)proc_acct_release_user(&process->accounting,
                                         &user_accounting_table,
                                         process->uid,
                                         (enum proc_acct_kind)kind,charge);
    }
    proc_acct_init(&process->accounting);
}

uint64_t process_account_get(const struct process *process,
                             enum proc_acct_kind kind) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return 0;
    /* Lock-free read: the charge is a CAS-updated 64-bit word. */
    return proc_acct_get(&process->accounting,kind);
}

int process_account_set_limit(struct process *process,
                              enum proc_acct_kind kind, uint64_t limit) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return -ZEROOS_EINVAL;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_EINVAL;
    }
    int result=proc_acct_set_limit(&process->accounting,kind,limit);
    spin_unlock_irqrestore(&process_lock,flags);
    if (result==PROC_ACCT_ERR_LIMIT)
        return -ZEROOS_EBUSY;
    if (result!=PROC_ACCT_OK)
        return -ZEROOS_EINVAL;
    return 0;
}

uint64_t process_account_limit(const struct process *process,
                               enum proc_acct_kind kind) {
    if (!process_pointer_valid(process) || (int)kind<0 ||
        kind>=PROC_ACCT_KIND_COUNT)
        return 0;
    return proc_acct_limit(&process->accounting,kind);
}

uint64_t process_user_usage(uint32_t uid, enum proc_acct_kind kind) {
    return proc_acct_user_usage(&user_accounting_table,uid,kind);
}

int process_user_set_limit(uint32_t uid, enum proc_acct_kind kind,
                           uint64_t ceiling) {
    int result=proc_acct_user_set_limit(&user_accounting_table,uid,kind,
                                        ceiling);
    if (result==PROC_ACCT_ERR_LIMIT)
        return -ZEROOS_EBUSY;
    if (result!=PROC_ACCT_OK)
        return -ZEROOS_EINVAL;
    return 0;
}

uint64_t process_user_limit(uint32_t uid, enum proc_acct_kind kind) {
    return proc_acct_user_limit(&user_accounting_table,uid,kind);
}

/* Credential change (SETCRED): re-book this process's outstanding charges
 * from the old uid's per-user aggregate to the new one under process_lock,
 * then switch the identity. A refused migration (new user's ceiling) leaves
 * the credentials unchanged, so a user aggregate can never be orphaned and
 * every later release debits the uid the process actually belongs to. */
int process_set_credentials(struct process *process, uint32_t uid,
                            uint32_t gid) {
    if (!process_pointer_valid(process))
        return -ZEROOS_EINVAL;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_EINVAL;
    }
    if (process->uid==uid) {
        process->gid=gid;
        spin_unlock_irqrestore(&process_lock,flags);
        return 0;
    }
    int result=proc_acct_user_migrate(&process->accounting,
                                      &user_accounting_table,
                                      process->uid,uid);
    if (result!=PROC_ACCT_OK) {
        spin_unlock_irqrestore(&process_lock,flags);
        return result==PROC_ACCT_ERR_LIMIT ? -ZEROOS_EBUSY : -ZEROOS_EINVAL;
    }
    process->uid=uid;
    process->gid=gid;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_set_cpu_quota_preempt(struct process *process, uint64_t ticks) {
    if (!process_pointer_valid(process) || ticks==0)
        return -ZEROOS_EINVAL;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_EINVAL;
    }
    int result=proc_acct_set_limit(&process->accounting,
                                   PROC_ACCT_CPU_TICKS,ticks);
    spin_unlock_irqrestore(&process_lock,flags);
    if (result==PROC_ACCT_ERR_LIMIT)
        return -ZEROOS_EBUSY;
    return result==PROC_ACCT_OK ? 0 : -ZEROOS_EINVAL;
}

int process_quota_exceeded(const struct process *process) {
    if (!process_pointer_valid(process))
        return 0;
    return process->accounting.quota_exceeded ? 1 : 0;
}

int process_cpu_quota_reset(struct process *process) {
    if (!process_pointer_valid(process))
        return -ZEROOS_EINVAL;
    uint64_t flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED) {
        spin_unlock_irqrestore(&process_lock,flags);
        return -ZEROOS_EINVAL;
    }
    process->accounting.quota_exceeded=0;
    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}

int process_address_space_map_page(struct process *process,
                                   uint64_t virtual_address,
                                   uint64_t physical_address,
                                   uint64_t flags) {
    uint64_t irq_flags=spin_lock_irqsave(&process_lock);
    if (!process_pointer_valid(process) || process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED || process->state==PROCESS_ZOMBIE ||
        process->resident_pages!=
            vmm_space_mapped_pages(&process->address_space) ||
        process->resident_pages==~0ULL) {
        spin_unlock_irqrestore(&process_lock,irq_flags);
        return -1;
    }
    if (process_account_charge_locked(process,PROC_ACCT_RESIDENT_PAGES,1)!=0) {
        spin_unlock_irqrestore(&process_lock,irq_flags);
        return -1;
    }
    if (vmm_space_map_page(&process->address_space,virtual_address,
                           physical_address,flags)!=0) {
        process_account_release_locked_void(process,
                                            PROC_ACCT_RESIDENT_PAGES,1);
        spin_unlock_irqrestore(&process_lock,irq_flags);
        return -1;
    }
    ++process->resident_pages;
    spin_unlock_irqrestore(&process_lock,irq_flags);
    return 0;
}

int process_address_space_unmap_page(struct process *process,
                                     uint64_t virtual_address) {
    uint64_t irq_flags=spin_lock_irqsave(&process_lock);
    if (!process_pointer_valid(process) || process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED || process->state==PROCESS_ZOMBIE ||
        process->resident_pages==0 ||
        process->resident_pages!=
            vmm_space_mapped_pages(&process->address_space)) {
        spin_unlock_irqrestore(&process_lock,irq_flags);
        return -1;
    }
    if (vmm_space_unmap_page(&process->address_space,virtual_address)!=0) {
        spin_unlock_irqrestore(&process_lock,irq_flags);
        return -1;
    }
    --process->resident_pages;
    process_account_release_locked_void(process,PROC_ACCT_RESIDENT_PAGES,1);
    spin_unlock_irqrestore(&process_lock,irq_flags);
    return 0;
}

int process_address_space_unmap_range(struct process *process,
                                      uint64_t virtual_address,
                                      const uint64_t *physical_pages,
                                      uint64_t page_count) {
    uint64_t irq_flags;
    if (!process_pointer_valid(process) || !physical_pages || !page_count ||
        page_count>~0ULL/VMM_PAGE_SIZE ||
        virtual_address&(VMM_PAGE_SIZE-1ULL) ||
        virtual_address>~0ULL-page_count*VMM_PAGE_SIZE)
        return -1;
    irq_flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED || process->state==PROCESS_ZOMBIE ||
        page_count>process->max_address_space_pages ||
        process->resident_pages<page_count ||
        process->resident_pages!=
            vmm_space_mapped_pages(&process->address_space)) {
        spin_unlock_irqrestore(&process_lock,irq_flags);
        return -1;
    }

    /* A zero expected frame denotes a missing mapping, not a page that may
     * participate in an unmap transaction. Reject the entire request during
     * preflight so a later unmapped entry cannot make the loop partially
     * unmap earlier valid pages before returning an error. */
    for (uint64_t i=0; i<page_count; ++i) {
        if (physical_pages[i]==0 ||
            (physical_pages[i]&(VMM_PAGE_SIZE-1ULL)) ||
            vmm_space_translate(&process->address_space,
                                virtual_address+i*VMM_PAGE_SIZE)!=
                physical_pages[i]) {
            spin_unlock_irqrestore(&process_lock,irq_flags);
            return -1;
        }
    }
    for (uint64_t i=0; i<page_count; ++i)
        if (vmm_space_unmap_page(&process->address_space,
                                 virtual_address+i*VMM_PAGE_SIZE)!=0) {
            spin_unlock_irqrestore(&process_lock,irq_flags);
            return -1;
        }
    process->resident_pages-=page_count;
    process_account_release_locked_void(process,PROC_ACCT_RESIDENT_PAGES,
                                        page_count);
    spin_unlock_irqrestore(&process_lock,irq_flags);
    return 0;
}

uint64_t process_address_space_mapped_pages(const struct process *process) {
    if (!process_pointer_valid(process)) return 0;
    uint64_t irq_flags=spin_lock_irqsave(&process_lock);
    uint64_t count=0;
    if (process_lookup_locked(process->pid)==process &&
        process->state!=PROCESS_UNUSED)
        count=vmm_space_mapped_pages(&process->address_space);
    spin_unlock_irqrestore(&process_lock,irq_flags);
    return count;
}

int process_address_space_is_user_range(const struct process *process,
                                        uint64_t virtual_address,
                                        uint64_t length, uint64_t write) {
    if (!process_pointer_valid(process)) return 0;
    uint64_t irq_flags=spin_lock_irqsave(&process_lock);
    int valid=process_lookup_locked(process->pid)==process &&
              process->state!=PROCESS_UNUSED &&
              vmm_space_is_user_range(&process->address_space,
                                      virtual_address,length,write);
    spin_unlock_irqrestore(&process_lock,irq_flags);
    return valid;
}

/*
 * Copy through a process-owned mapping while process_lock excludes unmap,
 * remap, and address-space destruction. The previous syscall/exec helpers
 * validated a range, dropped process_lock, then translated and dereferenced
 * physical pages; another thread could unmap the page in that gap and let the
 * allocator reuse it while the kernel was copying.
 *
 * Callers bound their transfer sizes. Keep validation, translation, and the
 * byte transfer in one critical section so every physical page remains owned
 * by the same user mapping for the entire copy.
 */
static int process_address_space_copy(const struct process *process,
                                      uint64_t virtual_address,
                                      void *destination,
                                      const void *source,
                                      uint64_t length,
                                      uint64_t write_to_user) {
    uint64_t flags;
    uint64_t offset=0;
    int result=-1;

    if (!process_pointer_valid(process) ||
        (write_to_user ? !source : !destination))
        return -1;

    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)!=process ||
        process->state==PROCESS_UNUSED ||
        process->state==PROCESS_ZOMBIE)
        goto out;
    if (length==0) {
        result=0;
        goto out;
    }
    if (!vmm_space_is_user_range(&process->address_space,
                                 virtual_address,length,write_to_user))
        goto out;

    while (offset<length) {
        uint64_t address=virtual_address+offset;
        uint64_t physical=vmm_space_translate(&process->address_space,address);
        uint64_t within=VMM_PAGE_SIZE-(address&(VMM_PAGE_SIZE-1ULL));
        uint64_t count=length-offset<within ? length-offset : within;
        if (!physical)
            goto out;
        for (uint64_t i=0; i<count; ++i) {
            if (write_to_user)
                ((uint8_t *)(uintptr_t)(physical+i))[0]=
                    ((const uint8_t *)source)[offset+i];
            else
                ((uint8_t *)destination)[offset+i]=
                    ((const uint8_t *)(uintptr_t)(physical+i))[0];
        }
        offset+=count;
    }
    result=0;
out:
    spin_unlock_irqrestore(&process_lock,flags);
    return result;
}

int process_address_space_copy_from(const struct process *process,
                                    uint64_t source,
                                    void *destination,
                                    uint64_t length) {
    return process_address_space_copy(process,source,destination,0,length,0);
}

int process_address_space_copy_to(struct process *process,
                                  uint64_t destination,
                                  const void *source,
                                  uint64_t length) {
    return process_address_space_copy(process,destination,0,source,length,1);
}

uint64_t process_child_count(const struct process *process) {
    uint64_t flags;
    uint64_t count=0;
    if (!process_pointer_valid(process)) return 0;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)==process &&
        process->state!=PROCESS_UNUSED)
        count=process->child_count;
    spin_unlock_irqrestore(&process_lock,flags);
    return count;
}

uint64_t process_thread_count(const struct process *process) {
    uint64_t flags;
    uint64_t count=0;
    if (!process_pointer_valid(process)) return 0;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)==process &&
        process->state!=PROCESS_UNUSED)
        count=process->thread_count;
    spin_unlock_irqrestore(&process_lock,flags);
    return count;
}

uint64_t process_live_thread_count(const struct process *process) {
    uint64_t flags;
    uint64_t count=0;
    if (!process_pointer_valid(process)) return 0;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)==process &&
        process->state!=PROCESS_UNUSED)
        count=process->live_thread_count;
    spin_unlock_irqrestore(&process_lock,flags);
    return count;
}

int process_address_space_is_executable(const struct process *process,
                                        uint64_t virtual_address,
                                        uint64_t length) {
    uint64_t flags;
    int executable=0;
    if (!process_pointer_valid(process) || length==0)
        return 0;
    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(process->pid)==process &&
        process->state!=PROCESS_UNUSED && process->state!=PROCESS_ZOMBIE)
        executable=vmm_space_is_executable(&process->address_space,
                                           virtual_address,length);
    spin_unlock_irqrestore(&process_lock,flags);
    return executable;
}

int process_debug_child_chain_selftest(struct process *parent,
                                           struct process *child) {
    uint64_t flags;
    struct process *found_parent=0;
    struct process **link=0;
    struct process *saved_first;
    struct process *saved_next;
    uint64_t saved_count;
    int result=-1;

    if (!process_pointer_valid(parent) || !process_pointer_valid(child))
        return -1;

    flags=spin_lock_irqsave(&process_lock);
    if (process_lookup_locked(parent->pid)!=parent ||
        process_lookup_locked(child->pid)!=child ||
        child->parent!=parent)
        goto out;

    saved_first=parent->first_child;
    saved_next=child->next_sibling;
    saved_count=parent->child_count;

    if (process_child_unlink_preflight_locked(child,&found_parent,&link)!=0 ||
        found_parent!=parent || !link || *link!=child)
        goto out;

    /* An invalid head must be rejected before its fields are read. */
    parent->first_child=(struct process *)(uint64_t)1;
    if (process_child_unlink_preflight_locked(child,0,0)==0) {
        parent->first_child=saved_first;
        goto out;
    }
    parent->first_child=saved_first;

    /* A self-cycle must terminate at the fixed process-table walk bound. */
    child->next_sibling=child;
    if (process_child_unlink_preflight_locked(child,0,0)==0) {
        child->next_sibling=saved_next;
        goto out;
    }
    child->next_sibling=saved_next;

    /* Stored accounting must agree with the validated linked list. */
    parent->child_count=saved_count+1ULL;
    if (process_child_unlink_preflight_locked(child,0,0)==0) {
        parent->child_count=saved_count;
        goto out;
    }
    parent->child_count=saved_count;

    if (process_child_unlink_preflight_locked(child,&found_parent,&link)!=0 ||
        found_parent!=parent || !link || *link!=child)
        goto out;

    result=0;
out:
    spin_unlock_irqrestore(&process_lock,flags);
    return result;
}

int process_debug_validate(void) {
    uint64_t flags=spin_lock_irqsave(&process_lock);

    for (uint32_t i=0;i<ZEROOS_MAX_PROCESSES;++i) {
        struct process *process=&processes[i];
        uint32_t slot;
        uint32_t generation;

        if (process->state==PROCESS_UNUSED) {
            if (process->pid || process->parent || process->first_child ||
                process->next_sibling || process->child_count ||
                process->first_thread || process->thread_count ||
                process->live_thread_count || process->creating_threads ||
                process->reaping_threads || process->reap_claimed ||
                process->max_threads || process->max_children ||
                wait_queue_count(&process->child_waiters) ||
                process->max_address_space_pages || process->resident_pages ||
                !proc_acct_is_idle(&process->accounting) ||
                process->session_slot != -1 ||
                process->session_generation != 0 ||
                process->session_owner != 0 ||
                process->address_space.root ||
                process->address_space.root_physical ||
                process->address_space.mapped_pages ||
                process->address_space.max_pages) {
                spin_unlock_irqrestore(&process_lock,flags);
                return -1;
            }
            continue;
        }

        if (process_decode_id(process->pid,&slot,&generation)!=0 ||
            slot!=i || generation!=process->generation ||
            process_lookup_locked(process->pid)!=process) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -1;
        }

        if ((process->reap_claimed &&
             (process->state!=PROCESS_ZOMBIE || process->lifetime_refs!=0)) ||
            process->max_threads==0 || process->max_children==0 ||
            process->max_address_space_pages==0 ||
            process->thread_count>process->max_threads ||
            process->reaping_threads>process->max_threads ||
            process->child_count>process->max_children ||
            wait_queue_count(&process->child_waiters)>ZEROOS_MAX_TASKS ||
            process->resident_pages>process->max_address_space_pages ||
            !proc_acct_valid(&process->accounting) ||
            proc_acct_get(&process->accounting,PROC_ACCT_RESIDENT_PAGES)!=
                process->resident_pages ||
            !process->address_space.root ||
            process->address_space.max_pages!=
                process->max_address_space_pages ||
            process->address_space.mapped_pages!=process->resident_pages) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -1;
        }

        /* A zombie process may still own unreaped children.  Child
         * ownership is deliberately retained until each child has been
         * reaped, so a validator must not mistake that normal intermediate
         * lifetime state for corruption. process_reap() still requires the
         * list to be empty before destruction. */
        if (process->state==PROCESS_ZOMBIE &&
            (process->live_thread_count || process->creating_threads ||
             process->lifetime_refs)) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -1;
        }

        if (process->live_thread_count>process->thread_count) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -1;
        }

        if (process_child_link_locked(process,0,0,0,0,0,0)<0) {
            spin_unlock_irqrestore(&process_lock,flags);
            return -1;
        }
    }

    spin_unlock_irqrestore(&process_lock,flags);
    return 0;
}
