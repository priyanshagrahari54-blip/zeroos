# ZEROOS Audit Report — V20: Page-Cache Deep Drive · D-62 Sync-Fix Spec · Tooling Mass-Rescan

- **Repo:** `priyanshagrahari54-blip/zeroos` · branch `arena/da9d1e88-zeroos` (base `668b82b`)
- **Scope (user: "Kro"):** (i) exact sync-fix spec for D-62 (spec only — no source changes),
  (ii) `AUDIT_MASS_FINDINGS.tsv` re-scan extended from C-only to the tooling surface,
  (iii) deep audit of `kernel/storage/pagecache.c` (V17/V18's pc_* contract) with a host harness.
- **Findings this round: +1 (D-63, High) → ledger 63.** No source touched; only reports,
  the harness, and the TSV (audit artifacts) changed.

---

## 1. Deliverable (i) — D-62 sync-fix spec (three serial markers with no runtime consumer)

D-62 (INFO, V19): three stage-serial contract markers are printed by the kernel and
grepped by stage harnesses, but are absent from `tools/boot_milestones.txt`, so the
project's boot-time contract (`tools/boot_test.sh`) never consumes them.

**Exact sites (producer + consumers):**

| Marker (verbatim serial line) | Kernel producer | Stage grep anchor | Contract test |
|---|---|---|---|
| `ZEROOS: scheduler priority-aging policy self-test passed.` | `kernel/task.c:1165` | `tools/stage1_scheduler_cert.sh:17` | `tools/test_stage1_scheduler_cert_contract.py:17` |
| `ZEROOS: IRQ ownership layer initialized.` | `kernel/kernel.c:1514` | `tools/stage4_hardware_cert.sh:17` | — |
| `ZEROOS: session shell process started.` | `kernel/session.c:49` | `tools/stage5_desktop_cert.sh:17` | — |

All three are plain boot-time serial lines (verified by reading each producer), so
`boot_test.sh` — which presence-checks every line of `boot_milestones.txt` against the
guest serial (order-independent loop at `tools/boot_test.sh:79`) — can consume them as-is.

**Option A (PREFERRED — additive, breaks nothing):** insert into `tools/boot_milestones.txt`
at the chronologically matching blocks (line numbers as of V20):

```diff
  ... after line 21 block (IRQ) ...
+ ZEROOS: IRQ ownership layer initialized.
  ... scheduler block, after line 50 "per-CPU scheduler ownership verified." ...
+ ZEROOS: scheduler priority-aging policy self-test passed.
  ... session block, BEFORE line 119 "session shell process complete." ...
+ ZEROOS: session shell process started.
```

Effect: three markers upgrade from "stage-run-only grep anchors" to boot-contract
entries; zero stage/test edits; the stage1 contract test keeps passing.

**Option B (CI grep): rejected** — stages do not run in CI at all (no QEMU in CI except
the panic/SMP jobs), so a build.yml grep would have no serial to read; only boot_test
or the stages can consume these lines.

**Option C (drop the markers):** delete `stage1_scheduler_cert.sh:17`,
`stage4_hardware_cert.sh:17`, `stage5_desktop_cert.sh:17` **and** the expectation at
`test_stage1_scheduler_cert_contract.py:17` (it asserts the stage1 anchor exists).
Loses three boot-time gates for no gain — not recommended.

---

## 2. Deliverable (ii) — `AUDIT_MASS_FINDINGS.tsv` re-scan (tooling surface)

V12's mass corpus covered `kernel/` + `userspace/` only (17,159 rows, C-focused).
This round re-applied V12's machine-verifiable rule packs to the previously unscanned
tooling surface:

- **Corpus (57 files):** `tools/*.sh`, `tools/**/*.py`, `.github/workflows/*.yml`, `Makefile`.
- **Rule packs:** DUPLICATION (normalized line ≥25 ch, ≥2 occurrences/file), LITERAL
  (decimal ≥1000, non-comment), MAGIC-DEC (same decimal repeated ≥2), MAGIC-HEX
  (`0x` ≥3 digits; repeated), COMPLEXITY (Python: >15 branch keywords per `def`;
  shell: >25 branches per `f() {}` function), API (Python: >4 params), STYLE
  (>120-char lines, trailing whitespace), SIZE (>800-line files). COMPILER: N/A
  (no C in corpus). Comments/blank lines excluded.
- **Result: 307 rows appended as `M-17160`–`M-17466`** → TSV now **17,466 findings**.

| Category | Rows | Category | Rows |
|---|---|---|---|
| DUPLICATION | 114 | COMPLEXITY | 17 |
| LITERAL | 68 | MAGIC-DEC | 12 |
| MAGIC-HEX | 46 | API | 7 |
| STYLE | 42 | SIZE | 1 |

By top dir: `tools/` 242 · `.github/` 46 · `Makefile/` 19.
Spot-verified samples: `build.yml` qemu-flag duplication (×4 `-global isa-debugcon...`),
`tools/storage/zjfs.py` SIZE (1,148 lines), `verify_multiboot2.py` main complexity
(24 branch keywords), repeated `32768`/`0xffffffff` magics.
**Honest framing:** these are corpus rows under mechanical rules — not newly confirmed
bugs; the ~58 real-bug count from V12–V19 is unchanged. Several DUPLICATION rows
re-encode the already-reported D-59 stage path-join family.

---

## 3. Deliverable (iii) — `kernel/storage/pagecache.c` deep audit (584 lines, fully read)

Working block backend with **synchronous done-callback** (honouring the pc_* async
contract the V17 backend never exercised), full kernel stub surface
(lock/waitqueue/completion/task/timer/memory/page), fault injection for reads/writes.

### 3.1 Verified design positives (dynamic, 51 checks — all passing)

| Invariant | Result |
|---|---|
| `pc_init` idempotent; limit = `PC_MAX_PAGES` (4096) from `memory_free_pages()/4` | PASS |
| fill-0 new page zeroed, VALID, counted; fill-1 reads disk bytes exactly | PASS |
| hit path via `pc_get` (stats.hits) + `pc_find` refcount balance | PASS |
| dirty → `pc_writeback_mapping` → image updated; dirty/writeback counters drain to 0 | PASS |
| two mappings fully independent (invalidate one, other survives) | PASS |
| pin → `pc_invalidate` = `-SE_BUSY`; unpin → succeeds | PASS |
| writeback I/O error → `-SE_IO` surfaced, page **re-dirtied** (retry), `error_seq` bumped | PASS |
| retry after clearing fault → clean | PASS |
| **drop-after-errors:** `PC_WB_RETRIES`=3 failures → page no longer dirty, `dropped_after_errors` counted (bounded loss, documented) | PASS |
| `block==0` dirty page never submitted (fs-hole guard) | PASS |
| `pc_shrink(1)` evicts clean pages, **dirty survives** | PASS |
| `pc_sync_all` propagates `-SE_IO`, returns 0 when clean | PASS |
| post-probe drain: ERROR page dropped by `pc_put` at refcount 0 | PASS |

Design notes (read-verified, no finding): second-chance LRU with pin/dirty/writeback
guards in `evict_one_locked`; batch flush loop bounded (`count<32 || total>=max`);
racer re-check after `pc_alloc_frame` drops the lock; flusher starts at `bg_threshold`
(`limit/10`), sleeps 50 ticks between passes, backs off 4× after wakeups.

### 3.2 D-63 (HIGH) — `pc_get` failed-fill branch livelocks with the page lock held

**Site:** `kernel/storage/pagecache.c` ~L355–360 (invalid-page branch of `pc_get`),
reached via the `continue` at ~L360 after a failed fill.

**Mechanism (all under one `spin_lock_irqsave(&pc_lock)`):**
1. Fill fails (`block_rw` error) → creator clears `PC_LOCKED`, sets `PC_ERROR`,
   calls `pc_put`, returns the error. A concurrent `pc_find`/`pc_pin` that ran during
   the I/O window (lock was dropped for the read) leaves an **extra reference** →
   refcount ≥ 1 instead of 0.
2. Any later `pc_get` on that key: lookup hits → `++refcount` → not LOCKED → not
   VALID → enters the invalid branch: `++refcount; if (--refcount) { continue; }`.
   With refcount ≥ 2 at entry the decrement never reaches 0, and `continue`
   **re-runs the loop without unlocking or yielding** — the ONLY wait point in
   `pc_get` is the `PC_LOCKED` branch.
3. Result: infinite spin **holding `pc_lock` with IRQs disabled** (`irqsave`).

**Blast radius:** UP — interrupts never re-enable → total system freeze (no timer, no
scheduler tick); SMP — every other core's `pc_*` caller spins on the same lock →
system-wide freeze. Trigger conditions: **a disk read error during page fill +
one concurrent lookup of the same page** — precisely the error path that must stay up.

**Dynamic proof (deterministic, no SMP needed):** `audit_v20_pc_test.c` performs the
fill with a reentrant `pc_find` inside `block_rw` (standing in for the concurrent
waiter) and a failing read; setup completes with the ERROR page holding refcount 1.
A `fork()`ed child then calls `pc_get` on that key — **the child hangs in the
invalid-fill loop and is SIGKILLed by the parent after 3 s** (would have `_exit`ed
immediately if the bug were fixed):

```
INFO D-63: child hung in pc_get invalid-fill loop (killed) -> livelock CONFIRMED
audit_v20_pc_test: checks=51 fails=0 -> ALL PASSED
```

**Fix direction (spec only, not applied):** in the invalid branch, either
(a) `--p->refcount` **and drop the lock + `pc_wait_locked(&flags)` + relock** before
`continue` (mirror the `PC_LOCKED` wait path), or (b) take the simpler route: if the
page is `PC_ERROR`, treat it like the not-found case (put the lookup reference,
unlock, retry via a fresh iteration). Also assert/underflow-guard `refcount` before
decrementing.

---

## 4. Findings ledger — 63

**3 High** (D-01, D-02, **D-63**) · **7 Medium** · **25 Low** · **1 Probe** · **27 Info** = **63**.
Mass TSV (separate axis): **17,466 rows** (17,159 C-corpus + 307 tooling-corpus).

## 5. Harness

`audit_v20_pc_test.c` — compile: `gcc -std=c11 -O0 -g -Ikernel -Ikernel/storage -o pctest
audit_v20_pc_test.c kernel/storage/pagecache.c kernel/kstring.c` (also clean under
`-fsanitize=address`). 51 checks / 0 fails; D-63 probe = fork + 3 s timeout + SIGKILL.

## 6. Environment

No QEMU/grub → no stage/boot runs this round (build state may be wiped; env, not
regression). No source changes; findings only.
