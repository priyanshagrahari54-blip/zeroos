# Stage 8 scratch-built runtime feasibility spike

**Snapshot:** 2026-12-18
**Branch:** `arena/60b81923-zeroos`
**Purpose:** turn the approved “build both runtimes ourselves” direction into
an evidence-based first implementation plan. This is a source-tree and host-test
spike, not a runtime implementation, app compatibility result, or performance
measurement.

## Decisions carried forward

- Build ZEROOS-owned Windows and Android compatibility cores. Do not import
  Wine/Proton/Waydroid/AOSP/ART runtime code. Toolchains and applicable standard
  libraries are permitted; additional runtime dependencies require review.
- Keep Windows and Android at equal engineering priority. User's primary
  physical test machine is reported as Lenovo G560 / Pentium P6100 / 2 GB RAM /
  Intel integrated HD / HDD; identifiers and physical condition are unverified.
- Attempt each selected Windows, APK and gaming reference-workload class on
  that G560. Slow and `BLOCKED` results are acceptable evidence; this is not a
  promise to run every app in existence or on all hardware.
- Android order remains arm64-v8a first via ZEROOS-owned ARM64 translation,
  then native x86_64 support. Baseline behavior target is AOSP 14 / API 34.
- Optimize for low practical overhead and high foreground responsiveness using
  dormant idle runtimes, adaptive performance, battery-first unplugged behavior
  and thermal safety. Numerical budgets and speed claims require real G560
  baselines; literal zero resource use is impossible.

## Repository evidence observed

### Windows

- `userspace/compat/src/pe.c` and `pe.h` implement a bounded PE32+ x86-64
  header/section validator, section load-plan builder and bounded caller-buffer
  mapper (raw headers/sections plus zero-fill, with a 256 MiB cap), a host-tested
  DIR64 relocation routine, bounded import descriptor/thunk inspector, export
  name/ordinal resolver, and an atomic IAT binder against an explicit set of
  already-mapped DLL images. It detects but rejects forwarded exports and
  missing DLLs. These are loader primitives only: no protected process pages,
  DLL acquisition/graph loading, Win32 API surface, process creation or PE code
  execution is implemented.
- `userspace/compat/src/msi.c` validates bounded CFB header/FAT/DIFAT chains,
  directory entries and the presence of common MSI database stream names using
  caller-owned scratch memory. It does not parse database tables or extract
  streams, perform transactional install/uninstall, or execute custom actions.
- `userspace/compat/src/compat.c` provides host-side lifecycle, path/registry,
  DLL bookkeeping and the recent memory admission/accounting model. It is not a
  Win32 API implementation or an executable loader.
- ZEROOS already has an x86-64 ELF process/loader path and public `spawn2`, file,
  mmap and mprotect syscalls. The kernel's native executable path is not a PE
  loader, so foreign-format work belongs in a supervised user-space runtime.

### Android and ARM64

- `userspace/compat/src/android.c` and `android.h` model package metadata,
  permissions, paths, lifecycle and estimated memory policy. A new bounded
  `zapk_inspect` parser now checks classic single-disk ZIP/APK EOCD/central/local
  header bounds, entry paths, supported compression metadata and relevant
  manifest/DEX/native-library names. A separate bounded DEX header/map-list
  inspector now checks version, fixed header, core ID-table ranges and map-list
  bounds. Neither parser authenticates signatures or payload CRCs, decompresses
  files, checks all entry-range overlap, parses binary AndroidManifest.xml or
  DEX bytecode, installs packages, provides ART or runs ARM64 code.
- The public ZEROOS syscall ABI includes process spawn, files, IPC, mmap and
  mprotect; the inspected interface has no POSIX socket syscall or generic
  user-thread-create syscall. Any Android networking/thread behavior therefore
  needs an explicit user-space/runtime bridge or a separately designed kernel
  interface; do not silently assume Linux/Bionic compatibility.
- `mprotect` enforces write-xor-execute (W^X). That is a useful safety base for
  a possible JIT (write code, then transition to execute), but executable-memory
  admission, cache invalidation, memory quotas and failure behavior still need
  end-to-end testing.
- A scratch Android execution path entails at minimum APK/ZIP structure and
  signature policy, DEX parsing/verification, a DEX execution engine, class and
  object model, memory management/GC, a deliberately small API-34 framework
  surface, app lifecycle, native-library ABI handling and safe I/O/permission
  bridges. Current host metadata tests establish none of those execution
  capabilities.

## Feasibility conclusions and proposed order

### 1. ARM64 translation prototype — first new-tech spike

The G560 is x86-64; arm64-v8a machine code cannot execute natively on it. The
scratch-built backend will retain a bounded AArch64 decoder and the current
correctness-first interpreter as a test oracle. Per the user's choice, do not
add a custom IR or general-purpose language. If a JIT is later approved, the
proposal is direct decoder-to-x86-64 code emission for a small hot subset. The
single-instruction decoded struct in the POC is an implementation detail, not a
general or multi-instruction IR. Direct lowering may reduce architecture layers
but could make optimization and maintenance harder; measure and review before
widening the design. The JIT remains proposed, not implemented.

The existing kernel/runtime remains C. Rust may be evaluated for isolated new
modules only after its build/link/test path is available; no broad kernel rewrite
is planned. This sandbox has GCC but no `rustc`, `cargo` or `rustup`, so Rust
integration, binary size and performance are not measured. No new general-purpose
ZEROOS language is planned.

**The first decoder/interpreter POC is now implemented** in
`userspace/compat/src/arm64.c` and `userspace/compat/include/zeroos/compat/arm64.h`.
It executes a hand-auditable subset—NOP, MOVZ/MOVK, ADD/SUB immediate without
flags, B, BL and RET—with bounded steps and explicit rejection of unsupported
instructions. Tests cover W/X arithmetic, register-31 SP/ZR behavior,
branches/link, invalid encodings, PC bounds and step limits. This is an
interpreter semantics oracle, **not a binary translator, JIT, APK runtime or
ARM64 app execution path**. No APK should be advertised as running from this
POC, and no speedup has been measured.

Before JIT execution, prove W^X transitions, instruction-cache coherency,
branch/link semantics, register/flag mapping, exceptions/signals, code-cache
bounds/eviction and clean fallback for unsupported instructions. A small
interpreter can validate semantics but is not the final “fast translator”. The
x86_64 Android ABI track follows the arm64 translation spike as previously
selected.

### 2. Windows first-execution slice

A host-tested **load-plan builder** consumes the validated PE32+ x86-64
section table and reports preferred image base, headers, entry RVA, raw copy
ranges, zero-fill sizes and section flags. A caller-buffer mapper and bounded
DIR64 relocation routine now copy/load and rebase test images outside any OS
process. An import inspector validates descriptors/thunks and lists name RVAs or
ordinals; an export resolver and failure-atomic IAT binder resolve against an
explicit set of already-mapped DLLs, but reject forwarders and never acquire
missing DLLs. Next connect these primitives to protected user-process mappings,
build bounded DLL dependency acquisition, implement the required API slice and
launch behind an isolated runtime boundary.
Begin with purpose-built fixtures; only
then expand API
coverage demanded by pinned `.exe` reference apps. A separate `.msi` track
must add bounded stream extraction/database-table parsing, transactional
install/remove and rollback; arbitrary custom actions stay rejected until the
sandbox and permission policy is designed and reviewed. The selected
apps/packages remain untested and may be blocked by their APIs or G560 resources.

### 3. Android first-execution slice

The bounded classic-ZIP/APK structural parser and DEX header/map-list inspector
now exist; next add payload integrity/signature policy, safe extraction, and
binary AndroidManifest.xml plus DEX section/code-item validation with explicit
unsupported diagnostics. Then define a minimal DEX execution contract and tiny
API-34 sample. Do not call archive inspection or DEX metadata inspection an
Android runtime. The ARM64 backend must actually execute native code before
claiming the arm64-v8a sample works. x86_64 native execution is the subsequent
ABI track, not a substitute for the approved ARM64-first sequence.

### 4. G560 performance and power gates

First establish a physical native-ZEROOS baseline on the exact G560: idle CPU,
resident RAM, wakeups, cold/warm boot, storage latency, foreground input/launch
latency, temperatures and AC/battery behavior. Then measure each runtime both
inactive and active, with the exact app/version/hash and settings. Keep reported
host-test estimates (including the Android 1 MiB/512 KiB policy reserve) out of
physical measurements. The sandbox has no connected G560, and tests in this
spike cannot certify battery life, thermal behavior or app speed on it.

## Comparison with existing translation projects (reference only)

The comparison is about direction and maturity, not code reuse. The user's
scratch-built decision remains in force.

| Project | Translation direction / role | Compared with the ZEROOS POC |
|---|---|---|
| ZEROOS `arm64.c` | AArch64 instruction words interpreted in a small host-side reference engine; intended eventual target is arm64-v8a Android native code on the x86-64 G560 | Only NOP, MOVZ/MOVK, ADD/SUB-immediate, B/BL and RET; no load/store, floating point, exceptions, Android ABI, APK/DEX, JIT or benchmark. It is a semantics seed, not an emulator product. |
| QEMU TCG / qemu-user | Multi-architecture dynamic translation; QEMU documents AArch64 for user and system emulation and translates guest instructions to host code. User-mode also translates Linux/BSD system calls. | Closest CPU-engine reference in capability/direction, but its user-mode host OS assumptions and syscall bridge are not a ZEROOS Android framework/runtime. Study architecture and test ideas only; do not reuse runtime code. |
| FEX | x86/x86-64 Linux apps translated to ARM64, using a custom IR, binary recompiler, syscall translation and per-app tuning | Mature work, but the CPU direction is the reverse of ZEROOS's immediate Android requirement (ARM64 guest on x86-64 host). Useful design reference, not a drop-in solution. |
| Box64 | x86-64 Linux apps translated for ARM64 and other non-x86 hosts, combining dynamic recompilation with host-library wrapping | Also the reverse direction; its Linux library/syscall environment differs from ZEROOS. Its techniques can inform research only. |

**Bottom line:** this 8-instruction-class POC is nowhere near QEMU, FEX or
Box64 in coverage, maturity or demonstrated speed. No benchmark was run, and
there is no evidence ZEROOS is faster or uses less memory. A scratch translator
would still need broad instruction semantics, memory/exception handling,
translation blocks, x86-64 code generation, cache invalidation, W^X enforcement,
threading/memory-order semantics and Android ABI/framework work. The potentially
distinct work is the inverse ARM64-to-x86-64 target plus ZEROOS-specific policy
and runtime integration—not the general idea of binary translation, which these
projects already demonstrate.

## Language and operating-system comparison

| Choice / OS pattern | Strength | Limitation for ZEROOS |
|---|---|---|
| Existing C toolchain | Already integrated with the freestanding kernel/runtime build and host tests; makes the next runtime prototype testable now. | More manual memory/concurrency safety work; correctness depends on explicit bounds, tests and review. |
| Rust for selected modules | Ownership/type checks can prevent some memory/concurrency bug classes at compile time; its design aims for low-overhead abstractions. | Does not implement Windows/Android APIs or make translation free. `rustc`/`cargo` are absent in this sandbox, so build integration and binary/performance cost are unmeasured. User selected evaluation only, not a rewrite. |
| New general-purpose ZEROOS language | Could give future ZEROOS apps a custom safe API and programming model. | Adds compiler, runtime/library, linker/debugger and ecosystem work; does not run existing PE/APK binaries. Not selected for this stage. |
| Windows | Native Win32 execution avoids compatibility translation for Windows apps. | Does not provide the ZEROOS-designed Android/permission/runtime model. |
| ChromeOS | ARCVM isolates Android in a VM; ChromeOS also integrates Linux development environments via VMs/containers, a strong reference for a unified shell around separate app environments. | It relies on existing Android/Linux environments rather than the scratch-built runtimes selected for ZEROOS; VM isolation also has resource cost to measure on low-end devices. |
| Linux desktop | Can combine separate Windows compatibility (Wine/Proton) and Android container approaches such as Waydroid. | These depend on Linux kernel/userspace facilities and do not directly port to ZEROOS's custom syscall ABI. |
| macOS on Apple silicon | Rosetta 2 demonstrates JIT and ahead-of-time x86-64-to-ARM64 translation. | It translates CPU code for its platform; it is not a Windows or Android API/runtime layer, and its direction differs from the first ZEROOS Android target. |

**Decision:** keep C as the current implementation language. Rust is only a
future isolated-module feasibility option once a toolchain can be tested. Do not
add a custom IR or general-purpose language. The current AArch64 interpreter is
C test infrastructure. If a translator JIT is pursued, first evaluate direct
instruction-to-x86-64 emission with explicit unsupported-instruction traps;
compare correctness and code size, not just throughput. Keep CPU translation,
Windows APIs and Android framework execution as separate measurable problems.

Reference pages reviewed (research only): QEMU [emulation overview](https://www.qemu.org/docs/master/about/emulation.html), [TCG internals](https://www.qemu.org/docs/master/devel/tcg.html), and [user-mode emulation](https://www.qemu.org/docs/master/user/main.html); [FEX project](https://github.com/FEX-Emu/FEX) and [FEXCore goals](https://github.com/FEX-Emu/FEX/blob/main/FEXCore/Readme.md); [Box64 project](https://github.com/ptitSeb/box64); [Rust book](https://doc.rust-lang.org/book/ch00-00-introduction.html); [ChromeOS ARCVM](https://chromeos.dev/en/posts/making-android-runtime-on-chromeos-more-secure-and-easier-to-upgrade-with-arcvm) and [ChromeOS container/VM model](https://www.chromium.org/chromium-os/developer-library/guides/containers/containers-and-vms/); [Apple Rosetta 2](https://support.apple.com/guide/security/rosetta-2-on-a-mac-with-apple-silicon-secebb113be1/web); [Waydroid docs](https://docs.waydro.id/).

## Validation performed for this spike

- `make compat-check`: PASS, `checks=469 failures=0`.
- `make stage8-compat-host-check`: PASS; host tests only.
- Separate AddressSanitizer/UBSan host suite: PASS, `checks=469 failures=0`.
- `make dynamic-linker-test` and `python3 tools/test_dynamic_linker.py`: PASS;
  kernel ELF dynamic metadata tests report 94 checks, loader relocation tests
  report 70 checks, and SPAWN2 fixture preflight passes. This is native ZEROOS
  ELF-process infrastructure, not Windows/Android execution.
- `make elf`: PASS and emitted a validated kernel ELF. QEMU/ISO boot and
  physical-device execution were not performed in this environment.
- `qemu-system-x86_64`, `qemu-system-aarch64`, `qemu-aarch64`,
  `aarch64-linux-gnu-gcc` and `clang` were not found in this sandbox.
- No Windows executable, APK, ARM64 native translator/JIT, Android/ART runtime
  or G560 hardware test was run. The reference interpreter is not an app runtime.
  No performance result is established.

## Effort and exit gate

The former 40–80+ person-week Stage 8 estimate remains superseded; this spike is
not enough evidence to replace it with a credible new range. The ARM64
reference interpreter and PE load-plan builder now exist; re-estimate after
(1) APK/DEX feasibility results, (2) exact workload/version pins, (3) Windows
relocation/import handling and (4) a separately reviewed W^X JIT feasibility
experiment.

Stage 8 remains at 13%. A compatibility row may advance only with the actual
runtime and exact app running on the named environment, security/resource checks,
and the required host/QEMU/physical evidence. Host parser/decoder tests alone do
not count as app compatibility certification.
