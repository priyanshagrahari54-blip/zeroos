
## 2026-12-17 — PERF/INFO audit post-fix pass: fourteen fixed, thirteen re-verified (candidate)

- Scope: the remaining V18 ledger entries — PERF D-13 and INFO D-07, D-10, D-11, D-14, D-17, D-22, D-24, D-25, D-28, D-29, D-33, D-36, D-37, D-38, D-39, D-40, D-44, D-47, D-48, D-49, D-50, D-54, D-55, D-56, D-57, D-61 — re-verified against current code after the HIGH, MEDIUM and LOW passes. **Fixed here:** D-13 (fs_mmap length/EOF wrap-safe checks); D-17 (`vmm_map_page` unwinds newly created empty tables); D-22 (TLB unregister no longer refused by unrelated requests; AP fail path retries before parking); D-24/D-55 (dead duplicated branches collapsed); D-25 (nvme_admin claims completions under the queue lock by cid); D-28 (MSI delivery round-robins across online CPUs); D-29 (audio_ring SPSC contract documented); D-33 (ramdisk_create frees all pages on registration failure); D-36 (desktop session logs and retries transient input-wait errors instead of dying); D-38 (url `reject_reason` cleared to a new `ZD_URL_R_NONE` on success); D-39 (cert `require_binary` refuses stale binaries tree-wide); D-54 (`net_tcp_input`/`net_tcp_timeout` return contracts documented, including `-2`); D-56 (shmem revoke returns the revoked count); D-57 (shmem_grant subset-or-EPERM). **Verified already fixed:** D-07, D-10 (contract documented at the function), D-11, D-14 (32-bit movs zero-extend), D-37 (RNG xid), D-40, D-44 (width saturates), D-47 (subsumed by D-03), D-48 (512-byte floor + 64-bit count compare, host-tested), D-49 (two-pass preflight revoke), D-50 (stray backtick file long deleted), D-61 (stages 6–8 link-time symbol proof; stage9 header freshness). The V7/V8 "D-13 string compare loops" PERF label matches no report section; the canonical D-13 fs_mmap wrap is what was fixed, and `kstrneq`'s bounded byte loop is intentional.
- Guard: `tools/test_info_audit_regressions.py` (27 tests, CI pre-install step, mirroring the HIGH/MEDIUM/LOW guards). Re-signing recorded in `MASTER_INDEX.md`; the full 61-item V18 ledger is now re-signed. Stage ledger unchanged (74 of 93, 19 open — audit findings are not stage-gate items, and no hardware claim is asserted).

## 2026-12-17 — LOW audit post-fix pass: eleven fixed, twelve re-verified, one documented (candidate)

- Scope: the 25 LOW entries of the V8/V14/V18 audit ledgers (D-06, D-08, D-09, D-12, D-15, D-16, D-18, D-19, D-20, D-21, D-23, D-26, D-27, D-30, D-31, D-32, D-35, D-42, D-43, D-45, D-46, D-52, D-53, D-59, D-60), re-verified against current code after the HIGH and MEDIUM passes. **Fixed here:** D-08 (stale TLB shootdown IPIs are benign no-ops instead of panics; wait budget 1M -> 100M PAUSE spins, poison-on-timeout preserved); D-12 (IST stack guard words are verified at bring-up and read on the fatal-exception path); D-15 (`zandroid_pause_app` releases resident accounting, ending the PAUSED -> start double-count); D-16 (`zj_rec_fill` clamps copies to `rec_len`); D-19 (boot GDT64 data descriptor L-bit cleared, `0x00cf92...`); D-20 (exec stack scan rejects unterminated strings before the +1 length step); D-23 (IOAPIC entry masked before destination change); D-26 (ramdisk peek/poke wrap-safe range checks); D-30 (`vfs_unmount` refuses while inodes are held, before freeing anything); D-31 (rename depth exhaustion is `-SE_INVAL`, not silent); D-52 (stage6 cert requires the live `net_fw_decide` path). **Verified already fixed:** D-06, D-09, D-18, D-21/D-43, D-27, D-35, D-42, D-45, D-46, D-53 (file is now the live soak harness), D-59 (stages 6-10 resolve builds via `cert_lib.sh`; absolute-path behavior re-proven), D-60. **D-32** remains a deliberate, now-commented `want_parent` simplification.
- Guard: `tools/test_low_audit_regressions.py` (24 tests, CI pre-install step, mirroring the HIGH/MEDIUM guards). Re-signing recorded in `MASTER_INDEX.md`; PERF/INFO entries unchanged; stage ledger unchanged (74 of 93, 19 open — audit findings are not stage-gate items, and no hardware claim is asserted).

## 2026-12-17 — MEDIUM audit post-fix pass: D-51 fixed, D-04 completed, five re-verified (candidate)

- Scope: the seven MEDIUM entries of the V18 audit ledger (`61 = 2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 26 INFO`), re-verified against current code after the HIGH D-01/D-02 pass. Verdicts: **D-03 verified fixed** — SYS_WAIT rejects timeouts above the signed half-range with EINVAL, captures one start tick, and expires on unsigned elapsed ticks (`kernel/syscall.c`, `kernel/deadline.h`, host `deadline-test`). **D-05 verified fixed** — `za_valid_package_name` enforces a dot-separated identifier grammar at APK install and lookup, so path separators and `..` segments never reach the data-path splice (`userspace/compat/src/android.c`). **D-34 verified fixed** — DHCP `FAILED` arms a backoff deadline and the tick state machine restarts discovery (`DHCP_ACTION_DISCOVER`) instead of absorbing (`kernel/dhcp_core.c`, host `dhcp_client_test`). **D-41 verified fixed** — `zj_begin` refuses `credits > txn_max` with `-SE_NOSPC` before committing or touching metadata (`kernel/storage/zjfs.c`). **D-58 verified fixed** — `zjfs_check` sets sticky `ZJ_STATE_ERROR` on unrepairable fatal findings and returns `-SE_UCLEAN` when `fatal > 0` (boot self-test `mg_fatal_fsck_case`, `tools/test_zjfs_fsck_fail_closed.py`). **D-51 was still open and is fixed here** — `net_fw_check_ipv6` copied `rule->dir` into `flow.dir` inside the match loop, vacating the direction guard so OUT-only ALLOW rules authorized inbound IPv6; the copy is removed and `tests/net_stack_test.c` gained a regression block (proven to abort on the pre-fix code, pass after). **D-04 completed here** — the cert evidence layers (comment-stripped source markers, linked-artifact bytes, anchored symbols, captured-serial runtime markers) were in place except the documented `require_runtime_marker` helper, now implemented fail-closed in `tools/cert_lib.sh`.
- Guard: `tools/test_medium_audit_regressions.py` (9 tests, CI pre-install step, mirroring the HIGH guard). Re-signing recorded in `MASTER_INDEX.md`; LOW/PERF/INFO entries unchanged; stage ledger unchanged (74 of 93, 19 open — audit findings are not stage-gate items, and no hardware claim is asserted).

---
## 2026-12-17 — G560 measurement producer landed (candidate; hardware items still open)

- The physical-G560 evidence path had a structural gap: `tools/g560_benchmark.py` validates a strict schema-v1 measurements document and `tools/g560_hardware_report.py` inventories a machine, but nothing could produce a complete measurement report from a real run. That producer now exists. `make iso-g560-measure` builds a certification kernel with the `ZEROOS_TEST_G560_MEASURE_PROBE` guest task (`kernel/g560_measure_probe.c`), which measures boot-to-session-launch (timer epoch to the `session_start()` stamp recorded in `kernel/session.c`), idle and settled-desktop managed-page counts, and a 60-sample idle thermal gauge over zone 0, printing raw counts over serial and powering off. `tools/g560_collect.py` parses that log, cross-checks its arithmetic (used + free == total, exactly one of each marker, no probe failure/timeout), merges the hardware inventory (PCI-derived presence and identity facts; DMI vendor/product contradictions refused) with operator-attested fields, hashes the five raw evidence artifacts (boot-log measurements must re-parse identically; device-inventory artifact must match the inventory file byte-for-byte), binds commit/tree/kernel-ELF/ISO hashes, and writes the report only after `validate_measurement_file` accepts it. Every missing, conflicting, gapped or incoherent input refuses with exit 2 and no report retained; collector-owned fields (boot time, whole-system memory, idle CPU temperature) are rejected when the operator supplies them. Whether a run passes targets remains `g560_benchmark.py`'s call (`TARGETS_PASS_NOT_CERTIFIED` / `TARGETS_FAIL`), never the collector's.
- Evidence discipline: the thermal gauge (`kernel/g560_measure_core.c`) counts a sample only when zone 0 holds a genuine reading (`temp_mc != 0`); no production sensor feed calls `thermal_report()` yet, so current kernels report gaps and the collector refuses that data — by design. The CI guest gate (`tools/g560_guest_test.sh`) proves probe execution and printed-arithmetic coherence in QEMU; it is not hardware evidence. Fail-closed coverage: `tools/test_g560_collect_fail_closed.py` (15 tests, CI pre-install step), `tests/g560_measure_core_test.c` in `hardware-core-test`, and the guest certification step. No ledger items ticked: the 19 hardware-gated entries remain open until a physical G560 run produces accepted evidence. Ledger unchanged: 74 of 93, 19 open.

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

## 2026-12-03 — PR #66 candidate and merge / release gate

| Gate | Commit / run | Result |
|---|---|---|
| PR #66 exact-head Build | `6a51b0c` / #2125 [46803353346] | PASS |
| PR #66 source regression | Build #2125 | PASS |
| PR #66 QEMU | Build #2125 | 3/3; 121/121 milestones each |
| SMP4 / NX-off / failed-IPI / scheduler diagnostics | Build #2125 | PASS |
| AHCI/NVMe persistence / production ISO / desktop-network smoke | Build #2125 | PASS |
| PR #66 Stage 1 | #546 [46803353299] | PASS |
| PR #66 merge | `d95c2f2` | Merged |
| Post-merge main Build | #2136 [47025610353] | In progress at latest check |
| Post-merge main Stage 1 | #557 [47025610384] | In progress at latest check |
| New stable ISO / digest | `d95c2f2` | Pending post-merge Build |

Build #2125's PR event skipped release publication. The current main release remains the prior `e906f6a` image until the post-merge Build publishes and verifies a fresh production ISO.

## 2026-12-02 — docs PR merged; partition API guard candidate

| Gate | Revision / run | Evidence |
|---|---|---|
| PR #65 docs | `c909890` / Build #2111 | PASS |
| PR #65 docs | Stage 1 #532 | PASS |
| Main code | `e906f6a` / Build #2104 | PASS; QEMU 3/3 × 120/120; storage persistence and production smoke |
| Main code | Stage 1 #525 | PASS |
| Main docs merge | `b6b9857` / Build #2113 | In progress at first 2026-12-02 check |
| Main docs merge | Stage 1 #534 | In progress at first 2026-12-02 check |
| Partition API candidate | `fix/storage-partition-api-guards-20261202` | Source, guest GPT regression, milestone added; Build/QEMU not yet run |

Candidate change is intentionally narrow: `block_add_partition()` now clears optional output before validation and rejects null type/unique GUIDs before allocating a block-device slot or copying bytes. The test submits each null GUID variant with a sentinel output pointer and requires `-SE_INVAL` plus a cleared output. CI also checks guard order and milestone wiring.

The stable release at this checkpoint is the `e906f6a` image, not the unvalidated partition candidate. No physical-device or interrupted-power certification is inferred from QEMU.

## 2026-12-01 — PR #64 merged; post-merge main Build and release verified

| Gate | Run / head | Result |
|---|---|---|
| Main base Build / Stage 1 | #2097 [46566442460] / #518 [46566442247], `2f7f9e0` | PASS |
| Main base QEMU | Build #2097 | 3/3; 119/119 milestones per boot |
| Main base stable/versioned ISO | `zeroos-2f7f9e0.iso` + `zeroos.iso` | 12,388,352 bytes each; SHA-256 `1e16b5331f37ccfa5c9884e01f093b1c6f2f2f2c9c00a0fd704e56f824059491` |
| PR #64 exact-head source regression | Build #2103 [46570932872], `d8b24b5` | PASS |
| Native x86-64 / clean `make check` / kernel verification | Build #2103 | PASS |
| PR #64 QEMU | Build #2103 | 3/3; 120/120 milestones per boot |
| SMP4 / NX-off / failed-IPI / scheduler diagnostics | Build #2103 | PASS |
| AHCI/NVMe two-boot persistence | Build #2103 | PASS |
| Production ISO / desktop-network smoke | Build #2103 | PASS |
| PR #64 Stage 1 | #524 [46570932810] | PASS |
| PR #64 merge | `e906f6a` | Merged |
| Post-merge main Stage 1 | #525 [46572760667], `e906f6a` | PASS |
| Post-merge main Build/QEMU | #2104 [46572760662], `e906f6a` | PASS; QEMU 3/3 × 120/120 |
| Post-merge Stage 1 | #525 [46572760667], `e906f6a` | PASS |
| SMP4 / NX-off / failed-IPI / scheduler diagnostics | Build #2104 | PASS |
| AHCI/NVMe two-boot persistence | Build #2104 | PASS |
| Production ISO / desktop-network smoke | Build #2104 | PASS |
| New stable/versioned ISO | `zeroos-e906f6a.iso` + `zeroos.iso` | 12,392,448 bytes each; SHA-256 `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8` |

- The PR Build #2103 job completed successfully; its QEMU log explicitly reports three boots with all 120 required milestones per boot. The source regression checks that the invalid-priority guard precedes priority-indexed merge and queue helpers. The runtime regression mutates a valid request's priority to `0xff`, requires `-SE_INVAL`, verifies `invalid_priorities` increments, and checks the queue is drained.
- Build #2103 emitted the non-fatal warning that optional `pycdlib` was not installed; required ISO 9660/El Torito and QEMU boot gates passed.
- Build #2104's QEMU log reports three successful boots with all 120 required milestones per boot; the release step byte-compared the downloaded stable alias with the boot-tested production ISO and reported the matching SHA-256 above.
- Main is not branch-protected (`protected=false`; required status checks off). Physical hardware, power-loss, ACPI S5, scheduler soak, installer, physical desktop and PR #6 pipe review remain open. No completion estimate increase.

---

## 2026-12-01 — block-priority bounds candidate passed

| Gate | Run / head | Result |
|---|---|---|
| Main Build / Stage 1 | #2097 [46566442460] / #518 [46566442247], `2f7f9e0` | PASS |
| Main QEMU | Build #2097 | 3/3; 119/119 milestones per boot |
| Main stable/versioned ISO | `zeroos-2f7f9e0.iso` + `zeroos.iso` | 12,388,352 bytes each; SHA-256 `1e16b5331f37ccfa5c9884e01f093b1c6f2f2f2c9c00a0fd704e56f824059491` |
| Candidate source regression | Build #2101 [46569567173], head `2a4119e` | PASS |
| Native x86-64 / `make check` | Build #2101 | PASS |
| Block-op host test | Build #2101 | 9 checks, 0 failures |
| Candidate QEMU | Build #2101 | 3/3; 120/120 milestones per boot |
| SMP4 / NX-off / failed-IPI / scheduler diagnostics | Build #2101 | PASS |
| AHCI/NVMe two-boot persistence | Build #2101 | PASS |
| Production ISO / desktop-network smoke | Build #2101 | PASS |
| Candidate Stage 1 | #522 [46569567172], head `2a4119e` | PASS |
| PR release publication | PR event | Skipped by policy |
| New docs-head Build / Stage 1 | Follow-up docs commit | PENDING |

- Code commit `b36c7e1` also passed push Build #2099 [46569456409] and Stage 1 #520 [46569456325].
- Build #2101's serial log records all 120 required milestones on each of three boots, including the new invalid-priority rejection milestone.
- The currently published main release remains the verified `2f7f9e0` pair; candidate PR workflow did not publish a release.
- This docs-only commit creates a new PR head. Require fresh exact-head Build/QEMU and Stage 1 before merge, then fresh post-merge main validation and ISO digest verification.
- Main branch protection is disabled (`protected=false`; required status checks off). Remaining physical-hardware, power-loss, ACPI S5, scheduler-soak, installer, physical desktop and Stage 2 gates remain open. No completion estimate increase.


---

## 2026-11-30 — PR #61 merged; exact candidate validation passed; post-merge main pending

| Gate | Run / commit | Result |
|---|---|---|
| PCI BAR source-contract regression | Build #2070 [46223270799], PR head 2f91cf4 | PASS |
| Native x86-64 build | Build #2070 | PASS |
| Reproducible make check, including PCI host vectors | Build #2070 | PASS |
| Kernel image and ISO verification | Build #2070 | PASS; optional pycdlib cross-check skipped |
| QEMU boot | Build #2070 | 3/3; 118/118 milestones per boot |
| SMP4 / NX-disabled / failed-IPI | Build #2070 | PASS |
| Scheduler panic diagnostics | Build #2070 | PASS |
| AHCI/NVMe two-boot persistence | Build #2070 | PASS |
| Production ISO and desktop/network smoke | Build #2070 | PASS |
| Stage 1 Scheduler | #491 [46223270783] | PASS |
| Post-merge main Build/QEMU on 8ffacae | Not yet verified | PENDING |
| Post-merge Stage 1 on 8ffacae | Not yet verified | PENDING |
| New stable/versioned release and SHA-256 | Not yet verified | PENDING |

- PR #61 merged by squash as 8ffacae4eb40df4412cc9c1f113b66c935797bca after exact PR-head Build #2070 and Stage 1 #491 passed. The QEMU log explicitly records three successful boots with 118/118 milestones each.
- Candidate Build #2070 did not publish a GitHub release because it was a PR workflow. The current verified release remains the pre-merge zeroos-dd0084b.iso / zeroos.iso pair (12,388,352 bytes; SHA-256 c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181).
- The preceding main base dd0084b passed Build #2063 and Stage 1 #484; those results do not replace post-merge validation for 8ffacae.
- Non-blocking warnings: pycdlib was unavailable for the optional independent ISO cross-check; required ISO 9660/El Torito checks passed. Checkout cleanup reported a missing .gitmodules URL for .claude/worktrees/hardening-mem-safety; the Build conclusion remained SUCCESS.
- Do not mark the new main release current until fresh main Build/QEMU, Stage 1, production ISO, and stable/versioned asset byte/checksum verification complete.

---

## 2026-11-29 — PR #61 exact code Build/QEMU/storage/production passed

| Gate | Run / commit | Result |
|---|---|---|
| PCI BAR source-contract regression | Build #2066 [46222467702], `3936afdc` | PASS |
| Native x86-64 build | Build #2066 | PASS |
| Reproducible `make check`, including PCI host test | Build #2066 | PASS |
| Kernel image verification | Build #2066 | PASS |
| QEMU boot certification | Build #2066 | 3/3 × 118/118 |
| SMP4 | Build #2066 | PASS |
| NX-disabled boot | Build #2066 | PASS |
| Failed-IPI recovery | Build #2066 | PASS |
| Scheduler panic-diagnostics | Build #2066 | PASS |
| AHCI/NVMe two-boot persistence | Build #2066 | PASS |
| Production ISO build | Build #2066 | PASS |
| Production desktop/network smoke | Build #2066 | PASS |
| Stage 1 Scheduler | #486 [46222456166] / #487 [46222467703] | PASS |

- Code commit `3936afdc8b6f23f4a3360a361f62b3f43b53f249` is fully validated by PR Build #2066. The PR workflow skipped release publication by design; do not claim a release asset for this candidate.
- Docs commit `561a1ce709f12ece2dfadd008ac471a3da76035d`: Stage 1 #488/#489 passed. Build #2068 [46222955254] passed source checks, tool install and native build and was running `make check` at this update. This refresh changes the docs again, so require the new exact-head Build and Stage 1 before merge.
- Build #2066 post-job cleanup emitted a non-fatal missing submodule URL warning for `.claude/worktrees/hardening-mem-safety`; the Build conclusion remained SUCCESS. Optional ISO verifier warning remains; required ISO 9660/El Torito checks passed.
- Main base `dd0084b` is separately release-verified by Build #2063 and Stage 1 #484. Stable ISO SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`.
- Physical hardware, power-loss, ACPI S5, standalone installer/recovery and physical desktop input/display remain uncertified.

---

## 2026-11-29 — PR #61 candidate validation checkpoint

| Gate | Run / commit | Result |
|---|---|---|
| Source PCI BAR span + decode contract | Build #2066 [46222467702], `3936afdc` | PASS |
| Native x86-64 build | Build #2066 | PASS |
| Reproducible `make check` including PCI host test | Build #2066 | PASS |
| Kernel image verification | Build #2066 | PASS |
| Stage 1 Scheduler | #486 [46222456166], #487 [46222467703] | PASS |
| QEMU 3-boot milestone gate | Build #2066 | IN PROGRESS at snapshot |
| SMP4 / NX-disabled / failed-IPI | Build #2066 | Pending Boot test |
| Scheduler panic diagnostics | Build #2066 | Pending |
| AHCI/NVMe two-boot persistence | Build #2066 | Pending |
| Production ISO / desktop-network smoke | Build #2066 | Pending |
| Stable release publication | Build #2066 | Pending |

- Main base `dd0084bc41dd17aef4709663a312970942ceb162` is already release-verified by Build #2063 [46221448261] and Stage 1 #484 [46221448273]. Main QEMU: 3/3 × 118/118; stable/versioned ISO SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`.
- Candidate PR #61 code commit `3936afdc8b6f23f4a3360a361f62b3f43b53f249` has source regression, native build, `make check`, kernel verification and Stage 1 passing. The QEMU Boot test is not complete in this snapshot; no candidate boot/storage/release acceptance is claimed.
- Branch-protection state is unverified (HTTP 403 from the integration). Physical hardware, power-loss, ACPI S5, standalone installer and physical desktop I/O remain separate certifications.

---

## 2026-11-29 — main PCI MMIO fix boot/release verified; BAR sizing candidate pending

- Main Build #2063 [run 46221448261] on `dd0084bc41dd17aef4709663a312970942ceb162`: SUCCESS. Source regressions, native x86-64 build, reproducible `make check`, kernel image/ISO checks, QEMU boot, scheduler fault diagnostics, storage persistence, production ISO/smoke, artifact retention and GitHub release publication all completed successfully.
- Exact QEMU log: iterations 1, 2 and 3 each report all 118 required milestones with no failure markers; aggregate `boot_test: PASS - 3/3 boots reached every milestone`. SMP4, NX-disabled and failed-IPI recovery steps passed.
- Storage persistence certification (q35 AHCI + NVMe, two boots) passed. Production boot smoke and desktop/network smoke passed. Stage 1 Scheduler #484 [run 46221448273] passed on the same main SHA.
- Stable/versioned release assets `zeroos-dd0084b.iso` and `zeroos.iso` are each 12,388,352 bytes with identical SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`. Required ISO 9660/El Torito checks passed; one optional verifier warning remains.
- Candidate branch `fix/pci-bar-type-decode-20261129`: type-aware PCI memory BAR sizing; reject reserved type 11 and 64-bit BAR lacking an upper slot; probe both 64-bit dwords before reading either mask; decode below-1-MiB type 01 with a 20-bit address mask; reject non-power-of-two, misaligned, and overflowing spans. `tests/pci_bar_test.c` adds host cases and `tools/test_pci_bar_mapping.py` enforces production probe ordering. Exact candidate Build/QEMU/Stage 1 are pending.
- Branch-protection endpoint is inaccessible (HTTP 403); protection state is unverified, not asserted disabled.
- Still open: 600-second/four-vCPU soak; physical G560/device/power-loss certification; ACPI S5; standalone installer/recovery; physical desktop input/display; PR #6 pipe semantics. No completion-percentage increase.

---

## 2026-11-29 — main Build/QEMU/release verified; PCI BAR mapping candidate pending

- Main Build #2058 [46099287994] on merge commit `9b14e08` and Build #2059 [46099433717] on docs HEAD `1902c10` completed SUCCESS.
- Exact Build #2059 log: `make check` passed; Multiboot2 kernel verification passed; QEMU boot iterations 1, 2 and 3 each report all 118 milestones and no failure markers; aggregate reports `boot_test: PASS - 3/3 boots reached every milestone`.
- Build #2059 also completed SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Release log reports stable ISO matches the boot-tested production ISO at SHA-256 `6535d989211d8cd4840b658b1d26d95daaa5b3c7f8298358e336ad95c6d2383a`.
- Release API confirms `zeroos-1902c10.iso` and `zeroos.iso` are 12,388,352 bytes and have the same SHA-256. Legacy BIOS El Torito live image; no standalone installer. Optional pycdlib cross-check skipped; required ISO checks passed.
- Stage 1 Scheduler #479 [46099287963] passed on code merge `9b14e08`. No later docs-head Stage 1 pass is claimed.
- Candidate PCI change: `pci_bar_mapping_span()` rejects BAR base+size overflow and page-rounded physical-span overflow; `pci_bar_window_advance()` reserves mapped pages plus a guard page and rejects exhausted/out-of-window cursors. Host test `tests/pci_bar_test.c` is wired into `make check`; `tools/test_pci_bar_mapping.py` checks production wiring before tool installation. Exact candidate CI is pending.
- Branch-protection endpoint returned 403; repository rulesets query returned `[]`. Protection state is unverified through this integration.
- Still open: 600-second/four-vCPU soak; physical G560/device/power-loss certification; ACPI S5; standalone installer/recovery; physical desktop input/display; PR #6 pipe semantics. No completion-percentage increase.

---

## 2026-11-28 — PR #59 merged; post-merge main gate pending

- Exact candidate PR Build #2057 [45930038783] passed source regressions, native x86-64 build, reproducible `make check`, kernel/ISO verification, QEMU 3/3 × 118/118, SMP4, NX-off, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe persistence and production ISO/smoke. Build #2056 [45930033962] also passed on the same PR head.
- Stage 1 #478 [45930038835] and #477 [45930033854] passed. PR #59 merged as `9b14e082df769a8225666a152affb4829c48894f`.
- Post-merge main Build #2058 [46099287994] and Stage 1 #479 [46099287963] were in progress at this snapshot. Stable ISO still targets `04732d7`; new release publication awaits post-merge checks.
- Main branch metadata reports unprotected; the integration cannot access the protection endpoint. Enable required Build and Stage 1 checks in repository Settings.
- Preserve all Stage 0–10 requirements. No completion increase from CI/docs.

---

## 2026-11-27 status refresh — exact-head Stage 1 pass; Build pending

| Gate | Run / head | Result |
|---|---|---|
| Source regressions | Build #2054 / #2055, `e826ec4` | PASS |
| Native x86-64 kernel build | #2054 / #2055 | PASS |
| Kernel image verification | #2054 / #2055 | PASS |
| Reproducible `make check` | #2054 / #2055 | IN PROGRESS |
| Stage 1 Scheduler | #475 [45929891423] / #476 [45929899172] | PASS |
| QEMU / SMP4 / NX-off / failed-IPI | #2054 / #2055 | Not run yet |
| Storage persistence / production ISO / smoke | #2054 / #2055 | Pending QEMU |

Both Build jobs are at the reproducible release gate. Their exact-head source regressions and native build have passed; no QEMU or release acceptance is inferred.

## 2026-11-27 — PR #59 boot diagnostic: synthetic duplicate-completion request leaked

| Gate | Evidence | Result |
|---|---|---|
| Main Build #2023 / Stage 1 #444 | 45318242398 / 45318242427, head ccf9399 | PASS |
| Main QEMU | Build #2023 | 3/3 × 117/117 |
| Main storage persistence / production / release | Build #2023 | PASS |
| Stable ISO | 12,388,352 bytes; SHA-256 0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7 | Verified |
| PR #59 Build #2052 / #2053 | head ba902d1 | FAIL in QEMU storage self-test |
| PR #59 Stage 1 #473 / #474 | head ba902d1 | PASS |
| Exact failing milestone sequence | Build #2053 serial artifact | lifecycle, buffer-range, double-free passed; background-admission reserve failed at test_block.c:437 |
| Corrected duplicate-completion cleanup | New candidate commit | Source regression/check pending CI |

Build #2053 retained diagnostics were downloaded and inspected. The test's stale-callback probe manually changed a completed request to DISPATCHED, then failed to restore COMPLETE before free. The lifecycle guard rejected that synthetic invalid free, leaving one pool slot allocated; the later reserve test's full-pool assumption failed. The correction restores COMPLETE, frees the request and asserts the free count returns to its starting baseline. This fixes test ownership cleanup without weakening the kernel guard. QEMU, storage persistence and production acceptance on the corrected head are pending.

## 2026-11-26 follow-up — PR #59 exact-head test guard failure corrected, rerun pending

| Gate | Evidence | Result |
|---|---|---|
| Main Build #2023 / Stage 1 #444 | 45318242398 / 45318242427 | PASS |
| Main QEMU / storage / production | Build #2023 | PASS, 3/3 × 117/117 |
| Stable ISO pair | ccf9399; SHA-256 0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7 | Verified |
| PR #59 Build #2048 / #2049 | head 355ba8d | QEMU storage self-test failed at test_block.c:416 (pool_size assumption) |
| PR #59 Stage 1 #469 / #470 | head 355ba8d | PASS |
| Follow-up Build #2050 | head 4a405175 | FAIL before build: stale double-free source guard expected count==pool_size |
| Follow-up Stage 1 #471 | head 4a405175 | PASS |
| Latest source guard correction | next exact-head commit | CI pending |

Build #2050's failing step was `Verify block request double-free pool guard`; it still expected `count==disk->pool_size` after the runtime test had been corrected to use `free_before`. The source guard now checks the baseline free count. QEMU, storage persistence and production acceptance for the corrected candidate remain pending.

## 2026-11-26 — current main pass; PR #59 candidate QEMU regression corrected, rerun pending

| Gate | Evidence | Result |
|---|---|---|
| Main Build | #2023 [45318242398], head `ccf9399` | PASS |
| Main Stage 1 | #444 [45318242427] | PASS |
| Native x86-64 / `make check` / kernel and ISO verification | #2023 | PASS |
| Main QEMU | 3/3 × 117/117 milestones | PASS |
| SMP4 / NX-off / failed-IPI / scheduler diagnostics | #2023 | PASS |
| AHCI/NVMe two-boot persistence | #2023 | PASS |
| Production ISO / desktop-network smoke / release | #2023 | PASS |
| Stable/versioned ISO | 12,388,352 bytes; SHA-256 `0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7` | Verified |
| PR #59 Build #2048 / PR Build #2049 | head `355ba8d` | FAIL at QEMU block self-test |
| PR #59 Stage 1 #469 / PR Stage 1 #470 | head `355ba8d` | PASS |
| Failure location | `test_block.c:416`, assumed free count equals total pool size | Diagnosed |
| Follow-up free-count-baseline regression | New branch commit | Source assertions passed; CI pending |

Build #2048 and #2049 logs show source regressions, native build, reproducible `make check`, kernel/ISO verification passed. QEMU reached the new request-lifecycle test, then failed at the double-free test because it drained `disk->pool_size` slots even though `free_before` can be lower due to live allocations. The test now drains exactly `free_before`, asserts unique pointers and exhaustion, and restores that same baseline count. The updated Python source regression checks this expectation. The new exact-head Build must prove QEMU, SMP4, NX-off, failed-IPI, storage persistence and production gates; do not infer them from the earlier failure or Stage 1 pass.

## 2026-11-25 — latest main Build and release verified; candidate lifecycle fix pending

| Gate | Evidence | Result |
|---|---|---|
| Main Build | #2023 [45318242398](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242398), head `ccf9399` | PASS |
| Main Stage 1 | #444 [45318242427](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242427) | PASS |
| Native x86-64 / reproducible `make check` / kernel verification | #2023 | PASS |
| QEMU | 3/3 × **117/117 milestones each** | PASS |
| SMP4 / NX-off / failed-IPI / scheduler diagnostics | #2023 | PASS |
| AHCI/NVMe two-boot persistence | #2023 | PASS |
| Production ISO / desktop-network smoke | #2023 | PASS |
| Stable/versioned ISO byte comparison | #2023 | PASS |
| SHA-256 | `0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7` | Verified |
| Optional pycdlib cross-check | #2023 | Skipped; non-fatal |
| Candidate lifecycle source regression/build/QEMU | `fix/block-request-single-submit-lifecycle-20261125` | Pending CI |

Build #2023 logs explicitly report `boot_test: PASS - 3/3 boots reached every milestone`; each boot had all 117 milestones. Release log confirms stable ISO matches production. Candidate fix rejects duplicate submission and DMA segment append outside ALLOCATED; do not merge before exact-head Build/QEMU and Stage 1 pass.

Remaining: scheduler soak, physical G560/device/recovery, ACPI S5, installer/recovery and physical desktop input/display. Estimate remains ~43%.

## 2026-11-23 — main Build #2013 verified; PR #58 validation in progress

| Gate | Exact evidence | Result |
|---|---|---|
| Latest completed main Build | #2013, run [44978406405](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44978406405), head `af3e6bf` | PASS |
| Main Stage 1 | #434, run [44978406392](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44978406392) | PASS |
| Native x86-64 / reproducible `make check` | Build #2013 | PASS |
| QEMU | 3/3 × **116/116 milestones each** | PASS |
| SMP4 / NX-disabled / failed-IPI | Build #2013 | PASS |
| AHCI/NVMe two-boot persistence | Build #2013 | PASS |
| Production ISO / desktop-network smoke | Build #2013 | PASS |
| Stable/versioned ISO byte compare and SHA-256 | Build #2013 | PASS |
| Candidate Stage 1 | #439 on exact head `883a332` | PASS |
| Candidate source regressions | Build #2016 on predecessor `1a19769` | PASS; not current head |
| Candidate native build / `make check` | Build #2016 on predecessor `1a19769` | PASS; not current head |
| Candidate exact-head Build #2018 | head `883a332` | Pending |
| Candidate exact-head QEMU/storage/production | Build #2018 | Pending |

Stable/versioned main ISO pair SHA-256: `95cb636d08163b01a669dbd19088ebe02565985c710892176a52306df9552d3c`. The release log confirms the stable asset matches the boot-tested production ISO. It is a legacy BIOS El Torito live session, not a disk installer.

PR #58 adds null/range/segment-count checks and runtime/source regressions. Stage 1 #439 proves native compilation and scheduler certification for the current code head. Build #2016 source regression, `make check` and kernel verification are from the predecessor head and must not be attributed to the current head. The exact-head Build #2018 is pending. Static source assertions passed but are not boot evidence.

Remaining: scheduler soak; physical G560/device/recovery matrix; ACPI S5; standalone installer/recovery; physical desktop display/input. Estimate remains ~43%.

## Historical validation — 2026-11-21 (superseded 2026-11-22)

| Gate | Exact evidence | Result |---|---|---|
| Main code snapshot | `de3c44c1a9e4711f49415381a348b8142ebb666d` | Verified |
| Main Build | #1978, run `44666160949` | PASS |
| Main Stage 1 | #399, run `44666160909` | PASS |
| Main QEMU | 3 boots × 115/115 milestones | PASS |
| SMP4 / NX-disabled / failed-IPI | Build #1978 | PASS |
| Scheduler panic diagnostics | Build #1978 | PASS |
| AHCI/NVMe two-boot persistence | Build #1978 | PASS |
| Production ISO / desktop-network smoke | Build #1978 | PASS |
| Stable/versioned ISO byte comparison | Build #1978 | PASS |
| Stable/versioned ISO SHA-256 | `beb72531c7c52234bc6903c22f779c804fe2656d766f32fa81a5e2414468c0fd` | Verified |
| Candidate double-free source regression | New PR branch | Pending |
| Candidate native build / make check | New PR branch | Pending |
| Candidate QEMU / storage / production smoke | New PR branch | Pending |

Main evidence: [Build #1978](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44666160949), [Stage 1 #399](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44666160909).

The new request-pool fix is limited to `block_request_free()`: under the root device lock it validates that `pool_index` points to the same pool slot, rejects `BLOCK_REQ_FREE`, and prevents pool-free-count overflow before linking. Runtime test forces a duplicate free and verifies full-pool unique allocation afterward. Required marker: `ZEROOS: block request double-free rejected without pool corruption.`. The first Stage 1 run on the initial candidate failed compilation at `kernel/storage/block.c:243:40` (struct-versus-pointer comparison). The guard now compares the pool element address. Build #1990 source regression passed, then compilation failed. Corrected PR head `c253333` passed Stage 1 #420, including native compilation and scheduler certification. Build #1999 is pending. The exact corrected-head full Build, QEMU, storage persistence and production smoke remain unverified. Do not merge until all gates pass.

The stable ISO is a legacy BIOS El Torito live session, not an installer. QEMU evidence is not physical G560/device certification.

# ZEROOS — Validation and Support Matrix
## Latest main and block-watchdog verification — 2026-11-20

| Gate | Exact evidence | Result |---|---|---|
| Latest main code commit | PR #56 merge `de3c44c1a9e4711f49415381a348b8142ebb666d` | Merged |
| Candidate watchdog source regression | Build #1976/#1977, head `358bed2` | PASS |
| Existing duplicate-completion regression after refactor | Build #1976/#1977 | PASS |
| Native x86-64 build | Build #1976/#1977 | PASS |
| Reproducible `make check` | Build #1976/#1977 | PASS |
| Kernel-image verification | Build #1976/#1977 | PASS |
| QEMU boot | Build #1976/#1977, 3 boots × **115/115 milestones** | PASS |
| SMP4 / NX-disabled / failed-IPI | Build #1976/#1977 | PASS |
| Scheduler panic diagnostics | Build #1976/#1977 | PASS |
| AHCI/NVMe two-boot persistence | Build #1976/#1977 | PASS |
| Production ISO and desktop/network smoke | Build #1976/#1977 | PASS |
| Stage 1 Scheduler | #397 and #398 on final candidate head | PASS |
| Post-merge main Stage 1 | #399 on `de3c44c` | PASS |
| Post-merge main full Build | #1978, run `44666160949` | IN PROGRESS — source regressions, native build, reproducible `make check` and kernel-image verification passed; QEMU boot test in progress |
| Post-merge stable ISO | Last verified release still `6ef1fcb` | PENDING |

Candidate links: [Build #1976](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44664776616), [Build #1977](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44664785758), [Stage 1 #397](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44664776631), [Stage 1 #398](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44664785628). Main links: [Build #1978](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44666160949), [Stage 1 #399](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44666160909).

The watchdog fix uses the existing per-submit request `sequence` as an ABA-resistant identity. The watchdog captures pointer plus sequence under `device->lock`; `block_timeout_stalled_request()` validates sequence, STALL disposition, state and in-flight membership under the lock before mutating timeout state. The runtime test forces request-pool slot reuse and replays the stale sequence. Required marker: `ZEROOS: block watchdog stale timeout snapshot ignored after request reuse.`

The first two candidate Build attempts (#1974/#1975 on `82f2edfc`) failed only because the older duplicate-completion source test parsed the public wrapper after the completion body was factored into a shared helper. The test was corrected on final head `358bed2`; both full final-head Builds passed. Do not treat the initial harness-coupling failure as a QEMU or kernel failure.

The last verified release for code commit `6ef1fcb` has byte-identical versioned/stable assets at 12,384,256 bytes and SHA-256 `b7afd71af0d5e8b0868ca4172061c28898dfe99050a4a3c91d2f8d2f3b2cabce`. It is not a release for `de3c44c`. Main Build #1978 must complete and publish/verify the new production ISO before the new code snapshot is release-certified.

## Historical main and VFS candidate verification — 2026-11-19 (superseded by 2026-11-20)

| Gate | Exact evidence | Result |---|---|---|
| VFS source regression | Build #1971/#1972, code SHA `92d4fa6` | PASS |
| Native x86-64 build | Build #1971/#1972 | PASS |
| Reproducible `make check` | Build #1971/#1972 | PASS |
| Kernel-image verification | Build #1971/#1972 | PASS |
| QEMU boot | Build #1971/#1972, 3 boots × 114/114 milestones | PASS |
| SMP4 / NX-disabled / failed-IPI | Build #1971/#1972 | PASS |
| Scheduler panic diagnostics | Build #1971/#1972 | PASS |
| AHCI/NVMe two-boot persistence | Build #1971/#1972 | PASS |
| Production ISO and desktop/network smoke | Build #1971/#1972 | PASS |
| Stage 1 Scheduler | #392/#393 candidate; #394 post-merge main | PASS |
| Post-merge main Build | #1973, run `44446660585` | IN PROGRESS |

PR #55 (`92d4fa6`) was squash-merged to main as `6ef1fcb550d6b1eff9b857cd6d67809d4d58336e`. The VFS runtime test requires both normal and forced unmount to return EBUSY while a file is open, then verifies the same open file remains readable. Forced unmount no longer bypasses live file or mmap references.

At the time of this update, main Build #1973 had passed all configured source-regression steps and was still installing build/QEMU tools. Do not attribute candidate QEMU/storage results to post-merge main until #1973 completes.

The last published stable/versioned image pair still identifies `9935533`: 12,384,256 bytes each, SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`. It does not certify `6ef1fcb`. Main release freshness is open until #1973 publishes and byte-verifies the new pair.

Updated: 2026-11-18. Latest main HEAD `a6fdbd1aaa6982888730b975358c368ef75161fa` is documentation-only after tested code commit `99355334375300383b7eeb1c956babfe3ab2db5c`. Main Build #1970 and Stage 1 #391 passed; stable/versioned ISO assets match at SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`. PR #55's source regression and Stage 1 checks passed; its full Build/QEMU/storage/production gates are pending.


## Historical main and release acceptance — 2026-11-18 (superseded by 2026-11-19)

- Latest main HEAD is `a6fdbd1aaa6982888730b975358c368ef75161fa`; the commits after code-bearing merge `99355334375300383b7eeb1c956babfe3ab2db5c` are documentation-only.
- Post-merge main ZEROOS Build #1970 (run `44006506107`) and Stage 1 Scheduler #391 (run `44006506109`) both completed successfully on code-bearing commit `9935533`.
- Build #1970 passed the full configured regression suite, native x86-64 build, clean `make check`, kernel/ISO verification, three sequential QEMU boots with **113/113 required milestones per boot**, SMP4, NX-disabled compatibility, failed-IPI recovery, scheduler panic-diagnostics certification, AHCI/NVMe two-boot persistence, production desktop/network smoke, diagnostic retention and release publication.
- The Build log explicitly reports `boot_test: PASS - 3/3 boots reached every milestone`. The storage step completed its two-boot persistence checks; fsck reported clean results after replay. The production smoke required the interactive desktop-session marker and passed.
- The release workflow downloaded and byte-compared the versioned and stable ISO assets against the production image. `zeroos-9935533.iso` and `zeroos.iso` are both **12,384,256 bytes** with SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`. Release notes identify `9935533`. This closes the P0 build/boot/stable-release gate for that code snapshot.
- The release is a **legacy BIOS El Torito live ISO**, not a standalone disk installer and not physical-hardware certification.
- New storage-safety candidate PR #55 (`fix/vfs-forced-unmount-live-refs-20261118`, code commit `92d4fa631fbcf147c772784822514d6de701f934`) prevents `force` from bypassing open-file/mmap busy checks in `vfs_unmount`. Its source regression passed in Build #1971 and #1972; Stage 1 #392 and #393 passed. At this documentation snapshot, push Build #1971 has passed native build, clean `make check` and kernel-image verification and is in the QEMU Boot test; PR Build #1972 has passed source regressions and native build and is in the reproducible `make check`. Both remain in progress; no candidate QEMU, storage-persistence or production-smoke result is claimed.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; ACPI S5; standalone installer/recovery; physical desktop display/input. Browser/media/AI/compatibility remain later priorities. Overall estimate remains ~43%; CI and documentation do not count as feature completion.

## Historical VFS lifetime candidate — 2026-11-18 (merged 2026-11-19)

- Main-source review found that `vfs_unmount(path, force)` allowed `force=1` to bypass `sb->refcount` and mmap busy checks. It could continue to filesystem unmount and `block_close` while an open file still retained an inode/superblock pointer.
- PR #55 changes the rule: live file/mmap references always return `-SE_BUSY` before the mount is marked DYING. The existing force flag remains limited to the writeback-error path; it does not override reference safety.
- The boot-time VFS regression writes a payload to an open file, requires both normal and forced unmount to return EBUSY, then reads the same payload through the still-open file before closing it and performing a clean unmount.
- Required QEMU marker: `ZEROOS: VFS forced unmount refuses live references.` Source-contract regression: `tools/test_vfs_forced_unmount_refs.py`, wired exactly once before tool installation.
- Local focused fixture execution and Python syntax compilation passed. Exact candidate Build #1971/#1972 and Stage 1 #392/#393 are in progress/passed as stated above. Do not merge until a full Build reports successful `make check`, QEMU boot matrix, storage persistence and production smoke.

## Historical main acceptance — 2026-11-15 (superseded)

- PR #51 is merged to main as `4c36c2cf796bcedb9399b8488f431087441bc318`. It hardens process/thread attachment ownership and the guest negative probe's SMP synchronization.
- The exact PR head passed Build #1930 and Stage 1 Scheduler #351. Build #1930 passed source regressions, native x86-64 compilation, reproducible `make check`, kernel-image verification, 3/3 QEMU boots with 111/111 milestones each, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, q35 AHCI/NVMe two-boot persistence, production ISO and production desktop/network smoke.
- Build #1930 was a PR event, so its release-publication step was skipped. No post-merge main Build or stable ISO byte comparison for `4c36c2c` is verified here.
- The same Build's ISO verifier emitted an optional `pycdlib not installed` warning and incorrectly appended `THIS IMAGE WILL NOT BOOT`. The internal ISO/El Torito checks and direct QEMU boots passed. PR #52 adds explicit result classification and five regressions; its exact-head CI is pending.



## Historical main and candidate acceptance — 2026-11-16 (superseded by 2026-11-18)

- Main HEAD is `a363dbed7d027351ab9f3cdfe22e3da9e016aab2`. PR #52's exact head `c86170938be87645201da08fd121584482453196` passed Build #1942 (run `43671686695`) and Stage 1 Scheduler #363 (run `43671686703`). The Build log reports 3/3 sequential QEMU boots with 111/111 milestones each, SMP4, NX-disabled, failed-IPI recovery, storage two-boot persistence, production ISO and desktop/network smoke.
- PR #52 was merged as `a363dbed`. Post-merge main Build #1943 (run `43796952894`) was in progress at review time; Stage 1 Scheduler #364 (run `43796952987`) passed on that exact SHA.
- Main Build #1931 (run `43669957730`) on code-bearing main `4c36c2c` passed native build/check, source regressions, kernel-image verification, 3/3 QEMU boots, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. It published and byte-compared the stable alias with the production ISO.
- Versioned `zeroos-4c36c2c.iso` and stable `zeroos.iso` are both 12,378,112 bytes and have SHA-256 `63e328cbe3672a31ced65d6b8e3483a06fa1efd70c66545d1d79381279e2559e`. This is verified for the kernel code snapshot `4c36c2c`; the PR #52 merge changes verifier/workflow/docs, not kernel code. A fresh main publication for metadata merge `a363dbed` remains pending.
- Candidate branch `fix/process-child-list-integrity-20261116`, head `304562a58bb5a3e375cc3c975da4f3da12ddd309`, adds bounded, pointer-validated child-list traversal and parent unlink preflight. The boot-time corruption self-test covers an invalid pointer, cycle and child-count mismatch. Its new serial milestone is mandatory in the shared QEMU milestone list.
- The new `tools/test_process_child_list_integrity.py` has 8 source-contract regression methods and is invoked by Build CI. Candidate Build #1946 is pending and Stage 1 #367 is in progress; earlier #1945/#366 were cancelled after the branch head correction. Do not claim candidate compile/QEMU/storage/production validation until #1946 or a later exact-head Build completes.
- The current ISO is a legacy BIOS El Torito live image, not a disk installer. Physical Lenovo G560, device matrix, power-loss recovery, ACPI S5, 600-second scheduler soak and physical desktop validation remain open. Overall estimate remains ~43%.

## Historical release blockers — 2026-11-18 (superseded by 2026-11-19)

1. **P1 — PR #55 full acceptance:** Build #1971 (push) and #1972 (PR) are running; Stage 1 #392/#393 passed. Require exact-code QEMU, SMP4, NX-disabled, failed-IPI, storage two-boot persistence and production desktop/network smoke before merge.
2. **P1 — scheduler soak:** execute and retain the 600-second/four-vCPU soak with fairness/latency, hot-offline and wakeup-race evidence.
3. **P1 — physical hardware/recovery:** certify Lenovo G560 boot, SATA/NVMe/NIC/USB/graphics, interrupted-write and power-loss recovery. QEMU does not close this gate.
4. **P1/P2 — power and installation:** ACPI S5 and standalone disk installer/recovery remain unverified.
5. **P2 — native desktop hardware:** physical display/input integration and application validation.
6. **P3 — later product expansion:** browser, media, AI and Windows/Android compatibility after kernel/storage/driver acceptance.

No P0 main build/boot/stable-release blocker remains for code snapshot `9935533`. Overall implementation estimate remains ~43%.

## Evidence classes

| Class | What it proves | Current limitation |---|---|---|
| UNIT | Host code path exercised | Does not prove kernel execution |
| BUILD | Freestanding objects and kernel link | Does not prove the ISO boots |
| ISO-STRUCTURE | ISO/El Torito/Multiboot structure validated | Does not prove guest execution |
| QEMU | Guest reached every required boot milestone | Does not prove physical hardware support |
| NEGATIVE / FAULT | Denial, malformed input and failure recovery | Must be recorded per subsystem |
| STRESS / SOAK | Repeated/concurrent/long-duration behavior | Coverage is still incomplete |
| REAL-HARDWARE | Physical machine and adapter behavior | G560 matrix not certified here |
| PERFORMANCE | Measured CPU/RAM/I/O/GPU/latency/thermal | No blanket performance claim without workload data |

## Current release status

- Code-bearing main commit `99355334375300383b7eeb1c956babfe3ab2db5c` passed post-merge Build #1970 (run `44006506107`) and Stage 1 Scheduler #391 (run `44006506109`). Latest main HEAD `a6fdbd1` is documentation-only after that tested code snapshot.
- Build #1970 passed native x86-64 compilation, clean `make check`, the configured source regressions, 3/3 QEMU boots with 113/113 milestones per boot, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence and production desktop/network smoke.
- The main release workflow published `zeroos-9935533.iso` and `zeroos.iso`, downloaded both, and byte-compared them against the production ISO. Each asset is 12,384,256 bytes with SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`; release notes identify `9935533`.
- The published image is a legacy BIOS El Torito live ISO, not a standalone disk installer and not physical-hardware certification.
- PR #55's forced-unmount live-reference source regression passed in Build #1971/#1972 and Stage 1 #392/#393 passed. Push Build #1971 has passed native build, clean `make check` and kernel-image verification and is in QEMU Boot test; PR Build #1972 has passed source regressions and native build and is in `make check`. Full QEMU/storage/production acceptance remains pending; do not merge until it completes.
- No P0 build/boot/stable-release blocker remains for code snapshot `9935533`. Remaining gates are the 600-second scheduler soak, physical G560/device and power-recovery matrix, ACPI S5, installer/recovery and physical desktop display/input. Browser/media/AI/compatibility remain later priorities.

## Stage completion rule

No stage is 100% complete until its hardening checklist has executable evidence at the required class. A host test cannot close a QEMU gate; QEMU cannot close a real-hardware gate. Detection, parsing, UI, architecture docs, source-marker checks and mocked APIs do not establish operational support.

## Historical release blockers — 2026-11-16 (superseded by 2026-11-18)

1. **P1 — candidate process child-list fix:** exact-head Build/QEMU/storage/production gates must pass before merge.
2. **P1 — main metadata freshness:** post-merge Build #1943 must finish and confirm release publication/byte comparison for `a363dbed`; the existing stable ISO is verified for code-bearing snapshot `4c36c2c`.
3. **P1 — scheduler:** 600-second/four-vCPU soak with latency, fairness, hot-offline and wakeup-race evidence.
4. **P1 — physical hardware/recovery:** G560 boot/device matrix and physical power-loss/recovery.
5. **P1 — power/install:** clean ACPI S5 and standalone disk installer/recovery path.
6. **P2 — native desktop hardware:** physical display/input integration and application validation.
7. **P3 — product expansion:** browser, media, AI and compatibility after kernel/storage/driver acceptance.

## Historical release blockers

1. **P0 — post-merge main acceptance:** run and verify the full Build/QEMU/storage/production workflow on main merge commit `4c36c2c`; publish and byte-compare the stable ISO only from a successful main run.
2. **P1 — PR #52:** exact-head source regression, clean `make check`, QEMU, storage and production smoke must pass before merge.
3. **P1 — scheduler:** 600-second/four-vCPU soak with latency, fairness, hot-offline and wakeup-race evidence.
4. **P1 — physical hardware/recovery:** G560 boot/device matrix and physical power-loss/recovery.
5. **P1 — power/install:** clean ACPI S5 and standalone disk installer/recovery path.
6. **P2 — native desktop hardware:** physical display/input integration and application validation.
7. **P3 — product expansion:** browser, media, AI and compatibility after kernel/storage/driver acceptance.
8. Unsupported features and the legacy BIOS live-session/no-installer limitation must remain explicit in release notes.



## 2026-10-24 — Stable bootable-release publishing guard
- Baseline reviewed: `main` commit `4eb68e4fbfeb02d51fc114f82a05ac641e1acd56`; the workflow allowed release publication on any push.
- Candidate change: require `github.event_name == 'push' && github.ref == 'refs/heads/main'` for the mutable bootable release and run `python3 tools/test_release_publish_guard.py` in CI.
- Regression script checks there is exactly one bootable-release publishing step and that its only `if:` condition exactly matches the main-only policy.
- Prior PR candidate workflow #1420 passed its build, `make check`, QEMU certification, storage persistence, production ISO/desktop smoke test, and the earlier release-policy check. The exact candidate passed workflow #1429, and the documentation-synchronized head `1dbee68abde71e2570d8008f35b0034199d55df0` passed workflow #1435. Neither is a post-merge `main` run.
- Pending release gates: green CI for this exact branch, reviewed merge, successful post-merge `main` workflow, and verification that the stable release asset corresponds to that exact `main` commit.

### Result update — workflow #1429
- Candidate head: `0f17ee1d8da6ea606bb43070faa6514000ed3a84`.
- **PASS:** release guard regression; `make`; clean `make check`; ISO checks; repeated QEMU boot gate; scheduler panic diagnostics; AHCI/NVMe two-boot persistence; production ISO build; production desktop/network smoke test.
- Workflow URL: https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/40054853969
- The release upload step was skipped on the PR event as intended. Merge, post-merge `main` workflow and stable asset/source-commit verification remain pending. The exact `tools/release.sh` wrapper and physical G560 were not separately run in this review.


## 2026-10-24 — Preserve production boot diagnostics on failure
- The production smoke test writes `build-production/serial.log`, `qemu.log`, and `debug.log`, but the normal artifact step is skipped when an earlier smoke assertion fails. The historical failed candidate run #1418 did not retain those production logs.
- Candidate correction: an `if: always()` upload-artifact step captures those three logs with `if-no-files-found: ignore` and 14-day retention, before the success-only release artifact step.
- Regression test: `tools/test_production_boot_diagnostics.py` asserts the artifact step is unique and ordered after the smoke test, runs unconditionally, tolerates absent logs, and matches all three QEMU output paths.
- The script is wired into CI. **The exact commit's workflow and QEMU results remain pending**; prior candidate passes (#1429/#1435) do not validate this new change.

### Workflow test invocation uniqueness — 2026-10-24
The release-policy regression script now also asserts that CI invokes it exactly once, preventing duplicate or missing guard checks. The production-diagnostic retention check remains separate; CI for the exact corrected commit is pending.

## 2026-10-24 — Stable release asset byte verification
- Candidate workflow now downloads the mutable `zeroos.iso` asset after upload and compares it byte-for-byte with `build-production/zeroos.iso`, the ISO produced and boot-tested in the same CI run.
- The release-policy regression script requires both the download and `cmp --silent` checks and asserts download-before-compare ordering, preventing a future workflow edit from silently dropping or reordering stable-alias verification.
- **Pending:** run the exact candidate workflow and observe all QEMU/storage/production smoke gates; after merge, verify the resulting `main` workflow and release asset. This edit alone is not evidence that the remote asset is currently correct.

## 2026-10-25 — Stable release ISO integrity fix merged
- PR #20 was merged as `34010187ef16b4a71b476a22c782cabf4558dc06`.
- Candidate workflow #1464 / run `40058802277`: **SUCCESS**. Steps confirmed successful include the release-policy regression test, production-diagnostic retention test, `make`, clean `make check`, repeated QEMU boot certification, 4-vCPU SMP, NX-disabled boot, failed-IPI recovery, scheduler panic-diagnostic exercise, two-boot AHCI/NVMe persistence, production ISO build, and production desktop/network smoke test.
- In that PR run, `Publish bootable image as a GitHub release` was **SKIPPED by design**, because publishing is restricted to pushes on `refs/heads/main`.
- The regression script verifies the release step has the exact main-only condition and downloads the mutable `zeroos.iso` before running `cmp --silent` against the boot-tested production ISO.
- **Still pending/unverified in this review:** post-merge push workflow result and live release asset comparison for the resulting `main` commit. No claim is made that the mutable release asset has already been refreshed or verified.

## 2026-10-26 — Stable ISO update rollback (candidate)
- The candidate workflow verifies the versioned ISO against `build-production/zeroos.iso` before mutating the stable alias.
- It preserves the prior `zeroos.iso` and attempts restoration if stable upload, download, or byte comparison fails. If no prior stable alias existed, cleanup removes the unverified alias and verifies absence.
- The release regression script checks publication gating, operation ordering, rollback branches, and `bash -n` syntax for the inline shell.
- **Exact candidate CI:** workflow #1484 (run ID `40263294383`) passed the regression checks, `make`, clean `make check`, kernel/ISO verification, repeated QEMU boots, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO build, and production desktop/network smoke test. Release publication was skipped on the PR event by design. **Still pending:** exercise rollback on an authorized main push if a failure occurs, and verify the live stable asset against the exact post-merge production ISO.

## 2026-10-27 — Release-note ordering guard (candidate)
- Latest observed `main` SHA: `fa6fb6e750843ee14dc0b1f9151c20052741f337`; no combined status entries were returned for that exact SHA, so its status is not inferred.
- Main workflow #1543 (`40322921742`) passed for ancestor SHA `5d89992d6c78a2a19108385c3fc4979fa3cfe19e`. The job-step record shows `tools/release.sh`, QEMU boot test, storage persistence certification, production desktop/network smoke, and release publication all succeeded in that run. It does not certify later commits.
- Identified defect: final release notes were edited after versioned-asset upload but before stable `zeroos.iso` byte verification.
- Candidate patch defers final notes on an existing release until after stable ISO verification; a newly created release uses explicit pending-verification notes. Regression test checks that pending path exists and the final edit occurs after the verified boundary. The inline release shell remains syntax-checked by the existing test.
- **Pending:** exact candidate CI, QEMU/storage/production boot result for candidate, reviewed merge, and post-merge main publication/asset verification. No new test pass is claimed in this entry.

## Evidence update — 2026-10-27 (PR #24 merged)
- Release-note ordering fix merged to `main` at `1cd514b641d148b4094c0de524925dbd323b92eb`.
- Candidate workflow #1553 / run ID `40440843398` passed the release-policy and diagnostic-retention regression steps, build, clean `make check`, kernel/ISO verification, repeated QEMU boots, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke test, and diagnostic preservation.
- Release publication was skipped on the PR event as intended. The post-merge `main` workflow and live stable `zeroos.iso` comparison must still be checked separately. This candidate result is not a claim of post-merge publication.


## Evidence refresh — 2026-10-28

- Current `main` reviewed at `7c45183332f895ad778f08b98458f580b18a0067`; no status/workflow result was returned for this exact SHA. Treat current-head CI as unverified.
- Latest completed main workflow inspected: #40491492164 for older SHA `b1c848f193940bfd18691f942daf6e32d0dae210`. Its job passed build, clean `make check`, repeated QEMU boots, 4-vCPU SMP, NX-disabled, failed-IPI recovery, scheduler fault, two-boot AHCI/NVMe persistence, production desktop/network smoke and release publication. Stable ISO comparison passed with SHA-256 `9d9c5594a4669936e2ac37320a025365018b785768f73d6d52aebfb56a818529`. Do not attribute this run to current HEAD.
- Candidate boot-gate fix on `fix/boot-gate-fail-closed-20261028` removes swallowed QEMU exits, clears logs before every boot, requires debug-port `B`/ `L` markers each iteration, and adds regression coverage. Exact candidate CI has not yet been verified.
- Required candidate checks: `python3 tools/test_boot_gate_fail_closed.py`, `python3 tools/test_release_publish_guard.py`, `python3 tools/test_production_boot_diagnostics.py`, clean `make check`, all QEMU boot/fault gates, two-boot storage persistence, production desktop/network smoke, and release artifact integrity. Physical-hardware certification remains a separate gate.

## Evidence refresh — 2026-10-28: affinity/hot-offline regression

- Current `main` is `731e9e8856976beb2e717eef169ded72f4917741`; the connected status lookup returned no check entries for this exact SHA. Treat current-head CI as unverified.
- Candidate `fix/scheduler-affinity-offline-race-20261028` adds an in-lock online-target revalidation in `task_set_affinity`, a deterministic policy self-test, a required boot milestone, and `tools/test_task_affinity_offline_race.py`.
- Required exact-candidate checks: `python3 tools/test_task_affinity_offline_race.py`, `python3 tools/test_boot_gate_fail_closed.py`, `python3 tools/test_release_publish_guard.py`, `python3 tools/test_production_boot_diagnostics.py`, clean `make check`, repeated 2-vCPU QEMU boots, 4-vCPU SMP, NX-disabled boot, failed-IPI recovery, scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production desktop/network smoke, and stable-ISO release integrity.
- Exact candidate head `8fe3ee0a97788b762e990ef253238eb51c49b008` passed ZEROOS Build workflow #1610 (run ID `40628325243`) and Stage 1 Scheduler CI #31 (run ID `40628325242`). Passing checks include the new affinity regression, release-policy and diagnostic-retention tests, clean `make check`, repeated QEMU boot matrix including the new required affinity/offline marker, scheduler panic fault, two-boot AHCI/NVMe persistence, production ISO and desktop/network smoke. Release publication was skipped because this was a PR event. The current `main` workflow remains unverified; workflow #40491492164 is older evidence for `b1c848f`, not current HEAD. Physical hardware and the optional 600-second scheduler soak remain separate evidence gates.

## Candidate validation note — 2026-10-28: remote affinity owner

- Baseline `main`: `218cbc43eaeba24612a91838ee381460aa2212e8`. The connected exact-SHA status/workflow lookup returned no entries, so current-main CI cannot be classified from that lookup.
- Candidate `fix/affinity-remote-owner-reschedule-20261028` fixes the RUNNING-task affinity decision to use the actual current-task owner CPU instead of the caller's CPU. It also fails closed if a RUNNING task has no owner under `task_lock`.
- Added host regression assertions to `tools/test_task_affinity_offline_race.py` and deterministic policy checks in the kernel scheduler self-test. Exact candidate head `f6450de619a4ea052b84d9394fe0d4dd58d98236` subsequently passed ZEROOS Build workflow #1626 (run ID `40630820065`) and Stage 1 Scheduler CI #47 (run ID `40630819947`).
- Candidate Build workflow #1626 passed all four host regression steps, `make`, clean `make check`, kernel/ISO verification, repeated QEMU boot matrix, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke, and diagnostic preservation. Stage 1 Scheduler CI #47 also passed. Release publication was skipped on the PR event as intended. This does not verify current `main` or the live release asset; physical hardware and the optional 600-second soak remain open.

## Post-merge evidence — 2026-10-28: remote affinity owner fix

- PR #30 merged as `acae3eba7b2f9c6cf2c52038d7b5606c28f4a077`. The fix makes a RUNNING task's affinity update use its actual owner CPU rather than the setter CPU.
- Candidate workflow #1626 (run ID `40630820065`) passed on code head `f6450de619a4ea052b84d9394fe0d4dd58d98236`; Build workflow #1632 (run ID `40631843123`) passed on the final PR tip `a533d6ecdd6db4345ed473ecd9240ce287257256`. Stage 1 Scheduler CI #47 and #53 also passed. The Build runs passed regression tests, `make`, clean `make check`, kernel/ISO verification, repeated QEMU boot matrix, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO and desktop/network smoke. PR release publication was skipped as intended.
- Post-merge `main` CI and live stable ISO verification remain unconfirmed by the available status lookup. The 600-second Stage 1 soak and physical hardware are separate outstanding evidence gates.

## Candidate regression — 2026-10-29 (pending)
- Added a guard to `process_create` so a non-null parent must be a correctly aligned object in the static process table before `state`, `pid`, or child-count fields are read.
- Added `tools/test_process_parent_validation.py` to check source ordering, the runtime invalid-pointer probe, required boot marker, and CI placement.
- Added a certification probe using pointer value `1`, a sentinel PID that must remain unchanged on rejection, and required marker `ZEROOS: invalid process parent pointer rejected.`.
- **Not yet validated:** candidate CI, `make check`, QEMU boot milestone, and the production ISO smoke tests must pass on the exact branch head. No pass is claimed here.

## Candidate regression — 2026-10-29 (pending)
- Added a guard to `process_create` so a non-null parent must be a correctly aligned object in the static process table before `state`, `pid`, or child-count fields are read.
- Added `tools/test_process_parent_validation.py` to check source ordering, the runtime invalid-pointer probe, required boot marker, and CI placement.
- Added a certification probe using pointer value `1`, a sentinel PID that must remain unchanged on rejection, and required marker `ZEROOS: invalid process parent pointer rejected.`.
- **Not yet validated:** candidate CI, `make check`, QEMU boot milestone, and production ISO smoke tests must pass on the exact branch head. No pass is claimed here.

## Process-parent provenance regression — 2026-10-29 evidence
- Candidate code head `f767841d9e6dd98df07005d44ebaf086472512e0`: ZEROOS Build workflow #1651 **SUCCESS** and Stage 1 Scheduler CI #72 **SUCCESS**.
- Workflow #1651 passed the new `tools/test_process_parent_validation.py` step, all earlier source regression checks, `make`, clean `make check`, kernel/ISO checks, ordered QEMU boot milestones (including invalid-parent rejection), scheduler panic-diagnostics certification, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke, and diagnostic/artifact steps.
- PR event skipped actual release publication by design. Main SHA `12cdca17f8359fdb6884ec6f1b5b67cc2a78071b` has no returned status entries from the connected lookup; post-merge main CI and live stable ISO verification remain unconfirmed. After this evidence-note update, rerun CI for the final documentation tip before merge.

## 2026-10-29 — Process API pointer-provenance candidate (pending)
- Main SHA reviewed: `b99e5705fa56558637b1983f5f45992d7ae509cb`. The combined-status endpoint returned no checks for this SHA; the connected workflow-run helper filters to PR-triggered runs, so current-main CI remains **unverified**.
- Candidate branch `fix/process-api-pointer-provenance-20261029` checks that direct process-pointer API arguments identify an aligned static process-table entry before reading fields. The new regression checks 20 APIs, verifies a boot-time probe uses address `1`, and requires marker `ZEROOS: invalid process API pointers rejected.` before the production ISO smoke gate.
- The exact candidate's Python regression, clean `make check`, repeated QEMU milestones, scheduler fault tests, two-boot AHCI/NVMe persistence and desktop/network smoke are not yet verified. Do not mark this candidate passed until its own workflow finishes.
- The merged parent-pointer guard's candidate evidence is recorded above; it is not evidence for this broader candidate. Post-merge main CI, live stable ISO verification, long soak and physical hardware remain separate gates.

## 2026-10-30 — Process API pointer-provenance merge and validation evidence

- PR #33 merged to `main` as `4e3691c64079d6a50f3a0cf5230336b49dfb0bee`. The patch validates process-table pointer provenance before dereference across 20 direct process-pointer APIs. It adds `tools/test_process_api_pointer_validation.py`, a boot-time invalid-pointer probe, and required milestone `ZEROOS: invalid process API pointers rejected.`.
- Exact candidate head `2c7a0e9294890341f969c614cde2bae00243907b`: ZEROOS Build workflow #1677 / run ID `40813814987` **SUCCESS**; Stage 1 Scheduler workflow / run ID `40813814986` **SUCCESS**.
- Build workflow step evidence: release-policy, production-diagnostic retention, fail-closed QEMU boot gate, scheduler-affinity race, invalid-parent pointer and process-API pointer regression scripts all passed; native build, reproducible release gate, kernel/ISO verification, QEMU boot test, scheduler fault certification, two-boot q35 AHCI/NVMe persistence, production ISO build, production desktop/network smoke and diagnostic preservation all passed. The GitHub Release publication step was **skipped** because the run was a pull-request event.
- Post-merge combined-status lookup for main SHA `4e3691c64079d6a50f3a0cf5230336b49dfb0bee` returned an empty status list. The connected workflow-run helper filters to PR events; therefore it cannot establish the push-triggered main workflow result. Main CI and live stable ISO byte-identity remain **unverified**.
- These results certify the candidate workflow, not physical hardware. The 600-second Stage 1 soak and Lenovo G560/device matrix remain separate validation gates. No completion estimate increase.


## 2026-10-31 — Atomic process user-copy fix (candidate; not yet validated)

- Current `main` HEAD: `9f7b715ee9c15506514c4e563ea78801d9c77e9d`. Exact-head combined-status lookup returned no entries; current-main CI is unknown. The connected workflow-run lookup returns PR-triggered runs only.
- Last inspected successful candidate Build workflow #1686 / run ID `40994113537`: build job completed successfully with release-policy, diagnostic-retention, fail-closed boot, scheduler-affinity, invalid-parent and process-pointer regressions; native build; clean `make check`; repeated QEMU boot gate; scheduler fault certification; two-boot AHCI/NVMe persistence; production ISO; production desktop/network smoke; and diagnostic artifact preservation. GitHub Release publication was skipped on the PR event. This is candidate evidence, not current-main publication evidence.
- New finding: `kernel/syscall.c` and `kernel/exec.c` validated user ranges via a process API that released `process_lock`, then translated/copied through the process page tables without the lock. Concurrent unmap/remap could invalidate the translation before the physical copy.
- Candidate fix adds `process_address_space_copy_from/to`; each operation validates the complete range, translates pages, and copies while holding `process_lock`, which serializes against process address-space map/unmap/destroy paths. Syscall and exec helpers now use this API.
- Candidate regression coverage: `tools/test_process_user_copy_atomic.py` checks lock/order/call-site routing and CI wiring; guest boot certification checks a 16-byte cross-page read, rejects a range with an unmapped tail, verifies a cross-page write/readback, and requires marker `ZEROOS: process user-copy mapping stability self-test passed.`.
- **Pending exact candidate checks:** run the new Python regression, `make`, clean `make check`, repeated QEMU boot milestones, SMP4/NX-off/failed-IPI/panic diagnostics, two-boot AHCI/NVMe persistence, production ISO build, and production desktop/network smoke. No pass is claimed yet for this candidate.
- **Separate release blockers:** post-merge `main` workflow and live stable `zeroos.iso` byte comparison; 600-second scheduler soak; physical hardware matrix. No completion estimate increase.

## 2026-11-01 — Atomic process user-copy fix: merged and candidate-validated

- PR #35 merged to `main` as `6521dcf3e2b7d0caef25cb47515b8572f0358fcc`. PR head: `40d0184debf7acd80b5358eb82fa4834e5e0ea29`; Build #1702 checked out integration merge commit `59654aa954f56a56eaa1ff7ea444b3a6e486da45`.
- ZEROOS Build workflow #1702 / run ID `41164323843`: **SUCCESS**. The new `tools/test_process_user_copy_atomic.py` ran 5 tests successfully. Existing release, diagnostics, fail-closed boot, affinity, parent-pointer, and process-pointer regressions passed; `make`, clean `make check`, kernel/ISO checks, repeated QEMU boot, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, two-boot q35 AHCI/NVMe persistence, production ISO build, desktop/network smoke, and diagnostic preservation all completed successfully.
- ZEROOS Stage 1 Scheduler workflow #123 / run ID `41164323767`: **SUCCESS** (native x86-64 build and Stage 1 scheduler certification).
- The PR workflow skipped GitHub Release publication by design. No post-merge `main` workflow result was returned for merge SHA `6521dcf...`; the helper used for workflow lookup is PR-event-only, and combined-status lookup returned an empty list. Do not mark post-merge main CI green or infer live release publication.
- Outstanding acceptance gates: verify a push-triggered workflow for the exact post-merge main SHA; verify the live stable `zeroos.iso` byte-for-byte against that run's production ISO and confirm release notes; execute and retain the 600-second Stage 1 soak; complete physical Lenovo G560/device certification. Open PRs #26/#27 and broader #14 require rebase/review; #14 overlaps the merged user-copy implementation and must be reconciled rather than merged blindly.


## Evidence update — 2026-11-03: main CI passed, but stable release was overwritten by an older run

- Exact main SHA `28112603ebbd6a4bfa6cc93a6c6cb0be84cc2f3a`: Build #41265715805 **SUCCESS** and Stage 1 Scheduler #41265715839 **SUCCESS**. The Build job passed native build, clean `make check`, kernel/ISO verification, three sequential QEMU boots, SMP4, NX-disabled, failed-IPI recovery, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO, production desktop/network smoke, and release publication.
- Same-run release log reported stable `zeroos.iso` SHA-256 `eea7d77da1be0dc00b9b8a6dbb11035714d60eb9eb06ead3ce29037bb89c43a1`. However, older run #41265707574 (commit `3ba0dbe`) completed its stable update later and reported `c80f4270d9f34be9f0d6ba57e93ee5ddb77a3ddb08c97273f7386db8ba26afd0`. The current Release API stable-asset digest is `c80f...`, and release notes name `3ba0dbe`; the versioned latest-main asset `zeroos-2811260.iso` has digest `eea7d77...`. The current stable alias therefore does not match the latest-main production ISO.
- Cause: multiple push-triggered main workflows were allowed to publish concurrently. Candidate fix `fix/serialize-stable-release-publish-20261103` adds workflow-level per-ref concurrency (`cancel-in-progress: false`) and a stale-`GITHUB_SHA` check before mutating the stable alias. `tools/test_release_publish_guard.py` asserts both the serialization and stale-run ordering.
- Candidate CI has not yet run for this commit. After merge, require a fresh main push workflow and independently confirm that the release notes name its exact commit and that live `zeroos.iso` digest equals that run's production ISO SHA-256.
- The 600-second scheduler soak, physical Lenovo G560/device matrix, and remaining driver/security/recovery/desktop/browser/media/AI/compatibility requirements remain open. No completion percentage increase.


## Follow-up validation snapshot — 2026-11-03

- PR #38 head `ad59ca140c69d28d5d2462e090419d13a96b7cf1`: release-policy regression including new concurrency and stale-SHA assertions **PASS**; diagnostic retention, QEMU fail-closed, scheduler affinity, invalid-parent, process-pointer and user-copy regressions **PASS**; native build, reproducible release gate and kernel/ISO verification **PASS**. PR Build #41574414947 Boot test remains in progress; same-SHA push Build #41574386407 Boot test remains in progress. Stage 1 Scheduler #41574414962 **PASS**. Do not treat these partial results as full QEMU certification.
- PR #37 Build #1740 and Stage 1 #161 are now complete and successful. Full QEMU variants, scheduler fault diagnostics, AHCI/NVMe persistence, production ISO and production boot smoke passed. Separate source review still finds the direct `context_switch_ex` frame-resume `iretq` path in `kernel/context.S` lacks the GS restore helper; keep PR #37 open pending that correction and regression.
- Main QEMU diagnostics from #41265715805 confirm desktop/compositor/input and storage tests, but report no supported network device. The smoke gate's pass is not NIC-driver certification.
- Current stable release still reflects older commit `3ba0dbe` (digest `c80f...`) rather than latest-main versioned image `2811260` (digest `eea7...`). PR #38 must pass the full boot gate and then a post-merge main run must republish/verify the stable asset and notes.

## Final evidence update — 2026-11-04: merged release fix and verified publication

- PR #38 merged as `84f8a5cf23e03098419d92231a25908174e3c21f`. `.github/workflows/build.yml` now uses non-cancelling per-ref concurrency and a latest-main SHA guard after immutable versioned-ISO verification and before stable alias/final-note mutation. `tools/test_release_publish_guard.py` passed in candidate and post-merge CI.
- Candidate Build #41574953029 (PR) and #41574947638 (push) both **SUCCESS**; Stage 1 Scheduler #41574953139 (PR) and #41574947653 (push) both **SUCCESS**. Full Build steps passed, including release/diagnostic/boot/scheduler/process regressions, native build, clean `make check`, kernel/ISO checks, repeated QEMU, SMP4, NX-off, failed-IPI, scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO and production boot smoke. PR publication was skipped as intended.
- Exact post-merge main SHA `84f8a5cf...`: Build #41766774251 **SUCCESS**; Stage 1 Scheduler #41766774267 **SUCCESS**. Main Build completed all above gates and published the release.
- Main release job explicitly reports: `stable release ISO matches the boot-tested production ISO`, SHA-256 `297ac5218d9c4e9b4b59cb85638a087fb2633a569c91bd40b8dc23e0e7a6016e`. GitHub Release metadata reports the same digest and 12,369,920-byte size for `zeroos-84f8a5c.iso` and mutable `zeroos.iso`; release notes name `84f8a5c`. This closes the prior stable-alias mismatch for the verified release.
- QEMU production serial shows RTL8139 attach, DHCP lease `10.0.2.15`, and first-hop ARP resolution. This does not certify physical NICs or the Lenovo G560.
- Remaining: 600-second scheduler soak, physical hardware/device matrix, PR #37 GS return-path correction/review, PR #36 range-unmap review, and later storage recovery/driver/security/desktop/browser/media/AI/compatibility requirements. No completion estimate increase.

## Latest follow-up — 2026-11-04: exact current release verified

- Latest tested main snapshot: `9d77ad3befb6c782b548020d67d6af38401533b2`. Build #41767825881 and Stage 1 Scheduler #41767825887 both **SUCCESS**.
- Main Build passed release regression, diagnostic retention, fail-closed QEMU gate, scheduler affinity, process-parent/API-pointer/user-copy regressions, native build, clean `make check`, ISO verification, repeated QEMU variants, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO, production boot smoke and release publication.
- The workflow log reports a successful stable-vs-production byte comparison with SHA-256 `cebb728732f1cd04e2058182842e53c5d988cc0463fc7bb2ac4b8217314da413`. Release API metadata reports that same digest and 12,369,920-byte size for `zeroos-9d77ad3.iso` and `zeroos.iso`; notes name `9d77ad3`.
- QEMU production serial confirms RTL8139 attach, DHCP lease `10.0.2.15`, and gateway ARP resolution. Do not extend this to physical hardware certification.
- The final documentation-only follow-up skips CI and does not change the OS code or the published image. Remaining: 600-second scheduler soak, physical G560/device matrix, PR #37 GS return-path source gap, PR #36 range-unmap review, and later driver/security/recovery/desktop/browser/media/AI/compatibility work. No completion increase.

## Evidence update — 2026-11-05: complete GS ownership on direct frame resume (candidate)

- Current `main` HEAD is `49eb15d2aad3e96bb67efe9808c25ac40937e756`, a documentation-only `[skip ci]` commit. The latest OS-bearing snapshot is `9d77ad3befb6c782b548020d67d6af38401533b2`; Build #1748 / run `41767825881` and Stage 1 Scheduler #169 / run `41767825887` both completed successfully.
- Build #41767825881 passed existing source regressions, native x86-64 build, clean `make check`, kernel/ISO verification, repeated QEMU boot, SMP4, NX-disabled and failed-IPI boots, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO, production desktop/network smoke, diagnostic preservation and GitHub Release publication.
- Release API metadata reports versioned `zeroos-9d77ad3.iso` and stable `zeroos.iso` with the same SHA-256 `cebb728732f1cd04e2058182842e53c5d988cc0463fc7bb2ac4b8217314da413` and size 12,369,920 bytes. The main Build log confirms the stable asset was downloaded and byte-compared with the production ISO; release notes identify `9d77ad3`.
- Existing PR #37 candidate `cb92e9b9aa944bfaaa5be8dbce48800bc193494e` passed Build #41573450851 and Stage 1 Scheduler #41573450849. It establishes GS ownership in `boot/isr.S:isr_common`, but source review found that its separate cooperative `kernel/context.S:.Lresume_frame` path can also resume a saved Ring-3 interrupt frame via `iretq` without selecting the target GS state.
- Candidate branch `fix/complete-gs-frame-resume-20261105` ports the reviewed GS entry/return changes onto current main and adds `cpu_interrupt_gs_prepare_frame()`: it verifies that kernel per-CPU GS is active and selects user GS only for a Ring-3 target immediately before the direct frame restore. No C call follows the Ring-3 `SWAPGS`.
- Added source regressions for the direct `.Lresume_frame` call order and fail-closed target-CPL selection; the Build workflow runs `python3 tools/test_interrupt_gs_entry.py` before toolchain installation. The exact new candidate head has not yet completed CI/QEMU; no new boot pass is claimed.
- PR #36 range-unmap preflight remains a separate unmerged candidate. The 600-second scheduler soak and physical Lenovo G560/device matrix remain outstanding. QEMU RTL8139/DHCP evidence does not certify a physical NIC. Browser/media/AI/compatibility remain roadmap work.
- Overall completion estimate is unchanged; source assertions and documentation do not earn feature-completion credit.


## Candidate validation correction — 2026-11-05

- First exact-head Build #41960677907 stopped at `Verify Ring-3 interrupt GS ownership`: the inherited regression expected `timeout --kill-after=5s`, but current-main `tools/boot_test.sh` used plain `timeout`. This was a test/harness contract mismatch, not a compiler or guest-kernel failure; build and all later QEMU steps were skipped in that run.
- The candidate now ports the bounded QEMU termination behavior into `tools/boot_test.sh`: `timeout --kill-after=5s` and explicit acceptance of timeout status 124 or forced-kill status 137. This prevents a paused `-no-shutdown` QEMU process from hanging the boot gate and makes the existing regression match the actual harness.
- The updated exact-head Build/QEMU run must still complete. No native build, QEMU boot, storage or production-smoke pass is inferred from the failed first run.


## Candidate validation correction — second CI attempt (2026-11-05)

- Build #41960835677 stopped in `Verify QEMU boot gate fails closed`, before native build or QEMU. The newly bounded timeout command added `--kill-after=5s`, but the test's fake `timeout` executable treated that option as the duration and attempted to execute `1s`; the regression then saw the wrapper's traceback instead of the expected exit diagnostic.
- Updated `tools/test_boot_gate_fail_closed.py` to strip the optional `--kill-after=...` argument before invoking its fake child, match the revised 124/137 diagnostic, and add a case proving forced-kill status 137 is accepted only as a timeout outcome while boot milestones are still mandatory.
- The next exact-head Build must rerun both the fail-closed boot-gate suite and the GS ownership suite before the compiler/build/QEMU stages. No kernel build or QEMU result is claimed for Build #41960835677.

## Current-main evidence and Multiboot2 handoff range — 2026-11-05

- Current reviewed main SHA: `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`.
- Candidate Build #41963710252: job completed SUCCESS. Verified steps include clean `make check`, kernel/ISO verification, repeated QEMU boot, scheduler panic diagnostics, q35 AHCI + NVMe persistence over two boots, production ISO generation, and production desktop/network smoke. GitHub Release publication was skipped because the run was PR-triggered.
- Stage 1 Scheduler #41963710086: completed SUCCESS. This is candidate evidence; a separate post-merge main push run was not returned by the available workflow-run lookup.
- Current-main combined-status lookup returned no entries. Treat post-merge main CI as unverified, not failed and not passed.
- Current main's stable release asset has not been independently compared with a production ISO from `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`; release publication remains an open gate.
- Boot parser defect found in `kernel/memory.c`: the Multiboot2 information-block start was incorrectly capped at 16 MiB. The boot identity map covers 1 GiB and the allocator's supported physical window is 512 MiB. The 16 MiB cap belongs on `total_size`, not on the starting physical address.
- Candidate branch `fix/multiboot-info-window-20261105` separates aligned start-address validation from the 16 MiB size limit, checks the full block fits within the 1 GiB identity map while clipping allocator reservations to the first 512 MiB, adds a boot-time boundary self-test (32 MiB start, final identity-mapped page, invalid alignment/size/window cases), and reserves the parsed block.
- New host/source regression: `tools/test_multiboot_info_range.py`; Build workflow invocation is before toolchain installation. New required guest marker: `ZEROOS: Multiboot2 info range policy self-test passed.`
- Exact candidate CI/QEMU for this change is pending. Until it completes, the change is implemented on the candidate branch but not boot-certified.
- Remaining release gates: post-merge main workflow, stable ISO byte comparison for current main, 600-second scheduler soak, and physical hardware certification. Do not equate QEMU RTL8139/DHCP with physical NIC support.

## PR #40 first-run failure and correction — 2026-11-05

- Build #1770 failed only in the new `Verify Multiboot2 information range handling` step. It stopped before toolchain installation, kernel release build, `make check`, and QEMU; no boot result can be inferred from this run.
- The failing assertion required the runtime boundary self-test to cover a 17-byte, non-8-byte-aligned Multiboot2 total size. The C self-test initially omitted that case. The candidate now includes it, and the Python assertion normalizes whitespace.
- Stage 1 Scheduler #203 completed SUCCESS on current PR tip `7043444b45c5cd068651b7a2bb054851ae5d18cb`, including native kernel build and Stage 1 certification. Build #1782 for that tip remains pending with no job started; Build #1770 is the earlier regression failure. The Stage 1 pass does not substitute for full release/QEMU validation.
- Corrected candidate head: `c2010a2175ea6f73b0057143def8d4172fc54d65`. Exact-head Build/QEMU retry is pending. PR #40 is not merge-ready until the full required gate passes.
## Latest PR #40 workflow snapshot — 2026-11-05

- Stage 1 Scheduler #203 completed SUCCESS on PR tip `7043444b45c5cd068651b7a2bb054851ae5d18cb`, including native kernel build and Stage 1 certification.
- Build #1770 failed at the new Multiboot2 regression before compiler installation and QEMU; the missing 17-byte runtime case and formatting-sensitive assertion were corrected.
- Build #1782 was cancelled during PR close/reopen. Latest Build #1789 for docs tip `beaba6139cc06426ce5dc0243f6978a48e842e1f` remains pending with no job started. Stage 1 #209/#210 had not both completed at last lookup.
- No full Build, clean `make check`, QEMU boot, storage, or production smoke pass is established for the corrected PR #40 head. Do not merge until a completed exact-head Build passes.
- Current main post-merge CI and stable ISO verification remain separate release gates.
## Final candidate-head validation snapshot — 2026-11-05

- Code/test head: `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99`. Multiboot2 info start is checked against the 1 GiB identity map; total size is capped/aligned at 16 MiB; `reserve_range()` clips reservations to the allocator's first 512 MiB.
- Build #1810 was pending with no job started; Build #1809 was cancelled. Build #1770 failed in the earlier version of the new regression before toolchain installation/QEMU; the missing 17-byte size-alignment case was added afterward.
- Stage 1 #230's native kernel build and scheduler certification steps both completed SUCCESS, but the overall workflow conclusion was CANCELLED. Stage 1 #231 remained pending with no job started.
- No completed full Build/QEMU/storage/production-smoke result exists for the final candidate. Local clone was blocked by DNS and local QEMU is unavailable.
- Keep PR #40 unmerged until a completed exact-head Build passes the new regression, native release build, clean `make check`, QEMU boot matrix, storage, and production smoke.
## PR #40 latest CI result — 2026-11-05

- Stage 1 Scheduler #231 completed SUCCESS on code/test head `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99`: native x86-64 kernel build and Stage 1 scheduler certification both passed.
- Build #1810 was cancelled during overlapping PR validation events. Latest Build #1816 for docs tip `9c1d3b1d5d9fc04c0857056b2fe5dea6a0cd9928` was pending with no job started at last lookup.
- The corrected Multiboot2 source regression has not yet completed in a successful Build workflow. Full QEMU boot, storage persistence, production ISO and desktop smoke remain unverified for this candidate.

## 2026-11-06 — Multiboot2 handoff-range fix merged (PR #40)

- Merge commit: `f20ea855fc30baf54cdc5d45915d357266f2ae6e`.
- The new `tools/test_multiboot_info_range.py` regression passed in candidate Build #1822 (run ID `41968388714`). The required guest milestone is `ZEROOS: Multiboot2 info range policy self-test passed.`.
- Build #1822 job completed SUCCESS and passed all listed source regressions, native `make`, clean `make check`, kernel/ISO verification, repeated QEMU boot, scheduler fault diagnostics, two-boot q35 AHCI/NVMe persistence, production ISO generation, and production desktop/network smoke. The release-publication step was skipped on the PR event by design.
- Stage 1 Scheduler #243 (run ID `41968388659`) completed SUCCESS, including native x86-64 build and Stage 1 scheduler certification.
- Evidence class: **candidate BUILD + QEMU + STORAGE + production-smoke** for the final PR tree before merge. This is not a post-merge main push result and does not certify physical hardware.
- The combined-status lookup for merge commit `f20ea855fc30baf54cdc5d45915d357266f2ae6e` returned no entries. The connector's commit-workflow lookup returns PR-triggered runs only, so exact post-merge main CI remains unverified.
- Release blocker: the PR run skipped GitHub Release publication. The previously recorded stable ISO comparison was for older commit `9d77ad3`; verify the live `zeroos.iso` against the production ISO from a successful post-merge main run before declaring the current release aligned.
- Other open validation: 600-second scheduler soak and physical G560/device certification. Do not increase stage or overall completion percentages.


## 2026-11-07 — main Build #1823 and release-alias check

- Latest main ref: documentation HEAD `9a0d4d30d5cef5ca4842033c6a75abd589b1c93b`; latest code-bearing commit: `f20ea855fc30baf54cdc5d45915d357266f2ae6e`. The compare endpoint reports the 12 intervening commits touch only `MASTER_INDEX.md`, `VALIDATION.md`, `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`, and `ZEROOS_MASTER_ROADMAP.md`.
- Push workflow Build #1823 (`42152327282`) on `f20ea855`: SUCCESS. The job step summary records PASS for source regressions, native build, clean `make check`, artifact validation, repeated QEMU boot, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, production desktop smoke, and release-artifact upload/publication steps.
- The release log records: `skipping stable release update for stale main commit f20ea855...; main is 9a0d4d30...`. The immutable versioned asset was verified, but the stable alias was not changed.
- GitHub Release metadata: versioned `zeroos-f20ea85.iso` SHA-256 `e40ac5276a83dc24f45866024a2871aa1ce7b6eaafc3dda64a4e22e9bee764d2`; stable `zeroos.iso` SHA-256 `ef092a8c9cb2c7b98ec8af20ce53239b8d3b36cc4525ee833ef94376e2404e53` (same digest as `zeroos-c3c4eb6.iso`). Release notes still point to `c3c4eb6`. Therefore the current stable alias is not verified as the latest main code image.
- Candidate release-guard correction allows only documentation-only advances (`docs/**`, `**/*.md`) and still rejects any other changed path. The regression test creates a temporary Git history and verifies both cases. This candidate has not yet passed GitHub Actions; no merge is authorized by this snapshot.
- Post-merge acceptance: successful push Build for the merged main SHA; inspect QEMU/storage/desktop step conclusions; download both versioned and stable ISO; compare each with the production ISO; verify release notes name the same code-bearing commit.
- Physical Lenovo G560/device matrix and 600-second scheduler soak remain unverified. No overall completion increase.


## 2026-11-08 — merged release guard and post-merge gate

- PR #41 merged as `fff32e9b35fa61f1911d43d45fc1b99aabfbdd57`. It changes only the stable-release freshness predicate, its regression test, and master documentation; no kernel behavior changed.
- Candidate Build #1826 / run `42332516298` and push Build #1825 / run `42332496757` both completed SUCCESS. The exact job summaries show success for release guard regression, diagnostics/QEMU gate regressions, Multiboot2 regression, native build, clean `make check`, three standard QEMU boots with all 104 milestones, SMP4, NX-disabled, failed-IPI, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO, and production desktop/network smoke. The PR release-publication step was skipped by its event condition, as expected.
- Stage 1 Scheduler #247 / run `42332516393` and #246 / run `42332496715` completed SUCCESS.
- Post-merge main Build #1827 / run `42442854152` was still `in_progress` at last inspection; Stage 1 Scheduler #248 / run `42442854128` completed SUCCESS. The candidate runs are not substitutes for this main run.
- The release API was queried after merge. At that point `zeroos.iso` still had SHA-256 `ef092a8c9cb2c7b98ec8af20ce53239b8d3b36cc4525ee833ef94376e2404e53` and notes still said `c3c4eb6`; this is older than the verified `zeroos-f20ea85.iso` asset (SHA-256 `e40ac5276a83dc24f45866024a2871aa1ce7b6eaafc3dda64a4e22e9bee764d2`). Current stable-release alignment remains OPEN until Build #1827 completes publication and the downloaded stable/versioned assets are byte-compared with its production ISO.
- The new release guard permits a build SHA to publish after documentation-only main commits, but continues to skip if any non-documentation path changed. The main run must show the exact guard decision, versioned ISO comparison, stable ISO comparison, and final release-note update before the release blocker is closed.
- 600-second scheduler soak and physical G560/device certification remain unverified. No completion estimate increase.


## 2026-11-09 — post-merge main release and boot evidence

- **Main Build #1827** (run `42442854152`, commit `fff32e9b35fa61f1911d43d45fc1b99aabfbdd57`): SUCCESS. The job-step API reports success for the release-policy, diagnostic-retention, QEMU fail-closed, scheduler-affinity, GS-ownership, process-pointer/user-copy/range-unmap, and Multiboot2 regressions; native build; reproducible release gate; kernel-image verification; boot test; scheduler panic-diagnostics; AHCI/NVMe two-boot persistence; production ISO; production desktop/network smoke; and release publication.
- **Main Stage 1 Scheduler #248** (run `42442854128`): SUCCESS. Compiler/binutils setup, native x86-64 kernel build, and Stage 1 scheduler certification all completed successfully.
- The Build #1827 release log records the documentation-only freshness decision and the final stable-ISO comparison. The versioned `zeroos-fff32e9.iso` and mutable `zeroos.iso` assets are both 12,369,920 bytes with SHA-256 `18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a`. Release notes identify `fff32e9`. This closes the stable-alias mismatch for the exact production ISO from Build #1827; it does not certify physical hardware or an installer.
- The latest `main` documentation head `1b2caeb7` is a `[skip ci]` documentation-only successor to the release-tested code commit. No executable kernel changes occurred after `fff32e9`; the kernel-source baseline remains `f20ea855`.
- **New candidate (not yet validated):** `tools/boot_test.sh` accepted statuses 124/137 without proving that GNU `timeout` had reached the requested observation deadline. The candidate requires the `timeout --verbose` TERM-at-deadline marker before accepting boot milestones and preserves `timeout.log`. Regression tests simulate early status 124 and 137 and require rejection. Wait for the exact PR Build before claiming the new guard passes; no new QEMU boot is claimed for this candidate.
- Remaining release/product gates: run the 600-second four-vCPU scheduler soak; physical Lenovo G560 and device matrix; crash/power-cut recovery and physical storage validation; real NIC/USB/graphics support. Browser/media, Windows/Android compatibility, and full AI execution remain later-stage work.



## 2026-11-09 — first boot-timeout candidate CI correction

- Candidate PR #42 Build #1829 (run `42558109355`) and PR Build #1830 (run `42558124850`) stopped before compiler installation/native build/QEMU at the existing `tools/test_interrupt_gs_entry.py::test_qemu_boot_timeout_force_kills_paused_emulator` source assertion.
- The failure was an outdated test expectation for the exact command string. The candidate correctly added `LC_ALL=C timeout --verbose` and the deadline TERM-marker check, but the cross-suite GS/boot regression still asserted the previous unprefixed `timeout --kill-after=5s` command.
- Updated the cross-suite regression to assert the new verbose command, the retained timeout log, and that the deadline marker is checked before serial milestones. Removed an unused test-module import and clarified fresh-log comments.
- This is a test-contract mismatch, not a kernel compile, guest boot, or QEMU failure. No native build or QEMU result is claimed for Build #1829/#1830. A new exact-head Build is required.


## 2026-11-09 — merged QEMU observation-deadline validation

- PR #42 merged as 1a57d5cebe0e1eff87fd10450be841708de4e01d. The change is in the boot-test harness and regressions, not kernel source.
- Candidate exact head 3f36bb5e0eb9de9bcd16df39f912f382a37716b2: Build #1833 / run 42558262851 and Build #1834 / run 42558267310 both SUCCESS. Their exact job-step summaries show PASS for the fail-closed QEMU regression, native x86-64 build, reproducible release gate, kernel-image verification, boot test, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and production desktop/network smoke. PR-event release publication was skipped as expected.
- tools/test_boot_gate_fail_closed.py: 7 tests passed in Build #1833. The complete source-regression sequence also passed. Stage 1 Scheduler #254 / run 42558262771 and #255 / run 42558267278 both passed.
- QEMU evidence from Build #1833: boot iterations 1/3, 2/3 and 3/3 each report all 104 milestones present with no failure markers, plus 32-bit entry and long-mode markers. Final summary: boot_test: PASS - 3/3 boots reached every milestone.
- Artifact zeroos-boot-diagnostics ID 13648807591 contains a fresh timeout.log with GNU timeout's deadline TERM marker. The guard checks this marker before evaluating serial milestones; early 124/137 regression cases fail closed.
- Post-merge main Build #1835 / run 42560302805 on 1a57d5d remains in progress at the reproducible release gate. Main Stage 1 Scheduler #256 / run 42560302640 passed. Full post-merge QEMU/storage/desktop/release conclusions remain pending.
- The last fully verified stable/versioned release pair is still for fff32e9, both SHA-256 18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a. The stable alias has not yet been verified for 1a57d5d.
- Physical G560/device certification and the 600-second scheduler soak remain unverified. No completion percentage increase.

## 2026-11-09 — post-merge main acceptance

- Main Build #1835 / run 42560302805 completed SUCCESS on 1a57d5d. Main Stage 1 Scheduler #256 / run 42560302640 completed SUCCESS.
- Exact Build #1835 job-step conclusions are SUCCESS for the fail-closed QEMU regression, all existing source regressions, native x86-64 build, reproducible release gate, kernel-image verification, boot test, scheduler panic-diagnostics, storage persistence, production ISO, production desktop/network smoke, artifact retention and release publication.
- Boot log: 3/3 QEMU iterations passed all 104 milestones; 32-bit entry and long-mode markers present on each. Artifact 13649770651 contains timeout.log with the supervisor's deadline TERM marker.
- Storage artifact 13649770651 contains serial-disk1.log and serial-disk2.log. Both logs show SATA/NVMe discovery, driver tests, /data persistence counters 1 and 2, persistent-file validation, Ring-3 fsync probe and Stage 3 completion; no panic/failure markers. The storage step concluded SUCCESS. A transient ERR-trap diagnostic appears between sequential boots; retained per-boot logs establish the actual result.
- Production QEMU smoke reached the interactive desktop session, attached RTL8139, obtained DHCP 10.0.2.15 and resolved the first-hop gateway. This does not establish physical-device compatibility.
- Release log confirms main advanced only through documentation files after the tested SHA and permitted publication of 1a57d5d. Versioned asset zeroos-1a57d5c.iso and stable zeroos.iso are each 12,369,920 bytes with identical SHA-256 082bd06046aad31f8f9d2d39b20b5361b46d0a44cd39ddda26bff07a321e58cd. Release notes identify 1a57d5c.
- The ISO verifier's optional pycdlib cross-check was unavailable and produced a generic warning; the actual QEMU boot gate passed 3/3. Do not treat the optional-tool warning as a boot failure.
- Closed: post-merge main boot/release verification for 1a57d5d. Open: 600-second scheduler soak, physical G560/device matrix, physical storage recovery/power-cut validation, and actual USB/graphics/NIC hardware support. No completion percentage increase.

## 2026-11-10 — current main review and ordered-writeback candidate

- Reviewed `main` HEAD `e1392c094e1ea58594cee6907001858fec361f96`. The latest code-bearing commit is `1a57d5cebe0e1eff87fd10450be841708de4e01d`; subsequent commits in the inspected history are documentation-only.
- Current main Build #1835 / run `42560302805`: SUCCESS. Main Stage 1 Scheduler #256 / run `42560302640`: SUCCESS. Build #1835 reports native build and clean `make check`, 3/3 QEMU boots with all 104 milestones, scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO, production desktop/network smoke, and release publication all successful.
- Stable `zeroos.iso` and versioned `zeroos-1a57d5c.iso` are both 12,369,920 bytes with SHA-256 `082bd06046aad31f8f9d2d39b20b5361b46d0a44cd39ddda26bff07a321e58cd`. The release is a GRUB/SeaBIOS legacy-BIOS El Torito live ISO; it is not a disk installer.
- New review finding: `zj_commit_locked` ignored ordered page-cache writeback errors before writing the metadata journal. This violates the ordered-data commit contract and can expose metadata for data that did not reach storage.
- Candidate correction: propagate the first ordered writeback error, abort the ZJFS transaction before journaling, and force the filesystem read-only. Runtime regression injects EIO at the precise allocated data-block LBA and checks that the transaction is not committed and the file is absent after remount. Source regression and new boot milestone are wired into Build CI.
- **Candidate branch CI and QEMU are pending.** The new source and runtime regressions are not yet counted as passed; the main evidence above remains the only accepted release evidence.
- Open gates: 600-second/four-vCPU scheduler soak; physical G560 and device matrix; physical power-loss/recovery and USB/graphics/NIC certification; clean ACPI S5 shutdown. No completion percentage increase.

## 2026-11-10 — current main review and ordered-data durability barrier candidate

- Reviewed `main` HEAD `3f42def2a0695c53f6d9b6d37d807ce627feaae0`. PR #43 is closed and its ordered-data writeback error-propagation change is present in main. The tested PR head was `fb1e973b0b41ebeb273c37350bd0bb0d785c1b09`; comparing it to the main merge commit reports one additional commit and no changed-file delta.
- PR Build #1837 (run `42747010883`, head `fb1e973b0b41ebeb273c37350bd0bb0d785c1b09`) and Stage 1 Scheduler #258 (run `42747011119`) completed successfully. Build #1837's successful steps include the new ordered-writeback source regression, native x86-64 build, reproducible release gate, kernel/ISO verification, the three-boot QEMU gate (105 required milestones), scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO generation and production desktop/network smoke. The GitHub Release publication step was skipped because this was a PR run.
- The post-merge push-triggered main workflow for `3f42def2a0695c53f6d9b6d37d807ce627feaae0` was not returned by the available commit-workflow/status queries. Do not label post-merge main CI as passed based on the PR run. The last release snapshot recorded in the repository documents remains `1a57d5c`; a release for `3f42def2a0695c53f6d9b6d37d807ce627feaae0` has not been verified in this review.
- Additional storage-integrity finding: ordered page-cache writeback completion does not itself prove data reached stable media. The commit protocol needs a device FLUSH barrier after all ordered data writes complete and before any journal metadata/commit record is submitted. The later journal FLUSH cannot guarantee that ordering if the device reorders volatile-cache writes.
- Candidate branch `fix/zjfs-ordered-data-flush-barrier-20261110` adds that pre-journal FLUSH, aborts/read-only on barrier failure, injects EIO into the first FLUSH in a RAM-disk runtime test, and verifies after remount that the uncommitted file is absent. A source-contract regression and required QEMU boot milestone are included. Historical pre-merge status; superseded by PR #44, main Build #1855 and the verified stable ISO.
- Open gates remain: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and device matrix; physical power-loss/recovery; USB/graphics/NIC certification; clean ACPI S5 shutdown. Overall estimate remains ~43%; no completion percentage increase.

## 2026-11-10 — PR #44 merged; main CI and stable ISO verified

- PR #44 was squash-merged as `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`. The latest code-bearing main commit is `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`; subsequent documentation updates do not change executable code.
- Main push Build #1855 (`42752361937`) completed successfully. Main Stage 1 Scheduler #276 (`42752361843`) completed successfully. The Build job passed the source regressions, native x86-64 build, reproducible release gate, kernel-image verification, QEMU boot test, scheduler panic-diagnostics fault certification, two-boot AHCI/NVMe persistence, production ISO generation, production desktop/network smoke, artifact preservation and GitHub Release publication.
- The main Build log records that main had advanced only through documentation files and that it published the boot-tested code snapshot `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`. It ends with: `stable release ISO matches the boot-tested production ISO`.
- The main boot-diagnostics artifact was downloaded and inspected: 3/3 normal QEMU boots reached all 106 required milestones; the new ordered-data FLUSH-EIO self-test marker is present; the four-vCPU log reports 4 CPUs online and scheduler certification passed.
- The eight-round crash/power-cut matrix passed. Round 2 explicitly exercised the torn journal-superblock fallback (`journal superblock invalid; checking descriptor/commit`) and recovered with fsck clean. All eight rounds report recovered/fsck clean.
- AHCI/NVMe two-boot persistence passed: the /data counter advanced from 1 on boot 1 to 2 on boot 2; both runs emitted the persistence-check and Stage 3 completion markers. Production desktop/network smoke passed.
- Release assets `zeroos-100c8e2.iso` and `zeroos.iso` are both 12,374,016 bytes and have identical SHA-256 `4628a75807bb9a074ce48eaf8e627997fd86b9c33c63201d66dacc785b498e80`. The Build release artifact's extracted production ISO independently hashes to the same value. Release notes identify commit `100c8e2` and describe a legacy BIOS El Torito live session; there is no disk installer.
- Candidate Build #1851 initially failed in crash round 2 because a torn journal-superblock write caused recovery to return `-SE_UCLEAN`. Descriptor/commit fallback recovery was added; Build #1854 passed the complete candidate matrix, and main Build #1855 then passed and published the verified image. Preserve this failed-run/correction history.
- No P0 build/boot/stable-release blocker remains for this snapshot. Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and device matrix; physical power-loss/recovery; USB/graphics/NIC certification; clean ACPI S5 shutdown; and a disk installer if installation (rather than live boot) is required.
- Overall completion estimate remains ~43%. No completion credit is assigned for CI or release-pipeline work.


## 2026-11-10 — current open engineering queue

Open PRs remain, but their branches are stale and not merge-ready. Ahead/behind counts below are measured against the code-bearing main commit 100c8e2; later documentation-only commits are excluded:

| PR | Workstream | Ahead | Behind | Current action |
|---|---|---:|---:|---|
| #26 | Stage 1 QEMU boot evidence | 6 | 52 | Rebase; retain only still-missing evidence |
| #27 | Scheduler certification | 1 | 51 | Reconcile with main; do not merge stale snapshot |
| #9 | Repeated-boot SMP/storage stress | 4 | 244 | Rebase selectively |
| #14 | Kernel/runtime hardening | 7 | 137 | Isolate individual fixes and retest |
| #23 | Release-note ordering | 16 | 84 | Reconcile; main Build #1855 already published verified notes/assets |
| #4 | Storage/device/desktop stack | 10 | 343 | Do not merge wholesale; review per subsystem |
| #32 | Process-parent documentation | 4 | 34 | Documentation reconciliation only |
| #25 | Current-main evidence docs | 3 | 52 | Superseded documentation; close or rebase after review |
| #8 | Shell/platform activation | 147 | 244 | Major staged rebase required |
| #6 | Pipe semantics | 19 | 343 | Rebase and rerun IPC tests |

The release pipeline itself is no longer a P0 blocker for code snapshot `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`: main Build #1855 verified and published the stable/versioned ISO pair at SHA-256 `4628a75807bb9a074ce48eaf8e627997fd86b9c33c63201d66dacc785b498e80`. The open #23 branch is therefore a reconciliation item, not evidence that publication is currently broken.

## 2026-11-10 — post-merge main build and stable ISO verification

- Latest code-bearing main merge is `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651` (PR #44, ZJFS ordered-data FLUSH barrier and torn journal-superblock recovery); subsequent main commits in this review are documentation-only.
- Post-merge main Build #1855 (run `42752361937`) completed **successfully** on exact code-bearing commit `100c8e2`. Completed steps include source regressions, native x86-64 build, reproducible release gate, kernel image verification, QEMU boot test, scheduler panic diagnostics, two-boot AHCI/NVMe storage persistence, production ISO build, production desktop/network smoke, production artifact upload, and GitHub Release publication. Main Stage 1 Scheduler #276 (run `42752361843`) also completed successfully on the same commit.
- The `zeroos-bootable` release now contains `zeroos-100c8e2.iso` and stable `zeroos.iso`, each 12,374,016 bytes with identical SHA-256 `4628a75807bb9a074ce48eaf8e627997fd86b9c33c63201d66dacc785b498e80`. Release notes identify `100c8e2`, GRUB/El Torito legacy BIOS boot, and a live session; there is no disk installer. This closes the post-merge CI and stable-ISO P0 blockers for the current code-bearing main snapshot.
- Candidate PR #46 (`fix/block-flush-inflight-barrier-20261110`) addresses a block-layer ordering defect: a dispatched FLUSH was removed from `flush_waiting`, allowing later requests to become eligible while it remained in-flight. Current PR head is `4b7e8a6215fd03da62faa99e0c473c7cbd46a48c`. Stage 1 Scheduler #301 passed on this exact head; Build #1880 (run `42754005097`) is pending, while the earlier pre-rebase Build #1872 (run `42753158241`) reached QEMU boot but has not produced a final result. The source regression passed on the earlier code-equivalent head before one additional source assertion was added; exact-current-head source/build/QEMU/storage/production validation remains pending. Do not merge until Build #1880 completes successfully.
- Remaining release/engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and physical SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/recovery; clean ACPI S5 shutdown. Existing broad PRs #26/#27/#14/#9/#8/#6/#4 remain heavily diverged and require selective rebase/review rather than blind merge. Overall estimate remains ~43%; no completion percentage increase for CI or documentation work.



## 2026-11-11 — main-branch storage ordering and release validation

| Check | Evidence | Result |---|---|---|
| Block FLUSH source regression | Build #1899 / #1900, exact head `8e69f8f` | PASS |
| Block FLUSH runtime self-test | Required serial milestone in the 107-milestone boot set | PASS |
| Storage persistence gate fail-closed regression | Build #1899 / #1900 | PASS |
| Boot diagnostic trap regression | Build #1899 / #1900 | PASS |
| Native x86-64 build | Main Build #1901, commit `1af592d` | PASS |
| Reproducible local release gate | Main Build #1901 | PASS |
| Kernel image verification | Main Build #1901 | PASS |
| Repeated QEMU boot | Main Build #1901: 3/3, 107 milestones each | PASS |
| SMP4 / NX-disabled / failed-IPI / panic diagnostics | Main Build #1901 | PASS |
| AHCI + NVMe persistence | Main Build #1901: two-boot storage gate | PASS |
| Production ISO build | Main Build #1901 | PASS |
| Production desktop/network smoke | Main Build #1901 | PASS |
| Main Stage 1 Scheduler | #322, exact commit `1af592d` | PASS |
| Stable release publication | Main Build #1901 | PASS |

Main Build: https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/42952878802  
Main Stage 1: https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/42952878772  
Candidate Build #1900: https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/42951257089  
Candidate Build #1899: https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/42951248737  
Merged PR #46: https://github.com/priyanshagrahari54-blip/zeroos/pull/46

The stable `zeroos.iso` and versioned `zeroos-1af592d.iso` are both 12,374,016 bytes and match at SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. Release notes identify code snapshot `1af592d`, legacy BIOS El Torito boot, and a live session (no disk installer).

The ISO verifier continues to emit a generic one-warning summary; QEMU's three successful boot iterations are separate, direct evidence that the image boots in the configured emulator. Physical hardware compatibility remains unverified.

Open P1/P2 validation: 600-second/four-vCPU scheduler soak; physical Lenovo G560, SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/recovery; clean ACPI S5 shutdown. A separate code-review follow-up remains for duplicate block completion accounting in `block_complete()`; it is not included in PR #46.


## 2026-11-11 — latest main verification and duplicate-completion candidate

- Latest main HEAD is `af626f1e802f0c76bb87cb3f6e18392bf6c2c24a`; it is a documentation-only successor to code-bearing merge `1af592d300e648ffddb7e76f644d28d9156c34fb` (PR #46).
- Main Build #1901 (run `42952878802`) and Stage 1 Scheduler #322 (run `42952878772`) completed successfully on `1af592d`. The Build log reports 3/3 QEMU boots with 107/107 milestones each, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, two-boot AHCI/NVMe persistence, production ISO, production desktop/network smoke, and successful release publication.
- The versioned `zeroos-1af592d.iso` and stable `zeroos.iso` are each 12,374,016 bytes and have identical SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. Release notes identify `1af592d` and state legacy BIOS El Torito live session; no disk installer.
- **New candidate:** `fix/block-duplicate-completion-guard-20261111` addresses a race in `block_complete()`: a second callback can observe `BLOCK_REQ_DISPATCHED` after the first callback has unlinked the request but before `block_finalize_chain()` publishes COMPLETE. The fix verifies list membership, guards the in-flight count, and claims `BLOCK_REQ_COMPLETING` under the device lock. A runtime regression recreates a stale DISPATCHED object after unlink and requires no second accounting or in-flight underflow; a Python source-contract regression and required boot milestone are added.
- Stage 1 Scheduler #325 (push) and #326 (PR) passed on exact candidate code SHA `abac8c3c027416755102d44f2a5301c0be1372a9`. Candidate Build #1904 (push) and #1905 (PR) remain pending and expose no jobs yet. Therefore candidate native full Build, QEMU boot, storage persistence, production ISO and desktop smoke remain unverified. Do not merge or attribute the new milestone to main until the exact candidate Build passes.
- Remaining independent P1/P2 gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/recovery; clean ACPI S5 shutdown. Overall estimate remains ~43%.



## 2026-11-12 — post-merge block completion and boot/release blockers

- PR #47 merged as `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9`. Its runtime stale-completion regression and source-contract check passed in candidate Build #1904/#1905. Candidate evidence: native build and `make check`; 3/3 QEMU boots with 108/108 milestones; SMP4, NX-disabled, failed-IPI and scheduler diagnostics; AHCI/NVMe two-boot persistence (counter 1 then 2); production ISO and desktop/network smoke. Stage 1 #325/#326 passed.
- Main Stage 1 #327/#328 passed on `2dac661`. Main Build #1906/#1907 failed before QEMU at the reproducible `make check` gate. GCC diagnostics point to `tests/crypto_test.c:72:5` and `:101:36`: string literal terminators omitted by fixed-size `uint8_t` arrays, treated as errors by `-Werror=unterminated-string-initialization`.
- Candidate PR #48 changes only crypto test-vector storage/length declarations. Build #1908/#1909 passed `make check` and kernel-image verification; Stage 1 #329/#330 passed. Both full Build runs failed the first QEMU boot: 105/108 milestones absent, serial stops after the Multiboot2 range self-test, QEMU reports #UD then #GP error `0x32` and triple fault at RIP `0x11a5db`. Candidate PR #48 is **not accepted** and remains open. Causality from its test-only change is unproven.
- Failed QEMU diagnostics artifact: run #1909 artifact `13911377252`; serial log ends at the Multiboot2 info-range self-test. The exact failing ELF/link map was not retained, so the RIP is not yet symbolicated against the failing image.
- Stable/versioned release assets remain `zeroos-1af592d.iso` and `zeroos.iso`, 12,374,016 bytes, SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. They match each other but do **not** certify merged code commit `2dac661`. Stable-release freshness is an open P0 blocker.
- Next action: retain the failing kernel ELF and linker map, symbolicate `0x11a5db`, compare early boot memory/GDT state with successful Build #1905, then require a full passing Build/QEMU/storage/production run before merge and stable publication.
- 600-second/four-vCPU scheduler soak, physical G560/device matrix, physical power-loss recovery and ACPI S5 remain unverified. No overall completion increase; estimate remains ~43%.


## 2026-11-12 — exact main and runner-candidate evidence

- Main code commit: `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9`; main documentation HEAD: `52ef007547e06045bf1c07998d78f581de71779c`.
- Main Build #1906 (run `43144281250`) and #1907 (run `43144667493`) both failed at the reproducible `make check` step before kernel-image verification or QEMU. The failed step was `Run reproducible local release gate`; downstream QEMU, storage, production ISO and release steps were skipped. Stage 1 #327/#328 passed.
- PR #48 crypto-test fix commit `1342d6f91a9a8b1869678aa0839ea868b16df05f` removed the GCC warning by using inferred-size arrays, `sizeof(...)-1` lengths and static length assertions. The current PR head `318faf3f16ef3e0f6c40f60365e6a28611feb1f8` additionally pins both CI workflows to Ubuntu 24.04.
- The older PR #48 Build #1909 (run `43144788523`) passed the reproducible host check and kernel-image step, then failed the first QEMU boot. Artifact `13911377252` was inspected: it contains `timeout.log`, `debug.log`, `serial.log`, and `qemu.log`, but no `zeroos.elf` or linker map. QEMU records #UD at RIP `0x11a5db`, #GP error `0x32`, and triple fault. This run was before the current Ubuntu 24.04 pin; it is not evidence against the pinned head.
- The current head's combined-status and PR-workflow lookup returned no entries. Treat exact-head CI as unverified, not passed.
- New candidate change: kernel linking emits `$(BUILD)/zeroos.map`; failure-safe diagnostic artifacts retain the exact ELF, map and ISO for both certification and production images. New `tools/test_boot_image_artifacts.py` checks linker-map generation, artifact paths, always-upload behavior and CI ordering.
- Local validation: `tools/test_ci_runner_image.py` passed against a local fixture reproducing the fetched Ubuntu 24.04 workflow declarations and ordering. GNU ld map-output smoke test and the full pinned-runner Build/QEMU/storage/production gates remain to be completed by CI.
- Stable ISO remains the older `1af592d` image (SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`); it is not verified for `2dac661`. P0 release freshness is open.


## Candidate follow-up — local checks and remaining CI gate

- Commit `e141602158927633f76216d7b85d9e885ba0586b` adds linker-map generation and failure-safe retention of `zeroos.elf`, `zeroos.map`, and `zeroos.iso` for certification and production artifacts, with `tools/test_boot_image_artifacts.py`.
- Passed locally: `python3 -m py_compile` for both new regression scripts; runner-pin regression against a fixture matching the fetched workflow declarations; boot-artifact retention regression against the fetched workflow structure; GNU ld `-Map=` smoke test produced a non-empty ELF and map.
- Not run locally: repository `make check`, QEMU, AHCI/NVMe persistence, production ISO, or desktop/network smoke. No workflow/status was returned for exact candidate commit `e141602`; require full Ubuntu 24.04 CI before merge.
- PR #48 remains open, not mergeable in the current API snapshot, and one commit behind main. Stable release freshness for code commit `2dac661` remains open.


## 2026-11-13 — pinned-runner candidate full Build evidence

- Main HEAD remains `52ef007547e06045bf1c07998d78f581de71779c`; code-bearing main commit is `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9`. Main Stage 1 #327/#328 passed, but main Build #1906/#1907 failed at the host `make check` gate on the Ubuntu 26.04 hosted image before QEMU.
- PR #48 code/test commit `e141602158927633f76216d7b85d9e885ba0586b` was validated by Build #1912 (run `43151270438`, push event) and Stage 1 Scheduler #333 (run `43151270516`). Both completed successfully on the candidate branch pinned to Ubuntu 24.04.
- Build #1912 passed the runner-image, boot-artifact-retention, crypto-vector, block, process, scheduler, storage and boot-gate regressions; native x86-64 build; reproducible `make check`; Multiboot2 verification; QEMU boot gate; scheduler fault diagnostics; AHCI/NVMe two-boot persistence; production ISO generation; and production desktop/network smoke.
- The QEMU log explicitly reports 3/3 boots passing with all 108 required milestones on each iteration. The four-vCPU certification log contains the required 4/4 CPU-online, remote TLB, scheduler, affinity/offline and service lifecycle assertions. NX-disabled and failed-IPI recovery steps completed successfully.
- The retained storage logs show SATA/AHCI and NVMe discovery, destructive QEMU device probes, ZJFS mounts and persistence counters 1 (previous 0) then 2 (previous 1), with the persistence check passing on both boots. The production smoke step passed its desktop-session and RTL8139 attachment assertions.
- Build #1912 artifacts were downloaded and inspected. `zeroos.elf` (499,312 bytes), `zeroos.map` (117,818 bytes), `zeroos.iso` (12,374,016 bytes), serial/timeout/debug/QEMU logs, SMP4/NX logs and both storage-boot logs are present. The timeout log contains the actual TERM deadline marker. This is candidate evidence, not post-merge main evidence.
- The GitHub Release publication step was skipped on the branch push by design. The current stable release still contains `zeroos-1af592d.iso` and `zeroos.iso`, both 12,374,016 bytes with SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`; that image does not certify code-bearing main commit `2dac661`.
- The PR documentation tip `049ee9909706df5cbd3ba2a9ae8e5a467bb0e6b3` is a documentation-only successor to the Build-tested code commit `e141602`. It was one documentation commit behind main before synchronization. The branch has not been merged; require a full Build on the synchronized exact head, then a post-merge main Build and stable/versioned ISO digest equality before closing P0 release freshness.
- The ISO verifier continues to print a generic one-warning summary (`THIS IMAGE WILL NOT BOOT`); do not use that warning as a substitute for guest evidence. The separate QEMU test passed all three iterations. Physical G560 and device compatibility remain unverified.
- Remaining gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560, SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; clean ACPI S5 shutdown. Overall estimate remains ~43%; no completion credit for CI or documentation.


## 2026-11-13 — PR #48 merged; post-merge main validation

- PR #48 was squash-merged as `b37b9542da719cc8dda30d5e08728b73602fe021`. It fixes the RFC 8439 host test-vector declarations (inferred-size arrays, `sizeof(...)-1` lengths, compile-time 114/34-byte assertions), pins both CI workflows to Ubuntu 24.04, emits `zeroos.map`, and retains exact ELF/map/ISO diagnostics for certification and production artifacts. This is build/test/diagnostic infrastructure; it does not change kernel runtime code.
- The synchronized PR head `6143ffa750715d9e2ba2315023e81216570ad106` passed exact-head Build #1913 (push, run `43354185009`) and Build #1914 (PR, run `43354190293`); Stage 1 Scheduler #334/#335 also passed. Both full Build runs passed native build, `make check`, kernel/Multiboot2 verification, QEMU, scheduler fault diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. PR Build #1914 release publication was skipped by policy because it was a PR event.
- The exact candidate QEMU log reports 3/3 boots with all 108 milestones each. The SMP4 log reports 4 CPUs discovered and online and scheduler certification passed. NX-disabled and failed-IPI recovery checks passed. The two storage serial logs report `/data` counter 1 (previous 0) and 2 (previous 1), with clean-unmount/remount persistence checks passing on both boots. No panic or triple-fault marker appears in the retained serial logs.
- Candidate Build #1914 artifacts were downloaded and inspected: boot diagnostics contain the 499,312-byte ELF, 117,818-byte linker map, 12,374,016-byte ISO, serial/timeout/debug/QEMU logs, SMP4/NX logs and both storage boot logs. The timeout log contains the actual GNU timeout TERM-deadline marker. The candidate production ISO SHA-256 is `26ebd351cd758f814ec83a5f1f9d7f8b721c26d76d1494fa2a2e10d745e03356`; this is a CI artifact, not yet the mutable stable release asset.
- Post-merge main Stage 1 Scheduler #336 passed on code commit `b37b954`. Main Build #1915 (run `43355195504`) has passed all source regressions, native build, reproducible `make check`, and kernel image verification; its QEMU boot gate is running at the time of this update. Do not claim post-merge main QEMU/storage/production/release success until the workflow completes.
- The stable release currently still identifies `1af592d`, with versioned and stable ISO assets both 12,374,016 bytes and SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. It does not yet certify `b37b954`. The main Build must publish the tested image, then the versioned/stable assets must be downloaded and compared by SHA-256.
- The ISO verifier prints a generic one-warning message (`THIS IMAGE WILL NOT BOOT`); the independent QEMU evidence above is the boot acceptance signal. The G560 report in the candidate artifact explicitly says its performance/thermal values are declared targets, not measured observations, and that no physical boot occurred. Lenovo G560 hardware support is therefore still uncertified.
- Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; clean ACPI S5 shutdown. Overall estimate remains ~43%; no completion credit for CI or documentation.


## 2026-11-13 — post-merge main Build and stable ISO verified

- PR #48 is merged as code-bearing main commit `b37b9542da719cc8dda30d5e08728b73602fe021`. Main Stage 1 Scheduler #336 (run `43355195594`) and main Build #1915 (run `43355195504`) both completed successfully on that exact code commit.
- Build #1915 passed all source regressions, native x86-64 build, reproducible `make check`, Multiboot2/kernel-image verification, QEMU boot certification, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO generation, production desktop/network smoke, diagnostic/artifact preservation and GitHub Release publication.
- Main QEMU boot log reports 3/3 iterations passing with all 108 required milestones per iteration. SMP4 reported `discovered=4 online=4` and scheduler certification passed. NX-disabled and failed-IPI recovery steps passed. Retained serial logs contain no panic or triple-fault marker.
- AHCI/NVMe persistence logs show `/data` counter 1 (previous 0) on boot 1 and 2 (previous 1) on boot 2; clean-unmount/CLEAN-superblock/remount checks passed on both. Production serial log contains `interactive desktop session ready` and RTL8139 attachment. This is QEMU evidence, not physical NIC or display certification.
- The main Build ran on `b37b954` while main advanced to documentation-only commit `7dd512d`. The release freshness guard fetched the newer main tip, verified that the difference was documentation-only, and explicitly published the boot-tested code snapshot `b37b954`. This directly validates the docs-only freshness exception.
- The release workflow downloaded the newly uploaded stable alias and byte-compared it with `build-production/zeroos.iso`; it reported `stable release ISO matches the boot-tested production ISO`. The downloaded Build #1915 production artifact was independently hashed and matches the GitHub Release API digests.
- Versioned asset `zeroos-b37b954.iso` and stable asset `zeroos.iso` are each 12,374,016 bytes and have identical SHA-256 `cb544ebfe3d91fb50d594aa6c8b81db32f8e24e416f7e71cb72ee596f54516ad`. Release notes identify `b37b954`, GRUB/El Torito legacy BIOS boot, and a live session; there is no disk installer.
- The ISO verifier still emits a generic one-warning string (`THIS IMAGE WILL NOT BOOT`); the three successful guest QEMU iterations are the direct boot evidence. The G560 certification report in the Build artifact says its performance/thermal values are declared targets, not measured observations, and that no physical boot occurred. Physical Lenovo G560 certification remains open.
- P0 build/boot/post-merge CI/stable-release freshness is closed for code snapshot `b37b954`. Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/recovery; clean ACPI S5 shutdown; standalone disk installer. Overall estimate remains ~43%; no completion credit for CI or documentation.


## PR #51 candidate tracking — 2026-11-14
- Candidate branch `fix/process-thread-attach-ownership-20261114` was opened from main HEAD `129707fa0c1f1d92ac8d2e972d09f0254437f9b7`. Initial code/test commit: `32675ddf50189e42cd513ba7cbd9dcfdbb684bf3`.
- Exact candidate Build/QEMU/storage/production workflows are not yet visible in the current workflow-run lookup. Do not merge until the final PR head has a complete successful Build and Stage 1 result.


## 2026-11-16 verification record — main and PR #54

| Target | Workflow | Exact SHA | Result |---|---|---|---|
| Main Build #1949 | [run 43798556648](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43798556648) | `aaf09738a9b3762e2e0b038addba8ca22421cf64` | PASS |
| Main Stage 1 #370 | [run 43798556505](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43798556505) | same main SHA | PASS |
| PR #54 Build #1966 | [run 43803753228](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43803753228) | `a48de5e2045e65d185da444adb5fcc84f821de2d` | PASS |
| PR #54 Build #1967 | [run 43803760217](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43803760217) | same candidate SHA | PASS |
| PR #54 Stage 1 #387 | [run 43803753290](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43803753290) | same candidate SHA | PASS |
| PR #54 Stage 1 #388 | [run 43803760200](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43803760200) | same candidate SHA | PASS |

### Exact main checks
- Native x86-64 build, clean `make check`, kernel-image verification: PASS.
- QEMU: 3/3 boots; 112/112 required milestones per boot; 32-bit entry and long-mode markers: PASS.
- SMP4, NX-disabled, failed-IPI recovery, scheduler panic-diagnostics certification: PASS.
- AHCI/NVMe two-boot persistence, production ISO, production desktop/network smoke: PASS.
- Stable/versioned main ISO assets: 12,378,112 bytes each; SHA-256 matches at `4afd97c7b7b14d1f0fcb3d04a4f6c0a7bb70c54e4d8d1dff8f75e0f4c8d1d6a2`.

### Exact candidate checks
- All 16 methods in `tools/test_process_child_reap_claim.py`: passed as the CI source-regression step.
- Native x86-64 build, clean `make check`, kernel-image verification: PASS.
- QEMU: 3/3 boots; 113/113 milestones per boot.
- SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics: PASS.
- q35 AHCI + NVMe two-boot persistence and host-side ZJFS checks: PASS.
- Production image and production boot smoke: PASS.
- PR Build release publication was skipped by policy; artifacts were retained. Candidate stable release publication is not claimed.

### ISO verifier interpretation
The current verifier summary is `PASS with 1 warning(s); required ISO 9660 and El Torito bootability checks passed`. Optional `pycdlib` cross-check was skipped because the package was not installed. This warning does not contradict the successful QEMU boot gates.

### Remaining validation gaps
Physical Lenovo G560 boot, physical SATA/NVMe/NIC/USB/graphics, physical power-loss recovery, ACPI S5, standalone installation and long-duration scheduler soak remain unverified. The PR #54 is merged as `99355334375300383b7eeb1c956babfe3ab2db5c`; post-merge main Build #1970 and Stage 1 #391 are still in progress. A non-blocking checkout cleanup warning reports `.claude/worktrees/hardening-mem-safety` missing a URL in `.gitmodules`; the workflows concluded success.


## 2026-11-17 post-merge verification record — PR #54

| Target | Workflow | Exact SHA | Result at update time |---|---|---|---|
| PR #54 Build #1968 push | [run 43804905966](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43804905966) | `551374301154ca8de6c84acb341640489bca33b8` | PASS |
| PR #54 Build #1969 PR | [run 43804912193](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43804912193) | same candidate SHA | PASS |
| PR #54 Stage 1 #389 | [run 43804905974](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43804905974) | same candidate SHA | PASS |
| PR #54 Stage 1 #390 | [run 43804911681](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/43804911681) | same candidate SHA | PASS |
| Main Build #1970 | [run 44006506107](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44006506107) | `99355334375300383b7eeb1c956babfe3ab2db5c` | IN PROGRESS |
| Main Stage 1 #391 | [run 44006506109](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44006506109) | `99355334375300383b7eeb1c956babfe3ab2db5c` | IN PROGRESS |

### Candidate exact checks
- The final PR Build log reports `Ran 16 tests` for `tools/test_process_child_reap_claim.py`.
- Native x86-64 build, clean `make check`, kernel-image verification: PASS.
- QEMU: 3/3 boots; 113/113 milestones per boot; SMP4, NX-disabled and failed-IPI recovery: PASS.
- q35 AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke: PASS.
- PR release publication was skipped by policy. The main release is still the previous `aaf0973` snapshot until Build #1970 completes.

### Post-merge gate
Build #1970's source-regression steps have passed. Its build-tool installation, kernel build, QEMU, storage, production and release steps were not yet complete at this update. Stage 1 #391 had compiled the native kernel and was still running scheduler certification. Update this section only after inspecting the completed job steps and logs.


## 2026-11-24 — PR #58 merged; post-merge main pending

- Merge: `04732d7e50a97f1463aba027eb9ee486022b9146`.
- Candidate Build #2020: PASS, run [45104643866](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45104643866). The job completed source regression steps, native build, reproducible `make check`, kernel/ISO verification, QEMU boot-test step, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Candidate workflow skipped GitHub release publication because it was a PR run.
- Candidate Stage 1 #439: PASS, run [45104396665](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45104396665) on code commit `883a332`.
- Main Build #2021: IN PROGRESS, run [45318017587](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318017587), head `04732d7`.
- Main Stage 1 #442: IN PROGRESS, run [45318017602](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318017602), head `04732d7`.
- Previous main Build #2013 and Stage 1 #434 passed on `af3e6bf`; those results do not certify the new merge.
- Stable ISO currently corresponds to the previous main snapshot. New release publication and SHA-256 comparison are pending successful post-merge main Build, QEMU, storage and production smoke.


## Evidence correction — 2026-11-24 08:43 IST

- Main Build #2021 (run 45318017587) remains in progress on code-bearing merge `04732d7`; last observed active step was the reproducible local release gate after source regressions and native compilation completed.
- Main Stage 1 #442 (run 45318017602) was cancelled after a subsequent documentation-only push. Do not mark it passed. Candidate Stage 1 #439 passed on code commit `883a332`; rerun main Stage 1 after Build #2021 if an exact main-HEAD result is required.
- PR #58 candidate Build #2020 (run 45104643866) completed successfully with the QEMU boot-test step, scheduler diagnostics, AHCI/NVMe persistence, production image and desktop/network smoke. This supports candidate acceptance; main Build #2021 and release freshness are still pending.


## 2026-12-04 — latest main and GPT unique-GUID candidate

| Gate | Revision / run | Result |
|---|---|---|
| PR #67 exact head | `4fcc78e`, Build #2142 [47025719478] | PASS |
| PR #67 exact head | Stage 1 #563 [47025719241] | PASS |
| Last code-bearing main | `d95c2f2`, Build #2136 [47025610353] | PASS; QEMU, persistence, production and release steps |
| Last code-bearing main | Stage 1 #557 [47025610384] | PASS |
| Current main after docs merge | `0c9ef0`, Build #2143 [47253350243] | In progress at review |
| Current main after docs merge | Stage 1 #564 [47253350239] | In progress at review |
| GPT unique-GUID candidate | `fix/storage-gpt-unique-guid-20261204` | Committed; exact-head CI pending |

Candidate rejects zero and duplicate unique partition GUIDs. Runtime tests mutate a valid table and recompute primary and backup entry/header CRCs, ensuring the identity validation is reached rather than masked by CRC failure. A source-contract regression and required guest milestone are wired into Build CI. No candidate boot/release claim until CI completes.

Latest-main release freshness requires Build #2143 and Stage 1 #564. Physical hardware, power-loss recovery, ACPI S5, installer, scheduler soak and physical desktop input/display remain separate gates.


## 2026-12-05 — latest main evidence and GPT candidate build correction

- Latest main HEAD observed: `0c9ef0acdc8c745fcbf9442e14c4767645dca591` (documentation-only successor to code-bearing `d95c2f2e788f5691c06b5020b83bc89124564499`). Main Build #2143 (run 47253350243) and #2144 (run 47253397529) completed successfully; exact Build #2144 log reports 3/3 QEMU boots, each with all 121 required milestones. Main Stage 1 #564 (run 47253350239) and #565 (run 47253397533) passed. Build #2143 completed storage persistence, production ISO, production smoke and release publication; Build #2144 release publication was skipped. Do not attribute candidate GPT code to main or the current release.
- PR #68 GPT unique-partition-GUID candidate head `6bc2f005d60a3b7a7f19853b0240d8c617046fa6` failed Build #2161 (run 47253672132) and Stage 1 #582 (run 47253672010) at compile time: `kernel/storage/test_gpt.c:244: implicit declaration of function 'strcmp'` under `-Werror`. The new freestanding test already includes `../kstring.h`, which declares `memcmp`, not libc `strcmp`. The GPT source-contract regression passed; boot/QEMU/storage/production gates were skipped after compilation failed.
- Corrective commit `282d64255c6c10b34931c4d7d5b5eca680dc7dff` replaces that assertion with bounded `memcmp(..., sizeof("unique-guid"))`, including the terminating NUL, consistent with the kernel's freestanding string API. This is a build-blocker correction, not evidence that the GPT feature has passed. New exact-head Build and Stage 1 results are pending; no local full build was possible because this runtime could not resolve github.com for git clone.
- Next: inspect exact-head CI for branch `fix/storage-gpt-unique-guid-build-20261205`; require compiler, clean `make check`, QEMU milestones, SMP4/NX-off/failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO/smoke and Stage 1 before merge. Then run fresh main checks and verify release digest equality.
- Release/hardware blockers remain: main branch protection/re-required checks, 600-second four-vCPU scheduler soak, physical Lenovo G560 boot and device matrix, physical power-loss recovery, ACPI S5, standalone installer/recovery, and physical desktop input/display. Stage 2 pipe semantics and later browser/media/AI/compatibility remain open. Preserve all Stage 0–10 requirements; do not raise completion estimates for CI/docs.

## 2026-12-07 — Stage 1 contract PR merged; main rerun queued

| Gate | Revision / run | Result |
|---|---|---|
| PR #71 exact head | `f5e3c2e`, Build #2209 [47620090868] | PASS |
| PR #71 exact head | Stage 1 #630 [47620090853] | PASS |
| PR #71 merge | `a90f87513a5d3391961129e32cc1b2e8abea9ca9` | Merged |
| Pre-merge main | `f2c2c02`, Build #2170 [47599466755] | PASS; QEMU, storage, production ISO/smoke, release |
| Pre-merge main | Stage 1 #591 [47599466754] | PASS |
| Post-merge main | Build #2210 [47737864732] | Queued at review; no boot claim yet |
| Post-merge main | Stage 1 / release digest | Pending exact-head verification |

PR #71 updates the Stage 1 marker/symbol contract and regression test only; kernel scheduling runtime is unchanged. Its exact-head CI passed. The predecessor main QEMU and release results do not validate merge SHA `a90f875`. Branch protection is off; required checks are not enforced. Hardware, power-loss, ACPI S5, installer, scheduler long-soak and physical desktop remain separate certification gates.

## 2026-12-08 — exact latest-main release/boot validation

| Gate | Exact head / run | Result |
|---|---|---|
| Main Build | `1a947f8343055f2578470c3103924e66d5f20757` / #2211 [47737929787] | PASS |
| Native x86-64 + clean reproducible `make check` | Build #2211 | PASS |
| QEMU normal boot | Build #2211 | 3/3 boots; 122/122 required milestones per boot |
| NX-disabled / failed-IPI recovery / scheduler diagnostics | Build #2211 | PASS |
| AHCI + NVMe two-boot persistence | Build #2211 | PASS |
| Production ISO + desktop/network smoke | Build #2211 | PASS |
| Stable release alias byte comparison | Build #2211 | PASS; SHA-256 `8e44b7d30dd33a994bfac2190f471bf78bc6b13a298bf23c5251ce9c55a8de5d` |
| Stage 1 Scheduler | exact documentation HEAD / #632 [47737929851] | PASS |
| Earlier merge-head Stage 1 #631 | `a90f875` | CANCELLED; superseded by exact-main #632 |

CI source-contract regression, compiler/build, ISO, QEMU, storage and release checks are verified from GitHub Actions logs. The ISO is a boot-tested live image; it does not imply a disk installer or physical G560 support. Do not credit CI/test infrastructure as product feature completion.

Open independent gates: main branch protection and required status checks; 600-second four-vCPU scheduler soak; physical Lenovo G560/device matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop display/input; Stage 2 pipe review; subsequent browser/media/AI/compatibility. Keep these separate from QEMU evidence.


## 2026-12-09 — exact current-main CI and ISO verification

| Gate | Main head / run | Result |
|---|---|---|
| Build + source-contract suite | `c8539cb` / Build #2215 [47972637569] | PASS |
| Native x86-64 + reproducible release gate + kernel verification | Build #2215 | PASS |
| QEMU boot certification | Build #2215 | PASS; 3/3 boots reached every required milestone |
| Scheduler fault diagnostics | Build #2215 | PASS |
| AHCI/NVMe two-boot persistence | Build #2215 | PASS |
| Production ISO + desktop/network smoke | Build #2215 | PASS |
| Release publication + stable alias byte comparison | Build #2215 | PASS |
| Stable ISO | `zeroos.iso`, 12,392,448 bytes | SHA-256 `7441b018389f14237a32e6b86574e1cc9066a70570bb8834509d23f99ce0497b` |
| Stage 1 Scheduler | #636 [47972637512], `c8539cb` | PASS |
| Local clone/native run | DNS failure resolving `github.com` | BLOCKED; no local result claimed |

Build #2215 log explicitly confirms the stable release ISO matches the boot-tested production ISO. Image is legacy BIOS El Torito live media, not a disk installer. Physical G560 and power-loss tests remain unverified.
