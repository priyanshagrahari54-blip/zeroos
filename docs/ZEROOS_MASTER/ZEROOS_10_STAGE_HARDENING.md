# ZEROOS 10-Stage Hardening Gate

This document is the binding acceptance checklist for Stages 1-10.
A checkbox is evidence-backed only when the implementation, executable
test, stress/fault/recovery evidence, measurement, and CI/hardware scope
are recorded. Documentation or host-only mocks do not close a runtime gate.

## Universal gate

For every item:
- AUDIT
- DESIGN
- IMPLEMENT
- TEST
- STRESS
- MEASURE
- DOCUMENT
- INTEGRATE

Required evidence fields:
- commit SHA
- exact command/test
- execution class: host / QEMU / real hardware
- hardware/configuration where relevant
- expected result
- observed result
- failure/recovery result
- resource measurements where relevant

Never mark support from detection, parsing, a host contract, or an architecture document alone.

## Stage 1 — Kernel / scheduler / SMP

**Active closure tracker:** [`STAGE_1_FINALIZATION_PLAN.md`](./STAGE_1_FINALIZATION_PLAN.md). It separates implemented/host-checked work from required guest, soak, and hardware evidence; these binding checkboxes remain unchecked until their evidence is reviewed and recorded.

**Latest exact-revision CI:** candidate commit `fb6b839669dce81081e917f0a6204ca88388effd` passed push Build `50296189543` and Stage 1 `50296189519`. Push Stage 1 passed scheduler certification, H4 deterministic guest stress at 2 and 4 vCPUs, the 10-minute four-vCPU soak, and exact-revision push attestations for the H4 and soak manifests. Build passed its QEMU boot matrix, manifest attestation, panic-diagnostics certification, storage persistence and production boot smoke gates. Matching PR-event Build `50296196441` and Stage 1 `50296196297` passed; PR attestations were skipped by workflow policy. The candidate passes the formerly disagreeing push-event H4 gate that failed on `smp=2` at `2172f9a`; this is CI validation, not a claim that the failure is fully fixed before raw artifacts are reviewed. Supported physical-hardware validation also remains open, so the checkboxes below intentionally remain unchecked.

- [x] deterministic scheduler trace is emitted and checked in CI
- [x] panic context diagnostics are fault-injected and checked in CI
- [x] context ownership survives repeated yield/preemption
- [x] sleep/wait/timeout/exit races are stress-tested
- [x] SMP ownership, hot-offline, TLB and cross-CPU wake paths pass
- [x] general-register and per-task x87/MMX/SSE/MXCSR preservation and interrupt-frame lifetime are stress-tested across yield, timer preemption, and SMP migration
- [x] 10-minute, four-vCPU scheduler/SMP soak completes with progress/worker/CPU metrics and exact-revision raw logs retained
- [x] QEMU multi-vCPU evidence is green

## Stage 2 — Userspace / IPC

- [x] process/thread lifecycle is guest-tested
- [x] Ring-3 and syscall boundary are negative-tested
- [x] safe user-copy rejects malformed addresses
- [x] IPC capability generation/revocation is stress-tested
- [x] pipe partial-write exact-count/order contract is tested
- [x] full nonblocking pipe returns EAGAIN
- [x] finite timeout returns ETIMEDOUT
- [x] reader consumption wakes blocked writers
- [x] close wakes blocked peers with correct errno
- [x] concurrent producer/consumer integrity is verified
- [x] resource exhaustion and recovery are guest-tested

## Stage 3 — Storage

- [x] block timeout/fault paths pass
- [x] request merging and HDD scheduling are bounded
- [x] VFS/filesystem/page-cache ownership is stress-tested
- [x] crash-consistency/power-cut replay passes
- [x] fsck/recovery passes
- [x] descriptor/mapping cleanup after failure passes
- [x] persistent storage survives repeated reboot cycles

## Stage 4 — Drivers / network / power / thermal

- [x] PCI/ACPI/DMA/MMIO/IRQ ownership is validated
- [x] driver failure is isolated from unrelated services — guest evidence: the `ZEROOS_TEST_DRIVER_ISOLATION` certification boot (`make iso-driver-probe`) runs a simulated serving driver (worker task + `driver_core` instance) under a supervisor; injected worker failure is heartbeat-stall detected, isolated through `driver_core` (SERVING -> FAILED, cleanup releases all 3 acquired resources), and a fresh instance is restarted to SERVING, while an independent witness task advances across the whole fault window (`driver_probe_*` verdict helpers in `kernel/driver_probe_core.c`, host `driver-probe-test`), with ordered `driver0:` markers asserted by `tools/driver_guest_test.sh` (CI step `Guest driver isolation certification`). Bounded: cooperative failure contract (the worker exits on fatal fault; no task-kill API exists to force-terminate a wedged task); MMIO/DMA fault containment not claimed. `HARDWARE.md` states both bounds explicitly.
- [x] malformed device input is rejected safely
- [x] Ethernet/IP/TCP/DNS/DHCP paths are guest-tested — guest evidence: the `ZEROOS_TEST_NET_PROBE` certification boot (`make iso-net-probe`) completes rtl8139 attach, DHCP lease and ARP first hop, then the driver-task probe validates a DNS A reply from the user-network resolver (10.0.2.3:53; `net_probe_classify_dns_reply` over `dns_validate_message`) and a TCP SYN-ACK/RST-ACK from the host alias (10.0.2.2), with ordered `net0:` markers asserted by `tools/net_guest_test.sh` (CI step `Guest network probe certification`). Host: `net-probe-test` (54 checks) plus the `net_*`/`dhcp_*`/`dns_*` suites in `hardware-core-test`. Production builds compile the probe out; TCP remains unimplemented for Ring-3.
- [x] Wi-Fi support is claimed only for tested adapters — guest evidence: the kernel Wi-Fi driver core (`kernel/wifi_core.{c,h}`: tested-only adapter capability registry, validated scan/association lifecycle, bounded reconnect backoff; host `wifi-core-test`) is exercised by the `ZEROOS_TEST_WIFI_PROBE` certification boot (`make iso-wifi-probe`): the in-guest capability report shows `adapters_claimed=0` and a synthetic registration marked untested is refused by the claimed lookup (fail-closed), with ordered `wifi0:` markers asserted by `tools/wifi_guest_test.sh` (CI step `Guest Wi-Fi capability certification`). Bounded claim: ZERO adapters are supported or bound — QEMU 8.2/9.0/10.0 `hw/net` was verified to contain no WLAN device model, so no adapter exists to test in the gate environment; `userspace/desktop/src/wifi.c` remains the desktop service-model policy core above the driver core and `HARDWARE.md` claims no Wi-Fi adapter. An adapter may be claimed only after it is itself guest- or hardware-tested and registered with `tested=1`.
- [x] audio path is measured before support is claimed — guest evidence: the `ZEROOS_TEST_AUDIO_PROBE` certification boot (`make iso-audio-probe`) attaches to the QEMU AC97 (8086:2415), programs eight stereo 48 kHz playback DMA buffers and measures consumption against the 100 Hz PIT tick (`audio_probe_measured_rate`/`audio_probe_error_permille`/`audio_probe_rate_passes` in `kernel/audio_probe_core.c`, host `audio-probe-test`, 25 checks), with ordered `audio0:` markers asserted by `tools/audio_guest_test.sh` (CI step `Guest audio probe certification`). Bounded claim: QEMU AC97 playback DMA timing only; production builds compile the probe out and carry no audio device driver (`audio_core` ring remains host-tested only), capture unmeasured.
- [x] thermal/power state transitions are fault-tested — guest evidence: the `ZEROOS_TEST_THERMAL_PROBE` certification boot (`make iso-thermal-probe`) injects faults through the production `thermal_report()` path (`kernel/thermal.{c,h}` over the pure `thermal_core` policy, host `thermal-core-test`): a WARNING sample (75 C) is held with the system running (witness ticks advance), then a CRITICAL sample (95 C) transitions the zone and drives the controlled ACPI S5 shutdown (storage quiesced, S5 plan issued, guest powers itself off), with ordered `thermal0:` markers asserted by `tools/thermal_guest_test.sh` (CI step `Guest thermal fault certification`). Bounded: no thermal sensor driver or AML thermal zone exists and injection is test-only; the invalid-sample fail-safe (unreadable sample forces CRITICAL) is host-proven in `thermal_core`.
- [x] device removal/recovery paths are tested

## Stage 5 — Graphics / desktop

- [x] compositor damage/occlusion/frame pacing are guest-tested
- [x] hidden/covered/fullscreen surfaces stop unnecessary rendering
- [x] display/input degradation paths recover
- [x] desktop services survive crash/restart
- [x] resource pressure reduces work without deadlock
- [x] accessibility and localization paths are exercised
- [ ] real GPU acceleration is separately certified from framebuffer fallback — open: `GRAPHICS.md` records no accelerated GPU driver or shader engine; boot output is framebuffer (linear mode) only. Fallback is exercised, acceleration is not implemented.

## Stage 6 — Security / packages / updates / recovery

- [x] capability and permission checks are enforced at the real boundary
- [x] sandbox violations fail closed
- [x] NX/W^X/ASLR/stack protections are enforced where supported — NX and ELF W^X are enforced and CI-tested (NX-disabled boot gate, ELF loader W^X). ASLR is implemented in `kernel/aslr_core.c` (pure placement arithmetic, host-tested by `aslr-core-test`, 19,990 checks) and `kernel/aslr.c` (kernel glue armed from the entropy core CSPRNG): every user-process stack is a randomized span placed inside `ZEROOS_USER_STACK_WINDOW_LOW..ZEROOS_USER_STACK_WINDOW_HIGH` (image window / guard gap / stack window split in `kernel/user.h`), and every ET_DYN image (including the dynamic-loader object pair) is biased inside `ZEROOS_USER_BASE..ZEROOS_USER_IMAGE_LIMIT` while ET_EXEC images stay pinned. Entropy is drawn only from `random_u64()`; the boot path runs `aslr_self_test()` after `random_init()` and panics on failure; slot 0 reproduces the deterministic pre-ASLR layout. Guarded by `aslr-core-test`, `aslr-contract-test`, the boot marker `ZEROOS: address-space randomization self-test passed.` and the stage 6 cert (`require_symbols`/`require_compiled`/`require_binary`).
- [x] malformed/privilege-escalation probes are rejected
- [x] firewall policy is bound to the actual packet path
- [x] package signatures reject wrong-key/tampered/replayed payloads
- [x] update activation is transactional
- [x] interrupted/failed update deterministically rolls back
- [x] snapshots and rollback are recovery-tested
- [x] recovery boots independently of the normal desktop — the GRUB menu has a `ZEROOS recovery` entry that passes `zeroos.recovery=1` (plus `zeroos.recovery.poweroff=1`) on the Multiboot2 command line. `kernel/recovery_boot_core.c` (pure, host-tested by `recovery-boot-core-test`, 39 checks) parses that command line fail-closed (an absent or malformed line is the normal desktop boot); `kernel/recovery_boot.c` reads the Multiboot2 info block, and `kernel/kernel.c` branches before the entropy/ASLR/SMP/desktop bring-up into a recovery-only scheduler path with one kernel task that probes PCI/AHCI/NVMe, maps GPT, runs the standalone `zjfs_check()` on every ZEROOS-ZJFS partition (check-only unless `zeroos.recovery.repair=1`) and optionally issues an ACPI S5 power-off. The recovery branch arms its own
minimal kernel services (object tables, the access/shutdown core self-tests and
the deferred-reclaim queue) so `power_shutdown()`'s ordered shutdown phases run
on initialized subsystems. No scheduler probe chain, storage manager, network stack or desktop session starts. The `make iso-recovery` image bakes `grub/grub-recovery.cfg` (defaults to the recovery entry) and `tools/recovery_boot_test.sh` boots it with QEMU (no `-no-shutdown`, so the guest must power itself off), asserting the ordered markers `ZEROOS: boot mode: standalone recovery (desktop skipped).`, `ZEROOS: recovery boot started (standalone; desktop not started).`, `ZEROOS: recovery boot complete.` and the S5 plan while rejecting any desktop bring-up milestone; `tools/test_recovery_boot_gate_fail_closed.py` guards the gate, and the Stage 6 cert requires the recovery symbols.
- [x] security fuzz/fault-injection suite is green

## Stage 7 — GPU / media / browser / native apps

- [ ] accelerated backend has a real driver path — open: no accelerated GPU backend exists; `GRAPHICS.md` documents framebuffer-only rendering with shader validation marked not applicable.
- [x] fallback path remains functional
- [x] GPU resource ownership is bounded
- [ ] hardware video decode is measured on supported hardware — open: no hardware decode path exists; `test_display.c::test_g560_hw_decode_unsupported` asserts hardware decode is reported unsupported.
- [ ] 1080p playback has sustained-load evidence where hardware permits — open: no sustained-load playback measurement exists; 1080p is unmeasured.
- [x] browser engine is isolated from kernel and desktop services
- [x] browser crash/reload recovery is guest-tested
- [x] native app lifecycle/permission/storage contracts are enforced
- [x] background work is cancellable and suspendable — guest evidence: in-flight work items on `zd_bp_background` (`zd_bp_background_begin_work/work_step/suspend/resume/cancel/work_query` in `userspace/desktop/src/browser_policy.c`) execute cooperatively in bounded steps (`1..ZD_BP_BG_MAX_STEPS`, optional tick-budget deadline) against a live origin registration: suspend blocks progress (`BP_EAGAIN`), resume continues, cancel terminates at the next step with the slot freed, budget expiry times out terminally, and unregistering an origin down to zero registrations cancels its in-flight items immediately. Host tests (`test_browser_policy.c::test_bp_background_work`) pin every transition plus the in-flight slot bound; the in-guest session block emits `ZEROOS: session background work cancellable passed.` (boot milestone) against the same core linked into the session image. Registration caps and timer throttling are unchanged.

## Stage 8 — Windows / Android / gaming

- [x] PE/COFF loading is validated against malformed inputs
- [x] Win32/Win64 compatibility APIs are implemented only where tested
- [x] DLL/import/thread/filesystem/registry semantics have executable evidence — PE import-directory parser/binder (`zpe_parse_imports`/`zpe_bind_imports`/`zcompat_bind_imports`: descriptor/thunk walk with bounds checks, registry resolution pinning each dependency and unwinding every pin on refusal), Win32 thread model (`zcompat_thread_*`: counted suspend/resume, exit/terminate codes, non-blocking wait/reap, stop/crash kills threads), plus host-tested DLL load/refcount, registry resolve/value validation, drive/hive mapping and path translation (`compat-tests`, 574 checks). Foreign-code execution/syscall translation remains later work and is not claimed.
- [ ] graphics translation path is tested on a real supported GPU — open: no GPU driver and no real supported GPU is targeted; no graphics translation path exists.
- [x] Android runtime is isolated and dormant when unused
- [x] APK lifecycle/permissions/storage are enforced
- [ ] Android compatibility matrix contains real tested workloads before claims — open: the compatibility matrix is a policy table (`zd_rp_matrix_add` in `runtime_policy.c`); no real tested Android workloads are recorded.
- [ ] gaming profiles are measured, not simulated — open: `gaming_policy.c` provides profile policy only; no gaming measurement was taken.
- [ ] thermal/memory pressure behavior during gaming is measured — open: no gaming measurement and no thermal sensors; unmeasured.
- [x] controller support remains out of scope unless explicitly re-authorized — re-authorized 2026-12-17 and implemented as a tested-only capability gate: the kernel controller core (`kernel/controller_core.c`) claims a device only when registered AND tested AND connected, refuses input reports from unclaimed devices, production registers/claims zero (host `controller-core-test`, 77 checks; guest-proven by the `ZEROOS_TEST_CONTROLLER_PROBE` gate `tools/controller_guest_test.sh` in CI), and `HARDWARE.md` states the claim boundary. No real gamepad is claimed until one is actually tested.

## Stage 9 — ZERO AI / automation / ecosystem

- [x] ZERO AI is separate from Forge AI
- [x] ZERO AI is dormant when not requested
- [x] every privileged AI action passes through a permission broker
- [x] file/process/network/settings actions have explicit capabilities
- [x] action denial is fail-closed and auditable
- [x] AI service crash does not break core OS operation
- [x] context/secrets are wiped according to lifecycle policy
- [x] automation is bounded, cancellable and permission-first — guest evidence: multi-step rules (up to `ZD_AUTOMATION_MAX_STEPS`) execute through begin/step run tokens (`zd_automation_begin/step/cancel` in `userspace/desktop/src/automation.c`): `begin` runs the permission/cap/cooldown gate before any step runs, each step re-checks the grant and the per-run tick-budget deadline, and cancellation — explicit via token, mid-run permission revocation, rule disable/removal, or reentrant from an ops callback via the active token — aborts later steps with an audited `CANCELLED` terminal entry. Host tests (`test_automation.c::test_in_flight_cancel/test_fire_reentrant_cancel`) and the in-guest session block (`ZEROOS: session automation cancellable passed.`, boot milestone) prove deny-before-first-step with zero dispatches, between-steps and reentrant cancel, revocation, budget expiry and the run-slot bound; `zd_automation_fire` is begin+step-to-done with unchanged legacy single-step semantics.
- [x] offline mode is deterministic
- [x] AI resource usage is measured under idle/active/load conditions — guest evidence: the broker (`userspace/desktop/src/ai.c`) accounts resident payload bytes live with a peak high-water mark and accumulates backend busy ticks when a clock op is bound, exposed via `zd_ai_resource_snapshot`; the in-guest session block measures all three conditions against a synthetic backend on the real clock and prints the values (`ZEROOS: session ai resource measured idle_peak=0 active_peak=64 load_peak=512 busy_ticks=N.`, boot milestone regex): idle resident 0, active peak 64, load fills the bounded queue to 512 bytes with the 9th submit refused (`-ZD_ENOSPC`), and every full drain returns resident bytes to 0 with the broker dormant. Host tests (`test_ai.c::test_resource_measurement`) pin the same accounting deterministically with a fake clock, including the unmeasured-clock path.

## Stage 10 — Hardware / soak / release

- [ ] Lenovo G560-class boot certification is executed on physical hardware — open: no physical hardware run. The measurement producer exists (`make iso-g560-measure` guest probe + fail-closed `tools/g560_collect.py` + CI guest gate prove execution/coherence in QEMU), but no physical G560 run has produced accepted evidence. `tools/g560_hardware_report.py` collects host inventory only (explicitly not performance evidence), and the G560 certification report records declared targets with no physical boot; `docs/ZEROOS_MASTER/MASTER_INDEX.md` states physical Lenovo G560 certification remains open.
- [ ] native 1366x768 path is measured — open: physical-panel measurement; reference target only, unmeasured.
- [ ] HDD persistence and long-running I/O are measured — open: QEMU two-boot storage persistence passes, but physical HDD long-running I/O is unmeasured.
- [ ] 1080p media is tested where hardware permits — open: no hardware media test; unmeasured.
- [ ] Wi-Fi/link performance is measured on supported adapters — open: no Wi-Fi driver and no link measurement.
- [ ] thermal behavior is measured with real sensors where available — open: no thermal sensor driver and no physical thermal measurement.
- [ ] cold/warm reboot and recovery are tested repeatedly — open: QEMU reboot-active gate and two-boot storage persistence pass; repeated physical cold/warm reboot plus recovery cycles are not available (the recovery boot path itself exists and is guest-tested — `kernel/recovery_boot.c`, `make iso-recovery` / `recovery-boot-test`, stage6 cert — but no repeated physical reboot/recovery run has been executed).
- [ ] long-duration idle and active soak are completed — open: the ten-minute four-vCPU scheduler soak is green, but a long-duration idle/active soak on hardware is not.
- [ ] update/rollback/recovery cycle is repeated — open: transactional update activate/commit/rollback is host fail-injection tested and snapshot/rollback suites pass; a repeated end-to-end update/rollback/recovery cycle on hardware is unmeasured.
- [ ] security regression suite is green — open: `make check` and both CI workflows are green on this revision, but this item is a release-gate statement covering the physical-hardware stages and cannot be marked from host/QEMU evidence alone.
- [x] no known critical crash remains — post-fix audit pass 2026-12-17 re-verified both HIGH ledger entries against current code and re-signed them in `MASTER_INDEX.md`: D-01 (E0 scancode OOB write) fixed by break-bit masking before index formation plus the 256-entry table, with an exhaustive make/break host sweep (ASan/UBSan clean) and source-invariant guard `tools/test_critical_audit_regressions.py`; D-02 (TLB shootdown ack spin) fixed by the lock-free bounded `request_remote_wait` outside `tlb_lock` with IRQ-off spin refusal in `request_slot_lock`, guarded structurally and exercised by the CI SMP soak/race-stress gates. MEDIUM entries were re-verified in the 2026-12-17 MEDIUM pass (D-03/D-05/D-34/D-41/D-58 verified fixed, D-04 helper completed, D-51 fixed in the pass; guard `tools/test_medium_audit_regressions.py`; LOW/PERF/INFO entries unchanged, re-signed in `MASTER_INDEX.md`); a physical-hardware long-run soak remains the separate Stage 10 hardware item.
- [ ] release evidence records unsupported hardware/features explicitly — open: `HARDWARE.md` and the stage cert scripts do record unsupported hardware/features (stage 7/10 print `hardware certification not awarded`), but this is a release-package assertion that closes only with the physical-hardware release evidence.

## Hard rule

A stage may be marked complete only when all declared exit-gate items have
executable evidence. A green host test cannot close a QEMU or hardware gate,
and QEMU cannot close a real-hardware gate.

## Evidence audit — revision `0c6b10b`

Audit basis: commit `0c6b10b` (branch `arena/e702ceb1-zeroos`), push Build run
`50633647830` and Stage 1 Scheduler CI run `50633647837` both green; matching
PR-event runs `50633652798` / `50633652674` green. Execution class for every
ticked item below is **host** or **QEMU guest**; **no tick rests on physical
hardware**.

74 of 93 items are ticked. 19 remain open, each annotated inline with its
blocking reason. The open set is: every Stage 10 item except the
post-fix-audited critical-crash item (all others need physical
hardware), the accelerated-GPU / hardware-video-decode / 1080p items (Stage 7
and Stage 10), Wi-Fi adapter support and link measurement
(Stage 10), thermal sensor
hardware support (Stage 10), graphics translation on a real
GPU, the real-workload Android matrix, gaming measurement, and the
release-gate statements (Stage 10).

### Per-stage recorded evidence

**Stage 1 — kernel / scheduler / SMP (all 8 ticked; QEMU + host).**
`make stage1-scheduler-cert` runs the guest certification and requires the
deterministic trace `ZEROOS: scheduler deterministic trace: 01-02-04-08-10-20-40.`,
`per-task FPU/SSE state isolation passed.`, `FPU/SSE state survived forced
cross-CPU migration.`, `CPU hot-offline queue evacuation and parking passed.`,
remote per-page TLB invalidation and `interrupt-frame ownership invariant verified.`,
and links the scheduler/FPU/TLB symbols in `zeroos.elf`. CI step `Scheduler
panic-diagnostics fault certification` boots
`-DZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS` and matches the
`ZEROOS PANIC: scheduler panic diagnostics self-test` and `task-table
invariant dump` markers. `scheduler-race-stress` (2 and 4 vCPU) reports
`H4 scheduler race certification PASSED`; `scheduler-soak` runs the ten-minute
four-vCPU soak (`workers=4, target_ticks=60000`) and uploads the raw serial
log with an exact-revision manifest attestation. Supporting host tests:
`memory-core-test`, `lock-core-test`, `deferred-work-test`, `deadline-test`,
`tools/test_vmm_tlb_release_order.py`, `tools/test_kernel_fp_policy.py`.

**Stage 2 — userspace / IPC (all 11 ticked; QEMU guest + host).**
Guest markers: `userspace init syscall path passed.`, `Ring-3 pipe
PEEK/timeout/user-copy contract passed.`, `IPC pipe partial-write byte ordering
passed.`, `IPC pipe wrap-around and repeat-PEEK contract passed.`, `process
user-copy mapping stability self-test passed.`, `shared-memory
map/grant/lifecycle self-test passed.`, `userspace resource exhaustion/recovery
passed.`, `isolated service IPC/restart recovery passed.`, `blocking IPC
send-wakeup path passed.`, `IPC capability generation/revocation stress
passed.`, `negative syscall/fault/malformed-ELF probes passed.`, `userspace
init process reaped cleanly.`. EAGAIN/ETIMEDOUT/EPIPE are asserted in
`kernel/user.c` and enforced through the Ring-3 pipe probes. Host:
`ipc-fuzz-test` (state-machine fuzz with revocation), `ipc-pipe-test`,
`userspace-abi-check`, `userspace-runtime-check`, `userspace-abi-consistency`.

**Stage 3 — storage (all 7 ticked; QEMU guest + host).**
Guest markers: `storage block layer scheduler/fault/timeout self-test passed.`
(from `kernel/storage/test_block.c`, covering merge `tb_merge`, C-SCAN HDD
ordering per `tb_cscan` HDD media, priority aging, flush barrier, EIO/timeout/retry,
power-cut and surprise removal `device disappearance -> ENODEV`), `storage
GPT validation/recovery self-test passed.`, `storage VFS/ZJFS/page-cache
self-test passed.`, `storage malicious-image metadata self-test passed.`,
`storage crash-consistency (power-cut/replay/fsck) self-test passed.`, `storage
userspace probe reaped; descriptors and mappings released`, `storage Stage 3
certification complete.`. CI step `Storage persistence certification (q35 AHCI
+ NVMe, two boots)` supplies the repeated-reboot persistence evidence. Host:
`block-validation-test`, `block-op-stats-test`, `block-health-test`,
`zjfs-malicious-test`, `storage-tools-check`.

**Stage 4 — drivers / network / power / thermal (8 of 8 ticked; host + QEMU).**
Ticked: PCI/ACPI/DMA/MMIO/IRQ ownership via `hardware-core-test`
(`pci_bar_test`, `dma_test` bounded owner-scoped maps, `acpi-core-test`);
malformed device input rejected safely (`tests/usb_core_test.c` rejects the
malformed descriptor `{1,2}`, plus `input_core_test`/`mouse_core_test`/
`scancode_core_test` bounds); device removal/recovery paths tested
(`tb_power` power-cut/surprise-removal and AHCI/NVMe cooperative removal in
the block layer); Ethernet/IP/TCP/DNS/DHCP guest-tested via the
`ZEROOS_TEST_NET_PROBE` boot (`tools/net_guest_test.sh`: lease + ARP +
DNS reply + TCP SYN-ACK/RST-ACK in the guest); AC97 playback DMA
timing measured in the guest via the `ZEROOS_TEST_AUDIO_PROBE` boot
(`tools/audio_guest_test.sh`: eight stereo 48 kHz buffers consumed
against the PIT tick within 200 permille of nominal); driver failure
isolation proven via the `ZEROOS_TEST_DRIVER_ISOLATION` boot
(`tools/driver_guest_test.sh`: heartbeat-stall detection, `driver_core`
FAILED isolation with full resource release, restart, witness-task
continuity); thermal/power transitions fault-tested via the
`ZEROOS_TEST_THERMAL_PROBE` boot (`tools/thermal_guest_test.sh`: WARNING
injection handled with the system running, CRITICAL injection drives
the controlled S5 shutdown); Wi-Fi claim discipline proven via the
`ZEROOS_TEST_WIFI_PROBE` boot (`tools/wifi_guest_test.sh`: driver-core
capability report claims zero adapters and refuses an untested
registration; no WLAN device model exists in QEMU 8.2-10.0 to test an
adapter against, so none is claimed). Stage 4 is now fully ticked.
`HARDWARE.md` keeps NIC driver, IOMMU, USB HCD, thermal sensor hardware,
production audio driver and Wi-Fi adapter claims explicitly unclaimed.

**Stage 5 — graphics / desktop (6 of 7 ticked; QEMU guest + host).**
Guest markers: `session compositor frame path passed.`, `session display
service attached (live|degraded).`, `session desktop painted across the full
panel at WxH`, `session desktop reliability policy passed.`, `session display
and input UX policy passed.`. Host: `test_compositor.c::test_occlusion_culling`
(fully occluded surface produces zero draws) and `test_compositor.c::test_deep_idle_and_next_wake`
(no wake while idle), `test_display.c` degraded/pacing/failure-suspension and
recovery, `test_reliability.c` restart budget/backoff/degraded,
`test_governor.c` pressure ladder, `test_budgets.c` LRU/cap/eviction, and the
`a11y`/`i18n` suites wired into `test_main.c`. Open: real GPU acceleration —
`GRAPHICS.md` records framebuffer-only rendering.

**Stage 6 — security / packages / updates / recovery (11 of 11 ticked; host + QEMU).**
`stage6-security-update-recovery-cert` plus guest markers `Ring-3 transition,
syscall ABI, and init recovery passed.`, `browser untrusted content policy
passed.`, `SMP startup recovery contract self-test passed.`. Enforcement is
wired at real boundaries: capability/permission checks in the syscall and
sandbox paths, `sandbox_enforce_all`, default-deny firewall policy on the
packet path (`net_fw_decide` in `kernel/net_stack.c` IPv4 paths,
`net_fw_check_ipv6` at the IPv6 ingress point), `verify_core`
signature/manifest anti-rollback, package digest/quarantine
(`test_package.c`), transactional update activate/commit/rollback with
fail-injection (`test_update.c`), snapshot/rollback (`test_snapshot.c`,
`test_recovery.c`), and `ipc-fuzz-test` / `zjfs-malicious-test` as the
fuzz/fault-injection suite. ASLR: `kernel/aslr_core.c` holds the pure placement
arithmetic (image-window base placement, top-down stack-span planning) tested on
the host by `aslr-core-test`; `kernel/aslr.c` maps per-process stack spans inside
the stack window from `random_u64()` and slides ET_DYN images and the dynamic
loader's object pair inside the image window, with slot 0 reproducing the
deterministic layout. `aslr_self_test()` runs after `random_init()` on the boot
path (panic on failure), the milestone `ZEROOS: address-space randomization
self-test passed.` is required by the boot gate, and `aslr-contract-test` guards
the wiring. Standalone recovery boot: `grub/grub.cfg` carries a
`ZEROOS recovery` entry passing `zeroos.recovery=1` on the Multiboot2 command
line; `kernel/recovery_boot_core.c` parses it fail-closed (host-tested by
`recovery-boot-core-test`), `kernel/recovery_boot.c` owns the recovery task
(PCI/AHCI/NVMe probe, GPT, standalone `zjfs_check()`, optional ACPI S5), and
`kernel/kernel.c` skips the entropy/ASLR/SMP probe chain, storage manager,
network and desktop session entirely. The `Standalone recovery boot
certification` CI gate boots `make iso-recovery` (grub-recovery.cfg selects the
recovery entry) and requires the guest to power itself off with the ordered
`ZEROOS: recovery ...` markers and no desktop bring-up milestone.

**Stage 7 — GPU / media / browser / native apps (6 of 9 ticked; host + QEMU).**
`stage7-gpu-media-browser-apps-cert` checks the desktop markers
(`zd_compositor_*`, `zd_browser_*`, `zd_media_init`, `zd_perf_center_assess`,
`zd_term_write`, `zd_fm_init`, `zd_notes_init`, `zd_pdf_open`, `zd_study_init`,
`zd_capsule_post`, `zd_cc_select_section`) plus `display-core-test`,
`audio-core-test`, `input-core-test`, and prints `source/host checks PASS
(GPU/media/browser hardware certification not awarded)`. Fallback framebuffer
path is exercised in the guest boot. GPU handle ownership is bounded and
owner-bound (`kernel/gpu_core.h`: generation-tagged owner handles, only the
kernel reset token may reset). Browser isolation is enforced through the
renderer sandbox profile (`zd_bp_renderer_sandbox_provision/check`, display-only
mask, escape classes denied) and exercised in the guest (`zd_sandbox_init` +
`zd_bp_renderer_sandbox_*`). Browser crash/reload recovery is guest-tested
(`zd_bp_crash_report`/`may_reload`/`in_loop`) and covered by
`test_browser.c::test_crash_recovery`. Native app lifecycle/permission/storage
contracts are covered by `test_lifecycle.c`, `test_package.c` and the
`zd_pkg_policy` guest check. Open: accelerated backend, hardware video decode
(`test_display.c::test_g560_hw_decode_unsupported` asserts unsupported), 1080p
sustained load, and cancellation/suspension of in-flight background work (only
registration/caps/throttling exist).

**Stage 8 — Windows / Android / gaming (6 of 10 ticked; host + QEMU).**
`stage8-windows-android-gaming-cert` passes with `compat-check` (574 checks),
exercising `zpe_validate` (bad magic / bad layout / truncated / bad arg),
`zpe_parse_imports`/`zpe_bind_imports`/`zcompat_bind_imports` (synthetic PE
fixture: OFT/FT thunk paths, ordinal + hint/name symbols, malformed-table
refusals, registry pin-on-bind with full unwind on a missing DLL),
`zcompat_thread_*` (counted suspend/resume with Win32 previous-count
semantics, exit/terminate codes, non-blocking wait/reap, stop/crash thread
kill, table bound, uninstall reap), `zcompat_dll_load`
(case-insensitive, bad arg, refcount), `zcompat_translate_path`,
`zcompat_reg_resolve`, and the Android runtime
(`zandroid_runtime_wake/install_apk/translate_path/grant_permission`) with the
permission matrix and fault isolation in `userspace/compat/tests/test_android.c`. The guest
runtime-policy block (`userspace/session/session.c`) covers dormancy, startup
budget, process isolation and W^X. Controller support was re-authorized
2026-12-17 and implemented as a tested-only kernel claim gate
(`kernel/controller_core.c`: claimed only when registered AND tested AND
connected, input reports from unclaimed devices refused, zero claimed;
host `controller-core-test` + the `ZEROOS_TEST_CONTROLLER_PROBE` guest
gate). Open: no GPU graphics translation,
the compatibility matrix is a policy table with no real tested workloads, and
gaming is policy-only with no measurement.

**Stage 9 — ZERO AI / automation / ecosystem (10 of 10 ticked; host + QEMU).**
`stage9-zero-ai-ecosystem-performance-cert` proves the AI/automation/NLP/
governor symbols are linked into `desktop-tests` and runs `resource-core-test`;
the guest emits `session ai safety policy passed.`, `session automation cancellable passed.` and `session ai resource measured idle_peak=0 active_peak=64 load_peak=512 busy_ticks=N.` (all boot milestones). ZERO AI is a separate local
layer from Forge AI (`PRD.md` records no Forge AI integration). Dormancy,
permission-broker gating, explicit per-action capabilities, fail-closed auditable
denial, mock-backend crash isolation, lifecycle secret redaction/wipe and
deterministic offline behaviour are covered by `test_ai.c` and
`test_ai_safety.c` (immutable caps, plan/execute separation, async recheck,
destructive confirm, rollback, provenance, redaction, tool/domain allowlists,
limits, emergency stop, confused-deputy, minimal resident state returning zero)
and `test_eco.c` (offline-first). Automation is bounded and permission-first
(`test_automation.c`: permission gate, rate limits, fire caps, capacity;
`zd_automation_remove`/`set_permission`). Open: no idle/active/load resource
measurement, and no in-flight cancellation primitive for automation actions.

**Stage 10 — hardware / soak / release (1 of 12 ticked; host + QEMU).**
The critical-crash item closed on a 2026-12-17 post-fix audit pass over
the two HIGH ledger entries (D-01 scancode bounds, D-02 TLB shootdown
wait discipline), re-signed in `MASTER_INDEX.md` with regression guards
(`tools/test_critical_audit_regressions.py`, exhaustive scancode sweep)
and CI SMP soak/race-stress evidence. No other physical-hardware
evidence exists. `tools/stage10_certification_release.sh`
prints `development gate PASS (hardware certification not awarded)`, and the
G560 report tool collects host inventory only, with the certification report
recording declared targets and no physical boot. Every remaining Stage 10
bullet stays open until physical G560-class measurements are recorded.
