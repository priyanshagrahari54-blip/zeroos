# ZEROOS — CONSOLIDATED REQUIREMENTS DOCUMENT

Version: 1.0 | Status: Binding engineering requirements (synthesis)
Author role: Senior Feature Developer — derived from a full read of the ZEROOS master document set
Date: 2026-12-18
Base: branch `arena/60b81923-zeroos` @ `668b82b` ("fix(storage): verify GPT disk identity consistency")

> **Purpose.** This document consolidates the binding requirements scattered across the
> ZEROOS master set (`PRD.md`, `ZEROOS_FULL_REQUIREMENTS_225_PLUS_QA.md`,
> `ZEROOS_MICRO_REQUIREMENTS_FROM_START.md`, `ARCHITECTURE.md`, `TECHSPEC.md`,
> `ZEROOS_MASTER_BLUEPRINT.md`, stage 0–10 contracts, subsystem specs and the gap-closure
> inventory) into a single, ID-tracked, status-annotated requirements baseline that a
> feature developer can execute against.
>
> **It does not replace the canonical sources.** Hierarchy is unchanged
> (`MASTER_INDEX.md` § source-of-truth hierarchy). Where this document and a canonical
> source disagree, the canonical source and the current code/CI evidence win; report the
> discrepancy instead of silently reconciling it.

---

## 0. HOW TO READ THIS DOCUMENT

### 0.1 Evidence rules (from `RULES.md`, `AGENTS.md`, FULL-REQ §0)

1. ZEROOS is a real native x86-64 OS — not a Linux skin, simulator, mockup or toy.
2. A requirement is closed only by executable evidence, never by documentation.
3. Evidence classes are distinct and never substitutable:
   **host test < QEMU/virtual multi-vCPU < physical hardware**.
4. Detection ≠ operational support. Stub/contract/mock ≠ feature. Compile ≠ works.
5. Every milestone follows: `AUDIT → DESIGN → IMPLEMENT → TEST → STRESS → MEASURE → DOCUMENT → INTEGRATE`.
6. No checkbox is ticked without: commit SHA, exact command, execution class, expected vs
   observed result, failure/recovery result, and resource measurements where applicable.
7. Advanced-first: stages are **dependency gates**, not maturity levels. No throwaway
   "basic version" that must later be rewritten.

### 0.2 Status vocabulary (aligned with `COMPLETION_MATRIX.md` ladder)

| Status | Meaning |
|---|---|
| `SPEC-ONLY` | Requirement exists in docs; no source in tree |
| `FOUNDATION` | Source exists but **not linked into the kernel** (host-only logic is not the running OS) |
| `PARTIAL` | Contract defined and partially implemented; explicit gaps remain |
| `IMPLEMENTED` | Implementation exists and is linked/invoked but lacks full test/evidence coverage |
| `INTEGRATED` | Wired into the real path (boot/syscall/packet/UI) with tests |
| `TESTED` | Host/unit/integration evidence exists for the defined scope |
| `QEMU_CERTIFIED` | Guest boot/CI evidence exists (3/3 boots × required milestones) |
| `G560_VALIDATED` | Recorded physical-machine result under `docs/ZEROOS_MASTER/hardware/` — **never awarded by tooling** |

### 0.3 Priority scale

| Priority | Meaning |
|---|---|
| **P0** | Blocks boot, data integrity, release or a hard product promise |
| **P1** | Blocks a stage exit gate or daily-driver usability |
| **P2** | Required for the full product vision; sequenced after P0/P1 |
| **P3** | Enhancement / measured-optimization work |

---

## 1. PRODUCT BASELINE

### 1.1 Definition (FULL-REQ §28)

ZEROOS is a real native x86-64, low-overhead, secure, recoverable, modern desktop OS
designed as a daily driver, with original UI, efficient graphics/media, Windows and
Android compatibility, modern gaming capability, and a permission-brokered deeply
integrated ZERO AI — where **every production claim must be backed by executable evidence**.

### 1.2 Core goals

| ID | Goal | Source |
|---|---|---|
| G-01 | Real, reproducible OS: deterministic build/test, machine-verifiable milestones, explicit hardware assumptions | PRD G1 |
| G-02 | Low-overhead platform: `installed ≠ loaded ≠ running ≠ active`; lifecycle states, wake conditions, budgets, recovery; near-zero *unnecessary* idle overhead (literal zero impossible) | PRD G2 |
| G-03 | Fast interaction: foreground priority, warm state for hot components, demand-loaded heavy engines, measured latency on defined hardware | PRD G3 |
| G-04 | Long-lived architecture: versioned public interfaces, isolated hardware-dependent code, staged updates with rollback, independently testable subsystems | PRD G4 |

### 1.3 Explicit non-goals / out of scope

- Universal hardware support claims without tests (PRD §11).
- Literal "zero CPU/RAM/latency" guarantees (RULE R7, FULL-REQ Q6).
- Every Windows/Android application guaranteed (PRD §11).
- Shipping a copied macOS/Windows/ChromeOS UI — original visual identity required (RULE R16).
- Mandatory AI for normal operation; **Forge AI is a separate project and must never become a ZEROOS dependency** (FULL-REQ Q9/Q134).
- **Controller/gamepad support — explicitly out of scope** unless separately re-authorized (FULL-REQ Q110, master prompt #17).
- Proprietary codec/Dolby claims without actual licenses (TECHSPEC §13).

### 1.4 Target users and modes

Users: everyday desktop, developers/builders, students/educators, power users/gamers,
hardware experimenters, AI-assisted OS developers (PRD §3).
Modes: Standard, Developer, Performance/Gaming, Study, Recovery (PRD §4).

### 1.5 Reference hardware envelope

Lenovo G560-class: 1st-gen Core i3/i5, HM55, DDR3 up to 8 GB, 1366×768 15.6",
5400-RPM SATA HDD, Intel iGPU / optional NVIDIA dGPU, 10/100 or GbE, 802.11b/g/n,
BT, USB 2.0, HDMI/VGA (`ZEROOS_LENOVO_G560_REFERENCE_PROFILE.md` §1).
Engineering targets (not measured claims): idle working set 100–180 MB; normal desktop
150–250 MB; ZERO UI private set ≤50 MB; unchanged desktop software frame generation 0/s;
inactive heavy runtimes not resident.

---

## 2. CURRENT REALITY SNAPSHOT (as of this synthesis)

### 2.1 Verified release state

- Latest verified main at last evidence: `c8539cb` (docs) over code-bearing `a90f875`;
  Build **#2215** and Stage 1 **#636** passed: QEMU **3/3 boots × 122/122 milestones**,
  SMP/NX-off/failed-IPI/scheduler diagnostics, AHCI/NVMe two-boot persistence,
  production ISO + desktop/network smoke, stable-alias byte comparison.
- Stable ISO: `zeroos.iso` = `zeroos-c8539cb…`, **12,392,448 bytes**, SHA-256
  `7441b018389f14237a32e6b86574e1cc9066a70570bb8834509d23f99ce0497b`.
- Artifact type: **legacy BIOS GRUB/El Torito live ISO — not an installer, not physical certification.**
- Evidence: `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`, `VALIDATION.md`, `MASTER_INDEX.md` (2026-12-09).

### 2.2 Evidence-weighted stage estimates (snapshot: 2026-12-18)

Estimates are engineering judgments, not CI metrics. Stage 2 and overall
reflect the 2026-12-18 evidence update; the other stage values are carried
from the preceding evidence snapshot and are not recomputed by documentation
changes. Stage 0 is not separately scored.

| Stage | Focus | Est. |
|---|---|---:|
| 0 | Reproducible engineering | Not separately scored |
| 1 | Boot/kernel/scheduler/SMP | 92% |
| 2 | Processes/userspace/IPC | 90% |
| 3 | Storage/filesystem | 48% |
| 4 | Drivers/network/power | 43% |
| 5 | Desktop/UI | 44% |
| 6 | Security/update/recovery | 22% |
| 7 | GPU/media/browser/apps | 15% |
| 8 | Windows/Android/gaming | 13% |
| 9 | ZERO AI/ecosystem/performance | 16% |
| 10 | Hardware/release certification | 10% |
| **Overall** | | **~44%** |

### 2.3 Code scale (this checkout)

| Tree | Approx. size | Notes |
|---|---:|---|
| `kernel/` + `boot/` | ~39.2k LOC (C/asm/h) | storage stack in `kernel/storage/` |
| `userspace/` | ~32.0k LOC | 54 desktop modules, session, compat, storage probe |
| `tools/` + `tests/` | ~9.7k LOC | ~40 Python source-contract regressions, stage cert scripts |
| Docs | 60+ files, ~27k lines | `docs/ZEROOS_MASTER/` |

### 2.4 Open release/certification gates (never closed by docs)

1. Main branch protection + required Build/Stage-1 status checks (reported `protected=false`).
2. 600-second / four-vCPU scheduler soak.
3. Physical Lenovo G560 boot + SATA/NVMe/NIC/USB/graphics matrix.
4. Physical interrupted-write / power-loss recovery.
5. Clean ACPI S5 shutdown.
6. Standalone disk installer + recovery media (none exists; live ISO only).
7. Physical desktop input/display certification.
8. Stage 2 bounded pipe semantics (open PR #6 review: partial-write exact count, EAGAIN,
   ETIMEDOUT, wakeup/close, concurrent integrity).
9. Later: browser engine, media/GPU path, compatibility runtimes, ZERO AI backends.

---

## 3. CROSS-CUTTING REQUIREMENTS (apply to EVERY subsystem)

These are mandatory for every feature regardless of stage. Sources: `RULES.md` R1–R36,
`AGENTS.md`, MASTER_CONTRACT §1, FULL-REQ §26, MICRO-REQ §0.

### 3.1 Engineering contract per subsystem (NFR-X-01…)

| ID | Req | Pri | Status |
|---|---|---|---|
| NFR-X-01 | Define purpose/scope, architecture + dependency boundaries, public API/ABI with versioning | P0 | PARTIAL — enforced by review, not yet by tooling for all modules |
| NFR-X-02 | Define data-structure ownership, object/resource lifetime, destruction rules | P0 | TESTED (kernel storage/process paths); audit remaining drivers |
| NFR-X-03 | Define concurrency model + lock ordering (documented, never inverted; no lock held across context switch) | P0 | TESTED — normative order in `SYNCHRONIZATION.md` (`wait_queue → task_lock → memory_lock`; `thread_lock → process_lock`) |
| NFR-X-04 | Define interrupt/execution-context rules (IRQ handlers minimal, frame ownership explicit) | P0 | QEMU_CERTIFIED |
| NFR-X-05 | Define memory/DMA ownership, mapping, allocation, reclamation; every allocation has owner+reason+bound | P0 | PARTIAL — IOMMU absent (see §6.4) |
| NFR-X-06 | Declare CPU/RAM/I/O/GPU/network budget + activation/dormant/wakeup/throttle/suspend policy | P1 | PARTIAL — governor exists; per-feature budgets not universal |
| NFR-X-07 | Define failure modes, containment boundary, timeout/cancellation/backpressure, recovery/rollback | P0 | PARTIAL — strong in block/VFS/update; weaker in drivers/net |
| NFR-X-08 | Define security + permission model; **fail-closed** on any undecidable privileged decision | P0 | PARTIAL |
| NFR-X-09 | Define observability: metrics, tracing, structured diagnostics with retention policy | P1 | PARTIAL — boot milestones + counters; full event trace pending |
| NFR-X-10 | Provide unit/integration/negative/concurrency/fault/stress/soak tests + measured performance | P0 | PARTIAL — host tests broad; soak/fault coverage uneven |
| NFR-X-11 | Event-driven over polling; no unbounded queues; no silent resource escalation (R5/R20/R27) | P0 | TESTED where enforced; audit new code |
| NFR-X-12 | Docs update in the same change set as any invariant/ABI change (R26) | P0 | PROCESS — four-document sync rule |
| NFR-X-13 | Small reviewable changes; large refactors need design note + migration plan (R25) | P1 | PROCESS |

### 3.2 Evidence & acceptance model

| ID | Req | Pri | Status |
|---|---|---|---|
| NFR-E-01 | Production gate = implementation + API/ABI + lifecycle + security boundary + resource policy + failure isolation + recovery + diagnostics + negative/stress tests + CI + QEMU/hardware + docs (PRD §13) | P0 | BINDING |
| NFR-E-02 | Release-gate truth table honored: e.g. "Wi-Fi supported" needs real-adapter test; "Windows support" needs actual workload matrix; "low idle overhead" needs measured idle benchmark (FULL-REQ §44) | P0 | BINDING |
| NFR-E-03 | Benchmarks record hardware, build SHA, command, workload, observed result, failure criteria; multipliers (1.2×/2×/2–4×) are hypotheses until measured | P0 | BINDING |
| NFR-E-04 | Unsupported/untested features stay explicitly labelled; detection must never be indexed as support (`HARDWARE.md`) | P0 | QEMU_CERTIFIED process |
| NFR-E-05 | CI fail-closed: kernel change that breaks QEMU boot blocks merging; unexpected QEMU exit fails the gate; stale logs rejected | P0 | QEMU_CERTIFIED (`tools/boot_test.sh`, fail-closed regressions) |

---

## 4. FUNCTIONAL REQUIREMENTS — KERNEL & BOOT (Stage 0–1)

### 4.1 Boot / firmware

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-BOOT-01 | GRUB/Multiboot2 handoff; validate magic, info pointer, size/structure bounds before consumption | P0 | QEMU_CERTIFIED |
| FR-BOOT-02 | Deterministic milestones B0–B10 (boot header → 32-bit entry → bootstrap PTs → long mode → kernel entry → phys mem → GDT/TSS → VMM → IDT/timer → scheduler → userspace init), each emitting a serial marker; failure identifies last completed milestone | P0 | QEMU_CERTIFIED — 122/122 required milestones per boot in CI |
| FR-BOOT-03 | Defensive memory-map parse; reserve kernel/boot modules/bootloader structs/framebuffer/firmware-reserved regions; reject overlapping/invalid regions | P0 | QEMU_CERTIFIED |
| FR-BOOT-04 | Multiboot2 info block accepted within 1 GiB identity map, 16 MiB size cap, reservation clipped to 512 MiB allocator window | P0 | QEMU_CERTIFIED (PR #40) |
| FR-BOOT-05 | Early serial/debug output + panic path before risky operations; bootstrap stack guard verified | P0 | QEMU_CERTIFIED |
| FR-BOOT-06 | Boot continues without optional hardware (degraded serial console path, framebuffer absence non-fatal) | P0 | QEMU_CERTIFIED |
| FR-BOOT-07 | *(future)* UEFI-native loading, measured/secure boot, richer firmware discovery | P2 | SPEC-ONLY (`BOOT_SPEC.md`) |

### 4.2 Physical / virtual memory

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-MEM-01 | Page allocator over firmware-reported usable frames only; never free reserved pages; double-free/invalid-free/alignment/out-of-range rejected; bitmap corruption detected | P0 | QEMU_CERTIFIED (first 512 MiB bound reported explicitly) |
| FR-MEM-02 | Refcounted shared pages: retain/release; free only at zero; underflow/overflow guarded; debug allocation-site tracking | P0 | IMPLEMENTED (`memory.c`) |
| FR-MEM-03 | Four-level x86-64 paging; map/unmap with explicit permissions; W^X enforced (reject writable+executable leaf maps); NX bit only when CPUID proves support | P0 | QEMU_CERTIFIED |
| FR-MEM-04 | Huge-page (2 MiB) mapping with safe split to 4 KiB preserving permissions; CR3 reload across size transitions; empty PT/PD/PDPT reclamation | P0 | QEMU_CERTIFIED |
| FR-MEM-05 | Per-process address spaces; reject destruction of active root; user-range validation walks the space's own tables; mapped-page ceiling quota + teardown cross-check | P0 | QEMU_CERTIFIED |
| FR-MEM-06 | Page-fault classification: lazy alloc / COW / mapped file / stack growth / invalid; invalid user fault terminates process, kernel fault panics with diagnostics | P1 | PARTIAL — bounded user-stack demand growth implemented; general demand paging, COW and mapped-file fault resolution remain open |
| FR-MEM-07 | SMP TLB shootdown request/ack with failing-AP removal from target mask | P0 | QEMU_CERTIFIED (SMP4 gate) |
| FR-MEM-08 | Mature path: reclaim, MGLRU-class policy (benchmark-gated), ASLR, PCID, guard pages around critical stacks, bounded swap/pressure policy | P2 | SPEC-ONLY / PARTIAL |
| FR-MEM-09 | Allocator evolution: bootstrap bitmap → scalable → per-CPU caches → slab/object → reclaim | P2 | PARTIAL — bitmap+refcount done; per-CPU/slab pending |

### 4.3 CPU / interrupts / timers / GDT-TSS

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-CPU-01 | CPUID discovery (vendor/family/model, addr widths, SSE2 baseline, NX/APIC/x2APIC/TSC/PCID/SMEP/SMAP/XSAVE/RDRAND bits, TSC freq) before use of any optional facility | P0 | QEMU_CERTIFIED |
| FR-CPU-02 | SSE2/FPU baseline enabled (CR0/CR4 policy); extended XSAVE/AVX gated on future per-thread FPU ownership policy | P0 | QEMU_CERTIFIED (`kernel-simd-check`) |
| FR-INT-01 | 256-gate IDT; normalized ISR entry (error-code normalization, full GPR save/restore, IRETQ); IST stacks for double-fault/NMI/MCE/page-fault/GP | P0 | QEMU_CERTIFIED |
| FR-INT-02 | Exception diagnostics: vector, name, error code, RIP, validated return-frame metadata, CR2 decode; halt with panic state | P0 | QEMU_CERTIFIED (fault-build panic diagnostic gate) |
| FR-INT-03 | Ring-3 containable faults retire the owning thread deterministically; malformed frame / missing owner / double fault / NMI / MCE remain fatal | P0 | QEMU_CERTIFIED |
| FR-INT-04 | Frame-ownership invariant: RUNNING task never owns a resumable frame; consumed frames retired exactly once; stale frame references rejected fatally | P0 | QEMU_CERTIFIED (GS entry/return hardening, PR #37/#42 lineage) |
| FR-INT-05 | IRQ path separate from device work; PIC validated fallback; APIC/IOAPIC owns validated timer route + IPI | P0 | QEMU_CERTIFIED |
| FR-INT-06 | GDT runtime selectors (0x08/0x10/0x1b/0x23) + TSS with RSP0 per handoff and 5 IST pages; scheduler publishes kernel-stack top before every handoff | P0 | QEMU_CERTIFIED |
| FR-TMR-01 | Monotonic tick clock (10 ms granularity currently); wall-clock separate (no RTC yet — known gap) | P1 | PARTIAL |
| FR-TMR-02 | Timer ownership/cancellation: expired timer never runs after cancellation; bounded timer memory; wrap/large-duration arithmetic tested | P0 | TESTED |
| FR-TMR-03 | Tickless idle / high-resolution timers | P2 | SPEC-ONLY |

### 4.4 Scheduler / task / SMP

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-SCH-01 | Explicit states UNUSED/RUNNABLE/RUNNING/BLOCKED/ZOMBIE with validated transitions; `task_validate_table()` on create/dispatch/tick | P0 | QEMU_CERTIFIED |
| FR-SCH-02 | Single `context_switch_ex(old_sp, new_sp, new_frame)` handoff; cooperative + interrupt-frame forms both legal for every entry; callee-saved RBX/RBP/R12–R15 preserved | P0 | QEMU_CERTIFIED + register sentinel stress required |
| FR-SCH-03 | Per-CPU current-task slot + one intrusive runqueue per online CPU; lock order `task_lock → runqueue_lock`; no scheduler lock held across architectural handoff | P0 | QEMU_CERTIFIED |
| FR-SCH-04 | Permanent idle task (slot 1); bootstrap slot-0 special pre-scheduler context | P0 | QEMU_CERTIFIED |
| FR-SCH-05 | Deterministic scheduler certification trace (ordered checkpoints) + fault-build panic context dump with task-table invariant report | P0 | QEMU_CERTIFIED (Stage 1 cert contract, PR #71) |
| FR-SCH-06 | Stress matrix: repeated yield, timer preemption, mixed, sleep/wake/timeout races, wait races, exit-during-scheduling, idle transitions, zombie reap, SMP ownership/offline, callee-saved registers | P0 | PARTIAL — QEMU gates green; **600 s/four-vCPU soak still open** |
| FR-SCH-07 | Affinity revalidated under `task_lock` against the *actual owner* CPU; offline-mask filtering; remote setter uses owner CPU not caller CPU | P0 | QEMU_CERTIFIED (PR #30 lineage) |
| FR-SCH-08 | Mature policy: EEVDF-class fairness/eligibility, priority classes, real-time/deadline hooks, load balancing, tickless, latency tracing | P2 | SPEC-ONLY (concepts required by FULL-REQ Q17) |
| FR-SMP-01 | MADT-bounded AP discovery; AP trampoline; per-CPU GS/GDT/TSS/IDT; INIT/SIPI with generation-tagged handshake, one bounded retry, BSP-only recovery; never fabricate online CPUs | P0 | QEMU_CERTIFIED (4/4 CPU-online gate) |
| FR-SMP-02 | AP idle/interrupt dispatch never borrows BSP scheduler context; inter-processor TLB shootdown plumbing | P0 | QEMU_CERTIFIED |
| FR-SMP-03 | CPU hot-offline without deadlock; task ownership never duplicated across CPUs; uneven-load + shutdown/restart stress | P1 | PARTIAL |
| FR-SMP-04 | Per-CPU scheduler queues, AP device-IRQ ownership, FPU state policy, lock-contention instrumentation, multi-vCPU hardware certification | P1 | PARTIAL / open gates |

### 4.5 Process / thread / lifecycle

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-PRC-01 | Process = resource container (PID, parent/child, address-space root, lifecycle, thread membership, ceilings, exit status); thread = execution context (TID, entry, scheduler-task association) | P0 | QEMU_CERTIFIED |
| FR-PRC-02 | Generation-tagged 64-bit PID/TID handles (slot+1 low bits, generation high); never wrap — slot permanently retired at generation max | P0 | QEMU_CERTIFIED |
| FR-PRC-03 | Pointer provenance: all public APIs receiving `struct process *`/`thread *` validate aligned table entry before dereference (20+ APIs) | P0 | QEMU_CERTIFIED (PR #33 lineage) |
| FR-PRC-04 | Bounded child/sibling walks with pointer/PID/generation/owner checks + `child_count` consistency; preflight unlink before destructive teardown | P0 | QEMU_CERTIFIED (PR #54 lineage) |
| FR-PRC-05 | Exclusive zombie-reap claim across syscall wait and all kernel-owned userspace/session/storage teardown paths; exactly-once reap | P0 | QEMU_CERTIFIED (PR #54) |
| FR-PRC-06 | Atomic user-copy: range validation + translation + copy under `process_lock` (TOCTOU closed) for syscall and exec paths | P0 | QEMU_CERTIFIED (PR #35) |
| FR-PRC-07 | Exit path: running → exit → zombie/resource handoff → reaped; failure rollback for exec/ELF/stack/thread creation; exact address-space + slot accounting | P0 | PARTIAL — rollback/fault-injection coverage incomplete |
| FR-PRC-08 | `installed ≠ loaded ≠ running ≠ active` lifecycle vocabulary enforced for processes/services | P1 | BINDING (PRD G2) |

---

## 5. FUNCTIONAL REQUIREMENTS — USERSPACE (Stage 2)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-USP-01 | Ring-3 with isolated per-process PML4; user mappings only in PML4 slot 254 (`0x00007f0000000000` bootstrap layout); kernel shared via slot 0 | P0 | QEMU_CERTIFIED |
| FR-USP-02 | `zeroos_user_enter()` IRET frame; user stack never reused as kernel stack; TSS.RSP0 = owning task's kernel stack | P0 | QEMU_CERTIFIED |
| FR-USP-03 | Syscall ABI v1 via `int 0x80` (vector 128, DPL3): RAX=ID/result, RDI/RSI/RDX/R10/R8/R9 args, negative `-ZEROOS_E*` errors; all other gates DPL0 | P0 | QEMU_CERTIFIED |
| FR-USP-04 | `ABI_INFO` (ID 0) returns versioned descriptor (ABI version, struct size, feature bitmap, max transfer) — extension point; future structs carry size/version | P0 | QEMU_CERTIFIED |
| FR-USP-05 | Every syscall validates user pointers against the current address space, bounds/overflow arithmetic, explicit copy-in/out, bounded execution | P0 | QEMU_CERTIFIED + negative tests required per call |
| FR-USP-06 | ABI consistency gate: any new syscall ID mirrored in `kernel/syscall.h` + `userspace/include/zeroos/syscall.h` and passing `userspace/tests/abi_consistency.py` (enum/keycode/pointer-code, feature-bit uniqueness, struct drift) | P0 | TESTED (58 `ZEROOS_SYS_*` IDs in sync; feature bits 0–13) |
| FR-USP-07 | Initial call families: process/thread, memory, files (IDs 25–50, bit 7), IPC, pipe (13–15), shmem, events, time, display (51/52, bits 8/9), input (53/54, bit 10), PCI (bit 11), diagnostics | P0 | QEMU_CERTIFIED |
| FR-USP-08 | ELF loader: magic/class/endian/machine, PH bounds, segment overlap/permissions, entry/stack validation; **unsupported dynamic/PT_INTERP segments rejected explicitly** | P0 | QEMU_CERTIFIED |
| FR-USP-09 | First userspace = embedded Ring-3 session (`userspace/session/`) launched by `kernel/session.c`; production image = interactive desktop; certification image (`ZEROOS_BOOT_CERTIFICATION`) = finite probes then exit; object trees never shared between flavours | P0 | QEMU_CERTIFIED (`BUILD.md`) |
| FR-USP-10 | IPC capability channels: create/grant/close/send/receive with generation-checked handles, bounded messages, revocation | P0 | QEMU_CERTIFIED |
| FR-USP-11 | **Pipe exact semantics (Stage 2 exit gate):** exact accepted byte count, FIFO order, partial writes; full nonblocking → EAGAIN; finite timeout → ETIMEDOUT; blocking writer wakes on reader consumption; reader wakes on producer write; close wakes blocked peers with correct errno/EOF/EPIPE; head/tail wrap + byte_count bounds; concurrent producer/consumer integrity | P0 | QEMU_CERTIFIED — byte-stream contract self-test + multi-producer integrity stress + close/timeout race stress, all boot-gated (`boot_milestones.txt`, `stage2_userspace_cert.sh`, CI variant gates); MICRO-REQ §15 fully checked; **PR #6 review closed with evidence** |
| FR-USP-12 | Shared memory: mapping permissions, lifetime, unmap-while-peer-exits, stale-handle rejection | P0 | TESTED |
| FR-USP-13 | Dynamic linker (PT_INTERP, relocations, load bias, TLS, GOT/PLT, auxv, W^X, RELRO, malformed inputs) — SPAWN2 v2 delivers PT_INTERP validation, interpreter/preload mapping, load bias, AT_BASE/AT_ENTRY/AT_PHDR/AT_ZO_PRELOAD_TABLE/AT_ZO_TLS auxv, the v2 relocation set (TLS TPOFF/DTPMOD/DTPOFF/TLSDESC, COPY, IRELATIVE/ifunc, DT_RELR, GNU hash), static-TLS block + thread pointer, RELRO downgrade via MPROTECT with fault-denial certification, filesystem-backed `/lib` acquisition (FS_INTERP/FS_NEEDED), and fail-closed input rejection; `DT_REL` stays EINVAL and lazy PLT is eager by decision (DYNAMIC_LINKING.md §10) | P1 | QEMU_CERTIFIED (`COMPLETION_MATRIX`: "Dynamic linker — QEMU_CERTIFIED") |
| FR-USP-14 | Resource limits: thread/child/address-space ceilings enforced at creation and checked at teardown | P1 | IMPLEMENTED |
| FR-USP-15 | Signals/events/wait: pending/mask/delivery ordering, interrupted-syscall semantics, no lost/duplicate wakeups | P1 | QEMU_CERTIFIED — event pending/coalesce/PEEK ordering self-test, 32-round signal/wait accounting stress, 8-iteration wake/timeout race, EINTR retry semantics documented (MICRO-REQ §14 fully checked); no POSIX signals by decision |

---

## 6. FUNCTIONAL REQUIREMENTS — STORAGE (Stage 3)

Layering (authoritative `STORAGE.md` §1):
`PCI → AHCI/NVMe/ramdisk → block_device (+GPT views) → request pool → per-device scheduler → DMA submit → MSI completion → retry/timeout/reset → page cache/ZJFS cache → ZJFS → VFS → syscalls`.

### 6.1 Block layer

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-BLK-01 | Fixed request pool `clamp(2×queue_depth, 8, 64)`; alloc blocks/NULL on exhaustion (backpressure); nothing allocated on I/O path; IRQ-context completions non-blocking | P0 | QEMU_CERTIFIED |
| FR-BLK-02 | Three priorities FOREGROUND/NORMAL/BACKGROUND + 50-tick aging; background capped at ¼ hardware depth and locked out of last ¼ of pool (`bg_throttled`) | P0 | QEMU_CERTIFIED |
| FR-BLK-03 | Per-media scheduling: HDD C-SCAN by LBA; SSD FIFO; NVMe FIFO over ≤4 CPU-local queues (`cpu % hwq`) | P0 | QEMU_CERTIFIED |
| FR-BLK-04 | Back-merge adjacent same-direction requests (≤`BLOCK_MAX_SEGMENTS`, device max transfer); failed merge splits + per-part retry; front-merge explicitly PARTIAL | P0 | QEMU_CERTIFIED |
| FL-BLK-05 | FLUSH is a barrier: not dispatched until earlier writes complete; later requests wait; in-flight FLUSH sequence blocks overtaking (PR #46); pre-journal device FLUSH before metadata commit (PR #44) | P0 | QEMU_CERTIFIED |
| FR-BLK-06 | Retries (≤2 for read/write), 5 s timeout watchdog with sequence snapshot vs slot reuse (ABA guard, PR #56), poll-before-reset lost-interrupt recovery, controller reset with bounded drain | P0 | QEMU_CERTIFIED |
| FR-BLK-07 | Single-submit lifecycle: pool-slot identity + ALLOCATED state validated under root lock; DMA segments immutable after submit; no premature recycling (PR #59) | P0 | QEMU_CERTIFIED |
| FR-BLK-08 | Completion claims only while in-flight; `BLOCK_REQ_COMPLETING` under lock; reject duplicate completion / double-free / stale watchdog (PRs #47/#56/#57); invalid priority rejected `-SE_INVAL` + `invalid_priorities` (PR #64) | P0 | QEMU_CERTIFIED |
| FR-BLK-09 | DMA buffer ranges: null request, physical-range overflow, segment-count bound before indexing (PR #58); owner-scoped DMA contract, teardown refused while mappings remain | P0 | QEMU_CERTIFIED / PARTIAL (no IOMMU) |
| FR-BLK-10 | Ordered-data durability: writeback failure aborts before metadata journaling (PR #43); FLUSH barrier after ordered data, before commit record (PR #44) | P0 | QEMU_CERTIFIED (8-round crash matrix, torn-SB fallback) |

### 6.2 Devices / partitions

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-DEV-01 | AHCI: MSI/MSI-X completion, NCQ, timeouts, retries, reset with in-flight drain, cooperative removal | P0 | QEMU_CERTIFIED (q35 two-boot persistence) |
| FR-DEV-02 | NVMe: namespace 1, MSI-X, multi-queue, same recovery contract | P0 | QEMU_CERTIFIED |
| FR-DEV-03 | GPT: header/CRC/usable-bounds/overlap validation + backup recovery; only ZEROOS-typed ZJFS partitions mounted; **disks never auto-formatted**; unique partition GUID uniqueness (zero/duplicate rejected); null-GUID API guards | P0 | QEMU_CERTIFIED (PRs #66/#67 + GPT candidate lineage) |
| FR-DEV-04 | Legacy IDE: detection reported, not driven — must stay honestly labelled PARTIAL | P1 | PARTIAL (explicit) |
| FR-DEV-05 | Ramdisk for tests/`/ram` | P1 | TESTED |

### 6.3 VFS / ZJFS / cache

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-VFS-01 | Refcounted objects with bounds: 8 mounts, 256 inodes, 256 dentries, 256 open files, 64 tables × 32 fds, 64 system mmap regions (4/process); all refcount changes under leaf `vfs_lock` never held across blocking ops | P0 | QEMU_CERTIFIED |
| FR-VFS-02 | Absolute paths only (256-byte PATH_MAX, 255 NAME_MAX); `.`/`..` never escape mount; no symlinks; cross-mount rename/link → EXDEV; mount root protected (EBUSY) | P0 | QEMU_CERTIFIED |
| FR-VFS-03 | uid/gid permissions (owner/group/other rwx), root bypass, directory w+x for mutate, `SETCRED` root-only, no privilege regain | P0 | QEMU_CERTIFIED |
| FR-VFS-04 | Unlink-while-open: link-count 0 + live descriptors stay usable; on-disk orphan list reclaims after crash | P0 | QEMU_CERTIFIED |
| FR-VFS-05 | Forced unmount cannot bypass live file/mmap references — `-SE_BUSY` before DYING; force limited to writeback-error policy (PR #55) | P0 | QEMU_CERTIFIED |
| FR-VFS-06 | File syscall ABI 25–50 (bit 7) incl. mmap with pin accounting | P0 | QEMU_CERTIFIED |
| FR-ZJF-01 | ZJFS v1: 4 KiB blocks, little-endian, u32 block pointers (16 TiB max), superblock/journal/bitmaps/inode table/data/backup superblock layout | P0 | QEMU_CERTIFIED |
| FR-ZJF-02 | Physical redo journal: descriptor + block images + commit; ordered data; every metadata block self-identifying + crc32c checksummed; mount-time replay + orphan recovery | P0 | QEMU_CERTIFIED |
| FR-ZJF-03 | Offline fsck/repair (`tools/storage/zjfs.py` independent host implementation; CI cross-checks kernel↔host images both directions); never fabricate file data | P0 | TESTED |
| FR-ZJF-04 | Torn journal-superblock fallback (`journal superblock invalid; checking descriptor/commit`) recovers with fsck clean | P0 | QEMU_CERTIFIED (crash round 2) |
| FR-ZJF-05 | Known PARTIAL: file-data checksums, extents, symlinks, xattrs, quotas, snapshots, online fsck, TRIM | P1 | PARTIAL (explicit) |
| FR-PGC-01 | Page cache ≤ `min(4096 pages, free/4)`, 25 % dirty limit, 10 % background threshold; sticky writeback errors; pinned mmap pages; background flusher | P0 | QEMU_CERTIFIED |
| FR-PGC-02 | Direct/buffered interaction, truncate/delete invalidation, no stale data after page reuse | P1 | PARTIAL |

### 6.4 Storage recovery (open gates)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-RCV-01 | QEMU crash/power-cut matrix (8 rounds) + repeated-boot persistence: **done in CI** | P0 | QEMU_CERTIFIED |
| FR-RCV-02 | **Physical** interrupted-write/power-loss recovery certification | P0 | **OPEN** (Stage 10 gate) |
| FR-RCV-03 | Snapshots: CREATING→READY/FAILED registry, capacity pruning fail-closed, update-bound snapshot capture/rollback (part B binding) | P1 | TESTED (host) — live binding partial |

---

## 7. FUNCTIONAL REQUIREMENTS — HARDWARE / DRIVERS / NETWORK (Stage 4)

### 7.1 PCI / ACPI / driver model

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-PCI-01 | Legacy mechanism #1 scan, segment 0, 256×32, bounded 64-function table; overflow counted never silent; capability walk bounded 48 (cycle-safe) | P0 | QEMU_CERTIFIED |
| FR-PCI-02 | Type-aware memory BAR sizing: 20-bit below-1MiB / 32-bit / 64-bit paired probe (both dwords written before mask read); reject reserved type 11 + orphan 64-bit; power-of-two size/alignment/range validation (PR #61) | P0 | QEMU_CERTIFIED |
| FR-PCI-03 | MMIO map: checked span arithmetic, guard-page-aware monotonic window, null-device check (PR lineage `fix/pci-bar-span…`); UC+NX supervisor mapping with readback verification | P0 | QEMU_CERTIFIED |
| FR-PCI-04 | Only claimant drivers enable decoding/bus-mastering/map BARs/MSI-X; display-class never sized (live framebuffer); unclaimed stay bound-free; no BAR reassignment | P0 | QEMU_CERTIFIED |
| FR-PCI-05 | Known PARTIAL: BAR-vs-resource-map overlap validation, quiesce-before-sizing, PCIe ECAM/nonzero segments, hotplug | P1 | PARTIAL (explicit) |
| FR-ACPI-01 | RSDP/root/MADT validated (lengths/checksums/bounds); bounded processor/IOAPIC/ISO records; observation-only until `apic_init()` activation boundary | P0 | QEMU_CERTIFIED |
| FR-ACPI-02 | Missing/malformed ACPI → explicit `acpi_info.error` + PIC fallback; firmware addresses below identity-map limit | P0 | QEMU_CERTIFIED |
| FR-ACPI-03 | AML interpreter, ACPI power/thermal/battery, suspend/resume (S5!) | P1 | SPEC-ONLY — **ACPI S5 open gate** |
| FR-DRV-01 | Lifecycle: DISCOVER→MATCH→PROBE→RESOURCE ACQUIRE→DMA/IRQ SETUP→INITIALIZE→REGISTER→SERVE→ERROR RECOVERY→SUSPEND→RESUME→REMOVE→CLEANUP; one owner + one release path per resource | P0 | PARTIAL (contract in HARDWARE.md; state machine `driver_core` host-tested) |
| FR-DRV-02 | Malformed device input fails safely with bounded diagnostics; driver fault isolated from unrelated services | P0 | TESTED (host) / PARTIAL isolation |
| FR-DMA-01 | Owner-scoped DMA map/unmap with bounded tokens; teardown refusal while mappings live; length validation; no DMA beyond buffer | P0 | TESTED (contract) — **no IOMMU backend (known gap)** |
| FR-USB-01 | USB HCD, descriptor validation, enumeration, HID keyboard/pointer, disconnect/UAF safety | P1 | SPEC-ONLY (validator framing only, TESTED) |
| FR-INP-01 | i8042 bring-up; IRQ1 + IRQ12 routed on IOAPIC *and* PIC; set-1 scancode + 3-byte mouse decode into locked queue; INPUT_POLL/WAIT syscalls; keyboard gates Ring-3, mouse best-effort; degraded device never fails boot | P0 | QEMU_CERTIFIED |
| FR-INP-02 | Desktop-side routing: pointer focus, click-to-focus/raise, implicit grab, overlay priority, clamped relative→absolute motion | P0 | TESTED (host) + boot-certified |
| FR-INP-03 | Mouse wheel/extended aux, USB HID input, live keystroke certification on physical panel | P1 | SPEC-ONLY / open gate |

### 7.2 Display / framebuffer

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-DSP-01 | Multiboot2 FB tag (type 8): page-aligned RGB linear, 16/24/32 bpp, pitch/size caps, reserved RAM, UC+NX supervisor MMIO map + non-destructive readback | P0 | QEMU_CERTIFIED |
| FR-DSP-02 | `DISPLAY_INFO` (51): geometry + PRESENT/degraded flags; degraded = serial console, boot never fails | P0 | QEMU_CERTIFIED |
| FR-DSP-03 | `DISPLAY_PRESENT` (52): bounds/format/stride contract (`display_present_request_valid` host-tested), full-range validation before copy, row-chunked `fb_write_pixels` under lock; degraded → ENOENT; Ring-3 probe with kernel readback | P0 | QEMU_CERTIFIED |
| FR-DSP-04 | GRUB `gfxpayload=1024x768x32` + optional MB2 header FB tag (type 5) | P1 | QEMU_CERTIFIED |
| FR-DSP-05 | Multi-GPU beyond single present path; display hotplug; HiDPI/multi-monitor live paths | P2 | SPEC-ONLY |

### 7.3 Networking

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-NET-01 | `netif` event-driven bounded Ethernet RX queue + TX callback, IRQ-safe caller locks, MTU/link validation, drop/error accounting — **no NIC backend yet** | P0 | TESTED (host) |
| FR-NET-02 | `net_stack`: Ethernet/IPv4/UDP ingress validation, configured local destination, default-deny IPv4 firewall, UDP checksum (0 allowed IPv4 only), callback dispatch; fragments dropped; IPv6 fail-closed pending family policy | P0 | TESTED |
| FR-NET-03 | Egress: DF-marked IPv4/UDP builder with checksums, caller-resolved next-hop MAC; ARP validator + expiring neighbor cache (unsolicited replies rejected) **not yet wired to TX path** | P0 | TESTED / PARTIAL wiring |
| FR-NET-04 | Bounded UDP endpoint table: owner-bound generation handles, exclusive bind rules, per-endpoint RX queues, stale-handle rejection — **not exposed as user socket syscalls** | P0 | TESTED / PARTIAL ABI |
| FR-NET-05 | Parsers: IPv4 header/checksum, IPv6 base + ≤8 extension headers/256 bytes (no reassembly, no ESP/jumbograms), Ethernet/VLAN/ARP framing, UDP, limited TCP state helper, DHCP option bounds (no client FSM), DNS framing (no resolve/cache) | P0 | TESTED |
| FR-NET-06 | Firewall: default-deny, ordered rules, directional bind to IPv4/UDP ingress+egress; interface-targeted sandbox gate blocks unless explicitly allowed; TCP/ICMP consult policy before unsupported-transport drop; per-process attribution open | P0 | TESTED + partial packet-path bind |
| FR-NET-07 | Operational stack: TCP state machine w/ retransmit/congestion/window, DHCP client FSM, DNS resolve+TTL cache, routing integration, user socket syscalls (POSIX/BSD-like), TLS with cert validation | P1 | SPEC-ONLY / PARTIAL helpers |
| FR-NET-08 | Concrete NIC driver (evidence exists for QEMU RTL8139 attach + DHCP `10.0.2.15` + gateway ARP in production smoke — **QEMU only**) | P0 | PARTIAL — physical NIC open gate |
| FR-NET-09 | Wi-Fi: tested-adapter-only capability profiles, scan/connect/reconnect lifecycle, bounded backoff; **100 Mbps only as measured target on capable hardware** | P1 | SPEC-ONLY (`COMPLETION_MATRIX`: Wi-Fi SPEC_ONLY) |
| FR-NET-10 | Diagnostics: interface state, address, route, DNS, connectivity | P1 | PARTIAL |

### 7.4 Audio / power / thermal

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-AUD-01 | Bounded sample ring + underrun/overrun accounting (host-tested); full device abstraction, low-latency path, per-app volume, device loss recovery | P1 | TESTED (ring) / SPEC-ONLY (engine) |
| FR-PWR-01 | AC/battery detect, CPU idle states, suspend/resume state machine with ordered device restore + timer/net/gfx/storage revalidation, wake sources | P1 | SPEC-ONLY |
| FR-THM-01 | Thermal sensors, thresholds/hysteresis, throttle background first, reduce animation/decode, avoid oscillation, missing-sensor safety | P1 | PARTIAL (policy cores) / sensors open |

---

## 8. FUNCTIONAL REQUIREMENTS — GRAPHICS / DESKTOP (Stage 5)

### 8.1 Compositor / window system / shell platform

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-GUI-01 | Retained scene, per-owner damage, occlusion subtraction, frame pacing, LRU surface cache, software raster fallback, buffer-generation rejection, crash drop path | P0 | TESTED (host) + session-wired |
| FR-GUI-02 | Zero-render idle: `STATIC→DIRTY→RENDER→COMPOSE→PRESENT→STATIC`; unchanged visible scene ⇒ 0 app frames + 0 compositor frames; no unconditional render loop; wallpaper stops when covered/fullscreen/lock | P0 | TESTED (contract) — measured idle evidence pending (Stage 10) |
| FR-GUI-03 | Window system bounds: 64 windows, 4 monitors, 8 workspaces, focus/z-order/resize/min-max/fullscreen, input routing, crash isolation | P0 | TESTED |
| FR-GUI-04 | Embedded session binds display service + compositor + input router to live syscalls with boot milestones (live *and* degraded variants) | P0 | QEMU_CERTIFIED |
| FR-GUI-05 | Shell cores host-tested: ZERO Bar (applets/toggles/badges/DPI width), launcher (registry/rank/dedup), overview grid (exact ceil√ math), notifications, Universal Search pipeline, schema settings (scopes/transactions/migration), a11y tree + focus + announcements, i18n **en+hi with zero-fallback enforcement**, watchdog, lifecycle/governor | P0 | TESTED (3500+ assertions, `make desktop-check`) |
| FR-GUI-06 | UI condition contract: NORMAL/LOADING/EMPTY/ERROR/OFFLINE/PERMISSION_DENIED/LOW_RESOURCE + REDUCED_MOTION/KEYBOARD_NAV/LOCALIZED overlays; `state.*` catalog keys; errno→condition table; per-surface mapping table | P1 | TESTED (`test_ui.c`) |
| FR-GUI-07 | Shell chrome rendering (ZERO Bar/launcher/overview *surfaces* on the session), automation rule producers/consumers wiring | P1 | SPEC-ONLY (explicit not-yet list) |
| FR-GUI-08 | Visual system: ZERO Material (Solid/Soft/Glass/Hero with Glass→Soft→Solid fallback), radius tokens 6/10/14/18/24, motion levels Instant→Expressive with reduced-motion, themes (Aurora default, Obsidian, Pearl, Solar, Ocean, Forest, Sunset, Mono, high-contrast), Dynamic Capsule, Floating Dock, tablet/hybrid layouts, UHD/HiDPI demand-loaded assets | P1 | PARTIAL (design spec binding; runtime themes partial) |
| FR-GUI-09 | Damage-only rendering rules incl. one-char damage, badge region, unchanged secondary monitor = no recomposition | P0 | TESTED (contract) |

### 8.2 Desktop service cores (host-tested inventory)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-APP-01 | Browser tab lifecycle ladder ACTIVE→IDLE→FROZEN→DISCARDED, metadata survives discard, crash rules (no auto-restart, double-crash rejected), 16-tab bound; strict URL parser (http/https/about only; javascript:/data:/file:/userinfo never navigate); nav controller with bounded history | P1 | TESTED — **rendering engine + tab UI open** |
| FR-APP-02 | File manager: injected directory source (never faked FS), stable sorts, hidden filter, 16-deep history, capacity truncation flagged, errno propagation, permission-gated ops + traversal-join sanitation | P1 | TESTED — session bind to `zeroos_readdir` pending |
| FR-APP-03 | Terminal: 24×80 (max 120×240) grid, CSI/SGR/OSC streaming parser, 128-line scrollback, UTF-8 collection, unknown-sequence consume+count; **no PTY yet** (`zd_term_write` child binding later) | P1 | TESTED — PTY/child spawn open |
| FR-APP-04 | Clipboard (11-entry, sensitive-never-history, clear-all), Downloads (QUEUED/RUNNING/DONE/FAILED/CANCELED, single-active, monotonic progress), Privacy centre (real-counter aggregation + risk ladder 1/25/50/200), Automation (32 rules/64 audit, cooldown/fire caps) | P1 | TESTED |
| FR-APP-05 | Vault: AEAD ChaCha20-Poly1305 under injected 32-byte master key, no plaintext at rest, tamper/wrong-key fail, key wipe on lock | P0 | TESTED (against certified crypto) |
| FR-APP-06 | Firewall policy engine (32 first-match rules, default-deny, counters), Sandbox profiles (fail-closed unknown classes, denial counters, audit ring) — **kernel packet-path / seccomp enforcement bindings pending** | P0 | TESTED / PARTIAL binding |
| FR-APP-07 | Update pipeline state machine download→verify→stage→preflight→activate→health-check→commit with rollback; AEAD payload verify (version-as-AAD; tamper/replay/wrong-key fail); update↔snapshot binding fail-closed | P0 | TESTED / PARTIAL live binding |
| FR-APP-08 | Snapshot manager registry + pruning fail-closed | P1 | TESTED |
| FR-APP-09 | Media policy: default-deny origins, play/cache/export/sync rights, unconditional DRM gate with no bypass path by construction | P1 | TESTED — decoder backends open |
| FR-APP-10 | Gaming: per-app profiles (eco/balanced/perf, target fps, overlay/low-latency flags), button remap, cooperative yield matrix from measured fps + memory pressure | P1 | TESTED — controller **out of scope**; overlay/controller HW open |
| FR-APP-11 | Cloud/device eco: offline-first queue, pairing grants zero permissions, per-bit grants, offline flush sends nothing, online flush re-validates per entry | P2 | TESTED — transport open |
| FR-APP-12 | Study Center: deck registry, spaced-repetition ladder 0/1/3/7/21/60 d, lapse/ease, due selection, focus sessions; notes (64×256 B, pin, search); dictionary (injected source, binary search, prefix suggestions); formula engine (precedence, integer powers, `\frac`/`\sqrt`, 128-char/64-node/depth-16 caps); PDF subset parser (64-page, 1 KiB/page, explicit −95 for Flate/encryption); OCR honest gate (no engine → −95 after full validation, never fabricate text); AI study assistant via broker | P2 | TESTED — engines/corpora bind later |
| FR-APP-13 | Performance centre: frame-time ring p50/p95/worst, health ladder good→critical, combinable concrete suggestions; FPS monitor (sliding window, percentiles, 8/16/33 ms profiles); metrics recorder (present-interval histogram) | P1 | TESTED |
| FR-APP-14 | Fault-injection suite: seeded LCG, 512 rounds invalid inputs across 9+ subsystems, errno-range + caps + wrong-state rejection + known-good still passes after | P0 | TESTED (`test_fault.c`) |
| FR-APP-15 | Stress suite: 41 tab fill/drain rounds, 100 vault cycles, 20 000 firewall decisions, 10 000 frame recordings with exact end-state counters | P0 | TESTED (`test_stress.c`) |
| FR-APP-16 | Required native app set (Files, Terminal, Browser, Notes, PDF, Calculator, Dictionary, Study, Code Editor, Media Player, Settings, Diagnostics, Performance Center) as **functional apps, not placeholder windows**, each with lifecycle/budget/crash-isolation/a11y/i18n contracts | P1 | PARTIAL — cores host-tested, UI surfaces open |
| FR-APP-17 | Kernel crypto: RFC 8439 ChaCha20-Poly1305 (block/cipher/MAC/keygen/AEAD) linked in-kernel, RFC vectors + tamper/wrong-key/tampered-AAD negatives with authenticated-output zeroing; policy (key storage/nonce/who-encrypts-what) stays with callers | P0 | QEMU_CERTIFIED (`make hardware-core-test`) |

---

## 9. FUNCTIONAL REQUIREMENTS — SECURITY / UPDATE / RECOVERY (Stage 6)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-SEC-01 | Principals/credentials/capabilities/security-context model; unforgeable lifetime-bound capability handles; checks at **resource boundary**, not UI | P0 | PARTIAL (capability gate core + launcher/Bar wiring) |
| FR-SEC-02 | NX/W^X/ASLR/stack protection/CFI-where-practical; syscall arg sanitization; TOCTOU-aware user copy; malformed user input cannot panic kernel | P0 | PARTIAL (NX/W^X done; ASLR/CFI open) |
| FR-SEC-03 | Real sandbox enforcement over fs/IPC/devices/net/spawn; default deny; explicit denial errors + diagnostics — **UI/policy-only is not implemented** | P0 | PARTIAL (profiles tested; OS enforcement hooks open) |
| FR-SEC-04 | Firewall bound to actual packet path; stateful rules; interface/profile scope; a UI rule that does not affect packets is not implemented | P0 | PARTIAL (directional bind done; process identity open) |
| FR-SEC-05 | Package identity/metadata/deps/signature/trust roots/revocation/version policy/quarantine/uninstall cleanup; verify before activation; never execute unverified payloads | P1 | PARTIAL (package manager core host-tested; signatures/PKI open) |
| FR-SEC-06 | Transactional update: DISCOVER→DOWNLOAD→VERIFY→STAGE→PREFLIGHT→SNAPSHOT→ACTIVATE→HEALTH-CHECK→COMMIT; FAIL→ISOLATE→ROLLBACK→VERIFY-RECOVERY→REPORT; resumable, cancellable, power-loss safe; rollback restores the snapshot bound to *that* update | P0 | TESTED (state machine) / PARTIAL live |
| FR-SEC-07 | Recovery environment independent of desktop: boot diagnosis, fs check/repair, snapshot select, update rollback, driver disable, package quarantine, network recovery, terminal, logs/support bundle, reset boundaries | P1 | SPEC-ONLY (open gate: installer/recovery) |
| FR-SEC-08 | Secrets: explicit key lifecycle, access control, zeroization, no plaintext in logs; camera/mic/location permissioned + auditable | P0 | PARTIAL |
| FR-SEC-09 | Security test classes: unit, negative, privilege-boundary, fuzz, malformed, race, fault injection, power loss, rollback, replay/wrong-key, package tamper, sandbox escape, network policy, soak | P0 | PARTIAL |
| FR-SEC-10 | Fail-closed everywhere: undecidable permission/signature/sandbox/capability decision ⇒ deny | P0 | BINDING (FULL-REQ Q122) |
| FR-SEC-11 | Secure/Measured Boot + TPM where hardware permits | P2 | SPEC-ONLY |
| FR-SEC-12 | Encrypted storage integrated with key/recovery procedures + documented threat model | P1 | SPEC-ONLY (vault-level AEAD exists) |

---

## 10. FUNCTIONAL REQUIREMENTS — GPU / MEDIA / BROWSER (Stage 7)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-GPU-01 | GPU device ownership, command submission, memory objects, sync/fences, context isolation, reset/recovery, userspace driver interface; explicit software/fallback path mandatory | P1 | SPEC-ONLY — **no GPU driver beyond scanout** |
| FR-GPU-02 | Vulkan where hardware supports, with fallback; **headers/contracts alone never claim Vulkan support** | P1 | SPEC-ONLY |
| FR-MED-01 | Codec capability discovery, hw decode/encode where supported, A/V sync on stable clock, bounded decode buffers, subtitle path, HDR reporting, software fallback, thermal controls | P1 | SPEC-ONLY |
| FR-MED-02 | Sustained 1080p only as **measured** target on capable hardware (G560: 1080p30 H.264 when real path detected; record drops/sync/CPU/RAM/HDD/thermals); 1080p60/AV1/VP9 hw-dependent | P1 | SPEC-ONLY |
| FR-MED-03 | Adaptive profiles NORMAL/LOW_MEMORY/LOW_CPU/THERMAL/BATTERY/HDD_PRESSURE adapting FPS/effects/prefetch/cache/decode threads | P1 | PARTIAL (governor + perfcenter cores) |
| FR-BRW-01 | Real modern browser engine (not a webview shell) with process model: renderer/content/network/GPU boundaries, sandbox, site isolation, crash restart, permission prompts, cookie/storage policy, download sandbox, cert/TLS policy, bounded tab memory, background tab suspension | P1 | SPEC-ONLY — lifecycle/URL/nav cores TESTED only |
| FR-BRW-02 | Renderer crash must not crash the desktop; crash isolation proven by test | P0 | PARTIAL (contract tested for tab states) |

---

## 11. FUNCTIONAL REQUIREMENTS — COMPATIBILITY & GAMING (Stage 8)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-WIN-01 | ZEROOS-owned scratch-built, isolated user-space Win32/Win64 compatibility runtime for PE32+ `.exe` launch and `.msi` install/uninstall: PE/COFF mapping, relocations, imports/DLLs, bounded Win32 API slice, process/thread/VM semantics, paths/registry, graphics/media; MSI database/stream parsing, transactional changes/rollback, audited permissions; arbitrary custom actions sandboxed or rejected | P1 | PARTIAL — PE validation/load-plan, caller-buffer mapper, DIR64 relocation, import inspector, export resolver and atomic IAT binding against explicit preloaded modules (forwarders rejected), CFB/FAT/DIFAT/directory/core-stream checks, plus lifecycle/path/registry/DLL bookkeeping host-tested; no DLL acquisition, protected PE process launch or MSI database/install path |
| FR-WIN-02 | Unsupported APIs return deterministic documented errors — no fake success | P0 | BINDING |
| FR-WIN-03 | Compatibility matrix by exact app/version/workload with UNKNOWN/EXPERIMENTAL/TESTED/CERTIFIED/BLOCKED; claims only from tested rows | P1 | BINDING — **matrix currently empty of end-to-end apps** |
| FR-WIN-04 | Graphics translation (e.g. DirectX-class → Vulkan-class) only where technically viable + measured; GPU reset must not kill native desktop | P2 | SPEC-ONLY |
| FR-WIN-05 | Per-app settings expose supported resource/performance profile, graphics/fullscreen/FPS preferences, notification controls, storage/network permissions, advanced CPU/GPU/cache/background/power controls and reset-to-defaults; enforce below UI; preserve Theme Studio, accessibility and localization | P1 | PARTIAL — host memory-cap API only; Settings UI, permissions, profiles and real process enforcement open |
| FR-AND-01 | ZEROOS-owned scratch-built Android app-compatibility runtime targeting **AOSP 14 / API 34 behavior, primary ABI arm64-v8a**; dual-ABI direction adds x86_64 as the native-host ABI and requires separately validated ARM64 translation; no AOSP/ART runtime code; security bulletin tracked at integration; isolated userspace compartment, own lifecycle, no privileged ZEROOS IPC by default | P1 | SPEC-ONLY overall; host ABI metadata gate is not runtime execution (`COMPLETION_MATRIX`: Android SPEC-ONLY) |
| FR-AND-02 | No resident Play Services / native Play Store; browser may use Play Store web; secure ZEROOS APK installer for manual APK lifecycle (structure/signature/permissions/arch/transaction/rollback/malformed-input) | P1 | PARTIAL — host ZIP/APK structure inspection only; signature/CRC verification, decompression, manifest/DEX parsing, transactional install and runtime open |
| FR-AND-03 | Dormant when unused; quotas/background limits/wakeup accounting; Android failure must not crash native shell; tested matrix currently **empty — no Android support claimed** | P0 | PARTIAL — host budget/accounting model only; no OS resource governor or ART runtime |
| FR-AND-04 | Per-app settings expose supported resource/performance profile, graphics/fullscreen/FPS preferences, notification controls, storage/network permissions, advanced CPU/GPU/cache/background/power controls and reset-to-defaults; enforce below UI; preserve Theme Studio, accessibility and localization | P1 | PARTIAL — host permission/reset and memory-budget APIs; Settings UI, OS/socket enforcement, graphics/profile controls open |
| FR-GAM-01 | Gaming = optimization/certification workload: performance governor, fullscreen/presentation policy, shader/cache bounds, CPU/GPU hints, thermal limits, frame pacing, crash-to-desktop, soak | P1 | PARTIAL (profiles/yield TESTED) |
| FR-GAM-02 | AAA-class (e.g. GTA-V-class) as **target workload**, never automatic universal claim | P2 | SPEC-ONLY |
| FR-GAM-03 | Controller/gamepad **out of scope** | — | OUT-OF-SCOPE |

---

## 12. FUNCTIONAL REQUIREMENTS — ZERO AI / ECOSYSTEM / PERFORMANCE (Stage 9)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-AI-01 | Pipeline: request → permission broker → context provider → backend selector → inference → action executor → audit/result; **never unrestricted kernel access**; OS fully usable with AI disabled | P0 | PARTIAL — broker host-tested (`ai.c`), backends/adapters/execution open |
| FR-AI-02 | Capabilities: fs scope, process actions, settings, packages/updates, network egress, devices, secrets, automation — each with principal/scope/expiry/confirmation/audit identity; grants revalidated immediately before backend execution; revocation while queued prevents delivery | P0 | TESTED |
| FR-AI-03 | Remote egress requires explicit grant; automatic remote→local downgrade without it; bounded queue with drop counters; missing backend hook counts failure never fake success; payload wipe on drain; dormant-until-submit | P0 | TESTED |
| FR-AI-04 | Agent execution: plan → preview when risky → confirm if required → transactional execute → verify → result → audit; destructive confirm; long jobs cancellable/timeout/checkpoint/rollback-where-possible; no silent escalation | P0 | PARTIAL (contract) |
| FR-AI-05 | Automation engine: event→condition→action, rate limits, permission scopes, loop prevention, persistence, disable switch, audit; no uncontrolled background polling | P1 | TESTED |
| FR-AI-06 | AI failure cannot block login/shutdown/files/network/recovery; crash → restart/disable; prompt/content cannot bypass capability checks; malicious-escalation tests required | P0 | BINDING |
| FR-AI-07 | **ZERO AI ≠ Forge AI**; no external development-agent bridge in ZEROOS | P0 | BINDING |
| FR-ECO-01 | Ecosystem services (package, catalog, notifications, settings, search indexer, diagnostics, backup, update, device) each with lifecycle states + resource budgets | P1 | PARTIAL |
| FR-ECO-02 | Cloud sync/device link/P2P/offline maps/smart-home/SDK/repo: offline-first, explicit per-device permissions | P2 | PARTIAL (eco core TESTED) |
| FR-PER-01 | Performance centre measures boot, idle CPU/RAM, wakeups, launch, syscall/IPC, scheduler latency, disk, network, frame time, decode, AI cost, background cost, suspend/resume, thermal | P1 | PARTIAL |
| FR-PER-02 | Regression system: baseline stores hardware/firmware/build/workload/config/power state/methodology; statistical detection; never compare incomparable workloads | P1 | PARTIAL (`g560_benchmark.py` exists; baselines open) |
| FR-PER-03 | Historical multiplier hypotheses (2–4× overhead, EEVDF 1.1–1.3×, reclaim 1.1–1.5×, HDD 1.2–2×, Vulkan 1.1–2×, hw decode 2–10×) remain **hypotheses until measured** | P0 | BINDING |
| FR-PER-04 | Compatibility runtimes dormant when unused; target near-zero *incremental* idle/background CPU/wakeup cost and minimum measured idle RAM, while prioritizing foreground responsiveness, battery-first unplugged behavior and thermal safety; derive numeric budgets from repeatable exact-hardware benchmarks, never claim literal zero cost | P1 | SPEC-ONLY — user goal recorded; reported G560 P6100/2 GB/Intel HD/HDD needs physical verification and measured thresholds |

---

## 13. FUNCTIONAL REQUIREMENTS — CERTIFICATION / RELEASE (Stage 10)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-CERT-01 | Reference G560 profile maintained; exact CPU/RAM/GPU/Wi-Fi/audio/storage/firmware recorded per test; capability ladder DESIGNED→IMPLEMENTED→TESTED→CERTIFIED→REGRESSION-LOCKED; `G560_VALIDATED` only from recorded physical results | P0 | OPEN (profile SPEC-ONLY in matrix) |
| FR-CERT-02 | Functional certification: boot, session, fs, apps, network, audio, display, sleep/resume, shutdown/reboot, update, rollback, recovery, security boundaries | P0 | OPEN |
| FR-CERT-03 | Performance certification with published methodology; **no "zero resource" claim** — idle/background vs active-work cost published separately | P0 | OPEN |
| FR-CERT-04 | Network certification reports physical link/mode/driver/throughput/latency/loss/CPU cost; never fixed Mbps independent of hardware | P0 | OPEN |
| FR-CERT-05 | Thermal/power: cold boot, sustained CPU/GPU/media/browser/storage/mixed, battery/AC transitions, throttling, suspend/resume, critical-battery shutdown, power-loss recovery | P0 | OPEN |
| FR-CERT-06 | Reliability soak: long mixed workload, repeated boot/shutdown, suspend loops, crash loops, net loss/reconnect, storage stress, update/recovery cycles — record failures not only successes | P0 | **OPEN (600 s scheduler soak first step)** |
| FR-CERT-07 | Security release gate: no known critical privilege escape, signature bypass, rollback bypass, sandbox escape or data-integrity defect in declared scope | P0 | OPEN |
| FR-CERT-08 | Compatibility gate: Windows/Android/browser/app support published only from tested matrix rows; unsupported combos listed | P0 | BINDING |
| FR-CERT-09 | Recovery gate: failed-update recovery, fs/reboot recovery, safe mode, rollback, recovery-env startup on supported profiles | P0 | OPEN |
| FR-CERT-10 | Channels Development→Preview→Stable with explicit entry/exit; Stable needs green CI + hardware matrix + reproducible artifacts + security review + recovery validation + perf baseline + no known critical crashes | P0 | PARTIAL (CI/release pipeline strong; hardware matrix open) |
| FR-CERT-11 | Release artifacts: checksums/signatures, SBOM, build metadata, source revision, test report, hardware matrix, known limitations, recovery + rollback instructions | P1 | PARTIAL (checksums/build metadata yes; SBOM/licenses open — GAP-CLOSURE §A) |
| FR-CERT-12 | Current pipeline duties (already binding): main-only serialized publication, docs-only freshness exception, versioned-before-stable ordering with rollback, byte-compare stable alias vs boot-tested ISO, fail-closed boot gate, diagnostic retention, pinned Ubuntu 24.04 runners | P0 | QEMU_CERTIFIED (`tools/test_release_publish_guard.py` etc.) |

---

## 14. BUILD / CI / REPOSITORY REQUIREMENTS (Stage 0)

| ID | Requirement | Pri | Status |
|---|---|---|---|
| FR-BLD-01 | Toolchain: GCC/binutils, GRUB El Torito (`grub-pc-bin`, `xorriso`, `mtools`), QEMU; missing GRUB tools **fail `make iso` on purpose** | P0 | TESTED (`BUILD.md`) |
| FR-BLD-02 | Targets: `make` / `iso` / `elf` / `iso-test` / `check` / `run` / `run-test` / `boot-test` / `repro-check` / stage1–10 certs / `desktop-check` / `compat-check` / `hardware-core-test` / ABI checks | P0 | TESTED |
| FR-BLD-03 | Two images never share objects: production (`build/`) vs certification (`build-test/`) via compile-flag fingerprint `.compile-flags` | P0 | TESTED |
| FR-BLD-04 | `verify-iso` re-reads ECMA-119 + El Torito on every iso build; optional pycdlib cross-check; `ZEROOS_ISO_ALLOW_UNBOOTABLE=1` never usable as release evidence | P0 | TESTED |
| FR-BLD-05 | Reproducibility: `SOURCE_DATE_EPOCH` honoured (11 date fields), two clean builds byte-equal, ordered `KERNEL_OBJS`, build revision+toolchain+cflags linked into image, no host-libc/dynamic section | P0 | TESTED (`make repro-check`) |
| FR-BLD-06 | CI = source-contract regressions (pre-toolchain) → native build → `make check` → kernel/ISO verify → QEMU 3/3 × all milestones → SMP4/NX-off/failed-IPI → scheduler diagnostics → AHCI/NVMe two-boot persistence → production ISO → desktop/network smoke → (main only) release publish + byte-compare | P0 | QEMU_CERTIFIED (Build #2215 pattern) |
| FR-BLD-07 | Stage 1 workflow: native kernel build + `stage1-scheduler-cert` with symbol/marker contract | P0 | QEMU_CERTIFIED |
| FR-BLD-08 | Branch protection: Build + Stage 1 as required status checks on main | P0 | **OPEN (reported unprotected)** |
| FR-BLD-09 | Every fixed kernel bug gets a regression test; CI archives logs + machine-readable results; runner image pinned (Ubuntu 24.04) | P0 | PARTIAL→TESTED (strong for storage/process; keep adding) |
| FR-BLD-10 | Clean up stale `.claude/worktrees/hardening-mem-safety` gitlink/submodule metadata; enable pycdlib in CI when practical | P3 | OPEN (non-blocking hygiene) |

---

## 15. GAP → BACKLOG (prioritized next work for a feature developer)

Ordered by dependency + release-gate impact. Sources: `MASTER_INDEX` execution gate,
`ZEROOS_MASTER_ROADMAP` checkpoints, `ZEROOS_REMAINING_GAP_CLOSURE`, completion matrix.

### P0 — close before any completion estimate moves

1. **Enable main branch protection** with required Build + Stage 1 checks (repo Settings).
2. **Stage 2 pipe semantics (PR #6)**: rebase onto current main; prove partial-write exact
   count/order, EAGAIN, ETIMEDOUT, wake-on-consume, close-wakes-peers, concurrent
   producer/consumer integrity with targeted current-main regression + guest evidence.
3. **600-second / four-vCPU scheduler soak** with latency, fairness, CPU hot-offline and
   wakeup-race evidence; retain logs as artifacts.
4. **Physical power-loss/interrupted-write recovery** protocol design + first G560 run
   (depends on having the machine; start with the documented test matrix).
5. Keep the existing P0 storage/process invariants regression-locked (every new block/process
   change ships source-contract + boot milestone as practiced).

### P1 — stage exit gates

6. **Physical G560 bring-up**: cold boot, 1366×768, HDD persistence, input, NIC — record
   under `docs/ZEROOS_MASTER/hardware/`; only then may rows move toward `G560_VALIDATED`.
7. **ACPI S5 clean shutdown** + suspend/resume state machine groundwork (ACPI power open).
8. **Installer / recovery media**: standalone disk installer + independently bootable
   recovery environment (currently live ISO only).
9. **Physical desktop input/display certification** (panel keystrokes, not just boot markers).
10. **Networking operational path**: wire ARP/route to TX, user socket syscalls, DHCP client
    FSM, DNS resolve — then one concrete NIC driver beyond QEMU RTL8139 evidence.
11. **Dynamic-linker TLS/RELRO completion** (SPAWN2 v1 dynamic linking landed; see `DYNAMIC_LINKING.md`).
12. **Wall-clock/RTC** (timestamps are boot-relative 10 ms ticks today).

### P2 — product vision (after P0/P1)

13. GPU/Vulkan path + hardware decode (Stage 7), real browser engine integration,
    Win32 API slice + first compatibility-matrix rows, AOSP-14 runtime compartment
    groundwork (Stage 8), ZERO AI backends/adapters with end-to-end brokered actions
    (Stage 9), signed packages + recovery environment (Stage 6 exits).
14. Full event trace beyond the 7-bit scheduler certification marker (forensic debugging).
15. ASLR/CFI/stack-canary rollout; IOMMU/DMA isolation where hardware permits.

### P3 — hygiene

16. SBOM + third-party license ledger; extract the two pending PDF manuals for the
    adoption ledger (220 catalog entries still need numbered dispositions).
17. Repo submodule hygiene; optional pycdlib in CI; ISO verifier warning wording.

---

## 16. DEFINITION OF DONE (single source — PRD §9 + RULES R30)

A milestone is complete only when **all** hold:

- [ ] implementation exists (not a stub/contract/marker),
- [ ] tests exist (unit + integration + failure-path + resource-budget as applicable),
- [ ] CI passes on the exact head (Build + Stage 1; QEMU where the change can affect boot/runtime),
- [ ] failure behavior is documented (detection → isolation → diagnostics → recovery → user notification),
- [ ] performance/resource behavior is measured on stated hardware/config,
- [ ] APIs/ABI documented and versioned; migration notes for breaks,
- [ ] upgrade/recovery impact understood; recovery path is part of the feature,
- [ ] no known invariant intentionally weakened to hide a failure,
- [ ] documentation synchronized in the same change set,
- [ ] evidence record: commit SHA, exact command, execution class (host/QEMU/hardware),
      expected vs observed result, failure/recovery result.

**Forbidden short-circuits:** compile-only, host-test-only for a kernel/hardware claim,
QEMU-only for a physical-hardware claim, docs-only checkbox, detection-as-support,
UI-as-enforcement, mock-as-operation.

---

## 17. TRACEABILITY — source documents consumed for this synthesis

| Document | Role in this requirements set |
|---|---|
| `PRD.md` | Product identity, goals, modes, DoD, priorities, advanced-first contract |
| `ZEROOS_FULL_REQUIREMENTS_225_PLUS_QA.md` | Binding Q&A requirements (Q1–Q245), non-negotiables, release truth table |
| `ZEROOS_MICRO_REQUIREMENTS_FROM_START.md` | Exhaustive per-subsystem checklist (§0–50) backing §4–§13 detail |
| `ARCHITECTURE.md` | Layered model, kernel boundary, SMP boundary, Stage 4/5 status inventories |
| `TECHSPEC.md` | Boot milestones, syscall ABI, storage numbers, graphics contracts, CI requirements |
| `ZEROOS_MASTER_BLUEPRINT.md` | Vision, principles, 37-section product scope |
| `ZEROOS_MASTER_ROADMAP.md` | Execution order, NEXT batches, PHASE K–Z, 10-stage plan |
| `PHASES.md` / `ROADMAP.md` | Phase exit gates, advanced-first stage policy |
| `RULES.md` / `AGENTS.md` | R1–R36 engineering rules; agent operating contract |
| `STAGE_2..5_IMPLEMENTATION_PROMPT.md` | Stage 2–5 work breakdown |
| `STAGE_6..10_*_MASTER.md` | Stage 6–10 objectives, work, exit gates |
| `STORAGE.md` / `VFS.md` / `ZJFS.md` | Storage layering, object bounds, on-disk format v1 |
| `MEMORY.md` / `VIRTUAL_MEMORY.md` / `PROCESS.md` / `SCHEDULER.md` / `INTERRUPTS.md` / `GDT_TSS.md` / `CPU_ARCHITECTURE.md` / `ACPI.md` / `SYNCHRONIZATION.md` | Kernel subsystem contracts |
| `USERSPACE.md` / `BOOT_SPEC.md` / `BUILD.md` | Ring-3/ABI v1, boot contract, build images |
| `HARDWARE.md` | Detected-vs-operational matrix (detection ≠ support) |
| `DESIGN_UI_UX.md` / `ZEROOS_VISUAL_DESIGN_…` / `ZEROOS_ZERO_RENDER_IDLE_…` / `ZEROOS_LENOVO_G560_…` | Visual system, zero-render idle, G560 envelope |
| `ZEROOS_MASTER_CONTRACT_AND_FEATURE_EXPANSION.md` | Cross-cutting master contract |
| `ZEROOS_REMAINING_GAP_CLOSURE.md` | §A–AG cross-cutting gap inventory (feeds §15) |
| `ZEROOS_10_STAGE_HARDENING.md` | Stage 1–10 binding acceptance checkboxes |
| `ZEROOS_ALL_FEATURES_…_RELEASE_CONTRACT.md` | 10-stage completion plan + release gates |
| `COMPLETION_MATRIX.md` | Generated status ladder (SPEC_ONLY…G560_VALIDATED) |
| `VALIDATION.md` / `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` / `MASTER_INDEX.md` | Live evidence, stage %, open gates (snapshot §2) |
| `LIBRARY_REUSE_…` / `EXTERNAL_REFERENCE_AUDIT…` / catalog 100+120 docs | Third-party adoption policy (not implementation claims) |
| Code: `Makefile`, `.github/workflows/*`, `kernel/**`, `userspace/**`, `tools/**`, `tests/**` | Ground truth for status annotations |

---

*End of consolidated requirements. Update this document only alongside evidence-changing
batches; never raise a status here without the corresponding evidence class.*
