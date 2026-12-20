# ZEROOS Comprehensive Audit — 2026-12-16

**Repository:** `priyanshagrahari54-blip/zeroos`  
**Branch:** `arena/f6b6f951-zeroos` (active)  
**Baseline source HEAD:** `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`  
**Branch base:** `main` at `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`  
**Audit type:** evidence-weighted implementation, documentation, validation-tool, and release-readiness review  
**Decision:** **No daily-driver or production certification; no physical G560 result was tested.**

> This report distinguishes source presence, host-test coverage, CI/QEMU evidence, and physical-hardware evidence. A passing source grep, host test, CI marker, declared benchmark value, or PDF recommendation is not a substitute for the higher evidence levels.
>
> **Revision note:** Sections 1–11 retain the baseline audit and historical observations, with targeted status corrections where follow-up work changed FPU/SIMD ownership or the F-01/F-04 evidence gates. Section 12 gives the detailed current-worktree addendum. The working tree is dirty; nothing here claims a committed or remotely CI-validated revision.

## 1. Executive determination

ZEROOS is a real native x86-64 kernel project with a Multiboot2 boot path, a scheduler and SMP bring-up boundary, separate process/thread objects, an implemented Ring-3 entry path, a versioned syscall ABI, VFS/ZJFS and block-layer code, a Ring-3 session, and substantial host-test and CI infrastructure. The reviewed source is not just a desktop mockup.

That foundation does **not** make the complete product requirements operational. In particular, local boot certification could not be completed in this environment; no physical device was tested; the exact Lenovo G560 variant remains unknown; Stage 6–10 exit gates are not met by the scripts named in the stage documents; and several security/update/recovery functions remain policy or host-side foundations rather than integrated, trusted system operations.

The baseline audit found an **evidence-integrity defect in the G560 benchmark gate**: any non-empty measurement JSON could set provenance to `measured`, even if it supplied only one numeric field. The remaining values were filled from hard-coded example values, while subsystems could be stamped `CERTIFIED`. A deliberately partial synthetic input reproduced the behavior; it was not hardware data. The current-worktree follow-up replaces that permissive input path with a strict, hashed evidence schema and never awards hardware certification; see Section 12. No physical G560 result has been supplied.

A second baseline defect allowed the completion matrix to label areas `QEMU_CERTIFIED` from static milestone names and to infer hardware validation from directory contents. The current-worktree generator separates source/host coverage from QEMU and physical evidence, validates manifests/reports, and leaves the present QEMU and G560 states `NOT_PROVIDED`; see Section 12. These are local source/test results, not proof that the configured CI attestation or a QEMU boot has run successfully for this branch.

### Bottom line

| Question | Audit answer |
|---|---|
| Is there a real native kernel and userspace privilege boundary? | **Yes.** Ring-3 entry, syscall dispatch, user memory validation, ELF spawn, and an interactive session path exist. |
| Did the baseline audit build the kernel ELF? | **Yes.** The baseline-pass 512,424-byte ELF linked and passed Multiboot2 and SIMD checks. The current dirty worktree also rebuilt a 517,560-byte ELF and passed its FP-policy and Multiboot2 checks; neither build is a boot result. |
| Did this environment produce a bootable ISO or run QEMU? | **No.** GRUB/xorriso and QEMU are absent. An explicitly waived data-only ISO is not bootable. |
| Did local release validation finish? | **No.** `make check` stopped at GPT/ISO packaging because the required valid image/toolchain was unavailable. `repro-check` passed only with `--no-boot`. |
| Did the host-side suites run? | **Yes.** The baseline pass recorded 33/33 Python scripts; follow-up validation recorded 38/38, plus the FPU host test, Stage 1 host certification, and completion matrix. These are not hardware or full release certification. |
| Is the G560 benchmark measured? | **No.** No physical report was supplied. The current worktree rejects partial measurement input and limits its result to target status—not hardware certification. |
| Is the product ready for the stated daily-driver / dual-boot / G560 goals? | **Not demonstrated.** There is no physical-hardware evidence, standalone installer, exact-device certification, or full later-stage product stack. |
| Is the requirements audit exhaustive? | **No.** The 220 optimization entries and the 225+ QA/requirements corpus still need an individually traceable ledger. |

## 2. Scope, product intent, and method

### Product intent preserved

The audit retains the user decisions recorded for this project: ZEROOS is intended to become a **daily-driver native desktop**; Lenovo G560 access exists but the exact variant/specification is unknown; dual boot is a goal; Windows compatibility is the first compatibility priority; Forge AI is separate from ZERO AI; and English is first priority. These are target decisions, not implementation evidence. The project’s Stage 0–10 requirements remain in scope.

### Work reviewed

The review covered the 60 tracked Markdown documents in `docs/ZEROOS_MASTER`, the product and release contracts, the G560 profile, the PDF adoption matrix, the boot/build/release configuration, selected kernel/process/syscall/storage/session/desktop/package/update/recovery code, the completion-matrix generator, the G560 benchmark generator, Stage 6–10 certification scripts, and host/CI evidence. The preceding audit pass also inventoried the tracked repository and reviewed Stage 6–10 source and tests. This pass continued with fresh build and tool-gate experiments and corrected stale documentation claims described below.

The two root hardware manuals were extracted to temporary text files and reviewed at content level. This is not a source-by-source verification of every URL in those manuals. Nor is it an exhaustive 225+-requirement-to-source/test/gate trace, a 220-item optimization disposition ledger, a formal threat-model review, a static-analysis/fuzz campaign, or a physical certification. The report is comprehensive as an evidence-weighted snapshot, but it does not claim those remaining audits are complete.

### Evidence labels

- **Observed PASS:** the exact local command produced a successful result.
- **Remote CI evidence:** a previously inspected workflow result for the same named commit; it is not a physical-hardware result and was not re-queried in this pass.
- **Host-tested:** a host binary or Python test passed; integration and hardware coverage remain separate.
- **Source-backed:** implementation exists and was inspected; execution on the target is not inferred.
- **Not run / not available:** the required tool or device was unavailable.
- **Not certified:** the documented exit criteria have not been demonstrated, even when a lower-level test passes.

## 3. Snapshot and validation evidence

### Local commands and results

| Command / action | Result | What it proves—and does not prove |
|---|---|---|
| `make -j2 BUILD=build-audit-20261216 elf` | **PASS** | Built and linked `build-audit-20261216/zeroos.elf` (512,424 bytes); Multiboot2 header validation passed, including the 1024×768×32 framebuffer tag; `kernel-simd-check` found no FP/SIMD instructions. It does not execute the kernel. |
| `make BUILD=build-audit-20261216 ZEROOS_ISO_ALLOW_UNBOOTABLE=1 iso` | **PASS with explicit waiver** | Produced a 563,200-byte ISO 9660 data image and verified its file layout. The verifier explicitly reported no El Torito boot record and **bootability NOT certified**. |
| `make BUILD=build-audit-20261216 repro-check` | **PASS** | Release-hygiene checks passed; the two builds were byte-identical with a stable 79-object link order. The check emitted `--no-boot` warnings: this establishes deterministic data-image/build inputs, not bootable-ISO or QEMU behavior. The embedded revision was `668b82b-dirty`. |
| `make BUILD=build-audit-20261216 check` | **BLOCKED at ISO creation** | Compilation and Multiboot2 validation completed, then the ISO fallback refused to write a non-bootable image. Required GRUB tooling is absent. This is an environment/toolchain block, not evidence that the remaining full check passed. |
| Baseline pass: all sorted `tools/test_*.py` scripts | **33/33 PASS** | Source/API/workflow contract scripts completed successfully. Follow-up count is recorded in Section 12; neither set is an end-to-end boot suite. |
| Combined requested-target run using `BUILD=build-audit` (`check` plus ABI/runtime and selected host targets) | **Returned 0** | Separate build directory from the fresh failing run below. It is recorded as a command result, but its ISO/boot-artifact freshness was not used as release evidence. |
| `desktop-check` | **PASS; 121,311 checks, 0 failures** | Broad host-side desktop-core tests. Not a real framebuffer, input device, or physical desktop session. |
| `compat-check` | **PASS; 182 checks, 0 failures** | Host compatibility-core checks. Not proof of a usable Windows or Android runtime. |
| Selected host suites (combined audit run) | **PASS** | Includes font 4,688; PCI BAR 37; ARP 85; crypto 22; block-op statistics 9; hardware-core, storage-tools, ABI/runtime checks. The storage-tools self-test printed its expected invalid-GPT negative-case diagnostic and passed overall. |
| Stage 6, 7, 8, 9, and 10 shell certification scripts | **All returned PASS** | Their implemented checks are narrower than the stages’ own exit requirements. Stage 10’s ordinary run used declared values and ended `TARGETS CONSISTENT, NOT CERTIFIED`. |
| QEMU and physical device | **NOT RUN** | `qemu-system-x86_64` and physical G560 hardware were unavailable. |

The broader requested-target invocation was `make -j2 BUILD=build-audit check userspace-abi-check userspace-runtime-check userspace-abi-consistency hardware-core-test block-op-stats-test desktop-check session-font-check compat-check storage-tools-check`; it returned 0. The separate `BUILD=build-audit-20261216 check` result above came from a fresh named tree and blocked at ISO creation. The former result is not used as clean release proof because its ISO/boot-artifact freshness was not independently established.

Absent local tools included `grub-mkrescue`, `grub-mkimage`, `xorriso`, and `qemu-system-x86_64`. Do not present the waived data-only ISO as a bootable release artifact.

### Previously inspected remote evidence

The preceding audit pass recorded the exact baseline SHA `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c` passing remote Build #2247 / run `49205272746` and Stage 1 #668 / run `49205272659`. This is useful CI/QEMU evidence for the baseline commit, but it was not re-fetched during this pass and is not physical-hardware validation. A separate PR #76 Build #2275 / run `49703961236` was on PR head `917d471`, not this branch’s HEAD. The earlier review also recorded PR #6 as open/non-mergeable with a failed boot of unknown cause; its current state was not rechecked here.

### Local test evidence boundary

A successful host suite demonstrates the tested host-side contract only. A source marker demonstrates text presence only. A linked symbol demonstrates linkage only. A static boot-milestone list demonstrates that a CI gate is configured only. A successful QEMU boot demonstrates the tested virtual configuration only. None independently proves arbitrary physical hardware, sustained thermals, real Wi-Fi/GPU/audio, power-loss behavior, or daily-driver usability.

## 4. Prioritized findings

The findings below describe the baseline audited at the HEAD shown above. The addendum records which evidence-gate defects were mitigated in the current dirty worktree; it does not treat them as remotely validated.

### F-01 — Critical at baseline; mitigated in current worktree: partial measurement input could certify the G560 report

**Baseline evidence:** `tools/g560_benchmark.py` overlaid any supplied section/field and then set provenance to `measured`; it did not require all target fields or validate a measurement manifest. With that provenance, it stamped every subsystem status `CERTIFIED` and, if checks were in range, returned `CERTIFIED against supplied measurements` with exit status 0. `tools/stage10_certification_release.sh` made `ZEROOS_MEASUREMENTS` optional.

**Reproduction:** the audit supplied only:

```json
{"memory_measurements":{"total_idle_ram_mb":150.0}}
```

This was deliberately synthetic—not a hardware measurement. The run then used declared defaults for normal desktop RAM, UI working set, boot time, frame drops, CPU, and idle metrics; all eight checks passed, every Stage 1–10 status was stamped `CERTIFIED`, and the output said `CERTIFIED against supplied measurements`.

**Impact at baseline:** a partial/stale/wrong-source JSON could be mistaken for complete G560 measurement evidence and promote unrelated stage statuses—a release-evidence blocker.

**Current-worktree mitigation:** the benchmark now requires a strict complete schema, binds the report to the current commit and source-tree hash, verifies the kernel/ISO and five hashed raw artifacts, rejects partial or malformed inputs, and reports target status without awarding hardware certification. `tools/test_g560_benchmark_fail_closed.py` exercises these failure paths. This reduces the specific false-certification defect; it cannot authenticate the collector or prove the physical test actually ran. See Section 12.

### F-02 — High: Stage 6–10 status lines overstate what their gates establish

All five stage documents previously said **“IMPLEMENTED & CERTIFIED.”** Their own exit gates require substantially more than their scripts check. During this audit the docs were corrected to state partial/not-certified status or infrastructure-only status.

The scripts are useful smoke/regression checks, but the inspected implementations are materially narrower:

- **Stage 6:** greps for named functions and runs crypto/network host tests; this does not prove trusted package signatures, payload verification, anti-rollback, persistent update activation, independent recovery boot, or power-loss safety.
- **Stage 7:** greps for desktop functions and runs display/audio/input core tests; it does not establish a real GPU-accelerated path, codec pipeline, browser engine, or physical media workload.
- **Stage 8:** greps for PE/Android/gaming symbols and runs compatibility host tests; it does not establish a supported Win32 application, AOSP/ART runtime, or gaming matrix.
- **Stage 9:** checks source markers, linked NLP symbols/freshness, and a resource-core test; it does not demonstrate production model/backend execution, brokered system-tool work, complete audit/cancellation, or measured overhead.
- **Stage 10 at baseline:** checked that an ELF existed and invoked the G560 report generator; its optional measurement input exposed the F-01 false-certificate defect. The current-worktree validator has since been hardened, but physical collection and certification remain unproven.

All five scripts returned PASS in this pass. That result means these scripts’ checks passed; it does **not** mean the stage exit gates passed.

### F-03 — High: package, update, and recovery foundations are not trusted system security operations

The code exposes useful state machines, host-tested functions, and a separate ZJFS checker, but the current behavior does not satisfy the Stage 6 integrated security/update/recovery contract:

- In `userspace/desktop/src/package.c`, `zd_pkg_install()` and `zd_pkg_upgrade()` only compare repository metadata against `expected_hash` when the pointer is non-null. The install path then sets `verified = 1`. There is no publisher signature or trusted-root verification of a delivered payload in this path. `zd_pkg_rollback()` increments a counter and returns success; it does not restore an installed package version.
- `zd_update_verify_payload()` authenticates a payload using the caller-supplied key and nonce and uses the version string as associated data. That primitive does not select/validate a publisher trust root, establish key custody, enforce nonce policy, or demonstrate monotonic anti-rollback. The update state machine relies on injected operation hooks and is not itself a persistent, power-loss-safe A/B updater.
- In `userspace/desktop/src/recovery.c`, diagnostic values are initialized to fixed 2-GiB/RAM/HDD/temperature/GPT examples; its `zd_recovery_run_fsck()` path changes in-memory validity flags rather than checking a mounted device; rollback swaps slot integers; factory reset ignores `wipe_user_data`. Separately, the kernel has `zjfs_check()` for an unmounted device and `tools/storage/zjfs.py` has a host image checker/repair path, but the recovery command does not invoke either.

**Impact:** these modules must not be described as secure package installation, verified production update, deterministic system rollback, or an independent recovery environment. A filesystem checker exists, but its existence does not establish end-to-end target recovery. The state/policy and storage checker tests remain useful for later integration.

**Required fix:** define the trust root and key lifecycle; authenticate the actual package/update payload and metadata; add revocation/version/anti-rollback enforcement; make activation durable and recoverable across reset/power loss; bind rollback to the exact prior image/snapshot; integrate the actual filesystem checker into an independent recovery boot path; test destructive operations and interruption at every transition.

### F-04 — High at baseline; mitigated in current worktree: completion matrix certification states were derived from static configuration

At baseline, `tools/completion_matrix.py` could award `QEMU_CERTIFIED` from static milestone names without consuming a QEMU log, run, commit SHA, or artifact digest. Its hardware path could infer `G560_VALIDATED` from any directory entry without validating report contents. The checked-in matrix therefore overstated its inputs.

The current-worktree generator keeps implementation and host tests separate from QEMU and hardware evidence. Static milestones are expectations only; the present matrix reports QEMU and G560 evidence as `NOT_PROVIDED`. A current QEMU pass requires a validated machine-readable manifest, exact artifacts/log hashes and external GitHub artifact attestation; a physical report is schema/hash/commit checked and can report target pass but cannot confer G560 certification. `tools/test_completion_matrix_fail_closed.py` tests the static-marker, malformed-manifest, arbitrary-directory and uncertified-report cases. The configured attestation workflow and QEMU gates have not been run for this working branch.

### F-05 — Medium/High: architecture and API documentation had drifted from current implementation

This pass reconciled the clearest contradictions without claiming broader features than the source provides:

| Area | Prior mismatch | Reconciliation |
|---|---|---|
| GDT/TSS and Ring 3 | `GDT_TSS.md` said Ring-3 privilege entry and user stacks were future work, although `kernel/user_entry.S`, `kernel/syscall.c`, `kernel/user.c`, and the Ring-3 session use them. | Documented active user entry/syscall/fault paths and distinguished descriptor self-test coverage from end-to-end user probes. |
| Process/wait | `PROCESS.md` listed blocking child wait, ELF loading, user-stack construction, and the user ABI as missing. | Documented bounded static ELF spawn, stack setup, child wait/reap, descriptor/credential foundations; retained missing dynamic linker/in-place exec, signals/session semantics, demand paging, and broad capability model. |
| SMP claim | `PROCESS.md` called the architecture single-CPU despite AP startup/per-CPU structures. | Clarified that an SMP bring-up/scheduling boundary exists while full scheduler, device-IRQ, soak, and physical certification remain open. |
| Synchronization | `SYNCHRONIZATION.md` said wait queues/mutexes would be added later despite `kernel/wait.c` and `kernel/ksync.c`. | Documented wait queues, owner-tracked `kmutex`, and `kcompletion`; explicitly noted that generic semaphores are not provided and that stress/soak remains. |
| VFS syscall numbers | `VFS.md` said `ZEROOS_SYS_MAX` was 53 and stopped at display syscall 52. | Updated it to `INPUT_POLL=53`, `INPUT_WAIT=54`, `PCI_LIST=55`, and `ZEROOS_SYS_MAX=56`, matching public/kernel headers. |
| Interrupts/VM/scheduler citations | Stale `turn*search*` citation placeholders remained in design docs. | Replaced the examined placeholders with local code-path references and removed claims that Ring-3 entry was still future work. |
| Stage 6–10 status | All five stage documents said “IMPLEMENTED & CERTIFIED” despite incomplete exit criteria. | Replaced with evidence-scoped partial/not-certified or infrastructure-only statements. |
| Status/index freshness | The master README exposed Oct. 4–5 percentages; current status and index ended at a Dec. 3 historical snapshot. | Replaced obsolete README percentages with a freshness statement and added a dated audit pointer/banner to README, MASTER_INDEX, and CURRENT_IMPLEMENTATION_STATUS. No completion percentage was recalculated. |

Other requirement conflicts, outdated plain-text paths, and the complete 225+ source/test/gate trace remain to be reviewed. Documentation synchronization does not earn implementation completion credit.

### F-06 — Medium: G560 target ranges and benchmark claims are inconsistent or declared

The G560 reference profile and release contract set idle whole-system working set at **100–180 MB**, normal desktop at 150–250 MB, and ZERO UI private working set at no more than 50 MB. `tools/g560_benchmark.py` checks idle against **100–200 MB**, so an 181–200 MB value can pass the tool while missing the documented profile target. The normal-desktop and UI ranges match.

The baseline benchmark source contained precise default examples (for example, 119.2 MB idle, 184.5 MB normal desktop, 8.2 seconds boot, 0.12% dropped frames, CPU 14.8%, and a named hardware decode path). Those were declared examples, not observations; the current-worktree tool no longer fills supplied reports from such defaults. The remaining target mismatch is real: the reference profile/release contract say idle whole-system working set 100–180 MB, while the validator accepts 100–200 MB. The tool also cannot make the exact G560 variant known or authenticated.

**Remaining action:** reconcile the canonical idle-memory target, preserve raw evidence and exact hardware identity, and keep “range check passed” distinct from device certification. No target figure is a measured result in this audit.

### F-07 — Medium: configured capacities are not measured resident memory

Source constants and buffers describe ceilings or configured capacity, not actual RAM use:

- the physical allocator manages at most the first **512 MiB**, while the early identity map covers 1 GiB;
- the file page-cache pool is capped at 4,096 pages (16 MiB), with runtime initialization also deriving a free-memory budget;
- the RAM-backed `/ram` test filesystem is created on a 24 MiB ramdisk;
- there are up to 48 scheduler task descriptors; allocated scheduler-task stacks are 16 KiB, while the slot-zero bootstrap context uses the runtime entry stack; the bootstrap Ring-3 session can map a 64 KiB user stack;
- framebuffer scanout, page tables, allocator metadata, caches, driver/DMA buffers, and unused capacity affect actual usage differently.

These figures must not be added together and reported as idle RAM. In particular, a G560-class machine with 2 GiB installed cannot use all of it under the current 512 MiB allocator ceiling until that limit is intentionally expanded and validated.

### F-08 — Product gap: later-stage names do not yet mean complete user-facing features

The code/tests and the stage descriptions support a foundation-level classification, not the full feature names:

- browser tab lifecycle/UI and a browser module are not a maintained browser engine with TLS, site isolation, rendering, updates, and a real workload;
- desktop compositor/core tests are not a complete hardware-accelerated GPU/display stack or measured media pipeline;
- Windows PE/compatibility tests are not a supported Win32 runtime; Android is not a shipped AOSP/ART runtime;
- ZERO AI’s broker/intent parser/automation foundations are not a production backend with full tool adapters, execution policy, cancellation, audit, and measured resource behavior;
- the release is described in the repository workflow as a legacy BIOS El Torito live ISO, not a standalone disk installer. Dual-boot safety and install/rollback are not demonstrated by the local audit.

The separation of Forge AI from ZERO AI remains a product constraint; this audit found no reason to merge them or create a dependency between them.

### F-09 — Medium: interactive desktop behavior is not yet a measured idle/pacing claim

The Ring-3 session and display/input paths are real, and the host desktop suite is large. However, `session_ticks()` currently returns zero and the on-target minimum present interval is disabled; the source comments explicitly say host tests own pacing behavior. This means the host frame-pacing tests do not establish the actual session’s measured frame timing or idle draw rate. The session also retries opening `/ram` up to 200,000 times with `yield()` rather than using an elapsed-time deadline. These are bounded/observable implementation details to include in target workload testing, not proof of an observed idle-performance failure.

## 5. Stage-by-stage evidence assessment

| Stage | Evidence-backed state | Main remaining exit-gate gap |
|---|---|---|
| 0 — Engineering/build/release | Native ELF build and deterministic build/release-hygiene checks pass locally. Prior exact-HEAD CI evidence exists. | A complete local bootable ISO/QEMU/release pass was blocked by missing tools. The waived data ISO is not bootable. Keep exact-artifact, checksum, and clean-source linkage evidence. |
| 1 — Boot/kernel/scheduler/SMP | Multiboot2 ELF validation passes; source includes scheduler, AP startup/per-CPU state, wait queues, user entry and kernel stack ownership. Current worktree adds task-owned legacy FPU state and host/disassembly gates (Section 12). | No local QEMU. Guest execution of the FPU path, extended multi-vCPU soak, complete device-IRQ routing, exact-hardware coverage and some concurrency/fault stress remain. |
| 2 — Processes/userspace/IPC | Ring-3 session, public syscall ABI, static ELF spawn, user-copy checks, IPC/event/pipe/shared-memory foundations and child wait paths exist; ABI/runtime host gates pass. | No dynamic linker or in-place exec; demand paging, broader process semantics, fault/signal model and additional failure/resource stress remain. |
| 3 — Storage/VFS/filesystem | Block layer, AHCI/NVMe drivers, GPT, page cache, VFS, ZJFS, kernel checker, and RAM-backed crash-test devices exist; host/storage tests and prior CI/QEMU persistence evidence are recorded. | This audit did not rerun QEMU or physical-device power-cut tests. Exact target-device durability, sustained persistence, and full hardware/error coverage remain separate gates; the recovery UI is not integrated with the filesystem checker. |
| 4 — Drivers/network/power | PCI, selected storage, networking and hardware-core modules have code and host tests; current docs describe capability-gated legacy/APIC and SMP boundaries. | This is not broad G560 device support. Wi-Fi, exact NIC/GPU/audio/Bluetooth/thermal/power behavior and physical matrix are not certified. |
| 5 — Native desktop | Ring-3 session, compositor/window/input/display paths, shell and a 121,311-check host suite exist. | Not a daily-driver usability or hardware certification. On-target pacing/idle and target apps/accessibility/localization need real session tests and measurement. |
| 6 — Security/update/recovery | Crypto, firewall, package/update/recovery policy modules, a separate ZJFS checker, and host tests exist; the Stage 6 source-marker/test script passes. | No complete publisher trust chain, signed package/update activation, anti-rollback, durable updater, independent recovery environment, recovery-to-ZJFS checker integration, functional factory reset, or updater power-loss proof. |
| 7 — GPU/media/browser/apps | Desktop lifecycle, media/browser module APIs and display/audio/input cores have host tests. | No proven GPU execution path, codec/decoder pipeline, maintained browser engine, sustained media or workload measurements. |
| 8 — Windows/Android/gaming | PE/compatibility and Android-related foundations have host tests. | No production Win32/AOSP runtime or supported-app matrix; no certified game workload. |
| 9 — ZERO AI/ecosystem/performance | Permission broker, deterministic NLP, automation and resource-management foundations are host tested. | No complete AI backend/tool execution, end-to-end audit/cancel, ecosystem integration, or measured performance/regression baseline. |
| 10 — Certification/release | Release/boot tooling and benchmark reporting exist; selected scripts pass; the current matrix does not treat static expectations as execution evidence. | No local QEMU/physical G560 run, valid full measurement set, authenticated hardware fingerprint, installer/recovery certification, soak, or audited release claim. The baseline partial-input defect is mitigated in the current worktree; physical evidence remains absent. |

This table is qualitative. It deliberately does not publish a new aggregate percentage because the report does not complete the full requirement trace and no stage estimate should be inferred from the number of files or passing smoke scripts.

### Traceability by stage: requirements → implementation → tests/gates → evidence

The following is a stage-level trace, not a claim that every individual requirement in the 225+ QA corpus has its own row. The code paths and gates are named so the limits of each PASS remain inspectable.

#### Stage 0 — Reproducible native x86-64 boot and release

- **Requirement / implementation:** native Multiboot2 ELF, loader configuration, ISO construction, artifact identity, and reproducibility are represented in `boot/boot.S`, `grub/grub.cfg`, `Makefile`, `tools/verify_multiboot2.py`, `tools/build_iso.py`, `tools/check_release_hygiene.sh`, and `tools/release.sh`.
- **Tests / workflow:** `make elf`, `make repro-check`, `make iso`/`verify-iso`, `make check`, and `tools/boot_test.sh` provide distinct build, structural ISO, hygiene, and actual boot gates. `.github/workflows/build.yml` installs GRUB/QEMU, runs `make clean && make check`, then executes QEMU and release-asset checks.
- **Audit evidence:** the fresh-tree ELF and reproducibility checks passed locally; the explicitly waived ISO was data-only. Fresh-tree `make check` stopped at ISO creation because GRUB/xorriso were absent. The previous baseline Build run is remote workflow evidence, not a local reproduction or hardware test.

#### Stage 1 — Kernel, memory, scheduler, interrupts, and SMP

- **Requirement / implementation:** `kernel/memory.c`, `vmm.c`, `tlb.c`, `task.c`, `scheduler.c`, `cpu.c`, `smp.c`, `apic.c`, `gdt.c`, `interrupts.c`, `boot/isr.S`, and `boot/ap_trampoline.S` implement allocator/VMM/TLB, task and per-CPU scheduler state, AP bring-up, controller paths, stacks, and interrupt handoff.
- **Tests / workflow:** `tools/stage1_scheduler_cert.sh`, `tools/test_stage1_scheduler_cert_contract.py`, `tools/boot_milestones.txt`, and `.github/workflows/stage1-scheduler.yml` define source/symbol, runtime-marker, and dedicated workflow checks. `.github/workflows/build.yml` adds three two-vCPU boots, four-vCPU checks, NX-disabled boot, and injected recovery/panic diagnostic runs. `resource-core-test` is a host-side resource-policy test, not a scheduler boot.
- **Baseline audit evidence:** the exact baseline Stage 1 #668 run was previously recorded passing remotely; no local QEMU was available. At that baseline, per-task FPU/SIMD context switching was still an open gate. The current-worktree implementation and host evidence are summarized in Section 12; its QEMU runtime gate, broader device-IRQ ownership, multi-CPU soak, and supported physical-hardware coverage remain open.

#### Stage 2 — Isolated processes, syscalls, ELF, and IPC

- **Requirement / implementation:** `kernel/process.c`, `thread.c`, `exec.c`, `elf.c`, `user.c`, `user_entry.S`, `syscall.c`, `ipc.c`, `shmem.c`, and `wait.c` implement separate process/thread ownership, static ELF loading/spawn, Ring-3 transition, syscall pointer validation, IPC objects, and child wait/reap paths.
- **Tests / workflow:** the fresh certification build `make -j2 ZEROOS_CERTIFICATION=1 BUILD=build-stage2-final-cert stage2-userspace-cert` passed on this worktree, including a clean compile/link, kernel FP and Multiboot2 checks, the IPC host test, and the Stage 2 source/ABI certification. The Stage 2 target now compiles and runs `tests/ipc_pipe_host_test.c` against production `kernel/ipc.c`, then runs pipe/timed-wait source contracts plus ABI consistency/compile checks. The C host integration covers ring wrap, exact partial counts, repeated PEEK, nonblocking full/empty errors, finite timeout, buffered drain/EPIPE, reduced-right cross-process grants, capability exhaustion/recovery, and concurrent producer/consumer ordering. Its scheduler and process-pin functions are host stubs, so it does not prove guest wakeup or teardown behavior. All 45 `tools/test_*.py` scripts passed; the host IPC test also passed ASan/UBSan.
- **Current probe changes:** the generated init ELF exercises invalid pipe write-source, read-destination, and read-length pointers from its Ring-3 instruction stream; it checks exact EFAULTs before consuming bytes, repeated four-byte PEEK, split consumption/order, and an empty finite-timeout ETIMEDOUT. Guest worker probes verify that closing the peer wakes both a blocked empty-pipe reader and a full-pipe writer with EPIPE, and verify every byte in a four-ring-capacity concurrent producer/consumer stream. Concurrent reader/writer wake handoff probes and shared zombie-process/thread cleanup are required by certification and CI serial-log gates.
- **Guest evidence / scope:** no fresh guest boot was run locally; QEMU/GRUB/xorriso are unavailable here, and the earlier ISO attempt failed closed for missing GRUB tooling. Therefore none of the Stage 2 hardening checklist's guest-runtime checkboxes are closed by this work, and Stage 2 is not certified 100% complete. Dynamic linking, demand paging, in-place exec, broader process/session/signal behavior, and complete user-fault coverage also remain outside the current implementation.

#### Stage 3 — Durable storage, VFS, and filesystem

- **Requirement / implementation:** `kernel/storage/block.c`, `ahci.c`, `nvme.c`, `gpt.c`, `pagecache.c`, `vfs.c`, `fsyscall.c`, `zjfs.c`, `storage.c`, and the kernel storage tests implement device queues, partitions, caching, VFS, journaling, consistency checking, and mount/probe paths.
- **Tests / workflow:** `tools/stage3_storage_cert.sh` checks storage markers/symbols and runs `tools/storage/host_selftest.sh`. `kernel/storage/test_fs.c` includes namespace/ENOSPC/error/corruption and eight simulated RAM-disk power-cut rounds with remount/fsck checks. `.github/workflows/build.yml` defines two-boot AHCI+NVMe persistence. Local `storage-tools-check` and block-operation statistics tests passed; the expected invalid-GPT negative case printed its refusal diagnostic and the host tool suite passed.
- **Audit evidence:** previous exact-baseline Build #2247 was recorded passing remotely; this audit did not rerun QEMU or physical power-loss tests. The recovery UI does not invoke the kernel checker or host checker. Physical drive/controller behavior and exact-device durability remain unverified here.

#### Stage 4 — Drivers, networking, and power

- **Requirement / implementation:** selected PCI/MMIO, ACPI/MADT, APIC/IOAPIC, PIT/TSC, PS/2, framebuffer, AHCI/NVMe, Ethernet/network-stack, USB/audio/input-core and service lifecycle paths are in `kernel/pci.c`, `acpi.c`, `apic.c`, `interrupts.c`, `input.c`, `net_*.c`, `ahci.c`, `nvme.c`, and related core modules.
- **Tests / workflow:** `tools/stage4_hardware_cert.sh` checks capability/boot markers and selected kernel symbols, then requires display/input/USB/driver/DMA host binaries. Local `hardware-core-test` passed, including the reported PCI BAR (37) and ARP (85) checks; the network, audio, input, display, and driver core tests were part of the selected host validation. The workflow boot gates exercise firmware-visible paths in QEMU.
- **Audit evidence:** tested core logic and virtual boot paths are not exact G560 device support. No physical Wi-Fi, GPU, audio, Bluetooth, thermal sensor, battery, suspend/resume, or power measurement was made. Broad Wi-Fi support is not established by the presence of a desktop Wi-Fi module or a marker.

#### Stage 5 — Native desktop, apps, and accessibility

- **Requirement / implementation:** `kernel/session.c`, `userspace/session/session.c`, `userspace/desktop/src/compositor.c`, `display.c`, `window.c`, `input.c`, `a11y.c`, `i18n.c`, and application modules provide the Ring-3 session and desktop/service foundations.
- **Tests / workflow:** `tools/stage5_desktop_cert.sh` requires selected session/display markers and `desktop-tests`; `desktop-check` passed 121,311 checks with zero failures, including host accessibility/localization suites, and `session-font-check` passed 4,688 checks. The QEMU workflow checks session launch, compositor/present, input and cleanup markers.
- **Audit evidence:** these host and virtual probes do not establish a usable physical desktop or accessible daily-driver experience. The on-target session tick hook returns zero and its present interval is disabled; real pacing, accessibility with actual devices, localization, apps, and idle behavior need target-session validation.

#### Stage 6 — Security, packages, updates, and recovery

- **Requirement / implementation:** relevant foundations are in `kernel/sandbox.c`, `crypto.c`, network firewall paths, `userspace/desktop/src/package.c`, `update.c`, `snapshot.c`, `vault.c`, and `recovery.c`.
- **Tests / workflow:** `tools/stage6_security_update_recovery_cert.sh` greps for required symbols and executes crypto/network host tests; it returned 0 in this audit. The desktop host suite also covers package/update/recovery policy tests. The stage document now states PARTIAL / NOT CERTIFIED.
- **Audit evidence:** source review found nullable digest checks, no publisher trust-root enforcement in the package path, caller-supplied update AEAD key/nonce, counter-only package rollback, and a recovery `fsck` command that operates on in-memory flags. `zjfs_check()` and `tools/storage/zjfs.py` exist separately but are not wired into that recovery command. Trusted signatures, anti-rollback, durable activation, independent recovery, and update power-loss proof are not established.

#### Stage 7 — GPU, media, browser, and native apps

- **Requirement / implementation:** desktop/display and media/browser/app lifecycle foundations are in `userspace/desktop/src/compositor.c`, `display.c`, `media.c`, `browser.c`, and application modules; kernel display/audio/input core paths provide selected lower-level primitives.
- **Tests / workflow:** `tools/stage7_gpu_media_browser_apps_cert.sh` checks source-name presence and runs display/audio/input core binaries; it returned 0. Desktop tests exercise module-level lifecycle and state behavior.
- **Audit evidence:** the gate does not prove a hardware GPU driver/acceleration path, complete codec or media engine, maintained browser engine, or measured frame-time/resource workload. Those remain product exit gates.

#### Stage 8 — Windows first, then Android, compatibility, and gaming

- **Requirement / implementation:** PE/COFF and translation foundations are in `userspace/compat/src/`; Android/gaming-related interfaces and policy foundations are also present, but do not constitute complete runtimes.
- **Tests / workflow:** `tools/stage8_windows_android_gaming_cert.sh` checks selected symbols and runs `compat-tests`; `compat-check` passed 182 checks and the Stage 8 script returned 0. The repository's stated priority remains Windows compatibility before Android.
- **Audit evidence:** host parsing/translation tests do not establish a production Win32 runtime, AOSP/ART installation, supported application matrix, or certified game. Isolation, workload, failure, and resource/thermal matrices are not demonstrated.

#### Stage 9 — ZERO AI, automation, ecosystem, and performance

- **Requirement / implementation:** `userspace/desktop/src/ai.c`, `nlp.c`, `automation.c`, `capability.c`, `providers.c`, `governor.c`, `metrics.c`, `fps.c`, and `kernel/resource_core.c` provide permission, intent, lifecycle, and resource-policy foundations. Forge AI remains a separate product, not a ZERO AI dependency.
- **Tests / workflow:** `tools/stage9_zero_ai_ecosystem_performance_cert.sh` checks source markers, verifies selected NLP symbols in the desktop test binary, and runs `resource-core-test`; it returned 0. The 121,311-check desktop suite includes intent/broker and failure-path tests.
- **Audit evidence:** this is host-side parser/broker/resource evidence. It is not an end-to-end production inference backend, full brokered OS tool execution, auditable/cancellable automation across services, or a measured idle/performance baseline.

#### Stage 10 — Exact-device certification, measurements, soak, and release claims

- **Requirement / implementation:** `tools/g560_benchmark.py`, `tools/completion_matrix.py`, `tools/boot_test.sh`, `tools/release.sh`, `.github/workflows/build.yml`, the G560 profile, and the Stage 10 contract define reporting, boot, release, and hardware gates.
- **Tests / workflow at baseline:** `tools/stage10_certification_release.sh` checked for an ELF and ran the benchmark; its optional `ZEROOS_MEASUREMENTS` path exposed the partial-input vulnerability (F-01). The workflow defines QEMU, storage, release, and artifact checks; it is not a physical G560 measurement workflow. The baseline `completion_matrix.py` inferred QEMU/hardware labels from static milestones/directory entries (F-04).
- **Baseline audit evidence:** the ordinary benchmark reported declared values, not measurements, and partial synthetic input triggered a false certificate. The exact G560 variant was unknown; no physical measurement/soak was run. The current-worktree benchmark rejects incomplete evidence and the matrix was regenerated, but it still reports QEMU and hardware as `NOT_PROVIDED`; see Section 12. No stage percentage or certification is supportable.

**Workflow boundary:** `.github/workflows/build.yml` and `.github/workflows/stage1-scheduler.yml` were read, not executed locally. Only the previously inspected Build #2247 and Stage 1 #668 results are reported as remote CI evidence for the exact baseline. Workflow steps that are configured but not observed in a run are not counted as passing evidence.

## 6. Memory, storage, and performance claims

The hardware/profile docs set target values; the code mostly sets capacities and policies. Keep these categories separate:

1. **Target:** intended product threshold (for example, idle 100–180 MB in the G560 profile).
2. **Configured capacity:** a maximum or reserve (for example, allocator/page-cache/ramdisk/task-stack limits).
3. **Declared example:** a number embedded in the benchmark defaults.
4. **Measured observation:** raw value collected from a named device/build/workload using a recorded method.
5. **Certified result:** all required functions and repeated measurements pass for a specific device/build and the exit gate is satisfied.

This audit generated no measured RAM, boot-time, CPU, GPU, frame-drop, thermal, power, HDD, network, audio, or media result. At baseline the default G560 report distinguished declared values from measurements but accepted partial input unsafely (F-01); the current-worktree validator rejects partial evidence, yet no physical measurements have been submitted.

## 7. Reference-PDF dispositions

The two optimization catalogs contain 220 suggestions and still require a numbered Adopt/Adapt/Defer/Reject/Hardware-dependent ledger. The newly extracted hardware manuals are treated as unverified proposals:

- **Extreme Hardware Optimization & Low-Level OS Engineering Manual** (4 pages): makes “zero-latency” and sub-100-ns claims; suggests direct MSR/voltage/power controls, disabling C-states/ASPM, huge pages, TLB pinning, CPU/IRQ isolation, and Linux-specific tuning. Reject blanket power/register/security modifications and absolute claims. Consider only safe, reversible, hardware-specific hypotheses after measurement.
- **Master 100+ Hardware, Kernel & Virtual VRAM Handbook** (5 pages): claims 100% software-overhead removal, fixed virtual-VRAM latency/bandwidth, “triples RAM,” and elimination of HDD seek delay; suggests disabling mitigations, C-state lockout, FIFO 99, maximum turbo, large buffers, and 2 GiB tmpfs on a nominal 2 GiB system. Reject the guarantees and unsafe global prescriptions. Compressed/system memory is not free VRAM and cannot remove mechanical seek latency.

Both PDFs contain Linux sysctls/Mesa variables and hardware assumptions that are not ZEROOS interfaces. No suggestion was adopted merely because it appears in a manual. Full extracted dispositions and PDF digests are recorded in [`ZEROOS_REFERENCE_PDF_AUDIT_AND_ADOPTION_MATRIX.md`](./ZEROOS_REFERENCE_PDF_AUDIT_AND_ADOPTION_MATRIX.md). The temporary extraction files are not product specifications and are not included in the tracked source of truth.

## 8. Release-readiness decision

### Not established by this audit

- a bootable ISO built and verified locally from this working tree;
- a local QEMU boot or repeated boot for the audited workspace;
- a complete current-worktree `make check`/release script pass;
- physical G560 boot, exact hardware fingerprint, Wi-Fi/GPU/audio/Bluetooth, battery, fan/thermal/power behavior;
- measured performance/idle resource profile;
- dual-boot install/recovery workflow or a standalone installer;
- package/update trust, anti-rollback, independent recovery, or power-loss-safe rollback;
- Windows/Android/browser/media/GPU/AI production workloads;
- a 225+-requirement evidence matrix or individually dispositioned 220-entry optimization ledger.

### What is positive

- The kernel ELF is buildable with warnings-as-errors under the current toolchain.
- The Multiboot2 header and framebuffer contract pass static verification.
- The deterministic build/release-hygiene check passes even though boot certification is unavailable locally.
- There is real host coverage across scheduler/resource, ABI, storage, desktop, compatibility, networking, and hardware-core code.
- The CI workflow is structured to install GRUB/QEMU, run `make check`, boot multiple QEMU configurations, test storage persistence, and verify release assets. Previously inspected exact-baseline remote runs passed.
- Documentation corrections made in this pass reduce overstatement of Ring-3, wait-queue, syscall, and Stage 6–10 status.

### Conclusion

ZEROOS is a substantive operating-system implementation under active development, not a complete consumer OS. The current evidence supports continued engineering and targeted virtual/host testing. It does **not** support a claim that ZEROOS is a daily-driver replacement, physically G560-certified, production-ready for arbitrary hardware, or complete through Stages 6–10. Do not increase a completion estimate because this audit, documentation changes, or host-only tests passed.

## 9. Recommended remediation order

### P0 — protect release evidence

1. **Current-worktree mitigation (not yet committed or remotely validated):** the `tools/g560_benchmark.py` partial-input false-certificate path is replaced by strict complete-report validation, artifact hashing, and `NOT_CERTIFIED` hardware status. Preserve the negative tests and obtain independent review/CI evidence before relying on it.
2. **Current-worktree mitigation (not yet committed or remotely validated):** `tools/completion_matrix.py` separates source/linkage/host-test coverage from QEMU and physical-hardware results; static milestones and report presence no longer confer certification. Validate the manifest/attestation workflow on an exact pushed commit before relying on a certified state.
3. Restore the required boot toolchain and run a clean `make check` plus `tools/release.sh` on the exact current commit. Require a bootable El Torito image, repeated QEMU boots, serial log retention, exact SHA, and stable/versioned asset equality. Never substitute `--no-boot` or an explicit unbootable waiver.

### P1 — close trust and recovery gaps

4. Implement package publisher trust, payload verification, trusted-key lifecycle, revocation and explicit verified-state semantics.
5. Bind update authentication to trusted publisher identity, enforce version/anti-rollback policy, persist transactional activation state, and prove recovery through injected power loss at each transition.
6. Implement a genuinely independent recovery environment, real device/volume diagnostics and repair, deterministic snapshot-bound rollback, and factory-reset data-wipe semantics. Add destructive-action and data-integrity tests.
7. Extend Stage 6–10 gates so each validates a user-visible behavior or named workload, not just a symbol or file’s existence; keep status prose synchronized with those gates.

### P1/P2 — establish exact target evidence

8. Record the exact Lenovo G560 model, CPU/GPU, chipset, RAM map, display, SATA controller/disk, Ethernet/Wi-Fi, audio, Bluetooth, firmware and battery/thermal sensors.
9. Build and test the exact bootable image on that device; measure boot, idle/private/shared RAM, wakeups, CPU, HDD I/O, compositor pacing, media, power and thermals with raw data, repetitions and failures retained.
10. Test install/dual-boot safety, update, rollback, recovery, shutdown and power-loss behavior before describing it as a daily-driver route.

### P2 — complete traceability and subsystem scope

11. Build the requirement → source/API → positive/negative/fault test → stage gate → evidence ledger for all approved requirements.
12. Create the numbered 220-item optimization disposition ledger; preserve original item numbers and document conflicts/duplicates.
13. Continue the scheduler/SMP soak, storage crash/fault testing, real desktop usability, maintained browser/media/GPU integration, Windows-first compatibility workload, and permissioned ZERO AI tool/backend work.

## 10. Files updated in the baseline audit and follow-up

The original baseline-audit pass itself made documentation changes. The active worktree subsequently added implementation, validation-tool, workflow, and documentation changes; those remain uncommitted and are summarized in Section 12.

- `docs/ZEROOS_MASTER/ZEROOS_COMPREHENSIVE_AUDIT_2026-12-16.md` — baseline report plus this current-worktree addendum.
- `docs/ZEROOS_MASTER/ZEROOS_REFERENCE_PDF_AUDIT_AND_ADOPTION_MATRIX.md` — updated manual dispositions, local evidence, and next actions.
- `docs/ZEROOS_MASTER/GDT_TSS.md`, `PROCESS.md`, `SYNCHRONIZATION.md`, `VFS.md`, `INTERRUPTS.md`, `SCHEDULER.md`, `VIRTUAL_MEMORY.md`, and `CPU_ARCHITECTURE.md` — corrected implementation/API boundaries and updated the FPU/SMP contract.
- `docs/ZEROOS_MASTER/STAGE_6_SECURITY_UPDATE_RECOVERY_MASTER.md` through `STAGE_10_CERTIFICATION_RELEASE_MASTER.md` — corrected unsupported “implemented & certified” status statements.
- `docs/ZEROOS_MASTER/README.md`, `MASTER_INDEX.md`, `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`, `ZEROOS_REMAINING_GAP_CLOSURE.md` — freshness warnings, evidence boundaries, and gap status; no completion percentage was recalculated.
- `kernel/fpu.c`, `kernel/fpu.h`, `kernel/task.c`, `kernel/task.h`, `kernel/cpu.c`, `kernel/smp.c`, `boot/ap_trampoline.S`, `kernel/kernel.c`, and `tests/fpu_context_test.c` — task-owned legacy FP/SIMD state and host/scheduler probes.
- `tools/check_kernel_fp.py`, `tools/test_kernel_fp_policy.py`, `tools/boot_milestones.txt`, `tools/stage1_scheduler_cert.sh`, the Stage 1 contract test, `Makefile`, and CI workflows — disassembly, host, source/link, runtime-marker, and configured QEMU gates.
- `tools/g560_benchmark.py`, `tools/completion_matrix.py`, `tools/qemu_manifest.py`, `tools/evidence_common.py`, their fail-closed tests, and `tools/g560_hardware_report.py` — stricter evidence validation and observation-only hardware inventory.

## 11. Evidence references

### Build, workflows, and tools

- `.github/workflows/build.yml` — source-contract checks, tool installation, `make check`, QEMU boot matrix, storage persistence, production smoke, artifact retention, and release-asset checks.
- `.github/workflows/stage1-scheduler.yml` — native kernel build and Stage 1 scheduler certification.
- `tools/check_release_hygiene.sh` and `Makefile` (`elf`, `iso`, `verify-iso`, `boot-test`, `check`, `repro-check`) — local build and release gate definitions.
- `tools/stage6_security_update_recovery_cert.sh`, `stage7_gpu_media_browser_apps_cert.sh`, `stage8_windows_android_gaming_cert.sh`, `stage9_zero_ai_ecosystem_performance_cert.sh`, `stage10_certification_release.sh` — actual script acceptance scope.
- `tools/g560_benchmark.py`, `tools/completion_matrix.py`, `tools/qemu_manifest.py`, and `tools/evidence_common.py` — baseline evidence-label findings F-01/F-04 and current-worktree validation gates; see Section 12.
- `tools/check_kernel_fp.py`, `tools/test_kernel_fp_policy.py`, and `tests/fpu_context_test.c` — kernel instruction policy and host FPU-state regression.

### Kernel and subsystem sources

- `kernel/user_entry.S`, `kernel/user.c`, `kernel/syscall.c`, `kernel/exec.c`, `kernel/elf.c`, `kernel/process.c`, `kernel/thread.c`, `kernel/wait.c` — Ring-3, syscall, static ELF spawn, wait, and process lifetime.
- `kernel/ksync.c`, `kernel/ksync.h`, `kernel/sync.c`, `kernel/wait.h` — raw spinlocks, wait queues, mutexes, and completions.
- `kernel/memory.c`, `kernel/task.h`, `kernel/user.h`, `kernel/fpu.c`, `kernel/fpu.h`, `kernel/cpu.c`, `kernel/smp.c`, `kernel/storage/pagecache.c`, `kernel/storage/pagecache.h`, `kernel/storage/ramdisk.c`, `kernel/storage/test_fs.c`, `kernel/storage/storage.c` — memory ceilings, task/user stacks, legacy FPU ownership, AP initialization, page cache, ramdisk, and `/ram` setup.
- `kernel/storage/zjfs.c`, `kernel/storage/vfs.c`, `kernel/storage/block.c`, `kernel/storage/gpt.c`, `kernel/storage/ahci.c`, `kernel/storage/nvme.c` — storage and filesystem implementation.
- `userspace/session/session.c`, `kernel/session.c`, `userspace/desktop/src/compositor.c` — live session, zero-tick hook, and desktop integration boundary.
- `userspace/desktop/src/package.c`, `update.c`, `recovery.c`, `ai.c`, `nlp.c`, and `kernel/crypto.c` — security/update/recovery and ZERO AI behavior assessed.

### Requirements and corrected documents

- `docs/ZEROOS_MASTER/PRD.md`, `ARCHITECTURE.md`, `USERSPACE.md`, `PROCESS.md`, `GDT_TSS.md`, `SYNCHRONIZATION.md`, `VFS.md`, `INTERRUPTS.md`, `SCHEDULER.md`, `VIRTUAL_MEMORY.md`, `VALIDATION.md`, `ZEROOS_ALL_FEATURES_IMPLEMENTATION_AND_BOOTABLE_RELEASE_CONTRACT.md`, `ZEROOS_LENOVO_G560_REFERENCE_PROFILE.md`, and Stage 6–10 master documents.
- Root PDFs: `Extreme Hardware Optimization & Low-Level OS Engineering Manual.pdf` (4 pages) and `Master 100+ Hardware, Kernel & Virtual VRAM Handbook.pdf` (5 pages). Their review dispositions are in `ZEROOS_REFERENCE_PDF_AUDIT_AND_ADOPTION_MATRIX.md`.

## 12. Current-worktree follow-up addendum — FPU/SIMD and evidence gates

**Addendum date:** 2026-12-16. **Branch:** `arena/f6b6f951-zeroos`, still based on `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`. The worktree is dirty and has no new commit SHA. The baseline findings remain useful historical evidence; this section records the current source changes and the validations actually run without implying a CI or guest boot.

### FPU/SIMD ownership now present in source

The current source adds an eager, task-owned legacy FPU/SIMD context contract:

- The architectural baseline is CPUID FPU, FXSR, SSE and SSE2. The BSP rejects CPUs missing any required bit, configures CR0/CR4 before using FXSAVE64, then initializes its default state. The AP trampoline establishes the same legacy FPU/SSE control policy; each AP initializes its own state before being marked online.
- Each task contains a 16-byte-aligned `struct fpu_state` with a 512-byte FXSAVE64 image plus validity metadata. Reset initializes x87 control and MXCSR defaults and zeros the remainder; task reaping clears the saved image.
- Scheduler dispatch saves outgoing and restores incoming state in both cooperative and interrupt-frame handoffs, with interrupts disabled during the state transition. This is eager ownership, not a lazy CPU-local owner scheme.
- Kernel C continues to compile with `-mgeneral-regs-only`. The linked-image disassembly policy permits only the audited FXSAVE64/FXRSTOR64 boundary and the explicit certification probe; unapproved compiler-generated x87/MMX/SSE/AVX remains a build failure.
- AVX/XSAVE is **not** enabled: CR4.OSXSAVE and XCR0 are not configured and the current task image does not preserve extended state. No AVX state or user AVX support is claimed.

`make fpu-core-test` passes host checks for state alignment, clean reset, x87 data/control state, XMM, MXCSR, task-to-task isolation and reset. This validates the host-side state helper, not a live ZEROOS task switch.

### Scheduler probe and boot gate

Two scheduler probe tasks hold distinct x87, XMM0/XMM7 and MXCSR values across alternating cooperative yields and timer-tick preemption, checking the values after each resumption. On SMP, each task pins itself to another online CPU for a dispatch, verifies it resumed on the selected destination with its live state intact, and restores general affinity. The scheduler reports success only after both tasks finish and the migration count is exactly two on SMP (zero on a single-CPU boot).

The isolation and forced-cross-CPU-migration markers are in the shared boot milestone list, Stage 1 source/symbol contract, and configured standard/four-vCPU/NX-disabled/failed-IPI QEMU gates. Those scripts and workflow entries define the required future evidence; they do **not** mean those boots ran. The Stage 1 host certification checks source markers and linked symbols and does not execute the kernel.

### Follow-up evidence-gate mitigations

- **F-01:** the current G560 measurement tool rejects partial or malformed reports, binds accepted inputs to the current commit/source tree and build hashes, checks required raw artifact hashes, and cannot emit a hardware certification status. The dedicated negative-test suite and full Python regression set passed. This does not authenticate the collector or establish that a physical measurement occurred.
- **F-04:** static milestone declarations and non-empty report directories no longer award QEMU or hardware certification. The generated current matrix says QEMU and G560 evidence are `NOT_PROVIDED`. The current QEMU certification path requires a validated run manifest and externally verified GitHub artifact attestation. The workflow configuration has not been observed running for this branch.

### Local validation actually observed

| Command | Result | Evidence boundary |
|---|---|---|
| `make -B -j2 elf` | **PASS**; linked ELF 517,560 bytes; Multiboot2 and linked-image FP-policy checks passed | Build/static validation only; not a boot. |
| `make fpu-core-test` | **PASS** | Host FPU helper regression only. |
| `python3 tools/test_kernel_fp_policy.py` | **PASS** | Source/disassembly/workflow contract; no live task switch. |
| `python3 tools/test_stage1_scheduler_cert_contract.py` | **PASS**; 18 markers, 13 linked symbols | Source/symbol presence; no runtime serial log. |
| `make -j2 stage1-scheduler-cert` | **PASS** | Native build plus host test and source/symbol contract; not guest certification. |
| All `tools/test_*.py` scripts | **38/38 PASS** | Host/source/workflow regressions; not 38 kernel boots. |
| `make -j2 completion-matrix` | **PASS**; 187,117 host checks, 0 failures | Matrix/test generation; current QEMU and G560 statuses remain `NOT_PROVIDED`. |
| `python3 tools/check_kernel_fp.py build/zeroos.elf`; `git diff --check` | **PASS** | Linked-image policy and whitespace checks only. |
| `make -j2 check` | **NOT PASS**; stopped during GPT/ISO packaging | The GPT image writer rejected invalid primary/backup headers and the ISO path lacked the required GRUB tooling. No full release result. |

### Remaining evidence and scope limits

No QEMU boot, Stage 1 runtime-marker observation, SMP soak, physical G560 boot, or physical hardware measurement was produced for this worktree. The local environment lacks QEMU and the required GRUB/ISO packaging tools. The exact current diff is uncommitted, and no external attestation binds a CI artifact to it. Therefore the new FPU context switch and migration probe are **implemented and host/build checked, but not guest-validated**. Run the standard, multi-vCPU, NX-disabled and failed-IPI recovery gates on the exact reviewed commit, preserve their logs/artifacts, then run supported-hardware tests separately before closing Stage 1.

The baseline F-01 and F-04 defects are mitigated in the working tree but need review and exact-commit CI validation. Other audit gaps remain: the G560 idle-memory target still differs between the profile (100–180 MB) and benchmark validator (100–200 MB); trusted package/update/recovery operations, daily-driver behavior, installer/dual-boot safety, the full 225+ requirement trace, and the 220-item optimization disposition are not closed.

---

**End of audit.** Do not make a certification claim until the exact reviewed source has passed the named guest/release gates and the required device-specific evidence is independently preserved.
