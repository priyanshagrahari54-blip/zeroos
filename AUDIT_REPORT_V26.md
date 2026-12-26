# AUDIT REPORT V26 — `kernel/thread.c` (thread lifecycle, 463 lines)

Findings only; no source was modified. Harness: `audit_v26_thread_test.c`
(102 checks, plain + ASan, both `ALL PASSED`, rc=0).

**Scored findings this round: 0 → ledger stays 67.**

## Method

Real `kernel/thread.c` runs unmodified. The `process_*` and `task_*` layers
are recording stubs with failure injection (reserve/attach/started/exited/
reap-transaction return codes, staged-create/publish/preempt/affinity
kernels). The staged task entry captured by `task_create_owned_staged` is
invoked directly to run `thread_bootstrap()`. Serial "PANIC" longjmps out of
the halt paths; `cli;hlt` loops are caught by a fault-storm detector
(>64 skip faults while armed).

## Coverage

- create (kernel): args, reserve→slot→staged→id→attach→RUNNABLE→publish
  ordering, counters, reservation consumption, preempt bracket
- bootstrap (kernel): `process_thread_started`, state RUNNING at entry,
  exit bookkeeping (exited/detach/ZOMBIE/task-id-cleared/task_exit)
- reap: transaction (begin/recheck/reset/finish), stale-tid reap rejected,
  generation increments on slot reuse, old tid stays dead
- thread_exit guards: no-current-thread, double-exit, UNUSED
- user create validation matrix: entry 0, non-canonical entry, stack
  misalign/below-floor/above-ceiling, non-executable entry, non-writable
  stack — all rejected; valid create stores fields, pins BSP affinity
- user bootstrap: `user_thread_enter` failure → `thread_exit(0x101)`;
  success path parks in the iretq/halt model (caught by detector)
- create failure matrix: null process/entry, reserve failure (no slot
  consumed), preempt-disable failure (reset+unreserve), staged-create
  failure (reset+unreserve), attach failure → PANIC, publish failure →
  PANIC, user affinity failure → PANIC (all three messages captured)
- reap injections: begin failure keeps thread intact; mid-transaction state
  change detected with finish called; recovery succeeds after restore
- `thread_debug_validate` negatives: zeroed entry, RUNNABLE without task id
- table capacity: exactly 32 slots, 33rd rejected with unreserve, full
  drain restores a clean table
- provenance: `thread_pointer_valid`, tid decode (slot 0, generation 0,
  tid 0 rejected), `thread_attachable_to_process` matrix, `thread_is_user`,
  `thread_address_space`

## Invariants confirmed

| Invariant | Proof |
|---|---|
| Lock order process→thread honored (create reserves before thread_lock; reap releases thread_lock before process APIs) | exercised + code comments at thread.c:411 |
| Staged→attach→RUNNABLE→publish ordering (attach requires NEW + task id) | counters + attachable checks |
| Generation-tagged tids: reuse never resurrects an old tid | tid2≠tid1, tid1 lookup dead |
| Every create failure path resets the slot and releases the reservation | matrix checks, `g_creating==0` |
| Panic paths are fail-closed (attach/publish/affinity) | 3 PANIC messages captured via serial longjmp |
| Reap transaction is double-checked and finish always pairs begin | injection matrix |

## Observations (not scored)

1. **Stranded-RUNNABLE blind spot (dynamic).** If `process_thread_started`
   fails inside `thread_bootstrap`, the task exits via `task_exit()`
   *without* `thread_exit()` bookkeeping: the thread stays RUNNABLE with a
   stale `scheduler_task_id`, `thread_debug_validate` passes (the
   RUNNABLE/RUNNABLE-id check only requires a non-zero id, not a live task),
   and `thread_reap` refuses forever — a leaked slot. Reachability analysis:
   after a successful attach the thread is linked and counted, so the
   process cannot disappear and the link cannot be gone by the time the
   bootstrap runs — the path appears unreachable in the current wiring; the
   same applies to bootstrap's own field-validation early-exit. Documented
   because the validate/reap pair would not catch it if a future caller
   breaks that ordering.
2. **Panic paths leak reservation + slot + preempt-disable** (attach,
   publish, user-affinity failures) — moot by design: each halts the CPU
   immediately. The harness drains the three orphans to continue.
3. **Dead branch:** `thread_create_common`'s `generation==0` check after
   `+1` can never fire — the slot scan already skips
   `generation==0xffffffff` slots (thread.c:244 vs 251).
4. **`thread_lookup` returns a raw pointer after dropping the lock**; every
   in-tree use re-validates under lock (tid re-check in reap, state guards
   in exit), so the V22-style TOCTOU stays theoretical here. The
   process-lifetime side (what happens if the owning process is reaped
   between `process_thread_exited` and thread reap) is deferred to a
   `process.c` stage — `lifetime_refs` appears designed to cover it.

## Harness

`audit_v26_thread_test.c`: 102 checks, plain and `-fsanitize=address` both
`ALL PASSED` (rc=0); 44 staged tasks, 3 panic paths captured.

## Findings ledger — 67 (unchanged)

**3 High** (D-01, D-02, D-63) · **9 Medium** (incl. D-68) · **26 Low** · **1 Probe** · **28 Info** = **67**.
