# ZEROOS dynamic linking contract

Status: PARTIAL (kernel spawn path + userspace loader implemented; TLS and
filesystem-backed `DT_NEEDED` acquisition are explicitly out of scope and
fail closed). Tracked as FR-USP-13 in `ZEROOS_REQUIREMENTS_DOCUMENT.md`.

This document is the design authority for dynamic ELF execution. It follows
the stage-2 requirement: PT_INTERP validation, interpreter mapping, load
bias, auxv, relocations, GOT/PLT, W^X, RELRO posture, and fail-closed
handling of malformed inputs. Anything not stated here is not part of the
v1 contract.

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
| main image | `ZEROOS_USER_BASE` (`0x7f0000000000`) | < `0x1ff000` | ET_DYN, bias = base − min vaddr |
| user stack | `ZEROOS_USER_STACK_PAGE` (`+0x1ff000`) | 16 pages | grows down from `ZEROOS_USER_STACK_TOP` |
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
    uint64_t flags;           /* must be 0 */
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
as zero; `size` larger than the kernel struct is rejected. `flags != 0` is
rejected. Argument bounds match `SPAWN` (`ZEROOS_EXEC_MAX_ARGUMENTS`,
`ZEROOS_EXEC_MAX_STRING`, `ZEROOS_EXEC_MAX_IMAGE` per image).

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
   and the NUL as the final byte. The path is validated but *not resolved*
   by the kernel — image acquisition stays with the caller (v1), matching
   the image-buffer spawn model. Filesystem-backed resolution is a
   documented follow-up.
3. exactly one `PT_DYNAMIC` is optional for main, required for libraries.
4. a `PT_PHDR` must exist and `program_header_address` must be non-zero —
   the loader derives the main load bias as `AT_PHDR − PT_PHDR.p_vaddr`.
5. relocation set (`DT_RELA` + `DT_JMPREL`) ⊆ {NONE, 64, GLOB_DAT,
   JUMP_SLOT, RELATIVE, 32, 32S}. TLS relocations (TPOFF64/DTPMOD/…),
   COPY, IRELATIVE, `DT_REL`, `DT_RELR`, `DT_TEXTREL` are rejected with
   `-ZEROOS_EINVAL` (explicit rejection is the contract until TLS lands).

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
equal the `DT_SONAME` of one of the preloaded libraries; unresolved names
fail the spawn. Modules with symbols (`DT_SYMTAB`) must provide `DT_HASH`
(SYSV hash only in v1; GNU hash is a documented follow-up) plus bounded
`DT_STRTAB`/`DT_SYMENT == 24`.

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
3. load main → slot check; load interpreter → slot check; apply the
   interpreter bootstrap relocations (section 6); load each library →
   slot check; run the cross-module `DT_NEEDED` check;
4. map 16 stack pages, build the initial stack (section 7);
5. `thread_create_user(child, interpreter_entry, stack_pointer)`.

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
5. apply relocations per module: `RELATIVE`, `64`, `32`, `32S`,
   `GLOB_DAT`, `JUMP_SLOT` (PLT), `NONE`; symbol lookup walks the scope
   with the SYSV `DT_HASH` chain; TLS/COPY/IRELATIVE/anything else aborts
   the loader with exit status `ZEROOS_DYNAMIC_EXIT_RELOC` (125);
6. restore the original `RSP` and jump to `AT_ENTRY`.

Diagnostics are written to fd 1 (serial) and the loader exits with a
distinct status per failure class so the parent can diagnose without a
debugger: `120` auxv, `121` phdr/dynamic parse, `122` `DT_NEEDED`
unresolved, `123` symbol unresolved, `124` reloc target out of range,
`125` unsupported relocation type, `126` hash missing.

The loader is built `-static-pie -nostdlib --hash-style=sysv`: it is an
`ET_DYN` with no `PT_INTERP`, and whatever `R_X86_64_RELATIVE` entries it
has are applied by the kernel bootstrap (section 6).

## 9. Test and evidence plan

| Layer | Artifact | Proves |
| --- | --- | --- |
| host | `tests/elf_dynamic_test.c` → `elf-dynamic-test` | path/desc/DYNAMIC bounds, reloc-set policy, soname cross-check, bootstrap apply, slot/overlap rules, rollback range math |
| host | `tests/loader_reloc_test.c` → `loader-reloc-test` | loader parsing, hash lookup, every supported reloc type, every rejected type, out-of-range targets |
| source contract | `tools/test_dynamic_linker.py` (CI step) | ABI ids/bits/struct sizes, static path still rejects, stage-2 markers, milestone lines, Makefile wiring, build flags |
| ABI | `abi_consistency.py`, `abi_compile.c` | public/kernel enum + macro parity, descriptor compiles freestanding |
| stage gate | `tools/stage2_userspace_cert.sh` | rejection markers + spawn2/loader symbols present in the linked image |
| QEMU | `tools/boot_milestones.txt` + session self-test | boot-gate lines `ZEROOS: dynamic link relocation passed (stub=42).` and `ZEROOS: session dynamic link self-test passed.` |

The session (Ring-3, both certification and production builds) embeds the
compiled loader, test main, and shared library as byte arrays (generated
by `tools/embed_elf.py`), spawns them with `SPAWN2`, waits, and requires
exit status 42 — proving PT_INTERP, interpreter mapping, load bias, auxv,
RELATIVE/GLOB_DAT/JUMP_SLOT application, PLT dispatch, and clean reap in
one path.

## 10. Explicit non-goals (v1)

* **TLS**: `TPOFF64`, `DTPMOD64`, `DTPOFF64`, TLSDESC are rejected at
  spawn validation and in the loader. Follow-up work adds the thread
  register block, `TP` setup at thread start, and these reloc types.
* **RELRO completion**: `W^X` is enforced at map time (no writable+
  executable segment, no `DT_TEXTREL`). Making the GOT read-only after
  relocation needs an `MPROTECT`-class syscall that does not exist yet;
  the loader therefore cannot downgrade GOT permissions. Documented gap.
* **Filesystem-backed `DT_NEEDED`**: acquisition is spawn-preload only;
  unresolved names fail closed (exit 122 / spawn `-ZEROOS_EINVAL`).
  Follow-up: loader reads `/lib` through the file syscalls.
* **GNU hash, `DT_RELR`, `DT_REL`, ifunc/IRELATIVE, lazy PLT binding**
  (binding is eager), versioned symbols (`DT_VERSYM`), `DT_RPATH`.
* **Kernel-side path resolution of `PT_INTERP`**: the caller supplies the
  interpreter bytes, consistent with the image-buffer `SPAWN` model.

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
