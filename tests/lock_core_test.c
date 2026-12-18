/*
 * Host test for the ZEROOS kernel lock policy core (kernel/lock_core.h) and
 * the runtime tracker built on it (kernel/sync.c). Covers Section D:
 * rank ordering, inversion/recursion/out-of-order/unmatched detection,
 * sleepable-vs-atomic accounting, the block-while-holding-a-spinlock policy,
 * and the contention/stall metrics. sync.c is compiled with
 * -DZEROOS_HOST_TEST so its serial reporting is inert (Ring 3 has no port I/O)
 * and its interrupt primitives are stubbed here.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lock_core.h"
#include "sync.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

int main(void) {
    /* --- Rank policy: strict monotonic ordering, outermost lowest. --- */
    CHECK(lock_rank_allows(LOCK_RANK_NONE, LOCK_RANK_TASK) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_NONE, LOCK_RANK_UNCLASSIFIED) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_NONE, LOCK_RANK_NONE) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_UNCLASSIFIED, LOCK_RANK_TASK) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_TASK, LOCK_RANK_UNCLASSIFIED) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_TASK, LOCK_RANK_TASK) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_TASK, LOCK_RANK_RUNQUEUE) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_RUNQUEUE, LOCK_RANK_TASK) == 0);

    /* Storage lock order (docs/STORAGE.md section 6):
     * inode->lock -> fs->lock -> pc_lock -> device->lock -> driver lock. */
    CHECK(lock_rank_allows(LOCK_RANK_STORAGE_INODE, LOCK_RANK_STORAGE_FS) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_STORAGE_FS, LOCK_RANK_STORAGE_INODE) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_STORAGE_FS, LOCK_RANK_PAGE_CACHE) == 1);
    /* The page cache never nests a block-device lock (pc_wait_locked and
     * every submit drop pc_lock first), so only the layer it actually
     * nests is asserted: fs -> page cache and inode -> page cache. */
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_BLOCK_CHANNEL) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_CHANNEL, LOCK_RANK_BLOCK_DEVICE) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_RAMDISK) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_RAMDISK, LOCK_RANK_BLOCK_DEVICE) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_RESET, LOCK_RANK_BLOCK_DEVICE) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_RESET, LOCK_RANK_DRIVER_RECOVERY) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_DRIVER_RECOVERY, LOCK_RANK_BLOCK_DEVICE) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_DRIVER_RECOVERY, LOCK_RANK_BLOCK_RESET) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_SERIAL, LOCK_RANK_LEAF) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_LEAF, LOCK_RANK_SERIAL) == 0);
    CHECK(lock_rank_allows(LOCK_RANK_STORAGE_VFS_REF, LOCK_RANK_BLOCK_DEVICE) == 1);
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_STORAGE_VFS_REF) == 0);
    /* block_table_lock is never held while a device lock is acquired and
     * vice versa; its rank only has to be distinct from the device and
     * page-cache layers so the audit never aliases the two. */
    CHECK(LOCK_RANK_BLOCK_TABLE != LOCK_RANK_BLOCK_DEVICE);
    CHECK(lock_rank_allows(LOCK_RANK_BLOCK_DEVICE, LOCK_RANK_BLOCK_TABLE) == 1);

    /* --- Tracker: legal nesting, accounting, and can_block. --- */
    struct lock_tracker tracker;
    struct spinlock outer, inner, third;
    spinlock_init_rank(&outer, LOCK_RANK_TASK);
    spinlock_init_rank(&inner, LOCK_RANK_MEMORY);
    spinlock_init_rank(&third, LOCK_RANK_SERIAL);
    CHECK(spinlock_rank_of(&outer) == LOCK_RANK_TASK);
    lock_tracker_init(&tracker);
    CHECK(tracker.depth == 0 && lock_tracker_can_block(&tracker));
    CHECK(lock_tracker_acquire(&tracker, &outer, outer.rank, 0) == 0);
    CHECK(tracker.depth == 1 && tracker.max_depth == 1);
    CHECK(tracker.spin_held == 1 && tracker.sleepable_held == 0);
    CHECK(!lock_tracker_can_block(&tracker));
    CHECK(lock_tracker_acquire(&tracker, &inner, inner.rank, 0) == 0);
    CHECK(tracker.depth == 2 && tracker.spin_held == 2);
    CHECK(lock_tracker_acquire(&tracker, &third, third.rank, 0) == 0);
    CHECK(tracker.max_depth == 3);
    CHECK(lock_tracker_release(&tracker, &third) == 0);
    CHECK(lock_tracker_release(&tracker, &inner) == 0);
    CHECK(lock_tracker_release(&tracker, &outer) == 0);
    CHECK(tracker.depth == 0 && tracker.violations == 0);
    CHECK(lock_tracker_can_block(&tracker));
    CHECK(tracker.acquisitions == 3);

    /* --- Inversion is detected and counted. --- */
    lock_tracker_init(&tracker);
    CHECK(lock_tracker_acquire(&tracker, &inner, inner.rank, 0) == 0);
    CHECK(lock_tracker_acquire(&tracker, &outer, outer.rank, 0) == -1);
    CHECK(tracker.violations == 1);
    CHECK(tracker.last_outer_rank == LOCK_RANK_MEMORY);
    CHECK(tracker.last_inner_rank == LOCK_RANK_TASK);
    /* The violating acquisition was still pushed, so releasing it first is
     * in-order for the tracker and the stack unwinds cleanly. */
    CHECK(lock_tracker_release(&tracker, &outer) == 0);
    CHECK(lock_tracker_release(&tracker, &inner) == 0);
    CHECK(tracker.depth == 0);

    /* --- Recursive acquisition of the same lock is a violation. --- */
    lock_tracker_init(&tracker);
    CHECK(lock_tracker_acquire(&tracker, &outer, outer.rank, 0) == 0);
    CHECK(lock_tracker_acquire(&tracker, &outer, outer.rank, 0) == -1);
    CHECK(tracker.violations == 1);
    CHECK(lock_tracker_release(&tracker, &outer) == 0);
    CHECK(lock_tracker_release(&tracker, &outer) == 0);
    CHECK(tracker.depth == 0);

    /* --- Unmatched release is counted, not fatal. --- */
    lock_tracker_init(&tracker);
    CHECK(lock_tracker_release(&tracker, &outer) == -1);
    CHECK(tracker.unmatched_release == 1);

    /* --- Out-of-order release resynchronises the stack. --- */
    lock_tracker_init(&tracker);
    CHECK(lock_tracker_acquire(&tracker, &outer, outer.rank, 0) == 0);
    CHECK(lock_tracker_acquire(&tracker, &inner, inner.rank, 0) == 0);
    CHECK(lock_tracker_release(&tracker, &outer) == -1);
    CHECK(tracker.violations == 1 && tracker.depth == 1);
    CHECK(lock_tracker_release(&tracker, &inner) == 0);
    CHECK(tracker.depth == 0);

    /* --- Sleepable vs atomic accounting. --- */
    lock_tracker_init(&tracker);
    CHECK(lock_tracker_acquire(&tracker, &outer, LOCK_RANK_STORAGE_FS, 1) == 0);
    CHECK(lock_tracker_sleepable_held(&tracker) == 1);
    CHECK(lock_tracker_spin_held(&tracker) == 0);
    CHECK(lock_tracker_can_block(&tracker));
    /* A kmutex may be held while blocking, and a spinlock may nest inside it. */
    CHECK(lock_tracker_acquire(&tracker, &inner, LOCK_RANK_PAGE_CACHE, 0) == 0);
    CHECK(!lock_tracker_can_block(&tracker));
    CHECK(lock_tracker_sleepable_held(&tracker) == 1);
    CHECK(lock_tracker_spin_held(&tracker) == 1);
    CHECK(lock_tracker_release(&tracker, &inner) == 0);
    CHECK(lock_tracker_release(&tracker, &outer) == 0);
    CHECK(lock_tracker_sleepable_held(&tracker) == 0);

    /* --- Context policy: NMI/IRQ contexts may never block. --- */
    lock_tracker_init(&tracker);
    CHECK(lock_context_may_block(&tracker, 0, 0) == 1);
    CHECK(lock_context_may_block(&tracker, 1, 0) == 0);
    CHECK(lock_context_may_block(&tracker, 0, 1) == 0);
    CHECK(lock_tracker_acquire(&tracker, &outer, outer.rank, 0) == 0);
    CHECK(lock_context_may_block(&tracker, 0, 0) == 0);

    /* --- Depth bound: overflow counted, no memory corruption. --- */
    lock_tracker_init(&tracker);
    for (uint32_t i = 0; i < LOCK_TRACKER_DEPTH; ++i)
        CHECK(lock_tracker_acquire(&tracker,
                                   (const void *)(uintptr_t)(0x1000U + i * 16U),
                                   LOCK_RANK_TASK + i, 0) == 0);
    CHECK(tracker.depth == LOCK_TRACKER_DEPTH);
    CHECK(lock_tracker_acquire(&tracker, &third, LOCK_RANK_MAX, 0) == -2);
    CHECK(tracker.overflows == 1);
    CHECK(tracker.depth == LOCK_TRACKER_DEPTH);

    /* --- sync.c runtime tracker: bind, report, metrics. --- */
    CHECK(spinlock_rank_policy_self_test() == 0);
    spinlock_set_diagnostics(1);
    CHECK(spinlock_diagnostics_active() == 1);
    struct lock_tracker context;
    lock_tracker_init(&context);
    spinlock_bind_tracker(&context);
    CHECK(spinlock_active_tracker() == &context);
    struct spinlock a, b;
    spinlock_init_rank(&a, LOCK_RANK_TASK);
    spinlock_init_rank(&b, LOCK_RANK_TASK);
    spin_lock(&a);
    CHECK(spinlock_tracker_depth() == 1);
    CHECK(spinlock_spin_held() == 1);
    /* Blocking while holding a spinlock is denied and reported. */
    uint64_t reports_before = spinlock_order_report_count();
    CHECK(spinlock_blocking_permitted("host test") == 0);
    CHECK(spinlock_order_report_count() == reports_before + 1);
    /* A same-rank acquisition is a rank inversion. */
    spin_lock(&b);
    CHECK(spinlock_tracker_violations() == 1);
    CHECK(spinlock_order_report_count() == reports_before + 2);
    spin_unlock(&b);
    spin_unlock(&a);
    CHECK(spinlock_tracker_depth() == 0);
    CHECK(spinlock_spin_held() == 0);

    /* Contention metrics move when a try-lock fails. */
    uint64_t contentions = spinlock_metrics_contentions();
    spin_lock(&a);
    CHECK(spin_try_lock(&a) == -1);
    CHECK(spinlock_metrics_contentions() > contentions);
    CHECK(spinlock_contention_count(&a) > 0);
    spin_unlock(&a);

    struct lock_metrics_snapshot snapshot;
    spinlock_metrics(&snapshot);
    CHECK(snapshot.acquisitions >= 3);
    CHECK(snapshot.violations >= 1);
    CHECK(snapshot.max_depth >= 1);
    spinlock_set_diagnostics(0);
    CHECK(spinlock_diagnostics_active() == 0);
    /* Diagnostics off: the tracker is inert but the lock still works. */
    spin_lock(&a);
    spin_unlock(&a);

    printf("lock-core-test: checks=%u failures=%u %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
