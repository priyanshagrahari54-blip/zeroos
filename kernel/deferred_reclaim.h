#ifndef ZEROOS_DEFERRED_RECLAIM_H
#define ZEROOS_DEFERRED_RECLAIM_H
#include "types.h"
#include "deferred_work.h"

/*
 * Kernel-wide deferred-reclamation queue (Section E).
 *
 * ZEROOS has no lock-free RCU read side: read-side sections are spinlocked
 * ("fast path") or hold a reference ("slow path"). Deferred reclamation is
 * therefore bounded by grace periods over quiescent states:
 *
 *   - every CPU reports a quiescent state on each scheduler tick
 *     (task_scheduler_tick() -> deferred_reclaim_quiescent(cpu)) and when a
 *     CPU comes online or is parked offline;
 *   - an object queued with deferred_reclaim_enqueue() is released by
 *     deferred_reclaim_drain() only after every online CPU has reported
 *     quiescent at or after the enqueue.
 *
 * Concurrency: one lock (deferred_lock, IRQ-safe spinlock) serializes the
 * queue. The object callbacks run with the lock dropped. Work is bounded by
 * ZEROOS_DEFERRED_MAX_ITEMS per queue; a full queue refuses the enqueue and
 * the caller frees synchronously.
 */
void deferred_reclaim_init(void);
/* Queue a one-shot release. Returns 0 on accept, -1 on invalid arguments,
 * -2 when the queue is full or shutting down (caller frees synchronously). */
int deferred_reclaim_enqueue(void *object, deferred_fn callback, void *context);
/* Drop every queued object without running its callback (objects are then the
 * caller's or their pool's responsibility). Returns the number retired. */
uint32_t deferred_reclaim_cancel_all(void);
/* Record a quiescent state for CPU `cpu` (scheduler tick / park / online). */
void deferred_reclaim_quiescent(uint32_t cpu);
/* Run ready callbacks up to `budget`; returns number run. */
uint32_t deferred_reclaim_drain(uint32_t budget);
/* Shutdown: refuse new enqueues, expedite and run (or cancel) everything. */
uint32_t deferred_reclaim_shutdown(int cancel_pending);
uint32_t deferred_reclaim_pending(void);
int deferred_reclaim_self_test(void);
#endif
