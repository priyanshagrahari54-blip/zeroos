# ZEROOS dynamic linking contract

Status: COMPLETE for v2 (kernel spawn path, userspace loader, TLS with
thread-pointer setup, RELRO downgrade via `MPROTECT`, filesystem-backed
`DT_NEEDED`/`PT_INTERP` acquisition, and the v2 relocation set are all
implemented and gated by host tests plus the certified boot). Tracked as
FR-USP-13 in `ZEROOS_REQUIREMENTS_DOCUMENT.md`.

This document is the design authority for dynamic ELF execution. It follows
the stage-2 requirement: PT_INTERP validation, interpreter mapping, load
bias, auxv, relocations, GOT/PLT, W^X, RELRO posture, and fail-closed
handling of malformed inputs. Anything not stated here is not part of the
contract. Section 10 records how every former v1 non-goal was closed.

## 1. Model

ZEROOS splits dynamic execution the way production systems do:

* the **kernel** maps a main executable and its interpreter, builds the
  initial stack (including the auxiliary vector), bootstraps the
  interpreter with a bounded relocation set, and starts the thread at the
  *interpreter* entry point;
* the **interpreter** (`build/zeroos-ld.so`, source in
  `userspace/loader/`) parses the auxiliary vector, walks the main
  image's `PT_DYNAMIC`, acquires `DT_NEEDED` objects from the spawn
  preload list, applies relocations (GOT/PLT included), and transfers
  control to the main image's entry point with the original stack.

The static `SPAWN` path is unchanged: it still rejects `PT_INTERP` and
`PT_DYNAMIC` with `-ZEROOS_EINVAL`. Dynamic images are only accepted
through the new `SPAWN2` syscall, so no existing caller can accidentally
enter the dynamic path.

## 2. Address space layout (all inside PML4 slot 254)

| Region | Base | Size | Notes |
| --- | --- | --- | --- |
| main image | `ZEROOS_USER_BASE` (`0x7f0000000000`) | < `0x1f0000` | ET_DYN, bias = base − min vaddr; kept below stack reservation |
| user stack | `ZEROOS_USER_STACK_FLOOR` (`+0x1f0000`) | 64 KiB | top page committed initially; bounded downward demand growth |
| interpreter | `ZEROOS_USER_INTERP_BASE` (`+0x200000`) | 2 MiB slot | ET_DYN only |
| library *n* | `ZEROOS_USER_LIB_BASE + n*0x200000` | 2 MiB slot each | `n < ZEROOS_SPAWN2_MAX_LIBRARIES` (4) |
| file mmap window | `ZEROOS_USER_BASE + 0x40000000` | existing | no overlap with the slots above |

Every image must fit inside its slot; `exec_spawn2` checks the collected
`lowest/highest` runtime range and fails with `-ZEROOS_EINVAL` otherwise.
Slots are pairwise disjoint by construction, so cross-image overlap is
rejected before any page is mapped.

## 3. SPAWN2 ABI

New syscall `ZEROOS_SYS_SPAWN2 = 56`, feature bit
`ZEROOS_ABI_FEATURE_SPAWN2 (1<<12)`, reported by `ABI_INFO`.

```c
#define ZEROOS_SPAWN2_MAX_LIBRARIES 4U
#define ZEROOS_SPAWN2_DESC_WORDS 12U   /* size of the v1 descriptor */

struct zeroos_spawn2_library {
    uint64_t image;       /* user pointer to ELF bytes */
    uint64_t image_size;  /* 1..ZEROOS_EXEC_MAX_IMAGE */
};

struct zeroos_spawn2_desc {
    uint64_t size;            /* must be <= sizeof(descriptor); v1 == 96 */
    uint64_t flags;           /* ZEROOS_SPAWN2_FLAG_* (see below) */
    uint64_t image;           /* main executable (PT_INTERP required) */
    uint64_t image_size;
    uint64_t interpreter;     /* interpreter image bytes */
    uint64_t interpreter_size;
    uint64_t libraries;       /* user pointer to array of libraries */
    uint64_t library_count;   /* 0..ZEROOS_SPAWN2_MAX_LIBRARIES */
    uint64_t argv;  uint64_t argc;
    uint64_t envp;  uint64_t envc;
};
```

Version rule: the kernel accepts `size` in
`[ZEROOS_SPAWN2_DESC_WORDS*8, sizeof(struct)]` and treats bytes past `size`
as zero; `size` larger than the kernel struct is rejected. Unknown flag
bits (anything outside `ZEROOS_SPAWN2_FLAG_MASK`) are rejected with
`-ZEROOS_EINVAL`. Argument bounds match `SPAWN` (`ZEROOS_EXEC_MAX_ARGUMENTS`,
`ZEROOS_EXEC_MAX_STRING`, `ZEROOS_EXEC_MAX_IMAGE` per image).

Flag bits (v2):

| flag | value | meaning |
| --- | --- | --- |
| `ZEROOS_SPAWN2_FLAG_FS_NEEDED` | `1<<0` | acquire every `DT_NEEDED` not covered by the preload list from the filesystem |
| `ZEROOS_SPAWN2_FLAG_FS_INTERP` | `1<<1` | acquire the interpreter from the filesystem instead of the `interpreter`/`interpreter_size` buffers |

With `FS_INTERP`, `interpreter` and `interpreter_size` must both be zero
(and vice versa: embedded interpreter requires both non-zero) — mixing the
two acquisition modes in one spawn is rejected with `-ZEROOS_EINVAL`.

The descriptor is copied once from user memory; the kernel then copies each
image into its own staging buffer, so the parent may free or modify its
buffers immediately after the call (no TOCTOU window between validation and
mapping — validation and mapping always read the same kernel-owned copy).

## 4. Kernel validation (fail closed)

All checks live in `kernel/elf_dynamic.c` as pure functions over byte
buffers (host-tested by `tests/elf_dynamic_test.c`).

Main image (`SPAWN2`):

1. `elf_collect` with `ALLOW_INTERP | ALLOW_DYNAMIC`; static loads keep
   both flags clear and therefore keep rejecting these segments.
2. exactly one `PT_INTERP`; its payload is a NUL-terminated absolute path
   of 2..127 bytes with no `//`, no `.`/`..` components, no control bytes,
   and the NUL as the final byte. In embedded mode the path is validated
   but not resolved by the kernel (image acquisition stays with the
   caller). With `FS_INTERP` the kernel resolves the **canonical**
   interpreter path `/lib/ld-zeroos.so` through the VFS and reads the
   interpreter image from there (section 5). Decision: there is exactly
   one interpreter path; the `PT_INTERP` string in the image is enforced
   by the image contract (`tools/test_dynamic_linker.py` requires it to
   equal `/lib/ld-zeroos.so`) rather than honored as an arbitrary
   indirection at spawn time.
3. exactly one `PT_DYNAMIC` is optional for main, required for libraries.
4. a `PT_PHDR` must exist and `program_header_address` must be non-zero —
   the loader derives the main load bias as `AT_PHDR − PT_PHDR.p_vaddr`.
5. relocation set (`DT_RELA` + `DT_JMPREL`) ⊆ {NONE, COPY, 64, GLOB_DAT,
   JUMP_SLOT, RELATIVE, TPOFF64, DTPMOD64, DTPOFF64, TLSDESC, IRELATIVE,
   32, 32S}. `DT_TEXTREL` stays rejected (W^X). **`DT_REL` on x86-64
   stays rejected with `-ZEROOS_EINVAL`** — the architecture uses RELA
   exclusively and the loader implements no REL path; this is an explicit
   decision, not a gap (section 10). `DT_RELR` compact tables are
   accepted (`DT_RELR`/`DT_RELRSZ`/`DT_RELRENT`) and applied by the
   loader (section 8).

Interpreter image:

1. `ET_DYN`, mapped at `ZEROOS_USER_INTERP_BASE`, no `PT_INTERP`
   (chained interpreters rejected).
2. relocation set ⊆ {NONE, RELATIVE} — the interpreter must be
   self-sufficient after bootstrap; anything else is rejected.

Libraries: `ET_DYN`, no `PT_INTERP`, `PT_DYNAMIC` required, `DT_SONAME`
required, relocation set same as main.  A shared object's `e_entry` is 0,
so library loads waive the entry-in-an-executable-segment rule through
`ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY`; main and interpreter loads keep it.

Cross-module: every `DT_NEEDED` string (in main and in each library) must
equal the `DT_SONAME` of one of the preloaded libraries **or** — when
`FS_NEEDED` is set — be acquired from `/lib/<name>` during the spawn
(section 5). Unresolved names fail the spawn (`-ZEROOS_EINVAL`, or
`-ZEROOS_ENOENT` when the filesystem read fails). Acquired names must be
plain file names: 1..`ZEROOS_DYN_NAME_MAX` bytes of `[A-Za-z0-9+._-]`,
no path separators, no `.`/`..`. Modules with symbols (`DT_SYMTAB`) must
provide `DT_HASH` or `DT_GNU_HASH` (at least one; both allowed) plus
bounded `DT_STRTAB`/`DT_SYMENT == 24`.

Every dynamic-section pointer must land inside one of the image's own
`PT_LOAD` `[vaddr, vaddr+memory_size)` ranges, `DT_RELAENT == 24`,
`DT_RELASZ % DT_RELAENT == 0`, and relocation counts are capped.

## 5. Load sequence and rollback

`exec_spawn2` holds the exec workspace lock for the whole operation:

1. copy + validate descriptor, argv/envp, then each image into the single
   staging buffer; validate module-local rules as each is copied and
   record `DT_NEEDED`/`DT_SONAME` strings in workspace scratch;
2. `process_create` + limits (4 threads, 4 ports, 64 shm — same as
   `SPAWN`);
3. acquisition pass (v2): with `FS_INTERP`, read `/lib/ld-zeroos.so`
   from the VFS into a kernel buffer (the caller's interpreter buffers
   must be empty); with `FS_NEEDED`, run `elf_dynamic_missing_needed`.
   These paths resolve against the volatile namespace root (`/`, a
   kernel-created zjfs RAM disk mounted by the storage task alongside
   `/ram`), because the VFS only resolves absolute paths through a
   mounted superblock.
   and — for each still-unmatched `DT_NEEDED` — validate the name and
   read `/lib/<name>` from the VFS, parsing each result with the
   library policy (soname required). Every acquired image joins the
   preload list for validation and load;
4. load main → slot check; load interpreter → slot check; apply the
   interpreter bootstrap relocations (section 6); load each library →
   slot check (re-reading acquired images from the VFS); run the
   cross-module `DT_NEEDED` check against the completed list;
5. capture `PT_TLS` templates for every module and place them below
   `ZEROOS_USER_BASE` (section 7); map the top stack page and build the
   initial stack (section 7). Lower stack pages are fault-grown within the
   fixed 64 KiB reservation;
6. `thread_create_user(child, interpreter_entry, stack_pointer)` with
   the child's thread pointer (`fs_base`) preset to the TLS block.

Any failure unmaps everything loaded so far **by result-carried segment
ranges** (`elf_unload_image(process, result)` no longer re-parses image
bytes — the staging buffer has been reused by then), frees the stack
pages, aborts the `PROCESS_NEW` child, and returns the original error.
Exactly-once release is covered by the host rollback-oriented tests and
the existing process abort paths.

## 6. Interpreter bootstrap relocation

After the interpreter is mapped, the kernel applies its own `DT_RELA`
entries itself, but only `R_X86_64_RELATIVE` (and `R_X86_64_NONE`), only
to addresses inside the interpreter's mapped segment ranges (u64 write
fully contained in one segment — no hole crossing), computed as
`*(u64*)(bias + r_offset) = bias + r_addend` through the translated
physical page. This is the ZEROOS contract for interpreter
self-sufficiency: the loader does not need a self-relocation prologue,
and the kernel never applies relocations to the main image or libraries —
that is the loader's job. The bounded set is validated before mapping
(unsupported types fail the spawn before any page is touched).

## 7. Initial stack and auxiliary vector

Layout from high to low addresses (unchanged parts marked):

```
[ ZEROOS_ZO_PRELOAD_TABLE ]   (dynamic spawns only, pushed first)
[ environment strings ]
[ argument strings ]
[ pad to 16 ]
[ auxv pairs ]
[ envp pointers + NULL ]
[ argv pointers + NULL ]
[ argc ]
```

Auxiliary vector (standard keys unchanged):

| key | value |
| --- | --- |
| `AT_PHDR` | main program-header table (runtime) |
| `AT_PHENT` / `AT_PHNUM` | main phdr geometry |
| `AT_PAGESZ` | 4096 |
| `AT_BASE` | **interpreter load bias** (was hard-coded 0; static spawn keeps 0) |
| `AT_ENTRY` | **main image entry** (never the interpreter's) |
| `AT_ZO_PRELOAD_TABLE` (`0x5a4f0001`) | runtime address of the preload table |
| `AT_ZO_TLS` (`0x5a4f0002`) | runtime address of the static-TLS block (dynamic spawns with TLS only) |

The preload table is the ZEROOS auxv extension (`ZEROOS_ZO_*` constants
are mirrored in the public and kernel headers and checked by
`abi_consistency.py`):

```c
struct zeroos_zo_preload_entry { uint64_t base; uint64_t phdr; uint64_t phnum; };
struct zeroos_zo_preload_table {
    uint64_t count;
    struct zeroos_zo_preload_entry entries[ZEROOS_SPAWN2_MAX_LIBRARIES];
};
```

It gives the loader each library's load bias and phdr table without
scanning the address space. Static `SPAWN` stacks keep the historical
14-word auxiliary vector (7 pairs) and no table; dynamic `SPAWN2` stacks
carry 16 words (8 pairs, the extra pair being `AT_ZO_PRELOAD_TABLE`).
When a TLS block is present the vector grows to 26 words: the 16, plus
the `AT_ZO_TLS` pair, plus the 8-word static-TLS description struct
(`tp`, `module_count`, `tpoff[0..4]`, `reserved`) that the pair's value
points at.  The struct must stay even-sized: it sits inside the auxv
pair stream, and an odd word count would shift every following
`(type, value)` pair (the loader would lose `AT_ZO_PRELOAD_TABLE` and
exit 120).

Static TLS (v2, "Variant II"): the kernel copies each module's `PT_TLS`
template into read/write, non-executable pages at the **top of the
slot-254 user window** (`ZEROOS_USER_BASE + 1 GiB`, growing down; a
block below `USER_BASE` would sit in PML4 index 253, which
`vmm_space_map_page` rejects because user mappings must stay in the
user PML4 entry). The block is aligned to the maximum module alignment
(capped at 64 KiB; total cursor capped at 1 MiB), with the main image's
template nearest the thread pointer so its `TPOFF` values are the small
negative offsets that initial-exec code computes at compile time. For
module `i`, `tpoff[i]` is the block-relative offset handed to
`TPOFF64`/`DTPOFF64`/`TLSDESC` resolution: `block_base + tpoff[i]` is
the module's template. The thread pointer (`fs_base`, set in
`kernel/thread.c`) addresses the block; there is no TCB at `%fs:0`.
`AT_ZO_TLS` publishes the block base so the loader and `__tls_get_addr`
can resolve `DTPMOD64`/`DTPOFF64` pairs. The `TLSDESC` resolver returns
the item's TP offset in `%rax`; the general-dynamic `__tls_get_addr`
shortcut is provided by the loader (section 8).

## 8. Loader contract (`userspace/loader/`)

Entry `_start` (assembly) passes the raw initial `RSP` (→ `argc`) to
`loader_main`:

1. parse `argc/argv/envp/auxv`; require `AT_PHDR`, `AT_PHENT`, `AT_PHNUM`,
   `AT_ENTRY`, `AT_BASE`, `AT_ZO_PRELOAD_TABLE`;
2. derive main bias from `PT_PHDR` (`AT_PHDR − p_vaddr`) and verify it is
   consistent with the mapped phdr table;
3. build the global scope: preload libraries in spawn order, then the main
   image; the interpreter is not part of the scope;
4. re-verify `DT_NEEDED` against preload `DT_SONAME`s (defense in depth);
5. read the static-TLS description behind `AT_ZO_TLS` (if present) and
   initialise the per-module thread-pointer offsets used by TLS
   relocations; libraries are processed first and the main image last so
   every symbol is already in scope;
6. apply relocations per module: `RELATIVE`, `64`, `32`, `32S`,
   `GLOB_DAT`, `JUMP_SLOT` (PLT), `NONE`, plus the v2 set — `COPY`
   (memcpy `st_size` bytes from the definition), `IRELATIVE` (eager:
   call the resolver, store its result), `TPOFF64`/`DTPOFF64`
   (`tpoff[module_id] + addend`), `DTPMOD64` (module id), `TLSDESC`
   (descriptor `{resolver, tp-offset}`; the resolver is the loader's
   `dyn_tlsdesc_resolver`), and compact `DT_RELR` tables. Symbol lookup
   walks the scope with the SYSV `DT_HASH` or the GNU `DT_GNU_HASH`
   chain; the loader also services a `JUMP_SLOT`/`GLOB_DAT` reference to
   `__tls_get_addr` directly with its general-dynamic helper. Anything
   else aborts the loader with exit status
   `DYN_EXIT_RELOC` (125);
7. **RELRO**: after all relocations, every `PT_GNU_RELRO` range is
   downgraded to read-only through `ZEROOS_SYS_MPROTECT` (feature bit
   `ZEROOS_ABI_FEATURE_MPROTECT`); a failed downgrade exits with
   `DYN_EXIT_RELRO` (127). The denial path is certified by
   the session's RELRO self-test (a store into `.data.rel.ro` must fault
   with status 270);
8. restore the original `RSP` and jump to `AT_ENTRY`.

Diagnostics are written to fd 1 (serial) and the loader exits with a
distinct status per failure class so the parent can diagnose without a
debugger: `120` auxv, `121` phdr/dynamic parse, `122` `DT_NEEDED`
unresolved, `123` symbol unresolved, `124` reloc target out of range,
`125` unsupported relocation type, `126` hash missing, `127` RELRO
downgrade failed. Binding is **eager by decision**: every `JUMP_SLOT` is
resolved during step 6, so there is no lazy PLT resolver and no
`DT_JMPREL` walk after entry.

The loader is built `-static-pie -nostdlib --hash-style=sysv`: it is an
`ET_DYN` with no `PT_INTERP`, and whatever `R_X86_64_RELATIVE` entries it
has are applied by the kernel bootstrap (section 6).

## 9. Test and evidence plan

| Layer | Artifact | Proves |
| --- | --- | --- |
| host | `tests/elf_dynamic_test.c` → `elf-dynamic-test` | path/desc/DYNAMIC bounds, reloc-set policy, soname cross-check, bootstrap apply, slot/overlap rules, rollback range math |
| host | `tests/loader_reloc_test.c` → `loader-reloc-test` | loader parsing, hash lookup, every supported reloc type (incl. `DT_RELR` compaction, `COPY`, `TLSDESC` descriptor pairs), every rejected type, out-of-range targets |
| source contract | `tools/test_dynamic_linker.py` (CI step) | ABI ids/bits/struct sizes, static path still rejects, stage-2 markers, milestone lines, Makefile wiring, build flags |
| ABI | `abi_consistency.py`, `abi_compile.c` | public/kernel enum + macro parity, descriptor compiles freestanding |
| stage gate | `tools/stage2_userspace_cert.sh` | rejection markers + spawn2/loader symbols present in the linked image |
| QEMU | `tools/boot_milestones.txt` + session self-test | boot-gate lines `ZEROOS: dynamic link relocation passed (stub=42).`, `ZEROOS: session dynamic link self-test passed.`, `ZEROOS: session dynamic link FS-acquisition self-test passed.` (8c: images staged under `/lib`, `FS_INTERP|FS_NEEDED` spawn, status 42) and `ZEROOS: session dynamic link RELRO-denial self-test passed.` (8d: `dyn_relro_bad.elf` stores into `.data.rel.ro`, fault status 270) |

The session (Ring-3, both certification and production builds) embeds the
compiled loader, test main, and shared library as byte arrays (generated
by `tools/embed_elf.py`), spawns them with `SPAWN2`, waits, and requires
exit status 42 — proving PT_INTERP, interpreter mapping, load bias, auxv,
RELATIVE/GLOB_DAT/JUMP_SLOT application, PLT dispatch, and clean reap in
one path.

## 10. v1 non-goals: closure record (v2)

Every item that v1 deferred is now closed. This section is the audit
trail; the normative text lives in the sections cited.

* **TLS relocations + thread pointer** — *implemented*. Kernel maps
  `PT_TLS` templates below `ZEROOS_USER_BASE` (Variant II, section 7),
  publishes them through `AT_ZO_TLS` + the on-stack description struct,
  and presets `fs_base`. The loader applies `TPOFF64`, `DTPMOD64`,
  `DTPOFF64`, and `TLSDESC`, and services `__tls_get_addr`
  (section 8). Host coverage: `loader_reloc_test` TLS/TLSDESC cases;
  boot coverage: cross-module `__thread` access in `dyn_main`.
* **RELRO completion** — *implemented*. `ZEROOS_SYS_MPROTECT = 57` with
  `ZEROOS_ABI_FEATURE_MPROTECT (1<<13)` and `ZEROOS_PROT_{R,W,X}` is
  exported by both syscall headers and gated by `abi_consistency.py`.
  The loader downgrades every `PT_GNU_RELRO` range after relocation and
  exits `127` on failure (section 8). Denial is certified in the boot:
  `dyn_relro_bad.elf` stores into `.data.rel.ro` and must die with fault
  status 270 (session test 8d).
* **Filesystem-backed `DT_NEEDED`** — *implemented*. `FS_NEEDED` acquires
  unmatched names from `/lib/<name>` during the spawn; `FS_INTERP`
  resolves `/lib/ld-zeroos.so` the same way (sections 3-5). Name
  validation is fail-closed (plain file names only). Certified in the
  boot by session test 8c (staged `/lib` images, interpreter and library
  both from the filesystem, status 42).
* **GNU hash** — *implemented*: `DT_GNU_HASH` is parsed and used for
  lookup alongside `DT_HASH` (sections 4, 8).
* **`DT_RELR`** — *implemented*: `DT_RELR`/`DT_RELRSZ`/`DT_RELRENT`
  compact tables are validated at spawn and applied by the loader
  (sections 4, 8).
* **ifunc / `R_X86_64_IRELATIVE`** — *implemented*: accepted at spawn
  validation and applied eagerly by calling the resolver (section 8);
  exercised by `dyn_main` in the certified boot.
* **`R_X86_64_COPY`** — *implemented*: accepted at validation, applied
  by copying `st_size` bytes from the definition (section 8).
* **`DT_RPATH` / `DT_RUNPATH`** — *explicit decision*: never honoured.
  Both tags fall through the unknown-tag policy ("ignored, never
  trusted", section 4), so no search path can influence resolution:
  `DT_NEEDED` resolves only against preload sonames or the fixed
  `/lib/<name>` acquisition. Adding path search would break the
  fail-closed acquisition model, so the tags stay inert by policy.
* **`DT_VERSYM` / versioned symbols** — *explicit decision*: version
  tables are not honoured. Lookup and relocation match on the symbol
  name only; versioned references from glibc-style objects are out of
  scope for the ZeroOS ABI (test images are built with unversioned
  references).
* **Lazy PLT binding** — *explicit decision*: binding is eager
  (section 8). No resolver runs after entry, which keeps the W^X and
  RELRO postures simple and auditable.
* **`DT_REL` on x86-64** — *explicit decision*: stays rejected with
  `-ZEROOS_EINVAL` (sections 4, 8). The architecture emits RELA only;
  there is no REL path to implement.
* **Kernel-side path resolution of `PT_INTERP`** — *implemented with a
  canonical-path decision*: with `FS_INTERP` the kernel resolves
  `/lib/ld-zeroos.so` through the VFS (section 4). The image's
  `PT_INTERP` string remains validated but is not honored as an
  arbitrary indirection — the image contract pins it to the canonical
  path.

## 11. Invariants

* Installed ≠ loaded ≠ running ≠ active: a successful `SPAWN2` only
  means images mapped, stack built, and the *interpreter* thread
  published; the main image runs only after the loader jumps to it.
* Fail closed everywhere: any unknown segment type, reloc type, dynamic
  tag that violates the rules above, bad path, out-of-slot image, or
  unresolved name aborts with a specific error, never with a best-effort
  partial state.
* The static path behaves byte-for-byte as before; `SPAWN` on a dynamic
  image still returns `-ZEROOS_EINVAL`.
