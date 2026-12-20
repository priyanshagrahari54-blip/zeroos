# ZERO Video Adaptive Engine (ZVAE) — Execution Charter

**Status:** The hardware-inventory collector and role/acceptance plan are implemented and host-tested; the decoder/playback engine and physical performance certification are **not implemented or proven**. This charter is a fail-closed work agreement, not evidence of capability.

**Scope:** A separate, modular video engine for ZEROOS. Keep `userspace/desktop/src/media.c` as the existing media policy/rights gate; do not mislabel it as a decoder. The approved first performance target is the exact physical G560 variant only after inventory and decode/render feasibility are established.

## Working roles and accountability

These are logical workstreams, not a claim that eight staffed teams or independent agents have been created. The current workspace exposes one coding agent. It can perform the work in these specialist roles sequentially and run automated checks, but it cannot create human staff, spawn independent reviewers, run continuously between turns, or physically certify a machine.

| Role / workstream | Responsibility | Accountable evidence |
|---|---|---|
| Product/Acceptance Owner (user) | Approves scope, target device, codec/container, startup/latency limits, and acceptance changes | Written decisions; final product acceptance |
| Principal OS/Media Architect (coding agent role) | Owns design records, interfaces, dependency review, and fail-closed architecture | Reviewed design and source-linked decisions |
| Technical Program / Release Manager (coding agent role) | Tracks dependencies, backlog, gate state, test windows and release evidence | Updated work log; no gate silently skipped |
| Engineering Managers / Subsystem Tech Leads | Each workstream owns a bounded design, code review and subsystem handoff; in this small project these are hats, not separate hires | Traceable ownership and review checklist per change |
| Systems / Driver Engineers | Implement C/C++/Rust/assembly and userspace code, diagnostics and focused regressions under the approved architecture | Buildable changes, positive/negative/boundary tests and review |
| Boot & Platform | Firmware, device identity, boot and target-platform constraints | Exact inventory and boot evidence; no assumptions from a model family |
| Kernel & Scheduling | Timing, memory pressure, priorities, concurrency and isolation | Tests and measured runtime behavior |
| Storage & I/O | File throughput, bounded reads, HDD contention and cancellation | Reproducible I/O traces and fault tests |
| Drivers, Power & Thermal | GPU/display/audio drivers, power policy and sustained thermal behavior | Driver/path evidence and physical thermal logs |
| Graphics, Audio & ZVAE | Demux/decoder adapters, audio clock, frame queues, presentation, vsync and playback telemetry | End-to-end asset playback, frame/audio logs and target tests |
| User-space & Desktop | Player/service lifecycle, compositor integration and truthful Control Center telemetry | Integration tests; unknown values stay unknown until collected |
| Security, Network, Licensing & Compliance | Input hardening, sandboxing, stream behavior, codec/dependency license and export review | Negative tests, dependency/SBOM review and approved network assumptions |
| QA, Performance & Release | Test design, soak automation, artifacts, CI and release gate | Complete test records, hashes and fail-closed report |
| Independent hardware collector/reviewer | Runs or independently reviews physical evidence; is not the same as a passing host test | Named collector/reviewer and raw, attributable evidence |

One person may cover multiple roles in this small project. The coding agent is not an independent reviewer of its own work; hardware sign-off remains external. AI assistance may draft code/tests or summarize logs, but every change requires deterministic tests and review; RL scheduling, model training and autonomous merges are not prerequisites for the first media engine.

## Inventory script

Run the read-only collector on the actual target machine before choosing a decode path:

```sh
python3 tools/g560_hardware_report.py --output build/g560_hardware_inventory.json
```

On Windows with Python installed:

```powershell
py -3 tools/g560_hardware_report.py --output build/g560_hardware_inventory.json
```

The command writes JSON and a sibling Markdown report. `--strict` returns a failure if identity-critical fields are missing, while still preserving the partial report:

```sh
python3 tools/g560_hardware_report.py --strict --output build/g560_hardware_inventory.json
```

The collector gathers system/board identity, CPU, memory, GPU PCI identity and driver, display modes, storage, audio/network inventory, Bluetooth controller/driver/service state, visible thermal sensors, and available local decoder-API probes. It does not scan, pair, or save earbud names/addresses. Optional Linux probes include `lspci`, `xrandr`, `vainfo`, `aplay`, `rfkill`, `systemctl`, and `bluetoothctl`; missing tools or inaccessible interfaces are recorded as unknown/not-probed, never guessed. It is read-only, needs no elevation, uses no network, and does not collect serial numbers, system UUID, hostname, username, MAC addresses, or IP addresses.

For Windows 7, double-click `tools/run_g560_hardware_report.bat`. Its embedded Windows PowerShell 2-compatible WMI collector writes a uniquely named Unicode report beside the batch. It covers OS/SMBIOS identity, CPU/cache, memory modules, graphics/display, disks/partitions, USB/storage controllers, network/audio, signed drivers, PnP status/error codes, safe PCI/USB hardware-ID prefixes, resource ranges (IRQ/I/O/memory/DMA), battery if exposed, available sensors, and one-time performance-counter snapshots. It omits serials, UUIDs, host/user names, MAC/IP, PnP instance IDs, volume labels, and paired Bluetooth/audio endpoint names. It does not install drivers, alter services/registry, or pair devices. Bluetooth A2DP playback, performance, and certification remain untested; actual device values require running it on the physical G560.

`IDENTITY_COMPLETE` means only that required inventory fields were observed. The report type is `zeroos-hardware-inventory`; it is deliberately **not** accepted as a G560 measurement/certification report. A `vainfo` profile or compiled FFmpeg backend is driver/build-advertised information only, not proof of hardware acceleration or sustained playback.

## Engine architecture workstreams

The proposed ZVAE is a separate service/library with pluggable backends, not a codec claim embedded in the desktop policy module:

1. Input and container/demux layer, initially limited to user-approved formats.
2. Decoder interface with explicit software and hardware backends; select acceleration only after the actual driver path is exercised and identified.
3. Bounded packet/frame queues and cancellation/back-pressure; memory use must be measured on the exact target.
4. Audio output path, media clock, A/V synchronization and underrun reporting.
5. Frame pacing and presentation integration with the compositor/display vsync; use zero-copy/direct scanout only where the driver proves it is supported.
6. Resource adaptation for CPU, memory, HDD, background work and thermal pressure.
7. Capability/health telemetry with explicit `UNKNOWN`, `NOT_PROBED`, `SUPPORTED`, `ACTIVE`, and `FAILED` distinctions.
8. Reproducible playback harness, per-frame timing, raw logs, asset/build/device hashes and report validator.

A bounded internal decode queue is not the same as a user-visible loading spinner. For a local file, acceptance is zero playback stalls after startup under the agreed test conditions. Online streaming cannot promise zero rebuffering unless the service, source bitrate, minimum sustained network throughput, RTT/loss limits and startup allowance are specified.

## Acceptance gates — work stays open until all applicable gates pass

A missing prerequisite is **BLOCKED/OPEN**, never `PASS`. Host tests, a GPU name, an API profile, a screenshot, or a generated report cannot substitute for end-to-end physical playback evidence.

### Gate 0 — Exact target inventory

- Run the collector on the physical target and review its JSON and Markdown output.
- Require system vendor/model plus board/model variant detail, CPU model, installed/visible RAM, GPU PCI vendor/device identity and driver, display connector/mode evidence, and any Bluetooth controller bus/vendor/product ID, driver and service state exposed by the OS.
- Resolve missing or conflicting identity fields before claiming the device is an exact G560 variant.
- Inventory does not pass decode or performance gates.

### Gate 1 — Requirements frozen

Before playback implementation is called complete, record:

- exact G560 machine type and CPU/GPU/display path;
- read-only Windows 11 (working) and Windows 7 (failing) Bluetooth diagnostics, if both installations are available, so adapter IDs, driver/provider versions, service states and audio endpoints can be compared;
- codec, profile/level, bit depth/chroma, container, audio codec, bitrate and hashed test asset;
- local-file versus network-streaming scope;
- definition of a stutter and frame-latency/startup/seek limits;
- for streaming: source/service, minimum sustained bandwidth, RTT/loss assumptions and permitted startup/rebuffer behavior;
- UHD target device and frame rate (3840x2160 is not enough to define UHD acceptance).

Until these are approved, unresolved values remain `OPEN`; the implementation must not invent them.

### Gate 2 — Functional media path

- Decode the approved test asset end-to-end through the actual ZEROOS player/service and selected presentation path.
- Report whether decode is software or hardware and identify the active driver/backend. A capability listing alone does not pass.
- Test start/stop, pause/resume, seek, malformed/truncated input, audio loss, device loss, decoder failure, low memory and thermal throttling.
- No telemetry value may be fabricated; absent collectors report `UNKNOWN`.

### Gate 2B — Bluetooth music and earbuds (separate physical gate)

- Compare the Windows 11-working and Windows 7-failing diagnostic reports if both are available; identify the controller/driver/service difference before proposing any Windows fix. The `.bat` is diagnostic-only and must never install a guessed driver or change services.
- On ZEROOS, enumerate the exact supported controller, exercise its real HCI transport, securely pair/bond the user's actual earbuds, negotiate A2DP **source** audio (SBC baseline), and select the Bluetooth output route. The current desktop Bluetooth state model alone does not meet this gate.
- Verify start, pause/resume, disconnect/reconnect and expected audio fallback; HFP microphone and AVRCP controls are separate optional scope, not needed just to listen to music.
- Proposed physical soak: 3600 seconds of stereo music with **0 audio dropouts, 0 underruns and 0 unexpected disconnects**, using raw device/driver/stream/audio evidence. Keep this gate open until a target-device run passes and the user approves the proposed soak.

### Gate 3 — FHD 1080p60 sustained target

On the exact physical G560 variant, using the current ZEROOS build and hashed H.264/AVC 1920x1080 at 60 FPS test asset:

- run continuously for at least **3600 seconds**;
- **0 dropped frames**, **0 stutter events**, **0 audio underruns**;
- maximum A/V drift **<= 40 ms**;
- meet the separately approved startup, seek and frame-latency thresholds;
- record refresh/presentation cadence, decoder path, CPU/GPU/memory use, buffer health, storage/network activity as applicable, temperatures and throttle events;
- pass the profile's memory, boot, idle-rendering, functional, thermal-safety and recovery checks;
- retain raw boot, system-metrics, video-log, device-inventory and test-media artifacts with SHA-256 hashes bound to the exact build/source.

The existing benchmark target remains `TARGETS_PASS_NOT_CERTIFIED` until trusted collector provenance and independent sign-off are supplied. No software-only test can award G560 validation.

### Gate 4 — Streaming, if selected

- Run separately from local playback with an identified stream source and declared network conditions.
- Record startup time, rebuffer count/duration, throughput, RTT, packet loss and quality changes.
- Pass only against user-approved numeric limits. Do not promise zero buffering on arbitrary internet connections.

### Gate 5 — UHD, if selected

- Define whether UHD means 3840x2160 at 30 or 60 FPS and name the physical GPU/display/output target.
- Qualify it independently; a FHD pass does not transfer. UHD60 has about four times FHD60's pixel throughput and may be infeasible on a legacy variant.

### Gate 6 — Release and sign-off

- All applicable gates pass on the same identified candidate build; required raw evidence is complete and hashes verify.
- CI/source tests and physical evidence are reported separately.
- Independent collector/reviewer sign-off is recorded. Until then, keep the result `NOT_CERTIFIED` even if measured targets pass.

## Continue-until-acceptance operating rule

Track each gate as `OPEN`, `IN_PROGRESS`, `BLOCKED`, `PASS`, or `FAIL`. After each code increment, run the relevant tests, update evidence and documentation, then continue with the next unblocked task. Do not mark the engine complete while any applicable acceptance gate is open or blocked. If progress requires a physical device, missing toolchain, approved codec/container, network target, or user decision, stop only at that dependency, record the exact blocker and next action, and resume when it is supplied. This is a persistent work contract—not a promise of an always-running process between user turns.

## Current truth

- The existing `media.c` is a policy/rights module, not a decoder.
- The desktop Bluetooth module is a host-testable policy/state model; it does not implement HCI transport, secure pairing, A2DP codec/data transport, or physical earbud audio.
- ZVAE is a planned Stage 7 engine; a real decode/render path and G560 soak are not established.
- The hardware-report script is inventory-only. It must never emit a video or Bluetooth playback pass.
- 1080p60 is an unverified target. UHD frame rate/device, startup/seek limits, and local-versus-streaming scope still need user approval.
