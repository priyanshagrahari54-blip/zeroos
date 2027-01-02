## 2026-12-25 — browser-stage removal exposed a native build blocker; focused correction proposed

- Latest main: `5665ecfd3dc222fc04c3fc120f28ea0192457e25` (merge PR #108, removal of ZeroBrowser / Stage 7).
- Exact push workflows for this main commit failed: Build [#51623653829](https://github.com/actions/runs/51623653829) and Stage 1 Scheduler [#51623653869](https://github.com/actions/runs/51623653869). Both failures occur during compilation, before QEMU/ISO/persistence gates can run.
- Build log: `userspace/session/session.c` includes the shared desktop umbrella header, which still includes the deleted `zeroos/desktop/browser.h` at `userspace/desktop/include/zeroos/desktop/desktop.h:25`; compiler exits at `Makefile:272` while building `build/session_probe.elf`. Stage 1 fails at the same missing-header dependency. No QEMU boot or production ISO result exists for this main revision.
- Separate checkout-cleanup warning: Git reports `fatal: No url found for submodule path '.claude/worktrees/hardening-mem-safety' in .gitmodules` during post-job cleanup. This is not the primary compile failure, but repository submodule metadata also needs hygiene review.
- Focused candidate PR #109 removes only the stale umbrella include, adds `tools/test_browser_stage_removal.py`, and runs that regression in both Build and Stage 1 workflows. PR: https://github.com/priyanshagrahari54-blip/zeroos/pull/109. Candidate head: `bdb44a07ffa5a5179679a256cab3b19fc28473f5`.
- Candidate CI has not yet returned in this review. Do not merge or claim the build fixed until the regression, native build, QEMU, storage persistence, production ISO/smoke and Stage 1 checks pass on the candidate head. No implementation percentage increase.
- Highest next action: resolve the stale browser include dependency through PR #109, then rerun full boot gates. Preserve the user's existing UI/desktop work; this is a compile integration correction, not a new UI feature.

---

## 2026-12-22 — latest-main boot evidence refreshed; SYS_WAIT fix remains a stale-base candidate

- Latest main reviewed: `99910bbb307842ca1e0107047267b23ab12d2c5d`. Exact-head Build #2658 [run 50718284258](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50718284258) and Stage 1 Scheduler #1079 [run 50718284301](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50718284301) both completed SUCCESS.
- Build #2658 job steps passed the source-contract regressions, native x86-64 build, reproducible release gate, kernel/ISO verification, QEMU boot test, scheduler panic diagnostics, q35 AHCI+NVMe two-boot persistence, production ISO build, production boot smoke, diagnostic retention, production artifact publication and GitHub release publication. Stage 1 #1079 native kernel build and scheduler certification passed. The available job summary does not expose a milestone count or stable ISO SHA-256, so neither is asserted here.
- A current-main source review confirmed the PS/2 E0 decoder uses a 256-entry table and its test exercises index 0xDC; the previously reported 128-entry scancode issue is no longer an open main-branch blocker.
- Highest-priority clearly scoped kernel candidate reviewed: PR #103, SYS_WAIT finite-timeout wrap safety (audit D-47). Current main still computes a saturated absolute deadline and casts unsigned deltas to signed `long long`; the PR replaces this with elapsed unsigned ticks and rejects timeout values above INT64_MAX. PR #103 is OPEN, based on old base `2a6b3cc`, reports `mergeable=false`, and has no exact-head Build/QEMU/Stage 1 evidence. It must be rebased onto this main head and pass its source regression, native/reproducible checks, QEMU/ISO/storage gates and Stage 1 before integration. No duplicate patch was applied.
- Other open candidates include PR #105 (storage read-ahead, mmap dirty tracking and stack growth; local-only evidence and no fresh QEMU/ISO), PR #101 (GPT backup entry-array consistency; exact-head QEMU/Stage 1 required), and PR #100/#103 family (wait/block/shmem hardening). PR #104 media work remains lower priority and outside the current stability scope.
- Release blockers remain: branch protection/required checks; 600-second four-vCPU scheduler soak; physical Lenovo G560/device matrix; physical interrupted-write and power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop display/input certification; Stage 2 IPC lifecycle semantics; unresolved audit findings D-05, D-34 and D-41. QEMU success does not close physical-hardware or power-loss gates.
- No product completion percentage increase. UI and other in-progress product work were not changed.

---

## 2026-12-21 — El Torito boot-image extent validation merged; post-merge gates pending

- Main includes squash merge `e9f52c9bc517fc5582932b43b5c898967d7dbe2b` (PR #102), based on `2a6b3cc84573605b0c3ea88c284513fb11e16a5e`. The fix makes ISO creation reject El Torito load counts outside 1..65535 and any requested load extent larger than the supplied boot image. ISO verification rejects zero load counts, catalog locations outside the declared volume, and boot-image extents outside either the declared volume or actual ISO bytes; it checks the complete 512-byte virtual-sector extent.
- Exact PR-head `b70840cea4fee9f5cc8256b58d8da99402031fe0`: Build run [50316439934](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50316439934) SUCCESS; Stage 1 Scheduler run [50316440038](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/50316440038) SUCCESS. Build job steps confirm source/extent regression, native build, clean reproducible release gate, kernel/ISO verification, QEMU boot test, scheduler panic-diagnostics certification, q35 AHCI+NVMe two-boot persistence, production ISO build and production boot smoke all passed. The PR-event GitHub Release publication step was skipped by policy.
- The post-merge main push run lookup returned no workflow runs at this check. Therefore post-merge main QEMU, storage, production ISO and release publication are PENDING; do not transfer PR-head evidence to the merge commit. No new stable release digest is asserted.
- Open release blockers remain: fresh post-merge main Build and Stage 1/QEMU/persistence/production ISO validation; branch protection and required checks; 600-second four-vCPU scheduler soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop input/display certification; Stage 2 IPC lifecycle semantics; remaining audit findings D-05, D-34 and D-41. These are not closed by this ISO validation.
- Scope remains unchanged. This is a boot-artifact integrity fix, not evidence that every product stage is complete. No completion percentage increase.

---

## 2026-12-18 — extended PS/2 scancode index bounds fix (candidate; consolidated CI head)

- Current main remains `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`; latest main Build #2247 (run 49205272746) and Stage 1 #668 (run 49205272659) passed on 2026-12-14. Build job steps confirm native build, reproducible release gate, kernel verification, QEMU boot test, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, production boot smoke, diagnostic retention and release publication all succeeded. No newer main push run was returned by the repository API at this review.
- Main branch metadata reports `protected=false` and required status checks disabled.
- PR #80's 2026-12-18 audit reports HIGH D-01: `scancode_feed()` forms extended-key indices as `0x80 | scancode` but `down_codes` had only 128 entries; E0 arrow/key events therefore index beyond the array (e.g. 0xC8). This is a reachable kernel input-path out-of-bounds write.
- Candidate branch `fix/input-scancode-extended-index-20261218` changes `SCANCODER_TABLE_SIZE` to 256, matching the full 8-bit index namespace, and adds regression assertions for E0 right-Super make/break at index 0xDC plus exact table capacity. This is candidate code only; no implementation/boot claim until exact-head checks pass.
- Open release/engineering blockers: physical G560/device matrix; 600-second/four-vCPU scheduler soak; physical power-loss/interrupted-write recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical display/input certification; Stage 2 IPC semantics; branch protection. PR #79 separately reports an unresolved TLB shootdown acknowledgement spin with interrupts disabled (D-02); PR #78 carries ACPI S5 and package/lifecycle work; PR #77 carries the UI stack. These remain candidate work, not main capabilities.
- Preserve the full Stage 0–10 product scope. No completion percentage increase. Require candidate source regressions, native build, clean `make check`, QEMU, storage persistence, production ISO/smoke and Stage 1 before merge; then repeat on post-merge main and verify release digest.

---

## 2026-12-03 — PR #66 merged; post-merge main CI in progress

- PR #66 merged by squash as `d95c2f2e788f5691c06b5020b83bc89124564499`. It validates nullable type/unique partition GUID arguments before device allocation/copy and clears the optional output pointer on invalid input.
- Exact candidate head `6a51b0c1f7abcdc7270872937f1b959531ba6509`: Build #2125 (run 46803353346) PASS; Stage 1 #546 (run 46803353299) PASS. Build log confirms the partition-API source regression passed, native x86-64 build and reproducible `make check`, QEMU 3/3 with 121/121 milestones each, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. PR release publication skipped as expected.
- Post-merge main Build #2136 (run 47025610353) and Stage 1 #557 (run 47025610384) were still in progress when checked. Do not claim post-merge QEMU or new release yet.
- Prior main snapshot `e906f6a` Build #2104 / Stage 1 #525 passed, with 120/120 milestones; its stable ISO SHA-256 was `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8`. That release predates PR #66 and is not the release for `d95c2f2`.
- Main branch protection was reported disabled in earlier repository evidence. Recheck/configure required Build and Stage 1 status checks. Physical G560/device/power-loss recovery, 600-second scheduler soak, ACPI S5, standalone installer, physical desktop and Stage 2 pipe semantics remain open. Preserve all Stage 0–10 requirements; no completion estimate increase.

## 2026-12-02 — main docs merge complete; partition API guard candidate

- PR #65 documentation synchronization merged as `b6b9857a507ee4c9089c910aea9e3a35348ec2b8`; its exact-head Build #2111 and Stage 1 #532 passed.
- Main code remains `e906f6a80534c035a9ddfe1a11a94230a3840992` at the last completed code merge. Build #2104 and Stage 1 #525 passed; QEMU booted 3/3 with 120/120 required milestones per boot, including SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe persistence and production smoke.
- Main documentation merge triggered Build #2113 and Stage 1 #534 on `b6b9857`; both were in progress at the initial 2026-12-02 status snapshot. Do not call the merged documentation head fully release-current until these complete.
- Current published stable pair remains `zeroos-e906f6a.iso` and `zeroos.iso`, 12,392,448 bytes, SHA-256 `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8`.
- New candidate branch `fix/storage-partition-api-guards-20261202` rejects null partition GUID pointers before allocation/dereference and clears optional `out` before failure. GPT guest regression, boot milestone, and CI source-contract test are added; candidate Build/QEMU is pending.
- No implementation percentage increase. Main branch protection is reported unprotected in the merged PR evidence. Physical G560 boot/device matrix, power-loss recovery, ACPI S5, standalone installer, physical desktop, and Stage 2 pipe review remain uncertified/open.

## 2026-12-01 — PR #64 merged; post-merge validation checkpoint

- Main HEAD `e906f6a80534c035a9ddfe1a11a94230a3840992` is the squash merge of PR #64. The scoped block-request priority fix revalidates `request->priority` under the root-device lock before any priority-indexed merge/queue helper; malformed values are rejected with `-SE_INVAL`, counted in `invalid_priorities`, and exposed in block diagnostics.
- Exact PR head `d8b24b5504343eff30034dc6c07caf5a0d110d65`: Build #2103 [46570932872] and Stage 1 #524 [46570932810] both PASS. Build #2103 passed the source-contract regression, native x86-64 build, clean reproducible `make check`, kernel/ISO verification, QEMU 3/3 with 120/120 milestones per boot, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. PR release publication was skipped by policy.
- Main Stage 1 #525 [46572760667] and post-merge main Build #2104 [46572760662] both passed on `e906f6a`. Build #2104 passed clean reproducible `make check`, kernel/ISO verification, QEMU 3/3 with 120/120 milestones per boot, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke and release publication.
- New release assets `zeroos-e906f6a.iso` and `zeroos.iso` are 12,392,448 bytes each with matching SHA-256 `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8`. Build #2104 explicitly logged `stable release ISO matches the boot-tested production ISO`. This is a legacy BIOS El Torito live image, not a disk installer.
- Main branch protection is disabled (`protected=false`, required status checks off). Enable Build and Stage 1 as required checks in repository Settings.
- Remaining gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe semantics (PR #6); later browser/media/AI/compatibility. Preserve all Stage 0–10 product requirements. No completion estimate increase for CI/docs/test work.

## 2026-12-01 — main release verified; block-priority candidate passed

- Main HEAD `2f7f9e0e2ff0f5d3160fe3945a8be71168e34ce8`: Build #2097 [46566442460] and Stage 1 #518 [46566442247] both PASS.
- Main Build #2097 passed native x86-64, reproducible `make check`, QEMU 3/3 with 119/119 milestones per boot, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke and release publication.
- Main release assets `zeroos-2f7f9e0.iso` and `zeroos.iso`: 12,388,352 bytes each, matching SHA-256 `1e16b5331f37ccfa5c9884e01f093b1c6f2f2f2c9c00a0fd704e56f824059491`. Build log confirms stable ISO matches the boot-tested production ISO. Legacy BIOS El Torito live image; no disk installer.
- PR #64 code commit `b36c7e1714b7f89150cb9886dd4d3f1df6cfec5b` revalidates `request->priority` in `block_submit()` before priority-indexed merge/queue helpers, rejects corrupt values with `-SE_INVAL`, increments/reports `invalid_priorities`, and adds source/runtime regressions plus a required QEMU milestone.
- Exact PR head `2a4119e203c436798bfcd2113b1bb00afbf20636`: Build #2101 [46569567173] and Stage 1 #522 [46569567172] both PASS. Build #2101 verified source regression, native build, `make check`, QEMU 3/3 × 120/120 milestones, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. PR event skipped GitHub Release publication.
- This documentation-only refresh creates a new PR head; require fresh exact-head Build and Stage 1 before merging PR #64. After merge, require fresh main Build/Stage 1 and release asset digest verification.
- Main branch is unprotected (`protected=false`; required checks off). Enable Build and Stage 1 as required status checks.
- Remaining: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe semantics (PR #6); later browser/media/AI/compatibility. Preserve all Stage 0–10 requirements. No completion estimate increase.


---

## 2026-11-30 — PR #61 merged; post-merge main/release gate pending

- Current main code HEAD: 8ffacae4eb40df4412cc9c1f113b66c935797bca, squash merge of PR #61. This adds type-aware PCI memory BAR sizing: valid 32-bit, below-1-MiB 20-bit and 64-bit forms are decoded separately; reserved type 11 and a 64-bit BAR without an upper slot are rejected; both dwords of a 64-bit BAR are written to all-ones before either sizing mask is read; malformed size, misaligned base and overflowing ranges are rejected without modifying outputs.
- Exact latest PR-head evidence: Build #2070 (run 46223270799) on 2f91cf4926ccb2821c48672f13c535d57ef4fc06 completed SUCCESS. The log records QEMU iterations 1–3 each with all 118 required milestones, including 32-bit entry and long-mode markers; aggregate boot_test: PASS - 3/3 boots reached every milestone. The same job completed source-contract checks, native x86-64 build, reproducible make check (including the PCI host regression), kernel/ISO verification, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke.
- Stage 1 Scheduler #491 (run 46223270783) passed on the same exact PR head. Build #2069 (run 46223267746) also completed SUCCESS on that head. PR Build publication of a GitHub release was skipped by design.
- PR #61 merged only after Build #2070 and Stage 1 #491 completed successfully. Merge commit: 8ffacae4eb40df4412cc9c1f113b66c935797bca.
- Previous main base dd0084bc41dd17aef4709663a312970942ceb162 had Build #2063 (46221448261) and Stage 1 #484 (46221448273) pass. Its stable/versioned ISO pair zeroos-dd0084b.iso / zeroos.iso is 12,388,352 bytes, SHA-256 c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181. This is pre-merge evidence only; do not attribute the new BAR decoder to that image.
- Post-merge main Build/QEMU, post-merge Stage 1 and a new stable/versioned ISO for 8ffacae are not yet verified in this snapshot. The old dd0084b release remains the latest verified release until those gates and asset checks pass.
- Non-blocking candidate CI warnings: optional pycdlib independent ISO cross-check was skipped; required ISO 9660/El Torito checks passed. The successful Build job's checkout cleanup emitted a missing submodule URL for .claude/worktrees/hardening-mem-safety in .gitmodules; this is repository hygiene, not a kernel/QEMU failure.
- Branch-protection state remains unverified through the GitHub integration (HTTP 403); do not claim enabled or disabled. Verify required Build and Stage 1 checks in repository Settings.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe semantics (PR #6). Preserve all Stage 0–10 requirements. No implementation estimate increase for CI, docs or test-only work.

---

## 2026-11-29 PR #61 exact code validation — full Build/QEMU/storage/production pass

- Main HEAD remains `dd0084bc41dd17aef4709663a312970942ceb162`. Main Build #2063 [46221448261] and Stage 1 #484 [46221448273] passed. Main release assets `zeroos-dd0084b.iso` / `zeroos.iso`: 12,388,352 bytes, identical SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`.
- PR #61 code commit `3936afdc8b6f23f4a3360a361f62b3f43b53f249` passed Build #2066 [46222467702]: source-contract regressions, native x86-64 build, clean reproducible `make check` (including `tests/pci_bar_test.c`), kernel image verification, QEMU 3/3 with all 118/118 milestones each, SMP4, NX-disabled, failed-IPI recovery, scheduler panic-diagnostics, AHCI/NVMe two-boot persistence, production ISO build, and desktop/network production boot smoke.
- Stage 1 Scheduler #486 [46222456166] and #487 [46222467703] passed on the exact code commit.
- The PR Build correctly skipped GitHub release publication because it is a pull-request event. No new stable release is claimed for PR #61.
- Documentation commit `561a1ce709f12ece2dfadd008ac471a3da76035d` records the earlier pending snapshot. On that docs head, Stage 1 #488 [46222951386] and #489 [46222955249] passed. Docs-head Build #2068 [46222955254] had passed source checks, tool installation, and native build and was running the reproducible `make check` gate at the time of this update.
- This docs refresh records the completed Build #2066 evidence and will trigger a fresh docs-head Build/Stage 1. Merge only after that exact latest docs head passes all gates.
- Non-blocking CI hygiene warning in Build #2066: post-checkout cleanup emitted `No url found for submodule path '.claude/worktrees/hardening-mem-safety' in .gitmodules`. The workflow job still concluded SUCCESS; this is not a QEMU or kernel test failure, but the stale gitlink/submodule metadata should be cleaned up separately.
- ISO verifier retained one optional warning; required ISO 9660 and El Torito checks passed. Branch-protection state remains unverified because the integration endpoint returns HTTP 403.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe review (PR #6). Preserve Stage 0–10 and all product requirements. No completion estimate increase for CI/docs.

---

## 2026-11-29 candidate PR #61 — source/build/Stage 1 pass; QEMU still running

- Main remains verified at `dd0084bc41dd17aef4709663a312970942ceb162`: Build #2063 [46221448261] and Stage 1 #484 [46221448273] passed. Main Build evidence is QEMU 3/3 × 118/118, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke and release publication.
- Stable/versioned main assets `zeroos-dd0084b.iso` and `zeroos.iso` are 12,388,352 bytes, identical SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`. Legacy BIOS El Torito live ISO; no disk installer.
- PR #61 code commit `3936afdc8b6f23f4a3360a361f62b3f43b53f249` adds type-aware PCI memory BAR decoding, correct below-1-MiB 20-bit handling, reserved/orphan type rejection, 64-bit paired probing, and power-of-two/alignment/range validation. Host vectors and source-contract ordering checks are included.
- Exact-head candidate source-contract step passed in Build #2066 [46222467702]. Native x86-64 build, reproducible `make check` (including `tests/pci_bar_test.c`), and kernel image verification also passed. Stage 1 Scheduler #486 [46222456166] and #487 [46222467703] passed on the exact code commit.
- Build #2066's QEMU Boot test was still in progress at this documentation snapshot. SMP4/NX-off/failed-IPI, scheduler diagnostics, storage persistence, production ISO/smoke and release checks are not yet credited for PR #61. Build #2065 [46222456215] push run was pending; PR Build #2066 is the active full gate.
- Do not merge PR #61 until exact-head QEMU 3/3/all milestones, SMP4, NX-off, failed-IPI, storage persistence, production smoke and Stage 1 are all verified. If a docs-only commit changes the PR head, require the docs-head workflow gate as well.
- Branch-protection state remains unverified because the integration's branch-protection endpoint returns HTTP 403; do not infer enabled or disabled.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe review (PR #6). Preserve Stage 0–10 and all product requirements. No completion estimate increase for CI/docs.

---

## 2026-11-29 current main review — PCI MMIO mapping verified; BAR sizing follow-up in candidate

- Latest main HEAD reviewed: `dd0084bc41dd17aef4709663a312970942ceb162` (`fix(pci): validate BAR spans and reserve MMIO guard pages`). Main Build #2063 [run 46221448261] completed SUCCESS on this exact SHA; Main Stage 1 #484 [run 46221448273] completed SUCCESS.
- Build #2063 passed native x86-64 build, reproducible `make check`, kernel/ISO verification, QEMU 3/3 with all 118/118 required milestones per boot, SMP4, NX-disabled boot, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke, and release publication. QEMU log explicitly reports `boot_test: PASS - 3/3 boots reached every milestone`.
- Required ISO 9660 and El Torito checks passed. The verifier retained one optional warning; it does not override the successful QEMU guest boots.
- Release `zeroos-bootable` now has `zeroos-dd0084b.iso` and `zeroos.iso`, each 12,388,352 bytes, identical SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`. It is a legacy BIOS El Torito live ISO, not a disk installer.
- Main includes the PCI BAR span-overflow and guard-page reservation fix. Follow-up review found BAR sizing edge cases: reserved memory type 11 was treated like 32-bit; a type-10 64-bit BAR without a high slot could be mis-decoded; the low and high halves of a 64-bit BAR were not written to all-ones together before reading masks; and type-01 below-1-MiB BARs were not decoded with their 20-bit address mask.
- Candidate branch `fix/pci-bar-type-decode-20261129` adds type-aware memory BAR decoding, validates power-of-two size/base alignment/range, probes both halves of a 64-bit BAR as a pair, rejects reserved/orphan encodings, and handles the valid 20-bit form. Host regression cases and the existing CI source-contract test are updated. Candidate Build/QEMU/Stage 1 have not yet run; do not attribute this follow-up to main or the released ISO.
- Branch-protection state remains unverified: the integration's branch-protection endpoint returns HTTP 403. Do not infer that protections are enabled or disabled; verify required Build and Stage 1 checks in repository Settings.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe review (PR #6). Preserve Stage 0–10 and all product requirements. No completion estimate increase for CI/docs.

---

## 2026-11-29 current main review — post-merge boot/release verified; PCI BAR hardening candidate

- Latest main documentation HEAD: `1902c10a95cc044bf540f71da1909ab2daf450f7`; latest code-bearing merge: `9b14e082df769a8225666a152affb4829c48894f` (PR #59).
- Main Build #2058 [run 46099287994] passed on the merge SHA. Main Build #2059 [run 46099433717] passed on the current documentation HEAD: native x86-64 build, clean reproducible `make check`, kernel/Multiboot2 verification, ISO verification, QEMU 3/3 with 118/118 milestones per boot, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke, and release publication.
- Main Stage 1 Scheduler #479 [run 46099287963] passed on the merge SHA. No separate Stage 1 pass on documentation-only HEAD `1902c10` is asserted in this snapshot.
- Release tag `zeroos-bootable` was updated 2026-11-28. `zeroos-1902c10.iso` and `zeroos.iso` are both 12,388,352 bytes; the release API reports identical SHA-256 `6535d989211d8cd4840b658b1d26d95daaa5b3c7f8298358e336ad95c6d2383a`. The image is a legacy BIOS El Torito live ISO, not a disk installer. Optional pycdlib cross-check was skipped; required ISO 9660/El Torito checks passed.
- Code review found two related PCI MMIO mapping defects in `pci_map_bar()`: page-count arithmetic could wrap for a large BAR/length, and the window-capacity check did not include the guard page that the allocator then advanced over. A near-full allocation could move `pci_mmio_next` beyond the limit, making a later unsigned `limit-next` calculation underflow.
- Candidate branch `fix/pci-bar-span-and-window-guard-20261129` adds checked BAR span arithmetic, a guard-page-aware monotonic-window reservation helper, a null-device check, host regression tests, a source-contract regression, and CI wiring. Candidate Build/QEMU/Stage 1 are pending; this is not merged and no new boot pass is claimed for the fix.
- Branch-protection read returned HTTP 403 and the repository rulesets endpoint returned an empty list. Branch protection therefore remains unverified through this integration; verify required Build and Stage 1 protections in repository Settings rather than assuming they are enabled.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 pipe-semantics review (PR #6). Preserve Stage 0–10; no completion estimate increase for CI/docs.

---

## 2026-11-28 current verification — PR #59 merged; post-merge main checks pending

- Main merged PR #59 as `9b14e082df769a8225666a152affb4829c48894f`. It adds block request single-submit ownership, exact pool-slot validation, immutable DMA segment metadata after submit, and prevention of premature recycling while queued/in-flight.
- Exact candidate Build #2057 [45930038783] passed source regressions, native x86-64, reproducible `make check`, kernel/ISO verification, QEMU 3/3 × 118/118, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Build #2056 [45930033962] also passed on the same candidate.
- Stage 1 #478 [45930038835] and #477 [45930033854] passed. PR #59 was merged after exact-head Build and Stage 1 passed.
- Post-merge main Build #2058 [46099287994] and Stage 1 #479 [46099287963] were in progress at this snapshot. No post-merge boot pass is claimed yet.
- Stable release still targets `04732d7` (12,388,352 bytes; SHA-256 `22a57efd77861f17c8bedf19d421a28e9c3e8fa80920ffcb1fb0817d20336720`). New release publication for merge SHA is pending.
- Main branch metadata reports unprotected. The integration cannot access the branch-protection endpoint; enable required Build and Stage 1 checks in repository Settings.
- Remaining: scheduler soak, physical G560/device and power-loss recovery, ACPI S5, installer/recovery, physical desktop input/display, then browser/media/AI/compatibility. No implementation estimate increase; CI/docs are not feature completion.

---

## 2026-11-27 follow-up — Stage 1 passed; full Build at reproducible gate

- Exact candidate commit `e826ec438969d703bae0f1786e7fe84ffb5b0bfe` passed Stage 1 Scheduler #475 (push run [45929891423]) and #476 (PR run [45929899172]).
- Build #2054 [45929891417] and PR Build #2055 [45929899114] have passed all source-contract regressions, tool installation, native kernel build and kernel verification; both are currently running the reproducible `make check` gate. QEMU and later storage/production stages have not run yet.
- The duplicate-completion source guard ran successfully on this head. The QEMU fixture cleanup commit restores synthetic COMPLETE state before freeing and checks pool count baseline. No exact-head QEMU pass or merge is claimed.

## 2026-11-27 — PR #59 QEMU storage self-test failure isolated; cleanup fix committed, rerun pending

- Latest main remains `ccf93994310b8a92cbf1ae55b0c3cb90923abb34` (code-bearing `04732d7`). Main Build #2023 [45318242398] and Stage 1 #444 [45318242427] are the latest completed main evidence: QEMU 3/3 × 117/117, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO and stable release passed.
- PR #59 remains open and unmerged at the previously tested head `ba902d1b820763623fe7fe56080c663c1d31d038`. Build #2052 [45744544438] and PR Build #2053 [45744550320] failed in QEMU after native build, reproducible `make check`, kernel and ISO verification. Stage 1 #473 [45744544440] and #474 [45744550372] passed on that head.
- I downloaded and inspected PR Build #2053's retained boot diagnostics. The request-lifecycle, DMA range, watchdog ABA and double-free tests all passed. QEMU then reported `storage block test FAILED: background admission reserve (line 437)`, followed by `storage certification failed: block layer self-test`. Later SMP/NX/storage-persistence/production stages were skipped.
- Root cause in the test harness: `tb_duplicate_completion()` deliberately overwrote a completed request's state with `BLOCK_REQ_DISPATCHED` to emulate a stale callback after unlinking, then called `block_request_free()` without restoring the synthetic state. PR #59's new lifecycle guard correctly refused to recycle a DISPATCHED request. The leaked test slot made the later pool reserve test start with fewer free slots than its full-pool assumption.
- Fix: restore `BLOCK_REQ_COMPLETE` after the stale duplicate callback, then free the request and assert `pool_free_count` returns to the captured baseline. The source-contract regression now requires this ordering. This is a test-fixture cleanup correction; it does not weaken the lifecycle guard or change kernel scheduling/storage behavior.
- New exact-head Build/QEMU and Stage 1 are pending. Do not merge until the corrected boot reaches all milestones and passes SMP4, NX-off, failed-IPI, storage persistence and production smoke. No release or completion percentage increase claimed.

## 2026-11-26 follow-up — source guard synchronized; exact-head Build pending

- Follow-up commit `4a405175049d7d922649ec0e9aa853d60c465773` changed `tb_double_free()` to drain and restore the baseline `free_before` count. Build #2050 [run 45744412588] then failed before compilation at the existing `tools/test_block_request_double_free.py` source guard, which still demanded the old `count==disk->pool_size` assertion. This was a stale regression expectation; it did not execute QEMU.
- Stage 1 #471 [run 45744412574] passed on `4a405175`.
- This follow-up synchronizes the double-free source guard with the runtime test: require `while (count<free_before)`, `count==free_before`, and restoration to `free_before`; explicitly reject the invalid pool-size assumption. New exact-head Build/QEMU is pending. Do not merge based on Stage 1 alone.

## 2026-11-26 — PR #59 boot regression diagnosed; free-pool test corrected (CI pending)

- Main branch HEAD remains `ccf93994310b8a92cbf1ae55b0c3cb90923abb34`; code-bearing commit `04732d7`. Main Build #2023 [run 45318242398](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242398) and Stage 1 #444 [run 45318242427](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242427) passed. Build #2023: native x86-64, reproducible `make check`, kernel/ISO verification, QEMU 3/3 with 117/117 milestones, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO, desktop/network smoke and release verification.
- Stable/versioned ISO pair for `ccf9399`: 12,388,352 bytes, byte-identical, SHA-256 `0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7`. Legacy BIOS El Torito live image; no standalone installer.
- PR #59 exact head `355ba8d1fa396576e76fb370593a3f9aef6719aa`: Build #2048 [run 45536291136] and PR Build #2049 [run 45536297165] failed in QEMU storage self-test. Source regressions, native compilation, reproducible `make check`, kernel verification and ISO verification passed before boot. Stage 1 #469 [45536291204] and PR Stage 1 #470 [45536297153] passed.
- Exact boot failure: `storage block test FAILED: double-free does not shrink pool capacity (kernel/storage/test_block.c:416)`; panic: `storage certification failed: block layer self-test`. The lifecycle test assumed every pool slot was free, but another live allocation may reduce the currently free count. This is a regression-test accounting assumption; it is not evidence that the request-lifecycle fix caused a kernel boot failure. QEMU stopped before NX-off/SMP4, persistence and production gates; those are not passed on this candidate.
- Follow-up corrects `tb_double_free()` to drain and restore `free_before`, the actual available free-slot count, while retaining pointer uniqueness and exhaustion checks. `tools/test_block_request_lifecycle.py` now asserts the test does not incorrectly equate free slots with total pool capacity. Follow-up exact-head CI is pending; no merge or candidate boot pass claimed.
- Remaining independent gates: scheduler soak; physical Lenovo G560/device/power-loss certification; ACPI S5; standalone installer/recovery; physical desktop input/display. Preserve Stage 0–10. No completion-percentage increase.

## 2026-11-25 — main Build/release verified; request lifecycle candidate pending

- Main docs HEAD `ccf9399`; code-bearing main `04732d7` (PR #58). Build #2023 [run 45318242398](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242398) passed; Stage 1 Scheduler #444 [run 45318242427](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242427) passed.
- Build #2023: native x86-64, reproducible `make check`, kernel/ISO verification, QEMU 3/3 with **117/117 milestones each**, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke and release publication passed. Optional pycdlib independent ISO cross-check was skipped (package absent); required ISO 9660/El Torito checks passed.
- Stable/versioned `zeroos-ccf9399.iso` and `zeroos.iso`: 12,388,352 bytes, byte-identical, SHA-256 `0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7`. Legacy BIOS El Torito live image; no standalone disk installer.
- Candidate `fix/block-request-single-submit-lifecycle-20261125` prevents duplicate block request submission and post-submit DMA segment mutation. `block_request_add_buffer()` and `block_submit()` validate pool-slot identity and ALLOCATED state under root lock; runtime/source regressions and a required boot milestone added. Exact-head candidate CI pending; no pass/merge claimed.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics certification; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop display/input. Older open PRs need selective reconciliation. Preserve Stage 0–10. Overall estimate remains ~43%; CI/docs do not count as feature completion.

## 2026-11-23 — latest main verified; DMA-range candidate progressing

- Latest completed main evidence is Build #2013 (run [44978406405](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44978406405)) on `af3e6bf9f8664e51250b9881090ab3487a1d298b`, plus Stage 1 #434 (run [44978406392](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/44978406392)). Build passed native x86-64, reproducible `make check`, kernel/ISO checks, 3/3 QEMU boots with 116/116 milestones each, SMP4, NX-disabled, failed-IPI, AHCI/NVMe persistence, production ISO, desktop/network smoke and release verification.
- Main stable/versioned ISO pair is 12,384,256 bytes, byte-identical, SHA-256 `95cb636d08163b01a669dbd19088ebe02565985c710892176a52306df9552d3c`. Legacy BIOS El Torito live session; no disk installer.
- Candidate PR #58, current code head `883a3322988a05e5504dd3e2df0f6ec5fd8d397e`, hardens `block_request_add_buffer()`: rejects null request, new physical range overflow, overflowing prior segment before coalescing, and `segment_count > BLOCK_MAX_SEGMENTS` before indexing.
- Stage 1 #439 on the exact current candidate head passed native x86-64 kernel build and scheduler certification. The earlier Build #2016 on predecessor `1a19769` passed the source regression suite (including the new DMA range source test), native build, reproducible `make check`, and kernel verification; its QEMU boot stage was still in progress at last inspection. That run does not include the later segment-count guard.
- Exact current-head Build #2018 is pending; exact-head source regression, `make check`, QEMU, storage and production acceptance are not yet established. Static inspection assertions on current branch content passed, but they are not a substitute for CI.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics certification; physical power-loss/interrupted-write recovery; ACPI S5; standalone installer/recovery; physical desktop display/input. Preserve Stage 0–10. Overall estimate remains ~43%; no CI/docs completion credit.

## Historical 2026-11-21 — main release verified; request-pool double-free fix under review (superseded 2026-11-22)

- Latest main documentation HEAD before this work: `f203167635725704fbdddd33ea6c7e2db54ade62`; code-bearing main merge: `de3c44c1a9e4711f49415381a348b8142ebb666d` (PR #56). Main Build #1978 (run `44666160949`) completed successfully on the exact code-bearing commit; main Stage 1 #399 (run `44666160909`) passed.
- Build #1978 passed all configured source regressions, native x86-64 build, reproducible `make check`, kernel-image verification, three QEMU boots with **115/115 milestones per boot**, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke and release publication. Its log explicitly reports `boot_test: PASS - 3/3 boots reached every milestone`.
- Release workflow verified the stable asset against the boot-tested production ISO: SHA-256 `beb72531c7c52234bc6903c22f779c804fe2656d766f32fa81a5e2414468c0fd`. Versioned `zeroos-de3c44c.iso` and `zeroos.iso` are 12,384,256 bytes each and match. This closes P0 main build/boot/release freshness for code snapshot `de3c44c`. It remains a legacy BIOS El Torito live ISO; no standalone installer is claimed.
- New scoped storage-pool fix on branch `fix/block-request-double-free-20261121`: `block_request_free()` now validates pool-slot identity, rejects a slot already in `BLOCK_REQ_FREE`, and checks pool capacity under `device->lock` before free-list insertion. This prevents duplicate frees from linking one request slot twice and corrupting pool accounting.
- Runtime regression `tb_double_free()` attempts a duplicate return, then drains the entire request pool and verifies all allocated pointers are unique, pool capacity is unchanged, and the exact free count is restored. New required milestone: `ZEROOS: block request double-free rejected without pool corruption.`. Source-contract test: `tools/test_block_request_double_free.py`; wired into Build CI before tool installation.
- The first exact PR candidate Stage 1 run failed at compile time: `kernel/storage/block.c:243:40: invalid operands to binary != (have 'struct block_request' and 'struct block_request *')`. The guard was corrected to compare `&root->pool[request->pool_index]` with the request pointer. Build #1990's source-contract step passed on the initial candidate, but its native build failed at that type error. Corrected code commit `7ef5b23` is included in PR head `c253333` (later commits are documentation-only). Stage 1 #420 (run `44857395125`) completed successfully, including native kernel compilation and scheduler certification. Build #1999 (run `44857395130`) remains pending; corrected-head full Build/QEMU/storage/production results are not yet available. Main release evidence above is separate from this candidate.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone disk installer/recovery; physical desktop display/input. Browser/media/AI/compatibility remain later. Overall estimate remains approximately 43%; CI and documentation do not count as feature completion.

Updated: 2026-11-21

# ZEROOS — CURRENT IMPLEMENTATION STATUS



## Current main and block-watchdog acceptance — 2026-11-20

- Latest code-bearing main commit is `de3c44c1a9e4711f49415381a348b8142ebb666d`, the squash merge of PR #56. This document update is documentation-only.
- PR #56 fixes a block-layer request-pool ABA race: `block_watchdog_scan()` previously retained a raw request pointer after dropping the device lock, then cleared the STALL marker and called `block_complete()`. If the original request completed and the pool reused that slot before the watchdog claim, the stale pointer could identify and time out a different submission. The watchdog now snapshots the request's per-submit `sequence` under the device lock and calls `block_timeout_stalled_request()`; under the same lock that helper verifies the saved sequence, STALL disposition, DISPATCHED state and in-flight-list membership before clearing the marker, incrementing timeout statistics or claiming completion.
- Runtime regression in `kernel/storage/test_block.c` completes and frees a stalled request, reuses the same pool slot for a second stalled request, replays the old sequence, and requires the replacement request to remain in flight with an unchanged timeout count. Source regression: `tools/test_block_watchdog_reuse.py`. Required QEMU marker: `ZEROOS: block watchdog stale timeout snapshot ignored after request reuse.`
- Exact final candidate head `358bed24324ca870aed95e7b5db0e3ed85621f2c`: Build #1976 (run `44664776616`) and Build #1977 (run `44664785758`) both passed. Each ran all configured source regressions, native x86-64 build, reproducible `make check`, kernel-image verification, 3/3 QEMU boots with **115/115 milestones per boot**, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, q35 AHCI/NVMe two-boot persistence, production ISO build and desktop/network smoke. Stage 1 #397 and #398 also passed. PR #56 was squash-merged as `de3c44c` on 2026-11-20.
- Initial Build #1974/#1975 on earlier candidate `82f2edfc` stopped at the pre-existing duplicate-completion source regression because that test assumed the logic remained inside the public `void block_complete()` body. The logic was intentionally factored into a shared internal completion path; `tools/test_block_duplicate_completion.py` was updated to inspect that shared path. The corrected final head `358bed2` passed both full Builds; this was a regression-harness coupling failure, not a compiler, QEMU or storage failure.
- Post-merge main Stage 1 #399 (run `44666160909`) passed on `de3c44c`. Main Build #1978 (run `44666160949`) has passed all configured source regressions, tool installation, native x86-64 build, reproducible `make check`, and kernel-image verification. Its QEMU boot-test step is in progress; post-merge QEMU completion, storage persistence, production smoke and release publication remain pending for `de3c44c`.
- The last verified stable/versioned release still identifies `6ef1fcb`: `zeroos-6ef1fcb.iso` and `zeroos.iso`, 12,384,256 bytes each, SHA-256 `b7afd71af0d5e8b0868ca4172061c28898dfe99050a4a3c91d2f8d2f3b2cabce`. Do not attribute that image to `de3c44c`; require Build #1978 to complete and the new stable/versioned assets to match the production ISO.
- Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone disk installer/recovery; physical desktop display/input. Browser/media/AI/compatibility remain later priorities. Overall estimate remains approximately 43%; CI and documentation do not count as feature completion.

Updated: 2026-11-20
Branch baseline: main code-bearing HEAD `de3c44c1a9e4711f49415381a348b8142ebb666d` (PR #56 squash merge). Candidate Builds #1976/#1977 and Stage 1 #397/#398 passed; post-merge main Stage 1 #399 passed; main Build #1978 is running.

## Historical main and VFS acceptance — 2026-11-19 (superseded by 2026-11-20)

- The code-bearing main commit is `6ef1fcb550d6b1eff9b857cd6d67809d4d58336e`, the squash merge of PR #55. This status update is documentation-only after that merge.
- PR #55 changes `kernel/storage/vfs.c`: `vfs_unmount(path, force)` now rejects live superblock/open-file/mmap references with `-SE_BUSY` before setting `VFS_SB_DYING`. `force` remains limited to the existing writeback-error policy; it cannot free a superblock or close its block device under a live reference.
- Runtime regression in `kernel/storage/test_fs.c` writes a payload to an open file, verifies normal and forced unmount both return EBUSY, reads the same payload after the rejected forced unmount, then closes and cleanly unmounts. Required marker: `ZEROOS: VFS forced unmount refuses live references.`
- Exact candidate code commit `92d4fa631fbcf147c772784822514d6de701f934`: Build #1971 (run `44229495662`) and Build #1972 (run `44229586735`) both passed. Each ran the VFS source regression, native x86-64 build, reproducible `make check`, kernel-image verification, 3/3 QEMU boots with **114/114 milestones per boot**, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, q35 AHCI/NVMe two-boot persistence, production ISO build and desktop/network smoke. Stage 1 #392 and #393 also passed. PR #55 was squash-merged as `6ef1fcb` on 2026-11-19.
- Post-merge main Stage 1 #394 (run `44446660589`) passed. Main Build #1973 (run `44446660585`) is in progress; at this update, all configured source regressions have passed and the job is still installing build/QEMU tools. Native build, `make check`, kernel-image verification, main QEMU, storage, production smoke and release publication have not yet completed for `6ef1fcb`.
- Published stable/versioned assets still identify `9935533`: `zeroos-9935533.iso` and `zeroos.iso`, 12,384,256 bytes, SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`. This is the last verified release, not the newly merged `6ef1fcb` image. The P0 post-merge main boot/release-freshness gate remains open until Build #1973 completes and the stable/versioned assets are verified against its production ISO.
- Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/interrupted-write recovery; ACPI S5; standalone disk installer/recovery; physical desktop display/input. Browser/media/AI/compatibility remain later priorities. Overall estimate remains approximately 43%; CI and documentation do not count as feature completion.

Updated: 2026-11-19
Branch baseline: main code-bearing HEAD `6ef1fcb550d6b1eff9b857cd6d67809d4d58336e` (PR #55 squash merge). Candidate Build #1971/#1972 and Stage 1 #392/#393 passed; post-merge main Stage 1 #394 passed; main Build #1973 is running. The currently published stable ISO still identifies `9935533`, not `6ef1fcb`.


Status policy: **evidence-weighted estimate; never equate a source file, marker check, architecture document, or host test with a working end-user feature.**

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
- Local focused fixture execution and Python syntax compilation passed. The exact-code source regression passed in both Build #1971/#1972; Stage 1 #392/#393 passed. Push Build #1971 has passed `make check` and kernel-image verification and is in QEMU Boot test; PR Build #1972 is in `make check`. Do not merge until QEMU, storage persistence and production smoke all pass.

## Historical main and release evidence — 2026-11-15 (superseded)

- Main now includes PR #51, merged as `4c36c2cf796bcedb9399b8488f431087441bc318`. The change hardens process/thread attachment ownership: reject foreign-owner and duplicate list attachments, validate staged thread identity/state/task ownership, and bound process-thread list walks.
- Exact PR #51 head `16660e532a7c32dcd648724e6214bbdb31b80275` passed Build #1930 (run `43669231347`) and Stage 1 Scheduler #351 (run `43669231292`). The Build job completed successfully.
- Build #1930 passed source regressions, native x86-64 compilation, clean `make check`, kernel-image verification, 3/3 sequential QEMU boots with **111/111 milestones per boot**, four-vCPU SMP, NX-disabled compatibility, failed-IPI recovery, scheduler panic-diagnostics certification, q35 AHCI/NVMe two-boot persistence, production ISO generation and production desktop/network smoke.
- The Build #1930 event was a pull-request run; its GitHub Release publication step was skipped as intended. No post-merge main Build or stable-alias byte comparison for merge commit `4c36c2c` is verified in this review.
- Last verified stable assets remain `zeroos-129707f.iso` and `zeroos.iso`, each 12,378,112 bytes with SHA-256 `cfd4f2c57962fd139699445a1a28ce29120ac58b84019f70b747dcf1c6fdff38`. This proves the earlier `129707f` snapshot only, not the new `4c36c2c` merge.
- Build #1930 repeatedly printed `pycdlib not installed; independent cross-check skipped` followed by the misleading summary `THIS IMAGE WILL NOT BOOT`. The required internal ISO/El Torito checks passed and the same run's three QEMU boots passed. PR #52 corrects only this summary classification; it does not weaken ISO, Multiboot2 or QEMU gates.
- PR #52 (`fix/iso-verifier-warning-summary-20261115`) adds five summary-classification regressions and a Build-workflow step. Its exact-head CI/QEMU/storage/production validation is pending.
- Remaining gates: post-merge main Build and stable ISO refresh for `4c36c2c`; PR #52 exact-head full validation; 600-second/four-vCPU scheduler soak; physical G560/device and power-recovery matrix; ACPI S5; standalone installer; physical desktop hardware integration; then browser/media/AI/compatibility. Overall estimate remains ~43%; CI and documentation do not count as feature completion.

## Historical main and candidate review — 2026-11-16 (superseded by 2026-11-18)

- Main HEAD is `a363dbed7d027351ab9f3cdfe22e3da9e016aab2` (PR #52 merged). PR #52 exact head `c86170938be87645201da08fd121584482453196` passed Build #1942 and Stage 1 Scheduler #363; Build #1942 completed source regressions, native x86-64 build, clean `make check`, kernel-image verification, 3/3 QEMU boots with 111/111 milestones each, SMP4, NX-disabled, failed-IPI recovery, storage persistence and production desktop/network smoke. Post-merge main Build #1943 is still in progress; Stage 1 Scheduler #364 passed on exact main SHA. The stable/versioned ISO currently identifies code-bearing snapshot `4c36c2c`, not metadata merge `a363dbed`: both assets are 12,378,112 bytes and match at SHA-256 `63e328cbe3672a31ced65d6b8e3483a06fa1efd70c66545d1d79381279e2559e`.
- PR #52 was merged as `a363dbed7d027351ab9f3cdfe22e3da9e016aab2`. Its only executable changes are the ISO verifier's warning/waiver summary classification and its regression/CI integration; it does not change the kernel image.
- The post-merge main Build #1943 (run `43796952894`) was in progress at this review. The exact main Stage 1 Scheduler #364 (run `43796952987`) completed successfully.
- Current process-lifecycle candidate branch: `fix/process-child-list-integrity-20261116`. Code commit `234c12aee25c1950690d13facfb3ed04423176f7`; serial milestone escape correction `304562a58bb5a3e375cc3c975da4f3da12ddd309` is the branch head.
- Candidate implementation adds a bounded, pointer-provenance-checked process child/sibling chain walk. It verifies process-table generation/PID identity, parent ownership, the fixed `ZEROOS_MAX_PROCESSES` bound and `child_count` consistency. `process_create`, `process_find_child`, `process_child_wait_prepare`, `process_reap`, `process_abort_new` and `process_debug_validate` use the shared validation path. Reap/abort preflight the parent link before IPC/shared-memory revoke or address-space destruction.
- A boot-time self-test injects an invalid child-list head, a self-cycle and a child-count mismatch while holding `process_lock`, then verifies each is rejected and restores the valid chain. New required milestone: `ZEROOS: process child-list corruption guards passed.`
- New source-contract regression: `tools/test_process_child_list_integrity.py` (8 test methods), integrated before build-tool installation. Exact candidate Build #1946 (run `43797446521`) is pending; Stage 1 Scheduler #367 (run `43797446574`) is in progress. Earlier #1945/#366 were cancelled when the candidate branch was corrected; they are not validation evidence. No candidate QEMU result is claimed.
- Release blockers: candidate full Build/QEMU/storage/production acceptance; 600-second/four-vCPU scheduler soak; physical Lenovo G560/device and power-recovery matrix; ACPI S5; standalone installer; physical desktop display/input. Browser/media/AI/compatibility remain later priorities. Overall estimate remains ~43%; no progress credit for CI or documentation.

## Historical evidence refresh — 2026-10-26 (superseded for current HEAD)

- Historical note: the prior `main` baseline `b1c848f193940bfd18691f942daf6e32d0dae210` is no longer HEAD. The current reviewed `main` SHA is `7c45183332f895ad778f08b98458f580b18a0067`; the current-head status/workflow lookup returned no entries, so CI for this exact SHA is **unverified**.
- The latest completed main workflow inspected is **#40491492164**, which checked out `b1c848f193940bfd18691f942daf6e32d0dae210`, not current HEAD. That run passed build, clean `make check`, repeated QEMU boot, 4-vCPU SMP, NX-disabled compatibility, failed-IPI recovery, scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production desktop/network smoke, release publication, and stable-ISO byte comparison. The verified ISO SHA-256 was `9d9c5594a4669936e2ac37320a025365018b785768f73d6d52aebfb56a818529`. Run: https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/40491492164. This is strong evidence for that older SHA only; it does not certify current HEAD or physical hardware.
- The six-file reference-PDF inventory and initial disposition are recorded in `ZEROOS_REFERENCE_PDF_AUDIT_AND_ADOPTION_MATRIX.md`. It is an audit, not implementation credit. The two hardware PDFs added in commit `5f0d1a3a012d1f397e9d5561f5081109ced1e521` still need text/page extraction for a content-level review.
- The 100-item and 120-item optimization catalogues (220 entries total) still need an individual Adopt / Adapt / Defer / Reject / Hardware-dependent decision ledger.
- Evidence-weighted estimates remain ~43% overall (Stages 1–10: 92/84/48/43/44/22/15/13/16/10). Do not increase implementation percentages because documentation or CI passed; only verified feature behavior earns credit.

## Executive status

ZEROOS is a real native x86-64 kernel/desktop-session project with an ISO build path, host tests, and QEMU boot certification in CI. It is **not a 100%-complete consumer OS** and is not certified for production installation on arbitrary physical PCs.

- **Working build path:** `make` / `make iso`, with the bootable ISO requiring a valid GRUB/El Torito toolchain.
- **Full verification path:** `make check`; release/boot evidence: `tools/release.sh`.
- **Latest main:** documentation HEAD `a6fdbd1`; code-bearing merge `9935533` (PR #54) passed post-merge Build #1970 and Stage 1 #391. Build #1970 verified 3/3 QEMU boots with 113/113 milestones, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production desktop/network smoke and release publication. Stable/versioned ISO assets match the production image at SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`.
- **PR #16:** merged on 2026-10-17 as `d6b58292`. Its branch CI reported success and included parallel-build dependency fixes, ISO validation/writer fixes, shared 91-milestone boot test, reproducibility checks, and local intent-parser foundations.
- **Post-merge CI:** Build #1970 (run `44006506107`) and Stage 1 #391 (run `44006506109`) passed on code-bearing main `9935533`; the workflow byte-compared the versioned and stable ISO with the boot-tested production image.
- **Merged PR #49:** `thread_create_failure()` now avoids dereferencing an invalid process owner while reporting thread-creation rejection. Both kernel/user invalid-owner paths are exercised by a boot-time negative probe; source regression passed 3/3 tests. Full candidate QEMU/storage/production gates passed on the exact merge tree.
- **Physical hardware:** not certified by this status entry. QEMU is not proof of G560 Wi-Fi, GPU acceleration, fan control, Bluetooth, or sustained 1080p playback.
- **Installer:** a standalone ZEROOS disk installer is not complete; the documented dual-boot path relies on host GRUB.
- **Dynamic linking:** unsupported ELF dynamic/interpreter segments are rejected. A production dynamic linker is not implemented.
- **Compatibility:** PE/Win32 and Android-related foundations are not equivalent to a working Windows or AOSP runtime.
- **Browser/media/AI:** lifecycle/policy/broker foundations must not be described as a complete browser engine, hardware media stack, or full autonomous AI system.

## Stage estimates (not release gates)

| Stage | Estimate | What this means / major open work |
|---|---:|---|
| 1 — Boot/kernel/scheduler/SMP | 92% | More race/fault/soak and multi-vCPU evidence; preserve interrupt-frame and context ownership invariants. |
| 2 — Processes/userspace/IPC | 84% | Lifecycle and IPC foundations; dynamic linker/runtime, full negative/fault/resource tests, syscall and process-reap evidence remain. |
| 3 — Storage/filesystem | 48% | Block/VFS/GPT/ZJFS/page-cache foundations; crash/power-cut, fsck, repeated-boot persistence and fault-injection evidence remain. |
| 4 — Drivers/network/power | 43% | Driver and network foundations; complete real device support, TCP/DNS/DHCP operational coverage, driver isolation, Wi-Fi/audio/thermal certification remain. |
| 5 — Desktop/UI | 44% | Framebuffer/compositor/window/session foundations; full shell/app behavior, font/toolkit/accessibility, display/input failure recovery and measured idle behavior remain. |
| 6 — Security/update/recovery | 22% | Firewall/sandbox/rollback foundations; signed package/update trust, independent recovery boot, encryption/key handling and fault-injection remain. |
| 7 — GPU/media/browser/apps | 15% | Lifecycle/policy and some cores; real GPU driver path, browser engine, codec integration and sustained media evidence remain. |
| 8 — Windows/Android/gaming | 13% | Format/API foundations only; usable Win32 runtime, isolated Android runtime and real workload tests remain. |
| 9 — ZERO AI/ecosystem/performance | 16% | Permission broker and deterministic local intent-parser foundations; tool adapters, backend/inference, task execution, cancellation, audit and measured resource control remain. |
| 10 — Hardware/release certification | 10% | ISO/boot test infrastructure improved; hardware matrix, soak, installation/recovery cycle and measured performance remain. |

**Overall implementation estimate: ~43% (rough engineering estimate, not a metric emitted by CI).** Percentages are deliberately not “100%” because stage scripts passing does not prove every feature in the product specification is operational. Re-estimate after each meaningful code/test batch using changed implementation and evidence, not documentation volume.

## Build, test and boot commands

```sh
make                    # build normal ISO (toolchain must support bootable ISO)
make check              # host/unit + stage certification gates
make run                # QEMU serial boot, if QEMU is installed
tools/release.sh        # full release gate: toolchain, checks, reproducibility, ISO validation, QEMU boot
tools/release.sh --iterations 3
```

Do not use `ZEROOS_ISO_ALLOW_UNBOOTABLE=1` as release evidence. It explicitly permits an image that may not be bootable. A skipped QEMU boot test is not a passing boot test. The release script must complete without `--skip-boot-test` before calling an artifact QEMU-boot-certified.

## Immediate priority order

**Current execution baseline:** code-bearing main `1af592d` is QEMU-booted and release-published. The current candidate is a narrowly scoped block-layer completion-race fix; its CI/QEMU result is pending. This run uses remote GitHub Actions for the repository build, not an unverified local build claim.

1. **Block completion correctness:** verify that `block_complete()` claims a request only while it is present in `device->inflight`, publishes `BLOCK_REQ_COMPLETING` under the device lock, and cannot decrement in-flight accounting or signal completion twice.
2. **Scheduler reliability:** complete the 600-second/four-vCPU soak with latency, fairness, CPU hot-offline and wakeup-race evidence.
3. **Process lifecycle:** failure rollback for exec/ELF/stack/thread creation; exit/wait/reap races; exact address-space and process-slot accounting.
4. **Storage integrity:** continue crash/power-cut and fsck recovery testing, FLUSH ordering, writeback error propagation and physical-device validation.
5. **Drivers and security:** physical PCI/ACPI/DMA/IRQ, NIC, USB, graphics, storage and recovery paths; privilege and fault isolation.
6. **Usable native desktop:** real input/display failure recovery, launcher/files/terminal/settings, accessibility and event-driven zero-render idle.
7. **Browser/media:** compatible licensed components, hardware codec paths, browser isolation and sustained playback measurements.
8. **ZERO AI:** permission-brokered tools, scoped consent, cancellation, audit and rollback before broad automation.
9. **Windows/Android compatibility:** only after ABI, loader, graphics/audio, permission and workload tests are operational.
10. **Performance/release:** measure boot, idle RAM/CPU, storage I/O, thermal behavior, recovery and physical G560 behavior.
11. **Documentation:** update status, validation, index, roadmap and subsystem contracts with each evidence-changing batch; keep estimates unchanged unless feature behavior is verified.

## Evidence rules

- A compile is compile evidence only.
- Host unit tests do not prove guest/kernel execution.
- QEMU boot does not prove physical hardware support.
- UI/policy/parser/marker does not prove an operational subsystem.
- Benchmarks must record hardware, build SHA, command, workload, observed result and failure criteria.
- Keep unsupported and untested features explicitly labelled. Never claim literal zero CPU/RAM/latency, universal hardware compatibility, or stable 1080p playback without the corresponding measurements.

## Recent code and release-hardening evidence

- `3d75f7ae`: Stage 2 certification gates for recent userspace hardening invariants.
- `f2345ddb`: IPC timeout deadline arithmetic and wrap semantics.
- `cde3f716`: timed sleep deadline range and overflow semantics.
- `d958b547`: exec argument/environment vector and string-pointer overflow checks.
- `080b4568`: reject unsupported ELF dynamic segments.
- PR #16, merged as `d6b58292`: parallel build dependencies, ISO writer/validator, reproducible build checks, shared boot milestones and local intent parser. Verify the post-merge main workflow before treating its changes as release-certified.

Last verified limitation snapshot: physical hardware validation, standalone installer, full dynamic linker, complete browser/GPU/media stack, full Windows/Android runtimes, and a complete AI execution backend remain open.

## Release-publishing guard review — 2026-10-24
- Reviewed `main` at `4eb68e4fbfeb02d51fc114f82a05ac641e1acd56`. The workflow's stable-release step still used only `github.event_name == 'push'`, allowing a feature-branch push to replace the mutable `zeroos-bootable` release.
- **Candidate change (not merged):** the release step now requires both a push event and `github.ref == 'refs/heads/main'`. Added `tools/test_release_publish_guard.py` and wired it into CI to fail if the publishing step's condition changes or becomes ambiguous.
- The exact candidate code passed workflow #1429; after documentation synchronization, workflow #1435 passed on head `1dbee68abde71e2570d8008f35b0034199d55df0`. Both are candidate-branch runs, not post-merge `main` or stable-release-asset verification.
- Exact current-branch CI, post-merge `main` CI, and stable release asset/source-commit verification remain pending. No new QEMU boot or release publication is claimed.
- This is release-pipeline safety work; it does not add kernel functionality or increase the overall implementation estimate.

### Evidence update — candidate workflow #1429 (2026-10-24)
- Exact candidate head `0f17ee1d8da6ea606bb43070faa6514000ed3a84` completed GitHub Actions workflow #1429 successfully.
- The new release-policy regression step passed. `make`, clean `make check`, ISO verification, repeated QEMU boot certification, scheduler panic-diagnostics fault test, two-boot AHCI/NVMe persistence test, production ISO build, and production desktop/network smoke test all passed in this run.
- Release publication was skipped because this was a pull-request event; that is expected and is not evidence that the stable release asset was restored.
- The candidate is still unmerged. No post-merge `main` workflow, physical-hardware result, or stable release asset/source-commit verification is claimed. Overall implementation estimate remains ~43%.


## Production boot diagnostic retention — 2026-10-24
- The latest reviewed `main` remains `4eb68e4fbfeb02d51fc114f82a05ac641e1acd56`; the latest main-branch workflow (#1407) passed on 2026-10-18. It is not a post-merge verification of the current candidate.
- Candidate PR #19 already restricts stable ISO publishing to `push` on `refs/heads/main`. This follow-up adds an `if: always()` artifact step for production serial, QEMU, and debug-port logs, so a failed desktop/network smoke assertion should retain the evidence needed to diagnose it.
- Added `tools/test_production_boot_diagnostics.py`, wired into CI to check step order, unconditional artifact capture, missing-file tolerance, and that the smoke test writes all three diagnostic outputs.
- **Pending at this commit:** CI/QEMU result for this exact diagnostic change. Do not claim it is validated until the new candidate workflow finishes.
- This is a CI observability improvement; it does not alter kernel behavior, add OS features, or change the evidence-weighted completion estimate.

### Workflow test invocation uniqueness — 2026-10-24
The release-policy regression script now also asserts that CI invokes it exactly once, preventing duplicate or missing guard checks. The production-diagnostic retention check remains separate; CI for the exact corrected commit is pending.

## Stable ISO content verification — 2026-10-24
- **Main already contains:** the main-only release publication condition and production boot diagnostic artifact retention, with regression scripts wired into CI. PR #19's candidate push/PR workflows were reported passing; a successful post-merge main run and stable asset verification were the remaining release checks.
- **New candidate change (not yet validated):** after publishing the versioned ISO and mutable `zeroos.iso`, the workflow downloads the stable alias and byte-compares it with `build-production/zeroos.iso`, the image boot-tested earlier in that run. Publication fails if the alias is missing or differs.
- Extended `tools/test_release_publish_guard.py` to require the main-only publication condition and to assert the stable asset is downloaded before the byte comparison.
- **Evidence status:** this exact candidate still requires the CI regression scripts, clean `make check`, QEMU certification, storage persistence, production desktop/network smoke test, and post-merge release verification. No new pass, release restoration, or physical-hardware result is claimed here.
- This is release-artifact integrity work; the OS implementation estimate remains unchanged.

## Evidence update — 2026-10-25 (supersedes the candidate-pending note above)
- **Merged to main:** PR #20, merge commit `34010187ef16b4a71b476a22c782cabf4558dc06`. The release workflow now downloads the published mutable `zeroos.iso` and byte-compares it with `build-production/zeroos.iso` from the same run; mismatch fails the job. The regression script checks both the main-only guard and download-before-compare ordering.
- **Exact candidate CI:** workflow #1464 (`40058802277`) completed successfully on the PR candidate. Its policy/diagnostic regression checks, clean `make check`, repeated QEMU boot gate, 4-vCPU gate, NX-disabled boot, fault-recovery boot, AHCI/NVMe persistence certification, production ISO build and production desktop/network smoke test all passed. The release-publishing step was correctly skipped for the PR event.
- **Main-run/release status:** the GitHub connector used in this review did not return push-triggered workflow runs for merge commit `34010187...`; therefore post-merge `main` CI and the live release-asset byte comparison remain **unverified here**. Do not treat candidate CI as proof that the remote `zeroos.iso` was refreshed.
- No new kernel functionality or physical-hardware certification is claimed. Overall OS implementation estimate remains unchanged.

## Stable release alias rollback hardening — 2026-10-26 (candidate)
- Candidate branch `fix/stable-iso-rollback-20261026` changes release publication so the commit-specific ISO is uploaded and byte-verified before the mutable `zeroos.iso` alias is changed.
- Before changing the alias, the workflow saves any existing stable asset. If stable upload, download, or byte comparison fails, it attempts to restore and verify the previous bytes; if no prior alias existed, it removes any unverified alias and checks that it is absent.
- `tools/test_release_publish_guard.py` now asserts main-only publication, versioned-before-stable ordering, rollback paths, and parses the inline publishing shell with `bash -n`.
- **Exact candidate CI:** workflow #1484 (run ID `40263294383`) succeeded for this exact candidate on 2026-10-26. The regression checks, `make`, clean `make check`, kernel/ISO checks, repeated QEMU boot gate, scheduler panic-diagnostics certification, two-boot AHCI/NVMe persistence, production ISO build, and production desktop/network smoke test passed. The release-publishing step was skipped on the PR event by design. **Still unverified:** actual rollback against GitHub Releases and post-merge live stable-asset verification.
- No kernel functionality or overall OS completion estimate is changed by this release-pipeline hardening.


## Completion contract refresh — 2026-10-26

Added [ZEROOS_ALL_FEATURES_IMPLEMENTATION_AND_BOOTABLE_RELEASE_CONTRACT.md](./ZEROOS_ALL_FEATURES_IMPLEMENTATION_AND_BOOTABLE_RELEASE_CONTRACT.md). It consolidates the execution protocol for all ten stages, native bootable release gates, full ZEROOS product feature ledger, and traceability/disposition requirements for all 100 + 120 optimization-catalog entries supplied for this project.

**Progress estimate unchanged by this documentation-only commit:** overall ~43%; Stage 1 92%, Stage 2 84%, Stage 3 48%, Stage 4 43%, Stage 5 44%, Stage 6 22%, Stage 7 15%, Stage 8 13%, Stage 9 16%, Stage 10 10% (engineering estimates from the previous evidence snapshot, not CI metrics). This document does not make missing features implemented and does not certify a release.

**Next gate:** run `tools/release.sh` and inspect the current main-branch CI with the exact current commit; record command output, ISO checksum, QEMU configuration and test results before revising status. Continue in dependency order: boot/build/release blockers → Stage 1–3 correctness and recovery → drivers/network → interactive desktop → security/update/recovery → real browser/media → Windows/Android runtimes → ZERO AI tool execution → physical hardware/performance certification.


## Library research / reuse update — 2026-10-26

Added `LIBRARY_REUSE_AND_INTEGRATION_PLAN.md` and indexed it from `MASTER_INDEX.md` and `ZEROOS_MASTER_ROADMAP.md`. It maps candidates (libc, LZ4, zlib-class compression, FreeType, HarfBuzz, lwIP, TLS libraries, SQLite, FFmpeg-class media, LLVM, AOSP/ART, Wine) to specific ZEROOS layers and defines licensing, provenance, ABI, isolation, test, measurement, and rollback gates. It also records that the 100/120 optimization catalogs are ideas, not ready-made source code, and that RECOVER-X/G560 archives require file-level inventory before reuse.

**Implementation impact: none claimed.** These are documentation and research triage changes. No third-party source was imported by these commits, no boot/CI test was run by the documentation edits, and the existing overall completion estimate is unchanged until a fresh current-main release gate and real integration evidence are available. Two hardware/kernel reference PDFs still need full-text/page-level audit. Next engineering priority remains clean build + ISO verification + repeated QEMU boot, then highest-severity correctness failures.

## Release metadata ordering review — 2026-10-27
- Latest `main` commit observed: `fa6fb6e750843ee14dc0b1f9151c20052741f337` (documentation/roadmap refresh). The combined-status lookup returned no status entries for this exact SHA; this is **unknown**, not a pass or failure.
- Latest directly inspected successful `main` run: workflow #1543 / run ID `40322921742` for `5d89992d6c78a2a19108385c3fc4979fa3cfe19e`. Its job steps show success for `make`, `tools/release.sh` reproducibility/release gate, kernel verification, QEMU boot test, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke, diagnostic artifacts, and the release-publishing step. This is evidence for that SHA only.
- The current workflow still edits final success release notes immediately after uploading the versioned ISO, **before** the mutable `zeroos.iso` alias has been downloaded and byte-compared. If later stable-alias publication fails, metadata can describe a build that is not the verified stable download.
- Candidate fix on `fix/release-notes-verify-order-20261027`: existing releases retain their notes until stable alias verification succeeds; new releases begin with an explicit pending-verification note; final notes are applied only after the stable ISO byte comparison. `tools/test_release_publish_guard.py` now pins that ordering and checks the pending-note path.
- Candidate CI/QEMU evidence is pending. No kernel behavior changed and no OS completion estimate is increased. PR #23's older branch is 27 commits behind current `main` and is not being treated as a clean integration base; this candidate was created from current `main`.
- Release closeout remains: green CI on this exact candidate, reviewed merge, then a successful push-triggered `main` workflow and verification of its stable asset/notes. Physical G560 certification, standalone installer, dynamic linker, production browser/media, Windows/Android runtimes, and full ZERO AI backend remain open.

## Evidence update — 2026-10-27 (PR #24 merged)
- Release-note ordering fix merged to `main` as `1cd514b641d148b4094c0de524925dbd323b92eb`.
- Exact candidate head `1cb4981e9358563b0dda75671c876307cac80039`, workflow #1553 (run ID `40440843398`): **job succeeded**. Recorded passing steps: release publication policy regression, production diagnostic-retention regression, build, clean `make check`, kernel/ISO artifact verification, repeated QEMU boot gate, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke test, diagnostic preservation. The release publishing step was skipped because this was a pull-request event.
- Post-merge `main` workflow and current live stable-asset verification are still outstanding; do not infer them from PR CI. Physical hardware certification remains unestablished. Completion estimate unchanged.


## Boot-gate integrity candidate — 2026-10-28

- Current `main`'s `tools/boot_test.sh` previously ignored QEMU's exit status with `|| true`, did not remove all prior logs before each iteration, and only checked the 32-bit/long-mode debug markers if a debug log happened to exist. This could allow stale or incomplete evidence to obscure an early QEMU exit.
- Candidate branch `fix/boot-gate-fail-closed-20261028` changes the shared gate to require the expected timeout status (124), clear serial/debug/QEMU logs for each iteration, and require fresh `B` and `L` debug markers every iteration. The workflow now checks exit statuses for 4-vCPU, NX-disabled, failed-IPI, scheduler-panic, storage persistence and production smoke boots.
- Added `tools/test_boot_gate_fail_closed.py` for unexpected exits, stale logs, expected-timeout handling, and workflow wiring. Candidate commits: `e754956` (shared gate), `a1449e1` (regression test), `42fb867` (workflow).
- **Candidate validation is pending** the exact branch CI run. This is test-integrity work, not new kernel functionality. Keep the overall estimate at ~43% until evidence changes; physical-hardware certification remains unestablished.

## Evidence update — 2026-10-28: scheduler affinity / CPU hot-offline race

- Latest `main` verified by comparing refs: `731e9e8856976beb2e717eef169ded72f4917741` (`ci: fail closed on unexpected QEMU boot exits`). The exact-head combined-status lookup returned no entries; current-main CI is **unverified**, not passed or failed.
- `main` now contains the fail-closed QEMU gate: fresh per-boot logs, expected timeout status, required boot-entry/long-mode markers, and explicit exit checks for inline CI boots.
- Candidate branch `fix/scheduler-affinity-offline-race-20261028` revalidates a requested affinity under `task_lock` before mutating a RUNNING or RUNNABLE task. This closes a race where the target AP's `online` flag can remain set after its offline request is published, allowing a RUNNING task to accept an affinity with no eligible CPU.
- Added a scheduler policy self-test for offline-mask filtering, required runtime marker in `tools/boot_milestones.txt` and Stage 1 certification, and host regression `tools/test_task_affinity_offline_race.py` wired into CI.
- Exact candidate head `8fe3ee0a97788b762e990ef253238eb51c49b008` passed ZEROOS Build workflow #1610 (run ID `40628325243`) and Stage 1 Scheduler CI #31 (run ID `40628325242`). The build workflow passed all four host regression steps, `make`, clean `make check`, kernel/ISO verification, repeated QEMU boot matrix, scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke, and diagnostic preservation. Stage 1 native kernel build and scheduler certification passed. Release publication was skipped on the PR event. Current `main` exact-head CI remains unverified; the older release workflow #40491492164 belongs to SHA `b1c848f` and is not attributed to current main. Completion estimate remains ~43%; hardware certification and the 600-second Stage 1 soak remain open.

## Candidate update — 2026-10-28: remote affinity reschedule owner

- Latest reviewed `main`: `218cbc43eaeba24612a91838ee381460aa2212e8` (scheduler affinity/hot-offline race fix). The connected combined-status and workflow-run lookup returned no entries for this exact SHA; treat current-main CI as **unverified**, not passing or failing.
- Code inspection found that `task_set_affinity()` decided whether a RUNNING task needed rescheduling by testing the new mask against `task_cpu_index()`. That is the setter's CPU, not necessarily the CPU currently executing the target task. A remote setter could therefore miss the need-reschedule request when the target's actual owner CPU was excluded.
- Candidate branch `fix/affinity-remote-owner-reschedule-20261028` adds a task-lock-protected owner-CPU lookup, rejects an inconsistent RUNNING-without-owner state before mutation, and evaluates affinity against the actual owner CPU. The scheduler policy self-test and `tools/test_task_affinity_offline_race.py` cover the distinction.
- Exact candidate head `f6450de619a4ea052b84d9394fe0d4dd58d98236` passed ZEROOS Build workflow #1626 (run ID `40630820065`) and Stage 1 Scheduler CI #47 (run ID `40630819947`). The build workflow passed the release-policy, production-diagnostics, fail-closed boot-gate and affinity-owner regression tests; `make`, clean `make check`, kernel/ISO verification, repeated QEMU boot matrix, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO, production desktop/network smoke, and diagnostic preservation. Release publication was skipped for the PR event. These results are for this candidate SHA, not `main`; current-main CI and live release-asset verification remain open. Completion estimate unchanged (~43%); physical hardware and the optional 600-second Stage 1 soak remain separate gates.

## Post-merge update — 2026-10-28: remote affinity reschedule owner

- Merged PR #30 to `main` as `acae3eba7b2f9c6cf2c52038d7b5606c28f4a077`. `task_set_affinity()` now identifies the CPU actually running a `TASK_RUNNING` task under `task_lock`; it rejects a RUNNING task with no observed owner before mutation and requests rescheduling when the new affinity excludes that owner CPU. The prior check incorrectly used the caller's CPU.
- Candidate code head `f6450de619a4ea052b84d9394fe0d4dd58d98236` passed ZEROOS Build workflow #1626 (run ID `40630820065`) and Stage 1 Scheduler CI #47 (run ID `40630819947`). The final PR tip `a533d6ecdd6db4345ed473ecd9240ce287257256` also passed Build workflow #1632 (run ID `40631843123`) and Stage 1 Scheduler CI #53 (run ID `40631843041`). Both Build runs passed the affinity/release/diagnostic/boot-gate regressions, `make`, clean `make check`, QEMU boot matrix, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO, desktop/network smoke, and diagnostic preservation. Release publication was skipped for PR events.
- The connected exact-main status/workflow lookup has not returned post-merge results; current-main CI is **unverified**, and the live stable ISO has not been rechecked against the post-merge production image. Stage 1's optional 600-second soak and physical-hardware certification remain open. Completion estimate unchanged (~43%).

## Candidate kernel fix — 2026-10-29 (validation pending)
- Identified a process-lifecycle hardening gap: `process_create(parent, ...)` read `parent->state` before proving that `parent` points to an aligned entry in the kernel's process table.
- Candidate branch `fix/process-create-parent-pointer-validation-20261029` adds the provenance check before any parent-field dereference. Scheduler certification now passes pointer value `1` to `process_create` and requires safe rejection without changing the output PID sentinel; the marker is a required boot milestone. A source-order regression test is wired into CI before compilation.
- The exact candidate has not yet completed CI. Do not treat the fix, build, or QEMU marker as validated until its workflow passes. Current-main status lookup has no check entries; post-merge main CI and live release ISO verification remain separate blockers. Completion estimate unchanged.

## Candidate kernel fix — validation update 2026-10-29
- Candidate head `f767841d9e6dd98df07005d44ebaf086472512e0` passed ZEROOS Build workflow #1651 and Stage 1 Scheduler CI #72. In #1651, the new process-parent regression, existing release/diagnostic/boot-gate/affinity regressions, build, clean `make check`, kernel/ISO verification, QEMU boot milestones, scheduler panic-diagnostics certification, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke test, and diagnostic/artifact steps passed. Actual release publication was skipped on the PR event.
- The process fix is candidate-tested but not merged. These results do not verify the current `main` SHA `12cdca17f8359fdb6884ec6f1b5b67cc2a78071b`, nor the live stable release asset. The exact updated documentation tip must also pass CI before merge. Completion estimate unchanged (~43%); physical hardware, Stage 1 long soak, recovery, and later product stages remain open.

## Current-main review and process API hardening — 2026-10-29
- Latest main commit observed: `b99e5705fa56558637b1983f5f45992d7ae509cb`, which added parent-pointer provenance validation to `process_create`.
- The exact-main combined-status lookup returned no entries. The connected workflow-run lookup only exposes PR-triggered runs, so main CI for this exact SHA is **unverified**, not presumed green or red.
- Candidate branch `fix/process-api-pointer-provenance-20261029` extends the same guard to public APIs receiving a `struct process *`: lifecycle pins/reap, child wait/query, thread reservations, resource limits, address-space operations and counters. It adds a boot-time invalid-pointer probe, a required serial milestone, a source-order regression test and a CI step before build/QEMU.
- Candidate validation is pending until CI for the exact PR head passes. No new boot pass or completion credit is claimed by source edits alone.
- Release blockers remain: post-merge main workflow and live stable ISO verification; Stage 1 long soak; physical-hardware matrix; recovery and later-stage product acceptance. Overall estimate unchanged (~43%).

## Main-branch review — 2026-10-30: process API pointer provenance merged

- Current main commit: `4e3691c64079d6a50f3a0cf5230336b49dfb0bee` (squash merge of PR #33). The kernel now validates caller-supplied `struct process *` arguments against the aligned static process table before field dereferences across 20 public lifecycle, child-wait/query, thread-reservation, limits, address-space and counter APIs.
- Candidate head `2c7a0e9294890341f969c614cde2bae00243907b` passed ZEROOS Build workflow #1677 (run ID `40813814987`) and Stage 1 Scheduler workflow #1677 (run ID `40813814986`). Build steps passed: release-policy, diagnostic-retention, fail-closed QEMU-gate, affinity-race, invalid-parent and process-API pointer regressions; native build; reproducible release gate; kernel/ISO verification; QEMU boot test; scheduler fault certification; two-boot AHCI/NVMe persistence; production ISO build; production desktop/network smoke; and diagnostic/artifact preservation. The bootable GitHub Release publication step was skipped on the PR event; this is not a post-merge release verification.
- After merge, the combined-status lookup for `4e3691c64079d6a50f3a0cf5230336b49dfb0bee` returned no status entries. The connected workflow-run helper only returns PR-triggered runs, so exact post-merge main CI is **unverified**, not presumed green or red. The live stable `zeroos.iso` has not been independently compared with a production image from a post-merge main run.
- Open follow-ups include PR #32 and #25 documentation reconciliation, PR #27 Stage 1 scheduler certification, PR #26 QEMU evidence hardening, the optional 600-second Stage 1 soak, and physical-hardware certification. Recovery and later desktop/browser/media/AI/compatibility work remain roadmap items, not completed features.
- Overall completion estimate remains unchanged (~43%). This process-pointer hardening and its CI evidence do not justify a percentage increase.


## Main review and atomic user-copy hardening — 2026-10-31

- Confirmed current `main` HEAD by comparing `main` with itself: `9f7b715ee9c15506514c4e563ea78801d9c77e9d`. The combined-status lookup returned no entries for this exact SHA; current-main CI is **unknown/unverified**, not a pass or failure.
- Latest inspected successful candidate Build workflow #1686 (run ID `40994113537`) completed its build job successfully. Its recorded steps include the release/diagnostic/QEMU/scheduler/process regression checks, native build, clean `make check`, QEMU boot test, scheduler panic-diagnostics, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke, and artifact preservation. The GitHub Release publication step was **skipped** because this was PR validation. Do not attribute that run to current `main` or to live release publication.
- Code review found a mapping-lifetime TOCTOU in both syscall user-copy helpers and the exec image/argv/envp copier: they checked the user range under `process_lock`, released the lock, then translated and dereferenced physical pages. A concurrent thread could unmap/remap the page in that interval.
- Candidate branch `fix/atomic-process-user-copy-20261031` adds process-owned copy-from/copy-to operations that keep range validation, page translation, and bounded copying under the same process lock. Syscall and exec paths are routed through these operations. A guest probe checks cross-page read/write correctness and rejects an unmapped tail; a Python source regression checks lock ordering and call-site routing.
- **Candidate only:** the code, test, boot milestone, workflow step, and this documentation update are committed on the candidate branch. No candidate test pass is claimed until its exact PR workflow finishes. Overall stage estimates remain unchanged (~43% overall).
- Release/acceptance blockers remain: exact post-merge `main` CI and live stable ISO byte verification; the 600-second Stage 1 scheduler soak; physical Lenovo G560/device certification. Open PRs #26 (boot-test integrity) and #27 (scheduler certification gaps) remain unmerged and their branches are substantially behind/diverged from current `main`; review/rebase before integration.

## Evidence update — 2026-11-01: atomic user-copy fix merged

- PR #35 merged to `main` as `6521dcf3e2b7d0caef25cb47515b8572f0358fcc`. Latest `main` observed at review time is this commit (repository commit search); comparing `main` with the merge SHA reports identical refs.
- The fix adds `process_address_space_copy_from()` / `process_address_space_copy_to()`. Process identity/state checks, whole-range user permission validation, page translation and bounded physical-byte copying now execute under `process_lock`, serializing copies against the process map/unmap/destroy paths. Syscall and exec copy helpers use the process-owned API.
- Candidate PR head `40d0184debf7acd80b5358eb82fa4834e5e0ea29` was validated by ZEROOS Build workflow #1702 (run ID `41164323843`). The job checked out GitHub's PR integration merge commit `59654aa954f56a56eaa1ff7ea444b3a6e486da45` (PR #35 merged into then-current main), not the final squash merge SHA.
- Build #1702 passed the release-policy, diagnostic-retention, fail-closed boot, scheduler-affinity, invalid-parent, process-API pointer, and new process-user-copy regression scripts; native `make`; clean `make check`; kernel/ISO artifact checks; repeated QEMU boot gate; SMP4, NX-disabled and failed-IPI recovery boots; scheduler panic-diagnostics; two-boot q35 AHCI/NVMe persistence; production ISO build; production desktop/network smoke; and diagnostic/artifact preservation. The new atomic-copy source regression ran 5 tests and passed. Stage 1 Scheduler workflow #123 (run ID `41164323767`) also passed native build and scheduler certification.
- PR-event validation skipped the GitHub Release publication step. The run's successful production-artifact step is not proof that a GitHub Release was published. The combined-status lookup for post-merge main SHA `6521dcf...` returned no entries, and the connected workflow-run helper exposes PR-triggered runs only. Therefore post-merge main CI and current live stable-ISO byte identity remain **unverified**.
- Still open: execute/retain the optional 600-second Stage 1 scheduler soak; physical Lenovo G560 and device-matrix certification; reconcile open/stale PRs (notably #26/#27 scheduler/boot evidence, #14 broader runtime work overlapping this user-copy fix, and #23 release-note ordering which should be checked against the already merged release workflow). Browser/media/AI/compatibility requirements remain roadmap work unless separately evidenced.
- Previous 2026-10-31 candidate-pending statements above are superseded by this merge and candidate CI evidence. Overall completion estimate remains unchanged (~43%); this focused race fix does not justify a percentage increase.


## Evidence update — 2026-11-03: stable release publisher race (candidate fix)

- Latest reviewed `main` is `28112603ebbd6a4bfa6cc93a6c6cb0be84cc2f3a`. Main push Build #41265715805 (run ID `41265715805`) and Stage 1 Scheduler #41265715839 both completed successfully. Build #41265715805 passed the three-boot QEMU gate, SMP4, NX-disabled, failed-IPI recovery, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO build, production desktop/network smoke, and GitHub Release publication.
- The release pointer is nevertheless stale. The latest-main run logged stable ISO SHA-256 `eea7d77da1be0dc00b9b8a6dbb11035714d60eb9eb06ead3ce29037bb89c43a1` for commit `2811260`. A later-finishing older main run #41265707574 for commit `3ba0dbe` logged `c80f4270d9f34be9f0d6ba57e93ee5ddb77a3ddb08c97273f7386db8ba26afd0`; the current Release API reports that same older digest for `zeroos.iso` and release notes naming `3ba0dbe`, while the immutable `zeroos-2811260.iso` asset has the newer `eea7d77...` digest. This confirms out-of-order main workflows overwrote the stable alias after the newer build.
- Root cause: `.github/workflows/build.yml` had no workflow-level concurrency control. Candidate branch `fix/serialize-stable-release-publish-20261103` adds per-ref serialization with `cancel-in-progress: false` and a latest-main SHA guard after immutable-asset verification but before stable-alias mutation. The release-policy regression now checks both protections.
- This is candidate workflow/test code, not yet merged. Its PR CI and a post-merge main release run are required. The live stable alias and notes remain stale until a new serialized main run republishes and verifies the current image.
- Separate open PR #37 addresses Ring-3 interrupt GS ownership; its candidate Build #1740 has passed the source regressions, native build, clean check, kernel/ISO validation and initial boot gate, while later fault/storage/production gates were not yet complete at this update. Do not infer merge readiness from partial steps.
- Overall implementation estimate unchanged; no OS feature-completion credit is assigned for release workflow hardening.


## Follow-up evidence — 2026-11-03: candidate checks and remaining review findings

- PR #38 candidate `ad59ca140c69d28d5d2462e090419d13a96b7cf1`: the release-policy regression (including the new serialization/stale-SHA assertions), diagnostic retention, fail-closed boot-gate, scheduler-affinity, invalid-parent, process-pointer and user-copy regressions all passed. Native build, reproducible release gate, and kernel/ISO verification passed. PR Build #41574414947's Boot test remains `in_progress` (started 03:50:32Z); same-SHA push Build #41574386407's Boot test remains `in_progress` (started 03:50:09Z). Stage 1 Scheduler #41574414962 passed. No full candidate QEMU result is claimed.
- PR #37 Build #1740 and Stage 1 Scheduler #161 subsequently completed successfully, including repeated QEMU, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO and production boot smoke. PR #37 remains open.
- Code review found a separate unclosed path in PR #37: `kernel/task.c:dispatch_locked` passes a selected task's `interrupt_frame` to `context_switch_ex`, while `kernel/context.S:.Lresume_frame` restores that frame and executes `iretq` without the GS-ownership restore used by `boot/isr.S`. Since a selected frame may be Ring 3, PR #37 must be reviewed for this cooperative-to-interrupt-frame handoff before merge. This is a source-path finding; no runtime failure is claimed.
- Main run #41265715805's retained serial diagnostics show the 1024x768 desktop, compositor, scanout and input milestones, but also explicitly report `net0: no supported network device present; network unavailable`. The production smoke step passed; actual NIC functionality is not demonstrated by that QEMU configuration.
- Stable release race remains unresolved on main until PR #38 passes full CI, is merged, and a new main release run verifies that the stable alias and notes match its exact commit. Overall completion estimate unchanged.

## Final evidence update — 2026-11-04: stable release publication race fixed

- PR #38 is merged to `main` as `84f8a5cf23e03098419d92231a25908174e3c21f`. The workflow now serializes Build/release runs per Git ref with `cancel-in-progress: false`, and checks the live `main` SHA after immutable ISO verification but before mutating `zeroos.iso` or final release notes. Stale runs retain their versioned asset but skip the mutable stable pointer.
- Regression coverage in `tools/test_release_publish_guard.py` verifies per-ref non-cancelling concurrency, stale-SHA guard ordering, versioned-asset verification, stable-alias rollback, final-note ordering, and shell syntax.
- Candidate exact-tip validation: Build PR #41574953029 and push Build #41574947638 **SUCCESS**; Stage 1 Scheduler PR #41574953139 and push #41574947653 **SUCCESS**. The full Build gates passed: all pre-build regressions (including the release-publisher regression), native build, clean `make check`, kernel/ISO verification, three sequential QEMU boots, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, two-boot q35 AHCI/NVMe persistence, production ISO, and production desktop/network smoke. Release publication was skipped on candidate refs as designed.
- Post-merge exact-main validation: Build #41766774251 **SUCCESS** and Stage 1 Scheduler #41766774267 **SUCCESS**, both for merge SHA `84f8a5cf...`. The main Build passed the same regression/build/clean-check/ISO gates, QEMU boot variants, scheduler fault diagnostics, AHCI/NVMe two-boot persistence, production ISO and production boot smoke; the GitHub Release publication step also succeeded.
- The release job downloaded and byte-compared the stable `zeroos.iso` against `build-production/zeroos.iso`, then logged SHA-256 `297ac5218d9c4e9b4b59cb85638a087fb2633a569c91bd40b8dc23e0e7a6016e`. The GitHub Release API reports the same digest and size (12,369,920 bytes) for `zeroos-84f8a5c.iso` and `zeroos.iso`; release notes identify commit `84f8a5c`. The previously observed stale stable alias (`3ba0dbe`) is therefore repaired for this release.
- Production QEMU serial evidence shows the RTL8139 device attached, DHCP bound to `10.0.2.15`, and the first-hop ARP entry resolved. This is QEMU RTL8139 evidence, not physical NIC or Lenovo G560 certification.
- Still outstanding: the optional 600-second scheduler soak; physical Lenovo G560/device matrix; PR #37's separate Ring-3 GS restoration review gap; PR #36 range-unmap hardening review/merge; and broader driver/security/recovery, desktop hardware, browser/media/AI/compatibility requirements. Preserve these as incomplete. No overall completion percentage increase.

## Latest follow-up — 2026-11-04: documentation-tip main build and release verified

- The documentation snapshot at `9d77ad3befb6c782b548020d67d6af38401533b2` also passed exact-main Build #41767825881 and Stage 1 Scheduler #41767825887 (**SUCCESS** for both).
- Build #41767825881 passed the release-policy and existing regression suite, native build, clean `make check`, kernel/ISO verification, repeated QEMU boot/SMP4/NX-disabled/failed-IPI gates, scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO, production boot smoke, diagnostic preservation, and GitHub Release publication.
- Release notes now identify `9d77ad3`. Versioned `zeroos-9d77ad3.iso` and stable `zeroos.iso` both report SHA-256 `cebb728732f1cd04e2058182842e53c5d988cc0463fc7bb2ac4b8217314da413` and size 12,369,920 bytes. The workflow log explicitly confirms that stable `zeroos.iso` was downloaded and byte-compared with the boot-tested production ISO.
- Production QEMU serial evidence includes RTL8139 attach, DHCP lease `10.0.2.15`, and gateway ARP resolution. This remains QEMU virtual-NIC evidence, not physical NIC or G560 certification.
- This final follow-up commit changes only these four documentation files and intentionally skips CI; the boot-tested/released OS code snapshot remains `9d77ad3`. The release-ordering blocker is closed for the current published image. Scheduler soak, physical hardware, PR #37 GS-return-path correction, PR #36 range-unmap review, and broader roadmap requirements remain open. No completion estimate increase.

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

## Current-main review and Multiboot2 boot-range correction — 2026-11-05

- Reviewed `main` at `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`; compare `main...c3c4eb6ba1a508ff8258d4cf96864317de2da6b4` is identical.
- The Ring-3 GS frame-resume correction (`0336bfb407f7194838cc2508dba61d3264aa3ce5`) and process range-unmap preflight correction (`c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`) are now in main. Earlier entries in this document that described those two fixes as candidate-only are superseded by this evidence update.
- Candidate Build workflow #41963710252 completed successfully. Its job steps report PASS for the release-policy/diagnostic/QEMU-gate/scheduler-affinity/GS/process regressions, native build, clean `make check`, kernel/ISO verification, repeated QEMU boot, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO generation, and production desktop/network smoke. The GitHub Release publication step was skipped on the PR event.
- Stage 1 Scheduler workflow #41963710086 completed successfully, including native x86-64 kernel build and Stage 1 scheduler certification.
- The combined-status query for the current main SHA returned no status entries; the available workflow-run lookup exposes PR-triggered runs only. Do not claim a post-merge push workflow from the candidate runs above.
- The stable release asset has not been independently verified against a production ISO built from `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`; the candidate run skipped GitHub Release publication. Stable-release verification remains open for this main snapshot.
- New boot finding: `memory_init()` rejected a Multiboot2 information-block start address above 16 MiB even though `boot/boot.S` identity-maps 1 GiB and the allocator manages the first 512 MiB. Multiboot2 does not require the information block to start below 16 MiB; a valid handoff above that address could leave the allocator empty and prevent boot.
- Candidate correction: branch `fix/multiboot-info-window-20261105` validates the 8-byte-aligned information-block start against the boot's 1 GiB identity map, independently caps the block length at 16 MiB, and verifies the complete block remains inside that identity map. The allocator still manages only the first 512 MiB; `reserve_range()` clips metadata reservations to that managed window, including a block that straddles its upper boundary. The boot-time boundary self-test covers 32 MiB, an address above 512 MiB, and the last identity-mapped page.
- Added `tools/test_multiboot_info_range.py`, wired it before toolchain installation in the Build workflow, and added the required serial milestone `ZEROOS: Multiboot2 info range policy self-test passed.`
- Candidate Build/QEMU for this new correction has not yet completed. No new boot pass or physical-hardware result is claimed.
- Remaining release/certification blockers: post-merge main workflow and current-main stable ISO verification; 600-second scheduler soak; physical Lenovo G560/device matrix. PR #26/#27 boot/scheduler evidence branches require reconciliation/rebase against current main. QEMU RTL8139/DHCP evidence does not certify a physical NIC.
- Overall implementation estimate remains approximately 43%; no percentage increase is assigned for this validation-policy fix.

## Candidate validation correction — PR #40 Build #1770 — 2026-11-05

- PR #40 first Build workflow #1770 failed at `Verify Multiboot2 information range handling`, before toolchain installation, native release build, clean `make check`, or any QEMU boot. The exact failing assertion expected the runtime boundary self-test to include a 17-byte (non-8-byte-aligned) total-size rejection; the C self-test did not yet contain that case. This was a regression-coverage mismatch, not a compiler or guest boot failure.
- Stage 1 Scheduler workflow #191 completed SUCCESS on the initial PR head, including native x86-64 kernel build and Stage 1 scheduler certification. It does not substitute for the full Build/QEMU gate.
- Corrected the C runtime self-test to reject the 17-byte size and made the source regression normalize whitespace before checking the call. The current candidate head is `c2010a2175ea6f73b0057143def8d4172fc54d65`.
- The exact-head rerun has not yet been returned by the available workflow lookup. Do not claim the new regression, native release build, QEMU, storage, or production desktop gates passed until a completed run for the updated PR head is inspected.
- PR #40 remains open and unmerged. Main's post-merge CI and stable ISO verification for `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4` remain separate release blockers. Overall completion estimate remains unchanged.
## PR #40 latest validation snapshot — 2026-11-05

- Stage 1 Scheduler workflow #203 completed SUCCESS on PR tip `7043444b45c5cd068651b7a2bb054851ae5d18cb`, including native x86-64 kernel build and Stage 1 scheduler certification.
- Build workflow #1782 for that same PR tip is pending and had not yet created a job at the last lookup. Build #1770 is the earlier failed run caused by the missing 17-byte runtime self-test case; Build #1781 was cancelled during PR close/reopen to trigger a fresh `reopened` validation event.
- The corrected C boundary case and whitespace-normalized source assertion are present on the current PR branch. No full Build, clean `make check`, QEMU, storage, or production-smoke pass is claimed for the corrected PR tip.
- PR #40 remains open/unmerged. PR #26 is 6 ahead/30 behind main, PR #27 is 1 ahead/29 behind, and broad PR #14 is 19 ahead/321 behind; rebase/reconcile before considering those branches.
## Latest PR #40 workflow snapshot — 2026-11-05

- On the reviewed PR tip `7043444b45c5cd068651b7a2bb054851ae5d18cb`, Stage 1 Scheduler #203 completed SUCCESS, including native kernel build and Stage 1 scheduler certification.
- Build #1770 failed at the new Multiboot2 source regression before toolchain installation or QEMU; the missing 17-byte runtime self-test case and whitespace-sensitive assertion were corrected afterward.
- Build #1782 was cancelled during the PR close/reopen used to request a fresh PR validation event. The latest observed Build #1789 for documentation tip `beaba6139cc06426ce5dc0243f6978a48e842e1f` is pending with no job started. Stage 1 #209/#210 were also queued/in progress at the last lookup; #203 is the completed pass.
- Therefore, the corrected source regression has not yet been shown passing in a completed Build workflow, and no QEMU, storage, or production ISO result exists for PR #40. Keep it open and unmerged.
- Main remains `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`; post-merge main CI and stable ISO verification for that SHA remain open. Overall completion estimate unchanged.
## Final candidate-head validation snapshot — 2026-11-05

- Final reviewed code/test head: `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99` (Multiboot2 information may be anywhere below the 1 GiB identity-map limit; total block size remains capped at 16 MiB; reservation is clipped to the allocator's first 512 MiB).
- Build #1810 for this head was pending with no job started at the last lookup. Build #1809 was cancelled. The earlier Build #1770 failed at the first version of the new source regression; the missing 17-byte size-alignment case was added afterward.
- Stage 1 #230 completed the native x86-64 kernel build and Stage 1 scheduler certification steps successfully, but the overall workflow conclusion was CANCELLED. Stage 1 #231 was pending with no job started. Do not label the current candidate's Stage 1 workflow green.
- No full Build, clean `make check`, QEMU boot, storage, production ISO, or desktop smoke result is established for the final 1 GiB-boundary code/test head.
- Local checkout was unavailable because the container could not resolve `github.com`; QEMU is not installed in the local environment. GitHub Actions is the required execution path.
- PR #40 remains open and unmerged. Post-merge main workflow and stable ISO verification for main `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4` remain open. Completion estimate unchanged.
## PR #40 latest CI result — 2026-11-05

- Stage 1 Scheduler #231 completed SUCCESS on code/test head `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99`. Both `Build native x86-64 kernel` and `Run Stage 1 scheduler certification` passed. This verifies compilation and Stage 1 scheduler certification for the 1 GiB Multiboot2-boundary code.
- Build #1810 was cancelled during overlapping PR validation events. Latest full Build #1816 for documentation tip `9c1d3b1d5d9fc04c0857056b2fe5dea6a0cd9928` remained pending with no job started at the last lookup. No new Multiboot2 source-regression, full `make check`, QEMU, storage, production ISO, or desktop result is established.
- The initial Build #1770 source-regression mismatch was corrected; the corrected regression has not yet completed in a successful Build workflow. PR #40 remains open/unmerged.

## 2026-11-06 — PR #40 merged: Multiboot2 information-block range

- Current main after merge: `f20ea855fc30baf54cdc5d45915d357266f2ae6e`. PR #40 merged the Multiboot2 handoff-range correction.
- The kernel now validates the information-block start against the first 1 GiB identity-mapped window, applies the 16 MiB limit to the total block size, requires the Multiboot2 alignment constraints, and reserves the block's intersection with the allocator-managed first 512 MiB. The allocator itself remains 512 MiB; no wider physical-memory support is claimed.
- Candidate code/test head: `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99`; final documentation tip validated by Build #1822 / run ID `41968388714` and Stage 1 Scheduler #243 / run ID `41968388659`.
- **Build #1822 completed SUCCESS.** Its job passed the release/diagnostic/QEMU/scheduler/process regressions, the new Multiboot2 range regression, native build, clean `make check`, kernel/ISO verification, repeated QEMU boot, scheduler fault diagnostics, q35 AHCI + NVMe two-boot persistence, production ISO build, and production desktop/network smoke. The GitHub Release publication step was skipped because the run was PR-triggered.
- **Stage 1 Scheduler #243 completed SUCCESS**, including native x86-64 kernel build and Stage 1 scheduler certification.
- Post-merge main verification remains distinct: the combined-status lookup for merge commit `f20ea855fc30baf54cdc5d45915d357266f2ae6e` returned no status entries, and the available commit-workflow lookup exposes PR-triggered runs only. Do not label the post-merge push workflow green from candidate evidence.
- The previously recorded stable-ISO byte comparison applied to the earlier `9d77ad3` image. No live stable-asset comparison against the new `f20ea85` main build is established here; main release publication and exact stable-asset verification remain open.
- Remaining evidence gaps: 600-second scheduler soak, physical Lenovo G560/device matrix, and post-merge main/release verification. Relevant open engineering queues include PR #26 (boot evidence/soak), #27 (scheduler certification), and #14 (broad cross-stage hardening; reconcile overlapping work before integration).
- **Implementation estimate unchanged (~43% overall).** This boot-handoff correction does not complete a stage or certify physical hardware.


## 2026-11-07 — latest main CI and stable-release freshness defect

- Latest `main` HEAD is `9a0d4d30d5cef5ca4842033c6a75abd589b1c93b`; its 12 commits after code-bearing `f20ea855fc30baf54cdc5d45915d357266f2ae6e` modify only the four master-document Markdown files. The latest executable code snapshot remains `f20ea855`.
- Main push Build #1823 (`42152327282`) completed successfully on `f20ea855`. Its regression steps, native build, clean `make check`, kernel/ISO checks, repeated QEMU boot matrix, scheduler fault diagnostics, AHCI/NVMe two-boot persistence, production ISO, production desktop smoke, and artifact publication steps all report success.
- Build #1823 uploaded and byte-verified the immutable `zeroos-f20ea85.iso`, but its log explicitly skipped the mutable stable alias because the current main SHA had advanced through documentation-only commits. This is a release-pipeline false-stale condition, not a kernel/QEMU failure.
- Current release metadata confirms the mismatch: `zeroos-f20ea85.iso` has SHA-256 `e40ac5276a83dc24f45866024a2871aa1ce7b6eaafc3dda64a4e22e9bee764d2`; stable `zeroos.iso` has SHA-256 `ef092a8c9cb2c7b98ec8af20ce53239b8d3b36cc4525ee833ef94376e2404e53`, matching the older `zeroos-c3c4eb6.iso`. Release notes still identify `c3c4eb6`.
- Candidate fix `fix/release-guard-docs-only-20261107`: fetch current main and compare the build SHA with current main while excluding only `docs/**` and Markdown files. Documentation-only advances may publish the already boot-tested code snapshot; any kernel, source, test, build, boot-config or workflow change still causes the stale-run guard to skip publication. Existing serialization, immutable-asset verification, stable backup/rollback, byte comparison and final-note ordering are retained.
- Updated `tools/test_release_publish_guard.py` to exercise the exact Git pathspec in a temporary repository: documentation-only successors must pass, while a kernel-source successor must be rejected. PR validation must still pass before merge.
- The stable release is currently behind the latest code-bearing main image. Do not call the release current until a successful main run updates `zeroos.iso` and release notes, and the downloaded stable bytes match the same run's production ISO.
- No kernel feature or completion percentage is added by this release fix. The previous overall estimate remains unchanged. Physical G560 certification and the 600-second scheduler soak remain separate outstanding gates.


## 2026-11-08 — PR #41 merged; post-merge validation in progress

- PR #41 (release freshness correction) merged to `main` as `fff32e9b35fa61f1911d43d45fc1b99aabfbdd57`. The merge changes the release publisher and its regression test plus these master documents; it does not change kernel source. The latest code-bearing kernel baseline therefore remains `f20ea855fc30baf54cdc5d45915d357266f2ae6e` until another executable-code commit lands.
- Candidate PR Build #1826 (run `42332516298`) and branch-push Build #1825 (run `42332496757`) both completed SUCCESS. Their job steps passed the release-publication regression, diagnostic-retention regression, fail-closed QEMU regression, Multiboot2 range regression, reproducible native build/check gate, three repeated QEMU boots (104 milestones each), SMP4, NX-disabled boot, failed-IPI recovery, scheduler panic-diagnostics, AHCI/NVMe two-boot persistence, production ISO build, and production desktop/network smoke. PR-event GitHub Release publication was correctly skipped.
- Stage 1 Scheduler #247 (run `42332516393`) and #246 (run `42332496715`) both completed SUCCESS.
- Post-merge main Build #1827 (run `42442854152`) was `in_progress` at the last check. Main Stage 1 Scheduler #248 (run `42442854128`) completed SUCCESS. Do not attribute candidate QEMU/storage evidence to the merged main run until #1827 completes.
- The live release API was checked after the merge: stable `zeroos.iso` still had SHA-256 `ef092a8c9cb2c7b98ec8af20ce53239b8d3b36cc4525ee833ef94376e2404e53`, and release notes still identified `c3c4eb6`. The immutable `zeroos-f20ea85.iso` asset had SHA-256 `e40ac5276a83dc24f45866024a2871aa1ce7b6eaafc3dda64a4e22e9bee764d2`. The stable alias is therefore still stale at this observation; publication and byte identity for the new main build are pending.
- The new guard fetches current main and compares the build tree while excluding only `docs/**` and Markdown files. This documentation-only update is intentionally kept separate from kernel changes; if Build #1827 reaches publication after this commit, its live diff check should permit the already boot-tested code snapshot. The main run's own log and final release bytes remain the acceptance evidence.
- Remaining gates: 600-second scheduler soak; physical Lenovo G560 boot/device matrix; physical SATA/NVMe, NIC, USB and graphics validation; expanded storage recovery/fault testing. Preserve all Stage 0–10 and canonical product requirements. Overall estimate remains unchanged (~43%).


## 2026-11-09 — post-merge release verified; QEMU timeout evidence hardening candidate

- Latest `main` HEAD: `1b2caeb7ce0a735f0b792c2f114ceaedc5a5062e` (documentation-only, `[skip ci]`). The release/CI code commit is `fff32e9b35fa61f1911d43d45fc1b99aabfbdd57`; the latest kernel-source baseline remains `f20ea855fc30baf54cdc5d45915d357266f2ae6e`.
- Main Build #1827 / run `42442854152` completed SUCCESS on `fff32e9`. Its exact job steps passed the release-policy regression, production-diagnostic retention regression, fail-closed QEMU regression, scheduler-affinity regression, Ring-3 GS ownership, process-parent/API/user-copy/range-unmap regressions, Multiboot2 range regression, native build, reproducible release gate, kernel-image verification, boot test, scheduler panic-diagnostics, AHCI/NVMe two-boot persistence, production ISO build, production desktop/network smoke, and GitHub Release publication.
- Main Stage 1 Scheduler #248 / run `42442854128` completed SUCCESS: compiler installation, native x86-64 kernel build, and Stage 1 scheduler certification.
- Build #1827's release log explicitly reports that main advanced only through documentation files and that it is publishing the boot-tested `fff32e9` code snapshot. It then reports: `ZEROOS: stable release ISO matches the boot-tested production ISO (sha256=18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a).`
- GitHub Release metadata confirms `zeroos-fff32e9.iso` and `zeroos.iso` are both 12,369,920 bytes and both have SHA-256 `18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a`. Release notes identify commit `fff32e9`. The P0 stable-alias alignment blocker is **CLOSED for this boot-tested code snapshot**. The image is a legacy-BIOS/SeaBIOS-tested live ISO, not a disk installer and not physical-G560 certification.
- New boot-test audit finding: `tools/boot_test.sh` accepts QEMU exit status 124 or 137 but previously did not verify that GNU `timeout` had actually reached its requested deadline. An early QEMU exit with status 124, or an external SIGKILL yielding 137, could be mistaken for a completed observation if serial milestones had already been emitted.
- Candidate branch `fix/boot-timeout-duration-guard-20261109` changes the gate to use `timeout --verbose`, requires the supervisor's explicit `sending signal TERM` deadline marker before milestone acceptance, removes stale timeout logs, and retains `timeout.log` as a CI artifact. The fail-closed regression now simulates early 124/137 exits and requires them to fail before milestone evaluation. Candidate CI is pending; this is test-harness hardening, not a new kernel feature or QEMU pass.
- Open evidence gates remain: execute the optional 600-second/four-vCPU scheduler soak; certify physical Lenovo G560, SATA/NVMe, NIC, USB, and graphics behavior; expand storage crash/recovery fault injection. PR #26 (boot evidence/soak) and PR #27 (scheduler certification) are stale/diverged and need selective reconciliation; PR #14 is a broad integration branch and must not be merged wholesale.
- Preserve all Stage 0–10 and canonical product requirements. Overall estimate remains approximately 43%; no completion credit is assigned for release-pipeline or test-harness changes.



## 2026-11-09 — first boot-timeout candidate CI correction

- Candidate PR #42 Build #1829 (run `42558109355`) and PR Build #1830 (run `42558124850`) stopped before compiler installation/native build/QEMU at the existing `tools/test_interrupt_gs_entry.py::test_qemu_boot_timeout_force_kills_paused_emulator` source assertion.
- The failure was an outdated test expectation for the exact command string. The candidate correctly added `LC_ALL=C timeout --verbose` and the deadline TERM-marker check, but the cross-suite GS/boot regression still asserted the previous unprefixed `timeout --kill-after=5s` command.
- Updated the cross-suite regression to assert the new verbose command, the retained timeout log, and that the deadline marker is checked before serial milestones. Removed an unused test-module import and clarified fresh-log comments.
- This is a test-contract mismatch, not a kernel compile, guest boot, or QEMU failure. No native build or QEMU result is claimed for Build #1829/#1830. A new exact-head Build is required.


## 2026-11-09 — QEMU timeout-deadline guard merged

- PR #42 merged to main as 1a57d5cebe0e1eff87fd10450be841708de4e01d. Scope: tools/boot_test.sh, fail-closed boot-gate tests, the cross-suite boot/GS source assertion, CI artifact retention, and these master documents. No kernel source was changed.
- The previous gate accepted QEMU exit status 124 or 137 without proving that GNU timeout had reached the requested observation deadline. The new gate runs LC_ALL=C timeout --verbose --kill-after=5s, requires the explicit 'timeout: sending signal TERM to command' marker before checking serial milestones, removes stale timeout.log before each iteration, and retains the fresh log in the boot-diagnostics artifact.
- Regression tools/test_boot_gate_fail_closed.py now rejects early 124/137 results before milestone evaluation and preserves the full-window timeout cases. The cross-suite tools/test_interrupt_gs_entry.py assertion was updated to verify the new command and guard ordering.
- Exact candidate head 3f36bb5e0eb9de9bcd16df39f912f382a37716b2: Build #1833 (push, run 42558262851) and Build #1834 (PR, run 42558267310) both completed SUCCESS. Both Build jobs passed the release-policy, diagnostic-retention, fail-closed boot, scheduler-affinity, GS, process-parent/API/user-copy/range-unmap, and Multiboot2 regressions; native x86-64 build; reproducible release gate; kernel-image verification; boot test; scheduler panic diagnostics; AHCI/NVMe two-boot persistence; production ISO build; production desktop/network smoke; and diagnostics/artifact retention. The PR-event release-publication step was skipped by design.
- Candidate Stage 1 Scheduler #254 (run 42558262771) and #255 (run 42558267278) both passed compiler setup, native kernel build, and Stage 1 certification.
- Candidate Build #1833 boot-diagnostics artifact 13648807591 contains timeout.log with the expected deadline marker: timeout: sending signal TERM to command 'qemu-system-x86_64'. The job log records all three repeated QEMU boots passing all 104 configured milestones; it also records the 32-bit entry and long-mode markers on each iteration.
- Earlier candidate Build #1829/#1830 failed before compilation because an existing GS/boot source assertion still expected the old command literal. The assertion was updated; exact final-head Build #1833/#1834 passed. Those earlier failures were test-contract mismatches, not guest boot failures.
- Post-merge main Build #1835 (run 42560302805, commit 1a57d5d) is in progress at the reproducible release gate at this documentation snapshot. Main Stage 1 Scheduler #256 (run 42560302640) completed SUCCESS. Do not attribute candidate QEMU/storage/desktop results to the post-merge main run until #1835 completes.
- The currently published stable and versioned ISO assets remain aligned to the previous release-tested snapshot fff32e9, both SHA-256 18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a. The new merge has not yet had its own post-merge main Build/release verification; no claim is made that the stable alias identifies 1a57d5d.
- Remaining gates: complete main Build #1835 and verify its boot-test, storage, production smoke, and release steps; execute the 600-second/four-vCPU scheduler soak; certify physical Lenovo G560, SATA/NVMe, NIC, USB and graphics; continue storage crash/recovery and kernel/process lifecycle hardening. Preserve every Stage 0–10 and canonical product requirement. Overall estimate remains unchanged (~43%); this test-integrity fix does not add a kernel feature.

## 2026-11-09 — post-merge main boot and release verified

- Main Build #1835 (run 42560302805) completed SUCCESS on code-bearing commit 1a57d5cebe0e1eff87fd10450be841708de4e01d. Main Stage 1 Scheduler #256 (run 42560302640) completed SUCCESS.
- Build #1835 passed every configured job step: release-policy and diagnostic-retention regressions; fail-closed QEMU boot regression; scheduler-affinity, Ring-3 GS, process-parent/API/user-copy/range-unmap, and Multiboot2 regressions; native build; reproducible release gate; kernel-image verification; QEMU boot test; scheduler panic-diagnostics; AHCI/NVMe two-boot persistence; production ISO; production desktop/network smoke; diagnostics/artifact upload; and GitHub Release publication.
- QEMU boot test: iterations 1/3, 2/3 and 3/3 each passed all 104 configured milestones with no failure markers. Each iteration also reported the 32-bit entry and long-mode markers. The retained timeout.log in artifact 13649770651 contains the GNU timeout deadline marker: timeout: sending signal TERM to command 'qemu-system-x86_64'.
- Storage evidence: the same artifact contains serial-disk1.log and serial-disk2.log. Both show SATA and NVMe discovery, both destructive driver tests passing, /data mounted, boot counters 1 (previous 0) and 2 (previous 1), the persistent-file check, the Ring-3 fsync probe, and Stage 3 certification completion. Neither log contains a panic/failure marker; the storage workflow step concluded SUCCESS. The job log emits a transient storage ERR-trap diagnostic between sequential boots; the retained per-boot logs are the deciding evidence and confirm both boots passed.
- Production smoke: the desktop session reached 'interactive desktop session ready'; RTL8139 attached, DHCP bound 10.0.2.15, and the QEMU first-hop gateway resolved. This is QEMU device evidence, not physical NIC certification.
- Release freshness: Build #1835 observed that main advanced only through documentation files after its tested SHA and explicitly allowed publication of the boot-tested 1a57d5d code snapshot. The release log confirms stable ISO SHA-256 082bd06046aad31f8f9d2d39b20b5361b46d0a44cd39ddda26bff07a321e58cd.
- GitHub Release metadata confirms zeroos-1a57d5c.iso and zeroos.iso are both 12,369,920 bytes and have identical SHA-256 082bd06046aad31f8f9d2d39b20b5361b46d0a44cd39ddda26bff07a321e58cd. Release notes identify commit 1a57d5c and describe a GRUB/SeaBIOS legacy-BIOS El Torito live ISO; there is no disk installer.
- The ISO verifier still emits a generic 'THIS IMAGE WILL NOT BOOT' warning when optional pycdlib cross-check is unavailable. In this run the actual QEMU boot test passed 3/3, so that optional-tool warning is not evidence of a boot failure; improve the wording separately.
- The P0 post-merge boot/release gate is CLOSED for code snapshot 1a57d5d. Remaining gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot/device matrix; physical SATA/NVMe, NIC, USB and graphics; expanded physical crash/power-cut recovery. Overall estimate remains unchanged (~43%); PR #42 changes boot-test evidence, not kernel features.

## 2026-11-10 — ordered-data writeback failure found; fix on candidate branch

- Current `main` HEAD at review: `e1392c094e1ea58594cee6907001858fec361f96`; latest code-bearing commit: `1a57d5cebe0e1eff87fd10450be841708de4e01d`. The intervening main commits are documentation-only.
- Latest verified main evidence remains Build #1835 (run `42560302805`) and Stage 1 Scheduler #256 (run `42560302640`), both SUCCESS. Build #1835 passed the configured native build/check, three QEMU boots (104 milestones each), storage persistence, production desktop/network smoke, and release publication. The stable/versioned ISO pair for `1a57d5c` has matching SHA-256 `082bd06046aad31f8f9d2d39b20b5361b46d0a44cd39ddda26bff07a321e58cd`.
- Code review found a storage-integrity defect in `zj_commit_locked`: it discarded the return value from ordered page-cache writeback and continued journaling metadata. A failed write of newly allocated file data could therefore be followed by a durable metadata commit that exposes unwritten/stale contents.
- Candidate branch `fix/zjfs-ordered-data-writeback-20261110` now propagates the writeback error, aborts the transaction, marks the filesystem ERROR/read-only through the existing abort path, and returns before `zj_sb_to_txn` or journal writes.
- Added a boot-time RAM-disk regression that injects persistent EIO only into the allocated data block, requires commit failure and an abort with no commit-count increase, then remounts and verifies the uncommitted file is absent. Added a source-contract regression and a required serial boot milestone.
- **Candidate CI/QEMU results are pending at this documentation snapshot.** Do not attribute the candidate fix or its new milestone to main, and do not increase completion estimates until the exact candidate Build/QEMU workflow passes.
- Remaining open gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and NIC/USB/graphics/storage certification; broader physical crash/power-loss recovery; clean ACPI S5 shutdown remains unmerged (open PR #9 is highly divergent). Overall estimate remains ~43%; no progress credit for documentation or test infrastructure alone.

## 2026-11-10 — current main review and ordered-data durability barrier candidate

- Reviewed `main` HEAD `3f42def2a0695c53f6d9b6d37d807ce627feaae0`. PR #43 is closed and its ordered-data writeback error-propagation change is present in main. The tested PR head was `fb1e973b0b41ebeb273c37350bd0bb0d785c1b09`; comparing it to the main merge commit reports one additional commit and no changed-file delta.
- PR Build #1837 (run `42747010883`, head `fb1e973b0b41ebeb273c37350bd0bb0d785c1b09`) and Stage 1 Scheduler #258 (run `42747011119`) completed successfully. Build #1837's successful steps include the new ordered-writeback source regression, native x86-64 build, reproducible release gate, kernel/ISO verification, the three-boot QEMU gate (105 required milestones), scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO generation and production desktop/network smoke. The GitHub Release publication step was skipped because this was a PR run.
- The post-merge push-triggered main workflow for `3f42def2a0695c53f6d9b6d37d807ce627feaae0` was not returned by the available commit-workflow/status queries. Do not label post-merge main CI as passed based on the PR run. The last release snapshot recorded in the repository documents remains `1a57d5c`; a release for `3f42def2a0695c53f6d9b6d37d807ce627feaae0` has not been verified in this review.
- Additional storage-integrity finding: ordered page-cache writeback completion does not itself prove data reached stable media. The commit protocol needs a device FLUSH barrier after all ordered data writes complete and before any journal metadata/commit record is submitted. The later journal FLUSH cannot guarantee that ordering if the device reorders volatile-cache writes.
- Candidate branch `fix/zjfs-ordered-data-flush-barrier-20261110` adds that pre-journal FLUSH, aborts/read-only on barrier failure, injects EIO into the first FLUSH in a RAM-disk runtime test, and verifies after remount that the uncommitted file is absent. A source-contract regression and required QEMU boot milestone are included. Historical candidate status before PR #44 completed validation; superseded by the merged Build #1854 result below.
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



## 2026-11-11 — block-layer in-flight FLUSH barrier merged; main release verified

- Latest code-bearing main commit: `1af592d300e648ffddb7e76f644d28d9156c34fb` (PR #46).
- Fix: `kernel/storage/block.c:block_barrier_sequence()` now includes the earliest dispatched `BLOCK_OP_FLUSH` still present in `device->inflight`, not only `device->flush_waiting`. Dispatch removes a FLUSH from the waiting list; retaining its sequence as the active barrier prevents requests submitted after that FLUSH from overtaking it before completion.
- Runtime regression in `kernel/storage/test_block.c`: a one-shot stalled FLUSH is confirmed DISPATCHED, a later write remains QUEUED, and completing the FLUSH releases the later write. Required boot milestone: `ZEROOS: storage block in-flight flush barrier passed.`
- Added `tools/test_block_flush_barrier.py`; CI also runs fail-closed storage-persistence and boot-diagnostic regressions. The workflow now preserves the original failing status while printing diagnostic tails.
- Candidate Build #1899 (push) and #1900 (PR) passed on exact candidate head `8e69f8fb4a4f91e2a354744f4bd8ae76ef311efd`; Stage 1 #320 and #321 passed. PR #46 merged as `1af592d`.
- Post-merge main Build #1901 (run 42952878802) completed successfully; main Stage 1 #322 (run 42952878772) completed successfully.
- Main Build evidence: native x86-64 build and reproducible release gate passed; kernel image verified; three QEMU boots each reached all 107 required milestones; SMP4, NX-disabled, failed-IPI recovery and scheduler panic-diagnostic gates passed; the q35 AHCI+NVMe two-boot persistence step passed; production ISO and production desktop/network smoke passed.
- The Build workflow published `zeroos-1af592d.iso` and updated `zeroos.iso`. Both are 12,374,016 bytes and have identical SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. Release notes identify `1af592d`, legacy BIOS El Torito boot, and a live session; no disk installer is included.
- The ISO verifier still emits its generic one-warning summary even though the same production image passed QEMU boot. Keep that verifier warning visible; do not reinterpret it as a QEMU failure or as proof of hardware compatibility.
- P0 build/boot/release verification is closed for code-bearing snapshot `1af592d`. Remaining gates include the 600-second/four-vCPU scheduler soak, physical Lenovo G560 and device matrix, physical power-loss/recovery, and clean ACPI S5 shutdown.
- Code-review follow-up (not yet fixed or runtime-reproduced): `block_complete()` checks `state == BLOCK_REQ_DISPATCHED` but decrements `inflight_count` even when the request is no longer found in `device->inflight`. A duplicate IRQ/reset completion in the unlink-to-finalize window may therefore decrement accounting twice. Add an in-flight membership guard and deterministic regression as a separate P1 fix; do not claim it is already fixed.
- Overall completion estimate remains approximately 43%; no percentage increase for CI, release-pipeline or documentation work.



## 2026-11-12 — duplicate block completion fix merged; release validation blocked

- PR #47 merged as `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9`. `kernel/storage/block.c:block_complete()` now requires actual in-flight-list membership, rejects a zero in-flight count, and claims `BLOCK_REQ_COMPLETING` while holding the device lock before unlink/accounting. The deterministic stale-callback runtime regression, source-contract regression, CI invocation and boot milestone are in main.
- Exact candidate evidence before merge: Build #1904 (push) and #1905 (PR) passed on code SHA `abac8c3c027416755102d44f2a5301c0be1372a9`; Stage 1 #325/#326 passed. The Build completed native `make check`, kernel/ISO verification, 3/3 QEMU boots with 108/108 milestones each, SMP4/NX-disabled/failed-IPI/scheduler diagnostics, two-boot AHCI/NVMe persistence and production desktop/network smoke. The retained boot artifact includes the new duplicate-completion milestone; storage counters advanced 0→1→2 across the two boots.
- Post-merge main Stage 1 #327 (run `43144281205`) and #328 (run `43144667521`) passed on `2dac661`. Main Build #1906 (run `43144281250`) and #1907 (run `43144667493`) both failed at the reproducible `make check` gate before kernel-image/QEMU/storage/release steps. Exact compiler diagnostics: `tests/crypto_test.c:72:5` and `tests/crypto_test.c:101:36`, `-Werror=unterminated-string-initialization`; the fixed-size byte arrays intentionally omitted the string terminator.
- PR #48 (`1342d6f91a9a8b1869678aa0839ea868b16df05f`) changes only `tests/crypto_test.c`: inferred-size arrays, `sizeof(...)-1` lengths and compile-time 114/34-byte assertions. Its Build #1908 (push) and #1909 (PR) passed the reproducible `make check` gate and kernel-image verification, and Stage 1 #329/#330 passed; however, both full Builds failed QEMU boot iteration 1. The serial log stops after `ZEROOS: Multiboot2 info range policy self-test passed.`; 105/108 milestones are absent. QEMU reports #UD, then #GP error `0x32`, then a triple fault at RIP `0x11a5db`. This is observed on the candidate snapshot; causality from the test-only change is not established. Do not merge PR #48.
- Stable release remains the older `zeroos-1af592d.iso` / `zeroos.iso`, both 12,374,016 bytes with SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. It is not yet verified against `2dac661`; P0 stable-release freshness is OPEN.
- Next concrete action: retain the failing `build/zeroos.elf` and linker map from PR #48's QEMU failure, symbolicate RIP `0x11a5db` against that exact ELF, and compare the early memory/GDT path and layout with successful Build #1905 before changing kernel code. Then rerun the full Build/QEMU/storage/production gates; only publish stable ISO after byte-for-byte comparison.
- Other open gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560, SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; clean ACPI S5. PR #26 is 6 ahead/101 behind, #27 1/100, #14 7/186, #9 4/293, #8 147/293, #6 19/392 and #4 10/392; selectively rebase/review rather than blind-merge.
- Overall implementation estimate remains approximately 43%. No completion credit for documentation, CI infrastructure or test-only portability work.


## 2026-11-12 — pinned-runner and boot-artifact diagnostic candidate

- Main HEAD is `52ef007547e06045bf1c07998d78f581de71779c` (documentation-only) after code-bearing main commit `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9`. PR #47's block duplicate-completion guard is merged. Main Stage 1 #327/#328 passed; Main Build #1906/#1907 failed at `make check` before QEMU on the Ubuntu 26.04 hosted runner because GCC promoted two RFC 8439 fixed-size string-initializer diagnostics to errors.
- PR #48 fixes the host-test declarations using inferred array sizes, `sizeof(...)-1`, and compile-time 114/34-byte assertions. Its current head is `318faf3f16ef3e0f6c40f60365e6a28611feb1f8`; both Build and Stage 1 workflows are explicitly pinned to `ubuntu-24.04`, with `tools/test_ci_runner_image.py` enforcing the pin.
- Earlier PR #48 Build #1908/#1909 runs were on Ubuntu 26.04, before the runner-pin commit. Build #1909 passed host checks and kernel-image verification but failed the first QEMU boot: serial stopped after the Multiboot2 range self-test; QEMU logged #UD at RIP `0x11a5db`, then #GP error `0x32`, then triple fault. The downloaded diagnostics artifact `13911377252` contains only timeout/debug/serial/QEMU logs; it has no failing ELF or linker map, so the RIP cannot yet be symbolicated.
- Candidate follow-up now adds `-Map=$(BUILD)/zeroos.map` to the kernel link and retains the exact `zeroos.elf`, linker map, and ISO in failure-safe boot and production artifacts. `tools/test_boot_image_artifacts.py` guards this retention contract. This is diagnostic infrastructure; it does not claim to fix the observed triple fault.
- No status entries or PR-triggered workflow run were returned for exact head `318faf3`; validation of the pinned runner is therefore still unverified. The artifact-retention follow-up must also pass the full Build/QEMU/storage/production gates before merge.
- Stable release remains `zeroos-1af592d.iso` / `zeroos.iso`, SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`; it does not certify main code commit `2dac661`. P0 release freshness remains open.
- Next action: complete the new pinned-runner Build, inspect its retained ELF/map if QEMU fails, and only then merge and publish after a fresh main Build and stable/versioned ISO byte comparison. The 600-second scheduler soak and physical G560/device/power-recovery matrix remain open. Overall estimate remains ~43%.


## Candidate follow-up — exact code/test state

- Code/test commit `e141602158927633f76216d7b85d9e885ba0586b` adds `-Map=$(BUILD)/zeroos.map`, preserves the exact certification/production ELF, linker map and ISO in always-uploaded artifacts, and adds `tools/test_boot_image_artifacts.py`.
- Local Python syntax checks, runner-pin fixture regression, artifact-retention fixture regression, and GNU ld map-output smoke all passed. These are bounded local checks, not a full repository build or QEMU boot.
- The exact commit's combined-status and PR-workflow lookup returned no entries. The pinned Ubuntu 24.04 Build/QEMU/storage/production result remains unverified; PR #48 is open and the branch is one commit behind main. No merge or release claim is made.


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


## 2026-11-16 latest verified snapshot — main and PR #54

### Main branch — released and QEMU-validated
- Main HEAD: `aaf09738a9b3762e2e0b038addba8ca22421cf64`.
- Main Build #1949 (run `43798556648`) and Stage 1 Scheduler #370 (run `43798556505`) both passed on that exact SHA.
- The Build reported `boot_test: PASS - 3/3 boots reached every milestone`; each boot reached all 112/112 required milestones and recorded 32-bit entry plus long-mode markers.
- SMP4, NX-disabled boot, failed-IPI recovery, scheduler panic-diagnostics certification, AHCI/NVMe persistence over two boots, production ISO generation and production desktop/network smoke all passed.
- The stable and versioned ISO assets `zeroos-aaf0973.iso` and `zeroos.iso` are both 12,378,112 bytes and have matching SHA-256 `4afd97c7b7b14d1f0fcb3d04a4f6c0a7bb70c54e4d8d1dff8f75e0f4c8d1d6a2`. This is the currently verified main release snapshot.
- The ISO verifier now reports `PASS with 1 warning(s); required ISO 9660 and El Torito bootability checks passed`. The sole warning is that optional `pycdlib` independent parsing is unavailable; it is not a boot-failure claim. QEMU remains the direct guest boot evidence.

### Candidate PR #54 — exclusive process/thread reaping
- Candidate branch: `fix/process-child-reap-claim-20261116`; final code head: `a48de5e2045e65d185da444adb5fcc84f821de2d`; PR remains open and unmerged.
- The exclusive zombie reaper claim is now used by all audited kernel-owned final-thread teardown paths: userspace probes/services in `kernel/user.c`, session certification in `kernel/session.c`, and storage userspace certification in `kernel/storage/storage.c`. The claim is acquired before `thread_reap()`, then `process_reap()` runs while the claim remains held; failed helper paths cancel the claim.
- `tools/test_process_child_reap_claim.py` now has 16 source-contract regression methods, including user-probe, session and storage teardown ordering. The CI step `Verify process child reap ownership` passed on the final candidate.
- Candidate Build #1966 (push run `43803753228`) and Build #1967 (PR run `43803760217`) both passed on the exact final candidate SHA. Stage 1 Scheduler #387 (push run `43803753290`) and #388 (PR run `43803760200`) also passed.
- Candidate Build verified native x86-64 compilation, clean `make check`, kernel image, 3/3 QEMU boots with 113/113 milestones each, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO and production desktop/network smoke.
- The PR workflow preserved `zeroos-release`, boot diagnostics and production boot diagnostics artifacts. GitHub Release publication was skipped because this was a PR build; no candidate stable alias or release is claimed.

### Candidate failure analysis retained
- Earlier Build #1961 failed in the blocking IPC pipe-writer self-test after the probe's data path completed; kernel-owned cleanup in `kernel/user.c` was detaching the final thread and calling `process_reap()` without the new exclusive claim. Commit `dc60c4b` added a claim-aware helper and migrated all user.c probe/service cleanup paths.
- Build #1962/#1963 then reached session certification and failed at `session certification failed: thread reap`; `kernel/session.c` was still using the old unclaimed sequence. Commit `4fdc95a` claims the session process before detaching its final thread.
- Build #1964/#1965 then reached storage Stage 3 and failed at `storage certification failed: user probe thread reap`; `kernel/storage/storage.c` had the same missed call site. Commit `a48de5e` claims the storage probe process before thread detach.
- The final #1966/#1967 runs passed the full boot and storage gates. The earlier failed runs remain historical evidence; they are not represented as successful.

### Remaining release and hardware gates
- Main QEMU build/boot/ISO/release freshness is verified for `aaf0973`; PR #54 was merged as `99355334375300383b7eeb1c956babfe3ab2db5c`; post-merge main Build #1970 and Stage 1 #391 are in progress.
- Still open: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot; physical SATA/NVMe/NIC/USB/graphics matrix; physical power-loss and recovery tests; ACPI S5 shutdown; standalone disk installer; physical display/input certification.
- The PR cleanup step emitted a non-blocking Git submodule cleanup warning for `.claude/worktrees/hardening-mem-safety` because it has no URL entry in `.gitmodules`; both full Build workflows still concluded success. Track repository cleanup separately; it did not fail build or boot gates.
- Overall completion estimate remains approximately 43%. CI and documentation do not earn feature-completion credit. No physical-hardware capability is claimed from QEMU evidence.


## Historical 2026-11-17 post-merge update — PR #54 (superseded by 2026-11-18)

- PR #54 (`fix(process): claim child reaping before teardown`) merged to main as `99355334375300383b7eeb1c956babfe3ab2db5c` using squash merge after review of its bounded child-list, exclusive reaper-claim, syscall wait, and kernel-owned cleanup changes.
- Exact final PR head `551374301154ca8de6c84acb341640489bca33b8`: Build #1968 push and #1969 PR passed; Stage 1 Scheduler #389 and #390 passed. Build #1969 executed all 16 methods in `tools/test_process_child_reap_claim.py`, native x86-64 build, clean `make check`, kernel-image verification, 3/3 QEMU boots with 113/113 milestones each, SMP4, NX-disabled, failed-IPI recovery, scheduler diagnostics, q35 AHCI/NVMe two-boot persistence, production ISO, and desktop/network smoke.
- Post-merge main Build #1970 (run `44006506107`) and Stage 1 Scheduler #391 (run `44006506109`) are running on this exact merge commit. At documentation update time, the new source-regression steps had passed; build-tool installation and scheduler certification were still running. Do not claim post-merge QEMU or release publication until these workflows finish.
- GitHub Release assets still identify `aaf0973`; stable/versioned assets are byte-identical at 12,378,112 bytes and SHA-256 `4afdc8a2d519e2ecdfb39b65c58538c33bc441825623033976a04c9afe6503d7`. This is the previous main release, not the new merge commit.
- Remaining product gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics certification; physical power-loss recovery; ACPI S5; standalone disk installer; physical desktop display/input. Overall estimate remains ~43%; CI and documentation do not count as feature completion.


## Daily engineering update — 2026-11-24

- Main code commit: `04732d7e50a97f1463aba027eb9ee486022b9146` (PR #58 merged).
- Implemented: `block_request_add_buffer()` rejects null requests, end-exclusive physical range overflow, overflowing existing segment ranges, and `segment_count > BLOCK_MAX_SEGMENTS` before segment indexing. Runtime and source regressions plus a boot milestone were added.
- Candidate exact-head Build #2020 passed (run 45104643866): source regressions, native build, reproducible `make check`, kernel/ISO verification, QEMU Boot test step, scheduler diagnostics, AHCI/NVMe two-boot persistence, production image and desktop/network smoke. The run published CI artifacts; GitHub release publication was skipped for the PR event.
- Post-merge main Build #2021 (run 45318017587) and Stage 1 #442 (run 45318017602) were started for `04732d7` and are in progress as of this update. Do not mark the merged commit QEMU-certified until those main runs finish.
- Previous main Build #2013 / Stage 1 #434 passed on `af3e6bf`; stable release hash was verified for that older code snapshot. The stable ISO must be refreshed only after post-merge main production validation.
- Release blocker: post-merge Build/QEMU/storage/production evidence and stable ISO publication for `04732d7`.
- Physical G560/device/power-loss certification, 600-second SMP scheduler soak, ACPI S5, standalone installer, and physical desktop input/display remain open.
- No overall completion percentage change; CI and documentation work do not count as feature completion.


## Evidence correction — 2026-11-24 08:43 IST

- Main Build #2021 (run 45318017587) remains in progress on code-bearing merge `04732d7`; last observed active step was the reproducible local release gate after source regressions and native compilation completed.
- Main Stage 1 #442 (run 45318017602) was cancelled after a subsequent documentation-only push. Do not mark it passed. Candidate Stage 1 #439 passed on code commit `883a332`; rerun main Stage 1 after Build #2021 if an exact main-HEAD result is required.
- PR #58 candidate Build #2020 (run 45104643866) completed successfully with the QEMU boot-test step, scheduler diagnostics, AHCI/NVMe persistence, production image and desktop/network smoke. This supports candidate acceptance; main Build #2021 and release freshness are still pending.


## 2026-12-04 — main evidence refresh and GPT unique-GUID candidate

- PR #67 documentation synchronization merged as `0c9ef0acdc8c745fcbf9442e14c4767645dca591`. Its exact head `4fcc78e` passed Build #2142 (run 47025719478) and Stage 1 #563 (run 47025719241).
- The preceding code-bearing main `d95c2f2e` passed Build #2136 (run 47025610353) and Stage 1 #557 (run 47025610384). Build #2136 completed native x86-64, clean reproducible `make check`, kernel verification, QEMU, SMP4/NX-disabled/failed-IPI/scheduler diagnostics, AHCI+NVMe two-boot persistence, production ISO, desktop/network smoke and release publication. PR-head Build #2137 also passed; its branch-run release status is not substituted for main release evidence.
- Latest main docs merge `0c9ef0` triggered Build #2143 (run 47253350243) and Stage 1 #564 (run 47253350239); both were in progress at this review checkpoint. Freshness for this exact main head remains pending.
- Candidate branch `fix/storage-gpt-unique-guid-20261204` rejects used GPT entries with a zero or duplicate unique partition GUID. Existing parser checked CRC, usable bounds and overlap but not identity uniqueness; duplicates can make partition identity ambiguous. Added parser error, runtime tests that reseal both primary/backup arrays and headers, guest milestone, source-contract regression and Build CI wiring.
- Candidate CI has not run yet. Do not call this fix boot-tested or merge before exact-head Build/QEMU/storage/production and Stage 1 pass.
- Remaining gates: main protection (previously reported disabled; recheck), 600-second/four-vCPU scheduler soak, physical Lenovo G560 and storage/NIC/USB/graphics matrix, physical power-loss recovery, ACPI S5, standalone installer/recovery, physical desktop display/input, Stage 2 pipe semantics and later browser/media/AI/compatibility. Preserve all Stage 0–10 requirements; no implementation percentage increase.


## 2026-12-05 — latest main evidence and GPT candidate build correction

- Latest main HEAD observed: `0c9ef0acdc8c745fcbf9442e14c4767645dca591` (documentation-only successor to code-bearing `d95c2f2e788f5691c06b5020b83bc89124564499`). Main Build #2143 (run 47253350243) and #2144 (run 47253397529) completed successfully; exact Build #2144 log reports 3/3 QEMU boots, each with all 121 required milestones. Main Stage 1 #564 (run 47253350239) and #565 (run 47253397533) passed. Build #2143 completed storage persistence, production ISO, production smoke and release publication; Build #2144 release publication was skipped. Do not attribute candidate GPT code to main or the current release.
- PR #68 GPT unique-partition-GUID candidate head `6bc2f005d60a3b7a7f19853b0240d8c617046fa6` failed Build #2161 (run 47253672132) and Stage 1 #582 (run 47253672010) at compile time: `kernel/storage/test_gpt.c:244: implicit declaration of function 'strcmp'` under `-Werror`. The new freestanding test already includes `../kstring.h`, which declares `memcmp`, not libc `strcmp`. The GPT source-contract regression passed; boot/QEMU/storage/production gates were skipped after compilation failed.
- Corrective commit `282d64255c6c10b34931c4d7d5b5eca680dc7dff` replaces that assertion with bounded `memcmp(..., sizeof("unique-guid"))`, including the terminating NUL, consistent with the kernel's freestanding string API. This is a build-blocker correction, not evidence that the GPT feature has passed. New exact-head Build and Stage 1 results are pending; no local full build was possible because this runtime could not resolve github.com for git clone.
- Next: inspect exact-head CI for branch `fix/storage-gpt-unique-guid-build-20261205`; require compiler, clean `make check`, QEMU milestones, SMP4/NX-off/failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO/smoke and Stage 1 before merge. Then run fresh main checks and verify release digest equality.
- Release/hardware blockers remain: main branch protection/re-required checks, 600-second four-vCPU scheduler soak, physical Lenovo G560 boot and device matrix, physical power-loss recovery, ACPI S5, standalone installer/recovery, and physical desktop input/display. Stage 2 pipe semantics and later browser/media/AI/compatibility remain open. Preserve all Stage 0–10 requirements; do not raise completion estimates for CI/docs.

## 2026-12-07 — scheduler certification contract merged; exact-main boot gate pending

- PR #71 merged by squash as `a90f87513a5d3391961129e32cc1b2e8abea9ca9`. The scoped change strengthens Stage 1 scheduler certification: required serial markers must be emitted by kernel sources, linked scheduler/task symbols are checked in the ELF, and the stale `scheduler_sleep_until` symbol is replaced by the implemented `scheduler_sleep_ticks`. Kernel scheduler runtime behavior was not changed.
- Exact PR head `f5e3c2e77a5b27d715f726c92dd97b2cb293672d`: Build #2209 [run 47620090868] PASS and Stage 1 #630 [run 47620090853] PASS. PR CI passed source regressions, native x86-64 compilation, `make check`, QEMU 3/3 required milestones, scheduler fault diagnostics, AHCI/NVMe persistence, production ISO and production smoke. PR workflow is not release publication evidence.
- Main predecessor `f2c2c0235772e08e9ad1399b60ed177bad62ccfe`: Build #2170 [run 47599466755] PASS and Stage 1 #591 [run 47599466754] PASS. Build includes full QEMU boot test, storage persistence, production ISO/smoke and release publication. Do not transfer this boot evidence to the newly merged `a90f875` head.
- Post-merge main Build #2210 [run 47737864732] was queued at this review. Exact-main Stage 1 and release freshness remain pending; retain the predecessor release until the new head's CI and asset digest are confirmed.
- Main branch is unprotected (`protected=false`; required checks off). Configure Build and Stage 1 as required checks.
- Remaining P0/P1 release gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and SATA/NVMe/NIC/USB/graphics matrix; physical interrupted-write/power-loss recovery; ACPI S5; standalone installer/recovery; physical desktop input/display; Stage 2 bounded pipe semantics (PR #6). Later browser/media/AI/compatibility. Preserve Stage 0–10 and all product requirements; no completion estimate increase for CI/test hardening.

## 2026-12-08 — latest main CI/QEMU/release evidence verified

- Latest main HEAD reviewed: `1a947f8343055f2578470c3103924e66d5f20757` (documentation-only commit after code merge `a90f87513a5d3391961129e32cc1b2e8abea9ca9`).
- Exact latest-main Build #2211 [run 47737929787] and Stage 1 #632 [run 47737929851] both completed SUCCESS on the documentation HEAD. Build #2211 passed all source-contract checks, native x86-64 build, clean reproducible `make check`, kernel verification, QEMU **3/3 boots × 122/122 milestones per boot**, NX-disabled and failed-IPI recovery, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke, and release publication.
- Release workflow byte-compared the stable `zeroos.iso` alias with the boot-tested production ISO. Verified SHA-256: `8e44b7d30dd33a994bfac2190f471bf78bc6b13a298bf23c5251ce9c55a8de5d`. This evidence closes release freshness for the current tested main snapshot; it is not physical-device certification.
- Stage 1 #631 on the merge SHA was cancelled; the later exact-main Stage 1 #632 passed. Build #2210 on the merge SHA passed, but #2211 is the latest documentation-head evidence.
- Code change in #71 is scheduler certification-contract hardening (required emitted markers and linked symbols; corrected `scheduler_sleep_ticks` reference), not a scheduler runtime feature. No completion percentage increase.
- Remaining blockers: required branch protection/Build+Stage 1 checks (previously reported disabled; verify settings), 600-second/four-vCPU scheduler soak, physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix, interrupted-write/power-loss recovery, ACPI S5, standalone installer/recovery, physical desktop input/display. Stage 2 pipe semantics remain a review gate; later browser/media/AI/compatibility remain lower priority. Preserve Stage 0–10 and every product requirement.


## 2026-12-09 — latest main boot/release evidence refreshed

- Latest main HEAD at review: `c8539cbde5f63cb1ab364e6ccf2ea3f59ffade1c` (documentation-only follow-up to `1a947f8`). Exact-head Build #2215 [47972637569] and Stage 1 #636 [47972637512] both completed **SUCCESS** on 2026-12-08 UTC.
- Build #2215 completed source-contract checks, native x86-64 build, reproducible release gate, kernel verification, QEMU boot certification (**3/3 reached every required milestone**), scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke, and release publication. The workflow log reports stable `zeroos.iso` byte-identical to the boot-tested production ISO; size 12,392,448 bytes; SHA-256 `7441b018389f14237a32e6b86574e1cc9066a70570bb8834509d23f99ce0497b`.
- This establishes current-main CI and release freshness for `c8539cb`, unlike the earlier pending snapshot. Release is a legacy BIOS El Torito live image, not a disk installer; QEMU does not certify physical G560 hardware.
- No kernel runtime fix was safely made in this run: local checkout was blocked by DNS resolution failure for `github.com`, so local native tests/QEMU could not be run. No code-change test pass or feature-completion increase is claimed.
- Open P0/P1 gates: enable branch protection/required Build+Stage 1 checks; retain the 600-second/four-vCPU scheduler soak; physical G560/device matrix; interrupted-write/power-loss recovery; ACPI S5; installer/recovery media; physical desktop display/input. Stage 2 pipe semantics PR #6 remains open for current-main targeted regression, blocking/wakeup and lifecycle review. Preserve all Stage 0–10 requirements.


## 2026-12-23 — GPT primary/backup entry-array integrity fix merged; post-merge gates pending

- Merged PR #101 as `8c7592117387d9bc2d5b4972382c4b6d040570d7`. When both GPT copies parse and validate, ZEROOS now compares disk GUID, usable-LBA geometry, entry count/size, entry-array byte length and the complete entry-array bytes. A CRC-valid divergent backup is reported as `GPT_ERR_ENTRY_ARRAY_MISMATCH`; the valid primary remains the selected partition source.
- Guest regression mutates only the backup partition-entry array, recomputes its array CRC and header CRC, and requires the primary to remain usable while the backup mismatch is reported. The regression is wired into the boot milestone and Build CI source guard.
- Exact PR head `e7c2217d97cda2b7b6b16b53319196ca5f3241ab`: Build #2526 [50316310589](https://github.com/actions/runs/50316310589) SUCCESS; Stage 1 Scheduler #947 [50316310771](https://github.com/actions/runs/50316310771) SUCCESS. Build job steps include native kernel build, reproducible release gate, kernel verification, QEMU boot test, scheduler fault diagnostics, q35 AHCI+NVMe two-boot persistence, production ISO build and production boot smoke. The listed workflow steps passed. These are PR-head results, not post-merge results.
- Post-merge push lookup for `8c7592117387d9bc2d5b4972382c4b6d040570d7` returned no workflow runs at this review. Main-head Build/QEMU, storage persistence, production ISO/smoke and Stage 1 are therefore PENDING. Do not transfer PR-head evidence to the merge commit or claim a new release digest.
- No completion percentage increase. Physical media/power-loss recovery, G560 hardware, installer/recovery media, long scheduler soak, branch protection/required checks, ACPI S5/suspend-resume and physical desktop I/O remain independent release gates.


## 2026-12-24 — main refreshed after S4 media merge; kernel hardening still blocked on stale candidate

- Latest main commit reviewed: `20993f6bcfcd0edabaad294e19e549bbce9ab1f5` (merge of PR #104, S4 media work). The current-main push workflow runs #51367566893 (ZEROOS Build) and #51367565875 (Stage 1 Scheduler CI) completed SUCCESS. Build job steps passed source-contract checks, native x86-64 build, reproducible release gate, kernel verification, QEMU Boot test, scheduler panic-diagnostics fault certification, q35 AHCI+NVMe two-boot persistence, production release image, production boot smoke, diagnostics retention and production artifact publication. The GitHub-release publication step was SKIPPED; do not claim a newly published stable release from this run. Stage 1 native build and scheduler certification passed.
- No QEMU milestone count or stable ISO SHA-256 was exposed in the retrieved job summary. Physical Lenovo G560 boot and power-loss recovery are not established by QEMU.
- Kernel audit D-47 remains visible in current `kernel/syscall.c`: `ZEROOS_SYS_WAIT` forms a saturated absolute deadline and checks it with signed-cast tick arithmetic. This is a finite-timeout wraparound correctness risk. Existing PR #100 proposes D-47/D-48/D-49 fixes but is based on `2a6b3cc`; its branch `fix/kernel-deadline-block-shmem-invariants-main3-20261218` is 63 commits behind current main (0 ahead in the comparison), so it is not a safe transplant/merge target. No code was changed or represented as fixed in this run. Next action: transplant only the D-47 elapsed-unsigned-tick correction and its regression onto a branch created from `20993f6`, then run exact-head host/source tests, native/reproducible build, QEMU boot, storage persistence, production ISO/smoke and Stage 1 before merge.
- Other active work: PR #106 continues S5B graphics/shader and browser chrome/cookie-manager work; PR #107 proposes a broad G560 silicon/driver stack and requires independent review and hardware/guest evidence. Neither is treated as merged or hardware-certified. PR #105 storage read-ahead/mmap/stack work and PR #101/#103/#100 candidate families remain subject to current-head rebase and full guest gates.
- Release blockers remain: post-merge stable GitHub release publication/asset digest verification; required branch protection checks; 600-second four-vCPU scheduler soak; physical G560/device certification; interrupted-write and real power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop display/input; Stage 2 IPC lifecycle closure; unresolved audit findings D-05, D-34 and D-41. Keep host-tested, linked-only, QEMU-certified and physical-hardware-validated claims separate.
- No stage-completion percentage changed. Existing UI/product work was left untouched.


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


## 2026-12-28 — X.509 warning blocks PR candidate reproducible gate; focused correction added

- Main remains `5665ecfd3dc222fc04c3fc120f28ea0192457e25`. Its latest observed push Build #2936 [51715179354](https://github.com/actions/runs/51715179354) fails on the stale deleted browser header; Stage 1 #1357 [51715179408](https://github.com/actions/runs/51715179408) was cancelled. Main has no current QEMU/ISO/persistence evidence after that compile failure.
- Existing recovery PR #109 removes that stale include and addresses two further compiler failures (uninitialized String.replace lengths and unused WebP predictor local). Its Build #2994 [52049233484](https://github.com/actions/runs/52049233484) passes source regressions and native `make`, then fails in the reproducible `make check` / desktop-check at `userspace/desktop/src/zx509.c:610`: GCC `-Werror=parentheses` flags an unparenthesized `&&` nested in `||`. QEMU, storage persistence and production ISO steps are skipped. Stage 1 #1415 [52049233544](https://github.com/actions/runs/52049233544) passes, but does not replace the failed full Build.
- Focused correction committed to PR #109: explicitly group the RSA-PSS algorithm alternatives with the salt-length comparison in `zx509_parse()`; add `tools/test_zx509_pss_condition_grouping.py`; wire the regression into Build CI. No warning flags or functional checks are weakened. The intended semantics remain: compare salt length only for RSA-PSS SHA-256/SHA-384, while always requiring inner/outer signature algorithms to match.
- This correction is candidate code only. Require fresh exact-head Build, clean `make check`, QEMU, SMP/fault gates, AHCI/NVMe persistence, production ISO/boot smoke and Stage 1 before merging. No new QEMU/ISO success or completion percentage is asserted.
- Remaining blockers include the malformed `.claude/worktrees/hardening-mem-safety` submodule cleanup warning; kernel SYS_WAIT/TLB lifecycle findings; storage crash/power-loss recovery; physical G560/device certification; ACPI S5/suspend-resume; installer/recovery media; physical desktop display/input; Stage 2 IPC review; security findings D-05, D-34 and D-41; and required branch protection.


## 2026-12-29 — browser-removal host-test cleanup (candidate)

- Main `5665ecfd3dc222fc04c3fc120f28ea0192457e25` remains blocked: Build #2936 [51715179354](https://github.com/actions/runs/51715179354) fails on the stale deleted browser header before QEMU; Stage 1 #1357 [51715179408](https://github.com/actions/runs/51715179408) was cancelled.
- PR #109 candidate `a9956a76d3993cadad4728ddd2cee7169d3b8c67`: Build #2984 [52210451863](https://github.com/actions/runs/52210451863) passes source regressions and native `make`, then fails in desktop-check because `test_stress.c` still uses removed `zd_browser` APIs and `test_ztls13.c` references the removed `zx509_cert.sig_is_ecdsa` member. Stage 1 #1428 [52210451963](https://github.com/actions/runs/52210451963) passes, but does not certify the failed Build or QEMU.
- Candidate correction removes only the obsolete browser stress fixture and invocation while retaining all other stress suites. It also corrects the TLS EC-leaf assertion: the fixture's EC subject key is signed by an RSA root, so it checks `key_is_ec == 1` and `sig_alg == ZX509_SIG_RSA_PKCS1_SHA256`. Source regressions are wired into Build CI.
- Candidate only; no QEMU, persistence or production ISO success is claimed. Require full exact-head Build through desktop-check/reproducible `make check`, QEMU/SMP/fault, AHCI+NVMe persistence, production ISO/boot smoke and Stage 1 before merge. No completion percentage change.


## 2026-12-30 — removed browser test-runner references; exact-head validation pending

- Latest code-bearing `main` remains `5665ecfd3dc222fc04c3fc120f28ea0192457e25` (2026-12-24). Main Build #2936 [run 51715179354](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/51715179354) failed before QEMU at the stale `desktop.h` include of deleted `browser.h`; Stage 1 #1357 [run 51715179408](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/51715179408) was cancelled.
- PR #109 candidate `8422ed9e5a44af149ac76b49c97df1ef138689ee`: Build [run 52436923395](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/52436923395) built the native kernel but failed `desktop-check` at link because `test_main.c` still declared/called deleted `zd_test_browser_suite` and `zd_test_zbrowser_suite`; Stage 1 [run 52436923185](https://github.com/actions/runs/52436923185) passed. QEMU, persistence and production ISO steps were skipped after the Build failure.
- Focused correction on PR #109 removes only the two obsolete suite declarations/calls and extends `tools/test_browser_stage_removal.py` to reject those stale symbols. The browser remains removed; all other desktop suites remain registered. Commits: `ed1eafd` (runner) and `535ed6e` (regression).
- New candidate exact-head Build/QEMU/storage/ISO and Stage 1 results are pending. No candidate boot success, stable release digest, physical G560 certification or power-loss recovery is claimed. No completion percentage increase.


## 2026-12-31 — latest candidate reaches desktop host tests but crashes

- Current code-bearing main remains `5665ecfd3dc222fc04c3fc120f28ea0192457e25`. Exact main push Build #2936 [51715179354](https://github.com/actions/runs/51715179354) failed on the stale deleted `browser.h` include; Stage 1 #1357 [51715179408](https://github.com/actions/runs/51715179408) was cancelled. Main therefore has no QEMU, storage-persistence or production-ISO evidence at this head.
- PR #109 head `032ef4909dc65e7336ff99a97373e499a15d56e3`: Build #3028 [52664740879](https://github.com/actions/runs/52664740879) passed all source-contract regression steps, installed build/QEMU tools, built ZEROOS and passed the ISO verification step, but failed in `make check` at `desktop-check`: `build/desktop-tests` terminated with `Segmentation fault` (Makefile:111). The workflow skipped kernel image verification, QEMU boot, scheduler fault certification, AHCI/NVMe persistence, production ISO and production boot smoke. Stage 1 #1449 [52664740865](https://github.com/actions/runs/52664740865) passed on this exact candidate SHA; it does not replace the failed full Build.
- The PR #109 changes remove stale browser dependencies from the desktop umbrella header, host test runner and stress test; correct several compiler/test integration issues; and add source regressions. Those changes have not yet passed the full desktop host suite. Do not merge.
- Exact next action: reproduce `build/desktop-tests` under ASan/UBSan or a debugger, capture unbuffered suite/test progress and a backtrace, identify the first crashing test, then fix that underlying defect with a targeted regression. Do not skip desktop-check or weaken compiler/sanitizer flags to reach QEMU.
- Separate checkout cleanup warning persists: Git post-job cleanup reports no `.gitmodules` URL for `.claude/worktrees/hardening-mem-safety`. Investigate repository gitlink metadata independently; it did not cause the desktop-test segmentation fault.
- No candidate QEMU boot, storage persistence, production ISO, stable release digest, physical G560 certification or power-loss recovery is claimed. No completion percentage changed.

## 2027-01-01 — exact-main and PR #109 validation refresh

- Current `main` remains `5665ecfd3dc222fc04c3fc120f28ea0192457e25` (commit dated 2026-12-24). Main Build run [#2929](https://github.com/actions/runs/51623653829) and Stage 1 run [#1350](https://github.com/actions/runs/51623653869) both failed. Build log confirms the exact compile blocker: `userspace/desktop/include/zeroos/desktop/desktop.h:25` includes deleted `zeroos/desktop/browser.h`; compilation stops while producing `build/session_probe.elf`. No QEMU, persistence, production ISO or boot-smoke gate was reached on main.
- PR #109 is still open and its actual current head is `2aefbf8fb5a2af75db924a932ca7c9709982cca9` (not later SHAs mentioned in prior chat summaries). Exact-head Build [#3033](https://github.com/actions/runs/52887696667) failed at `make`'s `desktop-check`: the host executable `build/desktop-tests` segfaulted. The log shows compilation/linking completed and the executable launched, but it provides no stack trace or last-suite marker; QEMU/ISO/persistence steps were skipped. The uploaded diagnostic artifact is [zeroos-boot-diagnostics](https://github.com/actions/runs/52887696667/artifacts/18297589812). Stage 1 [#1454](https://github.com/actions/runs/52887696537) passed on the same PR head (native kernel build and Stage 1 scheduler certification).
- The exact root cause of the desktop-test segmentation fault is not established. Do not make a speculative code change or claim that the desktop crash is fixed. Next action: download/inspect the core or rerun the host suite under ASan/UBSan with unbuffered per-suite progress, identify the crashing suite and stack, then add a reproducer and fix.
- PR #109 still carries the stale-browser-include correction and source regression, but it is not merge-ready because the full Build gate fails. Main remains unchanged and branch protection is disabled (`protected=false`, required checks empty).
- Open engineering candidates include PR #103 / #100 (SYS_WAIT/process lifecycle), PR #93 / #89 (TLB shootdown), PR #98 / #94 / #90 / #86 (GPT backup-array consistency), PR #99 / #96 (El Torito extent validation), PR #107 (G560 drivers), PR #83 (display), PR #80 (security audit), PR #105 (read-ahead/demand-grown stacks), and PR #78 (ACPI S5/repo hygiene). These are open proposals, not merged main capabilities.
- Additional release gates remain: QEMU boot/SMP/fault matrix on current main, AHCI/NVMe two-boot persistence, production ISO + boot smoke, 600-second four-vCPU soak, physical G560/device matrix, real power-loss recovery, installer/recovery media, physical display/input, Stage 2 IPC lifecycle, and branch protection. No completion percentage is increased.


## 2027-01-02 — exact-head CI recheck; desktop host-test crash remains the blocker

- Latest main is still `5665ecfd3dc222fc04c3fc120f28ea0192457e25` (merge of PR #108). Exact push Build #2936 [51715179354](https://github.com/actions/runs/51715179354) fails before QEMU at `userspace/desktop/include/zeroos/desktop/desktop.h:25:10` because the intentionally removed `zeroos/desktop/browser.h` is still included. Stage 1 #1357 [51715179408](https://github.com/actions/runs/51715179408) was cancelled. No main-head QEMU, storage-persistence or production-ISO evidence exists.
- PR #109 is open, unmerged, mergeable, and currently points to `bab81c4023b7192fcb4c96e4cf3d90e8f90f4dfa` on `fix/remove-stale-browser-umbrella-include`. Exact PR-head Build #3040 [53081819036](https://github.com/actions/runs/53081819036) completes source regressions and native kernel build, then fails in the reproducible `make check` gate when `build/desktop-tests` segfaults. The job log confirms the failure at `Makefile:111: desktop-check`; no test-suite progress/backtrace is emitted, so the crashing suite and root cause are not established. The QEMU, fault/SMP, storage-persistence and production ISO/smoke steps are skipped after this failure.
- Exact PR-head Stage 1 #1461 [53081819006](https://github.com/actions/runs/53081819006) passes the native kernel build and Stage 1 scheduler certification. This does not override the failed full Build and is not QEMU boot evidence.
- The PR branch's `test_main.c` has removed the obsolete browser suite declarations/calls; the source regression is present. Do not repeat the earlier claim that the latest head still links deleted browser suite symbols. The current failure is a runtime segmentation fault in the desktop host-test executable.
- No speculative runtime patch is committed: the available log does not identify the faulting suite or stack. Next concrete action: change the test harness to flush each suite marker (or run the binary with stdout unbuffered), rerun `make desktop-check` under ASan/UBSan and a debugger, capture the last suite/backtrace, then fix that specific defect and add a reproducer. Do not remove suites, weaken assertions or bypass `desktop-check`.
- Open release blockers remain: main Build/QEMU/ISO freshness; PR #109 desktop-test crash; 600-second four-vCPU scheduler soak; physical Lenovo G560/device certification; interrupted-write and real power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop display/input; Stage 2 IPC lifecycle; remaining security findings D-05, D-34 and D-41; branch protection/required checks; stable release artifact digest verification. PR #107's G560 stack and PR #78's ACPI/package/repository-hygiene work remain open proposals, not merged physical certification.
- Preserve the deliberate Stage 7 browser removal and all other desktop/product requirements. No completion percentage increase. Implemented code, host tests, QEMU evidence and physical-hardware certification remain separate evidence classes.
