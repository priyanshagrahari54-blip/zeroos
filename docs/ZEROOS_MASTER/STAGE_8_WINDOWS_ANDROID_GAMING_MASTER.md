# ZEROOS STAGE 8 — WINDOWS, ANDROID, COMPATIBILITY & GAMING

Status: PARTIAL — host-tested foundations only; no Windows/Android application or gaming compatibility row is end-to-end certified.

Evidence note: `stage8-compat-host-check` depends on `compat-check` and reports
that host-suite result only. It does not boot ZEROOS, execute foreign applications,
run AOSP/ART, or perform game/hardware matrix tests; its PASS is not Stage 8
certification. See `COMPLETION_MATRIX.md`, `VALIDATION.md`, and the live
requirements for current evidence. The Android host core validates declared
package ABI metadata against arm64-v8a and x86_64, defaults requested permissions
to denied (including network), validates the storage root, gates shared-storage
paths, blocks cross-app data paths, resets grants/live notifications, and
accounts configurable runtime/app memory budgets with checked admission,
suspend/resume and overflow handling. The fixed 1 MiB/512 KiB runtime accounting
figures are policy estimates, not measured ART footprints. These APIs are
host-tested only: a small parser inspects classic ZIP/APK directory and
local-header structure, a separate inspector validates DEX header/map-list
metadata, and an MSI-track helper checks Compound File Binary header/FAT/DIFAT
and directory chains plus names of common MSI database streams. None verifies
APK signatures/CRCs, decompresses APK payloads, parses AndroidManifest.xml or
DEX bytecode, validates MSI database tables, executes MSI custom actions,
installs packages or executes apps. The ARM64
interpreter is only a tiny semantics oracle, not a translator. Actual
socket enforcement and Settings UI remain open. Windows and Android host cores
now expose bounded per-app memory limits
and runtime budgets; Windows PE validation/load planning, caller-buffer
mapping, DIR64 rebasing and bounded import-name/ordinal inspection are
host-tested loader primitives, including an atomic IAT binder against explicit
preloaded DLL images (forwarders rejected); none acquires dependencies, allocates
protected process pages or launches a Windows process.
The MSI scanner validates CFB
header/FAT/DIFAT/directory chains and common stream names, not MSI table data or
installation. Only Android has fixed estimated runtime reserve
figures. Neither model is connected to real process/page accounting or the OS
resource governor.
Settings UI, CPU-performance profiles and per-app graphics controls remain
open.

## Mission
Provide useful compatibility without turning compatibility runtimes into kernel dependencies or compromising native ZEROOS.

## Approved implementation direction

The user selected the following directions for this Stage 8 work:

- **Android dual ABI:** keep AOSP 14 / API 34 and arm64-v8a as the documented
  primary ABI, add x86_64 as the native-host ABI, and pursue ARM64 translation
  as a separate backend. Installing ABI metadata is not execution evidence;
  no Android app support is claimed until the selected runtime actually runs
  each matrix workload. The translation implementation and its resource cost
  remain open engineering gates.
- **Scratch-built compatibility engines (confirmed 2026-12-18):** implement
  both Windows and Android compatibility runtime cores for ZEROOS rather than
  adopting Wine/Proton/Waydroid/AOSP/ART runtime code. Compiler/toolchain and
  applicable standard libraries are allowed; any additional runtime dependency
  needs an explicit review before adoption. Public specifications and existing
  projects may inform behavior, but are not code/runtime dependencies. This
  means building a staged, deliberately limited app/API slice—not recreating
  all of Windows or Android or promising universal compatibility. The previous
  reuse-first direction is superseded.
- **Implementation language (confirmed 2026-12-18):** keep the current kernel and
  runtime implementation in C; Rust may be evaluated for isolated new modules
  after toolchain/build feasibility. Do not start a new general-purpose language
  or a custom multi-instruction IR. The ARM64 POC's per-instruction decode fields
  are only an implementation detail. Any future translator/JIT needs an explicit
  design review and measured benefit before expansion.
- **Per-app controls:** expose app-specific performance/resource profiles,
  graphics/fullscreen preferences where the backend supports them, notification
  controls, storage/network permission controls and reset-to-defaults. Policy
  must be enforced below the UI; a disabled/unsupported capability must fail
  clearly rather than imply that a preference is active. Controls must use the
  original ZEROOS shell and preserve its documented Theme Studio options,
  accessibility and Hindi/English localization.
- **Performance, resources and power (user preference recorded 2026-12-18):**
  aim for high responsiveness/capability with the lowest practical overhead.
  Interpret “near-zero resources” as near-zero *incremental idle/background*
  work: compatibility runtimes should be dormant when unused; active foreground
  workloads may use the resources they need. Use adaptive behavior—fast while
  foregrounded, battery-first when unplugged, thermally safe under heat—with
  user-selectable advanced controls. Recommend caps from measurements, not
  guesses; literal zero resource use or simultaneous maximum speed and zero
  cost is impossible. Record boot, idle CPU/RAM/wakeups, launch/input latency,
  frame time, battery and thermal data before setting numerical targets.
- **Hardware/workloads/innovation:** the user's initial physical target is a
  Lenovo G560, reported as Pentium P6100 / 2 GB RAM / Intel integrated HD /
  HDD; verify exact device identifiers and condition before benchmarking.
  The user asked to cover Windows apps, APKs and gaming workload categories;
  exact app/version rows must still be selected and tested. Scratch-built ARM64
  translation is the named new-technology priority. No speedup is assumed until
  correctness and cost are measured against a baseline.

Controller/gamepad support remains out of scope. These decisions do not raise
Stage 8's completion estimate or imply runtime certification.

### Initial feasibility audit

The Wine project README describes Wine as a Windows loader/API library for Unix,
requires kernel-level thread support, and lists supported Unix-like hosts; the
ZEROOS x86-64 kernel/userspace does not currently provide that host environment.
Its top-level license is LGPL-2.1-or-later. Under the confirmed scratch-built
direction, Wine is an architecture/behavior reference only—not a port/adaptation
candidate and not an approved code dependency. The same no-runtime-code-reuse
rule applies to Proton, Waydroid and AOSP/ART. Existing audits remain useful for
understanding API expectations, limitations and test cases. Sources reviewed:
[Wine project README](https://github.com/wine-mirror/wine) and [Wine LICENSE](https://github.com/wine-mirror/wine/blob/master/LICENSE).

The sandbox host is x86_64 and currently has no `qemu-system-aarch64`,
`qemu-aarch64`, or Wine executable. This is an environment observation, not a
claim that the target system cannot eventually provide those components.

### Compatibility-matrix proposal (reference-matrix drafting approved; entries not yet tested)

These are candidate workload classes, not support claims. Exact release/build
numbers and test hardware still need pinning/approval before a row can move
beyond UNKNOWN:

| Runtime | Candidate reference workload | Required evidence before any claim |
|---|---|---|
| Windows x86_64 | 7-Zip x64 and Notepad++ x64 `.exe` flows; one pinned `.msi` installer workload | Exact version/hash, `.exe` launch/portable flow, MSI install/uninstall/rollback, file/registry effects, custom-action policy, launch/UI/input, crash containment, API diagnostics and resource capture |
| Android arm64-v8a | Minimal API-34 sample APK without Play Services | FIRST Android execution path: exact source revision/APK hash, install/permission/launch/lifecycle/storage/notification checks, proof of the scratch-built ARM64 translation backend, ABI correctness and measured translation cost |
| Android x86_64 | Same API-34 sample APK built for x86_64 | SECOND Android ABI path after ARM64 translation feasibility; exact hash and the same lifecycle/permission/resource checks, with native x86_64 execution evidence |
| Gaming | Small reproducible open-source game/render workload first; GTA-V-class remains a later target workload | Exact binary/content/runtime/driver/hardware, fullscreen/frame-pacing/input/thermal/memory-pressure/soak measurements; never a universal claim |

The user approved attempting every selected reference-workload class on the
reported G560 (Pentium P6100 / 2 GB / Intel integrated HD / HDD), accepting
slow or blocked/unsupported results. Record exact app/runtime/config and result;
a blocked G560 row is valid evidence, not a failure to hide. This does not mean
all Windows/Android apps in existence must run, nor does one G560 result
transfer to other hardware. Exact versions, device identifiers and an executable
runtime are still pending. Tests must distinguish host unit tests, ZEROOS/QEMU
execution and physical-device/game certification.

## 8.1 Compatibility architecture
Every compatibility runtime is a supervised user-space process tree with explicit CPU/RAM/I/O/GPU/network budgets, filesystem boundaries, permission mapping, crash isolation and suspend/resume semantics.

## 8.2 Windows
Build a ZEROOS-owned, isolated Windows compatibility core for PE32+ `.exe` execution and a separate `.msi` installation path. Define staged production boundaries for PE/COFF loading, process/thread behavior, virtual-memory expectations, a small Win32/Win64 API slice, synchronization primitives, DLL/import resolution, filesystem paths, registry compatibility and graphics/media. MSI support also needs bounded CFB/database streams, transactional file/registry installation and rollback. Arbitrary MSI custom actions remain blocked by default until their sandbox/permission policy is implemented and reviewed. Start with narrow pinned workloads; unsupported behavior must fail clearly rather than fake success. Existing runtimes may inform behavior, but their runtime code is not reused.

Unsupported APIs must return deterministic errors. No fake success.

## 8.3 Windows graphics
Evaluate a translation architecture suitable for the target hardware and supported APIs. Use measured compatibility tests. Do not copy third-party implementations blindly. GPU reset/crash must not take down the native desktop.

## 8.4 Android
Target behavior: isolated Android app compatibility at AOSP 14 / API 34, with arm64-v8a retained as primary, x86_64 as the planned native-host ABI, and a separate ARM64 translation backend required for dual-ABI execution. Under the scratch-built decision, ZEROOS implements its own staged package/DEX/runtime and framework-API slice; it does not embed AOSP/ART runtime code. First run feasibility spikes for APK parsing, DEX execution/runtime requirements, native ABI needs and security boundaries before estimating the complete track. A tiny host-tested AArch64 reference interpreter now exists, but it is not a translator/JIT and cannot run APKs. This remains a target direction, not evidence of Android runtime availability. Define lifecycle, package/APK management, permission mapping, storage boundary, graphics/audio/input/network bridges, launcher integration and service isolation.

## 8.5 Android resource governance
Android runtime remains dormant when unused. Enforce quotas, background limits, wakeup accounting, memory pressure handling and thermal adaptation. Android failure must not crash the native shell.

## 8.6 Unified application experience
Native, Windows and Android apps must have distinct runtime identities while sharing the shell only through documented interfaces. Search, launcher, notifications, files and task switching must not bypass security boundaries.

The compatibility-app settings surface must allow per-app resource/performance profile, graphics/fullscreen preferences where supported, notification controls, storage/network permission controls and reset-to-defaults. The permission broker and runtime enforce choices below the UI; reset and permission changes are auditable. Keep native Theme Studio customization, keyboard accessibility, semantic labels, scalable presentation and Hindi/English localization intact. Until a control is wired to a real backend, show it as unavailable rather than pretending the setting took effect.

## 8.7 Gaming
Gaming is an optimization/certification workload, not a promise of universal compatibility. Define performance governor, fullscreen/presentation policy, shader/cache management, CPU/GPU scheduling hints, thermal limits and frame pacing. Controller/gamepad support remains out of scope unless separately re-authorized.

## 8.8 Compatibility matrix
Record app/version, runtime version, CPU/GPU/RAM, driver, display, workload, result, known issues and resource measurements. Status values: UNKNOWN, EXPERIMENTAL, TESTED, CERTIFIED, BLOCKED.

## 8.9 Failure containment
Compatibility process crash -> restart/diagnose. GPU fault -> reset/recover where possible. Memory pressure -> suspend/terminate by policy. Never let compatibility code silently elevate privilege or corrupt native user data.

## 8.10 Testing
PE malformed input must include overlapping virtual and raw section extents as
well as truncation and out-of-bounds cases. DLL/import errors, API edge cases,
thread races, filesystem isolation, network policy, graphics translation,
Android package permissions, runtime startup/shutdown, suspend/resume, OOM,
thermal pressure, long-run soak and update/rollback also require executable
evidence.

## Exit gate
Only tested application/runtime combinations may be presented as supported. Native ZEROOS must remain fully operational with Windows/Android disabled.
