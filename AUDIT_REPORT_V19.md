# ZEROOS Audit — V19: deeply detailed audit of ALL stage certifications (stage1 → stage10)

**Branch:** `arena/da9d1e88-zeroos` · Read-only audit; no source changes.
**Scope:** the entire certification system — `tools/cert_lib.sh`, all ten
`tools/stage*.sh`, their Makefile wiring, every gate they run
(`g560_benchmark.py`, `abi_consistency.py`, `storage/host_selftest.sh`, host test
binaries), the marker/symbol/serial contracts they assert, and the CI/guest-harness
consumers of those contracts.
**Result:** fail-closed everywhere it was broken on purpose; one new finding
(**D-62, INFO**). Ledger: **62 = 2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 27 INFO.**

> Environment note: `build/` does not persist between sessions (wiped twice during
> this pass). All stage failures observed before a rebuild were that, not
> regression; everything below was re-verified after `make elf` / `make
> desktop-check` / `make hardware-core-test`.

---

## 1. Certification architecture (as verified)

```
make <stageN-...-cert> ──► tools/stageN_*.sh $(BUILD)
        │                      ├─ require_marker   (source text, serial contract)
        │                      ├─ require_symbols  (linked zeroos.elf via nm)   [stages 1–5]
        │                      ├─ require_binary   (runs host suites)           [stages 1–5]
        │                      ├─ raw exec of host suites                       [stages 6–10]
        │                      └─ real checkers: abi_consistency.py (2),
        │                         host_selftest.sh (3), g560_benchmark.py (10)
        └─ prerequisites pull the evidence: elf, hardware-core-test,
           desktop-check, compat-check  (never `iso` — grub unavailable here)

Runtime consumers of the serial contract:
  tools/boot_milestones.txt (142 lines, incl. 2 `never:` negative assertions)
      ^ shared by CI + tools/boot_test.sh (QEMU boot; needs qemu — unavailable here)
  .github/workflows/build.yml — QEMU jobs incl. the panic-diagnostics job that
      greps both stage1 panic markers from a dedicated EXTRA_CFLAGS build
```

Key config facts verified: `ZEROOS_BOOT_CERTIFICATION` is set **only** by
`make iso-test` (recursive `ZEROOS_CERTIFICATION=1`) — the testing-mode image;
production `make elf` (what stages 1–5 certify) omits it, and the
`#ifdef`-guarded markers (e.g. `session shell process reaped cleanly.`) exist in
source and are produced by the test image. `ZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS`
is set **only** by CI (`.github/workflows/build.yml:344`), which boots QEMU and
greps both panic markers from the serial log — so that pair has a real consumer.

---

## 2. Dynamic fail-closed matrix (deliberately broken evidence → gate must fail)

### 2.1 Empty build dir, all ten stages

| stage | result | first failure raised |
|---|---|---|
| 1 | **FAIL rc=1** ✓ | `linked kernel image not found: …/empty/zeroos.elf` |
| 2 | **FAIL rc=1** ✓ | same (symbols gate) |
| 3 | **FAIL rc=1** ✓ | same (before host_selftest runs) |
| 4 | **FAIL rc=1** ✓ | same (before binaries) |
| 5 | **FAIL rc=1** ✓ | same |
| 6 | **FAIL rc=127** ✓ | `empty/crypto-core-test: No such file` (also exhibits D-59 doubled path) |
| 7 | **FAIL rc=127** ✓ | `empty/display-core-test: No such file` |
| 8 | **FAIL rc=127** ✓ | `empty/compat-tests: No such file` |
| 9 | **FAIL rc=1** ✓ | `missing required binary: …/empty/desktop-tests` (friendly message) |
| 10 | **FAIL rc=1** ✓ | `stage10-cert: zeroos.elf missing` |

**10/10 fail-closed. No stage certifies an empty tree.**

### 2.2 Helper-level (`cert_lib.sh`)

- `require_marker` with a string that exists nowhere → **fails** with the
  expected message.
- `require_symbols` against a non-ELF file (`nm: file format not recognized`) →
  **fails** listing the missing symbol.
- `require_binary` for a missing binary → **fails** with build instructions.

### 2.3 cwd independence

`bash /home/user/zeroos/tools/stage1_scheduler_cert.sh build` executed from `/`
→ **PASS** (`repo_root` derived from `BASH_SOURCE`, `cert_resolve_build` joins
correctly).

---

## 3. Deep gate-by-gate results

### Stage 1 — scheduler (16 serial markers, 12 ELF symbols)

- **Dead-self-test sweep (all stages):** for every stage1–5 serial marker the
  enclosing function was located and required to have a non-definition
  reference. **49 markers checked → 44 directly called; the remaining 6 all sit
  in `kernel_main`, which `boot/boot.S:111` calls (`call kernel_main`). 0 dead
  self-tests.**
- Panic pair (`ZEROOS PANIC: scheduler panic diagnostics self-test`,
  `task-table invariant dump`) lives behind `ZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS`
  — **not dead**: CI-only build boots QEMU and greps both from serial
  (`build.yml:344–366`), asserting the expected timeout-124 panic.
- ⚠ `ZEROOS: scheduler priority-aging policy self-test passed.` has **no runtime
  consumer** anywhere (milestones / CI / boot_test) → part of **D-62**.

### Stage 2 — userspace (17 markers, 5 symbols, 2 executable checks)

- 3 of the "markers" are **code-snippet gates** (exact source lines such as
  `ZEROOS_ELF_PT_INTERP ||`, `source>~0ULL-length`) — strong: they must appear
  verbatim in `elf.c`/`exec.c`.
- `abi_consistency.py` has **10 distinct SystemExit paths** (syscall ID drift,
  macro drift, error-code drift, keycode drift…) — it can genuinely fail; not an
  always-pass script.
- `gcc -fsyntax-only abi_compile.c` runs under `-Werror`.

### Stage 3 — storage (6 markers, 3 symbols, `host_selftest.sh`)

`host_selftest.sh` (46 lines) is the strongest host executable of the ten:
happy path (gpt create → zjfs mkfs/mkdir/put → `cat | cmp` byte-exact → fsck)
**plus three negative tests**:
1. corrupt primary ZJFS superblock → fsck must log `using backup` → `--repair`
   → fsck must log `RESULT clean`;
2. corrupt primary GPT → list must fall back, repair must log
   `primary GPT rebuilt from backup`, and the result must be **byte-identical**
   to the good image (`cmp`);
3. corrupt **both** GPT copies → repair must **refuse with rc=2** and leave the
   image **byte-unchanged** (`cmp bad.img`).

Scope caveat (already logged in V18): it drives the **python** zjfs reference;
kernel `zjfs.c` host coverage now exists via the V17/V18 harnesses (recommendation
to wire into stage3 — not applied, audit-only).

### Stage 4 — hardware (9 markers, 3 symbols, 5 binaries)

- All markers present in source; `SMP CPU topology:` has a CI consumer
  (`build.yml:186` greps the exact `discovered=4 online=4` serial line).
- ⚠ `ZEROOS: IRQ ownership layer initialized.` has **no runtime consumer** →
  **D-62**.

### Stage 5 — desktop (6 markers, 2 symbols, `desktop-tests`)

- `session shell process reaped cleanly.` is inside `#ifdef ZEROOS_BOOT_CERTIFICATION`
  — correct by design: printed by the `iso-test` testing image; production branch
  is the `#else`.
- ⚠ `ZEROOS: session shell process started.` (printed unconditionally at
  `kernel/session.c:46`) has **no runtime consumer** → **D-62**.

### Stages 6–8 — security / gpu-media / compat (source patterns + host suites)

- Every pattern in stages 6–8 was checked for **test-only** satisfaction:
  **all hit real `src/` files** (no pattern satisfiable by
  `userspace/**/tests/` alone).
- Remaining weaknesses are V18's **D-61** (raw `grep -rnF` over source — matches
  comments; no ELF-symbol proof for kernel enforcement points) and **D-59**
  (no `cert_resolve_build`).

### Stage 9 — ai/perf (11 patterns + staleness + linked symbols + `resource-core-test`)

- **Staleness gate dynamically proven:** `touch userspace/desktop/src/nlp.c` →
  stage9 **fails rc=1** with `desktop-tests is older than …/nlp.c; rebuild it`;
  after `make desktop-check` → passes again (final PASS requires
  `resource-core-test`, built by the `hardware-core-test` prerequisite — the
  Makefile target wires this; invoking the script bare needs the build first).
- Linked-symbol check exists but is unanchored (**D-60**, proven in V18).
- Freshness loop covers `src/*.c` only, not headers (**D-61** sub-point).

### Stage 10 — release gate (`g560_benchmark.py`)

- **Negative dynamic:** measurements `total_idle_ram_mb=9999` → **rc=1**,
  `FAIL … (target 100-200 MB)`, report `overall_readiness = "FAILED - 1 target(s)
  out of range"`.
- **Positive dynamic:** in-range measurements → **rc=0**, provenance `measured`,
  subsystem stamps `CERTIFIED`, readiness `CERTIFIED against supplied measurements`.
- **No measurements:** stamps `GATE PASSED (host-side checks only, not measured
  on hardware)` / `TARGETS CONSISTENT, NOT CERTIFIED` (verified in V18) — the
  script's comments match its behavior.
- Target logic read end-to-end: `RANGE_TARGETS` uses inclusive `lo <= v <= hi`,
  `UPPER_BOUND_TARGETS` uses `v <= hi`; exit code `0 if all_ok else 1`
  propagates (the historical always-PASS bug is fixed and documented in-script).

---

## 4. Cross-consistency: stage markers ↔ runtime consumers

All 49 stage1–5 serial markers were checked for a consumer in
`boot_milestones.txt`, `tools/boot_test.sh`, or `.github/workflows/*`:

- **46/49 consumed** (guest milestones or CI QEMU greps) — including the
  CI-only panic pair and `SMP CPU topology:`.
- **3/49 unconsumed** → **D-62** below.
- Reverse direction: **83 guest milestones** are not required by any stage
  script. This is by design (the guest harness is the executor; stage scripts are
  the host-side contract subset) — recorded as an observation, not a finding.
- `boot_milestones.txt` also carries **2 `never:` negative assertions**
  (must-NOT-appear patterns) — negative coverage exists on the guest side too.

### D-62 — INFO — three stage serial markers have no runtime consumer (contract drift)

**Where:** `tools/stage1_scheduler_cert.sh`
(`ZEROOS: scheduler priority-aging policy self-test passed.`),
`tools/stage4_hardware_cert.sh` (`ZEROOS: IRQ ownership layer initialized.`),
`tools/stage5_desktop_cert.sh` (`ZEROOS: session shell process started.`).

**Root cause:** the stage scripts declare their markers as *"the serial contract
the guest boot harness matches on"*, but these three strings appear in neither
`tools/boot_milestones.txt`, `tools/boot_test.sh`, nor any CI workflow grep.
The gates therefore prove only *source presence of the print statement*; if the
corresponding self-test/print were ever removed from the executed path, no
runtime gate would notice.

**Impact:** gate-strength/consistency only — the enclosing functions are live
(part of the dead-self-test sweep: 0 dead), and the other 46 markers are
genuinely consumed. Fix shape: either add the three strings to
`boot_milestones.txt` (or a CI grep) or drop them from the stage marker lists so
the two contract lists stay in sync.

---

## 5. Verdict per stage

| stage | host gates | fail-closed (broken evidence) | deep issues found |
|---|---|---|---|
| 1 scheduler | markers + ELF symbols | ✓ rc=1 | D-62 (one marker unconsumed) |
| 2 userspace | markers incl. code snippets + symbols + py + gcc | ✓ rc=1 | none |
| 3 storage | markers + symbols + selftest w/ 3 negative tests | ✓ rc=1 | none (python-zjfs scope note, V18) |
| 4 hardware | markers + symbols + 5 binaries | ✓ rc=1 | D-62 (one marker unconsumed) |
| 5 desktop | markers + symbols + desktop-tests | ✓ rc=1 | D-62 (one marker unconsumed) |
| 6 security | 12 patterns + 3 suites | ✓ rc=127 | D-59, D-61 (V18) |
| 7 gpu/media | 13 patterns + 3 suites | ✓ rc=127 | D-59, D-61 (V18) |
| 8 compat | 9 patterns + compat-tests | ✓ rc=127 | D-59, D-61 (V18) |
| 9 ai/perf | patterns + staleness (proven) + nm + suite | ✓ rc=1/rc=127 | D-60, D-61 (V18) |
| 10 release | g560 range gate (proven ±) | ✓ rc=1 | measurements trusted-by-design (note) |

**Overall: the certification system is sound where it matters** — every gate
tested with deliberately broken evidence failed, all executables can fail, the
storage selftest has byte-exact negative coverage, stage9's freshness gate works,
and no self-test is dead. The residual issues are contract-drift/strength gaps
(D-59…D-62), not false-pass paths.

## 6. Method notes

- Dynamic proofs run against temp build dirs (`/tmp/v19/empty`) and doctored
  measurement JSONs; `touch`-based staleness test only changes file mtime
  (restored by rebuild; git state unaffected).
- `kernel_main` call-site resolution required `boot/boot.S:111` (asm lives in
  `boot/`, not `kernel/`) — a naive `kernel/`-only grep falsely reports it dead.
- Marker classification must ignore `#ifndef ZEROOS_*_H` include guards (they
  look like conditional compilation to a naive `#if` stack tracker).
- No source files were modified (audit-only rule).
