# ZEROOS — Deep Audit Report V8 (cumulative D-01 … D-49)

Eighth pass ("aur bhi check kro"): the **syscall dispatch layer** (`syscall.c`), IPC copy-path re-verification, `user.c` ELF builders, `session.c` first half, the **block layer** (`block.c`), **shmem**, `search`, `clipboard`, `notify`, and the file-transfer contract. Read-only audit — nothing fixed, workspace code untouched.

**Totals across V1–V8: 49 findings = 2 HIGH · 5 MEDIUM · 21 LOW · 1 PERF · 20 INFO.**

---

## 1. New findings this pass (D-47 … D-49)

### D-47 — INFO — `SYS_WAIT` timeout: signed cast defeats the wrap-saturation (inconsistent with the IPC deadline idiom)

**Where:** `kernel/syscall.c`, `ZEROOS_SYS_WAIT` case (line ~490–580).

**Code:**

```c
if (timeout) {
    deadline = timer_ticks() + timeout;
    if (deadline < timer_ticks())
        deadline = ~0ULL;              /* intended: saturate → "wait as long as possible" */
}
...
if ((long long)(deadline - timer_ticks()) <= 0) {
    result = -ZEROOS_ETIMEDOUT;        /* breaks */
    break;
}
```

**Root cause:** the expiry test casts the *unsigned* deadline difference to `long long`. That cast is a valid wrap-detection idiom **only while the difference stays below 2⁶³** — but the saturation branch deliberately sets `deadline = ~0ULL`, for which `~0ULL − now ≥ 2⁶³`, so the cast yields a **negative** value and the wait reports `ETIMEDOUT` on the very first check. The saturation line is therefore self-defeating dead logic: its whole purpose (survive `ticks + timeout` wrap and keep waiting) is inverted by the check that consumes it. The same applies to any explicit `timeout ≥ 2⁶³`.

**Contrast — the codebase already has the correct implementation next door** (`kernel/ipc.c:45–70`):

```c
if (timeout_ticks > 0x7fffffffffffffffULL)
    return -1;                          /* reject — EINVAL via caller */
...
static int ipc_deadline_expired(uint64_t deadline) {
    uint64_t delta = deadline - timer_ticks();
    return delta == 0 || delta > 0x7fffffffffffffffULL;   /* unsigned wrap idiom */
}
```

IPC rejects ≥2⁶³ timeouts outright and uses the unsigned idiom; `SYS_WAIT` accepts them and misbehaves.

**Impact:** a caller passing a "very long" timeout (e.g. `UINT64_MAX`, a natural attempt at "forever") receives an **immediate `ETIMEDOUT`** instead of waiting; a wrapped deadline likewise collapses to instant timeout rather than the intended maximum wait. No memory-safety effect, fails in the safe direction, and no in-tree caller passes such values (the infinite-wait path is `timeout == 0`). Semantics-only defect.

**Fix direction:** mirror `ipc_deadline_init`/`ipc_deadline_expired` — reject `timeout > INT64_MAX` with `EINVAL`, and test expiry with the unsigned idiom (`delta == 0 || delta > INT64_MAX`), or special-case `deadline == ~0ULL` before the signed compare.

**Classification: INFO** — unreachable with sane arguments, safe failure direction, pure semantics.

---

### D-48 — INFO — block submit: no lower bound on `sector_size` + `(uint32_t)` truncation *before* the capacity check

**Where:** `kernel/storage/block.c` — registration validation (line 105–107) and submit path (line ~878–896).

**Code:**

```c
/* registration: */
if (!device || !device->name[0] || !device->sector_size ||
    (device->sector_size & (device->sector_size - 1U)) ||
    device->sector_size > 4096U || device->sectors == 0)
    return -SE_INVAL;

/* submit: */
request->sectors = (uint32_t)(bytes / root->sector_size);   /* truncates first */
if (request->sectors > root->max_sectors)                   /* checks after */
    error = -SE_INVAL;
```

**Root cause (two coupled gaps):**

1. **Registration accepts `sector_size ∈ {1,2,4,…,16}`** — the check enforces non-zero, power-of-two and `≤ 4096` but never a *minimum*. Every real driver registers 512 or 4096, so the gap is latent.
2. **The sector count is narrowed to `uint32_t` before it is compared against `max_sectors`.** `bytes` is the sum of up to `BLOCK_MAX_SEGMENTS (32)` segments, each of which may legally be up to `UINT32_MAX` bytes on its first (un-coalesced) add — so `bytes` can reach ≈2³⁷. With a hypothetically small `sector_size` (≤16) the division `bytes/sector_size` can exceed 2³², the cast wraps, and the *wrapped* value can pass the `≤ max_sectors` check. The request is then dispatched with `sectors × sector_size ≠ Σ segment lengths` — a DMA-program vs. metadata mismatch.

**Reachability today:** requires a driver registering `sector_size ≤ 16` **and** a caller attaching >4 GiB of segments — neither exists in the tree (drivers use 512/4096; DMA segments are page-sized). With `sector_size ≥ 512`, `bytes/sector_size ≤ 2³⁷/512 = 2²⁸`, which fits `uint32_t` comfortably — the current code is safe by input accident, not by validation.

**Fix direction:** require `sector_size >= 512` at registration; compute `uint64_t sectors = bytes / sector_size` and compare in 64-bit before narrowing.

**Classification: INFO** — defense-in-depth gap on a contract the tree currently satisfies everywhere.

---

### D-49 — INFO — `shmem_process_revoke`: per-page EBUSY return after *partial* unmap is not retryable (poison-pill on invariant drift)

**Where:** `kernel/shmem.c:448–492`, called from `process.c:826–830` and `process.c:870–875`.

**Code (inner loop of the mapping walk):**

```c
for (uint32_t page = 0; page < mapping->page_count; ++page) {
    uint64_t address = mapping->virtual_address + page * VMM_PAGE_SIZE;
    if (vmm_space_translate(&owner->address_space, address) !=
            mapping->object->pages[page] ||
        vmm_space_unmap_page(&owner->address_space, address) != 0 ||
        owner->resident_pages == 0) {
        spin_unlock_irqrestore(&shmem_lock, flags);
        return -ZEROOS_EBUSY;          /* ← pages [0..page) already unmapped */
    }
    --owner->resident_pages;
}
```

**Root cause:** the failure check runs *after* `vmm_space_unmap_page` has already succeeded for the current page (C's `||` evaluates left-to-right: translate OK → unmap executed → *then* the `resident_pages == 0` guard is tested). If any of the three conditions trips at page *k > 0*, the function returns `EBUSY` with pages `0..k−1` **already removed from the address space but the `mappings[]` entry still `used`**. Every subsequent retry then fails at page 0 (`translate != object->pages[0]`, because that page is now gone) — a permanent `EBUSY`.

The caller treats `EBUSY` as retryable (`if (… || shmem_process_revoke(process) < 0) { unlock; return -1; }` — teardown aborts and presumably retries on a later reap). Retry safety genuinely holds for the **pre-mutation** failure paths (the `operation_refs != 0` guard fires before any unmap, and completed mappings are cleared idempotently), but **not** for the per-page path: state has moved past the point where a retry can succeed.

**Reachability:** the poison-pill needs `translate`/`unmap` to fail mid-loop or `resident_pages` to hit 0 while shmem pages are still mapped. Under the tree's invariants — teardown runs with `live_thread_count == 0` (no concurrent PTE mutators on this address space), `process_address_space_map_page` increments `resident_pages` at map time (process.c:949), and `vmm_space_unmap_page` does not touch the counter — the conditions cannot fire. The hazard is the *pattern*: any future accounting drift (or a second unmapper) converts a recoverable anomaly into an **un-reapable zombie process** with no log line and no self-recovery.

**Fix direction:** make the loop all-or-nothing — validate every page (`translate` matches) in a first pass, then unmap in a second pass; or on failure, roll back the already-unmapped pages before returning `EBUSY`.

**Classification: INFO** — unreachable under current invariants; design fragility with a severe failure mode if an invariant ever breaks.

---

## 2. Module reads this pass — verdicts

| Surface | Scope | Verdict |
|---|---|---|
| **`syscall.c` (778 L)** | full: write/exit/ipc/pipe/event/shm/spawn/wait/display/input/pci + fsyscall fallthrough + ABI self-validate | **CLEAN except D-47.** Every user pointer passes `process_address_space_is_user_range` (or `copy_*_user` translation) before touch; every length is bounded by the stack buffer *before* the copy (`message[256]`, `bytes[512]`, `write` buffer `[513]` with `length ≤ 512` before `buffer[length]='\0'`); SHM grant/map roll back capabilities on `copy_to_user` failure; `DISPLAY_INFO` size-checks `rsi ≥ sizeof(info)`; `PCI_LIST` count = `min(rsi, total)` with per-entry copies; `syscall_debug_validate` asserts syscall-number contiguity at boot. |
| **IPC copy paths (`ipc.c` receive/pipe)** | dequeue → copy regions re-read in full | **CLEAN — the earlier trust is now verified:** `ipc_receive_timeout` refuses `capacity < message->length` with `EOVERFLOW` *before* copying (message stays queued), pipe read copies `min(byte_count, capacity)`, both write `*length_out` from the clamped value — so the syscall layer's `copy_to_user(..., length)` can never exceed its stack buffer. Pipe ring math (`(head+i) % CAPACITY`, `byte_count ≤ CAPACITY`) correct; event coalescing single-bit design sound. |
| **`display_present_request_valid`** | full | **Panic theory REFUTED:** `bpp` is whitelisted to {16, 24, 32} (any other value → invalid), so `bytes_pp ∈ {2,3,4}` and `chunk_pixels = 256/bytes_pp` in syscall.c can never divide by zero. Width/height/stride/range all validated; `last_row ≤ 2³²` overflow guard documented and correct. |
| **`user.c` ELF builders (lines 146–1300)** | `build_child_code`, `build_child_elf`, `manager_emit_spawn/wait`, `build_manager_code` + stub fixups | **CLEAN.** All emission is into static page-sized images with compile-time offsets; `failure_jumps[8]` holds 6–7 entries (fits); rel8 fixup distances measured ≤112 (<128) and rel32 fixups are byte-exact — `stubs[i]+14` lands on the `e9` displacement and `stubs[i]+18` on the following instruction (opcode accounting verified: 2+2+3+5+1+4 = 17, displacement at +14); `child_size` is only embedded as an `imm64`, never used in address arithmetic. |
| **`session.c` 1–467** (V8 read; 468–768 was V4) | string builders, `fail()`, shell (`ls/cat/write/pci/rm`), `draw_text`, `session_paint_desktop` | **CLEAN.** `fail()`'s `tmp[24]/out[200]` chains all keep `k < 190/195` before the final three writes (max index 198); `append_*` helpers reserve the NUL (`pos+1 < cap`); `shell_cat`'s `tmp[257]` fits the worst case `read ≤ 256` (contract now verified in `fs_transfer`); `starts_with` stops at the shorter string's NUL; **panel overflow refused explicitly** (`panel_w > SESSION_PANEL_MAX_W → fail`) making `strip_pixels[r*panel_w + x]` an exact ≤ `1366*64−1` fit; `draw_text` clips horizontally (`cx+8 ≤ dst_w`) and vertically (`y ∈ [0,dst_h)`) so the unconditional label at `ox=12` cannot write past the strip on narrow panels. |
| **`block.c` (1211 L)** | registration, `block_request_add_buffer`, submit validation, merge, cancel, drain/fail, fault injection, watchdog scan/task, `block_reset_device` | **CLEAN except D-48.** `add_buffer` overflow-guards every `physical+length` in 64-bit, coalesces ≤4 MiB, never indexes `segments[BLOCK_MAX_SEGMENTS]` (the `count == MAX` case errors in the non-contiguous branch); submit checks `bytes % sector_size`, `lba > sectors` **before** `sectors − lba` (no underflow), applies `start_lba` only after bounds pass, rejects writes to read-only; merge rejects `c->sectors + request->sectors > max_sectors` (values ≤128, no add overflow); watchdog uses the unsigned `now − dispatch_tick` idiom (wrap ⇒ expired ⇒ correct), collects stalled requests into `expired[BLOCK_POOL_MAX]` (64 × 16 B = 1 KB stack) **with sequence numbers** and completes them via `block_complete_internal(…, expected_sequence)` — ABA-safe against a racing real completion; driver-expired path harvests interrupts once before resetting under the serialized `reset_lock`. Fault-injection `1U<<op` is safe (`op ≤ BLOCK_OP_FLUSH` enforced at submit). |
| **`shmem.c` (557 L)** | full: capability/object/mapping tables, create/grant/map/unmap/close/revoke, debug validate | **CLEAN except D-49.** `object_page_count_for_size` guards `size > ~0−(PAGE−1)` and `count ≤ MAX_PAGES (16)` → `pages[16]` stack arrays are 128 B; handle generations skip `0xffffffff` (stale-handle reuse impossible; slot permanently retired at exhaustion — fail-safe); grant does `rights &= capability->rights` (no escalation) and pins the target process *before* taking `shmem_lock` (documented lock order vs. teardown); `shmem_map` overflow-checks `va + length`, confines the mapping to the user canonical 512 GiB slot (`>>39` compare), maps pages **outside** the spinlock with a full rollback on partial failure, and only releases the mapping slot when the operation actually failed; `shmem_close` refuses (`EBUSY`) while mappings exist. |
| **`search.c` (595 L)** | parser (prefix + tokenizer), `zd_search_query` | **CLEAN.** `scratch[ZD_SEARCH_QUERY_CAP]` length-gated before copy; prefix match pre-checks `length > prefix_length`; tokenizer rejects `token_count ≥ 8` *before* indexing `tokens[]` and rejects `written+1 ≥ TOKEN_CAP` *before* each store (error paths return with the intent still zeroed); query clamps provider output with `total < ZD_SEARCH_MAX_RESULTS` on both the producer call (`MAX − total` capacity) and the ingest loop, then `write_count = min(total, capacity)` before touching `results_out`. |
| **`clipboard.c` (186 L)** | `c_copy`, `zd_clipboard_copy` head | **CLEAN.** `c_copy` writes `i < n && i+1 < cap` then NUL at `≤ cap−1`; `tlen ≥ ZD_CLIP_TEXT` and `app ≥ ZD_CLIP_APP` rejected before any copy. |
| **`notify.c` `zd_notify_visible`** | selection-sort collector | **CLEAN.** `while (count < capacity)` guards the single `out_ids[count++]` write (max index `capacity−1`); duplicate suppression via id scan; `best_index == MAX` break terminates when candidates run out. |
| **`fs_transfer` (`fsyscall.c`)** | read/write transfer contract (re-read for `shell_cat`/callers) | **CLEAN.** `length` clamped to `ZEROOS_FILE_MAX_TRANSFER`, 4096-byte bounce page, per-chunk `vfs_read/vfs_write` with `rc < chunk → break` (EOF/short) and `rc ≤ 0 → break`; `done` cannot exceed `length`, so `read()` never returns more than the caller's count — the `tmp[257]` assumption in `shell_cat` holds. |

## 3. Cumulative ledger (V1–V8)

| Sev | IDs | Count |
|---|---|---|
| HIGH | D-01 scancode OOB read, D-02 TLB shootdown IRQ-off ack spin | 2 |
| MEDIUM | D-03 wait-time wrap, D-04 cert grep markers, D-05 package-name traversal, D-34 DHCP FAILED absorbs errors, D-41 credit invariant unenforced | 5 |
| LOW | D-06, D-08, D-09, D-12, D-15, D-16, D-18, D-19, D-20, D-21, D-23, D-26, D-27, D-30, D-31, D-32, D-35, D-42, D-43, D-45, D-46 | 21 |
| PERF | D-13 string compare loops | 1 |
| INFO | D-07, D-10, D-11, D-14, D-17, D-22, D-24, D-25, D-28, D-29, D-33, D-36, D-37, D-38, D-39, D-40, D-44, **D-47 WAIT timeout cast**, **D-48 sector_size/truncation**, **D-49 shmem revoke poison-pill** | 20 |
| **Total** | | **49** |

## 4. Coverage achieved

- **Kernel syscall surface:** `syscall.c` (all cases) + `fsyscall.c` transfer/path (V1 + re-verify) + IPC copy paths (re-verified) + shmem (full) — the complete Ring-3 entry surface now has a full read behind it.
- **Kernel:** task, process, vmm, tlb, ipc, wait, smp, gdt, memory, elf/exec, isr, scancode (D-01), crypto, kstring (D-43/44), net stack (nic/stack/netif/l2/firewall/ipv6/dhcp/dns), storage (zjfs full, block, vfs, pagecache, gpt, ramdisk, ahci, nvme), display/fb/input/pci, **user.c builders**, syscall — `kernel.c` boot sequence remains the only large file with partial (V4) coverage.
- **Userspace:** full desktop src set (window, compositor, term+D-45, filemgr, browser, search, settings, formula, nlp, url, scancode, clipboard, notify), session.c (full), compat (android/compat/pe full).
- **Tools:** build_iso (+D-46), verify_iso, completion_matrix, verify_multiboot2, cert stage scripts (D-39), test suites.
- **Fuzz:** 12 components ≈7.5M checks (V5–V7); sanitizers on all 26 host tests + desktop + compat suites; `-O3` sweeps; kernel-wide `-fanalyzer`.

## 5. Reproduction quick-reference (V8)

```bash
# D-47 — WAIT with timeout >= 2^63 returns ETIMEDOUT immediately
#   (root cause: (long long)(deadline - now) with deadline = ~0ULL after saturation;
#    contrast kernel/ipc.c ipc_deadline_expired which uses the unsigned idiom)

# D-48 — registration accepts sector_size = 1; submit truncates before checking:
#   grep -n "sector_size > 4096\|(uint32_t)(bytes/root->sector_size)" kernel/storage/block.c

# D-49 — per-page EBUSY after partial unmap (non-retryable):
#   grep -n "vmm_space_unmap_page\|resident_pages == 0" kernel/shmem.c   # lines 465–475

# All V8 surfaces were read statically; no new binaries were needed.
# Existing suites still green: build-san (26 host + desktop + compat), audit_v7_fuzz (exit 0).
```

*No fixes applied — all findings open by task scope. Priority if fixing becomes allowed: D-01/D-02 → MEDIUMs (D-41, D-34, D-05, D-04, D-03) → LOWs with live triggers (D-45 first production caller, D-46 next custom ISO) → INFO hardening (D-47/48/49 are cheap one-liners that buy real invariant margin).*
