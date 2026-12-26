# ZEROOS Audit Report — V22: Scheduler Core Deep Drive (`kernel/task.c`, 2283 lines)

- **Repo:** `priyanshagrahari54-blip/zeroos` · branch `arena/da9d1e88-zeroos` (base `668b82b`)
- **Scope:** full source read of the scheduler core + a host harness that runs the
  **unmodified `task.c`** end-to-end: real `context_switch_ex` semantics emulated with
  POSIX `ucontext`, privileged instructions (`cli/sti/hlt`) skip-emulated via a SIGSEGV
  decoder, handoff protocol honoured. First dynamic exercise of the SMP scheduler
  (UP configuration) outside the kernel.
- **Findings this round: +1 (D-67 Low) → ledger 66.** Source untouched.

## 1. Harness — `audit_v22_task_test.c` (55 checks, ALL PASSED, ASan-clean)

Build: `gcc -std=gnu11 -O0 -g -Ikernel -o ttest audit_v22_task_test.c kernel/task.c
-Wl,--defsym=__kernel_start=task_trampoline-4096 -Wl,--defsym=__kernel_end=task_trampoline+4096`

Technique (worth recording — it generalises to any kernel thread file):
- **`context_switch_ex` → `swapcontext`:** target slot resolved from
  `cpu_local->scheduler_current` (published by `dispatch_locked` just before
  `gdt_set_kernel_stack`); the task's own kernel stack hosts the `ucontext`, with the
  top 256 bytes excluded so `task_prepare_stack`'s fabricated saved-context frame
  (read by `task_saved_context_ok` after every switch) survives; contexts are rebuilt
  when a slot is reused by a new task id (reap→create).
- **`cli/sti/hlt` → SIGSEGV decoder:** faulting byte at RIP (`FA/FB/F4`) is skipped
  with a budget, so `task_irq_save`, the idle loop and panic loops execute as written.
  Kernel `PANIC` text aborts the run immediately.
- **`--defsym` bracketing** puts `task_trampoline` inside `[__kernel_start,
  __kernel_end)` so `task_saved_context_ok`'s RIP-range check passes on host.

### Verified invariants (dynamic, real dispatching)

| Area | Checks |
|---|---|
| init | `task_system_init` → 0; **exactly the three stage1 serial markers** (bounds / priority-aging / affinity-offline self-tests) — dynamic cross-check of V19's marker table; `task_count()==2`; validator clean |
| create/publish | plain create (RUNNABLE+queued), **staged create → BLOCKED/not queued → `task_publish_staged` → RUNNABLE**, ids ≥2 unique, validator after each step |
| rejections | priority > MAX, affinity 0, affinity without an online CPU, CPU-offline with 1 CPU (`-13`) — all rejected |
| pick order | queued pool runs **`H t a L`** exactly: priority 20 beats 16, then age-boosted (4 ticks) tasks beat fresh ones, then FIFO — `task_candidate_preferred` + `effective_priority` proven on the live queue |
| D-67 aging | 4 simulated per-CPU ticks in one global period age a queued task **by 4** (UP would be 1) — see finding |
| two-phase block | `task_prepare_block`→`task_block` switches away; task observable as `TASK_BLOCKED` and absent from runqueues; `task_wake` → resume past `task_block`; double-wake rejected |
| timed sleep | sleep-queue arm (`sleep_armed`), deadline pass + `task_scheduler_tick` wake, resume — signed-deadline path exercised |
| exit→reap | `task_exit` → `TASK_ZOMBIE` → tick `reap_zombies_locked` → `page_free_contiguous` (+1), lookup empty, count drops, **slot+id reuse works**, stack paint intact for live tasks |
| validator | `task_debug_validate` at ~10 boundaries — full table/queue/ownership invariants held through every transition (0 panics) |
| hygiene | 27 privileged-instruction skips, 7 stack frees, no host faults |

## 2. Findings

### D-67 (LOW) — `runnable_age` is incremented by every CPU's scheduler tick (aging rate scales with CPU count)

**Sites:** `kernel/task.c:1859-1866` (`task_scheduler_tick` age loop, iterates **all**
`tasks[i]` RUNNABLE entries) called per local tick from `kernel/scheduler.c:17/42`
(`scheduler_tick` / `scheduler_tick_remote` — the comment at scheduler.c:21-24 states
*"Every recipient still performs its own local tick, queue aging, timeout processing"*).

**Mechanism:** each of the N online CPUs' timer interrupts increments `runnable_age`
for every runnable task globally, so the effective-priority boost
(`effective_priority = priority + age/4`, capped at `PRIORITY_MAX`) and the age
tie-break advance **N× faster on an N-CPU system than on UP** — the same workload
reaches MAX boost after `MAX` ticks on 4 CPUs vs `4×MAX` ticks on UP. Relative
ordering among runnable tasks is preserved (all age together), so there is no
starvation or corruption — but the *rate* of the priority-aging policy is
hardware-configuration-dependent, and `task_scheduler_policy_self_test` (the stage1
marker) validates only the ordering predicates, never the rate.

**Dynamic proof:** harness creates one queued task, then issues four
`task_scheduler_tick()` calls standing in for four CPUs' local ticks within a single
global tick period:

```
CHECK(qa && qa->runnable_age==4, "D-67: age += 4 after one 4-CPU tick period (UP=1)")
→ ALL PASSED
```

**Fix direction (spec only):** age only tasks owned by the ticking CPU's runqueue
(`queue->head` walk under the queue lock), or run the global age pass exactly once
per tick period on the BSP and have APs only service their local sleep/timeslice
state; add a rate assertion to the policy self-test.

### Observations (below finding threshold, recorded for the corpus)

- `dispatch_locked` / `task_reschedule_from_interrupt` never clear the **target's**
  `need_resched`; a wake-flagged task keeps it through dispatch and the first tick
  simply re-runs the pick (self-clears when it re-selects itself; ordering by
  priority/age already governs rotation). Extra pick, no unfairness observed.
- `task_lookup` returns a raw table pointer without a reference; every current
  caller either re-validates under `task_lock` (setters) or uses the pointer for
  read-only fields, and a BLOCKED task cannot reach reap before its wake — no
  exploitable TOCTOU found in the three `task_wake` call sites.
- The whole-table validator runs on **every tick on every CPU** (O(tasks × queues)
  under `task_lock`) — deliberate attribution design (comments), noted only as a
  performance characteristic.

## 3. Findings ledger — 66

**3 High** (D-01, D-02, D-63) · **8 Medium** · **26 Low** (+D-67) · **1 Probe** · **28 Info** = **66**.
Mass TSV (separate axis): 17,466 rows.

## 4. Environment

No QEMU/grub (no on-target runs; `build/` state is env, not regression). Fixes
forbidden; reports + harnesses only. ASan run also clean (ucontext switches tolerated).
