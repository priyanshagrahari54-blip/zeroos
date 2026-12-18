#include "deferred_reclaim.h"
#include "sync.h"
#include "cpu.h"
#include "lock_core.h"
#include "kstring.h"

extern void serial_write_public(const char *text);

/*
 * Kernel-wide deferred-reclamation queue (Section E).
 *
 * One IRQ-safe spinlock serializes the queue; callbacks are copied out with
 * deferred_take() and run with the lock dropped, because a release callback
 * may take filesystem/page-cache/memory locks and must never run under
 * reclaim_lock. The grace period is driven by quiescent-state reports from the
 * scheduler tick (task_scheduler_tick() -> deferred_reclaim_quiescent(cpu)),
 * CPU online, and CPU park/offline.
 */
static struct deferred_queue reclaim_queue;
static struct spinlock reclaim_lock;
static int reclaim_ready;

static void reclaim_lock_init(void) {
    if (reclaim_ready)
        return;
    spinlock_init_rank(&reclaim_lock, LOCK_RANK_INTERNAL);
    deferred_queue_init(&reclaim_queue, 1);
    reclaim_ready=1;
}

void deferred_reclaim_init(void) {
    uint64_t flags;
    reclaim_lock_init();
    flags=spin_lock_irqsave(&reclaim_lock);
    deferred_queue_init(&reclaim_queue, 1);
    for (uint32_t cpu=0; cpu<ZEROOS_MAX_CPUS; ++cpu) {
        if (cpu_local_for_id(cpu) &&
            __atomic_load_n(&cpu_local_for_id(cpu)->online,__ATOMIC_ACQUIRE))
            (void)deferred_cpu_online(&reclaim_queue,cpu);
    }
    spin_unlock_irqrestore(&reclaim_lock,flags);
}

int deferred_reclaim_enqueue(void *object, deferred_fn callback, void *context) {
    uint64_t flags;
    int rc;
    if (!object || !callback)
        return -1;
    reclaim_lock_init();
    flags=spin_lock_irqsave(&reclaim_lock);
    rc=deferred_enqueue(&reclaim_queue,object,callback,context,0);
    spin_unlock_irqrestore(&reclaim_lock,flags);
    return rc;
}

uint32_t deferred_reclaim_cancel_all(void) {
    uint64_t flags;
    uint32_t retired=0;
    reclaim_lock_init();
    flags=spin_lock_irqsave(&reclaim_lock);
    for (uint32_t i=0; i<ZEROOS_DEFERRED_MAX_ITEMS; ++i) {
        struct deferred_item *item=&reclaim_queue.items[i];
        if (item->state!=DEFERRED_QUEUED && item->state!=DEFERRED_READY)
            continue;
        if (deferred_cancel(&reclaim_queue,item->object)==0)
            ++retired;
    }
    (void)deferred_drain(&reclaim_queue,0,1);
    spin_unlock_irqrestore(&reclaim_lock,flags);
    return retired;
}

void deferred_reclaim_quiescent(uint32_t cpu) {
    uint64_t flags;
    if (!reclaim_ready || cpu>=ZEROOS_MAX_CPUS)
        return;
    flags=spin_lock_irqsave(&reclaim_lock);
    deferred_cpu_quiescent(&reclaim_queue,cpu);
    spin_unlock_irqrestore(&reclaim_lock,flags);
}

/* Run up to `budget` ready callbacks with the queue lock dropped around each
 * callback. Returns the number run. */
uint32_t deferred_reclaim_drain(uint32_t budget) {
    uint32_t ran=0;
    if (!reclaim_ready)
        return 0;
    while (ran<budget) {
        struct deferred_take take;
        uint64_t flags=spin_lock_irqsave(&reclaim_lock);
        int rc=deferred_take(&reclaim_queue,&take);
        spin_unlock_irqrestore(&reclaim_lock,flags);
        if (rc!=0)
            break;
        take.callback(take.object,take.context);
        flags=spin_lock_irqsave(&reclaim_lock);
        deferred_take_complete(&reclaim_queue,take.slot,1);
        spin_unlock_irqrestore(&reclaim_lock,flags);
        ++ran;
    }
    return ran;
}

uint32_t deferred_reclaim_shutdown(int cancel_pending) {
    uint64_t flags;
    uint32_t pending;
    if (!reclaim_ready)
        return 0;
    if (cancel_pending) {
        flags=spin_lock_irqsave(&reclaim_lock);
        pending=deferred_drain(&reclaim_queue,0,1);
        spin_unlock_irqrestore(&reclaim_lock,flags);
        return pending;
    }
    /* Run everything: refuse new enqueues, expedite the grace period so every
     * queued item is runnable, then drain with the lock dropped so callbacks
     * may take subsystem locks. */
    flags=spin_lock_irqsave(&reclaim_lock);
    deferred_begin_shutdown(&reclaim_queue);
    deferred_expedite(&reclaim_queue);
    pending=0;
    for (uint32_t i=0; i<ZEROOS_DEFERRED_MAX_ITEMS; ++i)
        if (reclaim_queue.items[i].state!=DEFERRED_FREE)
            ++pending;
    spin_unlock_irqrestore(&reclaim_lock,flags);
    if (pending)
        pending-=deferred_reclaim_drain(pending);
    return pending;
}

uint32_t deferred_reclaim_pending(void) {
    uint64_t flags;
    uint32_t pending=0;
    if (!reclaim_ready)
        return 0;
    flags=spin_lock_irqsave(&reclaim_lock);
    for (uint32_t i=0; i<ZEROOS_DEFERRED_MAX_ITEMS; ++i)
        if (reclaim_queue.items[i].state!=DEFERRED_FREE)
            ++pending;
    spin_unlock_irqrestore(&reclaim_lock,flags);
    return pending;
}

/* Boot self-test: exercise the pure queue end to end with a scratch item. */
static uint32_t reclaim_selftest_ran;
static void reclaim_selftest_callback(void *object, void *context) {
    (void)object;
    (void)context;
    ++reclaim_selftest_ran;
}

int deferred_reclaim_self_test(void) {
    struct deferred_queue queue;
    static uint64_t marker;
    deferred_queue_init(&queue,1);
    reclaim_selftest_ran=0;
    if (deferred_enqueue(&queue,&marker,reclaim_selftest_callback,0,0)!=0)
        return -1;
    if (deferred_ready_count(&queue)!=0)
        return -2;
    deferred_cpu_quiescent(&queue,0);
    if (deferred_run(&queue,4)!=1 || reclaim_selftest_ran!=1)
        return -3;
    if (deferred_debug_validate(&queue)!=0)
        return -4;
    /* Cancellation and teardown drain. */
    reclaim_selftest_ran=0;
    if (deferred_enqueue(&queue,&marker,reclaim_selftest_callback,0,0)!=0)
        return -5;
    if (deferred_cancel(&queue,&marker)!=0)
        return -6;
    if (deferred_drain(&queue,4,1)!=0 || reclaim_selftest_ran!=0)
        return -7;
    return 0;
}
