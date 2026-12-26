# ZEROOS — Deep Audit Report V10: full-repo sweep + all open PRs (cumulative D-01 … D-50)

Tenth pass ("pura repo sare pr sb dhundho ache se"): **every open pull request audited end-to-end** (#76, #77, #78, #79 — #80 is this report series), plus a repo-wide danger triage of all files not previously deep-read. Read-only audit; no source changes.

**Totals across V1–V10: 50 findings = 2 HIGH · 5 MEDIUM · 21 LOW · 1 PERF · 21 INFO.**

---

## 1. Open-PR audits

### PR #76 — "detect divergent GPT backup entry arrays" → **CLEAN**

Full read of `gpt_scan` on the PR branch. Two hypotheses raised during review, both **refuted by the code**:

1. *"memcmp compares the backup with itself"* — refuted: when `have_primary`, the PR allocates a **second** `page_alloc_contiguous(entry_pages)` buffer for `backup_entries`; `entries` keeps the primary's raw bytes.
2. *"a larger backup geometry overflows `backup_entries`"* — refuted: `entry_pages` is a **constant maximum**, `(GPT_MAX_ENTRIES*1024 + PAGE-1)/PAGE`, sized for the worst legal header, not the primary's geometry.

Verified: header field offsets are the correct GPT layout (+40 FirstUsable, +48 LastUsable, +80 NumberOfPartitionEntries, +84 SizeOfPartitionEntry); the size guard `primary_bytes != bytes` short-circuits **before** `memcmp(entries, backup_entries, primary_bytes)` so mismatched lengths never read past either buffer; `gpt_error_names[]` extended in lockstep with `GPT_ERR_ENTRY_ARRAY_MISMATCH=17` and the `gpt_error_name` bound; both allocations freed on every path (including the `backup_status=NO_MEMORY` degradation where primary is still used). No leaks, no OOB, ABI-safe enum append.

### PR #79 — "Harden Stage 1" → **SOLID (real fixes), D-02 untouched, test-heavy**

Kernel/boot portion reviewed in full; tooling portion sampled (fail-closed test scripts).

**Real defects this PR fixes (verified in the diff):**
| Fix | Why it was broken in base |
|---|---|
| `vmm_unmap_page` / `vmm_space_unmap_page`: **clear PTE → invalidate → then `memory_page_release`** | Base released the frame *before* clearing the PTE — a freed page stayed mapped until the INVLPG, so the allocator could hand the page to someone else while the old translation still pointed at it (write-after-free window) |
| `vmm_unmap_mmio_page`: **defer `page_free(pt/pd/pdpt)` until after `tlb_flush_all`** | Base freed page-table pages immediately after clearing parents — remote CPU walkers could still be mid-walk through those pages (page-table use-after-free) |
| `root_mappings_visible_on_any_cpu()` replaces `active_root_for_cpu()==root` | The kernel half of every process root is shared through `root_table`; mapping kernel pages while a *different* root was active skipped the flush and left stale TLB entries on other CPUs |
| `boot/ap_trampoline.S`: CR0 mask `~0x60000004` → `~0x6000000c` | **TS (bit 3) was never cleared** → the first `FXSAVE64` after long-mode entry raises #NM (lazy-FPU trap) on every AP |
| `vmm_space_destroy`: preflight walk validates every owned leaf (`is_allocated`, `references > 0`, count == `space->mapped_pages`) and **detaches `PML4[USER]` before freeing anything** | Base tore down subtrees in-place and returned `-1` mid-walk on the first bad leaf, leaving a half-destroyed space |

**Review notes (not findings):**
- `tlb.c` ack-wait loop is still executed inside `spin_lock_irqsave(&tlb_lock)` — **D-02 (HIGH) is NOT addressed by this PR**; it only adds certification probe fields (`PROBE_READ`, retention checks) around the same structure.
- The remote `PROBE_READ` does `*(volatile uint64_t *)request.virtual_address` **on the remote CPU** — safe only because the sole callers (`vmm.c:968/1006` self-test) pass a kernel identity VA shared by all address spaces; a user VA would fault in the IPI handler. Caller discipline, cert-only (`ZEROOS_BOOT_CERTIFICATION`), noted for the record.
- `boot/isr.S` rework (frame anchored in `%r12`, `%r13` = gs-enter result, `andq $-16` before every C call, `cld` before calls) is internally consistent and guarded by new cert tests (`test_interrupt_gs_entry.py`, `verify_isr_abi_disassembly.py`); instruction-level verification was not exhaustively re-derived here — the PR's own stage-1 gates cover it.
- `task.c`/`interrupts.c` additions are test-only instrumentation (`#ifdef ZEROOS_TEST_SCHEDULER_*`, ISR ABI probe vectors); production paths unaffected.

### PR #78 — "ACPI S5 power-off, Stage 6 lifecycle" → **sampled CLEAN; fixes the stray-file wart**

Reviewed: `syscall.c` (+301), `block.c` health state machine (+77), `process.c` session model (+72), `vfs.c`/`zjfs.c` sync-clean, `shmem.c`, `power.c`.

- **New syscalls bounded:** `SOCKET_SEND` rejects `rsi==0/0xffffffff`, port∉[1,65535], clamps/checks `length ≤ NET_UDP_SOCKET_PAYLOAD_MAX` before the stack buffer, range-checks the payload; `SOCKET_RECEIVE` clamps `capacity` to the buffer size and copies `result ≤ capacity`; `RANDOM` range-checks then **zeroes its stack buffer on every exit path**; `CLOCK` separates scalar and structure forms with an explicit `rdi==0 && rsi!=0 → EFAULT` rule.
- **The suspicious double `block_fail_list` is provably safe:** followers are only collected when `request->op == FLUSH && status < 0`, while the first `block_fail_list` sits inside the retry branch whose `retryable` requires `block_health_op_retry_safe(op)` = **READ or WRITE only** — so `followers != 0` ⇒ `retryable == 0` ⇒ the retry branch (and its lock-held finalize) is unreachable with followers; the two calls can never both execute. The comment ("Defensive: a rejected FLUSH must have nothing to retry") is honest. (Checked specifically because `block_finalize_chain` re-acquires `device->lock`, which would self-deadlock if that branch were reachable — the non-recursive spinlock is confirmed in `sync.c`.)
- **Session inheritance:** children inherit `session_slot/generation` but get `session_owner=0` — only the opener can lock/logout/revoke. Correct least-privilege.
- **`vfs_sync_clean_all` / `zjop_sync_clean`:** commit + `zj_write_clean` without freeing the fs (volume stays mounted if firmware ignores S5); mount lock held across the walk (sleeping `kmutex`, fine).
- **`power.c` bounce window:** dual limits are consistent, not contradictory — `POWER_ACPI_TABLE_MAX` (1 MiB) caps the *direct-map* path; the *bounce* path separately rejects `pages > POWER_ACPI_BOUNCE_PAGES` (64 = 256 KiB), matching the comment "larger tables declined rather than partially parsed". Map/unmap loops iterate exactly `page_count`.
- The PR **deletes the stray `kernel/memory.c\``** (see D-50).

### PR #77 — "ZEROOS UI design stack" → **spot-clean**

New render stack: `draw.c` (756), `paint.c` (910), `font.c`, `theme.c`, generated `font_atlas_data.c` (8050), tests (47 `ZD_CHECK`s in `test_draw.c`).

- All primitives route through a single `eff()` that intersects the rect with **bitmap bounds and the active clip**, returning `{0,0,0,0}` on empty; row writes are `pixels + y*stride_px + x` with `x < width`, `y < height` guaranteed by `eff`; `blend_px` re-checks the clip per pixel.
- Residual nit (not elevated): `eff` computes `r.x + r.w` in signed 32-bit — a pathological rect near `INT32_MAX` could overflow before clamping; all in-tree callers pass layout-space rects (screen-bounded), and `zd_rect_empty` guards the negative-width result.

---

## 2. New repo finding

### D-50 — INFO — stray tracked file `kernel/memory.c\`` (17 KB duplicate, backtick in filename)

**Where:** repo root → `kernel/memory.c\`` — present in base `668b82b`, `origin/main`, and this branch (`git ls-files | grep '`'` matches exactly one file).

**Evidence:** `git show '668b82b:kernel/memory.c\`'` → 17,165 bytes beginning `#include "memory.h"` + Multiboot mmap parsing — i.e. a full copy of `kernel/memory.c` whose filename carries a trailing backtick (classic shell mishap: an unclosed backtick in a `cp`/redirect command that then committed).

**Impact:** none on the build — `Makefile:315` builds `$(BUILD)/memory.o` from `kernel/memory.c` via the normal pattern rule, and no target references the backtick name (grep count0). It is dead weight that pollutes the tree, confuses `find`/`wc`/IDE indexing, and would break any tool that shell-quotes filenames naively. **PR #78 already deletes it.**

**Fix direction:** merge PR #78 (or delete the file directly) and add a CI check rejecting tracked filenames outside `[A-Za-z0-9._/-]`.

**Classification: INFO** — hygiene only, zero build/runtime effect today.

---

## 3. Repo-wide triage of previously unread surfaces

- **Classic dangerous functions (`strcpy`, `strcat`, `sprintf`, `gets`) in production C/asm: ZERO hits** across `kernel/`, `userspace/desktop/src`, `userspace/session`, `userspace/compat/src`, `boot/` — the tree uniformly uses the bounded helpers (`ksnprintf`, `za_copy`, `f_copy`, `append_*`).
- **Foundations read this pass:** `sync.c` (spinlock = non-recursive test-and-test-and-set with correct irqsave ordering; rwlock is writer-preferring and used only by `kernel.c` self-tests; atomic helpers null-safe) — CLEAN. `timer.c` (atomic ticks, TSC→ns with frequency guard, CMOS/BCD wallclock with leap-year math) — CLEAN. `pic.c` (EOI cascade order, irq<16 + skip-2 unmask guards) — CLEAN. `kernel/session.c` (thin stage-5 launcher, serial-fail path) — CLEAN. `input_core.c` (device table with `next_id` wrap guard returning `-1`) — CLEAN. Pattern-scan of `ksync`, `sandbox`, `resource_core`, `mouse_core`, `net_socket`, `scheduler`, `crc`, `usb_core`, `net_core` — all loops bounded by `sizeof`/named constants or explicit NUL scans; no unbounded writes found.
- **Stray-file check across the tree:** only D-50.
- Standing environment limits unchanged: no QEMU/grub, no fixes applied.

## 4. Cumulative ledger (V1–V10)

| Sev | IDs | Count |
|---|---|---|
| HIGH | D-01, D-02 | 2 |
| MEDIUM | D-03, D-04, D-05, D-34, D-41 | 5 |
| LOW | D-06, D-08, D-09, D-12, D-15, D-16, D-18, D-19, D-20, D-21, D-23, D-26, D-27, D-30, D-31, D-32, D-35, D-42, D-43, D-45, D-46 | 21 |
| PERF | D-13 | 1 |
| INFO | D-07, D-10, D-11, D-14, D-17, D-22, D-24, D-25, D-28, D-29, D-33, D-36…D-40, D-44, D-47, D-48, D-49, **D-50 stray `memory.c\``** | 21 |
| **Total** | | **50** |

## 5. PR-level summary (for reviewers)

| PR | Verdict | Notable |
|---|---|---|
| #76 GPT entry-array divergence | **CLEAN — mergeable** | both review hypotheses refuted; bounds/short-circuit/leaks all verified |
| #79 Stage-1 hardening | **SOLID — mergeable** | 5 real fixes verified (incl. AP lazy-FPU #NM, two page-lifetime bugs); does **not** fix D-02; isr.S covered by its own cert gates |
| #78 ACPI S5 + lifecycle | **sampled CLEAN — mergeable** | new syscalls bounded; flush-follower logic provably safe; deletes D-50's stray file |
| #77 UI design stack | **spot-clean** | centralized clip architecture; generated atlas dominates the diff |
| #80 this report series | OPEN | docs + fuzz harnesses only |

*Reproduction for D-50: `git show '668b82b:kernel/memory.c\`' | head` · `grep -c 'memory\.c\\`' Makefile` (=0). Prior reports carry all other reproduction commands.*
