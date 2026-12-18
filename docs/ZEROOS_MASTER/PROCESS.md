# ZEROOS Process and Thread Architecture

## Purpose

ZEROOS now separates the higher-level process resource container from the
lower-level task scheduler context.

The process owns:
- process identity (PID)
- parent/child relationships
- the private address-space root
- process lifecycle state
- thread membership and thread counts
- explicit thread/child/address-space resource ceilings
- process exit status

The thread owns:
- thread identity (TID)
- owning process
- thread lifecycle state
- entry function and argument
- the association to its scheduler task
- thread exit status

The scheduler task remains the low-level execution context used by the
scheduler and context-switch implementation. The current tree also has a
versioned syscall ABI and a Ring-3 path for validated static ELF processes;
process/thread ownership remains separate from the low-level task state.

## Process identity

PIDs are 64-bit generation-tagged handles.

The low 16 bits encode the process-table slot plus one. The upper bits encode a
generation counter.

Therefore a process that is reaped and later reuses the same table slot gets a
different PID. process_lookup() validates both the slot and generation.

The generation counter is never reset when a descriptor is reaped. When it
reaches its maximum representable value, that slot is permanently unavailable
instead of wrapping and revalidating stale handles.

## Thread identity

TIDs use the same generation-tagged handle scheme independently of PIDs.

Thread IDs therefore cannot collide merely because a thread descriptor slot is
reused, and a previously valid TID is rejected after the descriptor is reaped.

The scheduler's legacy task ID remains separate from the public thread ID. The
thread stores the scheduler task ID as the low-level execution association.

## Parent and child ownership

Processes form an intrusive parent/child tree:

    parent
      |
      +-- child
      +-- child
      `-- child

A parent owns the child relationship until the child process is reaped.
Reaping removes the child from the parent's list and decrements the parent's
child count.

Concurrent waiters use an exclusive child-reap claim. The claim is acquired
under `process_lock` only after the parent/child chain, generation-tagged PID,
zombie state, and zero lifetime references are validated. A second waiter
cannot claim the same zombie or detach its thread list concurrently. A waiter
that cannot claim an existing child publishes itself on the parent's child
wait queue; cancellation and successful unlink both wake those waiters.
A PID-zero wait scans for any unclaimed zombie child rather than assuming the
first linked child is the only candidate.

The legacy `process_find_child()` result is a borrowed diagnostic pointer,
not a lifetime pin. It must not be retained across concurrent wait/reap
operations. Destructive callers use `process_child_reap_claim()` and release
an unsuccessful claim with `process_reap_cancel()`.

The current implementation does not yet implement orphan adoption, process
groups, sessions, or signals.

## Address-space ownership

Every process created through process_create() receives a dedicated
struct vmm_space.

The VMM currently gives each space a private user PML4 slot while sharing the
kernel mapping root used by the existing bootstrap architecture. The process
object is the lifecycle owner of that address-space root and destroys it
during process reaping. Reaping refuses to publish the slot as unused if the
root is still active; the caller must first activate the kernel root. This
prevents an active CR3 root from being invalidated or its page tables leaked
through a failed teardown.

The process-owned `process_address_space_map_page()` and
`process_address_space_unmap_page()` wrappers are the accounting boundary for
private user mappings. They require the mapping to use the isolated user PML4
slot, retain/release physical-page ownership through the VMM, and keep
`resident_pages` equal to the VMM's owned mapping count. The
`process_address_space_is_user_range()` check is used by current syscall,
user-copy, and user-thread validation paths. Recoverable demand mapping is not
implemented; invalid accesses fail closed. Reaping refuses an accounting
mismatch and tears down the private root only after the process is no longer
running.

Static ELF loading/spawn and bounded user-stack construction are implemented
through the process/exec path. Demand paging and recoverable page-fault-driven
mapping remain outside the current contract; the existing address-space code
uses explicit mappings and fail-closed fault behavior.

## Resource limits

Every live process has nonzero explicit ceilings for threads, children and
address-space pages. `process_thread_reserve()` and `process_create()` enforce
the corresponding ceilings before publication; the address-space mapping
wrappers enforce the page ceiling before allocating page tables or retaining a
physical page. Lowering a limit below current usage is rejected. The limits
are scheduler/storage-independent policy data, so later service/resource
governance can expose them without changing process identity or lifetime
semantics.

## Thread creation

thread_create_kernel() is the canonical process-owned kernel-thread creation
path at this stage.

Creation sequence:

    reserve process thread slot
             |
             v
    reserve thread descriptor
             |
             v
    disable current-thread preemption
             |
             v
    create scheduler task
             |
             v
    bind task -> thread
             |
             v
    attach thread to process
             |
             v
    re-enable preemption

Preemption is disabled around the task/ownership publication boundary so a
timer interrupt cannot run a newly created task before its process/thread
links are complete.

The primitive intentionally requires an already-running schedulable kernel
thread as its caller. Ring-3 user threads are created through the separate
`thread_create_user()` path after the process address space, executable entry,
user stack, and per-task kernel stack have been validated.

## Thread lifecycle

A thread's association to its scheduler task (`task->thread`) is a link, not
an ownership claim, and is valid only while the thread is live. At
`thread_exit()` the link is cleared at the lifetime boundary before the
thread becomes reapable, so a reaped-and-reused thread slot can never be
reached through a stale task link. PID/TID generation tags and the task
association never pin a thread object alive: reaping is explicit
(`thread_reap()` / `process_reap()`), and the scheduler task's own zombie
reclamation is independent.

The current thread lifecycle is:

    UNUSED
       |
       v
      NEW
       |
       v
   RUNNABLE
       |
       v
    RUNNING
       |
       v
    ZOMBIE
       |
       v
    UNUSED

The low-level task can independently move through the scheduler's existing
RUNNABLE/RUNNING/BLOCKED/ZOMBIE states. The thread object records the
higher-level process/thread lifecycle without changing the proven scheduler
state machine.

When the final live thread exits:
- the thread becomes a zombie;
- the process live-thread count reaches zero;
- the process records the exit status;
- the process becomes PROCESS_ZOMBIE.

Thread descriptors are reaped separately. A process cannot be reaped until
all of its thread descriptors have been detached and it has no children.

## Reaping

Thread reaping:
- requires a zombie thread;
- requires the scheduler task association to be gone;
- removes the thread from its process;
- returns the thread exit status;
- resets the descriptor while retaining its generation.

Process reaping:
- requires PROCESS_ZOMBIE;
- requires zero live threads;
- requires zero retained thread descriptors;
- requires no thread creation in progress;
- requires no children;
- removes the process from its parent's child list;
- destroys the process address-space root;
- resets the descriptor while retaining its generation.

This explicit ordering avoids freeing process resources while a thread or
child still owns a reference to them.

## Locking and concurrency

process_lock protects process-table state and parent/child/thread-membership
metadata.

thread_lock protects thread-table identity and descriptor allocation.

The current creation path deliberately releases thread_lock before acquiring
process_lock, so the two table locks do not form a lock cycle. The scheduler
task lock remains owned by the task subsystem.

The tree includes an SMP bring-up boundary (ACPI/MADT discovery, AP trampoline,
per-CPU records and GDT/TSS/IDT installation, and startup/failed-IPI handling).
That is not equivalent to a fully SMP-certified scheduler: per-CPU scheduling,
complete device-IRQ ownership, long-duration multi-vCPU stress, and physical
multiprocessor validation remain open gates. Process and thread ownership is
kept separate from scheduler task ownership so those gates can be completed
without conflating the state machines.

## Current limitations

This is a working but deliberately bounded process/userspace ABI, not a complete
Unix/POSIX process model. The current tree implements Ring-3 entry, explicit
user stacks, static ELF loading/spawn, bounded argv/envp/auxv setup, validated
syscall copies, child wait/reap (including nonblocking and timeout modes),
process/thread exit and fail-closed user-fault termination. The VFS layer has
per-process descriptor tables and cleanup; basic uid/gid credentials and
rights-bearing IPC handles also exist outside the process object itself.

Still missing or limited:
- in-place process-image replacement (`execve`-style) and a dynamic linker;
- demand paging, recoverable page-fault mapping, and broad virtual-memory
  policies such as ASLR/COW;
- process groups, sessions, orphan adoption, job control, and POSIX signals;
- a general security-principal/capability model beyond the existing credential
  checks and explicit IPC handle rights;
- inherited descriptors across `SPAWN` (the VFS contract intentionally does
  not inherit them);
- structured user-fault reporting and application-level signal delivery.

Wait queues, blocking child wait, cancellation/wakeup, and Ring-3 exception
containment are implemented paths, not future work. Their guarantees are
limited to the current APIs and tests; they do not imply full process-model or
SMP certification.

## Certification

The runtime self-test exercises:
- process creation and PID lookup
- parent/child linkage
- private per-process address-space creation
- kernel-thread creation
- thread-to-process ownership
- thread exit and zombie state
- thread reaping
- process zombie transition
- process child unlinking
- process reaping
- stale PID/TID invalidation after reap
- descriptor reuse with generation-changing PID/TID values

CI requires the process/thread pass markers in addition to the existing
scheduler certification markers.