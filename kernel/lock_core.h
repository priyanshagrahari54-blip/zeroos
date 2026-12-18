#ifndef ZEROOS_LOCK_CORE_H
#define ZEROOS_LOCK_CORE_H
#include "types.h"

/*
 * ZEROOS kernel lock policy core (pure, host-testable).
 *
 * Every kernel lock is declared with a rank in enum lock_rank below and
 * initialised through spinlock_init_rank()/kmutex_init_rank(). Ranks increase
 * from the outermost lock down to the innermost leaf: a correct kernel only
 * ever acquires a lock of strictly higher rank than every lock it already
 * holds. The order below is derived from the actual acquire graph
 * (tools/lock_inventory.py computes it and fails on any inversion); the
 * per-file inventory, the observed nesting graph, the call sites behind every
 * edge and the atomic-ordering audit live in docs/ZEROOS_MASTER/LOCKING.md.
 *
 * The tracker is a small fixed array (no allocation, no libc, no floating
 * point). It records the lock stack per CPU so a rank inversion, a re-entrant
 * acquisition and an out-of-order release are detectable when they happen
 * (diagnostic builds) and faithfully reproduced in host tests.
 *
 * Two lock classes are tracked:
 *   - spinlocks/rwlocks: never held across a blocking operation. A task that
 *     blocks while holding one can never release it (single-CPU deadlock) and
 *     on SMP a peer spinning on it burns a CPU.
 *   - kmutexes: sleepable; a holder may block (storage I/O, another mutex) and
 *     may be held while waiting, which is why the two classes are distinct in
 *     the tracker.
 *
 * LOCK_RANK_INTERNAL marks infrastructure locks the tracker does not model:
 * the rwlock guard spinlock and the internal spinlock inside a kmutex or
 * kcompletion (they are taken and released inside a single primitive call and
 * never span caller code).
 */

/* Rank table. Lowest ranks are the outermost, blocking-capable locks; the
 * highest ranks are the tiny leaf spinlocks. Values are fixed: the audit
 * compares them and the boot self-test asserts strict monotonic ordering. */
enum lock_rank {
    LOCK_RANK_NONE = 0,
    /* Abstract rank of a generic kmutex's internal spinlock (ksync.c). Every
     * concrete kmutex is created with a rank at or above this value, so any
     * nesting observed from kmutex_lock()'s internal lock is checked against
     * the most conservative (outermost) mutex rank. */
    LOCK_RANK_MUTEX_TEMPLATE = 5,
    /* Layer 0: the outermost locks in the kernel. Each is a sleeping (kmutex)
     * lock or a spinlock that never nests another layer-0 lock. */
    LOCK_RANK_BLOCK_RESET = 10,       /* block.c reset_lock: global reset serializer */
    /* A driver's own recovery mutex is taken by the driver's reset entry
     * point, which the block layer calls while holding reset_lock. */
    LOCK_RANK_DRIVER_RECOVERY = 15,   /* ahci port->recovery, nvme c->reset_lock */
    LOCK_RANK_STORAGE_MOUNT = 20,     /* vfs_mount_lock */
    LOCK_RANK_STORAGE_NAMESPACE = 30, /* vfs_ns_lock, region_lock */
    LOCK_RANK_STORAGE_FILE = 40,      /* files[].pos_lock (open-file offset) */
    LOCK_RANK_EXEC_WORKSPACE = 44,    /* exec.c exec_workspace.lock */
    LOCK_RANK_ELF_WORKSPACE = 46,     /* elf.c elf_workspace.lock */
    LOCK_RANK_IPC = 50,               /* ipc_lock */
    LOCK_RANK_SHMEM = 55,             /* shmem_lock */
    /* Layer 1: storage locks acquired in this exact order
     * (docs/STORAGE.md section 6 is the normative narrative):
     *   inode->lock -> fs->lock -> pc_lock -> device->lock -> driver lock
     * The inode-before-fs edge is created through the superblock ops table
     * (vfs holds inode->lock and calls sb->ops->map_page/update_inode, which
     * enter zjfs with fs->lock), so it is a runtime-visible edge the static
     * call graph cannot see; the rank table states it explicitly. */
    LOCK_RANK_STORAGE_INODE = 60,     /* vfs slot->lock (struct kmutex inode->lock) */
    LOCK_RANK_STORAGE_FS = 70,        /* zjfs fs->lock */
    LOCK_RANK_STORAGE_VFS_REF = 75,   /* vfs_lock (spinlock, refcounts only) */
    LOCK_RANK_BLOCK_DEVICE = 78,      /* block.c device->lock */
    LOCK_RANK_BLOCK_CHANNEL = 80,     /* ahci port->lock, nvme q->lock */
    LOCK_RANK_RAMDISK = 82,           /* ramdisk disk->lock (ops->submit under device->lock) */
    LOCK_RANK_BLOCK_TABLE = 83,       /* block_table_lock */
    LOCK_RANK_PAGE_CACHE = 85,        /* pc_lock */
    LOCK_RANK_PROCESS = 90,           /* process_lock */
    LOCK_RANK_THREAD = 95,            /* thread_lock */
    LOCK_RANK_TLB = 98,               /* tlb_lock */
    /* Layer 2: scheduler waits. */
    LOCK_RANK_WAIT_QUEUE = 100,       /* wait_queue::lock */
    LOCK_RANK_TASK = 110,             /* task_lock */
    /* Layer 3 and 4: memory and the runqueue sit inside almost everything. */
    LOCK_RANK_RUNQUEUE = 120,         /* runqueue::lock */
    LOCK_RANK_MEMORY = 130,           /* memory_lock */
    /* Higher layers: scheduling-neutral device and leaf spinlocks. */
    LOCK_RANK_DEVICE = 140,           /* pci_lock, net_lock, bridge_lock, input_lock */
    LOCK_RANK_ACCESS = 145,           /* access_lock */
    LOCK_RANK_RANDOM = 148,           /* random_lock */
    LOCK_RANK_SERIAL = 170,           /* serial_lock (log output) */
    LOCK_RANK_LEAF = 180,             /* fb console_lock, present_lock, device_vector_lock */
    LOCK_RANK_TEST = 200,             /* boot self-test scratch locks */
    /* LOCK_RANK_INTERNAL marks infrastructure locks that are acquired and
     * released inside one primitive call (rwlock guard, the spinlock inside
     * a kmutex/kcompletion). The tracker skips them; the audit resolves them
     * as INTERNAL and does not require them to nest. */
    LOCK_RANK_INTERNAL = 253,
    LOCK_RANK_UNCLASSIFIED = 254,
    LOCK_RANK_MAX = 255
};

#define LOCK_TRACKER_DEPTH 24U
/* A task holding a spinlock across this many scheduler ticks (100 Hz PIT, so
 * 2 s) is reported by the deadlock watchdog. A spinlock is never legitimately
 * held across a block, so this only fires on a stalled or buggy holder. */
#define ZEROOS_LOCK_HOLD_TICK_LIMIT 200ULL

struct lock_tracker {
    const void *held[LOCK_TRACKER_DEPTH];
    uint16_t rank[LOCK_TRACKER_DEPTH];
    uint8_t sleepable[LOCK_TRACKER_DEPTH];
    uint32_t depth;
    uint32_t max_depth;
    uint64_t acquisitions;
    uint64_t violations;       /* rank inversions, re-entry, out-of-order release */
    uint64_t overflows;        /* depth beyond LOCK_TRACKER_DEPTH */
    uint64_t unmatched_release;
    uint64_t sleepable_held;   /* kmutexes currently held (for diagnostics) */
    uint64_t spin_held;        /* spinlocks currently held (for diagnostics) */
    uint64_t last_outer_rank;
    uint64_t last_inner_rank;
};

static inline void lock_tracker_init(struct lock_tracker *tracker) {
    if (!tracker)
        return;
    tracker->depth = 0;
    tracker->max_depth = 0;
    tracker->acquisitions = 0;
    tracker->violations = 0;
    tracker->overflows = 0;
    tracker->unmatched_release = 0;
    tracker->sleepable_held = 0;
    tracker->spin_held = 0;
    tracker->last_outer_rank = 0;
    tracker->last_inner_rank = 0;
    for (uint32_t i = 0; i < LOCK_TRACKER_DEPTH; ++i) {
        tracker->held[i] = 0;
        tracker->rank[i] = 0;
        tracker->sleepable[i] = 0;
    }
}

/* Strict ordering: the inner lock must be ranked strictly above the outer.
 * An unclassified lock is never ordered with respect to anything (fail
 * closed), which is why tools/lock_inventory.py fails on unclassified locks. */
static inline int lock_rank_allows(uint32_t outer_rank, uint32_t inner_rank) {
    if (outer_rank == LOCK_RANK_NONE)
        return inner_rank != LOCK_RANK_UNCLASSIFIED && inner_rank != 0;
    if (outer_rank == LOCK_RANK_UNCLASSIFIED || inner_rank == LOCK_RANK_UNCLASSIFIED)
        return 0;
    return inner_rank > outer_rank;
}

/* Acquire `lock` at `rank`. Returns 0 when the acquisition respects the rank
 * order, -1 when it inverts it or re-acquires a held lock, and -2 when the
 * tracker stack is full (a bound violation, still counted). */
static inline int lock_tracker_acquire(struct lock_tracker *tracker,
                                       const void *lock, uint32_t rank,
                                       int sleepable) {
    if (!tracker || !lock)
        return 0;
    ++tracker->acquisitions;
    int status = 0;
    if (tracker->depth) {
        uint32_t outer_rank = tracker->rank[tracker->depth - 1U];
        int recursive = 0;
        for (uint32_t i = 0; i < tracker->depth; ++i)
            if (tracker->held[i] == lock)
                recursive = 1;
        if (recursive || !lock_rank_allows(outer_rank, rank)) {
            ++tracker->violations;
            tracker->last_outer_rank = outer_rank;
            tracker->last_inner_rank = rank;
            status = -1;
        }
    } else if (!lock_rank_allows(LOCK_RANK_NONE, rank)) {
        ++tracker->violations;
        tracker->last_outer_rank = 0;
        tracker->last_inner_rank = rank;
        status = -1;
    }
    if (tracker->depth >= LOCK_TRACKER_DEPTH) {
        ++tracker->overflows;
        return -2;
    }
    tracker->held[tracker->depth] = lock;
    tracker->rank[tracker->depth] = (uint16_t)rank;
    tracker->sleepable[tracker->depth] = sleepable ? 1 : 0;
    ++tracker->depth;
    if (sleepable)
        ++tracker->sleepable_held;
    else
        ++tracker->spin_held;
    if (tracker->depth > tracker->max_depth)
        tracker->max_depth = tracker->depth;
    return status;
}

/* Release `lock`. Returns 0 when it was the top of the stack, -1 when an
 * inner lock is released out of order (the entry is still removed so the
 * tracker resynchronises), and -1 when the lock was not held at all. */
static inline int lock_tracker_release(struct lock_tracker *tracker,
                                       const void *lock) {
    if (!tracker || !lock)
        return 0;
    for (uint32_t i = tracker->depth; i > 0; --i) {
        if (tracker->held[i - 1U] != lock)
            continue;
        int out_of_order = (i != tracker->depth);
        uint16_t released_rank = tracker->rank[i - 1U];
        if (tracker->sleepable[i - 1U]) {
            if (tracker->sleepable_held)
                --tracker->sleepable_held;
        } else if (tracker->spin_held) {
            --tracker->spin_held;
        }
        for (uint32_t j = i - 1U; j + 1U < tracker->depth; ++j) {
            tracker->held[j] = tracker->held[j + 1U];
            tracker->rank[j] = tracker->rank[j + 1U];
            tracker->sleepable[j] = tracker->sleepable[j + 1U];
        }
        --tracker->depth;
        tracker->held[tracker->depth] = 0;
        tracker->rank[tracker->depth] = 0;
        tracker->sleepable[tracker->depth] = 0;
        if (out_of_order) {
            ++tracker->violations;
            tracker->last_outer_rank = tracker->depth
                ? tracker->rank[tracker->depth - 1U] : 0;
            tracker->last_inner_rank = released_rank;
            return -1;
        }
        return 0;
    }
    ++tracker->unmatched_release;
    return -1;
}

/* May the current context block (sleep)? A task that should be allowed to
 * block must hold no spinlock: a blocked spinlock owner never releases it.
 * Holding a kmutex while blocking is legal by design. */
static inline int lock_tracker_can_block(const struct lock_tracker *tracker) {
    return tracker ? tracker->spin_held == 0 : 0;
}

/* Number of spinlocks (not mutexes) currently held. */
static inline uint64_t lock_tracker_spin_held(const struct lock_tracker *tracker) {
    return tracker ? tracker->spin_held : 0;
}

/* Number of sleepable (kmutex) locks currently held. */
static inline uint64_t lock_tracker_sleepable_held(const struct lock_tracker *tracker) {
    return tracker ? tracker->sleepable_held : 0;
}

/* Sleep privilege by execution context: a task may block only in task
 * context, when it holds no spinlock, and never inside an interrupt or NMI
 * handler (interrupts are dispatched with interrupts disabled and NMIs cannot
 * disable interrupts at all; blocking there would deadlock or corrupt the
 * interrupted context). irq_depth > 0 means an IRQ/exception handler is
 * running; nmi_depth > 0 means an NMI handler is running. */
static inline int lock_context_may_block(const struct lock_tracker *tracker,
                                         uint32_t irq_depth, uint32_t nmi_depth) {
    if (nmi_depth != 0 || irq_depth != 0)
        return 0;
    return lock_tracker_can_block(tracker);
}

/* IRQ-safe locks are the ones a device interrupt handler may take. A handler
 * runs with interrupts disabled on its CPU, so it can only take a leaf
 * spinlock that no task-context path ever acquires while holding any lock of
 * IRQ rank or above (and never a kmutex/wait_queue, which may block). Every
 * spinlock in ZEROOS is acquired with spin_lock_irqsave/spin_unlock_irqrestore
 * so a task-context holder of the lock cannot be interrupted by the handler
 * that wants it on the same CPU; that is what makes the leaf spinlocks
 * IRQ-safe. */
#define LOCK_POLICY_IRQ_SAFE_SPINLOCKS 1

/* NMI / double-fault / machine-check handlers cannot take ANY lock: an NMI can
 * interrupt code that already holds any lock (including serial_lock), and
 * NMIs cannot be masked by spin_lock_irqsave, so an NMI handler that takes a
 * lock can self-deadlock on the interrupted holder with no way for that
 * holder to run and release. ZEROOS NMI handlers only use lock-free
 * primitives (per-CPU state reads, atomic writes, diagnostic ring buffers)
 * and never call into the lock tracker. */
#define LOCK_POLICY_NMI_TAKES_NO_LOCKS 1

#endif
