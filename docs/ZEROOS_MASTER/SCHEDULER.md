# ZEROOS Task, Scheduler, Idle, and Wait-Queue Architecture

ZEROOS has a kernel-task context layer, a bounded scheduler, a permanent idle
task, and scheduler-owned blocking/wakeup primitives.

## Task model

Each task contains a stable ID, lifecycle state, saved kernel stack pointer,
one allocator-backed 16-KiB (four-page) kernel stack with guard checks, its
aligned TSS.RSP0 value, entry function, opaque argument, and intrusive
wait-list links. States are UNUSED,
RUNNABLE, RUNNING, BLOCKED, and ZOMBIE. Before every context handoff the
selected task's kernel stack top is published to the runtime TSS, making the
stack ownership boundary explicit for Ring-3 privilege transitions and kernel entry.

Slot zero is the bootstrap execution context. Slot one is a permanent idle task.
Ordinary kernel tasks use the remaining slots.

## Context switching

kernel/context.S provides the single scheduler handoff primitive
`context_switch_ex(old_sp, new_sp, new_frame)`. It saves RBP, RBX, R12-R15
and the return address on the outgoing task's kernel stack and then resumes
the successor through either resumable context form:

- `new_frame != 0`: the successor was preempted and owns a live hardware
  interrupt frame on its own stack; the frame is resumed with the
  architectural pop/iretq sequence and the frame pointer is consumed
  (retired) at the exact moment the handoff takes ownership of it.
- `new_frame == 0`: the successor suspended cooperatively; its callee-saved
  registers are restored and RET resumes the task at its previous execution
  point.

Both forms are legal dispatch targets for every scheduler entry point
(IRQ exit, yield, block, sleep, exit). A task suspended with a hardware
frame is therefore never skipped by cooperative dispatch, and the idle task
is always resumable even when every ordinary task is frame-suspended.

## Per-task floating-point and SIMD state

Each task owns a 16-byte-aligned, 512-byte FXSAVE64 image for x87, MMX,
SSE/XMM, and MXCSR state. The scheduler uses eager save/restore rather than
lazy ownership: every task dispatch saves the outgoing image and restores the
incoming image with `FXSAVE64`/`FXRSTOR64`, including cooperative switches and
interrupt-frame preemption. The pair runs with interrupts disabled as part of
the same ownership transfer as the task/address-space handoff. Because the
image belongs to the task, saved tasks can migrate between CPUs without a
CPU-local FPU owner or remote flush protocol.

Task creation/reuse resets the image to the architectural x87/MXCSR defaults;
reaping clears it. The BSP validates FPU, FXSR, SSE and SSE2 support and enables
CR0/CR4 legacy FPU/SSE operation before scheduler startup. Every AP clears
CR0.EM/TS and initializes its FPU state before it is published online. AVX and
XSAVE are deliberately not enabled: ZEROOS does not set CR4.OSXSAVE/XCR0 or
claim preservation of extended state. Kernel C remains `-mgeneral-regs-only`;
the linked-image policy checker allows only the audited FXSAVE boundary and
the explicit scheduler isolation probe.

The host regression checks image layout/alignment, clean reset, x87 stack and
control state, XMM registers, MXCSR, invalid images and task-to-task isolation.
The scheduler runtime probe holds distinct x87, XMM and MXCSR values in two
tasks across voluntary yields and timer preemption. On SMP boots each probe
task also pins itself to another online CPU, migrates, and verifies its state
on the destination before restoring its general affinity. Both isolation and
migration markers are required by the standard, four-vCPU, NX-disabled and
fault-recovery QEMU gates. Host evidence is not a QEMU result; a green guest
boot and supported-hardware coverage remain separate Stage 1 requirements.

## Context ownership contract

Exactly one of the following holds at every scheduler-observable point,
enforced fatally by task_validate_table() on every creation, dispatch and
timer tick:

- A RUNNING task owns the CPU and never carries a resumable
  `interrupt_frame`. A live IRQ frame while running belongs to the active
  interrupt path only and is consumed by that path's iretq/epilogue.
- A RUNNABLE or BLOCKED task owns exactly one resumable context: either a
  valid hardware interrupt frame (exact preemption point) or a valid
  cooperative saved context.
- A ZOMBIE task owns no resumable context and no queue links.

A consumed frame pointer is never retained, and a stale frame pointer is
never silently cleared: violations are fatal diagnostics. The table dump at
panic time reports every slot, saved stack and return address so the first
invalid transition can be located.

The bootstrap task in slot zero is a special pre-scheduler context. It runs on
the boot stack rather than a task-owned stack page, so a PIT interrupt can
arrive while task initialization is still in progress. Such interrupts are
returned through their original architectural frame without entering the task
scheduler. Once scheduler_start() transfers execution away from slot zero,
only task-owned contexts participate in scheduler validation and switching.

## SMP scheduling policy and ownership

The scheduler now has one current-task slot and one intrusive runqueue per
online CPU. `current_tasks[cpu]` is mirrored in the per-CPU CPU-local record
and is the only owner of a RUNNING task on that CPU. Ordinary RUNNABLE tasks
are present on exactly one `task_runqueue[cpu]`; a task is removed before it
becomes RUNNING and reinserted only after it becomes RUNNABLE again. Queue
length, head/tail links, and the task's `runqueue_cpu` owner are validated at
every scheduler checkpoint.

A global task metadata lock serializes state/lifecycle transitions, while each
runqueue has its own lock and is accessed in the fixed order
`task_lock -> runqueue_lock`. This prevents remote wakeups, queue stealing,
affinity migration, and local dispatch from observing a half-published task.
The global lock is released before `context_switch_ex()`, so no scheduler
lock is held across an architectural stack handoff.

Selection prefers the local queue, then steals a compatible task from another
online queue when the local queue is empty. Effective priority remains
priority plus bounded runnable aging; equal priorities are FIFO by queue
insertion. CPU affinity is checked both at enqueue and dispatch. A runnable
task whose current CPU is removed from its affinity mask is migrated to an
online compatible queue at its next handoff rather than executed on a
forbidden CPU.

The BSP bootstrap context is not a runqueue task. The BSP has a dedicated idle
task, and every AP has a separate idle context backed by its private AP
bootstrap stack. Thus two CPUs never execute the same idle stack. Idle contexts
are excluded from ordinary queues and selected only when their local/stealable
queues are empty. `task_set_priority()` and `task_set_affinity()` reject
invalid masks and never silently claim an unavailable CPU.

## Idle execution and AP entry

The BSP idle task executes HLT with interrupts enabled and yields after wakeup.
Each AP enters `task_start_secondary_cpu()` on its private bootstrap stack
immediately after SMP publication. APs wait with interrupts enabled until the
BSP publishes the scheduler start gate, then install their own idle current
slot, validate the per-CPU ownership record, and dispatch from their own
queue. A scheduler wake IPI releases an AP from HLT; it never performs a
context switch from interrupt context.

The same PIT remains the physical clock source on the BSP. Each AP first
calibrates and owns a periodic local LAPIC timer against the running PIT. If a
platform cannot calibrate that local clock event, the BSP uses a targeted
scheduler-tick IPI as the explicit fallback for that AP; the fallback is
recorded separately from the local-timer-ready state, is validated before the
AP is accepted by the startup self-test, and does not change task ownership.
Each AP accounts its own current task, wakes its own local/remote-owned
runnable work, and decides its own preemption at the common IRQ-exit boundary.
No AP ever borrows the BSP task or runqueue state.

The implementation intentionally keeps ticks enabled while idle. Tickless
idle is deferred until clock-event reprogramming and wakeup cancellation have
explicit ownership and recovery tests.

## Blocking and wakeup

Wait queues use a spinlock plus an intrusive FIFO of task descriptors. The
waiter is first marked BLOCKED and linked while the queue lock is held. The
queue lock is released before the scheduler performs the context switch.

A wake-one or wake-all operation removes waiters from the queue before making
them RUNNABLE. Waking never performs a context switch itself.

The condition itself remains owned by the caller. A producer changes the
condition and then wakes the queue; a waiter re-checks its condition after
resuming.

## Preemption boundary

Timer-driven preemption occurs at the common IRQ-exit boundary rather than
inside the C timer handler. The BSP PIT handler accounts the global tick and
raises the BSP task's `need_resched` flag when its time slice expires. The
scheduler hook then delivers the same event as a dedicated scheduler IPI to
each online AP; the AP performs its own accounting and sets its own
`need_resched`. No AP runs the BSP scheduler tick function as a substitute for
its current-task ownership.

The common ISR saves the complete architectural register frame and passes its
address through `interrupt_dispatch()`. After the IRQ handler and PIC EOI,
the task layer may select another runnable task and return that task's saved
interrupt frame. The assembly epilogue then loads the selected frame and uses
the normal `popq` + `iretq` path. This prevents the earlier unsafe pattern
where a normal C-call-frame context switch was attempted while an interrupt
return frame was still owned by the interrupted task.

Frame publication follows one rule: the interrupted frame becomes a task's
resumable `interrupt_frame` only at the moment the scheduler switches away
from that task. If the IRQ returns to the interrupted task instead, the frame
is consumed by that very iretq and is never recorded in the task table. This
keeps the RUNNING-without-frame invariant true at every observable point and
removes the failure mode where a task kept a stale frame pointer across its
own execution.

New tasks start with only their ABI-valid cooperative context. Any dispatch
path can restore that context through the tagged `saved_stack` path, and any
dispatch path can resume a preempted task through its live architectural
frame via the same handoff primitive. Selection therefore treats both context
forms uniformly: a runnable task is never skipped because of the way it was
suspended. The single exception is the
handoff quarantine described below: a task still published in any CPU's
handoff slot is left queued and is not selected by any CPU until its
previous CPU has left its stack.

The corresponding ownership boundary is implemented in `boot/isr.S`,
`kernel/context.S`, and `kernel/scheduler.c`: the outgoing frame remains owned
by its task until the destination stack/frame has been loaded. Boot and source
regressions guard selected handoff paths; longer SMP soak remains required.

## Timed sleep and deadlines

Kernel tasks can sleep for a number of monotonic PIT ticks through
`task_sleep_ticks()` / `scheduler_sleep_ticks()`. Sleeping tasks are kept in
a time-ordered intrusive list using their task descriptor, so the common case
requires no heap allocation. The timer path wakes all expired deadlines
before the scheduler considers preemption.

The scheduler deadline unit remains tick-granular at 100 Hz for deterministic
wakeup semantics. `timer_monotonic_ns()` additionally exposes a high-resolution
clocksource for measurement and future clock-event programming; wall-clock RTC
samples are deliberately separate from deadline time. Deadline arithmetic uses
unsigned 64-bit monotonic ticks with signed-difference ordering, making normal
wraparound-safe comparisons possible for deadlines within the representable
half-range.

## Task lifecycle and reclamation

A task that returns from its entry function becomes `TASK_ZOMBIE`. Its kernel stack cannot be freed by the task itself because execution is still using that stack. The scheduler therefore reclaims zombie stacks from a later timer/scheduler context, resets the descriptor to `TASK_UNUSED`, and returns the physical page to the page allocator. This makes task slots reusable without allocating a separate reaper thread or permanent reaper stack.

SMP reclamation is handoff-quiescent rather than merely state-based. Before releasing the scheduler metadata lock, a cooperative dispatch publishes the outgoing task in a per-CPU handoff-quarantine slot. The reaper will not free that task's stack while the slot is published. A cooperative destination clears the slot after `context_switch_ex()` has returned on the destination stack. For frame destinations, both assembly paths first load the destination RSP and only then call `task_handoff_complete()` below the saved frame. Clearing before the RSP switch is unsafe: another CPU could select the outgoing task while the original CPU is still executing on that stack. This closes both the stack-reuse and duplicate-CPU ownership windows. The quarantine is protected by the same task lock and is included in the fatal scheduler ownership checks.

The same quarantine covers the interrupt-driven switch. `task_reschedule_from_interrupt()` records the outgoing task's interrupt frame and requeues the task, possibly on another CPU's runqueue, before the CPU has left that task's kernel stack: the C return path and the ISR epilogue still run on it until the epilogue loads the destination RSP. The IRQ path therefore publishes the outgoing task in the per-CPU handoff slot under `task_lock`. A second pending handoff on one CPU is a fatal invariant violation. The slot is cleared on the destination side:

- an interrupt-exit frame destination is returned tagged with `ZEROOS_IRQ_RESUME_HANDOFF` (bit 1; frames are 16-byte aligned), so `boot/isr.S` moves RSP to the destination frame before calling `task_handoff_complete()`;
- a cooperative scheduler dispatch with a frame target does the same in `kernel/context.S`; a cooperative saved-stack target clears the slot after `context_switch_ex()` returns, or in `task_trampoline_body()`.

An untagged frame (no switch) never takes `task_lock` in the epilogue. The runqueue picker (`runqueue_pick_locked()`) skips any candidate published in any CPU's handoff slot. This makes the quarantine a selection rule, not just a reclamation and validation exemption, so no CPU can resume a task whose stack is still in use by its previous CPU.

The same selection rule covers the two-phase block window. `wait_queue_prepare()` (via `task_prepare_block()`) publishes the current task as `BLOCKED` with `scheduler_transition=1` and drops `task_lock` while the task keeps executing, with local interrupts disabled, until `wait_queue_commit()` reaches `task_block_locked()`. A remote `task_wake()` inside that window is kept, not swallowed: it marks the task `RUNNABLE`, appends it to a runqueue and kicks the chosen CPU as usual. The task's saved context is stale, though, because its owner is still running it. `runqueue_pick_locked()` therefore also skips any candidate that is the current task of a CPU other than the picking CPU. The owner then finds itself `RUNNABLE` in `task_block_locked()`, removes itself from the runqueue, restores `RUNNING` and returns 0, so the caller re-checks its wait condition. A CPU may still re-pick its own current task (for example, a yield with no other runnable work). Without this rule a remote CPU could resume the still-running task from its previous saved context. That produced the intermittent `task owned by multiple CPUs`, `invalid saved context RIP` and `recursive kmutex acquisition` panics.

CPU hot-offline acknowledgement certifies that the AP has withdrawn TLB-shootdown membership, its cpu-local online flag and its SMP online record. An idle AP can observe the published offline request from its idle loop before it services the offline IPI (any interrupt ends its `hlt`). `task_cpu_offline_park()` therefore performs that withdrawal itself, with interrupts disabled, when the interrupt path has not already done it. If a TLB shootdown still targets the CPU, it re-enables interrupts and retries from the idle loop instead of acknowledging early.

The lifecycle is therefore `UNUSED → RUNNABLE → RUNNING → BLOCKED/RUNNABLE → ZOMBIE → UNUSED`, with an explicit architectural handoff-quarantine interval between `ZOMBIE` and reclamation. A blocked task cannot become a zombie until it is explicitly resumed and exits.

## Resource model

The permanent idle task costs one 16-KiB (four-page) kernel stack plus one
static task descriptor. No heap allocation is used for idle execution or
waiters.

## Certification gate

The scheduler self-test reports independent success markers for cooperative
context switching, wait/wakeup, timed sleep, timer-only preemption, equal-
priority fairness and wakeup-latency stress, eager per-task x87/SSE/MXCSR
isolation across yield and timer preemption, zombie/slot-reuse lifecycle
stress, the interrupt-frame ownership invariant, the process/thread object
model, and generation-tagged PID/TID reuse protection, before an aggregate
scheduler certification passed marker. The aggregate certificate additionally
requires the process/thread probe suite and `per-CPU scheduler ownership
verified` marker. On multi-CPU boots the latter requires a real non-idle task
to execute on an AP, not merely that an AP was reported online. CI requires
all markers across three consecutive QEMU boots, a four-vCPU boot, and
NX-disabled compatibility boot; any `ZEROOS PANIC:` in a serial log fails the
Both FPU markers are in the shared boot milestone list, so isolation and
cross-CPU migration are required on each standard boot as well as the Stage 1
source/symbol certification. Dedicated CI checks repeat the migration markers
on four-vCPU and NX-disabled runs.

## Current exit-gate scope

The implemented scheduler/SMP boundary covers:

- per-CPU current-task publication and private idle contexts;
- per-CPU runqueue insertion/removal, queue accounting, compatible stealing,
  affinity migration, and fixed lock ordering;
- AP scheduler entry after a release-published start gate;
- BSP-owned PIT tick distribution as per-CPU scheduler IPIs;
- local IRQ-exit preemption with either a cooperative context or a live
  interrupt frame;
- timeout wakeup, remote wakeup, zombie reclamation, and concurrent queue
  validation;
- runtime proof that ordinary work executed on a secondary CPU; and
- coordinated CPU hot-offline queue evacuation, AP TLB/CPU-local withdrawal,
  idle parking, bounded acknowledgement and scheduler validation.

The FPU/SSE implementation and host regression are present, and the runtime
probe is wired into the boot milestone/Stage 1 gates. The current workspace has
not run QEMU for this implementation, so the FPU context-switch acceptance,
three-boot/four-vCPU/NX-disabled gates, long-duration scheduler soak, and
supported-hardware multi-vCPU validation remain open. Equal-priority
fairness/latency stress, the AP late-token/failed-dispatch recovery contract,
and the per-AP local LAPIC clock-event contract (with an explicit targeted-IPI
fallback) have source/runtime certification paths; their evidence must be
refreshed on the exact candidate head before closing Stage 1.
Higher-level synchronization continues to use the existing wait-queue and
preemption contracts.
