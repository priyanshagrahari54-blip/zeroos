# AUDIT REPORT V24 — `kernel/memory.c` (physical allocator, 589 lines)

Findings only; no source was modified. Harness: `audit_v24_memory_test.c`
(76 checks, plain + ASan, both `ALL PASSED`, rc=0).

**Scored findings this round: 0 → ledger stays 67.** Four observations below.

## Method

The simulated physical window `[0x10000, 512 MiB)` is `mmap(MAP_FIXED)` so the
allocator's "physical" addresses are valid host pointers. A synthetic
Multiboot2 block (one MMAP tag with 5 entries + END tag) is placed at
`0x1F000000` inside the window; `memory_init()` parses it exactly as at boot.
`spin_lock_irqsave`/`spin_unlock_irqrestore`/`spinlock_init` are single-thread
stubs; `outb $0xe9` (debug markers) is skip-emulated via SIGSEGV decode.
`__kernel_start`/`__kernel_end` are harness symbols (host addresses fall
outside the 512 MiB window, so the kernel reservation is a no-op here —
covered instead via `memory_reserve_physical` on in-window ranges).

Synthetic mmap layout → expected `managed/free = 69615`:
A `[64 KiB, 256 MiB)` = 65520 pages · B overlap of A (count-once check) ·
E firmware-reserved `[256 MiB, 256 MiB+1 MiB)` (must stay non-usable) ·
C starting at 512 MiB (clipped, skipped) · F `[496 MiB, 512 MiB)` = 4096
pages minus the multiboot block's own page.

## Invariants confirmed

| Invariant | Proof |
|---|---|
| Dual-bitmap policy: only firmware-usable, unallocated pages are handed out | 76 checks incl. reserved/overlapping/clipped regions |
| Overlapping AVAILABLE mmap entries counted exactly once | totals match 69615 exactly |
| Reservations round outward; usable ranges round inward | reserve + usable_range matrices |
| Lowest-first `page_alloc`, next-lowest `page_alloc_below`, top-down `page_alloc_contiguous` | addresses `0x10000`, `0x11000`, `>=0x1F000000` |
| Refcount lifecycle: retain/release/double-release/unaligned/out-of-window all guarded | full matrix; release of freed page = -1 |
| Contiguous runs: independent single-ref frames, released page-by-page or via `page_free_contiguous` | 4-page + 5000-page runs verified |
| `free_word_summary` stays consistent across alloc/free/exhaustion churn | free-every-3rd → realloc count == freed count |
| Exhaustion returns NULL exactly at `free_pages==0` (no bitmap over-scan) | got == expect |
| Re-init failure modes (odd address, missing END tag) leave everything reserved | total=free=0 |
| Multiboot policy self-test runs at init | serial capture contains "self-test passed" |

## Observations (not scored)

1. **Reserve-over-allocated strands the frame.** `memory_reserve_physical`
   over a page that is already allocated clears `usable` first; the page keeps
   its bitmap bit and refcount, but `memory_page_release` now refuses
   (`!usable_test`) and `memory_page_is_allocated` (usable && bitmap) flips to
   false — the frame is permanently stranded and its refs are frozen.
   Unreachable in the current boot order: the only caller is `fb.c:351` and
   `fb_init` (kernel.c:1473) runs before the first `page_alloc`, with
   interrupts still off — exactly the documented boot-only contract.
2. **`slab_*` API is dead.** `memory.h` declares `slab_create/alloc/free/
   destroy`, but no file in `kernel/` defines or calls them — a
   declare-without-implement surface that would fail at link time if adopted.
3. **`memory_init` has no re-entry guard.** A second call at runtime would
   rebuild both bitmaps under live allocations (in-tree it is called exactly
   once, kernel.c:1449). Other subsystems (e.g. `tlb_init`) gate on an
   `initialized` flag; this one relies on call-site discipline alone.
4. **`page_alloc_below` is O(n) over the managed window** (linear scan from
   page 0). By design for its two callers (AP trampoline needs the lowest
   free page below 1 MiB); noted as a perf characteristic only.

## Harness

`audit_v24_memory_test.c`: 76 checks, plain and `-fsanitize=address` both
`ALL PASSED` (rc=0). Ends by re-initializing three times (good → bad address
→ missing END → good) and confirming the allocator still hands out pages.

## Findings ledger — 67 (unchanged)

**3 High** (D-01, D-02, D-63) · **9 Medium** (incl. D-68) · **26 Low** · **1 Probe** · **28 Info** = **67**.
