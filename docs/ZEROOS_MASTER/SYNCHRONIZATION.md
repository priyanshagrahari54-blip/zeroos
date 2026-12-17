# ZEROOS Synchronization

ZEROOS now has a scheduler-independent synchronization layer.

## Spinlocks

The low-level spinlock uses x86-64 atomic compare/exchange with acquire/release
ordering and PAUSE while contended. IRQ-safe locking saves RFLAGS, disables
interrupts, acquires the lock, and restores the previous interrupt state on
unlock.

This is intended for tiny critical sections that may be touched by both kernel
code and interrupt handlers. A raw spinlock never sleeps and must not be held
across blocking operations. Task-context sleeping synchronization is provided
by the separate wait-queue/completion/mutex layer described below.

## Atomic counters and lock diagnostics

The atomic_u64 primitive provides load, store, fetch-add and fetch-sub with
explicit memory ordering. The timer uses it for tick accounting.

Spinlocks expose try-lock, bounded-acquisition and contention-count APIs for
negative tests and watchdog/diagnostic consumers. Unbounded `spin_lock()` is
reserved for short kernel-critical sections whose lock ordering is already
proven.

A writer-preference `rwlock` is available for read-mostly metadata. It is a
non-sleeping primitive; callers that may block must use a wait queue around a
higher-level condition instead of spinning indefinitely.

## Lock order

Kernel spinlocks are acquired irqsave and follow one documented order that is
never inverted:

    wait_queue::lock  ->  task_lock  ->  memory_lock
    process_lock / thread_lock      ->  memory_lock

- `task_lock` serializes scheduler metadata: task table transitions, the
  sleep queue, successor selection, per-CPU runqueue ownership and
  context-ownership publication. It is always acquired with interrupts
  disabled and is released before any `context_switch_ex()` handoff. A
  per-CPU handoff-quarantine slot remains published until the destination
  context has crossed the assembly boundary, so the remote reaper cannot free
  a zombie's stack while the outgoing context is still being saved. Each
  runqueue also has its own lock, acquired only after `task_lock`, for queue
  structure/accounting validation and future finer-grained operations.
- `memory_lock` serializes the physical page allocator bitmap, including
  frees from the scheduler reclaimer and VMM teardown paths.
- `process_lock` serializes process-table mutations and process/thread
  counters. `thread_lock` serializes thread-table mutations. `thread_reap()`
  holds `thread_lock` and then takes `process_lock` (detach); the reverse
  order is never used.

Every mutation of task lifecycle state, sleep-queue membership or context
ownership metadata happens under `task_lock`; wait-queue membership is owned
by the corresponding `wait_queue::lock`. A lock is never held across a
context switch.

## Sleeping synchronization and current limits

Wait queues and task-context blocking are implemented in `kernel/wait.c`;
owner-tracked non-recursive `kmutex` and IRQ-safe `kcompletion` primitives are
implemented in `kernel/ksync.c` and declared in `kernel/ksync.h`. Storage and
IPC paths use these primitives to wait and wake without holding raw spinlocks
across context switches. A generic semaphore is not currently provided.

The host and boot-time tests exercise selected wait/wake, cancellation,
timeout, and lock-order paths. They do not prove every possible interleaving;
SMP race/fault testing and a long-duration scheduler soak remain separate
gates.

## Cost

A spinlock is one 32-bit word and an atomic counter is one 64-bit word. No
dynamic allocation or background worker is created by this layer.
