#ifndef ZEROOS_SYNC_H
#define ZEROOS_SYNC_H
#include "types.h"
#include "lock_core.h"

struct spinlock {
    volatile uint32_t value;
    volatile uint64_t contention;
    /* Lock rank from kernel/lock_core.h; assigned by spinlock_init_rank().
     * Zero (LOCK_RANK_NONE) means "not ranked" and is treated as a policy
     * violation by the diagnostic tracker. */
    uint16_t rank;
};
struct atomic_u64 { volatile uint64_t value; };

struct rwlock {
    struct spinlock guard;
    uint32_t readers;
    uint32_t waiting_writers;
    uint8_t writer;
};

void spinlock_init(struct spinlock *lock);
void spinlock_init_rank(struct spinlock *lock, uint32_t rank);
/* Diagnostic lock-order tracker (kernel/lock_core.h). Reporting is enabled by
 * spinlock_set_diagnostics(1) in diagnostic/certification builds
 * (ZEROOS_BOOT_CERTIFICATION or ZEROOS_LOCK_DIAGNOSTICS) and by host tests;
 * the tracker itself is compiled into every build. On a rank inversion it
 * records the violation, reports it once with the task's current context and
 * then continues: the diagnostic must never turn a recoverable bug into a
 * hang. */
void spinlock_set_diagnostics(int enabled);
int spinlock_diagnostics_active(void);
/* Per-context tracker binding (task.c context switch; boot/early AP use the
 * fallback tracker). */
void spinlock_bind_tracker(struct lock_tracker *tracker);
struct lock_tracker *spinlock_active_tracker(void);
/* Contention metrics (Section D). */
struct lock_metrics_snapshot {
    uint64_t acquisitions;
    uint64_t contentions;
    uint64_t violations;
    uint64_t overflows;
    uint64_t stall_reports;
    uint64_t max_depth;
    uint64_t spin_held;
    uint64_t sleepable_held;
};
void spinlock_contention_note(void);
void spinlock_slow_note(void);
void spinlock_metrics(struct lock_metrics_snapshot *out);
uint64_t spinlock_metrics_contentions(void);
uint64_t spinlock_metrics_slow_locks(void);
uint64_t spinlock_metrics_stall_reports(void);
void spinlock_order_report(const char *message, uint32_t outer_rank,
                           uint32_t inner_rank);
uint64_t spinlock_order_report_count(void);
uint64_t spinlock_order_last_outer_rank(void);
uint64_t spinlock_order_last_inner_rank(void);
void spinlock_track_acquire(const struct spinlock *lock, int sleepable);
void spinlock_track_release(const struct spinlock *lock);
uint32_t spinlock_tracker_depth(void);
uint64_t spinlock_tracker_violations(void);
uint64_t spinlock_tracker_acquisitions(void);
uint32_t spinlock_tracker_max_depth(void);
uint64_t spinlock_tracker_spin_held(void);
uint64_t spinlock_tracker_sleepable_held(void);
uint32_t spinlock_rank_of(const struct spinlock *lock);
/* Sleepable (kmutex) tracking uses the kmutex address as the held-lock
 * identity and the kmutex's rank; distinct from the mutex's internal
 * spinlock so the two never collide in the tracker. */
void kmutex_track_acquire(const void *mutex, uint32_t rank);
void kmutex_track_release(const void *mutex);
/* Blocking policy (Section D "no sleeping while holding a spinlock"): every
 * block entry point calls this before transitioning to TASK_BLOCKED. A
 * blocked spinlock owner can never release the lock, so a hit is reported as
 * a violation; the block still proceeds so the diagnostic never becomes a
 * second hang. Returns 1 when blocking is permitted. */
int spinlock_blocking_permitted(const char *site);
/* True when the active tracker holds at least one spinlock (diagnostic). */
int spinlock_spin_held(void);
int spinlock_rank_policy_self_test(void);
void spin_lock(struct spinlock *lock);
int spin_try_lock(struct spinlock *lock);
int spin_lock_bounded(struct spinlock *lock, uint64_t iterations);
void spin_unlock(struct spinlock *lock);
uint64_t spinlock_contention_count(const struct spinlock *lock);
uint64_t spin_lock_irqsave(struct spinlock *lock);
void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags);

void rwlock_init(struct rwlock *lock);
void rwlock_read_lock(struct rwlock *lock);
void rwlock_read_unlock(struct rwlock *lock);
void rwlock_write_lock(struct rwlock *lock);
void rwlock_write_unlock(struct rwlock *lock);
int rwlock_try_write(struct rwlock *lock);

void atomic_u64_init(struct atomic_u64 *value, uint64_t initial);
uint64_t atomic_u64_load(const struct atomic_u64 *value);
void atomic_u64_store(struct atomic_u64 *value, uint64_t new_value);
uint64_t atomic_u64_fetch_add(struct atomic_u64 *value, uint64_t amount);
uint64_t atomic_u64_fetch_sub(struct atomic_u64 *value, uint64_t amount);

#endif
