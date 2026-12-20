#include "tlb.h"
#include "sync.h"
#include "cpu.h"

struct tlb_request {
    volatile uint64_t sequence;
    volatile uint64_t virtual_address;
    volatile uint64_t target_mask;
    volatile uint64_t acknowledged_mask;
    volatile uint8_t flush_all;
};

static struct spinlock tlb_lock;
static struct tlb_request request;
static tlb_ipi_sender_t ipi_sender;
static uint64_t online_mask;
static uint64_t sequence;
static uint64_t completed_shootdowns;
static uint8_t request_busy;
static uint8_t request_poisoned;
static uint8_t initialized;

static int canonical_address(uint64_t address) {
    uint64_t sign=(address>>47)&1ULL;
    uint64_t upper=address>>48;
    return sign ? upper==0xffffULL : upper==0;
}

static inline void invalidate_local(uint64_t virtual_address) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
}

static inline void flush_local(void) {
    uint64_t cr3;
    /* Read and reload CR3 with interrupts disabled: if the task were
     * preempted between the two moves it could reload a CR3 sampled for a
     * different task (or on a different CPU after migration). popfq
     * restores the caller's interrupt state. */
    __asm__ volatile("pushfq\n\t"
                     "cli\n\t"
                     "mov %%cr3,%0\n\t"
                     "mov %0,%%cr3\n\t"
                     "popfq"
                     : "=&r"(cr3) : : "memory", "cc");
}

static inline void relax_local(void) {
    __asm__ volatile("pause" : : : "memory");
}

static uint32_t bit_count(uint64_t value) {
    uint32_t count=0;
    while (value) {
        value&=value-1ULL;
        ++count;
    }
    return count;
}

/* The request mailbox is shared by every CPU. The spinlock protects only
 * publication and state transitions; no CPU waits for a remote IPI while
 * holding it. */
static int request_slot_lock(uint64_t *flags_out) {
    if (!flags_out)
        return -1;
    for (uint64_t spins=0; spins<1000000ULL; ++spins) {
        uint64_t flags=spin_lock_irqsave(&tlb_lock);
        if (request_poisoned) {
            spin_unlock_irqrestore(&tlb_lock,flags);
            return -1;
        }
        if (!request_busy) {
            *flags_out=flags; /* caller owns tlb_lock */
            return 0;
        }
        spin_unlock_irqrestore(&tlb_lock,flags);
        /* If the caller entered with IF clear, do not spin: a remote handler
         * or an interrupt-dependent owner must never be starved by a waiter. */
        if (!(flags&(1ULL<<9)))
            return -1;
        relax_local();
    }
    return -1;
}

/* Caller owns tlb_lock with interrupts disabled. Publish one immutable
 * request and dispatch its IPI; do not wait for acknowledgements here.
 * Returns 0 for no targets, 1 for an active request, -1 on failure. */
static int request_remote_start_locked(uint64_t target_mask,
                                        uint8_t flush_all,
                                        uint64_t virtual_address,
                                        uint64_t *sequence_out) {
    uint64_t next_sequence;

    if (sequence_out)
        *sequence_out=0;
    if (!target_mask)
        return 0;
    if (!sequence_out || !ipi_sender || request_busy || request_poisoned)
        return -1;

    next_sequence=sequence+1ULL;
    if (next_sequence==0)
        return -1;
    sequence=next_sequence;
    request_busy=1;
    request.sequence=next_sequence;
    request.virtual_address=virtual_address;
    request.flush_all=flush_all;
    request.acknowledged_mask=0;
    __atomic_store_n(&request.target_mask,target_mask,__ATOMIC_RELEASE);

    if (ipi_sender(target_mask,ZEROOS_TLB_SHOOTDOWN_VECTOR)!=0) {
        /* The sender may have dispatched to only part of the target set.
         * Keep the published mailbox immutable; never reuse it while a late
         * IPI could still be in flight. */
        request_poisoned=1;
        return -1;
    }
    *sequence_out=next_sequence;
    return 1;
}

/* Wait with no global TLB lock held. A timeout poisons the mailbox rather
 * than clearing it: a late IPI must not acknowledge a newer request. */
static int request_remote_wait(uint64_t expected_sequence,
                               uint64_t target_mask) {
    for (uint64_t spins=0; spins<1000000ULL; ++spins) {
        uint64_t acknowledged=__atomic_load_n(&request.acknowledged_mask,
                                               __ATOMIC_ACQUIRE);
        if ((acknowledged&target_mask)==target_mask) {
            uint64_t flags=spin_lock_irqsave(&tlb_lock);
            int result=0;
            if (!request_busy || request.sequence!=expected_sequence) {
                result=-1;
            } else {
                __atomic_store_n(&request.target_mask,0,__ATOMIC_RELEASE);
                request_busy=0;
                ++completed_shootdowns;
            }
            spin_unlock_irqrestore(&tlb_lock,flags);
            return result;
        }
        relax_local();
    }

    {
        uint64_t flags=spin_lock_irqsave(&tlb_lock);
        if (request_busy && request.sequence==expected_sequence)
            request_poisoned=1;
        spin_unlock_irqrestore(&tlb_lock,flags);
    }
    return -1;
}

int tlb_init(void) {
    if (initialized)
        return 0;
    spinlock_init_rank(&tlb_lock,LOCK_RANK_TLB);
    request=(struct tlb_request){0};
    ipi_sender=0;
    online_mask=1ULL;
    sequence=0;
    completed_shootdowns=0;
    request_busy=0;
    request_poisoned=0;
    initialized=1;
    return 0;
}

int tlb_set_current_cpu(uint32_t cpu_id) {
    if (!initialized || cpu_id>=ZEROOS_TLB_MAX_CPUS ||
        cpu_current_id()!=cpu_id || !(online_mask&(1ULL<<cpu_id)))
        return -1;
    return 0;
}

int tlb_register_cpu(uint32_t cpu_id) {
    if (!initialized || cpu_id>=ZEROOS_TLB_MAX_CPUS)
        return -1;
    uint64_t flags=spin_lock_irqsave(&tlb_lock);
    if (request_busy || request_poisoned) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    if ((online_mask&(1ULL<<cpu_id))!=0) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return 0;
    }
    if (!ipi_sender) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    online_mask|=1ULL<<cpu_id;
    spin_unlock_irqrestore(&tlb_lock,flags);
    return 0;
}

int tlb_unregister_cpu(uint32_t cpu_id) {
    if (!initialized || cpu_id==0 || cpu_id>=ZEROOS_TLB_MAX_CPUS)
        return -1;
    uint64_t flags=spin_lock_irqsave(&tlb_lock);
    if (request_busy || request_poisoned) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    if (!(online_mask&(1ULL<<cpu_id)) || cpu_current_id()==cpu_id) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    online_mask&=~(1ULL<<cpu_id);
    spin_unlock_irqrestore(&tlb_lock,flags);
    return 0;
}

int tlb_unregister_current_cpu(uint32_t cpu_id) {
    if (!initialized || cpu_id==0 || cpu_id>=ZEROOS_TLB_MAX_CPUS ||
        cpu_current_id()!=cpu_id)
        return -1;
    uint64_t flags=spin_lock_irqsave(&tlb_lock);
    if (request_busy || request_poisoned) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    if (!(online_mask&(1ULL<<cpu_id)) ||
        (__atomic_load_n(&request.target_mask,__ATOMIC_ACQUIRE) &
         (1ULL<<cpu_id))) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    online_mask&=~(1ULL<<cpu_id);
    spin_unlock_irqrestore(&tlb_lock,flags);
    return 0;
}

int tlb_install_ipi_sender(tlb_ipi_sender_t sender) {
    if (!initialized || (!sender && bit_count(online_mask)>1U))
        return -1;
    uint64_t flags=spin_lock_irqsave(&tlb_lock);
    if (request_busy || request_poisoned) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    ipi_sender=sender;
    spin_unlock_irqrestore(&tlb_lock,flags);
    return 0;
}

int tlb_handle_ipi(uint32_t cpu_id) {
    if (!initialized || cpu_id>=ZEROOS_TLB_MAX_CPUS ||
        !(online_mask&(1ULL<<cpu_id)))
        return -1;
    uint64_t target=__atomic_load_n(&request.target_mask,__ATOMIC_ACQUIRE);
    if (!(target&(1ULL<<cpu_id)))
        return -1;

    uint64_t observed_sequence=__atomic_load_n(&request.sequence,
                                               __ATOMIC_ACQUIRE);
    if (observed_sequence==0)
        return -1;
    if (request.flush_all)
        flush_local();
    else
        invalidate_local(request.virtual_address);
    __atomic_fetch_or(&request.acknowledged_mask,1ULL<<cpu_id,
                      __ATOMIC_RELEASE);
    return 0;
}

int tlb_invalidate_page(uint64_t virtual_address) {
    uint64_t flags, targets, issued_sequence=0;
    uint32_t cpu_id;
    int started, result;

    if (!initialized || !canonical_address(virtual_address) ||
        (virtual_address&0xfffULL)!=0)
        return -1;
    if (request_slot_lock(&flags)!=0)
        return -1;

    cpu_id=cpu_current_id();
    if (cpu_id>=ZEROOS_TLB_MAX_CPUS ||
        !(online_mask&(1ULL<<cpu_id))) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }

    targets=online_mask&~(1ULL<<cpu_id);
    invalidate_local(virtual_address);
    started=request_remote_start_locked(targets,0,virtual_address,
                                         &issued_sequence);
    spin_unlock_irqrestore(&tlb_lock,flags);

    result=(started==1) ? request_remote_wait(issued_sequence,targets)
                        : started;
    return result;
}

int tlb_flush_all(void) {
    uint64_t flags, targets, issued_sequence=0;
    uint32_t cpu_id;
    int started;

    if (!initialized || request_slot_lock(&flags)!=0)
        return -1;

    cpu_id=cpu_current_id();
    if (cpu_id>=ZEROOS_TLB_MAX_CPUS ||
        !(online_mask&(1ULL<<cpu_id))) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }

    targets=online_mask&~(1ULL<<cpu_id);
    flush_local();
    started=request_remote_start_locked(targets,1,0,&issued_sequence);
    spin_unlock_irqrestore(&tlb_lock,flags);

    return (started==1) ? request_remote_wait(issued_sequence,targets)
                        : started;
}

uint32_t tlb_online_count(void) {
    return initialized ? bit_count(online_mask) : 0;
}

int tlb_cpu_is_online(uint32_t cpu_id) {
    return initialized && cpu_id<ZEROOS_TLB_MAX_CPUS &&
           (online_mask&(1ULL<<cpu_id))!=0;
}

uint64_t tlb_shootdown_sequence(void) {
    return initialized ? sequence : 0;
}

int tlb_debug_validate(void) {
    uint32_t cpu_id=cpu_current_id();
    if (!initialized || online_mask==0 || cpu_id>=ZEROOS_TLB_MAX_CPUS ||
        !(online_mask&(1ULL<<cpu_id)) ||
        bit_count(online_mask)>ZEROOS_TLB_MAX_CPUS)
        return -1;
    if (bit_count(online_mask)>1U && !ipi_sender)
        return -1;
    return 0;
}
