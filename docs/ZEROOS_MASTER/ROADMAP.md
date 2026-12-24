
## 2026-12-17 — LOW audit pass: eleven live items fixed, twelve verified, D-32 documented (candidate)

- Re-verified all 25 LOW entries of the V8/V14/V18 audit ledgers against current code, following the HIGH (D-01/D-02) and MEDIUM passes. Still live and **fixed here**: D-08 (retired TLB IPIs no longer panic; wait budget raised with poison-on-timeout intact), D-12 (IST guard words verified at bring-up and read on fatal exceptions), D-15 (Android pause releases resident accounting), D-16 (`zj_rec_fill` bounds-clamped), D-19 (boot GDT64 data descriptor L-bit cleared), D-20 (exec string scan clamped), D-23 (IOAPIC mask-before-retarget ordering completed), D-26 (ramdisk wrap-safe range checks), D-30 (unmount refuses while inodes held), D-31 (rename depth exhaustion fails closed), D-52 (stage6 cert requires live `net_fw_decide`). Already fixed in tree and now pinned: D-06, D-09, D-18, D-21/D-43, D-27, D-35, D-42, D-45, D-46, D-53, D-59, D-60. D-32 (`want_parent` final `.`/`..` EINVAL) is a deliberate simplification, now commented at the site. All 25 invariants are pinned by `tools/test_low_audit_regressions.py` (CI pre-install). Re-signed in `MASTER_INDEX.md`; PERF/INFO unchanged. Stage ledger unchanged: 74 of 93, 19 open — audit findings are not stage-gate items.

## 2026-12-17 — MEDIUM audit pass: D-51 fixed, D-04 helper completed, five verified (candidate)

- Re-verified all seven MEDIUM entries of the V18 audit ledger against current code, following the D-01/D-02 HIGH pass: D-03 (SYS_WAIT timeout wrap), D-05 (Android package-name traversal), D-34 (DHCP FAILED restart) and D-41 (ZJFS credit bound) were already fixed with in-tree evidence; D-58 (fsck fail-open) likewise. D-51 (IPv6 firewall direction bypass) was **still open** — `net_fw_check_ipv6` overwrote the packet direction with each rule's direction, vacating the guard — and is fixed in `kernel/firewall.c` with a host regression in `tests/net_stack_test.c` that aborts on the old code. D-04's documented `require_runtime_marker` helper did not exist; it is implemented in `tools/cert_lib.sh` (fail-closed on absent markers/missing logs), completing the source/compiled/runtime evidence layers. All seven invariants are pinned by `tools/test_medium_audit_regressions.py` (CI pre-install). Re-signed in `MASTER_INDEX.md`; LOW/PERF/INFO unchanged. Stage ledger unchanged: 74 of 93, 19 open — audit findings are not stage-gate items.

---
## 2026-12-17 — G560 measurement producer: hardware items are now collectable (candidate)

- Completed the producer half of the physical-G560 evidence path so the remaining hardware items are blocked on a machine and an operator run, not on missing tooling: guest probe (`kernel/g560_measure_probe.c`, `make iso-g560-measure`) measuring boot-to-session-launch, idle/settled-desktop page counts and a 60 s idle thermal gauge; host collector (`tools/g560_collect.py`) merging guest log + hardware inventory + operator attestation into a schema-v1 report that `tools/g560_benchmark.py` accepts, failing closed (exit 2, no report) on any missing/conflicting/gapped input. Next hardware step is unchanged in kind: run it on a physical 2048 MiB G560 and let the benchmark judge the targets. Until such accepted evidence exists, no hardware item is ticked — ledger unchanged at 74 of 93, 19 open (Stage 10 remains 1 of 12).

---
## 2026-12-17 — Stage 10: post-fix audit pass closes HIGH D-01/D-02 (candidate)

- The Stage 10 clause "no known critical crash remains" was the one hardware-stage item whose missing evidence was an audit record, not a device: the V18 ledger still carried 2 HIGH entries (D-01, D-02) whose fixes were integrated but never re-verified or re-signed. This pass closes that gap with a real re-audit, not a paperwork tick. D-01 (PS/2 E0 scancode OOB write): `kernel/scancode_core.c` masks the break bit before forming the index (`0x80 | byte` after `byte &= ~SC_BREAK`), the table is 256 entries, and every `down_codes[]` access goes through that masked index; evidence is an exhaustive make/break sweep added to `tests/scancode_core_test.c` (all base + E0 codes, including the reported E0+0x48 -> 0xC8 case), clean under ASan/UBSan locally. D-02 (TLB shootdown ack spin with IRQs disabled): `kernel/tlb.c` publishes under `tlb_lock` and waits in `request_remote_wait` with no lock held at all three call sites, bounded at 1,000,000 PAUSE spins with mailbox poisoning + hard failure on timeout, and `request_slot_lock` refuses to spin when the caller entered with interrupts clear.
- Both invariants are pinned fail-closed by `tools/test_critical_audit_regressions.py` (9 tests, CI pre-install step). Long-run SMP evidence is the existing CI scheduler soak + race-stress gates on this revision (four-vCPU stress exercises remote shootdowns); exact-head Build/Stage 1 remain the arbiters. The ledger is re-signed in `MASTER_INDEX.md` (new dated section); MEDIUM/LOW entries are unchanged, and a physical-hardware long-run soak remains the separate hardware item. Ledger: Stage 10 = 1 of 12 ticked, 74 of 93 overall, 19 open.

---
## 2026-12-17 — Stage 8: controller scope re-authorized as tested-only claim gate (candidate)

- Controller/gamepad support was explicitly re-authorized (2026-12-17) and implemented as an executable claim gate rather than a scope statement, following the Wi-Fi tested-only pattern. `kernel/controller_core.{c,h}` is the pure driver core: a bounded registry (max 4) where a device is claimed only when registered AND tested AND connected (lookup fails closed), connect/disconnect lifecycle (disconnect drops claim and stored input), and validated input reports — accepted and stored only from claimed devices, with bounded axis count (1..`CTRL_MAX_AXES`), button mask (`CTRL_BUTTON_MASK`), and strictly increasing sequence numbers; reports from unclaimed devices are always refused. Axial deadzone handling (`controller_apply_deadzone`) suppresses stick drift in raw axis units.
- Proof: `tests/controller_core_test.c` (host, 77 checks, in `hardware-core-test`): claim-gate combinations (untested-connected, tested-disconnected), report accept/stale/replay/malformed refusals, disconnect semantics, table bound, capability report, deadzone edges. Guest proof: `kernel/controller_probe.c` under `ZEROOS_TEST_CONTROLLER_PROBE` (own `make iso-controller-probe` image) emits ordered `ctrl0` evidence — capability report `controllers_registered=0 controllers_claimed=0`, synthetic untested-but-connected controller refused, its reports refused at the gate, deadzone verified, `probe complete claimed=0` — asserted by `tools/controller_guest_test.sh` (fail-closed, 16 regression tests) and the CI step "Guest controller capability certification". Stage 8 cert pins the probe/core markers; matrix Gaming row gains `controller-core-test` and the bounded note. `HARDWARE.md` now states the claim boundary instead of excluding controllers outright.
- Honesty: production registers and claims **zero** controllers — no gamepad bus driver is bound and no real controller has been tested; detection claims nothing. Ledger: Stage 8 = 6 of 10 ticked, 73 of 93 overall, 20 open. Remaining Stage 8 opens are physical-hardware measurements (real-GPU translation, Android workloads, gaming/thermal measurement).

---
## 2026-12-23 — Stage 8: PE import binding + Win32 thread semantics (candidate)

- The Stage 8 clause "DLL/import/thread/filesystem/registry semantics have executable evidence" is now met end to end at the compat layer. `userspace/compat/src/pe.c` gained an import-directory parser (`zpe_parse_imports`: validated PE32+ x86-64 only, descriptor/thunk walk, OFT-preferred/FT-fallback, ordinal + hint/name symbols, every RVA/string bounds-checked, bounded `ZPE_MAX_IMPORT_DLLS`/`ZPE_MAX_IMPORT_SYMS` with `ZPE_NOSPACE` refusal instead of truncation) and a generic binder (`zpe_bind_imports` over a caller resolver). `zcompat_bind_imports` resolves against the DLL registry: a present DLL is pinned with one refcount, and if any dependency is missing the whole bind is refused (`ZCOMPAT_NOTFOUND`, complete `zpe_import_report`) with every pin unwound — a refused bind leaves the registry exactly as found, like a Win32 loader failing a load.
- `userspace/compat/src/compat.c` gained the Win32 thread model (`zcompat_thread_create/suspend/resume/exit/terminate/wait/query`): creation requires a RUNNING app (INSTALLED != RUNNING), suspend is counted with previous-count reporting (ceiling 127), exit/terminate record exit codes and are terminal, wait is a non-blocking poll that reaps the slot, and app stop/crash terminates live threads with `ZCOMPAT_PROCESS_EXIT_CODE`; uninstall reaps lingering handles. The table is bounded at `ZCOMPAT_MAX_THREADS`; lifecycle hooks sit in `zcompat_stop`/`zcompat_crash`/`zcompat_uninstall`.
- Proof: `test_compat.c::test_pe_imports/test_threads` (host; synthetic PE fixture including ordinal imports and the FT fallback, malformed-table refusals, pin/unwind refcount evidence, every thread transition, the suspend ceiling, the table bound, stop/crash/uninstall lifecycles). `compat-check` = 574 checks. Stage 8 cert pins the nine new symbols; the matrix Windows row gains `compat-tests` and the bounded implementation note. Ledger: Stage 8 = 5 of 10 ticked, 72 of 93 overall, 21 open.
- Still open in Stage 8: graphics translation on a real GPU, the Android real-workload matrix, gaming/thermal measurements, and the controller scope decision — hardware- or decision-bound, not claimable from host tests or QEMU. Foreign-code execution and syscall translation remain unimplemented and unclaimed.

---
## 2026-12-23 — Stage 7: in-flight background work cancellable and suspendable (candidate)

- The Stage 7 clause "background work is cancellable and suspendable" is now met with a real in-flight primitive, following the automation run-token pattern proven for Stage 9. `userspace/desktop/src/browser_policy.c` gained bounded work items on `zd_bp_background` (`ZD_BP_BG_MAX_INFLIGHT` slots, `1..ZD_BP_BG_MAX_STEPS` steps each, optional tick-budget deadline): `zd_bp_background_begin_work` requires a live origin registration, `work_step` advances cooperatively (1 = progressed, 0 = completed), `suspend` blocks progress with `BP_EAGAIN` until `resume`, `cancel` terminates at the next step with the slot freed, budget expiry returns `BP_ETIMEDOUT` terminally, and unregistering an origin down to zero registrations cancels its in-flight items immediately. Registration caps and `zd_bp_timer_interval` throttling are unchanged.
- Proof: `test_browser_policy.c::test_bp_background_work` (host; every transition, wrong-state refusals, slot bound, unregister-cancel) and the in-guest session block emitting `ZEROOS: session background work cancellable passed.` (boot milestone) against the same core in the session image. Stage 7 cert pins the six new symbols plus the session marker/milestone; matrix UI row gains the milestone and the bounded claim. Ledger: Stage 7 = 6 of 9 ticked, 71 of 93 overall, 22 open.
- Still open in Stage 7/8/10 are the physical-hardware measurements (real GPU driver/decode, sustained 1080p, gaming/Android on real workloads, G560 soak) — not claimable from QEMU. Exact-head Build (boot gate asserting the new milestone) remains the arbiter.

---
## 2026-12-23 — Stage 9 complete: cancellable automation + measured AI resources (candidate)

- "Automation is bounded, cancellable and permission-first" is now met in flight, not just between events. `userspace/desktop/src/automation.c` gained multi-step rules (up to `ZD_AUTOMATION_MAX_STEPS`) and run tokens: `zd_automation_begin()` runs the permission/cap/cooldown gate before any step executes (denials audited, zero dispatches), `zd_automation_step()` re-checks the grant and the per-run tick-budget deadline before each step, and `zd_automation_cancel()` — explicit, via mid-run revocation/disable/removal, or reentrantly from an ops callback through `zd_automation_active_token()` — aborts later steps with an audited `CANCELLED` terminal state. `zd_automation_fire()` is now begin+step-to-done, preserving legacy single-step semantics byte-for-byte (all prior host checks pass). Proof: `test_automation.c::test_in_flight_cancel/test_fire_reentrant_cancel` (host) and the in-guest session block emitting `ZEROOS: session automation cancellable passed.` (boot milestone).
- "AI resource usage is measured under idle/active/load conditions" is now measured, not inferred. The broker accounts resident payload bytes live (peak high-water mark, every drain exit path releases through one helper) and accumulates backend busy ticks when a `now_ticks` op is bound, exposed via `zd_ai_resource_snapshot`. The in-guest session block measures idle (resident 0), active (peak 64) and load (bounded queue fills to 512, 9th submit refused, busy ticks from the real clock) and prints `ZEROOS: session ai resource measured idle_peak=0 active_peak=64 load_peak=512 busy_ticks=N.` (boot milestone regex); every full drain returns residency to 0 dormant. Host proof: `test_ai.c::test_resource_measurement` with a deterministic fake clock, including the unmeasured-clock path.
- `ai.c` and `automation.c` now also link into the Ring-3 session probe image (Makefile `SESSION_DESKTOP_SRCS`), so the guest exercises the production desktop code, not a copy. Stage 9 cert now pins the new symbols (`zd_automation_begin/step/cancel`, `zd_ai_resource_snapshot`), the session markers and their boot milestones; completion matrix ZERO AI row carries the automation source, both guest markers and the bounded claim. Ledger: Stage 9 = 10 of 10 ticked, 70 of 93 overall, 23 open. No kernel changes; `common.h` gains `ZD_ETIMEDOUT`.
- Remaining open items are hardware-bound (Stage 10 physical G560 evidence, real-GPU items in Stages 5/7/8) plus Stage 7 in-flight background-work cancellation, which now has the automation token pattern to follow. Exact-head Build (boot gate asserting the two new session milestones) remains the arbiter; no hardware claim changes.

---
## 2026-12-23 — Fix: kernel FP gate inspects sized function ranges only (no _start garbage decode)

- Follow-up to the clone-tolerance fix: the next exact-head Build still failed `kernel-simd-check`, and the improved annotation named the culprit — `_start: fadds (%rbx)`. That is not executed code: `_start` is the hand-written 32-bit boot stub (`boot/boot.S`, no `.size`), and a 64-bit `objdump -d` linear sweep decodes its bytes (including the 64-bit-invalid `ljmp` encoding region) as layout-dependent garbage. Locally (gcc-12/binutils-2.40) the same bytes decode as harmless GP `add`s, so the gate passed; under CI (gcc-13/binutils-2.42) and shifted code layout the garbage window landed on an x87 mnemonic.
- Fix in `tools/check_kernel_fp.py`: `main()` now collects sized FUNC ranges via `readelf -sW` and inspects only instructions inside them, attributed to the containing function (IPA-clone canonicalisation retained). Compiler-generated functions always carry a size, so C codegen coverage is unchanged; unsized hand asm (the `_start` stub, ISR entries) is out of scope for a *compiler-codegen* gate and is audited in source. Objdump resyncs at symbol labels, keeping garbage windows inside the hand-asm extent. Pinned by range-mode cases in `tools/test_kernel_fp_policy.py` (padding garbage ignored, real-function violations still flagged, audited clone asm permitted).
- No kernel source, claim, or `-mgeneral-regs-only` invariant changes; exact-head Build re-run is the arbiter.

---
## 2026-12-23 — Fix: kernel FP/SIMD gate tolerates GCC IPA clones; release-gate annotation surfaces culprits

- The exact-head Build after the shutdown-supersede fix failed at `Run reproducible local release gate`: `kernel-simd-check` (`tools/check_kernel_fp.py`) reported unexpected FP/SIMD instructions in the freshly built kernel under the CI (gcc-13) toolchain, while the same clean build passes locally (gcc-12). The gate annotation only captured make `Error` lines, not the checker's instruction list, so the culprit was not visible from CI annotations.
- Root-cause class: GCC IPA clones/splits (`.cold`, `.part.0`, `.constprop.0`, `.isra.0`) keep the audited `fxsave64`/`fxrstor64`/scheduler-probe asm under derived symbol names, which the checker's exact-name allowlist rejected. The checker now canonicalises symbol names to the base function (C identifiers contain no dots, so only compiler-generated suffixes are stripped); clones of non-audited functions remain rejected (pinned by new cases in `tools/test_kernel_fp_policy.py`). The intended invariant is unchanged: no compiler-generated FP/SIMD (`-mgeneral-regs-only`), only the audited FPU boundary and certification probe.
- The release-gate step now also folds `kernel-fp-check: unexpected ...` lines (with the offending instructions) into the `Release gate failure` annotation, so any future rejection names its culprit without the job log.

---
## 2026-12-23 — Fix: controlled shutdown supersedes session-certification panic (thermal gate race)

- The exact-head Build after the Wi-Fi claim-gate commit failed twice at `Guest thermal fault certification`. Serial evidence: the CRITICAL injection correctly drove `power_shutdown()` (`ACPI S5 shutdown requested`), but during the ordered quiesce the still-running boot-certification session lost its display present (`-2`, capabilities revoked by the shutdown) and exited nonzero; `session_fail()` then panic-halted its CPU (`cli;hlt`, never rescheduled), freezing the transition mid-quiesce so the S5 plan was never issued and QEMU never powered off. This was a latent race (the thermal CRITICAL can land while session certification is still in flight), not a thermal-path defect.
- Fix: `kernel/power.c` now publishes `power_shutdown_in_progress()` — set at the point of no return in `power_shutdown()` (after plan validation, before `shutdown_prepare()`), never cleared; unlike `shutdown_in_progress()` it covers storage quiesce and plan issue too. `kernel/session.c` `session_fail()` checks it first: during a transition the session logs `ZEROOS: session certification superseded by controlled shutdown (%s).` and parks the task instead of panic-halting, so the transition completes on that CPU. Outside a transition the panic semantics are unchanged (storage-manager-style fatal certification).
- Evidence/regression surface: production and thermal-probe ELF builds, `final_gap_audit`, regenerated completion matrix, thermal/poweroff/session gate fail-closed tests. Exact-head Build re-run (thermal + Wi-Fi guest steps) is the arbiter; no claim changes.

---
## 2026-12-23 — Stage 4 complete: Wi-Fi claimed only for tested adapters (zero claimed) (candidate)

- Stage 4 hardening clause "Wi-Fi support is claimed only for tested adapters" is now satisfied by construction and guest-proven. `kernel/wifi_core.{c,h}` is the pure kernel Wi-Fi driver core (host `wifi-core-test`, 49 checks, in `hardware-core-test`): a bounded adapter capability registry that counts an adapter as claimed only when registered AND marked tested (fail-closed lookup for unknown/untested/null), an explicit capability report (`registered`/`claimed`/`state`), a validated scan/association lifecycle state machine (idle -> scanning -> associating -> associated, failure/disconnect -> idle, invalid transitions rejected), and bounded exponential reconnect backoff (100 ms doubling, capped at 30000 ms, overflow-safe). `userspace/desktop/src/wifi.c` remains the desktop service-model policy core (AP records, profiles) above this driver core.
- The `ZEROOS_TEST_WIFI_PROBE` task (`kernel/wifi_probe.c`, compiled out of production) exercises the core in the guest: capability report -> synthetic untested registration refused (`claimed=0`) -> lifecycle walk verified -> completion. Ordered markers: `ZEROOS: wifi0: capability adapters_registered=0 adapters_claimed=0.` -> `untested adapter refused vendor=0x8086 device=0x24f3 claimed=0.` -> `assoc lifecycle verified state=0 backoff_ms=800.` -> `wifi capability probe complete claimed=0 refused_untested=1.`. Gate: `tools/wifi_guest_test.sh` (timeout-supervisor stop like the boot matrix; `tools/test_wifi_guest_gate_fail_closed.py`, 16 tests); `make iso-wifi-probe`; CI step `Guest Wi-Fi capability certification`.
- Bounded claim, stated plainly: ZERO adapters are supported or bound. QEMU 8.2 (CI), 9.0 and 10.0 `hw/net` were verified to contain no WLAN device model, so no adapter exists to test in the gate environment; production registers no adapters and the desktop Wi-Fi service has no kernel adapter behind it. An adapter may be claimed only after it is itself guest- or hardware-tested and registered with `tested=1` (hardware-backed testing remains Stage 10). This closes the last Stage 4 item on its actual clause — support is claimed only for tested adapters, and the tested set is empty.
- Evidence: host `wifi-core-test` (49 checks) in `hardware-core-test` and the stage 4 cert, `stage4-hardware-cert` (probe markers, linked `wifi_*` symbols, binary), `docs/ZEROOS_MASTER/ZEROOS_10_STAGE_HARDENING.md` (Stage 4 now 8 of 8 ticked; ledger 68 of 93 items ticked, 25 open), `tools/completion_matrix.py` Wi-Fi area now carries the driver-core sources/host test and its own implementation note. `docs/ZEROOS_MASTER/HARDWARE.md` states the zero-adapter bound explicitly.
- Local only: native `make -o iso BUILD=build elf`, the probe-flavour `elf`, `hardware-core-test`, `stage4-hardware-cert`, `final_gap_audit` (17/17) and `make -o iso BUILD=build check` pass. Exact-head Build (including the new guest Wi-Fi QEMU gate), Stage 1 and hardware runs remain pending; no hardware or Stage-10 claim is changed.

---
## 2026-12-23 — Stage 4 driver isolation + thermal fault probes (candidate)

- Stage 4 hardening clause "driver failure is isolated from unrelated services": `kernel/driver_core.{c,h}` was a bounded lifecycle state machine plus 32-resource acquire/release core only, with no runtime isolation boundary. The new `ZEROOS_TEST_DRIVER_ISOLATION` probe (`kernel/driver_probe.c`, supervisor task; pure verdict helpers in `kernel/driver_probe_core.c`, host `driver-probe-test`, 17 checks, in `hardware-core-test`) owns a simulated serving driver as a worker task plus a `driver_core` instance. Fault injection stops the worker; the supervisor detects the stalled heartbeat (200-tick threshold at 100 Hz), transitions the instance SERVING -> FAILED, runs `driver_cleanup` (all 3 acquired resources released through the callback), restarts a fresh SERVING instance, and an independent witness task proves liveness (>= 8 beats) across the fault window. Ordered markers: `ZEROOS: driver0: serving heartbeat=` -> `fault injected.` -> `isolated resources_released=3 witness_advanced=N.` -> `restarted serving heartbeat=` -> `driver isolation probe complete isolated=1 restarted=1 witness_ok=1.`. Bounded: cooperative failure contract only (the worker exits on fatal fault; there is no task-kill API to force-terminate a wedged kernel task, and no MMIO/DMA fault containment is claimed). Gate: `tools/driver_guest_test.sh` (timeout-supervisor stop like the boot matrix; `tools/test_driver_guest_gate_fail_closed.py`, 16 tests); `make iso-driver-probe`; CI step `Guest driver isolation certification`.
- Stage 4 hardening clause "thermal/power state transitions are fault-tested": there was no thermal sensor, thermal-zone policy, or fault injection. `kernel/thermal_core.{c,h}` is now the pure zone policy (host `thermal-core-test`, 21 checks): NORMAL/WARNING/CRITICAL thresholds, incoherent-config rejection, fail-closed `-1` on uninitialised zones, and the fail-safe rule that an invalid sample forces CRITICAL. `kernel/thermal.{c,h}` owns zone0 (warn 70 C, critical 90 C), logs transitions, and on entering CRITICAL initiates a controlled ACPI S5 shutdown through `power_shutdown()` (once). No sensor driver feeds it in production, so production state stays NORMAL; the `ZEROOS_TEST_THERMAL_PROBE` task (`kernel/thermal_probe.c`) injects faults through the exact production path: WARNING (75 C) is handled with the system running (witness ticks advance), CRITICAL (95 C) drives storage quiesce + S5 plan + guest power-off. Ordered markers: `fault injection probe started.` -> `state warning temperature_mc=75000.` -> `warning handled state=1 ticks=N.` -> `state critical temperature_mc=95000.` -> `critical; initiating controlled shutdown.` -> `power: storage quiesced; issuing S5 write plan` -> `ACPI S5 power-off plan issued.` (log ends there). Gate: `tools/thermal_guest_test.sh` (boots WITHOUT the no-shutdown flag like the poweroff gate — QEMU exit 0 is the pass condition, a timeout is a hard failure; `tools/test_thermal_guest_gate_fail_closed.py`, 17 tests); `make iso-thermal-probe`; CI step `Guest thermal fault certification`. Bounded: no thermal sensor driver or AML thermal zone; injection is test-only.
- Wi-Fi (line 77) deliberately stays open: QEMU 8.2 `hw/net` contains no WLAN device model, so there is no adapter to test a driver against in the gate environment; `HARDWARE.md` still makes no Wi-Fi claim.
- Evidence: host `driver-probe-test` (17 checks) and `thermal-core-test` (21 checks) in `hardware-core-test` and the stage 4 cert, `stage4-hardware-cert` (both probes' markers, linked symbols, binaries), `docs/ZEROOS_MASTER/ZEROOS_10_STAGE_HARDENING.md` (Stage 4 now 7 of 8 ticked; ledger 67 of 93 items ticked, 26 open), `tools/completion_matrix.py` Kernel/Thermal areas carry the probe sources, host tests and implementation notes. `docs/ZEROOS_MASTER/HARDWARE.md` states the isolation and thermal bounds explicitly.
- Local only: native `make -o iso BUILD=build elf`, both probe-flavour `elf` builds, `hardware-core-test`, `stage4-hardware-cert`, `final_gap_audit` (17/17) and `make -o iso BUILD=build check` pass. Exact-head Build (including the new driver-isolation and thermal QEMU gates), Stage 1 and hardware runs remain pending; no hardware or Stage-10 claim is changed.

---
## 2026-12-23 — Stage 4 guest audio probe: AC97 playback DMA measured (candidate)

- Stage 4 hardening clause "audio path is measured before support is claimed": `audio_core_test` already verified the bounded int16 ring contract on the host, but no device path existed and `HARDWARE.md` left the audio engine explicitly unclaimed. A test-only probe now measures the real DMA path in the guest. `kernel/audio_probe_core.c` is the pure grading core (host `audio-probe-test`, 25 checks, in `hardware-core-test`): implied frames/second from PIT ticks at 100 Hz, signed permille rate error, pass/fail grading within 200 permille of the nominal 48000 Hz, and buffer-descriptor control-word encoding (fail-closed on out-of-range sample counts).
- `kernel/audio_ac97.c` gains the `ZEROOS_TEST_AUDIO_PROBE` task (compiled out of production; the production build is an empty translation unit): it attaches to the QEMU AC97 (PCI 8086:2415) via its I/O BARs, resets the codec, enables variable-rate audio and programs the 48000 Hz front-DAC rate, then fills eight physically contiguous stereo buffers with a known tone, links them as bus-master descriptors and starts playback. Completion is polled on the stream status (DCH halt + LVBCI last-valid-buffer interrupt status, no interrupt armed, no new lock — all state is task-local). Ordered markers: `ZEROOS: audio0: playback measured samples=131072 ticks=N rate=R nominal=48000 error_permillle=E civ=C.` -> `ZEROOS: audio0: guest audio probe complete rate=R.`; any failure path logs `ZEROOS: audio0: probe failed stage=...` instead. Bounded claim: QEMU AC97 playback DMA timing under the `none` audio backend only; capture, interrupts and any production audio device driver remain unclaimed, and the `audio_core` ring stays host-tested only.
- `make iso-audio-probe` builds the certification kernel with `-DZEROOS_TEST_AUDIO_PROBE` in its own `build-audioprobe` tree. `tools/audio_guest_test.sh` boots it with `-device ac97,audiodev=snd0 -audiodev none,id=snd0`, stops QEMU with the timeout supervisor like the boot matrix (124/137 + TERM marker required), and asserts the ordered evidence with nonzero samples/ticks/rate; `tools/test_audio_guest_gate_fail_closed.py` pins the gate and CI wiring with a fake qemu/timeout (missing marker / out-of-order / probe-failed / panic / early-exit / missing TERM marker / zero ticks all fail). The Build workflow runs it as the `Guest audio probe certification` step.
- Evidence: host `audio-probe-test` (25 checks, in `hardware-core-test` and the stage 4 cert), `stage4-hardware-cert` (probe markers, linked `audio_probe_*` symbols, `audio-probe-test`), `docs/ZEROOS_MASTER/ZEROOS_10_STAGE_HARDENING.md` (Stage 4 now 5 of 8 ticked; ledger 65 of 93 items ticked, 28 open), `tools/completion_matrix.py` Audio area now carries the probe sources/host test and its own implementation note. `docs/ZEROOS_MASTER/HARDWARE.md` keeps the production audio device driver explicitly unclaimed.
- Local only: native `make -o iso BUILD=build elf`, the probe-flavour `elf`, `hardware-core-test`, `stage4-hardware-cert`, `final_gap_audit` (17/17) and `make -o iso BUILD=build check` pass. Exact-head Build (including the new guest audio QEMU gate), Stage 1 and hardware runs remain pending; no hardware or Stage-10 claim is changed.

---
## 2026-12-23 — Stage 4 guest network probe: TCP/DNS/DHCP guest-tested (candidate)

- Stage 4 hardening clause "Ethernet/IP/TCP/DNS/DHCP paths are guest-tested": guest boot already covered rtl8139 attach, DHCP lease and ARP first hop, but there was no guest TCP or DNS end-to-end path (IPv4/UDP/ARP/DHCP-state/DNS-validator coverage was host-only). A test-only probe now closes that gap in the guest itself. `kernel/net_probe_core.c` is the pure wire core (host `net-probe-test`, 54 checks, in `hardware-core-test`): the `example.com` A/IN query builder (fail-closed on malformed names/short buffers), the Ethernet/IPv4/TCP SYN frame builder with correct IPv4 and TCP checksums, the DNS reply classifier over `dns_validate_message` (response bit + transaction-id match; malformed vs mismatched verdicts) and the TCP reply classifier (port-pair match, SYN-ACK/RST-ACK acceptance).
- `kernel/net_nic.c` gains the `ZEROOS_TEST_NET_PROBE` driver-task state machine (compiled out of production): after the lease and gateway ARP it resolves the resolver's own ARP entry, sends the DNS query to 10.0.2.3:53 via the existing `net_tx_udp` path, then a TCP SYN to closed port 9 on 10.0.2.2, claiming both replies in `net_handle_ipv4` before the socket bridge. Bounded retries (6 attempts, 4 s spacing, one stable DNS transaction id across retries, route-miss retries do not spend attempts), no new lock (runs in `net_task`, which owns the ARP cache and TX path). Ordered markers: `ZEROOS: net0: dhcp bound ...` -> `first hop ... resolved` -> `dns probe passed` -> `tcp probe passed ... reply=syn-ack|rst-ack` -> `guest network probe complete dns=1 tcp=1.`. Production TCP behaviour is unchanged (still validated then dropped; no Ring-3 TCP/DNS), so `NETWORKING.md` §5 limitations stand.
- `make iso-net-probe` builds the certification kernel with `-DZEROOS_TEST_NET_PROBE` in its own `build-netprobe` tree. `tools/net_guest_test.sh` boots it on QEMU's user network (`-netdev user` + rtl8139), stops QEMU with the timeout supervisor like the boot matrix (124/137 + TERM marker required), and asserts the ordered evidence; `tools/test_net_guest_gate_fail_closed.py` pins the gate and CI wiring with a fake qemu/timeout (missing marker / out-of-order / probe-failed / panic / early-exit / missing TERM marker all fail). The Build workflow runs it as the `Guest network probe certification` step.
- Evidence: host `net-probe-test` (54 checks, in `hardware-core-test` and the stage 4 cert), `stage4-hardware-cert` (probe markers, linked `net_probe_*` symbols, `net-probe-test`), `docs/ZEROOS_MASTER/ZEROOS_10_STAGE_HARDENING.md` (Stage 4 now 4 of 8 ticked; ledger 64 of 93 items ticked, 29 open), `tools/completion_matrix.py` Networking area now carries the probe sources/host test and its own implementation note. `docs/ZEROOS_MASTER/NETWORKING.md` §4.12 documents the probe contract.
- Local only: native `make -o iso BUILD=build elf`, the probe-flavour `elf`, `hardware-core-test`, `stage4-hardware-cert`, `final_gap_audit` (17/17) and `make -o iso BUILD=build check` pass. Exact-head Build (including the new guest network QEMU gate), Stage 1 and hardware runs remain pending; no hardware or Stage-10 claim is changed.

---

## 2026-12-22 — Stage 6 standalone recovery boot (candidate)

- Stage 6 hardening clause "recovery boots independently of the normal desktop": the GRUB menu now has a `ZEROOS recovery` entry (`grub/grub.cfg`) that passes `zeroos.recovery=1 zeroos.recovery.poweroff=1` on the Multiboot2 command line. `kernel/recovery_boot_core.c` is the pure, host-tested command-line parser (`recovery-boot-core-test`, 39 checks): whitespace-separated `zeroos.recovery=`, `zeroos.recovery.poweroff=` and `zeroos.recovery.repair=` tokens, strict `0`/`1` values, unknown/malformed tokens ignored, `poweroff`/`repair` without `recovery=1` cleared to the normal desktop boot (fail-closed), plus the recovery milestone literals and the fsck outcome table (clean / repaired / unrepairable; findings that were not repaired are never labelled clean).
- `kernel/recovery_boot.c` reads the Multiboot2 information block (tag type 1, bounded walk of the info stream while the boot identity map is still active) and records the request; `kernel/kernel.c` runs that parse immediately after the Multiboot2 handoff and, when recovery is requested, branches after `power_init()` **before** the entropy/ASLR/verification/SMP bring-up and before `scheduler_self_test()`. The recovery branch does its own minimal scheduler bring-up (`task_system_init`, `scheduler_init`, process/thread/IPC/shmem tables, timer hook, `recovery_boot_start`, scheduler start gate) and starts one kernel task. That task probes PCI/AHCI/NVMe, maps GPT and runs the standalone `zjfs_check()` on every ZEROOS-ZJFS partition, prints the ordered markers (`ZEROOS: boot mode: standalone recovery (desktop skipped).`, `ZEROOS: recovery boot started (standalone; desktop not started).`, `ZEROOS: recovery fsck clean|repaired|unrepairable:`, `ZEROOS: recovery boot complete.`) and optionally issues an ACPI S5 power-off. No scheduler probe chain, storage manager, network stack or desktop session starts.
- `make iso-recovery` builds the normal production kernel with `grub/grub-recovery.cfg` (defaults to the recovery entry; the shipped `grub.cfg` still defaults to the desktop entry). `tools/recovery_boot_test.sh` boots it in QEMU without `-no-shutdown` (the guest must power itself off; a timeout fails), verifies the image's baked GRUB config passes the recovery token, and asserts the ordered markers while rejecting any desktop bring-up milestone. The Build workflow runs it as the `Standalone recovery boot certification` step, and `tools/test_recovery_boot_gate_fail_closed.py` pins the gate with a fake qemu/timeout (timeout/error/missing marker/out-of-order/desktop-launch/panic/baked-config-missing all fail).
- Evidence: host `recovery-boot-core-test` (39 checks, in `check:` and the stage 6 cert), `stage6-security-update-recovery-cert` (recovery markers, linked symbols and `recovery-boot-core-test`), `docs/ZEROOS_MASTER/ZEROOS_10_STAGE_HARDENING.md` (Stage 6 now 11 of 11 ticked; ledger 63 of 93 items ticked, 30 open), `tools/completion_matrix.py` Recovery area now carries the recovery-boot sources/symbols/host test. `tools/boot_milestones.txt` gains `ZEROOS: boot mode: normal desktop.` for the desktop boot.
- Local only: native `make -o iso BUILD=build elf` and `make -o iso BUILD=build check` pass. Exact-head Build (including the new recovery QEMU gate), Stage 1 and hardware runs remain pending; no hardware or Stage-10 claim is changed.

---

## 2026-12-22 — Stage 6 address-space randomization (ASLR) landing (candidate)

- Stage 6 hardening clause "NX/W^X/ASLR/stack protections are enforced where supported": NX and ELF W^X were already enforced and CI-tested; ASLR is now implemented rather than listed as future work. `kernel/aslr_core.c` is the pure, host-tested placement core (bottom-up image-window base placement, top-down stack-span planning, page-aligned slots from one 64-bit draw, fail-closed on any region that cannot hold the object). `kernel/aslr.c` is the kernel glue: it draws entropy only from the kernel CSPRNG (`random_u64()`, never the fast PRNG), maps per-process user stack spans inside the stack window with zeroed RW/NX pages, biases ET_DYN images inside the image window, and arms only when `random_ready()`. `aslr_self_test()` runs on the boot path after `random_init()`, proves the core contract and that slot 0 reproduces the deterministic pre-ASLR layout (`ZEROOS_USER_STACK_PAGE`/`ZEROOS_USER_STACK_TOP` for a one-page span, the full 16-page span ending at the window top, image base `ZEROOS_USER_BASE`), and panics on failure.
- `kernel/user.h` splits the 2 MiB user window into an image window (`ZEROOS_USER_IMAGE_LIMIT = base + 0x1b0000`), an unmapped guard gap, and the stack window (`base + 0x1c0000 .. base + 0x200000`). Every user launcher (`kernel/user.c` init/service/manager, `kernel/session.c` 16-page span, `kernel/storage/storage.c` probe, `kernel/elf_dynload.c` probe, `kernel/exec.c` spawn) places its stack through `aslr_plan_stack()`/`aslr_map_stack()` and starts the thread at the planned top; `thread_create_user()` accepts any 16-byte aligned top inside the stack window; failure paths unmap the planned span through `aslr_unmap_stack()`. `kernel/elf.c` overloads ET_DYN images with an ASLR slide (`elf_collect()` gains the slide and the image type; a second pass rebases segments/entry/PHDR; an ET_DYN image that would cross the image limit is refused) while ET_EXEC images keep bias 0; `elf_unload_image()` takes the load result so an unload finds the randomized segments. `kernel/elf_dynload.c` slides the ET_DYN executable + shared-object pair as one image inside the image window, keeping both biases in relative order; slot 0 (`ZEROOS_DYN_LOAD_BASE`) gives slide 0, so the legacy layout is byte-identical when unarmed and `zeroos_dyn_plan_layout()` is untouched.
- Evidence: host `aslr-core-test` (compiles `tests/aslr_core_test.c` against `kernel/aslr_core.c`, 19,990 checks, in `check:` and the stage 6 cert); source-contract guard `tools/test_aslr_contract.py` (wired into the Build workflow and `make check` as `aslr-contract-test`); boot milestone `ZEROOS: address-space randomization self-test passed.` in `tools/boot_milestones.txt`, required as a linked symbol/milestone by `tools/stage6_security_update_recovery_cert.sh`; `tools/completion_matrix.py` Security area now carries the ASLR sources, linked symbols, reach and boot milestone; `docs/ZEROOS_MASTER/ZEROOS_10_STAGE_HARDENING.md` Stage 6 row ticked (62 of 93 items ticked, 31 open) and `docs/ZEROOS_MASTER/MEMORY.md` records ASLR as implemented.
- Local only: native `make -o iso BUILD=build elf` and `make -o iso BUILD=build check` pass, including `aslr-core-test`, `aslr-contract-test`, all ten stage certs and `final_gap_audit`. Exact-head Build, Stage 1, QEMU (three-boot milestone gate with the new address-space randomization milestone) and hardware runs remain pending; no hardware or Stage-10 claim is changed, and the only remaining Stage 6 clause open is standalone recovery boot.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone recovery-mode boot; physical desktop/input certification; Stage 2 IPC lifecycle. Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-21 — ZJFS fatal-fsck fail-closed and stage-cert evidence hardening (candidate)

- Audit D-58 (medium): `zjfs_check()` in `kernel/storage/zjfs.c` returned success whenever the scan completed, even when the report counted fatal findings (unrepairable structural damage), and a `repair=1` attempt cleared nothing while the next read-write mount proceeded on top of the damage. The scan now maps fatal findings onto `-SE_UCLEAN`, and a repair that leaves fatal findings keeps the sticky `ZJ_STATE_ERROR` flag set (persisted in the superblock) so the mount gate forces read-only; a repair with zero fatal findings still clears ERROR. Evidence: boot self-test `mg_fatal_fsck_case` in `kernel/storage/test_fs_malicious.c` (checksum-flip the root inode, assert `zjfs_check(dev,1) == -SE_UCLEAN`, fatal > 0, remount is read-only, restore), host mirror `tools/storage/malicious_images.py:case_fatal_fsck`, `tools/storage/zjfs.py` CLI `fsck --repair` sets `STATE_ERROR`, audit harness `audit_v17_zjfs_fuzz.c` case H now asserts fail-closed, source guard `tools/test_zjfs_fsck_fail_closed.py`, and `docs/ZEROOS_MASTER/ZJFS.md` §7.
- Audit D-04 (medium): stage certification gates proved a runtime property with a source-text grep, which a comment or unreachable code satisfied. `tools/cert_lib.sh:require_marker` now matches comment-stripped source (`tools/cert_strip_comments.py`), a new `require_compiled` helper requires the milestone literal to be present in the linked kernel/session image bytes, and stages 1–6 pair the boot milestones with that proof; the same milestones are asserted against captured guest serial output by `tools/boot_test.sh` (`tools/boot_milestones.txt`), the gate that actually executes kernel code. Guard `tools/test_cert_runtime_evidence.py` (wired into the Build workflow and `make check`).
- Audit D-59 (low): stages 6–10 joined `$repo_root/$build_dir` by hand, so an absolute `BUILD=` produced a doubled path and every stage failed to find its binaries when run directly. Stages 7–10 now source `tools/cert_lib.sh` and resolve the build tree with `cert_resolve_build`, matching stages 1–6. Verified by running every stage with an absolute build directory (`/tmp/absbuild`).
- Audit D-60 (low): stage 9 proved a linked NLP symbol with `grep -F " T $symbol"`, an unanchored substring match that also accepts a prefixed sibling. It now uses the anchored `require_symbols` helper (whole-symbol match on `nm -g --defined-only`), and the shared helper's anchoring is pinned by the guard.
- Audit D-61 (info): stages 6–8 accepted a raw source grep with no link-time proof, and stage 9's freshness gate compared the desktop test binary only against `userspace/desktop/src/*.c`. Stages 6–8 now require their enforcement points as linked symbols in the kernel ELF / desktop / compat binaries, and stage 9's `-nt` staleness loop also covers `userspace/desktop/include/zeroos/desktop/*.h` and `userspace/include/zeroos/*.h`. Guard `tools/test_stage_cert_evidence_strength.py`.
- Documentation: `docs/ZEROOS_MASTER/ZJFS.md` §7 states the fatal-fsck fail-closed contract and the ERROR-stays-set rule.
- Local only: native `make -o iso BUILD=build elf` and `make -o iso BUILD=build check` pass, all ten stage cert scripts pass against `build/` and against an absolute build directory, and the new guards plus the existing ZJFS/storage host suites pass. Exact-head Build, Stage 1, QEMU and hardware runs remain pending; no hardware or Stage-10 claim is changed.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop/input certification; Stage 2 IPC lifecycle. Audit D-58, D-04, D-59, D-60 and D-61 are fixed in code on this candidate pending CI. Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-21 — DHCP retry recovery and ZJFS credit bound (candidate)

- Audit D-34 (medium): `dhcp_client_tick()` in `kernel/dhcp_core.c` treats retry exhaustion as terminal only until a backoff deadline. Exhausted discovery/request sets `DHCP_FAILED` with `deadline = now + interval`; the next tick at or after the deadline restarts discovery through `dhcp_client_start()` and reports `DHCP_ACTION_DISCOVER`. Lease expiry and renew/rebind retries also keep a backoff deadline, so a host booted ahead of its DHCP server, or one that loses its link, recovers without a reboot. Host regression `tests/dhcp_client_test.c` (D-34 blocks) and source guard `tools/test_dhcp_recovery_contract.py` (wired into the Build workflow and `make check` as `dhcp-recovery-test`).
- Audit D-41 (medium): `zj_begin()` in `kernel/storage/zjfs.c` now refuses a reservation above `txn_max` with `-SE_NOSPC` before touching metadata (it previously committed and returned success, letting `zj_bdirty` abort the filesystem mid-operation). `zj_truncate_blocks()` derives its credits from `txn_max` and shrinks the chunk so a small journal commits in bounded transactions instead of aborting. Evidence: in-tree boot self-test `tf_credit_bounds` (journal 16 refuses an over-size create and stays fsck clean; journal 64 chunks a 100-block truncate with commits, no abort, fsck clean), boot milestone in `tools/boot_milestones.txt`, `tools/stage3_storage_cert.sh` marker, and source guard `tools/test_zjfs_credit_bound_contract.py`.
- Documentation: `docs/ZEROOS_MASTER/ZJFS.md` §5 and §6 state the hard credit bound and chunked truncate; `docs/ZEROOS_MASTER/NETWORKING.md` §4.9a states the retry/backoff/expiry recovery contract with its evidence row.
- Local only: native `make -o iso BUILD=build elf` and `make -o iso BUILD=build check` pass, as do the two new guards and the existing ZJFS/DHCP host tests. Exact-head Build, Stage 1, QEMU and storage-persistence runs remain pending; no hardware or Stage-10 claim is changed.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop/input certification; Stage 2 IPC lifecycle. Audit D-05, D-34, D-41 and D-40 are fixed in code (D-05 on main, D-34/D-41 on this candidate pending CI). Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-19 — SYS_WAIT timeout wrap-safety fix (candidate)

- Latest commit in the repository commit feed: `2a6b3cc84573605b0c3ea88c284513fb11e16a5e` (TLB shootdown wait-lock fix). Associated push workflows #50316196473 (Build) and #50316196395 (Stage 1) completed SUCCESS; duplicate associated runs #50316189363/#50316189239, #50316184442/#50316184316 and #50315988091/#50315988143 also completed SUCCESS. The integration did not expose per-step logs or a resolved main ref SHA, so no QEMU milestone count or release ISO digest is newly asserted.
- PR #81 merged as `b68275e75e2107484164be6966693e6e118b5df9`; its 256-entry PS/2 E0 scancode fix is integrated. Later commits include a terminal UTF-8 row-buffer fix and the TLB shootdown wait-lock fix; these do not establish physical hardware certification.
- Audit D-47 (PR #80 V8) identifies WAIT timeout values at/above 2^63 as immediately expiring because a signed conversion of an unsigned deadline delta is invalid after saturation. Candidate fix rejects values above INT64_MAX and measures elapsed unsigned ticks from a captured start tick, avoiding deadline overflow and signed casts.
- Candidate branch `fix/sys-wait-timeout-wrap-20261219` adds a source-contract regression and required Build workflow step. Exact-head CI, native build, QEMU/ISO and Stage 1 remain pending; no local execution is claimed.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop/input certification; Stage 2 IPC lifecycle; medium audit items D-34, D-41 and D-05. Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-18 — extended PS/2 scancode index bounds fix (candidate)

- Current main remains `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`; latest main Build #2247 (run 49205272746) and Stage 1 #668 (run 49205272659) passed on 2026-12-14. Build job steps confirm native build, reproducible release gate, kernel verification, QEMU boot test, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, production boot smoke, diagnostic retention and release publication all succeeded. No newer main push run was returned by the repository API at this review.
- Main branch metadata reports `protected=false` and required status checks disabled.
- PR #80's 2026-12-18 audit reports HIGH D-01: `scancode_feed()` forms extended-key indices as `0x80 | scancode` but `down_codes` had only 128 entries; E0 arrow/key events therefore index beyond the array (e.g. 0xC8). This is a reachable kernel input-path out-of-bounds write.
- Candidate branch `fix/input-scancode-extended-index-20261218` changes `SCANCODER_TABLE_SIZE` to 256, matching the full 8-bit index namespace, and adds regression assertions for E0 right-Super make/break at index 0xDC plus exact table capacity. This is candidate code only; no implementation/boot claim until exact-head checks pass.
- Open release/engineering blockers: physical G560/device matrix; 600-second/four-vCPU scheduler soak; physical power-loss/interrupted-write recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical display/input certification; Stage 2 IPC semantics; branch protection. PR #79 separately reports an unresolved TLB shootdown acknowledgement spin with interrupts disabled (D-02); PR #78 carries ACPI S5 and package/lifecycle work; PR #77 carries the UI stack. These remain candidate work, not main capabilities.
- Preserve the full Stage 0–10 product scope. No completion percentage increase. Require candidate source regressions, native build, clean `make check`, QEMU, storage persistence, production ISO/smoke and Stage 1 before merge; then repeat on post-merge main and verify release digest.

---

# ZEROOS Execution Roadmap

This file is the short execution bridge referenced by BLUEPRINT_VERIFICATION.md.
The detailed product plan remains in ZEROOS_MASTER_ROADMAP.md.

## Execution order

1. Scheduler certification: timer-only preemption, mixed cooperative/preemptive transitions, callee-saved register preservation, wait/sleep interaction, lifecycle/reaping, idle fallback.
2. Kernel memory hardening: allocator invariants, page metadata, mapping ownership, fault diagnostics, guard pages where practical.
3. Process/thread split: kernel task abstraction, process container, per-process address spaces, kernel/user stack separation.
4. User-mode transition: GDT/TSS design, ring-3 entry/return, syscall entry ABI, validation and fault containment.
5. ELF loader and init: executable validation, segment mapping, user stack, argc/argv, first user process.
6. Syscall layer: handles, memory, process/thread, time, synchronization, IPC, diagnostics.
7. VFS and storage: block-device contract, buffer/cache policy, filesystem abstraction, initial filesystem, mount lifecycle.
8. Driver model: device ownership, IRQ registration, DMA-safe interfaces, input, display, storage.
9. Networking: packet buffers, NIC abstraction, Ethernet/ARP/IP/UDP/TCP foundations, sockets.
10. Graphics/UI: framebuffer, compositor, windows, input routing, terminal, settings, file manager.
    Status: framebuffer display primitive (kernel) + `DISPLAY_PRESENT`
    pixel-mapping syscall + PS/2 keyboard/mouse input stack
    (IRQ1/IRQ12, scancode + mouse-packet decoders, INPUT_POLL/WAIT) +
    desktop platform core (compositor/window/input-router/search/
    settings/notify/a11y/i18n/watchdog modules) landed in Stage 5
    batch 1–3; the embedded session process (`userspace/session/`) now
    wires display service + compositor + input router to the live
    syscalls with boot certification; ZERO Bar and launcher cores
    (layout/click/focus, registry/query/launch), browser tab
    lifecycle, navigation controller and notification/search/settings
    surfaces are host-tested in Stage 5 batches 4–7; shell chrome
    rendering and app UI remain.  Batches 8–11 added the clipboard
    service, downloads manager, built-in search providers
    (commands/diagnostics), the measured performance centre, the
    terminal core (streaming escape parser, scrollback ring), the
    file manager (source-injected listings, path history,
    permission-gated ops) and the shell overview/expose grid model —
    all host-tested.
11. System services: package/update/recovery/diagnostics/observability/power management.
    Status: RFC 8439 ChaCha20-Poly1305 primitives (block, cipher, MAC,
    key generation, AEAD) landed in `kernel/crypto.c`, linked into the
    kernel and verified against the published RFC vectors plus
    tamper/wrong-key negatives (`make hardware-core-test`); AEAD vault,
    transactional update state machine (section-20 pipeline with
    rollback), snapshot manager, firewall policy engine and sandbox
    profiles are host-tested in Stage 5 batches 4–7.  Batches 8–10
    added AEAD update payload verification (version-as-AAD, tamper/
    replay/wrong-key negatives), the update<->snapshot production
    binding with the previously-unwired stage_apply/capture hooks
    restored fail-closed, and the privacy centre aggregation
    (sandbox/firewall/media/eco/clipboard counters -> documented
    risk ladder).  Directional firewall enforcement is bound to the IPv4/UDP
    packet-stack ingress and egress paths and host-tested; live device/service
    integration remains open. An interface-targeted kernel sandbox gate now
    blocks network ingress/egress unless the interface is explicitly allowed;
    per-process/service identity attribution remains open. TCP and ICMP ingress now consults directional
    firewall policy before the unsupported-transport drop; allowing either
    protocol does not claim transport support, and TCP checksum/connection
    handling plus ICMP delivery remain open. The
    IPv6 helper fails closed for unsupported next headers and IPv4-address-
    scoped rules; family-aware IPv6 rules and live IPv6 packet-path enforcement
    remain open.
12. Study Center and app framework.
    Status: flashcard/spaced-repetition scheduler and focus sessions
    host-tested (Stage 5); the PDF subset contract (page tree, Tj/TJ
    extraction, explicit -95 for filters/encryption) landed in batch
    9; the formula engine (bounded parser/evaluator), the
    OCR capability contract (argument validation, honest -95 with no
    engine linked), the Study notes notebook and the dictionary
    (injected source, case-insensitive lookup/suggestions) landed in
    batch 11; only the app framework UI follows.
14. Desktop app/ecosystem policy cores: media lawful-source gates,
    gaming profiles/cooperative yield, cloud-device offline-first sync,
    availability+lifecycle contract for terminal/file-manager.
    Status: media (default-deny origins, DRM refusal with no bypass
    path), gaming (profiles, remap, yield matrix), and cloud/device
    (pairing grants nothing, offline queue, per-bit permissions)
    host-tested in Stage 5 batch 10; transports and hardware bindings
    follow.
13. AI remains optional and isolated; no external development-agent bridge is part of ZEROOS.
    Note: the ZEROOS AI platform broker (permission grants, backend
    selection with remote downgrade, wipe-on-drain, dormant-until-
    submit) is already host-tested and follows this rule.
14. SMP/per-CPU scheduling, high-resolution timers, advanced memory management.
15. Release engineering: reproducible builds, compatibility matrix, recovery media, long-duration stress and performance certification.

## Definition of done

Every stage follows:
AUDIT -> DESIGN -> IMPLEMENT -> TEST -> STRESS -> MEASURE -> DOCUMENT -> INTEGRATE

No roadmap item is considered implemented merely because its architecture is documented.


## 10-stage execution bridge

Stages 0-5 are the existing production foundation. The next five stages are:

6. Security enforcement, packages, updates and recovery.
7. GPU acceleration, media, browser and native app foundation.
8. Windows compatibility, Android runtime foundation and gaming.
9. ZERO AI, automation, service lifecycle and performance engineering.
10. G560/hardware certification, long-duration stability and release.

The detailed authoritative definitions are in `ZEROOS_MASTER_ROADMAP.md`. The reusable agent prompt is `ZEROOS_MASTER_PROMPT_10_STAGE.md`.

All stage claims remain evidence-gated: detection != operational support, host-tested != hardware-supported, roadmap intent != implementation.


## 2026-11-16 verified implementation state

- Main `aaf0973` is QEMU/release validated: Build #1949 and Stage 1 #370 pass; 3/3 boots, 112/112 milestones each, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production smoke pass. Stable/versioned ISO pair is byte-identical at SHA-256 `4afd97c7b7b14d1f0fcb3d04a4f6c0a7bb70c54e4d8d1dff8f75e0f4c8d1d6a2`.
- PR #54 candidate `a48de5e` implements the exclusive process-reap claim through kernel-owned userspace, session and storage teardown. It passes Build #1966/#1967 and Stage 1 #387/#388, including 3/3 QEMU boots with 113/113 milestones, SMP4, NX-disabled, failed-IPI, storage persistence and production smoke. It is committed but remains unmerged.
- Regression coverage: 16 source-contract tests in `tools/test_process_child_reap_claim.py`; the CI regression step passed on the final candidate.
- Next execution: integrate the fully validated candidate after review; 600-second/four-vCPU scheduler soak; physical G560 and device matrix; physical power-loss recovery; ACPI S5; standalone disk installer; physical desktop display/input.
- Browser/media/AI/compatibility remain lower priority. QEMU results do not certify physical hardware. Overall completion estimate remains ~43%; docs and CI are not feature completion.

## 2026-12-07 execution checkpoint

- Stage 1 certification contract PR #71 merged as `a90f875`. Exact PR-head Build #2209 and Stage 1 #630 passed; coverage now verifies required scheduler serial markers, linked ELF symbol definitions, and the real `scheduler_sleep_ticks` name. This is test/certification hardening, not a scheduler feature completion or runtime change.
- Pre-merge main `f2c2c02` passed Build #2170 and Stage 1 #591, including QEMU, storage persistence and production release checks. The new merge head Build #2210 was queued; post-merge boot and release freshness remain open until exact-head Build + Stage 1 complete.
- Continue execution in priority order: exact-main build/boot/release freshness; 600-second/four-vCPU scheduler soak; physical G560 and device matrix; interrupted-write recovery; ACPI S5; installer/recovery; physical desktop input/display; Stage 2 pipe semantics; then browser/media/AI/compatibility. No roadmap or product requirements are dropped, and no completion estimate is raised for CI-only work.

## 2026-12-08 evidence-based execution checkpoint

**Boot/release gate:** exact current main Build #2211 and Stage 1 #632 passed on `1a947f8343055f2578470c3103924e66d5f20757`. QEMU passed 3/3 with 122/122 milestones per boot; SMP/NX-off/failed-IPI/scheduler diagnostics, AHCI/NVMe persistence, production ISO/smoke, and stable release SHA comparison passed. The latest boot-tested release SHA-256 is `8e44b7d30dd33a994bfac2190f471bf78bc6b13a298bf23c5251ce9c55a8de5d`.

Next in priority order: (1) enforce branch protection and Build + Stage 1 required checks; (2) run/retain the 600-second four-vCPU scheduler soak; (3) physical G560 and device matrix; (4) interrupted-write/power-loss recovery, ACPI S5 and installer/recovery; (5) physical desktop display/input; (6) close the Stage 2 pipe semantics review using targeted current-main regression and concurrency/wakeup evidence; only then accelerate browser/media/AI/compatibility.

No Stage 0–10 requirement is removed or declared complete from documentation or CI alone. QEMU certification is not physical hardware certification. No completion percentage increase.


## 2026-12-09 execution checkpoint

- Latest main `c8539cb` exact-head Build #2215 and Stage 1 #636 passed. Build #2215 confirms native build/reproducible checks, QEMU 3/3 reaching all required milestones, scheduler fault checks, AHCI/NVMe two-boot persistence, production ISO/desktop-network smoke, and stable release ISO byte comparison. Verified stable image SHA-256: `7441b018389f14237a32e6b86574e1cc9066a70570bb8834509d23f99ce0497b` (12,392,448 bytes).
- This is CI/QEMU and release evidence, not physical hardware validation. No implementation percentage increase.
- Execution order unchanged: enforce required checks; 600-second/four-vCPU scheduler soak; physical G560 and device matrix; interrupted-write/power-loss recovery; ACPI S5; installer/recovery; physical desktop display/input; Stage 2 pipe current-main regression and close/wakeup review; then browser/media/AI/compatibility.
- Local code/test execution could not be performed because DNS could not resolve `github.com`. Do not mark a new runtime fix as implemented; retry from a network-enabled checkout and run targeted test, clean `make check`, QEMU and Stage 1 on the exact candidate.
