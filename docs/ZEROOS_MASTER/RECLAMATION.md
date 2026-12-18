# ZEROOS Reclamation, Deferred Work and Grace Periods

This is the normative record for Section E of
`ZEROOS_REMAINING_GAP_CLOSURE.md` (RCU / reclamation / deferred work). It
describes the mechanisms in the kernel today and the code gate that proves
them.

## 1. What exists (and what does not)

ZEROOS has **no lock-free RCU read side**. Every read-side section is either:

- **fast path** — a spinlock-protected critical section
  (`kernel/sync.h`, ranks in `LOCKING.md`), or
- **slow path** — an object held by a reference count (`vfs_inode`,
  `vfs_file`, page-cache pages, IPC/shmem objects).

So there is no `rcu_read_lock()` to wait for. The equivalent of a grace period
is a **grace period over quiescent states**: a queued reclaim item is released
only after every online CPU has reported a quiescent state at or after the
enqueue. A quiescent state is a point where the CPU provably holds no
read-side section:

- the scheduler tick (`task_scheduler_tick()` in `kernel/task.c` calls
  `deferred_reclaim_quiescent(cpu)` every 100 Hz tick),
- a CPU coming online (`deferred_reclaim_init()` marks online CPUs), and
- a CPU parking/offlining (`task_cpu_offline_*` path; an offline CPU leaves
  the `online_mask` and stops gating the grace period).

If any CPU has not reported since the enqueue, the minimum quiescent epoch
stays below the item's enqueue epoch and the item waits. That is the
fail-safe direction: reclamation is delayed, never early.

## 2. Code layout

| File | Role |
| --- | --- |
| `kernel/deferred_work.h/.c` | Pure, host-testable core: bounded fixed-capacity queue, item state machine (`FREE → QUEUED → READY → RUNNING → FREE`, `CANCELLED`), grace-period epoch arithmetic, cancellation, drain, `deferred_take()`/`deferred_take_complete()` for lock-free callback execution, validation. |
| `kernel/deferred_reclaim.h/.c` | Kernel-wide queue: one IRQ-safe spinlock (`LOCK_RANK_INTERNAL`), `deferred_reclaim_enqueue()`, `deferred_reclaim_drain()`, `deferred_reclaim_quiescent()`, `deferred_reclaim_shutdown()`, `deferred_reclaim_cancel_all()`, boot self-test. Callbacks are copied out with `deferred_take()` and run with the lock dropped. |
| `kernel/deferred_work.c` (tests) | `tests/deferred_work_test.c`, `make deferred-work-test` (wired into `make check:`). |
| Storage deferred work | `vfs_deferred_work()` (`kernel/storage/vfs.c`): a process-exit fd table is detached atomically (`state=2`) and closed later by the storage worker. `fsyscall_deferred_work()` (`kernel/storage/fsyscall.c`): mmap regions of an exited process are released there. `storage_worker` (`kernel/storage/storage.c`) is an event-driven task: it wakes on `kcompletion_signal()` (fd-table teardown, journal transaction open) or every 100 ticks while a transaction is open. |

## 3. Deferred-free queue semantics

- **Bounded.** `ZEROOS_DEFERRED_MAX_ITEMS` (64) items per queue. `enqueue`
  is O(1); a full queue returns `-2` and increments `refused`. The caller then
  frees synchronously — always correct, just not deferred.
- **One-shot.** Each item is one `deferred_fn(object, context)`. An item runs
  at most once (`once` is always 1); `run_count` is diagnostic.
- **Grace period.** `enqueue` advances `queue->epoch` and records
  `queued_at_epoch = epoch`. The ready pass promotes `QUEUED → READY` when
  `min(quiescent[cpu] for cpu in online_mask) >= queued_at_epoch`.
  `deferred_expedite()` bumps the epoch and marks every online CPU quiescent —
  used only when the caller has stopped all read-side activity (shutdown,
  teardown).
- **Readers cannot observe freed objects.** Until the grace period completes
  the object stays queued and is not touched; the callback (the release) does
  not run. Every read-side path already holds a lock or a reference, so no
  reader can be inside the object at the moment the release runs. The host
  test asserts this with two online CPUs: reclamation is blocked until the
  second CPU reports quiescent.
- **Cancellation.** `deferred_cancel()` moves a `QUEUED`/`READY` item to
  `CANCELLED`; the callback never runs; the slot retires on the next pass.
  Cancelling an already-cancelled, running or finished item is a no-op (`-1`)
  and never frees its object: once the callback may run, the callback owns the
  object.
- **Teardown drain.** `deferred_drain(queue, budget, cancel_pending)`:
  with `cancel_pending=1` it expedites, cancels every still-pending item and
  retires the slots (teardown path — the caller's pool reclaims the objects);
  with `cancel_pending=0` it runs everything. Returns the number of items
  remaining; `0` means fully drained. `deferred_reclaim_shutdown()` is the
  kernel entry point used by shutdown phase 2 (`shutdown_drain_workers()` in
  `kernel/shutdown.c`) and is also called from `deferred_reclaim_drain()`.

## 4. Workqueue concurrency

- **Storage worker**: exactly one task (`task_create(storage_worker, ...)` in
  `storage_start()`), FIFO by wake order through one `kcompletion`. No two
  work items run concurrently. Callbacks (fd-table close, mmap region
  release) run in that one worker task, never in IRQ context.
- **Kernel deferred-reclaim queue**: `concurrency = 1` in the kernel wrapper
  (`deferred_queue_init(&reclaim_queue, 1)`); the pure core enforces the
  limit (`active >= concurrency` → `deferred_take()` refuses), and reports a
  configuration failure if constructed with 0 (clamped to 1). The core is
  structured so a future multi-worker pool only needs to raise the limit —
  `deferred_take()` marks an item `RUNNING` before the callback so two
  workers can never take the same item.
- **No callback under the queue lock**: `deferred_reclaim_drain()` takes one
  item under `reclaim_lock`, releases the lock, runs the callback, then
  re-acquires the lock to complete it. `deferred_run()` (pure core) is the
  single-threaded equivalent and is what the host test exercises.

## 5. Worker teardown

- The storage worker is a kernel task owned by `storage_start()`. Its loop
  checks `vfs_periodic()`; when shutdown refuses new work
  (`shutdown_refusing_work()`) it stops committing and the shutdown drain
  phase calls `vfs_deferred_work()`, `fsyscall_deferred_work()` and
  `deferred_reclaim_shutdown(0)` until both `block_idle()` reports 0 busy
  devices and `deferred_reclaim_pending() == 0`.
- `deferred_reclaim_cancel_all()` is the teardown path for work whose objects
  belong to a dying subsystem: every pending item is cancelled and retired,
  and the caller (e.g. a driver or IPC table) releases its own objects.
- `deferred_debug_validate()` fails on a free slot that still has a callback
  or object, a non-free slot with no callback, a queued/cancelled item with a
  run count, `active > concurrency`, or an empty online mask. The boot
  self-test and the host test both assert it.

## 6. Shutdown with pending callbacks

`shutdown_self_test()` (called at boot from `shutdown_self_test()` in
`kernel/kernel.c`) validates the phase table and report snapshot; the drain
phase is bounded by `SHUTDOWN_DRAIN_TICKS` per attempt with
`SHUTDOWN_MAX_ATTEMPTS` attempts and escalates rather than sleeping forever.
Pending deferred callbacks at shutdown are run (not dropped) by
`deferred_reclaim_shutdown(0)`, and the drain loop only returns success when
`deferred_reclaim_pending() == 0`. `tests/deferred_work_test.c` covers shutdown
with pending items, drain idempotence, cancellation during drain, and a
callback that tries to re-enqueue during drain (refused, not lost).

## 7. Boot evidence

- `ZEROOS: deferred reclamation core self-test passed.` — printed by
  `kernel/kernel.c` right after the lock rank self-test, gated by
  `tools/boot_milestones.txt`; a non-zero `deferred_reclaim_self_test()`
  panics the boot.
- `make deferred-work-test` — 381 checks, host, in `make check:` and CI.
