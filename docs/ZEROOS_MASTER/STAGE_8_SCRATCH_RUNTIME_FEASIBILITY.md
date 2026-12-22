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
  header/section validator. It rejects malformed layouts, but does not map
  sections into a process, apply relocations, load imports, create a Windows
  process, or execute PE code.
- `userspace/compat/src/compat.c` provides host-side lifecycle, path/registry,
  DLL bookkeeping and the recent memory admission/accounting model. It is not a
  Win32 API implementation or an executable loader.
- ZEROOS already has an x86-64 ELF process/loader path and public `spawn2`, file,
  mmap and mprotect syscalls. The kernel's native executable path is not a PE
  loader, so foreign-format work belongs in a supervised user-space runtime.

### Android and ARM64

- `userspace/compat/src/android.c` and `android.h` currently model APK metadata,
  permissions, paths, lifecycle and estimated memory policy. They do not read a
  ZIP/APK file, parse binary AndroidManifest.xml, verify or execute DEX, provide
  ART, or run ARM64 instructions.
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
scratch-built backend therefore needs (a) a bounded AArch64 decoder, (b) a
canonical internal representation, (c) a correctness-first interpreter used
as a reference oracle, and then (d) a small x86-64 code generator/JIT for the
hot subset. This is a staged architecture proposal, not a final optimization choice.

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

The next Windows implementation unit should be a **load-plan builder** over
validated PE32+ x86-64 input: bounded section/RVA mapping plan, image layout,
entry point and explicit rejection reasons. Keep it host-testable and separate
from kernel code. Then add relocation/import handling and process launch behind
an isolated runtime boundary. Start with a tiny purpose-built test PE for loader
correctness; only after that expand the API set demanded by the pinned 7-Zip and
Notepad++ candidate rows. The candidate apps remain untested and may be blocked
by their required APIs or G560 resources.

### 3. Android first-execution slice

After the ARM64 instruction POC, stage an independent APK/DEX feasibility
prototype: bounded ZIP central-directory/APK metadata parser; manifest and DEX
header/section validation; unsupported-feature diagnostics; then a minimal DEX
execution contract and a tiny API-34 sample. Do not call a metadata parser an
Android runtime. The ARM64 backend must execute its native code correctly before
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

## Validation performed for this spike

- `make compat-check`: PASS, `checks=336 failures=0`.
- `make stage8-compat-host-check`: PASS; host tests only.
- Separate AddressSanitizer/UBSan host suite: PASS, `checks=336 failures=0`.
- `qemu-system-x86_64`, `qemu-system-aarch64`, `qemu-aarch64`,
  `aarch64-linux-gnu-gcc` and `clang` were not found in this sandbox.
- No Windows executable, APK, ARM64 native translator/JIT, Android/ART runtime
  or G560 hardware test was run. The reference interpreter is not an app runtime.
  No performance result is established.

## Effort and exit gate

The former 40–80+ person-week Stage 8 estimate remains superseded; this spike is
not enough evidence to replace it with a credible new range. The ARM64
reference interpreter POC now exists; re-estimate after (1) a PE load-plan
prototype, (2) APK/DEX feasibility results, (3) exact workload/version pins and
(4) a separately reviewed W^X JIT feasibility experiment.

Stage 8 remains at 13%. A compatibility row may advance only with the actual
runtime and exact app running on the named environment, security/resource checks,
and the required host/QEMU/physical evidence. Host parser/decoder tests alone do
not count as app compatibility certification.
