# AUDIT REPORT V23 — `kernel/vmm.c` (page tables, 883 lines)

Findings only; no source was modified. Harness: `audit_v23_vmm_test.c`
(83 checks, plain + ASan, both `ALL PASSED`, rc=0).

## Method

Real `kernel/vmm.c` runs unmodified on the host. The physical allocator is a
registry over `aligned_alloc(4096)` pages (retain/release/refcount mirror the
kernel's bitmap contract). `write_cr3` (both `0F 22` and REX-prefixed forms)
and `cli/sti` are skip-emulated through a SIGSEGV handler that decodes the
instruction at the faulting RIP; `tlb_*` return 0. `memory_max_physical()`
returns the kernel's real 512 MiB constant.

Coverage: `vmm_init` identity mapping (2 MiB huge), `vmm_map_page`
(W^X / alignment / canonical / already-mapped / non-allocated-phys rejects),
`vmm_protect_page` (W^X, USER promotion), `vmm_is_user_range` (incl. overflow
and zero-length), `vmm_map_range`/`vmm_unmap_range` (overflow rejection, count-0),
2 MiB `split_2m` via protect-on-identity (neighbour translations preserved,
map-over-identity refused), MMIO map/unmap (NX+CD required, no USER, table
reclaim observed), and the full `vmm_space_*` lifecycle (slot-254 restriction,
USER requirement, page limits, activate/destroy active-refusal, double-destroy,
destroy-with-mapping releases, table-alloc failure injection).

## Invariants confirmed

| Invariant | Proof |
|---|---|
| Identity map covers `ZEROOS_MAX_PHYS_MEM` (512 MiB ≤ 1 GiB entry cap) | `translate(0x400000)==0x400000`, `translate(8GiB)==0` |
| W^X at all three entry points (map / protect / map_range flags) | 4 reject checks |
| `split_2m` preserves translations for the other 511 pages | neighbour translate checks after protect-split |
| MMIO entries are never OWNED, never USER, always NX+CD | reject matrix + unmap-owns guard |
| Empty-table reclaim actually frees pages | `frees` counter increments on mmio+space unmap |
| Space API cannot touch kernel identity (slot≠254) or map non-USER | both `-1` |
| `vmm_space_destroy` refuses active spaces, releases OWNED pages, is not idempotent | activate→destroy `-1`, kernel→destroy `0`, destroy→destroy `-1`, refcount back to baseline |
| TLB shootdown is synchronous and reaches other CPUs | `tlb.c` `request_remote_locked` waits for full ack mask, hard-fails on timeout (code read) |

## D-68 — page-table reclaim frees the table before clearing the parent entry
**Severity: Medium.** `kernel/vmm.c` reclaim sites (`vmm_unmap_mmio_page`
~L479, `vmm_space_unmap_page` ~L712, and the same pattern in
`vmm_space_destroy` ~L620) run `page_free(pt); pd[pd_index]=0;` — the table
page is released to the allocator while the parent PDE still points at it,
and only afterwards (plus a final `tlb_flush_all`) is the parent cleared.
Any concurrent walker of that space — a hardware page walk by another thread
of the same process, or a remote CPU that has the space active — reads the
freed, immediately reusable page as a page table: if the page has been
reused, a garbage PTE with PRESENT set translates to an arbitrary physical
address instead of faulting. The window is the `free → parent-clear →
flush` span on every last-entry unmap of a 2 MiB region.

Dynamic proof (harness probe): `page_free()` is hooked so that, at the moment
the reclaimed PT page is handed to the allocator, a sibling VA in the same
2 MiB region is translated through `vmm_space_translate()`. With the parent
entry still set, the walk returns the injected value
`probe=0xabcde000` (CHECK passes). If the order were fixed to
clear-parent → shootdown → free, the probe would return 0 and the CHECK
would fire. `memory_page_release`/`page_free` semantics were verified to
mirror the kernel (release only drops the ref; the bitmap is cleared by
`page_free`), so the exposure is real and not masked by allocator guards.

## Observations (not scored)

1. **Split-before-fail side effect:** mapping over an existing (identity)
   leaf performs the 2 MiB split first and only then returns `-1` at the
   present-leaf check. The split is semantics-preserving, so this is benign,
   but a rejected operation leaves page tables restructured.
2. **USER promotion of the kernel identity slot:** `vmm_protect_page(..., USER)`
   on a slot-0 address promotes the whole identity PML4/PDPT chain to
   user-accessible. Today only `kernel.c`'s self-test calls protect, and only
   on the slot-254 test VA, so no live path exposes it; the code comment at
   the promotion site documents the assumption.
3. **`vmm_space_destroy` partial-failure retry:** a `-1` mid-walk leaves the
   remaining OWNED PTEs present while already-released ones were only
   refcount-decremented; a retry re-enters `memory_page_release`, which
   rejects freed pages (`refcount==0`), so the destroy becomes permanently
   stuck rather than corrupting — no drift source was found that reaches
   this state.
4. **Caller-lock contract:** all in-tree `vmm_space_*` mutation is serialized
   by `process_lock` at the caller (`process.c` map/unmap/destroy, teardown
   comment in `shmem.c`), while `vmm.c` itself takes no lock — an implicit
   contract of the same class as D-66.

## Harness

`audit_v23_vmm_test.c`: 83 checks, plain and `-fsanitize=address` both
`ALL PASSED` (rc=0); 32 allocations, 19 frees, `probe=0xabcde000`.

## Findings ledger — 67

**3 High** (D-01, D-02, D-63) · **9 Medium** (+D-68) · **26 Low** · **1 Probe** · **28 Info** = **67**.
