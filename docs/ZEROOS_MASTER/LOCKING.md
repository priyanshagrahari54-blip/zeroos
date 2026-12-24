# ZEROOS Kernel Locking and Memory Ordering

This document is the normative record for Section D of
`ZEROOS_REMAINING_GAP_CLOSURE.md`: the lock inventory, the lock rank order, the
runtime inversion detection, the IRQ/NMI/sleepable/atomic context rules, the
atomic memory-ordering contract, the SMP weak-ordering evidence, the contention
metrics and the deadlock watchdog.

Everything below is enforced mechanically:

- `kernel/lock_core.h` declares the rank table (`enum lock_rank`) and the pure,
  host-tested tracker (`struct lock_tracker`,
  `lock_tracker_acquire()/release()`, `lock_rank_allows()`,
  `lock_context_may_block()`).
- `tools/lock_inventory.py` parses every `kernel/**/*.c` file, resolves every
  lock identity and its rank, follows the call graph (including function-pointer
  dispatch through `ops->`/`sb->ops->` tables), and fails on an unranked
  initialiser, an unresolved lock expression, a rank inversion, or a direct
  blocking call made while a spinlock is held. `--write` regenerates the
  generated tables in this file.
- `spinlock_rank_policy_self_test()` (`kernel/sync.c`) asserts the critical
  rank relations and the tracker behaviour at boot before `smp_init()`;
  `tests/lock_core_test.c` (`make lock-core-test`) runs the same core on the
  host.

Related documents: `SYNCHRONIZATION.md` (primitives and wait-queue protocol),
`docs/ZEROOS_MASTER/STORAGE.md` section 6 (the storage subsystem lock order), `SCHEDULER.md`
(dispatch and preemption), `INTERRUPTS.md` (privilege entry and IRQ exit).

## 1. Lock classes

**Spinlocks (`struct spinlock`)** — `kernel/sync.h`. Never held across a
blocking operation. Every task-context acquisition uses
`spin_lock_irqsave()`/`spin_unlock_irqrestore()`, so the holder cannot be
interrupted on the same CPU by a handler that wants the same lock. A small
number of sites in `kernel/task.c` use bare `spin_lock()` inside a
`task_irq_save()` region where interrupts are already disabled; the audit
prints them (see section 5). `rwlock` is a reader/writer lock built on a
spinlock guard; the guard is `LOCK_RANK_INTERNAL`.

**Sleeping locks (`struct kmutex`)** — `kernel/ksync.h`. Non-recursive,
owner-tracked, FIFO wait queue, blocking through the wait-queue
prepare/commit protocol. A holder may block (storage I/O, another kmutex), and
may be held across a wait. `kcompletion` is a one-shot/re-armable event whose
internal lock is `LOCK_RANK_INTERNAL`.

**Lock identities for the audit.** The static call graph cannot always tell two
member-named locks apart (`device->lock` in two files), so the audit keys
identities on `(file, canonical initialiser expression)`; that is why the
tables in section 2/3 show `file:expr`.

## 2. Lock rank order

Ranks increase from the outermost lock to the innermost leaf. A correct kernel
only acquires a lock of strictly higher rank than every lock it already holds.
A lock ranked `LOCK_RANK_NONE` is unranked and is treated as a policy failure
for any nested use; `LOCK_RANK_UNCLASSIFIED` is never ordered with respect to
anything (fail closed); `LOCK_RANK_INTERNAL` marks locks acquired and released
inside a single primitive call and skipped by the tracker.

The order below is derived from the actual acquire graph and is checked by
`tools/lock_inventory.py` and by the boot self-test's edge table:

| Layer | Locks (outer to inner) | Ranks |
| --- | --- | --- |
| 0 | `reset_lock` → driver recovery (`ahci port->recovery`, `nvme c->reset_lock`) → storage mount / namespace / open-file offset | 10, 15, 20, 30, 40 |
| 0 | `exec_workspace.lock`, `elf_workspace.lock`, `ipc_lock`, `shmem_lock` | 44, 46, 50, 55 |
| 1 | storage order: **inode (`slot->lock`) → `fs->lock` → `vfs_lock` → `device->lock` → block channel lock → ramdisk disk lock → `block_table_lock` → `pc_lock`** | 60, 70, 75, 78, 80, 82, 83, 85 |
| 1 | `process_lock`, `thread_lock`, `tlb_lock` | 90, 95, 98 |
| 2 | `wait_queue::lock`, `task_lock` | 100, 110 |
| 3/4 | `runqueue::lock`, `memory_lock` | 120, 130 |
| leaf | device locks (`pci_lock`, `net_lock`, `bridge_lock`, `input_lock`), `access_lock`, `random_lock` | 140, 145, 148 |
| leaf | `serial_lock`, console/leaf spinlocks (`console_lock`, `present_lock`, `device_vector_lock`) | 170, 180 |
| test | boot self-test scratch locks | 200 |

Rules that fall out of this table and are enforced by the audit/self-test:

1. **Storage order**: `inode->lock -> fs->lock -> pc_lock -> device->lock ->
   driver lock`. The inode-before-fs edge is created through the superblock
   ops table: VFS holds `inode->lock` (`vfs.c:slot->lock`) and calls
   `sb->ops->map_page`/`update_inode`/`set_size` (e.g. `fsyscall.c:fs_mmap ->
   zjop_map_page`), which enter zjfs with `fs->lock`. A plain call-graph scan
   cannot see that edge; the audit resolves function-pointer tables and the
   rank table states the order explicitly. `docs/ZEROOS_MASTER/STORAGE.md` section 6 is the
   normative narrative.
2. **Device before driver channel**: `block.c:device->lock` is held across
   `device->ops->submit` (`block.c:block_run_queue`), which takes
   `ahci port->lock` or `nvme q->lock` (`LOCK_RANK_BLOCK_CHANNEL`) or
   `ramdisk disk->lock` (`LOCK_RANK_RAMDISK`). The reverse direction is clean:
   every driver harvest path drops its channel lock before calling
   `block_complete()`/`ahci_complete_list`.
3. **Reset before device**: `reset_lock -> device->lock` and
   `reset_lock -> driver recovery -> device->lock`, because
   `block_reset_device()` holds `reset_lock` and calls `ops->reset` which
   enters `ahci_port_recover`/`nvme_reset` with the driver's recovery mutex.
4. **`task_lock` before `runqueue::lock` and `memory_lock`**; `wait_queue::lock`
   before `task_lock`; `process_lock` before `thread_lock` and
   `wait_queue::lock`; `pagecache.pc_lock` before `memory_lock`.
5. **Every lock may be taken under `serial_lock`/`console_lock`** through
   `klog`; the log leaf locks rank above every other lock.

The boot self-test's edge table (`spinlock_rank_policy_self_test()` in
`kernel/sync.c`) pins the critical pairs from this section, including the
inode→fs, device→channel, device→ramdisk, reset→device, reset→driver recovery,
and mount/namespace→file relations.

## 3. Runtime lock-order inversion detection

Compiled into every kernel build; the hot path is two stores per lock event.
Reporting is enabled by `spinlock_set_diagnostics(1)`, which `kernel/kernel.c`
calls immediately after the boot rank self-test in diagnostic/certification
builds (`ZEROOS_BOOT_CERTIFICATION`, which `make check` and the booted
certification image use, or `ZEROOS_LOCK_DIAGNOSTICS`); production builds keep
the tracker dormant. Host tests enable it directly.

- **Per-context tracker.** The lock stack is a property of the executing
  context, not a CPU or the system. `struct task` embeds a
  `struct lock_tracker` (`kernel/task.h`). `task.c` binds the active tracker at
  each context switch: `dispatch_locked()` (cooperative, `task.c:1130`) and
  `task_reschedule_from_interrupt()` (IRQ dispatch, `task.c:1814`), and again
  in `task_handoff_complete()` after the assembly boundary. Before a task is
  bound (early boot on the BSP, AP startup before its idle task is dispatched)
  the per-CPU bootstrap tracker is used, keyed by `cpu_current_id()`.
- **What is detected.** `lock_tracker_acquire()` returns `-1` for a rank
  inversion (inner rank ≤ outer rank) or a recursive acquisition of an
  already-held lock, and `-2` when the 24-entry depth bound is exceeded;
  `lock_tracker_release()` returns `-1` for an out-of-order or unmatched
  release (and resynchronises the stack). Each violation is counted in
  `tracker.violations` and reported once per site through
  `spinlock_order_report()`.
- **The report can never recurse.** Reports use a lock-free serial writer
  (`lock_report_write()`, direct COM1 port I/O with a bounded spin) rather than
  `serial_write_public()`, which would take `serial_lock` and re-enter the
  tracker from mid-update. A diagnostic must not turn a recoverable ordering
  bug into a hang: after reporting, tracking continues.
- **Host test / boot coverage.** `tests/lock_core_test.c` exercises legal
  nesting, inversion, recursion, out-of-order release, unmatched release,
  sleepable/atomic accounting, the depth bound, the context policy and the
  metrics; `spinlock_rank_policy_self_test()` runs at boot.

## 4. IRQ-safe, NMI-safe and sleepable/atomic contexts

**IRQ-safe locks** (`LOCK_POLICY_IRQ_SAFE_SPINLOCKS`,
`kernel/lock_core.h`). Every task-context spinlock acquisition uses
`spin_lock_irqsave()`/`spin_unlock_irqrestore()`. A device interrupt handler
runs with interrupts disabled on its CPU (`cpu_irq_enter()`/`cpu_irq_exit()`
in `kernel/interrupts.c`), so it may only take a leaf spinlock that no
task-context path ever acquires while holding any lock of IRQ rank or above,
and never a sleepable lock (`kmutex`, `wait_queue`, `kcompletion` wait). In
practice: controllers/handlers use the device and leaf spinlocks (e.g.
`device_vector_lock` is `LOCK_RANK_LEAF`, block completion runs after the
driver drops its channel lock).

**NMI-safe restrictions** (`LOCK_POLICY_NMI_TAKES_NO_LOCKS`,
`kernel/lock_core.h`). An NMI (vector 2, IST 2 per `kernel/gdt.c`) can
interrupt code that already holds any lock, including `serial_lock`, and NMIs
cannot be masked by `spin_lock_irqsave()`. An NMI handler that took a lock
could self-deadlock on the interrupted holder with no way for that holder to
run and release. ZEROOS NMI/double-fault/machine-check handlers therefore take
**no locks at all** and only use lock-free primitives (per-CPU state reads,
atomic writes, diagnostic ring buffers); they never call into the lock tracker.
`lock_context_may_block()` returns `0` whenever `irq_depth != 0` or
`nmi_depth != 0` (per-CPU counters in `kernel/cpu.c`).

**Sleepable vs atomic contexts.** A task may block only in task context, when
it holds no spinlock, and never inside an interrupt or NMI handler
(`lock_context_may_block()`). Holding a `kmutex` while blocking is legal by
design (the tracker counts it in `sleepable_held`); holding a spinlock is not
(`spin_held`). The canonical "unlock, block, retry" patterns are
`vfs.c:vfs_wait_locked()` and `pagecache.c:pc_wait_locked()`: drop the
spinlock, `wait_queue_commit`, re-acquire and retry in the caller. Task states
are `RUNNING`/`RUNNABLE`/`BLOCKED`/`ZOMBIE` (`kernel/task.h`).

**No sleeping while holding a spinlock.** Enforced two ways:
`task_block_locked()` and `task_sleep_until()` call
`spinlock_blocking_permitted()`, which reports a violation (and still
proceeds, so the diagnostic never becomes a second hang) if the active tracker
holds any spinlock; and `tools/lock_inventory.py` statically rejects a direct
blocking call made inside a spinlock span (current findings: 0).

## 5. Generated lock inventory

Every ranked lock identity discovered by `tools/lock_inventory.py`:

<!-- BEGIN LOCK_INVENTORY -->
| File | Lock | Kind | Rank |
| --- | --- | --- | --- |
| `access.c` | `access_lock` | spin | `LOCK_RANK_ACCESS` |
| `ahci.c` | `hba->eh_event` | completion | `UNRANKED` |
| `ahci.c` | `port->lock` | spin | `LOCK_RANK_BLOCK_CHANNEL` |
| `ahci.c` | `port->recovery` | mutex | `LOCK_RANK_DRIVER_RECOVERY` |
| `block.c` | `block_table_lock` | spin | `LOCK_RANK_BLOCK_TABLE` |
| `block.c` | `device->lock` | spin | `LOCK_RANK_BLOCK_DEVICE` |
| `block.c` | `device->pool_waiters` | wait_queue | `UNRANKED` |
| `block.c` | `request->completion` | completion | `UNRANKED` |
| `block.c` | `reset_lock` | mutex | `LOCK_RANK_BLOCK_RESET` |
| `block.c` | `watchdog_event` | completion | `UNRANKED` |
| `deferred_reclaim.c` | `reclaim_lock` | spin | `LOCK_RANK_INTERNAL` |
| `elf.c` | `elf_workspace.lock` | spin | `LOCK_RANK_ELF_WORKSPACE` |
| `exec.c` | `exec_workspace.lock` | spin | `LOCK_RANK_EXEC_WORKSPACE` |
| `fb.c` | `console_lock` | spin | `LOCK_RANK_LEAF` |
| `fb.c` | `present_lock` | spin | `LOCK_RANK_LEAF` |
| `fsyscall.c` | `region_lock` | spin | `LOCK_RANK_STORAGE_NAMESPACE` |
| `input.c` | `input_lock` | spin | `LOCK_RANK_DEVICE` |
| `input.c` | `input_waiters` | wait_queue | `UNRANKED` |
| `interrupts.c` | `device_vector_lock` | spin | `LOCK_RANK_LEAF` |
| `ipc.c` | `endpoints[].receive_waiters` | wait_queue | `UNRANKED` |
| `ipc.c` | `endpoints[].send_waiters` | wait_queue | `UNRANKED` |
| `ipc.c` | `ipc_lock` | spin | `LOCK_RANK_IPC` |
| `kernel.c` | `lock` | spin | `LOCK_RANK_TEST` |
| `kernel.c` | `rw` | rwlock | `UNRANKED` |
| `kernel.c` | `serial_lock` | spin | `LOCK_RANK_SERIAL` |
| `kernel.c` | `wait_probe_queue` | wait_queue | `UNRANKED` |
| `ksync.c` | `completion->lock` | spin | `LOCK_RANK_INTERNAL` |
| `ksync.c` | `completion->waiters` | wait_queue | `UNRANKED` |
| `ksync.c` | `mutex->lock` | spin | `LOCK_RANK_INTERNAL` |
| `ksync.c` | `mutex->waiters` | wait_queue | `UNRANKED` |
| `memory.c` | `memory_lock` | spin | `LOCK_RANK_MEMORY` |
| `net_nic.c` | `net_lock` | spin | `LOCK_RANK_DEVICE` |
| `net_socket_bridge.c` | `bridge_lock` | spin | `LOCK_RANK_DEVICE` |
| `nvme.c` | `c->reset_lock` | mutex | `LOCK_RANK_DRIVER_RECOVERY` |
| `nvme.c` | `q->lock` | spin | `LOCK_RANK_BLOCK_CHANNEL` |
| `pagecache.c` | `pc_flusher_event` | completion | `UNRANKED` |
| `pagecache.c` | `pc_lock` | spin | `LOCK_RANK_PAGE_CACHE` |
| `pagecache.c` | `pc_waitq` | wait_queue | `UNRANKED` |
| `pci.c` | `pci_lock` | spin | `LOCK_RANK_DEVICE` |
| `process.c` | `process->child_waiters` | wait_queue | `UNRANKED` |
| `process.c` | `process_lock` | spin | `LOCK_RANK_PROCESS` |
| `process.c` | `processes[].child_waiters` | wait_queue | `UNRANKED` |
| `ramdisk.c` | `disk->lock` | spin | `LOCK_RANK_RAMDISK` |
| `random.c` | `fast_lock` | spin | `LOCK_RANK_RANDOM` |
| `random.c` | `random_lock` | spin | `LOCK_RANK_RANDOM` |
| `scheduler_race_stress.c` | `scheduler_race_wait_queue` | wait_queue | `UNRANKED` |
| `shmem.c` | `shmem_lock` | spin | `LOCK_RANK_IPC` |
| `storage.c` | `storage_event` | completion | `UNRANKED` |
| `sync.c` | `inner` | spin | `LOCK_RANK_RUNQUEUE` |
| `sync.c` | `lock->guard` | spin | `LOCK_RANK_INTERNAL` |
| `sync.c` | `outer` | spin | `LOCK_RANK_TASK` |
| `sync.c` | `same` | spin | `LOCK_RANK_TASK` |
| `task.c` | `runqueues[].lock` | spin | `LOCK_RANK_RUNQUEUE` |
| `task.c` | `task_lock` | spin | `LOCK_RANK_TASK` |
| `test_block.c` | `workers[].done` | completion | `UNRANKED` |
| `test_fs.c` | `workers[].done` | completion | `UNRANKED` |
| `thread.c` | `thread_lock` | spin | `LOCK_RANK_THREAD` |
| `tlb.c` | `tlb_lock` | spin | `LOCK_RANK_TLB` |
| `vfs.c` | `files[].pos_lock` | mutex | `LOCK_RANK_STORAGE_FILE` |
| `vfs.c` | `slot->lock` | mutex | `LOCK_RANK_STORAGE_INODE` |
| `vfs.c` | `vfs_lock` | spin | `LOCK_RANK_STORAGE_VFS_REF` |
| `vfs.c` | `vfs_mount_lock` | mutex | `LOCK_RANK_STORAGE_MOUNT` |
| `vfs.c` | `vfs_ns_lock` | mutex | `LOCK_RANK_STORAGE_NAMESPACE` |
| `vfs.c` | `vfs_waitq` | wait_queue | `UNRANKED` |
| `wait.c` | `queue->lock` | spin | `LOCK_RANK_WAIT_QUEUE` |
| `zjfs.c` | `fs->lock` | mutex | `LOCK_RANK_STORAGE_FS` |
<!-- END LOCK_INVENTORY -->

## 6. Generated nesting graph

Every outer → inner lock pair found by the audit (including function-pointer
dispatch edges resolved through the ops tables), with the first call site:

<!-- BEGIN LOCK_NESTING -->
| Outer lock | Rank | Inner lock | Rank | First call site |
| --- | --- | --- | --- | --- |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `ahci.c:ahci_port_recover->ahci_comreset` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `ahci.c:ahci_port_recover->ahci_comreset` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `task.c:task_lock` | `LOCK_RANK_TASK` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `ahci.c:ahci_port_recover->ahci_complete_list` |
| `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `block.c:block_watchdog_scan->klog` |
| `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `block.c:block_watchdog_scan->klog` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `ahci.c:port->recovery` | `LOCK_RANK_DRIVER_RECOVERY` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `block.c:block_reset_device->nvme_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `task.c:task_lock` | `LOCK_RANK_TASK` | `block.c:block_reset_device->ahci_reset` |
| `block.c:reset_lock` | `LOCK_RANK_BLOCK_RESET` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `block.c:block_reset_device->ahci_reset` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `elf.c:elf_workspace.lock` | `LOCK_RANK_ELF_WORKSPACE` | `exec.c:exec_spawn->elf_load_image` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `exec.c:exec_spawn->thread_create_user` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `exec.c:exec_spawn->thread_create_user` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `exec.c:exec_spawn->elf_load_image` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `process.c:process_lock` | `LOCK_RANK_PROCESS` | `exec.c:exec_spawn->elf_load_image` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `random.c:random_lock` | `LOCK_RANK_RANDOM` | `exec.c:exec_spawn->aslr_plan_stack` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `exec.c:exec_spawn->thread_create_user` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `task.c:task_lock` | `LOCK_RANK_TASK` | `exec.c:exec_spawn->thread_create_user` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `thread.c:thread_lock` | `LOCK_RANK_THREAD` | `exec.c:exec_spawn->thread_create_user` |
| `exec.c:exec_workspace.lock` | `LOCK_RANK_EXEC_WORKSPACE` | `tlb.c:tlb_lock` | `LOCK_RANK_TLB` | `exec.c:exec_spawn->elf_load_image` |
| `ipc.c:ipc_lock` | `LOCK_RANK_IPC` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `ipc.c:ipc_create_kind->capability_drop_locked` |
| `ipc.c:ipc_lock` | `LOCK_RANK_IPC` | `task.c:task_lock` | `LOCK_RANK_TASK` | `ipc.c:ipc_create_kind->capability_drop_locked` |
| `ipc.c:ipc_lock` | `LOCK_RANK_IPC` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `ipc.c:ipc_create_kind->capability_drop_locked` |
| `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `kernel.c:serial_write_public->fb_console_write` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `nvme.c:nvme_reset->klog` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `nvme.c:nvme_reset->klog` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `task.c:task_lock` | `LOCK_RANK_TASK` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `nvme.c:c->reset_lock` | `LOCK_RANK_DRIVER_RECOVERY` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `nvme.c:nvme_reset->nvme_fail_outstanding` |
| `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `pagecache.c:pc_alloc_frame->pc_wait_locked` |
| `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `pagecache.c:pc_alloc_frame->pc_wait_locked` |
| `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `pagecache.c:pc_get->page_free` |
| `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `pagecache.c:pc_alloc_frame->pc_wait_locked` |
| `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `task.c:task_lock` | `LOCK_RANK_TASK` | `pagecache.c:pc_alloc_frame->pc_wait_locked` |
| `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `pagecache.c:pc_alloc_frame->pc_wait_locked` |
| `process.c:process_lock` | `LOCK_RANK_PROCESS` | `thread.c:thread_lock` | `LOCK_RANK_THREAD` | `process.c:process_thread_attach->thread_attachable_to_process` |
| `process.c:process_lock` | `LOCK_RANK_PROCESS` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `process.c:process_debug_validate->wait_queue_count` |
| `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `ramdisk.c:ramdisk_execute->ramdisk_log_clear` |
| `shmem.c:shmem_lock` | `LOCK_RANK_IPC` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `shmem.c:shmem_create->page_alloc_zero` |
| `task.c:task_lock` | `LOCK_RANK_TASK` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `task.c:task_debug_validate->task_validate_table` |
| `task.c:task_lock` | `LOCK_RANK_TASK` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `task.c:task_debug_validate->task_validate_table` |
| `task.c:task_lock` | `LOCK_RANK_TASK` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `task.c:task_scheduler_tick->reap_zombies_locked` |
| `task.c:task_lock` | `LOCK_RANK_TASK` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `task.c:task_block_locked->runqueue_remove_locked` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `task.c:task_lock` | `LOCK_RANK_TASK` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:files[].pos_lock` | `LOCK_RANK_STORAGE_FILE` | `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `vfs.c:vfs_read->vfs_do_read` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `task.c:task_lock` | `LOCK_RANK_TASK` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `vfs.c:vfs_ftruncate->zjop_set_size` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `fsyscall.c:fs_mmap->pc_get` |
| `vfs.c:slot->lock` | `LOCK_RANK_STORAGE_INODE` | `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `fsyscall.c:fs_mmap->zjop_map_page` |
| `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `vfs.c:vfs_iget->vfs_wait_locked` |
| `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `vfs.c:vfs_iget->vfs_wait_locked` |
| `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `vfs.c:vfs_iget->vfs_wait_locked` |
| `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `task.c:task_lock` | `LOCK_RANK_TASK` | `vfs.c:vfs_iget->vfs_wait_locked` |
| `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `vfs.c:vfs_iget->vfs_wait_locked` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `task.c:task_lock` | `LOCK_RANK_TASK` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_mount_lock` | `LOCK_RANK_STORAGE_MOUNT` | `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `vfs.c:vfs_sync_all->vfs_writeback_sb` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `task.c:task_lock` | `LOCK_RANK_TASK` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `vfs.c:vfs_link->vfs_resolve` |
| `vfs.c:vfs_ns_lock` | `LOCK_RANK_STORAGE_NAMESPACE` | `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `vfs.c:vfs_link->vfs_resolve` |
| `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `wait.c:wait_queue_wake_all->task_wake` |
| `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `task.c:task_lock` | `LOCK_RANK_TASK` | `wait.c:wait_queue_wake_all->task_wake` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `ahci.c:port->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `block.c:device->lock` | `LOCK_RANK_BLOCK_DEVICE` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `fb.c:console_lock` | `LOCK_RANK_LEAF` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `kernel.c:serial_lock` | `LOCK_RANK_SERIAL` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `memory.c:memory_lock` | `LOCK_RANK_MEMORY` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `nvme.c:q->lock` | `LOCK_RANK_BLOCK_CHANNEL` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `pagecache.c:pc_lock` | `LOCK_RANK_PAGE_CACHE` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `ramdisk.c:disk->lock` | `LOCK_RANK_RAMDISK` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `task.c:runqueues[].lock` | `LOCK_RANK_RUNQUEUE` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `task.c:task_lock` | `LOCK_RANK_TASK` | `zjfs.c:zj_close->zj_commit_locked` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `vfs.c:vfs_lock` | `LOCK_RANK_STORAGE_VFS_REF` | `zjfs.c:zj_open->zj_process_orphans` |
| `zjfs.c:fs->lock` | `LOCK_RANK_STORAGE_FS` | `wait.c:queue->lock` | `LOCK_RANK_WAIT_QUEUE` | `zjfs.c:zj_close->zj_commit_locked` |
<!-- END LOCK_NESTING -->

## 7. Memory ordering

ZEROOS targets x86-64. The architecture is TSO (store-store and load-load
ordered; only store→load may reorder), but the kernel does not rely on that for
cross-CPU publication: it states its own contract with the GCC `__atomic_*`
builtins and the audit counts every ordered site.

- **Lock acquire/release**: `spin_try_lock()` uses
  `__atomic_compare_exchange_n(..., __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)`;
  `spin_unlock()` uses `__atomic_store_n(..., __ATOMIC_RELEASE)`.
- **Public atomic helpers (`kernel/sync.c`)**: `atomic_u64_load` is
  `__ATOMIC_ACQUIRE`, `atomic_u64_store` is `__ATOMIC_RELEASE`,
  `atomic_u64_fetch_add`/`sub` are `__ATOMIC_ACQ_REL`.
- **Statistics and spin probing**: `__ATOMIC_RELAXED` (a counter that publishes
  nothing, or a spin probe that re-checks the lock; the acquire already orders
  the critical section).
- **No `__ATOMIC_SEQ_CST` anywhere**: no site needs a total order across all
  CPUs. The audit row below reports "forbidden `__ATOMIC_SEQ_CST` sites: 0".
- **Other publications**: `kernel/smp.c` uses release store/acquire load for
  CPU state and generation tokens; `kernel/task.c`/`kernel/process.c`/others
  publish `current_tasks[]`, `online`, task states and reference counts with
  acquire/release. `kernel/lock_core.h`'s tracker is per-context and protected
  by the caller's critical section, so it needs no atomics.

### Weak-memory-order SMP test

`weak_order_writer()` / `weak_order_reader()` in `kernel/kernel.c` run the
classic message-passing litmus at boot: the writer does `data = round; release
flag = round`, the reader acquire-loads `flag` and then loads `data`. On a
multi-vCPU boot (`-smp 2`, `-smp 4` in CI) the two tasks are pinned to CPU 0
and CPU 1 respectively; both sides yield cooperatively so a single-CPU boot
completes it too. The reader must observe `data == round` on all 128 rounds; a
mismatch panics in certification builds. A second, `__ATOMIC_RELAXED` phase is
reported as hardware evidence only (on x86-64 TSO it normally also passes; a
miss would be evidence of store-load reordering, not a kernel bug). Boot
markers:

```
ZEROOS: weak-order SMP message-passing test: rounds=128 observed=128 relaxed_rounds=128 relaxed_observed=128 cpus=<N>.
ZEROOS: weak-order SMP message-passing test passed.
```

In CI the `-smp 4` boot greps for these markers; they are negative-gated by
`never:ZEROOS PANIC:`.

## 8. Contention metrics

Per-lock contention is counted in `struct spinlock::contention` (incremented
on every failed try-lock, read by `spinlock_contention_count()`). The tracker
adds system-wide counters, exposed in `kernel/sync.h`:

- `spinlock_metrics(struct lock_metrics_snapshot *out)` fills: `acquisitions`,
  `contentions` (failed try-locks), `violations`, `overflows`,
  `stall_reports`, `max_depth`, `spin_held`, `sleepable_held`.
- `spinlock_metrics_contentions()`, `spinlock_metrics_slow_locks()` (an
  acquisition preceded by a busy-wait), `spinlock_metrics_stall_reports()`.
- `kmutex_contention()` (`kernel/ksync.c`) counts `struct kmutex::contended`.

Counters use `__ATOMIC_RELAXED`: they are statistics and publish nothing.
`tests/lock_core_test.c` asserts the counters move when a try-lock fails and
when an inversion occurs.

## 9. Deadlock detection / watchdog (diagnostic builds)

Three layers, all reporting through the lock-free writer and all active when
`spinlock_set_diagnostics(1)` is on:

1. **Rank inversion / recursion / out-of-order release** — immediate, at the
   offending acquisition/release (section 3).
2. **Spin-stall watchdog** — `spin_lock()` counts `pause` iterations while
   waiting on a lock; every `LOCK_SPIN_WATCHDOG_PAUSE_LIMIT` pauses
   (`2^24`) it increments `stall_reports` and reports once with the lock's rank
   and the waiting context's depth. The caller that already holds the
   offending lock is the likely holder on a single CPU; on SMP the rank names
   the likely loser. The spin continues (aborting would leave kernel state
   mid-update).
3. **Held-spinlock-across-ticks watchdog** — `task_scheduler_tick()`
   (`kernel/task.c`, 100 Hz PIT via `timer_ticks()`) increments
   `task->lock_wait_since` while the running task holds a spinlock
   (`tracker.spin_held != 0`); at `ZEROOS_LOCK_HOLD_TICK_LIMIT` (200 ticks,
   2 s) it reports `task held a spinlock across ticks` with the outermost held
   rank and the depth. A spinlock is never legitimately held across a block,
   so this only fires on a stalled or buggy holder.

The watchdog timing source is `timer_ticks()` (PIT, 100 Hz); it never uses the
TSC path, which is only valid when `ZEROOS_CPU_FEATURE_INVARIANT_TSC` is set.

## 10. Generated atomic-order audit and audit summary

<!-- BEGIN ATOMIC_ORDERS -->
| Memory order | Sites | Why it is used |
| --- | --- | --- |
| `__ATOMIC_ACQUIRE` | 63 | load side of a lock-free publication / lock acquire |
| `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE` | 11 | acquire load with an acquire failure order: the caller re-checks the loaded value before using it |
| `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE` | 1 | unreviewed |
| `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE` | 1 | unreviewed |
| `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE` | 1 | unreviewed |
| `__ATOMIC_ACQUIRE,__ATOMIC_RELAXED` | 1 | spinlock try-lock compare-exchange: acquire on success, relaxed on the failed probe |
| `__ATOMIC_ACQ_REL` | 20 | read-modify-write that both observes and publishes |
| `__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE` | 5 | compare-exchange that observes and publishes on success and re-reads on failure |
| `__ATOMIC_RELAXED` | 48 | statistics counters and spin probing that publish nothing |
| `__ATOMIC_RELEASE` | 47 | lock-free publication / lock release store |

- `__ATOMIC_ACQUIRE`: `kernel/cpu.c:364` `__atomic_load_n`, `kernel/deferred_reclaim.c:38` `__atomic_load_n`, `kernel/fb.c:515` `__atomic_load_n`, `kernel/fb.c:538` `__atomic_load_n`, `kernel/fb.c:580` `__atomic_load_n`, `kernel/fpu.c:68` `__atomic_load_n`, `kernel/fpu.c:85` `__atomic_load_n`, `kernel/fpu.c:110` `__atomic_load_n`, `kernel/interrupts.c:100` `__atomic_load_n`, `kernel/interrupts.c:344` `__atomic_load_n`, `kernel/interrupts.c:360` `__atomic_load_n`, `kernel/interrupts.c:444` `__atomic_load_n`, `kernel/kernel.c:547` `__atomic_load_n`, `kernel/power.c:253` `__atomic_load_n`, `kernel/proc_accounting.c:18` `__atomic_load_n`, `kernel/proc_accounting.c:177` `__atomic_load_n`, `kernel/scheduler.c:31` `__atomic_load_n`, `kernel/scheduler_race_stress.c:167` `__atomic_load_n`, `kernel/scheduler_race_stress.c:183` `__atomic_load_n`, `kernel/scheduler_race_stress.c:239` `__atomic_load_n`, `kernel/scheduler_race_stress.c:339` `__atomic_load_n`, `kernel/scheduler_race_stress.c:340` `__atomic_load_n`, `kernel/scheduler_race_stress.c:514` `__atomic_load_n`, `kernel/scheduler_race_stress.c:882` `__atomic_load_n`, `kernel/scheduler_race_stress.c:885` `__atomic_load_n`, `kernel/scheduler_stress.c:193` `__atomic_load_n`, `kernel/shutdown.c:49` `__atomic_load_n`, `kernel/shutdown.c:57` `__atomic_load_n`, `kernel/shutdown.c:61` `__atomic_load_n`, `kernel/smp.c:57` `__atomic_load_n`, `kernel/smp.c:433` `__atomic_load_n`, `kernel/smp.c:469` `__atomic_load_n`, `kernel/smp.c:501` `__atomic_load_n`, `kernel/smp.c:535` `__atomic_load_n`, `kernel/storage/block.c:1245` `__atomic_load_n`, `kernel/storage/block.c:1261` `__atomic_load_n`, `kernel/storage/pagecache.c:562` `__atomic_load_n`, `kernel/storage/storage.c:355` `__atomic_load_n`, `kernel/sync.c:497` `__atomic_load_n`, `kernel/task.c:399` `__atomic_load_n`, `kernel/task.c:441` `__atomic_load_n`, `kernel/task.c:958` `__atomic_load_n`, `kernel/task.c:960` `__atomic_load_n`, `kernel/task.c:1183` `__atomic_load_n`, `kernel/task.c:2051` `__atomic_load_n`, `kernel/task.c:2312` `__atomic_load_n`, `kernel/task.c:2406` `__atomic_load_n`, `kernel/task.c:2418` `__atomic_load_n`, `kernel/task.c:2443` `__atomic_load_n`, `kernel/task.c:2494` `__atomic_load_n`, `kernel/task.c:2540` `__atomic_load_n`, `kernel/task.c:2562` `__atomic_load_n`, `kernel/task.c:2648` `__atomic_load_n`, `kernel/task.c:2655` `__atomic_load_n`, `kernel/task.c:2682` `__atomic_load_n`, `kernel/tlb.c:171` `__atomic_load_n`, `kernel/tlb.c:180` `__atomic_load_n`, `kernel/tlb.c:286` `__atomic_load_n`, `kernel/tlb.c:313` `__atomic_load_n`, `kernel/tlb.c:322` `__atomic_load_n`, `kernel/tlb.c:327` `__atomic_load_n`, `kernel/vmm.c:22` `__atomic_load_n`, `kernel/vmm.c:1093` `__atomic_load_n`
- `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE`: `kernel/scheduler_race_stress.c:218` `__atomic_load_n`, `kernel/scheduler_race_stress.c:356` `__atomic_load_n`, `kernel/scheduler_race_stress.c:364` `__atomic_load_n`, `kernel/scheduler_race_stress.c:496` `__atomic_load_n`, `kernel/scheduler_race_stress.c:845` `__atomic_load_n`, `kernel/scheduler_race_stress.c:859` `__atomic_load_n`, `kernel/scheduler_race_stress.c:1194` `__atomic_load_n`, `kernel/task.c:1004` `__atomic_load_n`, `kernel/task.c:2394` `__atomic_load_n`, `kernel/user.c:2157` `__atomic_load_n`, `kernel/user.c:2172` `__atomic_load_n`
- `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE`: `kernel/interrupts.c:88` `__atomic_load_n`
- `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE`: `kernel/scheduler_race_stress.c:1209` `__atomic_load_n`
- `__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE`: `kernel/interrupts.c:149` `__atomic_load_n`
- `__ATOMIC_ACQUIRE,__ATOMIC_RELAXED`: `kernel/sync.c:363` `__atomic_compare_exchange_n`
- `__ATOMIC_ACQ_REL`: `kernel/fb.c:530` `__atomic_fetch_add`, `kernel/fb.c:534` `__atomic_sub_fetch`, `kernel/power.c:271` `__atomic_exchange_n`, `kernel/scheduler_race_stress.c:160` `__atomic_fetch_or`, `kernel/scheduler_stress.c:67` `__atomic_fetch_or`, `kernel/scheduler_stress.c:100` `__atomic_fetch_or`, `kernel/shutdown.c:270` `__atomic_exchange_n`, `kernel/smp.c:221` `__atomic_fetch_add`, `kernel/smp.c:537` `__atomic_fetch_sub`, `kernel/storage/ahci.c:428` `__atomic_fetch_or`, `kernel/storage/ahci.c:429` `__atomic_fetch_or`, `kernel/storage/ahci.c:553` `__atomic_exchange_n`, `kernel/storage/ahci.c:558` `__atomic_exchange_n`, `kernel/storage/block.c:344` `__atomic_fetch_add`, `kernel/storage/block.c:347` `__atomic_fetch_sub`, `kernel/sync.c:505` `__atomic_fetch_add`, `kernel/sync.c:509` `__atomic_fetch_sub`, `kernel/task.c:777` `__atomic_fetch_or`, `kernel/tlb.c:334` `__atomic_fetch_or`, `kernel/tlb.c:349` `__atomic_fetch_or`
- `__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE`: `kernel/kernel.c:1288` `__atomic_compare_exchange_n`, `kernel/proc_accounting.c:27` `__atomic_compare_exchange_n`, `kernel/proc_accounting.c:39` `__atomic_compare_exchange_n`, `kernel/proc_accounting.c:107` `__atomic_compare_exchange_n`, `kernel/proc_accounting.c:187` `__atomic_compare_exchange_n`
- `__ATOMIC_RELAXED`: `kernel/interrupts.c:69` `__atomic_store_n`, `kernel/interrupts.c:70` `__atomic_store_n`, `kernel/interrupts.c:71` `__atomic_store_n`, `kernel/interrupts.c:72` `__atomic_store_n`, `kernel/interrupts.c:134` `__atomic_store_n`, `kernel/interrupts.c:135` `__atomic_store_n`, `kernel/interrupts.c:136` `__atomic_store_n`, `kernel/interrupts.c:137` `__atomic_store_n`, `kernel/interrupts.c:138` `__atomic_store_n`, `kernel/interrupts.c:139` `__atomic_store_n`, `kernel/interrupts.c:140` `__atomic_store_n`, `kernel/kernel.c:1339` `__atomic_store_n`, `kernel/kernel.c:1340` `__atomic_store_n`, `kernel/kernel.c:1369` `__atomic_store_n`, `kernel/kernel.c:1370` `__atomic_store_n`, `kernel/kernel.c:1374` `__atomic_load_n`, `kernel/kernel.c:1384` `__atomic_load_n`, `kernel/storage/block.c:526` `__atomic_fetch_add`, `kernel/storage/block.c:1204` `__atomic_fetch_add`, `kernel/storage/pagecache.c:297` `__atomic_fetch_add`, `kernel/storage/pagecache.c:564` `__atomic_fetch_add`, `kernel/storage/pagecache.c:573` `__atomic_fetch_add`, `kernel/storage/vfs.c:59` `__atomic_fetch_add`, `kernel/storage/vfs.c:718` `__atomic_fetch_add`, `kernel/storage/vfs.c:782` `__atomic_fetch_add`, `kernel/sync.c:194` `__atomic_fetch_add`, `kernel/sync.c:198` `__atomic_fetch_add`, `kernel/sync.c:205` `__atomic_load_n`, `kernel/sync.c:208` `__atomic_load_n`, `kernel/sync.c:215` `__atomic_load_n`, `kernel/sync.c:219` `__atomic_load_n`, `kernel/sync.c:223` `__atomic_load_n`, `kernel/sync.c:308` `__atomic_add_fetch`, `kernel/sync.c:368` `__atomic_fetch_add`, `kernel/sync.c:382` `__atomic_load_n`, `kernel/sync.c:408` `__atomic_load_n`, `kernel/sync.c:493` `__atomic_store_n`, `kernel/task.c:97` `__atomic_store_n`, `kernel/task.c:99` `__atomic_store_n`, `kernel/task.c:101` `__atomic_store_n`, `kernel/task.c:110` `__atomic_store_n`, `kernel/task.c:112` `__atomic_store_n`, `kernel/task.c:131` `__atomic_load_n`, `kernel/task.c:134` `__atomic_load_n`, `kernel/task.c:136` `__atomic_load_n`, `kernel/task.c:1881` `__atomic_load_n`, `kernel/task.c:1884` `__atomic_load_n`, `kernel/task.c:1888` `__atomic_load_n`
- `__ATOMIC_RELEASE`: `kernel/cpu.c:343` `__atomic_store_n`, `kernel/cpu.c:353` `__atomic_store_n`, `kernel/crc.c:21` `__atomic_store_n`, `kernel/fb.c:522` `__atomic_store_n`, `kernel/fb.c:584` `__atomic_store_n`, `kernel/fpu.c:58` `__atomic_store_n`, `kernel/fpu.c:60` `__atomic_store_n`, `kernel/fpu.c:92` `__atomic_store_n`, `kernel/fpu.c:104` `__atomic_store_n`, `kernel/interrupts.c:59` `__atomic_store_n`, `kernel/interrupts.c:60` `__atomic_store_n`, `kernel/interrupts.c:62` `__atomic_store_n`, `kernel/interrupts.c:64` `__atomic_add_fetch`, `kernel/interrupts.c:79` `__atomic_store_n`, `kernel/interrupts.c:83` `__atomic_store_n`, `kernel/interrupts.c:145` `__atomic_store_n`, `kernel/interrupts.c:163` `__atomic_store_n`, `kernel/interrupts.c:165` `__atomic_store_n`, `kernel/interrupts.c:364` `__atomic_store_n`, `kernel/interrupts.c:366` `__atomic_store_n`, `kernel/interrupts.c:368` `__atomic_store_n`, `kernel/interrupts.c:370` `__atomic_store_n`, `kernel/interrupts.c:507` `__atomic_store_n`, `kernel/interrupts.c:521` `__atomic_store_n`, `kernel/power.c:308` `__atomic_store_n`, `kernel/proc_accounting.c:92` `__atomic_store_n`, `kernel/scheduler_stress.c:146` `__atomic_store_n`, `kernel/shutdown.c:53` `__atomic_store_n`, `kernel/shutdown.c:88` `__atomic_store_n`, `kernel/shutdown.c:280` `__atomic_store_n`, `kernel/shutdown.c:302` `__atomic_store_n`, `kernel/shutdown.c:304` `__atomic_store_n`, `kernel/smp.c:53` `__atomic_store_n`, `kernel/storage/storage.c:338` `__atomic_store_n`, `kernel/sync.c:403` `__atomic_store_n`, `kernel/sync.c:501` `__atomic_store_n`, `kernel/task.c:2429` `__atomic_store_n`, `kernel/task.c:2512` `__atomic_store_n`, `kernel/task.c:2513` `__atomic_store_n`, `kernel/task.c:2515` `__atomic_store_n`, `kernel/task.c:2529` `__atomic_store_n`, `kernel/task.c:2643` `__atomic_store_n`, `kernel/tlb.c:149` `__atomic_store_n`, `kernel/tlb.c:183` `__atomic_store_n`, `kernel/tlb.c:351` `__atomic_fetch_or`, `kernel/vmm.c:203` `__atomic_store_n`, `kernel/vmm.c:1095` `__atomic_store_n`

Forbidden `__ATOMIC_SEQ_CST` sites: 0

Non-irqsave `spin_lock(&...)` call sites (interrupts already disabled by the caller, or in an IRQ handler):

- `kernel/task.c:1015`
- `kernel/task.c:1036`
- `kernel/task.c:1103`
- `kernel/task.c:1136`
- `kernel/task.c:1648`
- `kernel/task.c:1675`
- `kernel/task.c:1706`
- `kernel/task.c:1790`
- `kernel/task.c:1893`
- `kernel/task.c:1955`
- `kernel/task.c:2018`
- `kernel/task.c:2075`
- `kernel/task.c:2091`
- `kernel/task.c:2454`
- `kernel/task.c:2572`
- `kernel/task.c:2603`

Sleep-under-spinlock findings: 0
Rank inversions: 0
Unranked initialisers: 0; conflicting ranks: 0
<!-- END ATOMIC_ORDERS -->

Regenerate this section with `python3 tools/lock_inventory.py --write`. The
command fails (exit status 1) on any unranked initialiser, unresolved lock
expression, rank inversion or sleep-under-spinlock finding, so the document and
the audit cannot drift apart silently.
