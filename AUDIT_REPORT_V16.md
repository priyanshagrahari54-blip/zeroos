# ZEROOS Audit — V16: kernel/shmem.c dynamic drive (host harness)

**Branch:** `arena/da9d1e88-zeroos` · **Scope:** `kernel/shmem.c` (557 L) + `shmem.h`
**Harness:** `audit_v16_shmem_test.c` — fake process/capability environment, fake
user-vaddr→page table with failure injection, page-leak tracker,
`shmem_debug_validate()` after every operation.
**Result:** **77 checks — ALL PASSED** (rc=0). Three findings: D-49 dynamically
confirmed, D-56 and D-57 new (INFO).

## D-49 (existing, now DYNAMICALLY CONFIRMED with quantified impact) — HIGH-relevant wedge

**Site:** `shmem_process_revoke`, `kernel/shmem.c` (mapping-unmap loop before the
`resident_pages==0` guard in one `||` evaluation).

**Root cause:** the revoke loop evaluates
`vmm_space_translate(...) != pages[page] || vmm_space_unmap_page(...) != 0 || owner->resident_pages == 0`
left-to-right in a single short-circuit chain. When the third term fires
(`resident_pages` forced/desynced to 0), **the PTE has already been removed** by the
second term, and the function returns `-ZEROOS_EBUSY` *before* clearing the
`mappings[]` record.

**Dynamic proof (harness):**
1. create + map object → resident=1, PTE present;
2. force `resident_pages=0` (simulating the counter desync the guard exists for);
3. `shmem_process_revoke` → `-EBUSY`, **PTE already gone** (`pte_present=0`),
   mapping record still `used`;
4. restore `resident_pages`, retry → `-EBUSY` forever: the mapping loop's first
   term (`translate != pages[0]`) can never succeed again.

**Impact:** permanent wedge — the owner can never revoke the capability
(EBUSY on every retry); caps, objects and the mapping slot leak until reboot.
Fail-safe (no memory unsafety) but unrecoverable without restart.

**Note:** the guard ordering itself was previously logged as D-49 from code read;
this run adds the runtime proof and the retry-forever consequence.

## D-56 (NEW, INFO) — `shmem_process_revoke` returns a hardcoded `0`

**Site:** `kernel/shmem.c` — `shmem_process_revoke()` final `return 0;`.

**Root cause:** no revocation counter exists (unlike `ipc_process_revoke`,
`kernel/ipc.c:775`, which does `++revoked` and returns the count). The shmem
variant drops every matching capability, destroys objects, then returns literal
`0` regardless.

**Dynamic proof:** before the call `np_live=3` (two objects); the call drops two
capabilities (instrumented drop trace) and frees `h2`'s pages (`np_live→1`,
`h` survives only via another process's cap) — yet the return value is `0`.

**Impact:** callers today only test `< 0` (`kernel/process.c:827,871`), so
behavior is correct. Any caller or diagnostic mirroring the ipc convention
(`if (revoke(p) > 0) …`) silently sees "nothing revoked". Undocumented divergence
between two sibling APIs — contract hazard, no current misbehavior.

## D-57 (NEW, INFO) — `shmem_grant` silently downscopes partial rights overlap

**Site:** `kernel/shmem.c` — `shmem_grant()`: `rights &= capability->rights;`
then `if (!rights) EPERM` else allocate.

**Behavior:** requesting `MAP|WRITE` from a source cap holding `MAP|GRANT|CLOSE`
returns **0 with `MAP` only** — the caller is never told the grant was reduced.
Contrast: `ipc_grant_rights` (`kernel/ipc.c`) returns `-EPERM` whenever the
requested set is not a subset of the source (`(rights & source) != rights`).

**Dynamic proof:** harness prints `grant partial-overlap rc=0` where the ipc-style
contract would return `-EPERM`.

**Impact:** fail-safe (the cap can never exceed the source; requesting a
disjoint set correctly returns `EPERM`), but callers cannot distinguish "full
grants" from "silently reduced grants" — a caller that assumes `WRITE` landed
gets `EPERM` later at map time with no clue the grant itself was reduced.
Divergence between two sibling grant APIs; same family as D-55's
convention-mismatch class.

## Design notes verified (not bugs)

- `shmem_close` requires `RIGHT_CLOSE` **in the capability's own rights**
  (shmem caps carry exactly the granted rights — no implicit all-rights default
  unlike ipc endpoint caps). Close of a `MAP|GRANT`-only cap → `EBADF` by design.
- close of an owner-mapped object → `EBUSY` (mapping must go first);
  `shmem_unmap` keeps the mapping record on inner failure → `EBUSY` retry works
  (as long as the D-49 wedge is not triggered).
- `shmem_create` size/flags validation and per-object page budget
  (MAX_PAGES=16, MAX_SIZE=64KB) enforced; allocation failure rolls back cleanly
  (`created=16` then `-ENOMEM` on the 17th, no leaks).
- `shmem_debug_validate()` cross-checks cap/mapping/operation refcounts and page
  allocation state — held up under every operation in the harness.

## Harness coverage (77 checks)

| Block | What it proves |
|---|---|
| create | size/flags validation, handle generation, page alloc+rollback, exhaustion |
| map | user-region vaddr (39-bit `ZEROOS_USER_BASE` group), aligned, MAP_WRITE rights, map_page failure rollback |
| unmap/close | EBUSY semantics both directions, stale handle, closed-cap `EBADF` |
| grant | mask-to-zero `EPERM`, pid validation, partial downscope (D-57), CLOSE-right model |
| revoke | D-56 return value, page/object teardown, refcount cascade |
| D-49 probe (last) | resident-guard wedge: PTE-removed + retry-forever |
| validate | `shmem_debug_validate()==0` after every operation |

## Environment / method notes

- Host build: `gcc -std=c11 -Wall -Ikernel -I. audit_v16_shmem_test.c kernel/shmem.c`.
- User vaddrs must sit inside `ZEROOS_USER_BASE` (0x00007f00_00000000 group) or
  `shmem_map` legitimately returns `EINVAL`.
- Exact stub signatures matter: `map_page(..., uint64_t physical, ...)`,
  `unmap_range(..., const uint64_t*, uint64_t)`,
  `vmm_space_translate(...) -> uint64_t` (const space), `process_acquire_live`.
- No source files were modified (audit-only rule).
