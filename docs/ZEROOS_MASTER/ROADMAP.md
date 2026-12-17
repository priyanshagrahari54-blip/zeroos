## 2026-12-15 priority checkpoint

- Immediate storage-integrity candidate: compare primary and backup GPT partition-entry arrays when both copies validate, in addition to Disk GUID and entry geometry. The candidate includes a CRC-resealed divergent-backup ramdisk regression and QEMU milestone; exact-head validation is pending. Do not mark complete before Build/QEMU/Stage 1 pass.
- Next release gates: mandatory branch checks; 600-second/four-vCPU scheduler soak; physical G560/device matrix; interrupted-write/power-loss recovery; ACPI S5; installer/recovery media; physical desktop input/display. Preserve Stage 0–10 and all product requirements.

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


## 2026-12-16 — GPT backup entry-array consistency candidate (PR #76)

- Current `main` is `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`. Exact-main Build #2255 (run [49449520509](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/49449520509)) and Stage 1 #676 (run [49449520516](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/49449520516)) completed SUCCESS on 2026-12-15. These runs are the current verified main baseline; the earlier main release publication evidence is not silently carried forward as a new ISO digest.
- Main remains unprotected (`protected=false`; required status checks disabled). Open physical/release gates remain: 600-second/four-vCPU scheduler soak; Lenovo G560 hardware/device matrix; physical interrupted-write/power-loss recovery; ACPI S5; standalone installer/recovery; physical desktop display/input; Stage 2 IPC pipe lifecycle/concurrency review; later browser/media/AI/compatibility.
- PR #76 adds a GPT safety rule: when both GPT copies independently pass their CRC/entry validation, require the full primary and backup partition-entry arrays to match, otherwise report `GPT_ERR_ENTRY_ARRAY_MISMATCH` and keep the valid primary table usable. Runtime regression mutates only the backup array and recomputes its CRCs, proving this is not merely a CRC-damage test.
- Exact PR head `9c75617` failed: Build #2265 source-contract step `tools/test_gpt_unique_guid.py` expected the error-name bound to be `GPT_ERR_DISK_GUID_MISMATCH`, although the new final enum is `GPT_ERR_ENTRY_ARRAY_MISMATCH`; Stage 1 #669 native build failed because `size_t` was used under the freestanding `-nostdinc` build. The diagnostics are directly visible in [Build #2265](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/49449654195) and [Stage 1 #669](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/49449654172).
- Follow-up candidate correction removes the unnecessary `size_t` cast (the byte count is already `uint64_t`, matching the x86-64 size type) and updates the source-contract assertion to the actual last enum. This is a candidate change only until exact-head Build, Stage 1, QEMU/storage persistence and ISO gates pass.
- No merge, release, physical hardware certification, or overall completion percentage increase is claimed. Preserve all Stage 0–10 product requirements; documentation and tests are not feature completion.


## 2026-12-17 execution checkpoint — candidate validation passed

- Main `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`: Build #2255 and Stage 1 #676 SUCCESS.
- GPT backup-entry-array consistency candidate PR #76, exact head `917d4719cd2007b6912195129ab927d718ddc960`: Build #2275 and Stage 1 #696 SUCCESS. Build steps include native build, reproducible gate, kernel verification, QEMU boot test, scheduler fault diagnostics, AHCI/NVMe two-boot persistence, production ISO and production boot smoke. Candidate remains unmerged; PR release publication was skipped.
- Next: review/merge PR #76 only under repository policy; then require fresh exact-main Build, Stage 1, QEMU/storage and stable-release digest verification. Enable branch protection/required checks. Continue 600-second/four-vCPU scheduler soak, physical G560/device matrix, interrupted-write/power-loss recovery, ACPI S5, installer/recovery and physical desktop certification; then Stage 2 IPC pipe lifecycle/concurrency. Browser/media/AI/compatibility remain later stages.
- No hardware certification or overall completion percentage increase. Preserve all Stage 0–10 requirements.
