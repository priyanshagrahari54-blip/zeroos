#include "tlb.h"
#include "sync.h"
#include "cpu.h"
#ifdef ZEROOS_BOOT_CERTIFICATION
#include "memory.h"
#endif

#define TLB_REQUEST_INVALIDATE_PAGE 0U
#define TLB_REQUEST_FLUSH_ALL 1U
#ifdef ZEROOS_BOOT_CERTIFICATION
#define TLB_REQUEST_PROBE_READ 2U
#endif

struct tlb_request {
    volatile uint64_t sequence;
    volatile uint64_t virtual_address;
#ifdef ZEROOS_BOOT_CERTIFICATION
    volatile uint64_t expected_value;
    volatile uint64_t retained_physical;
#endif
    volatile uint64_t target_mask;
    volatile uint64_t acknowledged_mask;
#ifdef ZEROOS_BOOT_CERTIFICATION
    volatile uint32_t minimum_references;
    volatile uint32_t failure_flags;
#endif
    volatile uint8_t operation;
};

#ifdef ZEROOS_BOOT_CERTIFICATION
static uint64_t retention_check_virtual_address;
static uint64_t retention_check_physical_address;
static uint32_t retention_check_minimum_references;
static uint8_t retention_check_armed;
static uint8_t retention_check_completed;
static uint8_t retention_check_failed;
#endif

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
                                        uint8_t operation,
                                        uint64_t virtual_address
#ifdef ZEROOS_BOOT_CERTIFICATION
                                        , uint64_t expected_value,
                                        uint64_t retained_physical,
                                        uint32_t minimum_references
#endif
                                        ,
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
#ifdef ZEROOS_BOOT_CERTIFICATION
    request.expected_value=expected_value;
    request.retained_physical=retained_physical;
    request.minimum_references=minimum_references;
    request.failure_flags=0;
#endif
    request.operation=operation;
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
    /* Generous bounded budget (audit D-08): 100M pause iterations is
     * seconds-scale on any realistic CPU, so expiry means a target CPU
     * is genuinely stuck — which stays a hard poisoned failure below,
     * never a silent success. */
    for (uint64_t spins=0; spins<100000000ULL; ++spins) {
        uint64_t acknowledged=__atomic_load_n(&request.acknowledged_mask,
                                               __ATOMIC_ACQUIRE);
        if ((acknowledged&target_mask)==target_mask) {
            uint64_t flags=spin_lock_irqsave(&tlb_lock);
            int result=0;
            if (!request_busy || request.sequence!=expected_sequence) {
                result=-1;
            } else {
#ifdef ZEROOS_BOOT_CERTIFICATION
                uint32_t failures=__atomic_load_n(&request.failure_flags,
                                                   __ATOMIC_ACQUIRE);
#endif
                __atomic_store_n(&request.target_mask,0,__ATOMIC_RELEASE);
                request_busy=0;
                ++completed_shootdowns;
#ifdef ZEROOS_BOOT_CERTIFICATION
                result=failures ? -1 : 0;
#endif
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
    /* A missing acknowledgement is a hard failure, never a silent success. */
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
#ifdef ZEROOS_BOOT_CERTIFICATION
    retention_check_virtual_address=0;
    retention_check_physical_address=0;
    retention_check_minimum_references=0;
    retention_check_armed=0;
    retention_check_completed=0;
    retention_check_failed=0;
#endif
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
    /* Only refuse when a live request is actually waiting on this CPU
     * (audit D-22): shootdown publication snapshots online_mask under
     * this same lock, so if our bit is absent from target_mask no
     * in-flight waiter needs us — even while another request is busy.
     * The previous unconditional busy/poison refusal made an AP that
     * failed during bring-up unable to unregister before parking. */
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
        /* Retired/stale IPI (audit D-08): this CPU is no longer a target —
         * the shootdown already completed (or was claimed by a duplicate
         * delivery) before this IPI was taken. Nothing to flush; report
         * benign (1) so the interrupt handler does not panic on a late
         * IPI for a request that is already done. */
        return 1;

    uint64_t observed_sequence=__atomic_load_n(&request.sequence,
                                               __ATOMIC_ACQUIRE);
    if (observed_sequence==0)
        return -1;

    uint8_t operation=__atomic_load_n(&request.operation,__ATOMIC_ACQUIRE);
    if (operation==TLB_REQUEST_FLUSH_ALL) {
        flush_local();
#ifdef ZEROOS_BOOT_CERTIFICATION
    } else if (operation==TLB_REQUEST_PROBE_READ) {
        uint64_t observed=*(volatile uint64_t *)(uintptr_t)request.virtual_address;
        if (observed!=request.expected_value)
            __atomic_fetch_or(&request.failure_flags,1U,__ATOMIC_ACQ_REL);
#endif
    } else if (operation==TLB_REQUEST_INVALIDATE_PAGE) {
        invalidate_local(request.virtual_address);
    } else {
        return -1;
    }

#ifdef ZEROOS_BOOT_CERTIFICATION
    /* This assertion is intentionally inside the remote handler and before
     * its acknowledgement. The test proves the mapping reference remains live
     * until the CPU has executed INVLPG, not merely until the sender returns. */
    if (request.minimum_references!=0 &&
        memory_page_references(request.retained_physical)<
            request.minimum_references)
        __atomic_fetch_or(&request.failure_flags,2U,__ATOMIC_ACQ_REL);
#endif
    __atomic_fetch_or(&request.acknowledged_mask,1ULL<<cpu_id,
                      __ATOMIC_RELEASE);
    return 0;
}

int tlb_invalidate_page(uint64_t virtual_address) {
    uint64_t flags, targets, issued_sequence=0;
    uint32_t cpu_id;
    int started, result;
#ifdef ZEROOS_BOOT_CERTIFICATION
    uint64_t retained_physical=0;
    uint32_t minimum_references=0;
    uint8_t check_retained=0;
#endif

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
#ifdef ZEROOS_BOOT_CERTIFICATION
    if (retention_check_armed &&
        retention_check_virtual_address==virtual_address) {
        retained_physical=retention_check_physical_address;
        minimum_references=retention_check_minimum_references;
        retention_check_armed=0;
        check_retained=1;
    }
#endif
    invalidate_local(virtual_address);
#ifdef ZEROOS_BOOT_CERTIFICATION
    if (minimum_references!=0 && targets==0)
        started=-1;
    else
#endif
        started=request_remote_start_locked(targets,TLB_REQUEST_INVALIDATE_PAGE,
                                            virtual_address
#ifdef ZEROOS_BOOT_CERTIFICATION
                                            ,0,retained_physical,
                                            minimum_references
#endif
                                            ,
                                            &issued_sequence);
    spin_unlock_irqrestore(&tlb_lock,flags);

    result=(started==1) ? request_remote_wait(issued_sequence,targets)
                        : started;
#ifdef ZEROOS_BOOT_CERTIFICATION
    if (check_retained) {
        retention_check_completed=1;
        retention_check_failed=(uint8_t)(result!=0);
    }
#endif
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
    started=request_remote_start_locked(targets,TLB_REQUEST_FLUSH_ALL,0
#ifdef ZEROOS_BOOT_CERTIFICATION
                                        ,0,0,0
#endif
                                        ,
                                        &issued_sequence);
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

#ifdef ZEROOS_BOOT_CERTIFICATION
int tlb_self_test_probe_page(uint64_t virtual_address,
                             uint64_t expected_value) {
    uint64_t flags, targets, issued_sequence=0;
    uint32_t cpu_id;
    int started;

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
    if (!targets ||
        *(volatile uint64_t *)(uintptr_t)virtual_address!=expected_value) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    started=request_remote_start_locked(targets,TLB_REQUEST_PROBE_READ,
                                         virtual_address,expected_value,0,0,
                                         &issued_sequence);
    spin_unlock_irqrestore(&tlb_lock,flags);
    return (started==1) ? request_remote_wait(issued_sequence,targets)
                        : started;
}

int tlb_self_test_expect_retained(uint64_t virtual_address,
                                  uint64_t physical_address,
                                  uint32_t minimum_references) {
    if (!initialized || !canonical_address(virtual_address) ||
        (virtual_address&0xfffULL)!=0 ||
        (physical_address&0xfffULL)!=0 || minimum_references==0 ||
        !memory_page_is_allocated(physical_address) ||
        memory_page_references(physical_address)<minimum_references)
        return -1;

    uint64_t flags=spin_lock_irqsave(&tlb_lock);
    if (bit_count(online_mask)<2U || retention_check_armed ||
        retention_check_completed) {
        spin_unlock_irqrestore(&tlb_lock,flags);
        return -1;
    }
    retention_check_virtual_address=virtual_address;
    retention_check_physical_address=physical_address;
    retention_check_minimum_references=minimum_references;
    retention_check_failed=0;
    retention_check_completed=0;
    retention_check_armed=1;
    spin_unlock_irqrestore(&tlb_lock,flags);
    return 0;
}

int tlb_self_test_retention_result(void) {
    uint64_t flags=spin_lock_irqsave(&tlb_lock);
    int result=(retention_check_completed && !retention_check_armed &&
                !retention_check_failed) ? 0 : -1;
    retention_check_virtual_address=0;
    retention_check_physical_address=0;
    retention_check_minimum_references=0;
    retention_check_armed=0;
    retention_check_completed=0;
    retention_check_failed=0;
    spin_unlock_irqrestore(&tlb_lock,flags);
    return result;
}
#endif
