# ZEROOS — Formal Invariants and Proof-Oriented Checks (Section AB)

This document defines the invariant catalogue and proof-oriented checks that
close Section AB of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/invariants.h` /
`userspace/desktop/src/invariants.c` (`zd_inv_*`). It layers on the existing
kernel lock/rank policy (`kernel/lock_core.h`, `kernel/task.h`), the
process accounting invariants (`kernel/proc_accounting.h`) and the
locked/boot-detected invariants documented in
`docs/ZEROOS_MASTER/LOCKING.md`, and is exercised from Ring 3 during the
certified boot (`userspace/session/session.c` step 6l, milestone
`ZEROOS: formal invariants and proof-oriented checks passed.`). Freestanding,
fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16
EBUSY.

## 1. Scheduler invariants

Enumerated under the `scheduler` domain (`zd_inv_domain_name` →
`"scheduler"`). Soundness invariants: every runnable task is scheduled within
N quanta under round-robin (no starvation), the run queue size never exceeds
the task table, and the selected task is always runnable. Enumerated with
`zd_inv_enumerate(v, "scheduler", name, statement, critical)`; the executable
fairness model `zd_inv_model_scheduler_fairness` runs round-robin over 4 tasks
for 12 steps and asserts equal, non-zero service for every task.

## 2. Allocator invariants

Enumerated under `allocator`: allocated ranges are disjoint (no overlap), no
zero-sized allocation exists, and a freed range is never handed out twice.
Companion kernel invariants live in `kernel/resource_core.h` and the
`isr-alloc`/resource tests.

## 3. Page-table invariants

Enumerated under `pagetable`: a present mapping implies frame ownership, the
user/supervisor and write bits match the mapping's declared protection, and
unmapping clears the mapping before the frame is released. Companion kernel
invariants live in `kernel/vmm.h`/`kernel/tlb.h`.

## 4. Reference-count invariants

Enumerated under `refcount`: the reference count is zero if and only if the
object is unreachable, every `get` on a reachable object increments, every
`put` decrements, and a `put` never underflows. The executable balance model
`zd_inv_model_refcount_balance` runs 64 balanced steps from an initial count
of 1 and asserts no underflow and a balanced final state (1).

## 5. Queue invariants

Enumerated under `queue`: `head`/`tail`/`count` remain mutually consistent,
the queue never overflows its table, and draining a queue returns its count to
zero. The kernel companions are the wait queues (`kernel/wait.h`) and the
block/IPC queues.

## 6. Filesystem transaction invariants

Enumerated under `fs_txn`: a transaction is visible all-or-nothing, its
journal order is preserved, and a replay after interruption produces the same
committed state. Companion kernel invariants live in the storage/journal and
fsck tests.

## 7. IPC invariants

Enumerated under `ipc`: a reply is only delivered after a grant, a message is
released exactly once, and the handshake advances strictly through
request → grant → reply → done. The executable handshake model
`zd_inv_model_ipc_handshake` exercises all four states for 16 steps and
asserts exactly one legal transition per state (no reply before grant, no
double release, no state skipping) and a balanced finish at idle.

## 8. Cheap invariants asserted in debug builds

`zd_inv_init(v, debug_build)` enables mode. `zd_inv_debug_assert(v, name,
holds)` returns immediately in release builds (no cost, no claimed check); in
a debug build it runs the check, increments `stats.debug_assert_runs` and
records any violation. `zd_inv_check` always runs and counts. `zd_inv_sound`
answers 0 when any invariant has a recorded violation; a violation stays
recorded (soundness is not restored by a later pass).

## 9. Critical invariants as executable tests

`zd_inv_run_all(v, predicate, context)` runs an executable predicate for every
registered invariant, returning the violation count and recording per-invariant
violations. This is the mechanism the test suite and the boot exercise use to
turn each critical invariant into an executable test
(`test_invariants.c::test_inv_executable_check_runs`,
`test_inv_full_catalogue_exercise`).

## 10. Model / state-machine tests for complex protocols

`zd_inv_model_check(v, name, initial, steps, step_cb, post_cb)` drives a
deterministic finite state machine for `steps` transitions, rejecting an
invalid transition (`step_cb` returns non-zero) and a failed postcondition at
the exact step, counting `stats.model_steps` and `stats.model_failures`.
Protocol models are executable functions:
`zd_inv_model_scheduler_fairness`, `zd_inv_model_refcount_balance` and
`zd_inv_model_ipc_handshake`; each returns 0 when the model holds across its
whole exercised state space and reports the step count.

## 11. Tested versus formally proven

Every invariant is enumerated as `ZD_INV_TESTED`. It may be marked
`ZD_INV_PROVEN` only through `zd_inv_declare_proven(v, name, proof_ok)`, which
refuses (-3 EPERM) when no proof is on record; there is no implicit upgrade and
no default proven state. `zd_inv_tested_count`, `zd_inv_proven_count`,
`zd_inv_assurance_of` and `zd_inv_summary` (deterministic
`invariants=N tested=T proven=P` line) make the distinction machine-readable.
Nothing in this catalogue is claimed as formally proven beyond what is
explicitly declared with a proof on record; the properties above are checked
(executable invariants and models), not machine-proved by this core.

## 12. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/invariants.h`,
  `userspace/desktop/src/invariants.c`.
- Tests: `userspace/desktop/tests/test_invariants.c` (suite
  `formal-invariants`, 7 cases: `test_inv_enumerate_domains`,
  `test_inv_cheap_debug_assertions`, `test_inv_executable_check_runs`,
  `test_inv_model_protocol_checks`, `test_inv_protocol_state_machines`,
  `test_inv_tested_vs_proven`, `test_inv_full_catalogue_exercise`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_invariants_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6l; boot milestone
  `ZEROOS: formal invariants and proof-oriented checks passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_formal_invariants_policy.py`, Makefile target
  `formal-invariants-policy-test`.
