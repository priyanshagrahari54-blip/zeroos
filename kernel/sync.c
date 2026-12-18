#include "sync.h"
#include "lock_core.h"

extern void serial_write_public(const char *text);
extern void serial_write_u64(uint64_t value);

/*
 * Diagnostic lock-order tracker (Section D of the remaining-gap inventory).
 *
 * The tracker is a bounded per-context stack (kernel/lock_core.h). sync.c
 * keeps one bootstrap tracker per CPU for pre-scheduler contexts (early boot,
 * AP startup before its idle task is dispatched); task.c binds each task's own
 * tracker at the context switch, so a lock stack follows the task across
 * preemption and a preempting task cannot see the preempted task's held locks.
 *
 * The hot path is two stores per lock event and is compiled in
 * unconditionally. Violation reporting is enabled by spinlock_set_diagnostics:
 * the kernel turns it on in diagnostic builds before the boot self-test, and
 * host tests drive it directly. A violation is reported once per site with a
 * lock-free serial writer (there is no serial lock, so a report can never
 * recurse into the tracker) and tracking continues: a diagnostic must never
 * turn a recoverable ordering bug into a hang.
 */
/* Per-CPU bootstrap trackers, used before a task has been bound to the CPU
 * (early boot on the BSP, AP startup before its idle task is dispatched).
 * ZEROOS_MAX_CPUS is defined in cpu.h; the fixed bound here matches it and a
 * CPU id outside the array falls back to slot 0. */
#define LOCK_TRACKER_CPU_SLOTS 64U
static struct lock_tracker lock_tracker_boot[LOCK_TRACKER_CPU_SLOTS]
    __attribute__((aligned(64)));
#ifndef ZEROOS_HOST_TEST
extern uint32_t cpu_current_id(void);
static inline uint32_t lock_tracker_cpu_slot(void) {
    uint32_t cpu = cpu_current_id();
    return cpu < LOCK_TRACKER_CPU_SLOTS ? cpu : 0U;
}
#else
static inline uint32_t lock_tracker_cpu_slot(void) { return 0U; }
#endif

static struct lock_tracker *lock_tracker_bound[LOCK_TRACKER_CPU_SLOTS];

static inline struct lock_tracker *lock_tracker_active_get(void) {
    uint32_t slot = lock_tracker_cpu_slot();
    struct lock_tracker *tracker = lock_tracker_bound[slot];
    return tracker ? tracker : &lock_tracker_boot[slot];
}
#define lock_tracker_active (lock_tracker_active_get())
static int lock_diagnostics_enabled;
static uint64_t lock_report_count;
static uint64_t lock_report_last_outer;
static uint64_t lock_report_last_inner;
static uint64_t lock_metrics_contentions;
static uint64_t lock_metrics_slow_locks;
static uint64_t lock_metrics_stalls;
static uint64_t lock_metrics_reports;

#define LOCK_REPORT_LIMIT 32U
#define LOCK_SPIN_WATCHDOG_PAUSE_LIMIT (1ULL << 24)

#ifndef ZEROOS_HOST_TEST
static inline void lock_report_outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t lock_report_inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/* Lock-free serial output for diagnostics: writing a violation report while
 * the tracker is mid-update must not acquire serial_lock (that would recurse
 * into the tracker and can deadlock against the interrupted holder). */
static void lock_report_write(const char *text) {
    if (!text)
        return;
    for (; *text; ++text) {
        uint64_t spin = 0;
        while ((lock_report_inb(0x3F8 + 5) & 0x20) == 0) {
            if (++spin > 2000000ULL)
                break;
        }
        if (*text == '\n')
            lock_report_outb(0x3F8, '\r');
        lock_report_outb(0x3F8, (uint8_t)*text);
    }
}

static void lock_report_write_u64(uint64_t value) {
    char buffer[21];
    int pos = 20;
    buffer[pos] = '\0';
    if (value == 0) {
        lock_report_write("0");
        return;
    }
    while (value > 0 && pos > 0) {
        buffer[--pos] = (char)('0' + (value % 10));
        value /= 10;
    }
    lock_report_write(&buffer[pos]);
}
#else
/* Host builds compile this file with -DZEROOS_HOST_TEST; port I/O is
 * illegal in Ring 3, so the report is counted but not emitted. */
static void lock_report_write(const char *text) { (void)text; }
static void lock_report_write_u64(uint64_t value) { (void)value; }
#endif

void spinlock_set_diagnostics(int enabled) {
    lock_diagnostics_enabled = enabled ? 1 : 0;
    if (enabled)
        lock_tracker_init(lock_tracker_active_get());
}

int spinlock_diagnostics_active(void) {
    return lock_diagnostics_enabled;
}

/* Bind the tracker of the context that is now running. Called by task.c at
 * each context switch; host tests and early boot use the fallback tracker. */
void spinlock_bind_tracker(struct lock_tracker *tracker) {
    lock_tracker_bound[lock_tracker_cpu_slot()] = tracker;
}

struct lock_tracker *spinlock_active_tracker(void) {
    return lock_tracker_active_get();
}

void spinlock_order_report(const char *message, uint32_t outer_rank,
                           uint32_t inner_rank) {
    ++lock_report_count;
    lock_report_last_outer = outer_rank;
    lock_report_last_inner = inner_rank;
    if (lock_metrics_reports < LOCK_REPORT_LIMIT) {
        ++lock_metrics_reports;
        lock_report_write("ZEROOS LOCK ORDER VIOLATION: ");
        lock_report_write(message ? message : "rank inversion");
        lock_report_write(" (outer_rank=");
        lock_report_write_u64(outer_rank);
        lock_report_write(" inner_rank=");
        lock_report_write_u64(inner_rank);
        lock_report_write(").\n");
    }
}

uint64_t spinlock_order_report_count(void) {
    return lock_report_count;
}

uint64_t spinlock_order_last_outer_rank(void) {
    return lock_report_last_outer;
}

uint64_t spinlock_order_last_inner_rank(void) {
    return lock_report_last_inner;
}

uint32_t spinlock_tracker_depth(void) {
    return lock_tracker_active->depth;
}

uint64_t spinlock_tracker_violations(void) {
    return lock_tracker_active->violations;
}

uint64_t spinlock_tracker_acquisitions(void) {
    return lock_tracker_active->acquisitions;
}

uint32_t spinlock_tracker_max_depth(void) {
    return lock_tracker_active->max_depth;
}

uint64_t spinlock_tracker_spin_held(void) {
    return lock_tracker_active->spin_held;
}

uint64_t spinlock_tracker_sleepable_held(void) {
    return lock_tracker_active->sleepable_held;
}

uint32_t spinlock_rank_of(const struct spinlock *lock) {
    return lock ? (uint32_t)lock->rank : 0;
}

/* Lock contention metrics (Section D: "Add lock contention metrics").
 * Per-lock contention is already counted in struct spinlock::contention;
 * these aggregate counters expose the tracker's view of the whole system for
 * diagnostics and tests. A contention event is one failed try-lock; a slow
 * lock is an acquisition preceded by a busy-wait on the same lock. */
void spinlock_contention_note(void) {
    __atomic_fetch_add(&lock_metrics_contentions, 1, __ATOMIC_RELAXED);
}

void spinlock_slow_note(void) {
    __atomic_fetch_add(&lock_metrics_slow_locks, 1, __ATOMIC_RELAXED);
}

void spinlock_metrics(struct lock_metrics_snapshot *out) {
    if (!out)
        return;
    out->acquisitions = lock_tracker_active->acquisitions;
    out->contentions = __atomic_load_n(&lock_metrics_contentions, __ATOMIC_RELAXED);
    out->violations = lock_tracker_active->violations;
    out->overflows = lock_tracker_active->overflows;
    out->stall_reports = __atomic_load_n(&lock_metrics_stalls, __ATOMIC_RELAXED);
    out->max_depth = lock_tracker_active->max_depth;
    out->spin_held = lock_tracker_active->spin_held;
    out->sleepable_held = lock_tracker_active->sleepable_held;
}

uint64_t spinlock_metrics_contentions(void) {
    return __atomic_load_n(&lock_metrics_contentions, __ATOMIC_RELAXED);
}

uint64_t spinlock_metrics_slow_locks(void) {
    return __atomic_load_n(&lock_metrics_slow_locks, __ATOMIC_RELAXED);
}

uint64_t spinlock_metrics_stall_reports(void) {
    return __atomic_load_n(&lock_metrics_stalls, __ATOMIC_RELAXED);
}

/* Record one acquisition. sleepable selects spinlock vs kmutex policy;
 * internal infrastructure locks (LOCK_RANK_INTERNAL: rwlock guard, the
 * spinlock inside a kmutex/kcompletion) are skipped because they are never
 * nested in a way the rank table needs to model. */
void spinlock_track_acquire(const struct spinlock *lock, int sleepable) {
    if (!lock_diagnostics_enabled || !lock || lock->rank == LOCK_RANK_INTERNAL)
        return;
    int rc = lock_tracker_acquire(lock_tracker_active_get(), lock, lock->rank,
                                  sleepable);
    if (rc == -1)
        spinlock_order_report("rank inversion or recursive acquisition",
                              (uint32_t)lock_tracker_active->last_outer_rank,
                              (uint32_t)lock_tracker_active->last_inner_rank);
    else if (rc == -2)
        spinlock_order_report("lock tracker depth bound exceeded",
                              lock->rank, 0);
}

void spinlock_track_release(const struct spinlock *lock) {
    if (!lock_diagnostics_enabled || !lock || lock->rank == LOCK_RANK_INTERNAL)
        return;
    int rc = lock_tracker_release(lock_tracker_active_get(), lock);
    if (rc == -1)
        spinlock_order_report("out-of-order or unmatched release",
                              (uint32_t)lock_tracker_active->last_outer_rank,
                              (uint32_t)lock_tracker_active->last_inner_rank);
}

void kmutex_track_acquire(const void *mutex, uint32_t rank) {
    if (!lock_diagnostics_enabled || !mutex)
        return;
    int rc = lock_tracker_acquire(lock_tracker_active_get(), mutex, rank, 1);
    if (rc == -1)
        spinlock_order_report("kmutex rank inversion or recursive acquisition",
                              (uint32_t)lock_tracker_active->last_outer_rank,
                              (uint32_t)lock_tracker_active->last_inner_rank);
    else if (rc == -2)
        spinlock_order_report("lock tracker depth bound exceeded", rank, 0);
}

void kmutex_track_release(const void *mutex) {
    if (!lock_diagnostics_enabled || !mutex)
        return;
    int rc = lock_tracker_release(lock_tracker_active_get(), mutex);
    if (rc == -1)
        spinlock_order_report("out-of-order or unmatched kmutex release",
                              (uint32_t)lock_tracker_active->last_outer_rank,
                              (uint32_t)lock_tracker_active->last_inner_rank);
}

int spinlock_spin_held(void) {
    return lock_tracker_active->spin_held != 0;
}

int spinlock_blocking_permitted(const char *site) {
    if (lock_tracker_active->spin_held != 0) {
        spinlock_order_report(site ? site : "blocking while holding a spinlock",
                              lock_tracker_active->depth
                                  ? lock_tracker_active->rank[0] : 0,
                              (uint32_t)lock_tracker_active->spin_held);
        return 0;
    }
    return 1;
}

static void lock_track_acquire(struct spinlock *lock) {
    spinlock_track_acquire(lock, 0);
}

static void lock_track_release(struct spinlock *lock) {
    spinlock_track_release(lock);
}

/* Spin-stall watchdog (diagnostic builds): a spinlock that has not become
 * free after LOCK_SPIN_WATCHDOG_PAUSE_LIMIT pauses is reported once together
 * with the highest-ranked lock the waiting context already holds. That names
 * the likely holder on a single CPU and the likely loser on SMP. The spin
 * continues: aborting would leave kernel state mid-update. */
static void lock_watchdog_check(struct spinlock *lock, uint64_t pauses) {
    if (!lock_diagnostics_enabled || pauses == 0 ||
        (pauses % LOCK_SPIN_WATCHDOG_PAUSE_LIMIT) != 0)
        return;
    uint64_t stalls = __atomic_add_fetch(&lock_metrics_stalls, 1,
                                         __ATOMIC_RELAXED);
    if (stalls <= LOCK_REPORT_LIMIT)
        spinlock_order_report("spinlock stall watchdog: lock not released",
                              (uint32_t)(lock ? lock->rank : 0),
                              (uint32_t)lock_tracker_active->depth);
}

#ifdef ZEROOS_HOST_TEST
/* Host tests run in Ring 3: CLI/STI are privileged and would fault, so the
 * interrupt-flag save/restore is a plain token and the spin hint is a no-op. */
static inline uint64_t read_rflags(void) { return 0x202ULL; }
static inline void disable_interrupts(void) {}
static inline void restore_interrupts(uint64_t flags) { (void)flags; }
static inline void cpu_relax(void) {}
#else
static inline uint64_t read_rflags(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    return flags;
}

static inline void disable_interrupts(void) {
    __asm__ volatile("cli" : : : "memory");
}

static inline void restore_interrupts(uint64_t flags) {
    if (flags & (1ULL<<9))
        __asm__ volatile("sti" : : : "memory");
    else
        __asm__ volatile("cli" : : : "memory");
}

static inline void cpu_relax(void) {
    __asm__ volatile("pause" : : : "memory");
}
#endif

void spinlock_init(struct spinlock *lock) {
    if (!lock) return;
    lock->value=0;
    lock->contention=0;
    lock->rank=LOCK_RANK_UNCLASSIFIED;
}

void spinlock_init_rank(struct spinlock *lock, uint32_t rank) {
    if (!lock) return;
    lock->value=0;
    lock->contention=0;
    lock->rank=(uint16_t)rank;
}

int spin_try_lock(struct spinlock *lock) {
    uint32_t expected=0;
    if (!lock) return -1;
    if (__atomic_compare_exchange_n(&lock->value,&expected,1,0,
                                    __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
        lock_track_acquire(lock);
        return 0;
    }
    __atomic_fetch_add(&lock->contention,1,__ATOMIC_RELAXED);
    spinlock_contention_note();
    return -1;
}

void spin_lock(struct spinlock *lock) {
    if (!lock) return;
    uint64_t pauses=0;
    for (;;) {
        if (spin_try_lock(lock)==0) {
            if (pauses)
                spinlock_slow_note();
            return;
        }
        while (__atomic_load_n(&lock->value,__ATOMIC_RELAXED)) {
            cpu_relax();
            ++pauses;
            lock_watchdog_check(lock,pauses);
        }
    }
}

int spin_lock_bounded(struct spinlock *lock, uint64_t iterations) {
    if (!lock) return -1;
    for (uint64_t i=0; i<iterations; ++i) {
        if (spin_try_lock(lock)==0)
            return 0;
        cpu_relax();
    }
    return -1;
}

void spin_unlock(struct spinlock *lock) {
    if (!lock) return;
    lock_track_release(lock);
    __atomic_store_n(&lock->value,0,__ATOMIC_RELEASE);
}

uint64_t spinlock_contention_count(const struct spinlock *lock) {
    if (!lock) return 0;
    return __atomic_load_n(&lock->contention,__ATOMIC_RELAXED);
}

uint64_t spin_lock_irqsave(struct spinlock *lock) {
    uint64_t flags=read_rflags();
    disable_interrupts();
    spin_lock(lock);
    return flags;
}

void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    spin_unlock(lock);
    restore_interrupts(flags);
}

void rwlock_init(struct rwlock *lock) {
    if (!lock) return;
    spinlock_init_rank(&lock->guard, LOCK_RANK_INTERNAL);
    lock->readers=0;
    lock->waiting_writers=0;
    lock->writer=0;
}

void rwlock_read_lock(struct rwlock *lock) {
    if (!lock) return;
    for (;;) {
        spin_lock(&lock->guard);
        if (!lock->writer && lock->waiting_writers==0) {
            ++lock->readers;
            spin_unlock(&lock->guard);
            return;
        }
        spin_unlock(&lock->guard);
        cpu_relax();
    }
}

void rwlock_read_unlock(struct rwlock *lock) {
    if (!lock) return;
    spin_lock(&lock->guard);
    if (lock->readers)
        --lock->readers;
    spin_unlock(&lock->guard);
}

void rwlock_write_lock(struct rwlock *lock) {
    if (!lock) return;
    spin_lock(&lock->guard);
    ++lock->waiting_writers;
    spin_unlock(&lock->guard);

    for (;;) {
        spin_lock(&lock->guard);
        if (!lock->writer && lock->readers==0) {
            lock->writer=1;
            --lock->waiting_writers;
            spin_unlock(&lock->guard);
            return;
        }
        spin_unlock(&lock->guard);
        cpu_relax();
    }
}

int rwlock_try_write(struct rwlock *lock) {
    if (!lock) return -1;
    if (spin_try_lock(&lock->guard)!=0)
        return -1;
    if (lock->writer || lock->readers!=0) {
        spin_unlock(&lock->guard);
        return -1;
    }
    lock->writer=1;
    spin_unlock(&lock->guard);
    return 0;
}

void rwlock_write_unlock(struct rwlock *lock) {
    if (!lock) return;
    spin_lock(&lock->guard);
    lock->writer=0;
    spin_unlock(&lock->guard);
}

void atomic_u64_init(struct atomic_u64 *value, uint64_t initial) {
    if (value) __atomic_store_n(&value->value,initial,__ATOMIC_RELAXED);
}

uint64_t atomic_u64_load(const struct atomic_u64 *value) {
    return value ? __atomic_load_n(&value->value,__ATOMIC_ACQUIRE) : 0;
}

void atomic_u64_store(struct atomic_u64 *value, uint64_t new_value) {
    if (value) __atomic_store_n(&value->value,new_value,__ATOMIC_RELEASE);
}

uint64_t atomic_u64_fetch_add(struct atomic_u64 *value, uint64_t amount) {
    return value ? __atomic_fetch_add(&value->value,amount,__ATOMIC_ACQ_REL) : 0;
}

uint64_t atomic_u64_fetch_sub(struct atomic_u64 *value, uint64_t amount) {
    return value ? __atomic_fetch_sub(&value->value,amount,__ATOMIC_ACQ_REL) : 0;
}

/*
 * Lock-rank policy self-test (boot path, diagnostic builds and all builds).
 *
 * The rank table must be strictly increasing where the kernel actually nests
 * locks, and the tracker must catch an inversion, a recursive acquisition,
 * an out-of-order release and an unmatched release. A failure here means the
 * diagnostic itself is broken, so it is fatal at boot (the caller panics on a
 * non-zero return, exactly like the other boot self-tests).
 */
int spinlock_rank_policy_self_test(void) {
    struct spinlock outer, inner, same;
    struct lock_tracker tracker;
    static const struct {
        uint32_t outer;
        uint32_t inner;
        int allowed;
    } table[] = {
        { LOCK_RANK_TASK, LOCK_RANK_RUNQUEUE, 1 },
        { LOCK_RANK_RUNQUEUE, LOCK_RANK_TASK, 0 },
        { LOCK_RANK_TASK, LOCK_RANK_TASK, 0 },
        { LOCK_RANK_NONE, LOCK_RANK_UNCLASSIFIED, 0 },
        { LOCK_RANK_NONE, LOCK_RANK_TASK, 1 },
        { LOCK_RANK_UNCLASSIFIED, LOCK_RANK_TASK, 0 },
        { LOCK_RANK_STORAGE_INODE, LOCK_RANK_STORAGE_FS, 1 },
        { LOCK_RANK_STORAGE_FS, LOCK_RANK_STORAGE_INODE, 0 },
        { LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_BLOCK_CHANNEL, 1 },
        { LOCK_RANK_BLOCK_CHANNEL, LOCK_RANK_BLOCK_DEVICE, 0 },
        { LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_RAMDISK, 1 },
        { LOCK_RANK_RAMDISK, LOCK_RANK_BLOCK_DEVICE, 0 },
        { LOCK_RANK_STORAGE_FS, LOCK_RANK_STORAGE_VFS_REF, 1 },
        { LOCK_RANK_STORAGE_VFS_REF, LOCK_RANK_STORAGE_FS, 0 },
        { LOCK_RANK_STORAGE_NAMESPACE, LOCK_RANK_STORAGE_FILE, 1 },
        { LOCK_RANK_BLOCK_RESET, LOCK_RANK_BLOCK_DEVICE, 1 },
        { LOCK_RANK_BLOCK_RESET, LOCK_RANK_DRIVER_RECOVERY, 1 },
        { LOCK_RANK_DRIVER_RECOVERY, LOCK_RANK_BLOCK_RESET, 0 },
        { LOCK_RANK_DRIVER_RECOVERY, LOCK_RANK_BLOCK_DEVICE, 1 },
        { LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_BLOCK_RESET, 0 },
        { LOCK_RANK_EXEC_WORKSPACE, LOCK_RANK_ELF_WORKSPACE, 1 },
        { LOCK_RANK_ELF_WORKSPACE, LOCK_RANK_EXEC_WORKSPACE, 0 },
        { LOCK_RANK_WAIT_QUEUE, LOCK_RANK_TASK, 1 },
        { LOCK_RANK_TASK, LOCK_RANK_WAIT_QUEUE, 0 },
        { LOCK_RANK_PAGE_CACHE, LOCK_RANK_MEMORY, 1 },
        { LOCK_RANK_MEMORY, LOCK_RANK_PAGE_CACHE, 0 },
        { LOCK_RANK_SERIAL, LOCK_RANK_LEAF, 1 },
        { LOCK_RANK_LEAF, LOCK_RANK_SERIAL, 0 },
        { LOCK_RANK_IPC, LOCK_RANK_MEMORY, 1 },
        { LOCK_RANK_MEMORY, LOCK_RANK_IPC, 0 },
        { LOCK_RANK_PROCESS, LOCK_RANK_THREAD, 1 },
        { LOCK_RANK_THREAD, LOCK_RANK_PROCESS, 0 },
        { LOCK_RANK_STORAGE_FILE, LOCK_RANK_STORAGE_INODE, 1 },
        { LOCK_RANK_STORAGE_INODE, LOCK_RANK_STORAGE_FILE, 0 },
        { LOCK_RANK_STORAGE_FS, LOCK_RANK_PAGE_CACHE, 1 },
        { LOCK_RANK_PAGE_CACHE, LOCK_RANK_STORAGE_FS, 0 },
        { LOCK_RANK_PAGE_CACHE, LOCK_RANK_TASK, 1 },
        { LOCK_RANK_TASK, LOCK_RANK_PAGE_CACHE, 0 },
        { LOCK_RANK_MUTEX_TEMPLATE, LOCK_RANK_TASK, 1 },
        { LOCK_RANK_MUTEX_TEMPLATE, LOCK_RANK_STORAGE_FS, 1 },
    };
    for (uint32_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
        if (lock_rank_allows(table[i].outer, table[i].inner) != table[i].allowed)
            return -(int)(i + 1U);

    lock_tracker_init(&tracker);
    spinlock_init_rank(&outer, LOCK_RANK_TASK);
    spinlock_init_rank(&inner, LOCK_RANK_RUNQUEUE);
    spinlock_init_rank(&same, LOCK_RANK_TASK);
    if (spinlock_rank_of(&outer) != LOCK_RANK_TASK)
        return -40;

    /* Legal nesting: outer then inner. */
    if (lock_tracker_acquire(&tracker, &outer, outer.rank, 0) != 0)
        return -41;
    if (lock_tracker_acquire(&tracker, &inner, inner.rank, 0) != 0)
        return -42;
    if (tracker.depth != 2 || tracker.max_depth != 2 ||
        lock_tracker_spin_held(&tracker) != 2 ||
        lock_tracker_can_block(&tracker))
        return -43;
    if (lock_tracker_release(&tracker, &inner) != 0)
        return -44;
    if (lock_tracker_release(&tracker, &outer) != 0)
        return -45;
    if (tracker.depth != 0 || !lock_tracker_can_block(&tracker) ||
        tracker.violations != 0)
        return -46;

    /* Inversion: lower rank inside a higher one. */
    if (lock_tracker_acquire(&tracker, &inner, inner.rank, 0) != 0)
        return -47;
    if (lock_tracker_acquire(&tracker, &outer, outer.rank, 0) != -1)
        return -48;
    if (tracker.violations != 1)
        return -49;
    if (lock_tracker_release(&tracker, &outer) != 0)
        return -50;
    if (lock_tracker_release(&tracker, &inner) != 0)
        return -51;

    /* Recursive acquisition of the same lock. */
    if (lock_tracker_acquire(&tracker, &outer, outer.rank, 0) != 0)
        return -52;
    if (lock_tracker_acquire(&tracker, &outer, outer.rank, 0) != -1)
        return -53;
    if (lock_tracker_release(&tracker, &outer) != 0)
        return -54;
    if (lock_tracker_release(&tracker, &outer) != 0)
        return -55;
    if (lock_tracker_release(&tracker, &same) != -1 ||
        tracker.unmatched_release != 1)
        return -56;
    if (tracker.depth != 0)
        return -57;

    /* Out-of-order release: outer released while inner is still held. */
    if (lock_tracker_acquire(&tracker, &outer, outer.rank, 0) != 0)
        return -58;
    if (lock_tracker_acquire(&tracker, &inner, inner.rank, 0) != 0)
        return -59;
    if (lock_tracker_release(&tracker, &outer) != -1)
        return -60;
    if (tracker.depth != 1)
        return -61;
    if (lock_tracker_release(&tracker, &inner) != 0)
        return -62;
    if (tracker.depth != 0)
        return -63;

    /* A sleepable lock may be held while blocking; a spinlock may not. */
    if (lock_tracker_acquire(&tracker, &outer, LOCK_RANK_STORAGE_FS, 1) != 0)
        return -64;
    if (!lock_tracker_can_block(&tracker) ||
        lock_tracker_sleepable_held(&tracker) != 1 ||
        lock_tracker_spin_held(&tracker) != 0)
        return -65;
    if (lock_tracker_acquire(&tracker, &inner, LOCK_RANK_PAGE_CACHE, 0) != 0)
        return -66;
    if (lock_tracker_can_block(&tracker))
        return -67;
    if (lock_tracker_release(&tracker, &inner) != 0 ||
        lock_tracker_release(&tracker, &outer) != 0)
        return -68;

    /* A spinlock held at acquisition leaves no sleep privilege; taking a
     * mutex still works and keeps can_block false while the spinlock lives. */
    if (lock_tracker_acquire(&tracker, &outer, LOCK_RANK_TASK, 0) != 0)
        return -69;
    if (lock_tracker_can_block(&tracker))
        return -70;
    if (lock_tracker_acquire(&tracker, &inner, LOCK_RANK_MEMORY, 1) != 0)
        return -71;
    if (lock_tracker_can_block(&tracker) ||
        lock_tracker_sleepable_held(&tracker) != 1)
        return -72;
    if (lock_tracker_release(&tracker, &inner) != 0 ||
        lock_tracker_release(&tracker, &outer) != 0)
        return -73;

    /* Depth bound is enforced and counted. */
    lock_tracker_init(&tracker);
    for (uint32_t i = 0; i < LOCK_TRACKER_DEPTH; ++i) {
        if (lock_tracker_acquire(&tracker, (const void *)(uint64_t)(i + 1U),
                                 LOCK_RANK_TASK + i, 0) != 0)
            return -74;
    }
    if (lock_tracker_acquire(&tracker, (const void *)0xdeadU,
                             LOCK_RANK_MAX, 0) != -2 ||
        tracker.overflows != 1)
        return -75;
    return 0;
}
