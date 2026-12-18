#ifndef ZEROOS_DEFERRED_WORK_H
#define ZEROOS_DEFERRED_WORK_H
#include "types.h"

/*
 * ZEROOS deferred-work and deferred-reclamation core (pure, host-testable).
 *
 * Section E of the remaining-gap inventory: grace-period semantics, readers
 * that cannot observe freed objects, deferred-free queues, bounded deferred
 * work, workqueue concurrency, cancellation semantics, worker teardown and
 * shutdown with pending callbacks.
 *
 * Design (matches how the kernel already reclaims without an RCU framework):
 *
 *   - ZEROOS has no lock-free RCU read side. Read-side sections are
 *     spinlock-protected ("fast path") or hold a reference count ("slow
 *     path"). The reclamation equivalent is therefore a *grace period over
 *     quiescent states*: an object is queued for deferred free only after its
 *     last external reference was dropped, and it is released only once every
 *     registered CPU has passed a quiescent state (left its critical section,
 *     context-switched, or acknowledged offline) after the queue event.
 *   - A reclamation queue is a bounded, fixed-capacity FIFO. Enqueue is
 *     O(1); a full queue is refused rather than growing (the caller falls
 *     back to synchronous free, which is always correct).
 *   - Work items are one-shot callbacks on the same queue: a callback runs at
 *     most once, cancellation is idempotent, and worker teardown drains or
 *     cancels everything it owns before returning.
 *   - All mutable state is guarded by one spinlock held by the owner; the pure
 *     core here takes no locks and assumes the caller serializes.
 */

#define ZEROOS_DEFERRED_MAX_ITEMS 64U
#define ZEROOS_DEFERRED_MAX_CPUS 64U

/* Item states. */
enum deferred_state {
    DEFERRED_FREE = 0,      /* slot unused */
    DEFERRED_QUEUED = 1,    /* waiting for the grace period */
    DEFERRED_READY = 2,     /* grace period elapsed, callback may run */
    DEFERRED_RUNNING = 3,   /* callback in progress (worker owns it) */
    DEFERRED_CANCELLED = 4  /* cancelled before running; still drained */
};

/* Callback kinds. One-shot; the callback must not enqueue into the same
 * queue (it may enqueue into another queue or return an object to its pool). */
typedef void (*deferred_fn)(void *object, void *context);

struct deferred_item {
    void *object;
    void *context;
    deferred_fn callback;
    uint64_t queued_at_epoch;     /* grace-period epoch when queued */
    uint64_t run_count;           /* 0 until the callback actually ran */
    uint32_t owner;               /* worker/queue id that may run it */
    uint8_t state;
    uint8_t once;                 /* 1: callback may run at most once */
    uint8_t cancelled;
    uint8_t reserved;
};

/* Grace-period state machine. quiescent[CPU] records the epoch at which that
 * CPU was last observed quiescent (not inside a read-side section). Enqueue
 * advances the epoch, and a queued item has completed its grace period once
 * min(quiescent[cpu] for all online cpus) >= queued_at_epoch, i.e. every
 * online CPU has reported quiescent at or after the enqueue. */
struct deferred_queue {
    struct deferred_item items[ZEROOS_DEFERRED_MAX_ITEMS];
    uint64_t quiescent[ZEROOS_DEFERRED_MAX_CPUS];
    uint64_t online_mask;         /* bit N set: CPU N is online */
    uint64_t epoch;               /* current grace-period epoch */
    uint64_t enqueued;
    uint64_t completed;
    uint64_t cancelled;
    uint64_t refused;             /* full queue rejections */
    uint64_t callbacks_ran;
    uint64_t callback_errors;
    uint32_t concurrency;         /* callbacks that may run simultaneously */
    uint32_t active;              /* callbacks currently running */
    uint8_t shutdown_requested;
    uint8_t draining;
    uint8_t reserved[2];
};

/* Lifecycle. */
void deferred_queue_init(struct deferred_queue *queue, uint32_t concurrency);
/* Mark CPU online/offline and record its quiescent epoch. An offline CPU can
 * never be a reader again, so it stops participating in the grace period. */
int deferred_cpu_online(struct deferred_queue *queue, uint32_t cpu);
int deferred_cpu_offline(struct deferred_queue *queue, uint32_t cpu);
void deferred_cpu_quiescent(struct deferred_queue *queue, uint32_t cpu);
/* Enqueue an one-shot deferred callback (typically a deferred free). Returns
 * 0 on success, -1 when the item is invalid, -2 when the queue is full or
 * draining. A refused enqueue leaves the caller responsible for synchronous
 * release. */
int deferred_enqueue(struct deferred_queue *queue, void *object,
                     deferred_fn callback, void *context, uint32_t owner);
/* Force the grace period forward (shutdown / teardown: no readers remain). */
void deferred_expedite(struct deferred_queue *queue);
/* Cancel a queued item. Returns 0 if it was queued and is now cancelled, -1
 * otherwise. Cancelling an already-running or already-finished item is a
 * no-op (-1) and never frees its object: the callback owns that. */
int deferred_cancel(struct deferred_queue *queue, void *object);
/* Number of items whose grace period has elapsed and that are runnable. */
uint32_t deferred_ready_count(const struct deferred_queue *queue);
/* Run up to `budget` ready callbacks (respecting `concurrency`). Returns the
 * number run. A callback that returns is counted; errors are opaque. The
 * caller must not hold the queue lock while callbacks run. */
uint32_t deferred_run(struct deferred_queue *queue, uint32_t budget);
/* Take one ready item for execution outside the queue lock. On success the
 * item is marked RUNNING (so cancel() refuses it and a second take cannot see
 * it) and its callback/object/context are copied into `out`. The caller runs
 * the callback with no lock held and then calls deferred_take_complete() with
 * the returned slot index. Returns 0 on success, -1 when nothing is ready
 * (or concurrency is saturated). */
struct deferred_take {
    void *object;
    void *context;
    deferred_fn callback;
    uint32_t slot;
};
int deferred_take(struct deferred_queue *queue, struct deferred_take *out);
void deferred_take_complete(struct deferred_queue *queue, uint32_t slot,
                            int ran);
/* Begin shutdown: refuse new enqueues. Draining then runs or cancels every
 * remaining item (see deferred_drain). */
void deferred_begin_shutdown(struct deferred_queue *queue);
/* Drain everything: expedite the grace period, then run ready callbacks up to
 * `budget` per step. Returns the number of items left (0 = fully drained).
 * With `cancel_pending` non-zero, still-queued items are cancelled instead of
 * run (teardown path); with zero they are run. */
uint32_t deferred_drain(struct deferred_queue *queue, uint32_t budget,
                        int cancel_pending);
/* Diagnostics. */
int deferred_debug_validate(const struct deferred_queue *queue);
const char *deferred_state_name(uint8_t state);

#endif
