# ZEROOS — Deep Audit Report V15: full dynamic drive of kernel/ipc.c (D-01 … D-55)

Fifteenth pass ("Jo shi lge"): the highest-yield unread dynamic surface was chosen — **`kernel/ipc.c` (864 lines, stage-2 capability IPC)** — and driven end-to-end on the host with deterministic time, stubbed wait-queues, and the subsystem's own `ipc_debug_validate()` invariant checker invoked **after every operation**. Result: **the subsystem passes everything (140 checks)**, one code-smell logged as D-55, and one suspicious convention **refuted with documentation**.

**Ledger: 55 findings = 2 HIGH · 6 MEDIUM · 23 LOW · 1 PERF · 23 INFO.**

---

## New finding — D-55 (INFO): `capability_drop_locked` contains two identical branches (dead condition)

| | |
|---|---|
| **Where** | `kernel/ipc.c:140-167` (`capability_drop_locked`) |
| **Evidence** | The `if (endpoint && endpoint->used && endpoint->count==0) {…}` and `else if (endpoint && endpoint->used) {…}` bodies are **byte-for-byte identical**: read `reserved`, decrement if non-zero, store, destroy when zero. The condition on `count` changes nothing. |
| **Root cause** | Leftover from an earlier design where the queued-message count would have gated destruction; the cancellation-on-last-close semantics were later (correctly) made unconditional — see `endpoint_destroy_locked`'s comment *"Closing the last capability is also cancellation"* — but the branch structure was never simplified. |
| **Impact** | None on behavior (dynamic tests confirm refcount/destroy semantics are correct, including last-close-with-queued-messages). Pure maintainability: a reader may believe queued messages defer destruction. |
| **Fix direction (not applied)** | Collapse to a single `if (endpoint && endpoint->used)` block. |

## Refuted candidate (recorded so it is never re-raised): syscall timeout `0 → FOREVER`

The five syscall wrappers use `frame->r9 ? frame->r9 : ZEROOS_IPC_TIMEOUT_FOREVER`, which looked like "a user asking for a 0-tick poll blocks forever". **Refuted**: `userspace/include/zeroos/syscall.h:540` documents the ABI convention — *"timeout is in scheduler ticks; **0 waits forever**"* — and every userspace inline passes `0` for the default. The ipc layer's `ipc_deadline_init` still supports genuine0-tick immediacy for internal/finite-timeout callers (verified dynamically: `timeout_ticks=0` on a full queue returns `ETIMEDOUT` **without sleeping**). By design, not a bug.

## The harness — `audit_v15_ipc_test.c` (140 checks, ALL PASSED)

**Setup**: real `kernel/ipc.c` linked against 13 host stubs — deterministic `timer_ticks`/`task_sleep_ticks` (sleep advances the clock), no-op spinlocks and wait-queues, pid→process table. Finite timeouts/NONBLOCK only for blocking paths (FOREVER would legitimately spin without a peer thread). `ipc_debug_validate()` — the subsystem's own full-state checker (refcounts vs capabilities, ring bounds, peer symmetry, kind invariants) — runs **after every single operation**.

| Area | Checks | Result |
|---|---|---|
| Message queue roundtrip, sequence ids, EOVERFLOW-keeps-message, PEEK-then-consume, len0/257/flag validation | 16 | ✅ |
| Queue depth 8 backpressure: full→`EAGAIN`, timeout0→immediate `ETIMEDOUT` (0 ticks slept), timeout5→exactly 5 ticks slept, recv frees slot | 14 | ✅ |
| Empty-side: timeout4→`ETIMEDOUT` after exactly 4 ticks, nonblock→`EAGAIN` | 5 | ✅ |
| Peer close → `EPIPE` on send/recv; stale handle → `EBADF`; double-close → `EBADF`; generation reuse protection | 8 | ✅ |
| Kind mismatches: send-on-pipe, pipe-write-on-msg, event-on-msg, recv-on-event → correct errors | 4 | ✅ |
| **Pipe**: 4×512 fill to capacity 2048, full→`EAGAIN`/`ETIMEDOUT`, `513 > MAX_TRANSFER(512)`→`EOVERFLOW`, chunked drain data-intact, **5 wrap cycles** across the 2048 ring, PEEK, short read 30+70 | 33 | ✅ |
| **Event**: signal=1, coalesce=0, wait consumes, PEEK-wait keeps pending, timeout3→exactly 3 ticks, signal from wait-handle side | 9 | ✅ |
| **Grant**: send-only subset works target-side, rights0/pid0→`EINVAL`, pid99→`ENOENT`, owner still receives | 6 | ✅ |
| **Revoke**: drops target's caps, post-revoke send → `EBADF`, NULL→`EINVAL` | 3 | ✅ |
| **Exhaustion**: endpoint pool binds first (58 free endpoints → 29 pairs), 30th create → `ENOMEM` **with clean rollback** (validate passes), capability exhaustion path exercised via release/recreate | 5 | ✅ |
| `ipc_debug_validate` after every op (~60 invocations) | — | ✅ all clean |

### Test-development corrections (recorded, all harness-side)
1. `ZEROOS_SYSCALL_MAX_TRANSFER = 512` while pipe capacity is 2048 — single writes/reads are capped at 512 by design; my first fill used one 2048-byte write (`EOVERFLOW` is correct behavior).
2. Endpoint pool (64) binds before the capability pool (128) when 6 endpoints are held → 29 pairs, not 61/64.
3. Both ends of a pair hold `ALL_RIGHTS` (send on the "receive" handle is legal and queues to the peer).
4. Stub signatures must match `wait.h`/`sync.h` exactly (`void wait_queue_init`, `uint64_t wake_*`, `struct spinlock`, `process_id_t`).

**No product defect was found in `ipc.c`** — every failure during development traced to a harness expectation error, corrected before the green run.

## Also this pass
- Read every function in `ipc.c` (deadline math incl. wrap handling, capability generation/decode bounds, create-rollback, revoke, `ipc_debug_validate` itself — which is unusually strong: refcount-vs-capability cross-check).
- Syscall wrappers for SEND/PIPE_WRITE/RECEIVE/PIPE_READ/EVENT_* read line-by-line (EFAULT-after-pop is unreachable: user ranges are pre-validated; event signal 0/1 maps cleanly to `syscall_result`).

*Prior reports V1–V14 in repo root; new harness `audit_v15_ipc_test.c` (host-run, product sources untouched).*
