# ZEROOS Audit — V18: D-49 deep-dive · kernel zjfs write-path + crash-consistency fuzz · stage cert re-review

**Branch:** `arena/da9d1e88-zeroos` · Read-only audit; no source changes.
**Result:** zjfs write-path harness **202 checks ALL PASSED**; stage certs **10/10 PASS**
(after rebuilding the wiped `build/` tree); three new findings — **D-59, D-60 (LOW),
D-61 (INFO)**. Ledger: **61 = 2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 26 INFO.**

---

## Part A — D-49 deep-dive: revoke ordering, shmem vs ipc

**Original (V8):** *"D-49 — INFO — `shmem_process_revoke`: per-page EBUSY return
after partial unmap is not retryable (poison-pill on invariant drift)"*, site
`shmem.c:448–492`. **V16 dynamically confirmed** the wedge (see `AUDIT_REPORT_V16.md`).

### Why ipc cannot have this bug (by construction)

`ipc_process_revoke` (`kernel/ipc.c`) is a single pure loop:

```c
for (i...) if (capabilities[i].used && capabilities[i].owner==owner) {
    capability_drop_locked(&capabilities[i]);
    ++revoked;
}
return (int)revoked;
```

Capability drop touches **only refcounts inside the ipc subsystem** — there is no
per-capability *external* state (no page tables, no address-space records, no
resident counters). There is nothing to partially mutate before a guard fires, so
no ordering hazard exists. It also correctly returns the count (D-56 contrast).

### Why shmem is structurally exposed

`shmem_process_revoke` must synchronize **four state layers** in one locked walk:

| layer | owner | mutated by |
|---|---|---|
| PTEs in `owner->address_space` | vmm | `vmm_space_unmap_page` |
| `mappings[]` records | shmem | record clear (after loop) |
| `owner->resident_pages` | process | `--` per page |
| object pages / caps | shmem | later loops |

The guard `owner->resident_pages == 0` inspects **layer 3** but sits in the same
`||` chain **after** layer 1 has already been mutated:

```c
if (translate != pages[page] || unmap_page(...) != 0 || resident_pages == 0) {
    return -ZEROOS_EBUSY;      /* PTE already gone, record still live */
}
```

C evaluates `||` left-to-right with sequence points: by the time the third term
fires, the first two have executed for this page. The record-clear and cap-drop
loops are never reached → mapping record stays `used` while its PTE is gone →
every retry dies on term 1 (`translate != pages[0]`) → **permanent EBUSY**.

### Compounding impact (upgrade note)

Callers are process teardown (`process.c:827, 871`): `shmem_process_revoke(...) < 0`
makes destroy return `-1`. If the guard ever fires from natural invariant drift,
the exiting process can never release its shmem state — the wedge escalates from
"capability leak" to **failed process reaping** (slot/table leak). Classification
stays INFO (the precondition is invariant drift, which normal paths did not
demonstrate), but the impact-if-triggered is no longer cosmetic.

### Fix shape (documented only — not applied)

Evaluate the guard **before** any mutation for that page, e.g. two-pass:

1. pass 1: for every page, verify `translate == pages[page] && resident_pages > 0`
   (pure checks, no side effects);
2. pass 2: unmap + `--resident_pages` + record clear.

Or hoist `if (owner->resident_pages == 0) return -EBUSY;` above the loop and keep
a per-page `resident_pages > 0` check before each page's unmap. Either restores
the retryability invariant: *EBUSY must imply nothing was changed*.

---

## Part B — kernel zjfs write-path + real journal-replay crash fuzz

**Harness:** `audit_v18_zjfs_write.c` (ASan+UBSan, `-fno-sanitize-recover=all`),
building on V17's in-memory device. New: a **working minimal page cache**
(`pc_get/find/put/mark_dirty/writeback_mapping/invalidate` over `pc_mapping`'s
page list, `PC_VALID/PC_DIRTY` flags, disk I/O via `block_rw`), driving the real
`struct vfs_fs_ops` (`zj_ops`) directly — no fake VFS layer.

**Result: 202 checks — ALL PASSED.** Phases:

| Phase | What it exercises | Result |
|---|---|---|
| P2 write path | mkdir, create, lookup (pos+neg), link, rename, readdir, `map_page` alloc, data write → `fsync` (ordered commit: dirty page → writeback → journal → flush), **disk readback after cache drop**, `set_size`/truncate, `statfs`, `update_inode`, `unlink`, `zjfs_commit` | PASS |
| P3 replay | committed txn survives reopen-without-unmount; **uncommitted txn (`"lost"`) rolls back to NOENT**; pre-commit unlink holds | PASS |
| A (by design) | corrupt the COMMIT record of an **already-checkpointed** txn → txn stays intact, fsck clean — matches the design comment (commit checkpoints home images at step 5, so a later-corrupted record is discarded and home images are authoritative) | PASS |
| **B torn commit** | fault-inject **failure of the COMMIT-record write** mid-commit → `zjfs_commit` returns `-SE_IO`; reopen → replay **discards** the txn (NOENT), earlier txns intact, fsck clean | PASS |
| **C interrupted checkpoint** | fault-inject failure of the **first write after** the COMMIT record (checkpoint phase) → commit fails, but the COMMIT is durable; reopen → replay **REDOS** the txn to completion (present), fsck clean | PASS |
| P5 journal fuzz | 120 random byte-flips across the **real transaction journal** (DESC/COMMIT/JSB images), mount+unmount each time | 0 crashes, 120 mounts survived |
| P6 integrity | fresh write cycle post-recovery: `set_size` → `map_page` → pattern `0xCD` → `fsync` → cache drop → disk readback verifies; final unmount + fsck clean | PASS |

**Assessment:** the journal protocol is **solid** — the two halves of the commit
contract (discard-without-COMMIT, redo-with-COMMIT) both hold under injected
mid-commit I/O failure, and600+ total corruption iterations across V17+V18 never
crashed the kernel implementation. **No new zjfs findings**; D-58 (fsck fail-open)
remains the only one.

**Harness notes:** `vfs_inode_cached` returning NULL is a valid branch (orphan
path, `zjfs.c:1480`); inode `mapping.device/sectors_per_block` must be initialized
by the caller (real VFS does this — nothing in zjfs does); unmount commits any
open txn (so "crash simulation" = reopen *without* unmount); the `pc_*` writeback
consumes `mapping->device` + `page->block * sectors_per_block`.

---

## Part C — stage certification re-review (stage1 → stage10)

### Re-run: 10/10 PASS (after rebuild)

First run failed (`build/` tree wiped between sessions: `zeroos.elf`,
`crypto-core-test` missing — environment, not regression). Rebuilt via the
Makefile's own stage targets (they pull `elf`, `hardware-core-test`,
`desktop-check`, `compat-check` as prerequisites and avoid the `iso` target, which
needs `grub-mkrescue` — unavailable here):

```
stage1..stage10: all "…: PASS"   (make rc=0)
```

### Script review (478 lines read end-to-end)

Strengths: `set -euo pipefail` everywhere; `require_symbols` checks the **linked
ELF** (stronger than source greps); `require_binary` runs real host suites;
stage9 adds a **staleness gate** (refuses a `desktop-tests` older than its
sources) and a linked-symbol check; stage10's g560 gate **propagates failures**
(`return 0 if all_ok else 1`) and, without `--measurements`, honestly stamps
`"GATE PASSED (host-side checks only, not measured on hardware)"` /
`"TARGETS CONSISTENT, NOT CERTIFIED"` instead of `CERTIFIED` — both claims in its
comments verified against `tools/g560_benchmark.py:185–204`.

### New findings

#### D-59 — LOW — stages 6–10 bypass `cert_resolve_build`: absolute `BUILD=` produces a doubled path

**Where:** `tools/stage6…stage10` (`build_dir="${1:-build}"` then
`"$repo_root/$build_dir/…"`) vs `tools/cert_lib.sh` `cert_resolve_build`, whose own
comment documents exactly this failure: *"Without this an absolute BUILD= produced
$repo//tmp/whatever."* Stages 1–5 source `cert_lib.sh` and resolve correctly;
stages 6–10 never source it.

**Proof:** `bash tools/stage6_security_update_recovery_cert.sh /tmp/v18/abs` →

```
line 33: /home/user/zeroos//tmp/v18/abs/crypto-core-test: No such file or directory
```

while stage1 with the same argument correctly reports `/tmp/v18/abs/zeroos.elf`.

**Impact:** the documented `BUILD=` override contract works for stages 1–5 and
silently breaks the *path join* for 6–10 (they still fail loudly — fail-closed —
so it is a consistency/robustness defect, not a false pass). Fix shape: source
`cert_lib.sh` and use `cert_resolve_build` in stages 6–10.

#### D-60 — LOW — stage9 linked-symbol check is an unanchored substring match (false pass via prefix sibling)

**Where:** `tools/stage9…sh:52`:

```bash
nm "$desktop_tests" | grep -F " T $symbol"
```

`grep -F " T zd_nlp_parse"` also matches a line for `zd_nlp_parse_ex` — any symbol
that merely *starts with* the required name satisfies the gate. The shared helper
does it correctly (`cert_lib.sh:59`): `grep -qE "(^|[[:space:]])${sym}\$"` —
anchored at both ends.

**Proof (reproduction):**

```
echo "000000000000 T zd_nlp_parse_ex" | grep -F " T zd_nlp_parse"  → MATCH (would pass)
```

**Impact:** latent — today's binary contains the exact symbols, so the gate passes
legitimately; but a rename/refactor that leaves only a prefixed sibling would still
certify. Fix shape: anchor the pattern (or reuse `require_symbols`).

#### D-61 — INFO — stage6–8 marker gates are raw source-text greps with no link-time proof; stage9 staleness ignores headers

- Stages 6–8 (security / GPU-media / compat) verify their enforcement points
  (`net_fw_check_ipv6`, `sandbox_enforce_all`, `zd_update_verify_payload`, …) with
  `grep -rnF` over source trees. The pattern matches **any** occurrence — a
  comment, doc string, or dead declaration satisfies it. Stages 1–5 pair the same
  marker technique with `require_symbols` on `zeroos.elf` (proves the function is
  compiled and linked); stages 6–8 have no equivalent for the kernel-side
  functions (their host test binaries exercise other code paths).
- Stage9's freshness gate compares `desktop-tests` against
  `userspace/desktop/src/*.c` only — a change to a **header**
  (`userspace/desktop/include/*.h`, `userspace/include/**`) does not invalidate a
  stale binary.

**Impact:** gate-strength gaps only (the binaries that *are* run still execute
real assertions; nothing false-passes today). Fix shape: add `require_symbols`
checks for the kernel enforcement points in stage6, extend the `-nt` loop to
headers.

### Notes (not findings)

- Marker-string gates are inherently spoofable by writing the expected serial
  string into source; this is the documented design (the guest boot harness
  matches those markers on real hardware — unavailable here), and stages
  compensate with symbol/binary checks where it matters most.
- `--measurements` JSON content is trusted (no authenticity check — impossible
  offline); the report names the provenance, so the stamp is honest about it.
- Stage3's `host_selftest.sh` still exercises the **python** zjfs reference; the
  kernel implementation now has host coverage from V17/V18 harnesses (recommendation
  for a future cert: link `audit_v17_zjfs_fuzz` / `audit_v18_zjfs_write` into
  stage3 — audit-only, not applied).

---

## Harness / environment notes

- `make` default target fails at `iso` (`grub-mkrescue` absent — known environment
  limit); `make <stage-target>` builds exactly the needed host binaries and skips
  `iso`.
- `build/` does not persist across sessions — stage certs must be re-run after a
  rebuild (documented here so future passes don't misread this as regression).
- No source files were modified (audit-only rule).
