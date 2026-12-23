# ZEROOS stage status, remaining scope, roles and effort

**Snapshot:** 2026-12-18 (UTC). This is a planning summary, not a release
claim. Stage names follow the canonical ten-stage execution plan. Percentages
are evidence-weighted estimates from the latest implementation-status record;
they are not CI metrics, LOC ratios, or proof that a stage's exit gate is
closed. Stage 2's latest update is 90% (the older requirements table said
84%); the other numeric stages retain the last documented estimates. Stage 0
has no separately maintained percentage. Overall is approximately 44% per the
2026-12-18 status entry.

The active branch has candidate work in dynamic linking, read-ahead, mmap dirty
tracking and bounded user-stack growth. Relevant host/build checks pass, but
these local candidate changes do not yet have exact-head QEMU evidence, so this
snapshot does not award them extra completion percentage. QEMU evidence does
not equal physical-hardware certification.

| Stage | Focus | Progress estimate | Already in place (representative) | Main remaining work / exit blockers | Functional owner roles | Rough remaining effort* |
|---|---|---:|---|---|---|---:|
| 0 | Reproducible engineering | Not separately scored | Build system, CI workflows, host and boot gates, evidence/docs structure | Make clean parallel/reproducible release validation routine; keep toolchain and artifact provenance current; enforce required checks; SBOM/signing and complete release evidence | Build/release engineer, CI/QA, security reviewer | 2–4 person-weeks |
| 1 | Boot, kernel, scheduler and SMP | 92% | QEMU boot foundation, paging/allocator, interrupt and scheduler/process lifecycle, SMP/TLB foundations | Run/retain 600-second four-vCPU soak; exact-head boot the new stack-growth path; close remaining race/fault/resource tests; physical G560/kernel-device checks are outside QEMU | Kernel/VM engineer, scheduler/SMP engineer, QA | 3–6 person-weeks plus soak/hardware access |
| 2 | Processes, userspace, IPC and runtime | 90% | Ring-3/syscall/ELF/process foundation, IPC/pipe/event coverage, resource limits; dynamic-linker v2 work and tests are in the candidate tree | Exact-head QEMU for loader/TLS/RELRO and lazy stack; fault-inject spawn/exec rollback; complete remaining lifecycle, runtime and security-boundary evidence | Kernel process/runtime engineer, ABI/loader engineer, QA/security reviewer | 4–8 person-weeks |
| 3 | Storage and integrity | 48% | Block/GPT, VFS/ZJFS, page cache, fsync/recovery foundations; branch adds read-ahead and PTE-based mmap dirty tracking | Exact-head storage boot/persistence regression; physical interrupted-write/power-loss recovery; remaining filesystem integrity features and bounded-error/recovery cases | Storage/block engineer, filesystem engineer, reliability QA | 6–12 person-weeks plus physical recovery testing |
| 4 | Drivers, network and power | 43% | PCI/ACPI foundation, PS/2 input, framebuffer path, host-tested network/protocol foundations | Operational NIC/Wi-Fi, USB/HID, audio and GPU/display drivers; packet-path/service integration; ACPI S5, thermal/power and a named physical device matrix | Driver/platform engineer, network engineer, hardware QA | 16–32 person-weeks plus device access |
| 5 | Desktop and first-party apps | 44% | Host-tested compositor/window/input/settings/accessibility cores and an embedded session wired to kernel display/input APIs | Finish dependable live display/input/session and shell chrome; integrate usable first-party apps; physical desktop usability and degraded/recovery states | Desktop/compositor engineer, userspace/app engineer, accessibility QA | 12–24 person-weeks plus physical UI testing |
| 6 | Security, updates and recovery | 22% | Crypto primitives, sandbox/firewall/update/recovery policy cores with host tests | Enforce permissions end-to-end; secret/key and storage-encryption design; signed packages/updates, anti-rollback, transactional recovery and independently bootable recovery path; security/fault review | Security engineer, kernel isolation engineer, update/recovery engineer, security QA | 12–24 person-weeks |
| 7 | GPU, media, browser and native apps | 15% | Policy/lifecycle and desktop app foundations; some host-tested media/browser contracts | Actual GPU backend/driver and video decode; real browser-engine integration; validated playback/performance and native app framework; no unsupported acceleration claims | GPU/graphics engineer, browser/media engineer, app engineer, performance QA | 25–50 person-weeks |
| 8 | Windows, Android, VM and gaming | 13% (baseline estimate; see incremental log below) | PE validation and compatibility bookkeeping foundations; host-tested Windows path/registry boundary checks; Android ABI metadata admission only (arm64-v8a/x86_64) | Scratch-built ZEROOS Windows and Android runtime/API slices; Android DEX/runtime feasibility; ARM64 translation; packaging/permissions; per-app controls; measured app/game matrix and integration | Compatibility/runtime engineers, virtualization engineer, QA/lab | **TBD — rebaseline required; previous 40–80+ person-weeks is superseded by the scratch-built decision** |
| 9 | ZERO AI, ecosystem and performance | 16% | Permission-broker/automation and lifecycle/performance policy cores with host tests | Real local/remote model adapters and inference; permissioned action execution/audit; operational ecosystem services; benchmarks and regression baselines | AI/runtime engineer, service/platform engineer, performance/security QA | 20–40 person-weeks |
| 10 | Hardware, soak and release certification | 10% | Some CI/release/QEMU evidence and bootable-image workflow from prior snapshots | Exact-head repeated QEMU and full release gates; 600s soak; G560/device matrix; storage power-loss, S5, installer/recovery, signed/SBOM artifacts and physical desktop validation. The current sandbox lacks `qemu-system-x86_64` and GRUB ISO tooling, so local boot/ISO proof is unavailable here. | Release engineer, hardware validation lab, reliability/security QA, subsystem owners | 8–16 person-weeks plus external lab/calendar time |

\* **Effort convention:** broad remaining engineering effort in person-weeks for
an experienced small team, assuming existing source and tests remain usable.
These are planning ranges, not commitments or dates; parallel work can reduce
calendar time but not total effort. Hardware procurement/access, external
vendor work, new requirements and failure-driven redesign can increase them,
especially in Stages 4, 7, 8 and 10. Stage 10 validation overlaps feature work
in other stages and must not be added as if it were wholly independent. On
2026-12-18 the user confirmed both compatibility runtimes should be built by
ZEROOS rather than reused. Therefore the old Stage 8 range and any summed
whole-project total that included it are superseded; do not use them as a
schedule. Re-estimate Stage 8 after the scratch-runtime feasibility spikes and
first workload/API scope are defined. Other stage estimates remain rough and
unchanged pending their own evidence-based review.

## Stage 8 incremental implementation log (2026-12-18)

Started with a security-focused Windows compatibility increment in
`userspace/compat`: drive mounts and registry hive scopes must be canonical
ZEROOS-absolute roots; Windows paths are bounded, must be drive-absolute, and
reject lexical traversal, repeated/empty components, stream/wildcard syntax,
control characters and drive-relative paths. The drive root itself maps to its
configured mount. Registry resolution applies equivalent component and length
checks before mapping into its scoped root. Added host tests for traversal,
malformed roots, unsupported forms and accepted path translation.

Evidence: `make compat-check` passes (`checks=193 failures=0`) with the
repository's `-Wall -Wextra -Werror` build, including freestanding object
compilation; `git diff --check` passes. This verifies only the host-tested
compatibility core. It does **not** execute Windows binaries, provide a Win32
API implementation, validate behavior in ZEROOS/QEMU or on hardware, implement
or run ART/AOSP, or certify any Windows/Android/game compatibility-matrix row.
Those remain Stage 8 blockers. The 13% figure above is retained as the latest
stage-wide estimate, not raised based on this narrow host-only increment.

A follow-on Stage 8 increment records user-approved direction: broad Windows
compatibility is a goal, but support claims remain limited to exact tested
matrix rows; Windows and occasional Android APK workloads receive equal
engineering priority. Keep arm64-v8a as the AOSP primary ABI, add x86_64 as a
native-host ABI, and pursue ARM64 translation first within the Android track.
The earlier Wine/comparable reuse-first direction was superseded by the later
scratch-built decision below. The user requested full per-app controls in a
Settings page, safe defaults, and reset: network/shared
storage denied until granted, Balanced performance by default, plus supported
graphics/fullscreen and notification controls.

The Android host core now admits only arm64-v8a and x86_64 ABI metadata, rejects
unspecified/unknown ABI values, defaults all permissions to denied, validates
the storage root, gates shared-storage path translation, rejects cross-app data
paths, clears notifications on revoke/reset, and resets app grants. Both
Windows and Android host cores now have configurable per-app/runtime memory
limits and overflow-safe, failure-atomic lifecycle admission/accounting. Android
suspend/wake/resume accounting is tested and idempotent; its 1 MiB/512 KiB
runtime overhead figures remain model estimates, not measured ART footprints.
This is host policy/accounting evidence only—not APK parsing, ABI translation,
ART or Windows execution, actual OS/socket memory enforcement, or Settings UI.
Graphics/performance controls and below-UI integration remain open.

The initial Wine audit found its upstream README requires kernel-level thread
support and lists supported Unix-like hosts; ZEROOS is not currently one of
those hosts. Its top-level LICENSE is LGPL-2.1-or-later. Wine is therefore a
port/adaptation candidate requiring further pinned-revision, dependency,
thread/syscall, licensing and isolation review, not a drop-in or adopted
component. Sandbox inventory found no Wine or AArch64 QEMU executable; this is
only a statement about the current development host.

Evidence after adding a bounded PE caller-buffer mapper, DIR64 relocation
unit, import inspector, single-image export resolver and atomic IAT binder
(forwarders rejected), DEX header/map-list inspector, and CFB/FAT/DIFAT/directory-
chain/common-stream inspector for MSI: `make compat-check` passes
(`checks=469 failures=0`); `make stage8-compat-host-check` and `git diff --check`
pass. A separate AddressSanitizer/UBSan run also passes (`checks=469 failures=0`).
The native
ELF process-loader groundwork passes `make dynamic-linker-test` (kernel dynamic
metadata: 94 checks; loader relocation: 70 checks; SPAWN2 fixture preflight
passes) and `python3 tools/test_dynamic_linker.py`; `make elf` also links and
validates the kernel. These do not execute Windows or Android applications.
No QEMU/ISO boot or physical device test was performed. The Stage 8 host target
is not runtime, app, game or hardware certification; Stage 8 remains at 13%,
with no support matrix rows certified.

### Confirmed scratch-built runtime direction (2026-12-18)

The user superseded the earlier reuse-first audit choice: implement both
Windows and Android compatibility runtime cores specifically for ZEROOS. Do
not adopt Wine/Proton/Waydroid/AOSP/ART runtime code. Compiler/toolchain and
applicable standard libraries are allowed; public specs and existing projects
may be studied as behavioral references. Additional runtime dependencies need
explicit review. This is not a commitment to recreate all of Windows or Android:
start with narrow, measured app/API slices and exact tested matrix rows. After
comparison, the user chose the existing C approach with Rust only as a possible
isolated-module evaluation; no new general-purpose language or custom IR. This
sandbox has GCC but no Rust toolchain, so Rust feasibility is untested.

The prior Stage 8 effort estimate of 40–80+ person-weeks is no longer valid.
A full-project sum that included it is likewise invalid until re-estimated. The
user's optimization preference is high speed/capability plus lowest practical
load, interpreted as adaptive: dormant/near-zero incremental background cost,
fast foreground behavior, battery-first when unplugged and thermal safety. No
literal zero resource use or unmeasured numeric target is promised. Resource
caps should be recommended from measurements. Initial physical target: the
user's Lenovo G560, reported as Pentium P6100, 2 GB RAM, Intel integrated HD
graphics and HDD; exact identifiers/condition and
physical validation remain pending. The user wants coverage across Windows
apps, APKs and gaming workloads, and approved attempting every selected reference
workload class on this same G560, accepting slow or blocked results. This is not
a promise for every app or other hardware. Exact tested rows remain required;
scratch-built ARM64 translation is the named new-tech priority.

A host-only ARM64 reference interpreter now executes a deliberately small
AArch64 subset; it is not a binary translator/JIT and does not run APKs. Next
implementation gates are Windows relocation/import planning, APK signature /
payload integrity and manifest/DEX validation, and a separately reviewed W^X
code-generation prototype. The PE load plan and APK ZIP scanner are host-tested
metadata only. Pin exact workload versions and security/resource pass criteria
before schedule re-estimation. Stage 8 remains 13% until foreign apps execute in
the real runtime.

## Recommended order

1. Get exact-head Build/Stage 1/Stage 2/Stage 3 results for the active PR; in
   particular, QEMU-test dynamic linking, mmap dirty tracking and stack growth.
2. Complete the four-vCPU long soak and process/storage fault-injection matrix.
3. Schedule the physical G560 and device/power/recovery matrix; QEMU cannot
   close this gate.
4. Prioritize operational hardware/network/storage recovery and usable desktop
   integration before expanding browser, AI or compatibility claims.
5. Close packaging, installer/recovery and release provenance only against a
   boot-tested exact commit; preserve unsupported/partial labels meanwhile.

## Source of estimates and confidence

The 2026-12-18 implementation-status entry raises Stage 2 from 84% to 90% and
overall from approximately 43% to 44% after pipe/event semantics evidence. The
remaining numeric estimates (Stage 1 92%, Stage 3 48%, Stage 4 43%, Stage 5
44%, Stage 6 22%, Stage 7 15%, Stage 8 13%, Stage 9 16%, Stage 10 10%) are
carried from the prior evidence snapshot in `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`.
Stage 0 was not separately scored there. Re-estimate only after meaningful
implementation and corresponding evidence, not for documentation or CI volume.
