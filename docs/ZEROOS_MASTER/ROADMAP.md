## 2026-12-25 — restore native build after browser-stage removal

1. **Immediate blocker:** PR #109 removes the stale browser include left behind by PR #108 and adds a regression guard. Merge only after exact-head Build and Stage 1 pass; confirm QEMU boot, storage persistence, production ISO and smoke tests actually execute.
2. **Repository hygiene:** resolve the malformed `.claude/worktrees/hardening-mem-safety` submodule metadata reported during Actions cleanup. Do not conflate this cleanup warning with the primary compiler error.
3. **Kernel lifecycle:** after boot gates are green, rebase the SYS_WAIT finite-timeout fix and evaluate TLB shootdown and child-reap ownership issues against current main; avoid duplicate PRs.
4. **Storage integrity and recovery:** validate GPT divergence, journal ordering, flush barriers and crash/power-loss recovery on guest tests, then hardware.
5. **Drivers and security:** review G560-specific driver candidate and remaining audit findings with explicit hardware vs QEMU evidence.
6. **Native desktop:** preserve existing desktop implementation; certify display/input integration after build is restored.
7. **Browser/media/AI/compatibility:** browser Stage 7 was deliberately removed in PR #108. Do not reintroduce it as a dependency or feature. Continue other product requirements only after higher-priority stability gates.

No stage completion percentage is changed by this checkpoint. Candidate PR #109 is not merged and has no passing CI evidence yet.

## 2026-12-22 — execution checkpoint from exact latest-main evidence

**Current main:** `99910bbb307842ca1e0107047267b23ab12d2c5d`. Build #2658 [50718284258](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50718284258) and Stage 1 Scheduler #1079 [50718284301](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50718284301) both passed. Build steps include native x86-64 build, reproducible release checks, kernel/ISO verification, QEMU boot, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO/smoke and release publication. No milestone count or stable ISO digest was available in the summary.

**Immediate code priority:** PR #103, SYS_WAIT wrap-safe timeout arithmetic (audit D-47). The current main path still saturates an absolute deadline and uses signed casts for unsigned deltas. The candidate uses elapsed unsigned ticks and rejects finite timeouts above INT64_MAX. It is stale-base/non-mergeable against current main and lacks exact-head QEMU/Stage 1 evidence; rebase and run full candidate gates before integration. Do not duplicate or merge unverified code.

**Parallel review queue:** PR #101 GPT backup entry-array consistency; PR #105 storage read-ahead, mmap dirty tracking and demand-grown stacks; remaining audit D-05, D-34 and D-41. Require exact-head native/reproducible, QEMU, persistence, ISO and Stage 1 evidence for kernel/storage changes.

**Release gates still open:** branch protection/required checks; 600-second four-vCPU scheduler soak; physical G560/device matrix; interrupted-write and power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery; physical desktop display/input; Stage 2 IPC lifecycle. Browser/media/AI/compatibility follow the higher-priority boot, kernel, storage, driver/security/recovery and usable desktop work. Preserve all Stage 0–10 requirements; do not change existing UI work or inflate completion.

---

## 2026-12-21 — El Torito boot-image extent validation merged; post-merge gates pending

- Main includes squash merge `e9f52c9bc517fc5582932b43b5c898967d7dbe2b` (PR #102), based on `2a6b3cc84573605b0c3ea88c284513fb11e16a5e`. The fix makes ISO creation reject El Torito load counts outside 1..65535 and any requested load extent larger than the supplied boot image. ISO verification rejects zero load counts, catalog locations outside the declared volume, and boot-image extents outside either the declared volume or actual ISO bytes; it checks the complete 512-byte virtual-sector extent.
- Exact PR-head `b70840cea4fee9f5cc8256b58d8da99402031fe0`: Build run [50316439934](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50316439934) SUCCESS; Stage 1 Scheduler run [50316440038](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50316440038) SUCCESS. Build job steps confirm source/extent regression, native build, clean reproducible release gate, kernel/ISO verification, QEMU boot test, scheduler panic-diagnostics certification, q35 AHCI+NVMe two-boot persistence, production ISO build and production boot smoke all passed. The PR-event GitHub Release publication step was skipped by policy.
- The post-merge main push run lookup returned no workflow runs at this check. Therefore post-merge main QEMU, storage, production ISO and release publication are PENDING; do not transfer PR-head evidence to the merge commit. No new stable release digest is asserted.
- Open release blockers remain: fresh post-merge main Build and Stage 1/QEMU/persistence/production ISO validation; branch protection and required checks; 600-second four-vCPU scheduler soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop input/display certification; Stage 2 IPC lifecycle semantics; remaining audit findings D-05, D-34 and D-41. These are not closed by this ISO validation.
- Scope remains unchanged. This is a boot-artifact integrity fix, not evidence that every product stage is complete. No completion percentage increase.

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


## 2026-12-23 — storage integrity: GPT mirror consistency fix merged

**Merged change:** PR #101, commit `8c7592117387d9bc2d5b4972382c4b6d040570d7`. When both GPT copies validate, compare disk identity, usable-LBA geometry, entry geometry and complete entry-array bytes. A CRC-valid divergent backup is surfaced as `GPT_ERR_ENTRY_ARRAY_MISMATCH`; the valid primary remains authoritative. A guest regression reseals the modified backup array/header CRCs and checks the mismatch status and primary preservation.

**Evidence:** exact PR head `e7c2217d97cda2b7b6b16b53319196ca5f3241ab` passed Build #2526 [50316310589] (native x86-64, reproducible gate, kernel verification, QEMU, scheduler fault diagnostics, AHCI/NVMe two-boot persistence, production ISO and boot smoke) and Stage 1 #947 [50316310771]. No post-merge push workflow was returned for `8c7592117387d9bc2d5b4972382c4b6d040570d7`; repeat those checks on main before calling this a released/verified main build.

**Next order:** post-merge main Build/Stage 1/QEMU/persistence/ISO; then kernel wait/block/shmem lifecycle candidate review and remaining storage/security findings. Keep the scheduler soak, physical G560/device matrix, power-loss recovery, ACPI, installer/recovery and physical desktop gates open. Existing UI/product work remains untouched. No stage percentage increase.


## 2026-12-24 — priority execution queue (evidence-based)

1. **Kernel/process lifecycle — immediate:** transplant only D-47 SYS_WAIT timeout wrap correction from the stale PR #100 concept onto latest main `20993f6`. Preserve elapsed unsigned-tick arithmetic, reject unsupported finite timeout range, and add wrap/zero/boundary/oversize regressions. PR #100's source branch is 63 commits behind main; do not merge it wholesale. Require exact-head host/source regression + native build + reproducible gate + QEMU + storage persistence + production ISO/smoke + Stage 1.
2. **Storage integrity:** review outstanding journal/writeback and D-41 invariant findings; require fault-injection and guest persistence evidence, not host-only tests.
3. **Driver/security/recovery:** review PR #107's G560 hardware claims against independent register/spec evidence and exact guest tests; physical certification remains separate. Close D-05 and D-34 with adversarial regressions. Implement and test interrupted-write recovery; do not infer power-loss safety from two-boot persistence.
4. **Native desktop:** continue existing work; no duplicate UI implementation. Require actual boot-path integration and physical display/input testing before calling it usable on G560.
5. **Browser/media/AI/compatibility:** continue after kernel/storage/driver/security/recovery gates. PR #106 is open proposal work; its self-reported test counts and performance measurements are not main-branch evidence until merged and exact-main CI is green.
6. **Release proof:** verify stable release publication and SHA-256 against the production ISO; run the 600-second four-vCPU scheduler soak; close branch protection and Stage 2 IPC lifecycle gates.

Latest main Build #51367566893 and Stage 1 #51367565875 passed for `20993f6bcfcd0edabaad294e19e549bbce9ab1f5`. The Build QEMU boot, AHCI/NVMe two-boot persistence, production ISO and smoke steps passed; GitHub-release publication was skipped. No physical G560 certification, power-loss recovery, QEMU milestone total or ISO digest is claimed. No completion percentage changed.


## 2026-12-26 — current-main build blocker and candidate follow-up

- Latest main remains `5665ecfd3dc222fc04c3fc120f28ea0192457e25`. Build run [#2936](https://github.com/actions/runs/51715179354) fails in `Build ZEROOS` at `userspace/desktop/include/zeroos/desktop/desktop.h:25:10`: deleted `zeroos/desktop/browser.h` is still included; `build/session_probe.elf` is not produced. The matching Stage 1 run #1357 was cancelled before checkout/build. QEMU, persistence and ISO stages were not reached.
- PR #109 removes the stale include and adds `tools/test_browser_stage_removal.py`. Candidate Build #2946 reached `make check`, proving the deleted-header blocker is cleared, but then failed at `desktop-check`: GCC `-Werror=maybe-uninitialized` reports `an` may be used uninitialized in `ZJS_BM_STR_REPLACE` (`userspace/desktop/src/zjs_vm.c:2220/2054`). Candidate Stage 1 #1367 passed on the earlier PR head; it is not evidence for the follow-up commits.
- Follow-up candidate commits initialize both String.replace length outputs before `bm_str`, add `tools/test_zjs_replace_lengths_init.py`, and run that regression in the Build workflow. This is a narrow compile-correctness fix; it does not restore the removed browser or alter desktop UI.
- New candidate push Build #2978 and Stage 1 #1399 were queued/in progress at documentation time. Do not claim candidate success until both finish. QEMU, storage persistence, production ISO and smoke must run on the exact passing candidate head before merge. Main remains build-blocked; no completion percentage increase.
- Separate cleanup warning remains: checkout post-job cleanup reports `No url found for submodule path '.claude/worktrees/hardening-mem-safety' in .gitmodules`. It is not the compiler failure, but repository hygiene must be corrected and validated independently.


## 2026-12-27 — follow-up compile blocker in WebP predictor

- Current main remains `5665ecfd3dc222fc04c3fc120f28ea0192457e25`; Build #51715179354 fails before QEMU on the stale `desktop.h` browser include. Stage 1 #51715179408 was cancelled. No QEMU, storage persistence or production ISO evidence exists for this main head.
- PR #109 candidate head `60daa22e72d7e6257fbb04b051cdaf0722bda16e` clears the browser-header error and the earlier String.replace warning, but exact Build run [#51889095901](https://github.com/actions/runs/51889095901) still fails during `make check` / `desktop-check`: `userspace/desktop/src/zwebp.c:559:15: error: unused variable 'row' [-Werror=unused-variable]`. Exact Stage 1 run [#51889095907](https://github.com/actions/runs/51889095907) passes scheduler certification, but does not execute the full desktop check or certify QEMU/ISO.
- Narrow follow-up removes only the unused local `row` declaration from `zw_inverse_predictor()`, adds `tools/test_zwebp_predictor_no_unused_row.py`, and wires the regression into Build CI. No warning flags are weakened; WebP behavior is unchanged.
- This new follow-up is candidate-only until its own Build and Stage 1 runs finish. Require the Build workflow's `make check`, QEMU boot, SMP/fault gates, AHCI/NVMe persistence, production ISO and boot smoke to pass on one exact candidate SHA before merging. The main branch remains build-blocked; no completion percentage increase.
- Other release blockers remain: malformed worktree submodule cleanup warning; SYS_WAIT finite-timeout wraparound; TLB/SMP and scheduler soak; storage journal/power-loss recovery; physical G560/device certification; ACPI S5/suspend-resume; installer/recovery media; physical desktop display/input; Stage 2 IPC lifecycle; audit findings D-05, D-34 and D-41; required branch protection and stable release digest verification.


## 2026-12-28 — PR #109: X.509 warning follow-up before boot gates

1. Main `5665ecfd3dc222fc04c3fc120f28ea0192457e25` still fails Build #2936 on the stale browser header; Stage 1 #1357 was cancelled. Candidate PR #109 has fixed that dependency and two subsequent native compile warnings, but Build #2994 now stops in `make check` at `zx509.c:610` (`-Werror=parentheses`). QEMU, storage and production ISO gates were skipped. Candidate Stage 1 #1415 passed.
2. Focused follow-up explicitly groups the RSA-PSS SHA-256/SHA-384 test with the PSS salt-length comparison; add/run source regression and retain strict warning policy. The fix and test are now committed to PR #109.
3. Re-run exact-head Build through reproducible `make check`, QEMU boot, SMP/fault certification, AHCI/NVMe persistence and production ISO/boot smoke; require Stage 1 on the same candidate head. Merge only after all pass, then repeat on main.
4. After boot recovery: address SYS_WAIT/TLB/process lifecycle, journal and power-loss recovery, security findings, drivers and physical G560 evidence. Preserve existing desktop/UI work. Browser Stage 7 remains removed by design.

No completion percentage is changed. Candidate source changes are not counted as merged or boot-certified.


## 2026-12-29 — candidate boot-recovery follow-up

PR #109 Build #2984 [52210451863](https://github.com/actions/runs/52210451863) fails at desktop-check because the host stress suite retains deleted browser APIs and a TLS test references a removed X.509 struct field. Stage 1 #1428 [52210451963](https://github.com/actions/runs/52210451963) passed but does not certify full Build/QEMU. Candidate correction removes the obsolete browser-only stress fixture, preserves remaining stress coverage, and asserts the TLS EC subject key separately from its RSA issuer signature algorithm. Exact-head Build/QEMU/storage/ISO and Stage 1 must pass before merge. Main remains build-blocked; no completion percentage change.


## 2026-12-30 — restore the native build before downstream certification

1. Validate PR #109's corrected desktop test runner: ensure deleted browser suite declarations/calls are absent while all retained desktop suites still link and run.
2. Run exact-head reproducible Build, QEMU boot matrix, scheduler/fault certification, AHCI/NVMe persistence, production ISO/boot smoke and Stage 1. Merge only if all required gates pass.
3. After main is green, prioritize kernel lifecycle (SYS_WAIT wrap safety, TLB shootdown and shared-memory revoke), then storage integrity and recovery, driver/security findings and physical G560 certification.
4. Keep existing native desktop work intact; browser Stage 7 remains removed as requested. Do not treat host tests or documented plans as guest/hardware integration.

No completion percentage increase; corrected candidate evidence is pending.


## 2026-12-31 — desktop test crash blocks native boot recovery

1. Keep PR #109 unmerged. Its exact head `032ef4909dc65e7336ff99a97373e499a15d56e3` passes Stage 1 #1449 but Build #3028 fails at `desktop-check` when `build/desktop-tests` segfaults. QEMU, storage and production ISO gates are skipped.
2. Reproduce the host-test crash with ASan/UBSan or a debugger, add unbuffered per-suite/test progress and retain a backtrace. Correct the first crashing implementation/test and add a regression; do not skip the suite or relax warnings.
3. Once desktop-check and full `make check` pass, require the same candidate SHA to pass QEMU normal/NX-disabled/SMP4/failed-IPI diagnostics, AHCI+NVMe two-boot persistence, production ISO/boot smoke and Stage 1. Then merge and repeat validation on main.
4. After the boot gate is restored, continue kernel/process lifecycle (SYS_WAIT and TLB), storage integrity/recovery, driver/security findings, physical G560/device certification and native desktop hardware integration. Browser Stage 7 remains removed by design.

No completion percentage increase. Main is not currently boot-certified at its latest head; candidate changes are not merged or release-certified.

## 2027-01-01 — execution checkpoint

1. **Unblock desktop host test:** diagnose the `build/desktop-tests` segmentation fault on PR #109 head `2aefbf8fb5a2af75db924a932ca7c9709982cca9`. Retrieve the core/diagnostic artifact or rerun with ASan/UBSan and unbuffered per-suite markers; fix only after the crashing suite and stack are identified; add a minimal reproducer.
2. **Restore native Build:** keep PR #109 open until its complete reproducible `make check` / Build gate passes. Its Stage 1 #1454 pass does not override Build #3033 failure.
3. **Boot certification:** on the exact passing candidate SHA, require QEMU normal/NX-disabled/SMP4/failed-IPI, AHCI/NVMe two-boot persistence, production ISO and boot smoke. Then repeat on post-merge main.
4. **Kernel lifecycle and storage:** rebase/consolidate existing SYS_WAIT/process PRs #100/#103, TLB PRs #89/#93, GPT consistency PRs #86/#90/#94/#98, and ISO extent PRs #96/#99 against the new main. Avoid parallel duplicate fixes.
5. **Drivers/security/recovery/desktop:** validate G560 PR #107, display PR #83, audit PR #80, ACPI/repo-hygiene PR #78, and recovery/power-loss requirements with explicit QEMU versus physical-hardware evidence.
6. **Product scope:** preserve the full Stage 0–10 requirements and existing native desktop work. Stage 7 browser removal remains intentional; do not restore a browser dependency. No stage completion percentage is increased by documentation or partial CI.

Current main Build #2929 and Stage 1 #1350 fail before QEMU. PR #109 Stage 1 #1454 passes, but PR Build #3033 fails in desktop host tests. Production bootability is therefore unverified on current main and candidate.


## 2027-01-02 — exact-head CI recheck; desktop host-test crash remains the blocker

- Latest main is still `5665ecfd3dc222fc04c3fc120f28ea0192457e25` (merge of PR #108). Exact push Build #2936 [51715179354](https://github.com/actions/runs/51715179354) fails before QEMU at `userspace/desktop/include/zeroos/desktop/desktop.h:25:10` because the intentionally removed `zeroos/desktop/browser.h` is still included. Stage 1 #1357 [51715179408](https://github.com/actions/runs/51715179408) was cancelled. No main-head QEMU, storage-persistence or production-ISO evidence exists.
- PR #109 is open, unmerged, mergeable, and currently points to `bab81c4023b7192fcb4c96e4cf3d90e8f90f4dfa` on `fix/remove-stale-browser-umbrella-include`. Exact PR-head Build #3040 [53081819036](https://github.com/actions/runs/53081819036) completes source regressions and native kernel build, then fails in the reproducible `make check` gate when `build/desktop-tests` segfaults. The job log confirms the failure at `Makefile:111: desktop-check`; no test-suite progress/backtrace is emitted, so the crashing suite and root cause are not established. The QEMU, fault/SMP, storage-persistence and production ISO/smoke steps are skipped after this failure.
- Exact PR-head Stage 1 #1461 [53081819006](https://github.com/actions/runs/53081819006) passes the native kernel build and Stage 1 scheduler certification. This does not override the failed full Build and is not QEMU boot evidence.
- The PR branch's `test_main.c` has removed the obsolete browser suite declarations/calls; the source regression is present. Do not repeat the earlier claim that the latest head still links deleted browser suite symbols. The current failure is a runtime segmentation fault in the desktop host-test executable.
- No speculative runtime patch is committed: the available log does not identify the faulting suite or stack. Next concrete action: change the test harness to flush each suite marker (or run the binary with stdout unbuffered), rerun `make desktop-check` under ASan/UBSan and a debugger, capture the last suite/backtrace, then fix that specific defect and add a reproducer. Do not remove suites, weaken assertions or bypass `desktop-check`.
- Open release blockers remain: main Build/QEMU/ISO freshness; PR #109 desktop-test crash; 600-second four-vCPU scheduler soak; physical Lenovo G560/device certification; interrupted-write and real power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop display/input; Stage 2 IPC lifecycle; remaining security findings D-05, D-34 and D-41; branch protection/required checks; stable release artifact digest verification. PR #107's G560 stack and PR #78's ACPI/package/repository-hygiene work remain open proposals, not merged physical certification.
- Preserve the deliberate Stage 7 browser removal and all other desktop/product requirements. No completion percentage increase. Implemented code, host tests, QEMU evidence and physical-hardware certification remain separate evidence classes.
