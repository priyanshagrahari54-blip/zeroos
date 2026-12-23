# AUDIT REPORT V25 — Backlog: `wait_queue_prepare` IRQ-state contract

Findings only; no source was modified. Harness: `audit_v25_waitq_test.c`
(44 checks, plain + ASan, both `ALL PASSED`, rc=0).

**Scored findings this round: 0 → ledger stays 67.**

## Scope

The contract (documented at `wait.h:13-21` and `process.c:567-573`):
`wait_queue_prepare()` publishes the waiter and **leaves interrupts
disabled**; between a successful prepare and `wait_queue_commit()` the caller
must release the condition lock with plain `spin_unlock()` (never
`spin_unlock_irqrestore()` — that would reopen the lost-wakeup window), and
must commit the **outer** flags (the condition lock's entry flags), never the
inner prepare flags, or the woken task resumes with IF=0 (latent HLT
deadlock).

## Method

1. **Scripted pattern sweep** over all 13 `wait_queue_prepare` sites: extract
   the gap between the successful-prepare path and the `wait_queue_commit`
   call; assert it contains no `spin_unlock_irqrestore`/`sti`.
   Result: 11 sites matched automatically and were clean (gap = plain
   `spin_unlock(...)` only). 2 sites could not be matched by the regex and
   were audited by hand:
   - `process.c:563` — the commit lives in the caller
     (`syscall.c` ZEROOS_SYS_WAIT): `process_child_wait_prepare` unlocks
     `process_lock` with plain `spin_unlock()`, returns the **outer**
     `process_flags` (sampled at function entry, IF=1 from syscall), and the
     syscall commits exactly those. Inner prepare flags are discarded
     (`(void)wait_flags`) with an explanatory comment. Clean.
   - `wait.c:65` — `wait_queue_block()` is the composite
     prepare+commit with no gap at all. Clean.
2. **Dynamic contract tests** against the real `kernel/wait.c`, with
   `spin_lock_irqsave`/`spin_unlock_irqrestore` modelled by an explicit
   `g_irq_enabled` flag and `task_*` as recording stubs.

## Invariants confirmed (44 checks)

| Invariant | Proof |
|---|---|
| Successful prepare leaves interrupts DISABLED regardless of entry state | W1 (entry IF=1 → after prepare IF=0), W2 (entry IF=0 → stays 0) |
| `flags_out` is the entry RFLAGS | W1 flags==1, W2 flags==0 |
| commit restores the **outer** flags on resume | W1 commit saw flags==1 → resumed IF=1; W2 commit saw 0 |
| prepare failure restores interrupts, publishes nothing | W3 (task_prepare_block fails), W4 (state!=RUNNING skips prepare_block), W5 (double-prepare rejected), W6 (null args) |
| composite `wait_queue_block` = prepare+commit, outer flags, no gap | W7 |
| wake pops exactly the published waiter; empty wake returns 0; late commit still restores flags | W8 |
| `wake_all` drains the queue | W9 |

## Observations (not scored)

1. All 13 sites additionally discard the inner flags explicitly
   (`(void)block_flags` / `(void)inner` / `(void)wait_flags`) or never read
   them — no site commits inner flags today; the wait.h-documented HLT
   deadlock is guarded only by discipline, not by type/API (an API that
   forced the caller to pass the outer flags would make it unrepresentable).
2. `process_child_wait_prepare` is only reachable through the
   ZEROOS_SYS_WAIT handler's no-timeout, no-NONBLOCK branch; timeout waits
   use `task_sleep_ticks(1)` polling instead of the wait queue — a
   behavioural difference, not a correctness issue.

## Harness

`audit_v25_waitq_test.c`: 44 checks, plain and `-fsanitize=address` both
`ALL PASSED` (rc=0). Models RFLAGS.IF explicitly so "prepare leaves
interrupts disabled" and "commit restores the outer flags" are executable
statements, not comments.

## Findings ledger — 67 (unchanged)

**3 High** (D-01, D-02, D-63) · **9 Medium** (incl. D-68) · **26 Low** · **1 Probe** · **28 Info** = **67**.
