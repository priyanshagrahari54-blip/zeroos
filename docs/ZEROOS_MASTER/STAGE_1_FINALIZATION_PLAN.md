# ZEROOS Stage 1 Finalization Plan

**Status:** ACTIVE — evidence and implementation closure in progress<br>
**Branch:** `arena/f6b6f951-zeroos`<br>
**Base:** `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`<br>
**Plan owner:** ZEROOS Stage 1 workstream
**Rule:** update this tracker before starting each implementation task and immediately after its result. Never change an item to PASS based only on source presence, host mocks, or a configured CI command.

## Goal and honest completion boundary

Close the repository-defined Stage 1 scope—boot/CPU initialization, memory and paging, interrupts/timers, task/context ownership, scheduler liveness, SMP/AP startup and recovery, TLB synchronization, FPU/SSE state, diagnostics, stress and release gates—with regression-first fixes and reproducible evidence.

“Windows-level maturity” and “zero defects” cannot be guaranteed by a code change or one test run. Stage 1 will only be called **fully verified** after the required guest boot, SMP/fault/repeated-boot tests, soak, and supported-hardware evidence have actually run on a named source revision. If this environment cannot run QEMU or physical hardware, the relevant gates remain BLOCKED/OPEN; they must not be represented as passed.

## Work protocol — required before every implementation task

For every distinct fix, append a task entry here **before editing code**:

1. **Plan:** symptom/evidence, exact acceptance criterion, suspected cause, files in scope, out-of-scope files, risk, rollback strategy.
2. **Regression first:** identify or add a failing test/contract where feasible; record the command and expected failure.
3. **Implementation:** make the smallest scoped change.
4. **Verification:** targeted test/build, then the relevant Stage 1 contract; capture exact observed result.
5. **Review/update:** inspect the diff, run `git diff --check`, update this tracker and affected architecture docs.

Do not combine unrelated fixes. Preserve all existing user changes; do not reset, revert, or overwrite unrelated dirty files.

## Phase plan and status

### P0 — Freeze acceptance scope and establish baseline

- [x] Confirm current branch/base and preserve the dirty worktree.
- [x] Read the binding Stage 1 hardening checklist, CPU architecture, scheduler, interrupt, boot and Stage 1 workflow documents.
- [x] Record available local tools and known test evidence.
- [x] Build a requirement → implementation → regression → runtime gate → evidence map for the eight binding Stage 1 checklist items.
- [x] Reconcile the binding hardening checklist with Stage 1-specific docs without marking runtime-only requirements complete from host evidence.

**Initial environment/evidence snapshot (2026-12-16):**

- Current branch is `arena/f6b6f951-zeroos`, based on `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`; the worktree already contains broad uncommitted changes. Preserve them.
- Available: GCC, `ld`, `objdump`, Python 3 and `timeout`.
- Not found in PATH: `qemu-system-x86_64`, GRUB tools (`grub-mkrescue`, `grub-file`, `grub-mkimage`), `xorriso`, and NASM. Do not claim a local QEMU/bootable-ISO run.
- Before T3: 38/38 `tools/test_*.py` scripts passed; `make fpu-core-test`, forced `make -B -j2 elf` (517,560-byte ELF), FP disassembly policy, Stage 1 source/symbol contract (18 markers, 13 symbols), `make -j2 stage1-scheduler-cert`, completion-matrix suite (187,117 checks, zero failures), and `git diff --check` passed.
- T3 verification: 39/39 `tools/test_*.py` scripts passed; `make -B -j2 stage1-scheduler-cert` passed on the default 517,464-byte ELF. The dedicated soak ELF built/linked at 522,168 bytes, passed Multiboot2/FP checks and the existing Stage 1 cert; `stage1_scheduler_soak_cert.sh` passed and both soak source/log-parser contracts passed. ISO packaging stopped at the known missing `grub-mkrescue`/GRUB toolchain; no QEMU guest or physical-hardware result exists.
- The last observed full `make -j2 check` did not pass: GPT/ISO packaging failed (invalid primary/backup GPT headers and required GRUB/ISO tooling unavailable). This is not attributed to the scheduler-soak change.

### P1 — Requirement-to-evidence audit

Audit each area against source, tests, Make/CI gates and documented acceptance. Record a finding before implementation. **A checked box below means the traceability audit is complete; it does not mean the subsystem or its runtime acceptance passed.** The evidence map and ranked findings are recorded in the T4 section below.

- [x] Multiboot2 handoff, early CPU/long-mode setup, stack and memory-map validation.
- [x] Physical allocator, VMM/page tables, W^X/NX capability fallback, overflow/exhaustion and invalid-range handling.
- [x] GDT/TSS/IDT, interrupt entry/exit, GS-base ownership, nested/exception paths, frame ABI and panic diagnostics.
- [x] PIT/LAPIC/TSC clock-source fallback, deadline arithmetic/wrap, timer preemption and sleep/wait timeout races.
- [x] Task lifecycle, cooperative and interrupt-frame contexts, stack guards, reaping/reuse, starvation/fairness and runqueue invariants.
- [x] SMP topology, AP startup generations/retry/failure recovery, per-CPU ownership, cross-CPU wake/steal, TLB shootdown, hot-offline and park/ack.
- [x] Eager per-task x87/MMX/SSE/MXCSR state; compiler/disassembly boundary; forced cross-CPU FPU migration probe.
- [x] Panic/fault injection, cleanup/recovery behavior, deterministic trace and repeated/long-duration scheduler stress.

### P2 — Regression-first fixes

- [x] For the T1 soak gap, add a focused source/CI and synthetic serial-log contract first; it failed before integration because the soak interface was absent, then passed after the implementation.
- [x] Implement the T3 soak integration as one scoped Stage 1 work item with its plan recorded below.
- [ ] Preserve general-register-only kernel C; no AVX/XSAVE claim unless the architectural save/restore contract is deliberately extended and validated.
- [ ] Update the shared boot milestones, Stage 1 contract and CI only when the marker represents a real runtime assertion and the configuration can actually exercise it.

### P3 — Local verification

- [ ] Rebuild from a clean build directory and run Multiboot2, linked-image policy and release-hygiene checks.
- [x] Run all relevant host suites and the full Python regression set (39/39 `tools/test_*.py`; FPU host test included).
- [x] Run `make -B -j2 stage1-scheduler-cert` and the Stage 1 source/symbol contract on the current worktree.
- [ ] Run race/affinity/TLB/FPU/interrupt failure-path tests and inspect compiler disassembly.
- [ ] Review complete Stage 1 diff and resolve every warning or unexplained failure.

### P4 — Guest validation and soak (currently BLOCKED by unavailable tooling)

- [ ] Obtain a bootable ISO using the repository’s required GRUB toolchain; never use a data-only ISO as boot evidence.
- [ ] Run the standard repeated boot gate and assert every positive and negative boot milestone.
- [ ] Run 2-vCPU and 4-vCPU scheduler/SMP tests, including forced migration, cross-CPU wake, TLB shootdown and hot-offline.
- [ ] Run NX-disabled and injected AP/failed-IPI recovery boots.
- [ ] Record the 10-minute, four-vCPU scheduler/SMP soak with ≥9 progress records, worker/CPU/failure metrics, raw serial/debug/QEMU logs, and manifest provenance; local run is currently blocked by missing GRUB/QEMU tools.
- [ ] Bind results to exact commit, source-tree digest, kernel/ISO digest, QEMU version/configuration and verified artifact provenance.

### P5 — Supported hardware and final closure (currently OPEN)

- [ ] Test at least the declared supported x86-64 PC profile on physical hardware; record exact CPU/APIC/topology, firmware, memory map, interrupt controller and device details.
- [ ] Verify boot, timer, interrupt, scheduler, SMP (where supported), FPU/SSE, shutdown/reboot and recovery on hardware; retain raw logs and failures.
- [ ] Resolve any hardware-specific exception/fallback; unsupported hardware must fail clearly or degrade through an explicit tested path.
- [ ] Final evidence review: every Stage 1 checklist line maps to source, test, runtime/hardware result and exact revision.
- [ ] Update the Stage 1 hardening checklist only with evidence-backed status; publish remaining limitations. Do not state “zero errors” or “Windows-level maturity” without exhaustive evidence.

## Stage 1 acceptance ledger

`CONFIGURED` means a gate exists. `HOST PASS` proves host/source/link behavior only. `RUNTIME OPEN` means the gate needs a real boot. `BLOCKED` means a required local capability is unavailable. No row is fully closed until its required evidence is recorded.

| Binding requirement | Implementation and regressions found | Runtime gate | Current evidence/status | Closure evidence required |
|---|---|---|---|---|
| Deterministic scheduler trace | `kernel/kernel.c` builds seven probe bits and emits the fixed trace; `tools/boot_milestones.txt` and `tools/boot_test.sh` require it; `tools/test_stage1_scheduler_cert_contract.py` checks source/contract. | Standard repeated QEMU boot, 3 iterations at 2 vCPUs by default. | CONFIGURED; host/source checks pass; no current-worktree guest log. | Exact-revision repeated boot logs with the trace and all positive/negative milestones. |
| Panic-context diagnostics and injected failure | `kernel/task.c:task_panic_diagnostics_self_test`; contract requires panic record and table dump; `tools/test_boot_image_artifacts.py` checks log retention. | `.github/workflows/build.yml` builds `build-panic` with `ZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS`, boots 2 vCPUs, and expects the panic/dump. | CONFIGURED; not executed locally; exact-current-branch remote result absent. | Fault-injected QEMU log plus retained debug/QEMU artifacts showing the expected diagnostic and no false pass. |
| Context ownership across repeated yield/preemption | `task_validate_table`, `context.S`, `boot/isr.S`, timer probes, frame-resume accounting, stack guards and Stage 1 markers. | Standard, four-vCPU, NX-disabled and other CI QEMU boots. | IMPLEMENTED/CONFIGURED; current host/build contracts pass; runtime open. | Repeated guest cooperative and interrupt-frame preemption with no ownership, stale-frame, stack or duplicate-CPU panic. |
| Sleep/wait/timeout/exit races | `kernel/task.c`, `kernel/wait.c`, `kernel/kernel.c` probes for wake, timed sleep, preemption, zombie reaping/slot reuse; static `tools/test_task_affinity_offline_race.py`. | Shared boot milestones in standard and SMP QEMU runs. | Short probes and source tests exist; exhaustive race/timeout-boundary stress is not demonstrated. | Guest stress for wake-vs-block, timeout-vs-wake, exit/reap/reuse, timer wrap and concurrent callers; repeat without failures. |
| SMP ownership, cross-CPU wake, hot-offline and TLB | `kernel/smp.c`, `task.c`, `tlb.c`, `apic.c`; `vmm_tlb_remote_self_test()` primes a remote page translation, checks the mapping ref at the remote INVLPG acknowledgement, then verifies frame reuse and replacement mapping; affinity/offline regression and AP retry remain. | 2-vCPU repeated, 4-vCPU, failed-IPI recovery, NX-disabled and hot-offline guest gates; the new per-page marker is required. | HOST/SOURCE/BUILD PASS for the regression, linked ELF and Stage 1 cert; no current-worktree guest log, so runtime remains open. | Exact-revision logs on 2/4 vCPUs, injected AP/IPI/TLB failures, cross-CPU wake/migration, offline evacuation and repeated race stress. |
| General-register and per-task x87/MMX/SSE/MXCSR preservation, including migration | `kernel/fpu.c`, task state, `tools/check_kernel_fp.py`, FP host test/policy test and migration probe. | Boot milestones and standard/4-vCPU/NX-off/failed-IPI QEMU markers. | HOST/BUILD PASS; guest state preservation is runtime-open. | Real single-CPU and SMP guest passes through yield, timer interrupt and forced migration, plus repeated/soak runs. |
| Long-duration scheduler/SMP soak | `kernel/scheduler_stress.{c,h}` provides four unpinned workers for 60,000 PIT ticks (10 minutes), mixing yields, timed sleeps and `task_debug_validate()`; records per-worker progress/CPU masks, stops at a deadline, and waits for task exit/reaping. `ZEROOS_TEST_SCHEDULER_SOAK` is compile-guarded by `ZEROOS_BOOT_CERTIFICATION`; the monitor gates hot-offline on completion. `tools/check_scheduler_soak_log.py` checks ordered milestones and evidence metrics; its synthetic pass/fail cases run in `tools/test_scheduler_soak_contract.py`. | `make stage1-scheduler-soak`: separate certification ISO; one four-vCPU `tools/boot_test.sh` run, 660-second outer timeout; 25-minute Stage 1 CI job retains raw serial/debug/QEMU logs. | IMPLEMENTED/HOST+BUILD PASS; 39/39 Python tests and both Stage 1 source/symbol certs pass. Special 522,168-byte ELF passes Multiboot2 and FP checks. Local ISO creation is BLOCKED by missing GRUB/`xorriso`; no guest log observed, so runtime remains OPEN. | Green exact-revision guest log with ≥60,000 ticks, ≥9 progress records, four workers, per-worker ≥100,000 iterations, ≥2 CPUs including an AP, zero failures, all workers reaped; then repeat on supported physical hardware. |
| QEMU multi-vCPU evidence | `tools/boot_test.sh`, milestones, manifest and workflow provide standard 2-vCPU, four-vCPU, NX-disabled, failed-IPI and panic-injection runs. | Ubuntu CI installs QEMU/GRUB and runs the matrix. | CONFIGURED/BLOCKED locally; no observed current-branch QEMU attestation or runtime record. | Green exact-revision QEMU artifact/manifest with verified provenance, repeated boots and soak results. |
| Physical supported-hardware validation | No current device evidence | OPEN | No G560/other supported-hardware Stage 1 result exists in this worktree. | Exact hardware inventory and repeated Stage 1 boot/runtime evidence |

## P1 foundational subsystem evidence map (T4)

The eight P1 checkboxes above certify that this traceability review was performed, not that the underlying acceptance criteria passed. `HOST/SOURCE` means a host regression, source contract, compile/link check, or inspection only; `CONFIGURED` means a guest gate exists; `RUNTIME OPEN` means no qualifying guest log has been observed here; `HARDWARE OPEN` means no physical-machine result exists.

| P1 area | Implementation and named regression | Make/CI/runtime gate | Audit result and remaining gap |
|---|---|---|---|
| Multiboot2 handoff, early CPU/long mode, stack and memory map | `boot/boot.S:_start` saves the Multiboot2 registers, establishes bootstrap paging/stack, transitions to long mode, and seeds the stack guard; `kernel/linker.ld` places the image at 1 MiB; `kernel/kernel.c:kernel_main` checks the guard and magic; `kernel/cpu.c:cpu_init` discovers capabilities; `kernel/memory.c:memory_init` validates and parses the handoff and reserves kernel/boot metadata. `tools/test_multiboot_info_range.py` checks address/size policy, identity-map coverage, and reservation ordering. | `make verify-multiboot2`; `tools/boot_test.sh` requires the 32-bit/long-mode debug markers and shared milestones; Build CI configures three 2-vCPU boots plus SMP/fallback variants. | HOST/SOURCE coverage exists. The in-kernel address-policy self-test does not execute malformed Multiboot tag/map fixtures; parser recovery, allocator exhaustion, and real firmware placement remain guest-open. No local QEMU/GRUB/ISO run is available. |
| Physical allocator, VMM/page tables, W^X/NX, overflow/exhaustion and invalid ranges | `kernel/memory.c` owns usable/allocation bitmaps, frame references and contiguous runs; `kernel/vmm.c` owns the root, huge-page splitting, map/protect/unmap, MMIO and per-process spaces; `kernel/tlb.c` owns invalidation. `kernel/kernel.c:memory_self_test`, `vmm_self_test`, and `vmm_space_self_test` exercise allocation/reference/zeroing, W^X and map-range overflow rejection, map/translate/protect/unmap, MMIO, and address-space reclamation. The certification-only `vmm_tlb_remote_self_test()` plus `tools/test_vmm_tlb_release_order.py` cover release-after-ack, active-root broadcast, teardown preflight, stale remote translation, and exact frame reuse. | `make verify-multiboot2`, `make kernel-simd-check`, the VMM/TLB source regression, linked Stage 1 cert, the full-flush boot milestone, and Build CI's four-vCPU/NX-disabled per-page runtime assertions. | HOST/SOURCE/BUILD PASS for current VMM/TLB ordering, compile-time probe isolation, remote probe contract and linked ELF; no standalone hosted allocator/VMM/TLB execution suite. Page-allocation exhaustion and malformed contiguous-free extents remain gaps for T6; guest runtime and hardware remain open. |
| GDT/TSS/IDT, ISR entry/exit, GS ownership, nesting, frame ABI and panic diagnostics | `kernel/gdt.c:gdt_init_cpu` builds per-CPU GDT/TSS/IST stacks; `kernel/interrupts.c` builds the IDT, validates frames, dispatches exceptions/IRQs and prints panic context; `boot/isr.S:isr_common` saves GPRs and performs the return/handoff; `kernel/cpu.c:cpu_interrupt_gs_enter/restore/prepare_frame` owns GS transitions. `gdt_self_test` checks selectors/IST routing; `tools/test_interrupt_gs_entry.py` checks GS source ordering and selected return paths. | Runtime GDT/TSS and IST markers are required by `tools/boot_milestones.txt`; `tools/test_interrupt_gs_entry.py` runs in Build CI before tool installation; standard repeated, four-vCPU, NX-disabled and panic-diagnostic workflows are configured. | GS/source coverage exists; the test is structural, not an executed interrupt harness. No test injects user DF=1, a kernel interrupt at both stack alignments, or an NMI in the SWAPGS/IRET window. `isr_common` does not explicitly clear DF or normalize RSP before its C calls (F2). No current guest log. |
| PIT/LAPIC/TSC clock source, wrap-safe deadlines, preemption and wait/sleep races | `kernel/timer.c` provides 100-Hz PIT ticks, invariant-TSC nanoseconds with PIT fallback, and bounded RTC sampling; `kernel/apic.c:apic_program_cpu_timer` calibrates AP local timers and records fallback; `kernel/task.c:task_sleep_until` bounds modular deadlines and queues sleepers; `kernel/wait.c` implements prepare/commit/wake; `kernel/scheduler.c` fans out fallback ticks. `kernel/kernel.c` runs wait/wake and timed-sleep probes. | Boot milestones require PIT clocksource/tick, AP local clock-event, wait-queue, timed-sleep, timer-preemption and fairness results; the scheduler soak adds 60,000 PIT ticks with yielding/sleeping workers. | Runtime paths are configured, and short in-kernel probes are source-backed. No dedicated timer host test forces PIT fallback, a near-wrap deadline, AP calibration failure, or competing timeout/wake order; short probes/soak source contracts do not replace exact guest evidence. Runtime remains open. |
| Synchronization: spin/rw locks, atomics, mutexes, completions and wait queues | `kernel/sync.c` implements spinlocks/atomics/rwlocks; `kernel/ksync.c` implements owner-tracked `kmutex` and `kcompletion`; `kernel/wait.c` owns wait-queue prepare/commit/wake. Lock order is documented in `docs/ZEROOS_MASTER/SYNCHRONIZATION.md`. `kernel/kernel.c:sync_self_test` checks try/bounded lock behavior, contention accounting, one atomic increment and sequential rwlock operations; separate scheduler probes exercise basic wait/wake. | The standard `tools/boot_milestones.txt` requires the synchronization and wait/sleep markers; standard, 4-vCPU, and soak workflows are configured. No dedicated `tools/test_sync*.py` or `tests/*sync*` host suite was found. | Source and short boot assertions exist, but the sync self-test is mostly single-CPU/sequential; there is no focused cross-CPU lock contention, writer-preference, mutex-handoff/cancellation, or completion lost-wakeup regression. No current guest log, so runtime remains open. |
| Task lifecycle, contexts, stack guards, reaping, fairness and runqueue invariants | `kernel/task.c`, `kernel/scheduler.c`, `kernel/context.S`, `boot/isr.S`, and `kernel/wait.c` implement tagged cooperative/frame contexts, per-CPU ownership, wake/sleep, aging, reaping and handoff quarantine. `kernel/kernel.c` contains context, preemption, fairness, wake, lifecycle, stack/TSS, deterministic-trace and hot-offline probes. | `tools/test_task_affinity_offline_race.py` structurally checks lock/revalidation cases; `tools/test_stage1_scheduler_cert_contract.py` checks required markers/symbols; Stage 1 certification, standard boot, 4-vCPU and soak gates require runtime markers. | HOST/SOURCE/BUILD certification is present. The affinity regression is source-level; all scheduler runtime markers remain unobserved locally. Timeout-boundary, prolonged race and physical-hardware evidence remain open. |
| SMP topology, AP generations/retry/recovery, per-CPU ownership, wake/steal, TLB and hot-offline | `kernel/acpi.c` validates firmware tables; `kernel/smp.c` prepares/AP-starts with bounded generation-tagged retry; `kernel/cpu.c`, `kernel/gdt.c`, `kernel/apic.c`, `kernel/task.c`, and `kernel/tlb.c` implement per-CPU publication, scheduling, IPI and withdrawal. `smp_startup_self_test` checks topology/register state and a remote full flush; `smp_startup_recovery_self_test` checks stale tokens/quarantine; `vmm_tlb_remote_self_test` exercises per-page remote translation/reuse; task probes exercise affinity/offline and AP work. | Build workflow configures 4-vCPU topology, NX-disabled 2-vCPU boot, `ZEROOS_TEST_SMP_FAILED_DISPATCH` recovery boot, full-flush and per-page TLB markers, scheduler ownership, and hot-offline; Stage 1 soak is a separate four-vCPU gate. | HOST/SOURCE/BUILD contract and ELF pass; no guest logs observed. The new deterministic startup probe addresses F1/F3 in code, but guest TLB/AP failure results, cross-CPU wake/steal and AP park/ack still need exact runtime evidence. |
| Eager per-task x87/MMX/SSE/MXCSR state and compiler boundary | `kernel/fpu.c`, `kernel/cpu.c`, `boot/ap_trampoline.S`, and `kernel/task.c` establish task-owned FXSAVE64 state; `tools/check_kernel_fp.py` checks the linked disassembly allowlist; `tests/fpu_context_test.c` exercises the state image; scheduler probes force live-state migration. | `make fpu-core-test`, `tools/test_kernel_fp_policy.py`, `make kernel-simd-check`, Stage 1 certification and the 2/4-vCPU, NX-disabled, failed-dispatch and soak guest markers. | HOST/BUILD PASS was recorded in T3; no guest state-preservation result is observed. AVX/XSAVE is intentionally out of contract. Physical CPU diversity remains open. |
| Panic/fault injection, cleanup/recovery, deterministic trace and long stress | `kernel/interrupts.c` halts on fatal architectural exceptions and contains selected Ring-3 faults; `kernel/task.c` emits scheduler panic context; `kernel/smp.c` has startup-failure recovery; scheduler probes emit the fixed trace; `kernel/scheduler_stress.c` is certification-only. | `tools/test_boot_gate_fail_closed.py`, `tools/test_boot_image_artifacts.py`, Stage 1 source/symbol cert, three repeated standard boots, 4-vCPU, NX-disabled, failed-dispatch recovery, panic-diagnostics injection, and the 10-minute soak workflow. | Gates are configured and source/host contracts are present; T3’s soak contract is host/build-tested. No current-branch guest/fault/soak log or physical-hardware fault result is available, so recovery/trace/stress acceptance is runtime-open. |

### T4 prioritized findings (recorded before implementation)

1. **F1 — P1 correctness/data-safety: frame release precedes TLB revocation.** Both `kernel/vmm.c:vmm_unmap_page` and `vmm_space_unmap_page` call `memory_page_release()` before clearing the leaf and before `invalidate_page()`/the remote acknowledgement path. The ELF loader maps pages and drops its original allocation reference immediately, so an unmap can release the last reference; another CPU may reallocate the frame while an active CPU still has a cached translation. The TLB request is synchronous, but it is initiated after the frame becomes free. No current test asserts release-after-ack or forces this reuse window. This is the highest-priority implementation candidate.
2. **F2 — P1 interrupt C-ABI gap: direction flag and stack alignment are not normalized at ISR entry.** `boot/isr.S:isr_common` calls `cpu_interrupt_gs_enter` and `interrupt_dispatch` without `cld` or dynamic stack alignment. A user can enter with DF set, and a same-privilege interrupt does not push RSP/SS; the 24-byte hardware frame plus stub, GPR, and scratch area consumes 176 bytes total, preserving the interrupted RSP alignment rather than guaranteeing the SysV 16-byte call-site alignment. `tools/test_interrupt_gs_entry.py` covers GS transitions, not DF or alignment. No runtime injection covers these conditions.
3. **F3 — P1 TLB evidence gap: page-specific remote invalidation is not exercised.** The current remote marker follows a remote `tlb_flush_all()`; local VMM checks do not prime a stale translation on another CPU and observe map replacement/unmap. Add this assertion to the F1 fix’s regression plan rather than treating the marker as full shootdown-stress evidence.
4. **F4 — P2 allocator range-hardening gap: contiguous free lacks full extent arithmetic validation.** `kernel/memory.c:page_free_contiguous` checks null/count-zero/base alignment, then releases `base + i*PAGE_SIZE` without proving the final address is nonwrapping and within the managed extent. `memory_page_release` validates each computed address, but a malformed overflowing run can wrap into low pages. Current callers are kernel-internal and normally pair allocator-returned bases/counts; no negative test establishes invalid-range non-mutation.
5. **F5 — verification blocker, not a code-pass: no guest evidence is present.** The local soak preflight stops at missing `grub-mkrescue`; no ISO/QEMU serial/debug log or physical-hardware evidence exists. All configured CI paths remain configuration, not observed results.

### T5 — Proposed first fix: retain mapped frames until TLB acknowledgement

**Status:** PLANNED — not started; no kernel/test/workflow edit has been made for T5.

**Plan (before code edits):**

- **Finding:** T4 F1 shows both direct-root and per-address-space unmap paths can release the final frame reference before synchronous shootdown completes; T4 F3 identifies the missing stale-translation regression.
- **Acceptance:** after a leaf is removed from an active page table, every CPU that could retain the translation must acknowledge the required invalidation before the mapping’s physical-frame reference is released or the frame becomes allocator-visible. Apply the invariant consistently to direct VMM unmap and per-space unmap/range/teardown paths; preserve inactive-space behavior, ownership counts, page-table reclamation, and fail-closed timeout semantics. Add a deterministic pre-scheduler 2+-CPU probe that primes a remote translation, verifies the mapped-frame reference at remote acknowledgement, releases/reuses the frame, and verifies the remote CPU sees the replacement mapping without a second invalidation.
- **Scope:** `kernel/vmm.c`, `kernel/vmm.h`, `kernel/tlb.c`, `kernel/tlb.h`, the certification-only pre-scheduler call in `kernel/kernel.c`, separate full-flush and per-page/reuse boot markers, `tools/boot_milestones.txt`, the Build and Stage 1 CI marker contracts, a focused `tools/test_vmm_tlb_release_order.py`, and the affected VMM/TLB evidence text. No general VMM rewrite or unrelated scheduler/storage changes.
- **Out of scope:** PCID/INVPCID, a new general shootdown architecture, address-space lifetime redesign, Stage 2–10 work, and claiming guest/hardware evidence without recorded results.
- **Regression-first:** first add a source/order contract plus a deterministic two-vCPU test strategy that checks the page remains referenced until invalidation acknowledgement; record its expected pre-fix failure. Avoid a timing-only race test as the sole proof.
- **Risk/mitigation:** delaying release may leak a frame if an error path returns early; keep the mapping reference owned until acknowledgement, release exactly once on success, and retain fail-closed behavior on missing acknowledgements. Review all map/unmap callers and rollback paths.
- **Rollback:** revert only the T5-scoped hunks if the regression or ownership accounting exposes an unsafe partial-unmap path; preserve the existing broad dirty worktree.
- **Verification:** targeted regression first, relevant host/source suite, forced Stage 1 ELF/certification and linked-image check, full Python tests, `git diff --check`; then an exact-revision 2/4-vCPU guest test and retained logs before calling the runtime gate passed. Local guest validation is currently blocked by missing GRUB/QEMU tools.

## Per-task plan and result log

Append entries in chronological order. Each entry must contain the plan before code edits, then the observed result.

### T0 — Baseline and acceptance inventory

**Plan (before audit work):** preserve the current dirty branch; read the binding Stage 1 checklist and architecture contracts; inventory relevant source/test/workflow files; confirm tool availability; map gaps without editing kernel behavior.<br>
**Result:** branch and existing dirty changes preserved; core contracts read; QEMU/GRUB/ISO tools absent. Acceptance mapping was completed in T1; no kernel behavior was edited during T0.

### T1 — Requirement-to-evidence trace

**Plan (before this audit task):**

- **Goal:** map each binding Stage 1 acceptance bullet and the foundational boot/CPU/memory/interrupt/timer/SMP/FPU paths to its implementation, regression test, Make/CI gate, and actual observed evidence.
- **Scope:** `boot/`, `kernel/{cpu,memory,vmm,tlb,gdt,interrupts,timer,task,scheduler,smp,apic,fpu}.c`, relevant tests/tools, Stage 1 workflow and boot milestones; read-only review.
- **Out of scope:** no kernel edits, no changes to unrelated Stage 2–10 implementation, no resetting or cleaning dirty files.
- **Risk/mitigation:** source presence can be mistaken for runtime proof; classify each status as source-backed, host-tested, configured, runtime-open, blocked or hardware-open, and cite exact paths.
- **Acceptance for this task:** every Stage 1 hardening bullet has a current evidence class, named gate and closure evidence; contradictions/gaps are recorded in the ledger below before any defect-fix task begins.

**Status:** COMPLETE — read-only evidence map recorded above; no kernel code changed during this task.

**Result:** all eight binding Stage 1 hardening bullets now map to source, host/static coverage, configured runtime gate, and missing closure evidence. The highest-priority gap found was an unwired `run_scheduler_stress_test()`; T3 now replaces it with a bounded certification-only soak gate. QEMU, boot packaging, and physical-hardware evidence remain unavailable/open.

### T2 — Make the live tracker discoverable

**Plan (before documentation edits):** add one link to this active Stage 1 closure tracker from the binding hardening checklist and the master index; retain all historical evidence text, keep the existing checkboxes evidence-based, and add no claims that local runtime tests passed. Then verify only the intended doc hunks and `git diff --check`.

**Status:** COMPLETE — the active tracker is linked from the binding hardening checklist and master index; `git diff --check` passed and no runtime claim was added.

### T3 — Activate a bounded scheduler/SMP soak gate

**Plan (before code edits):**

- **Finding/symptom:** T1 found the existing `run_scheduler_stress_test()` workload is not called, and no Stage 1 soak gate has a named duration. The eight-item binding checklist explicitly requires a recorded long-duration scheduler soak.
- **Acceptance:** a dedicated build compiles with `ZEROOS_TEST_SCHEDULER_SOAK` (which must require `ZEROOS_BOOT_CERTIFICATION`) and runs four yielding/sleeping workers for at least 60,000 PIT ticks (10 minutes) on a four-vCPU QEMU guest. Start only after the normal scheduler probes establish readiness and before hot-offline; require at least two CPUs to have run workers, minimum per-worker progress, zero invariant failures, and all workers to stop/reap within a bounded tail. Emit periodic progress plus a completion record only after assertions pass. Add a separate `make stage1-scheduler-soak` target and Stage 1 CI job with a 660-second QEMU supervisor, a 25-minute job cap, and unconditional retention of raw boot/serial/debug/QEMU logs. The new contract regression must fail against the current unwired state, then pass after the fix. Do not mark the requirement runtime-passed without observing QEMU logs.
- **Suspected cause:** stress source is compiled as regular kernel code but never integrated with boot certification; current scheduler startup probes are brief and cannot establish a soak.
- **Scope:** inspect `kernel/scheduler_stress.c`, `kernel/kernel.c`, scheduler/task/timer APIs, Makefile object/flags, `tools/boot_milestones.txt`, `tools/boot_test.sh`, Stage 1 cert, CI workflows, and relevant Python contract tests; then make the smallest coherent Stage 1-only integration.
- **Out of scope:** unrelated scheduler policy changes, production workload exposure, Stage 2–10 changes, declaring QEMU/physical hardware verified, or replacing existing gates.
- **Regression-first:** add/update a static contract that verifies certification-only invocation, bounded duration/failure reporting, required milestone, and wrapper timeout/log retention; record its pre-fix failure if feasible.
- **Risk:** a soak can cause certification boot timeouts, disturb scheduler probes, or hang on a liveness bug. Mitigate using an explicit bounded tick/deadline, an outer QEMU timeout, early progress diagnostics, a one-way certification guard, and code review of cleanup/exit conditions.
- **Rollback:** revert only the T3 hunks (never reset/revert the broad dirty worktree) if targeted build/source checks reveal unsafe coupling; leave the finding and runtime evidence open.
- **Verification:** targeted regression first, relevant host/source suite, clean forced ELF build and Stage 1 certification, linked milestone/artifact/timeout checks, `git diff --check`, and review. Local QEMU is known absent, so record configured but unobserved runtime status.

**Status:** COMPLETE (host/build integration). **Runtime status:** BLOCKED locally; the guest soak has not run.

**Observed result:** regression-first sequence was honored: the new contract initially failed because `kernel/scheduler_stress.h`/the soak API was absent, then passed after integration, including synthetic valid/invalid serial-log cases. `make -B -j2 stage1-scheduler-cert` passed (default ELF 517,464 bytes). The separate soak ELF linked at 522,168 bytes and passed Multiboot2, kernel FP policy, ordinary Stage 1 cert, and `stage1_scheduler_soak_cert.sh`. The full Python set passed 39/39; both shell scripts passed `bash -n`; `git diff --check` passed. `make stage1-scheduler-soak` stopped at its preflight because `grub-mkrescue` is absent; no ISO/QEMU/guest result exists. The Stage 1 workflow now has a 4-vCPU/660-second gate, attests its manifest on non-PR runs, and always retains logs. These are configured gates, not observed guest evidence.

### T4 — Extend the Stage 1 source/evidence map across boot and core CPU subsystems

**Plan (before the audit):**

- **Finding/symptom:** T1 mapped the eight hardening-checklist rows, but the tracker’s broader P1 inventory still had eight foundational acceptance groups without complete traceability.
- **Goal/acceptance:** read the binding boot/CPU/memory/interrupt/timer/SMP/synchronization contracts and map every P1 group to concrete code, regression coverage, Make/CI/runtime gate, observed evidence class, and unresolved failure cases. Record prioritized gaps in the tracker before choosing any code fix.
- **Scope:** `BOOT_SPEC.md`, `CPU_ARCHITECTURE.md`, `INTERRUPTS.md`, `SCHEDULER.md`, `SYNCHRONIZATION.md`, `VIRTUAL_MEMORY.md`; `boot/` and `kernel/{cpu,memory,vmm,tlb,gdt,interrupts,timer,apic,smp,sync,ksync,task,wait,scheduler}.c`; related host/source tests, boot milestones, cert tools and workflow gates.
- **Out of scope:** no kernel edits, no unrelated Stage 2–10 changes, no changes to binding checklist status based only on code presence, and no QEMU/hardware claims.
- **Method:** for each P1 bullet, record named symbols/files and exact regression/gate; classify source, host/build, configured runtime, observed runtime, blocked, and hardware evidence separately. Treat duplicate/implicit tests as gaps until their assertions are verified.
- **Risk/mitigation:** broad source inspection can miss a missing CI/runtime assertion; cross-check contracts against code, the test-script inventory, Make targets, boot milestones and both workflows; state unknowns explicitly.
- **Deliverable:** update the P1 traceability map and audit checkboxes only where the audit is complete, record prioritized findings, and place a scoped regression-first T5 plan in the tracker before any implementation.

**Status:** COMPLETE — read-only evidence map and prioritized findings recorded; no kernel behavior was changed.

**Observed result:** all eight P1 groups now map source, named regressions, Make/CI and runtime gates, evidence class, and remaining gaps. The audit found the VMM mapping reference is dropped before synchronous TLB invalidation, identified missing ISR C-ABI normalization tests (DF and same-ring stack alignment), and found the remote TLB marker only proves a full flush rather than stale per-page translation revocation. The contiguous-free extent check is also recorded as a defensive range gap. The first proposed implementation task is T5, scoped to retain mapped frames until invalidation acknowledgement and add a deterministic regression; it has not started.

**T4 verification:** all 39 `tools/test_*.py` scripts passed; both scheduler-soak shell scripts passed `bash -n`; `git diff --check` passed. These are host/source and whitespace results, not guest execution. The last observed Stage 1 ELF/cert results remain those recorded under T3. Local `make stage1-scheduler-soak` remains blocked at its missing-`grub-mkrescue` preflight; no ISO, QEMU log, guest result, or physical-hardware evidence exists.

### T5 — Retain mapped frames through TLB acknowledgement and prove per-page remote revocation

**Status:** COMPLETE — host/source/build implementation is in the worktree; QEMU runtime and hardware closure remain OPEN/BLOCKED.

**Plan (before code edits):**

- **Finding/symptom:** T4 F1 found `vmm_unmap_page()` and `vmm_space_unmap_page()` release the leaf's owned frame before PTE removal and synchronous shootdown. T4 F3 found that the current remote TLB marker exercises only `tlb_flush_all()`, not a primed stale per-page translation or reuse.
- **Acceptance:** for direct-root and active per-space unmap, clear the PTE, complete local invalidation and every required remote acknowledgement, and only then release the mapping reference. If acknowledgement cannot complete, remain fail-closed and never make the frame allocator-visible. Reclaim empty page-table pages only after their parent entries are removed and the required full-flush acknowledgement completes. Cover roots active on any CPU, not just the calling CPU. Add a pre-scheduler 2+-CPU boot probe that (a) primes a remote translation, (b) verifies the mapped-frame reference still exists at remote invalidation acknowledgement, (c) releases/reuses the frame, and (d) confirms a remote access follows a different replacement mapping without a second invalidation masking a stale entry. Preserve the existing full-flush check but give its marker an exact name; emit a separate per-page/reuse marker only after the new assertions pass.
- **Scope:** `kernel/vmm.c`, `kernel/vmm.h`, `kernel/tlb.c`, `kernel/tlb.h`, the smallest certification-only boot call in `kernel/kernel.c`, `tools/boot_milestones.txt`, the Build workflow’s 4-vCPU assertion and Stage 1 cert contract, a focused `tools/test_vmm_tlb_release_order.py`, plus the affected Stage 1 VMM/TLB evidence text. No general page-table rewrite.
- **Out of scope:** PCID/INVPCID, a new global shootdown architecture, unrelated scheduler/storage changes, weakening timeout behavior, and claiming guest/hardware evidence without a recorded run.
- **Regression-first:** add a source-order/contract regression that requires release-after-invalidation in both unmap paths and the remote retention/stale-translation probe. Run it against the current source and record the expected failure before editing kernel behavior. The guest probe is deterministic and pre-scheduler; do not use timing or a source marker as the only runtime assertion.
- **Risk/mitigation:** the AP must remain on the kernel CR3 with interrupts enabled until the probe finishes; place it after AP startup/recovery checks and before scheduler publication. The TLB handler must always acknowledge a recognized request even when a test assertion fails, while returning a failure to the caller; the VMM remains fail-closed on missing acknowledgements. Avoid allocator-lock inversion and release every test-owned page exactly once.
- **Rollback:** revert only T5-scoped edits if targeted checks expose unsafe PTE/table or refcount behavior; preserve all existing user changes and the broad dirty worktree.
- **Verification:** targeted test before/after; run VMM/TLB and Stage 1 source contracts, forced certification ELF/link/FP checks, all Python tests, and `git diff --check`; inspect disassembly. Attempt boot/2-vCPU/4-vCPU/QEMU and soak only if tools are available. Record runtime as blocked/open if no guest actually runs.

**Regression-first baseline:** added `tools/test_vmm_tlb_release_order.py` before kernel edits and ran it against the audited source. It failed as expected (9 tests): direct release ordering, address-space teardown ordering, missing fail-closed release helper, local-only active-root checks, missing remote retention/probe APIs, absent per-page runtime probe/marker, and missing CI invocation. This confirms the regression detects the recorded T4 gaps.

**Implementation and observed host/build result:** TLB requests distinguish per-page invalidate, full flush, and certification-only remote probe operations; the remote handler checks the retained frame reference before acknowledging, and send/timeout/assertion failures propagate to fail-closed callers. Direct and per-space unmap clear the leaf and wait for local invalidation plus remote acknowledgements before releasing the owned frame; empty private page-table levels are unlinked and full-flush-acknowledged before reclamation. Space destroy rejects any root active on any CPU, preflights mapped-frame references/count, detaches the private subtree, and then releases leaves/tables. Kernel-root VMM mutations cover shared kernel/identity/MMIO subtrees across all online CPUs as well as roots active remotely. The certification-only pre-scheduler probe primes a remote mapping, records ref retention at invalidation acknowledgement, releases and reuses the frame, and checks that remote read sees the replacement without a second invalidation; the existing full-flush marker remains distinct and universal, while the per-page marker is checked by the Build four-vCPU/NX-disabled runtime gates and the Stage 1 certification contract (not required by the shared production boot milestones). The initial 9-test regression baseline failed as expected; the expanded focused test now passes 13/13, including probe isolation, missing-ack fail-closed, no-masking-invalidation, and frame-accounting coverage. The Stage 1 source contract passes (20 markers, 14 symbols); `bash -n`, Python compilation, `git diff --check`, `make fpu-core-test`, and `bash tools/stage1_scheduler_cert.sh build` pass. A plain `make -B -j2 elf` produced a 517,464-byte production ELF passing Multiboot2 and FP checks with the certification probe symbol absent. `make -j2 stage1-scheduler-cert` rebuilt a 522,088-byte certification ELF with the TLB/VMM probe symbols present, passed Multiboot2 and FP checks, and passed the linked Stage 1 cert. These are host/source/build results only. No guest/physical-hardware result exists; local QEMU/GRUB tooling remains unavailable. T5 host/build integration is complete, but Stage 1 runtime/hardware closure remains open.

### T6 — Preflight and atomically release contiguous physical extents

**Status:** HOST/BUILD COMPLETE — atomic contiguous-release implementation and regressions pass; guest/runtime and hardware closure remain OPEN/BLOCKED.

**Plan (before code edits):**

- **Finding/symptom:** T4 F4 found `page_free_contiguous()` calculates `base + i * PAGE_SIZE` and releases pages independently without proving the complete extent is aligned, non-wrapping, within managed RAM, usable, allocated, and consistently referenced. A malformed or partially stale run can wrap or partially mutate allocator state.
- **Acceptance:** reject null/unaligned/zero/oversized/overflowing/out-of-managed extents before touching allocator state; under one `memory_lock` transaction, preflight every page for usable/allocated/nonzero-reference ownership before decrementing any reference. An invalid middle page must leave all other pages and free-page accounting unchanged. Valid one- and multi-page releases must preserve reference semantics and summary bitmaps. Add a boot self-test and focused host/source regression with exact invalid-range/non-mutation checks.
- **Scope:** `kernel/memory.c`, the narrowest `kernel/kernel.c` allocator self-test extension, `tools/test_memory_contiguous_free.py`, Build CI invocation, and Stage 1 allocator evidence text. No allocator search-policy or memory-map redesign.
- **Out of scope:** changing allocator callers/count conventions, adding a new allocator, altering reserved/usable map policy, and unrelated storage cleanup.
- **Regression-first:** add a test that asserts full-range arithmetic and all-page preflight occur before the first mutation, plus a boot probe that deliberately invalidates one member of a test run and confirms `page_free_contiguous()` cannot partially free the remaining members. Record the expected pre-fix failure before changing `memory.c`.
- **Risk/mitigation:** the existing API returns `void`, so invalid release remains a safe no-op; validate under the existing lock, update each affected summary word once, and clean the deliberately malformed test run page-by-page. Avoid calling `memory_page_release()` while holding its lock.
- **Rollback:** revert only T6-scoped hunks if valid callers or allocator accounting regress; do not reset the worktree.
- **Verification:** targeted failing/passing regression, forced ELF and allocator boot-marker contract, full Python suite, relevant `make check` prerequisites where feasible, and `git diff --check`. No guest/hardware claim without observed evidence.

**Implementation and observed host/build result:** `page_free_contiguous()` validates alignment, arithmetic overflow, and the complete managed extent before locking; under one allocator-lock transaction it preflights every frame's usable/allocated/nonzero-reference state before changing references or summary bitmaps. The certification boot probe covers an invalid middle frame without partial release, a valid multi-page release, and the single-page case. `python3 tools/test_memory_contiguous_free.py` passes 7/7; `make memory-core-test` prints `memory_contiguous_free_test: PASS`. The current full Python suite passes 41/41, and `make stage1-scheduler-cert` passes the allocator host test, FP policy, Multiboot2 validation, and linked Stage 1 certification. These are host/source/build results only. QEMU/GRUB tools are absent in this environment; guest/runtime and physical-hardware evidence remain OPEN/BLOCKED.

### T7 — Normalize ISR C-entry DF and stack alignment

**Status:** HOST/BUILD COMPLETE — DF, SysV alignment, return-state, and Ring-3 IRET probes are implemented and pass host/build checks; guest/runtime and hardware closure remain OPEN/BLOCKED.

**Plan (before code edits):**

- **Finding/symptom:** T4 F2 found `isr_common` calls C with the interrupted stack alignment unchanged and without clearing DF. Same-ring interrupts preserve arbitrary interrupted RSP alignment; ring-3 code may enter with DF set. The existing GS test does not cover either C-ABI invariant.
- **Acceptance:** clear DF before the first C call while preserving the original RFLAGS in the hardware frame for `iretq`; dynamically align the call stack to the x86-64 SysV 16-byte pre-call boundary at every C call in `isr_common`, including handoff and GS restore paths; retain the exact interrupt-frame layout and original register/stack restoration. Add a boot self-test that triggers a DPL0 software interrupt with DF set from both RSP mod-16 alignments, confirms C observes DF clear, and confirms `iretq` restores DF before the test helper clears it for C. Add source/assembly regressions that validate every call site and the fixed frame offsets.
- **Scope:** `boot/isr.S`, `kernel/interrupts.c`, `kernel/interrupts.h`, the minimal certification call/marker in `kernel/kernel.c`, `tools/test_interrupt_gs_entry.py` (or a dedicated ISR ABI test if separation is cleaner), `tools/boot_milestones.txt`, Stage 1 cert/Build CI contracts, and interrupt-architecture evidence text.
- **Out of scope:** GS ownership redesign, NMI/SWAPGS-window redesign, changing interrupt-frame semantics, and unrelated entry/exit optimizations.
- **Regression-first:** extend the ISR source contract before the assembly fix to fail on missing `cld`, missing alignment at any C call, and absent DF/alignment injection. Run and record that expected failure first.
- **Risk/mitigation:** dynamic alignment must not overwrite the preserved frame/scratch slot; keep its original pointer in a callee-saved register, restore the actual target frame before `iretq`, and preserve interrupted flags only in the hardware frame. Exercise both 0- and 8-mod-16 same-ring entry cases, then inspect assembled disassembly.
- **Rollback:** revert only T7-scoped edits if context/GS restoration or interrupt-frame ownership checks regress; preserve all other changes.
- **Verification:** targeted regression, ISR assembly/disassembly, forced cert ELF, Stage 1 and all Python contracts, shell/image checks, and exact guest DF/alignment self-test if QEMU is available. Keep physical-hardware evidence open.

**Implementation and observed host/build result:** `isr_common` retains the original interrupt-frame pointer, clears DF before each C call, aligns the entry stack and both post-handoff target-stack call paths, then restores the exact target frame for `iretq`. The DPL0 no-error (`0x5f`) and #GP (13, hardware error code) probes inject CF/DF at both same-ring interrupted RSP mod-16 values and check the saved frame, C-call DF/alignment, and returned CF/IF/DF. The generated Ring-3 init code performs `sys_write` with CF/DF set while IF remains set, checks all three flags after `iretq`, exits with status `0x100` on failure, clears DF on success, and only then emits its marker; the kernel identifies the init thread and checks its first syscall's saved frame plus the three measured common-path C-call sites, while the linked disassembly gate checks all four ISR C calls including the optional scheduler handoff. An isolated host invocation confirmed the generated init code is 1,838 bytes, below its 3,840-byte page budget. `python3 tools/test_interrupt_gs_entry.py` passes 15/15, all `tools/test_*.py` pass 41/41, `make -B -j2 elf` passes FP/Multiboot2 checks, and `make stage1-scheduler-cert` passes its host tests, FP/Multiboot2 checks, and linked ISR disassembly gate. These are source/host/build results only. `qemu-system-x86_64`, `grub-mkrescue`, `grub-file`, `grub-mkimage`, `xorriso`, and `nasm` are absent here, so guest/runtime and physical-hardware evidence remain OPEN/BLOCKED; Stage 1 is not declared closed.

This is a work tracker, not a certification. A stage closure declaration requires the P4/P5 evidence above; configured CI or a green host suite alone is insufficient.
