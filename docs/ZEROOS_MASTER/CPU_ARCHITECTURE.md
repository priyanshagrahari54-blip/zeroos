# ZEROOS CPU Architecture Contract

## Scope

The current Stage 1 supported matrix is x86-64 QEMU/PC hardware with a GRUB
Multiboot2 handoff. The CPU layer has a bounded per-CPU record array and an AP
startup boundary; an AP is published only after it installs its own GS base,
GDT/TSS, IDT, interrupt-controller state and TLB registration. Multi-vCPU
runtime certification is still a separate gate, and this document does not
claim universal hardware support.

## Capability discovery

`kernel/cpu.c` performs CPUID discovery before higher-level initialization and
records:

- vendor-independent family, model and stepping;
- bootstrap APIC ID and logical-processor count;
- physical and virtual address-width limits;
- FPU, FXSR, SSE and SSE2 feature bits (all mandatory for the current x86-64 task-state contract);
- NX, APIC, x2APIC, TSC-deadline, invariant-TSC, PCID, SMEP, SMAP, OSXSAVE,
  one-GiB-page and RDRAND capability bits;
- TSC frequency from CPUID leaves 0x15/0x16 where firmware exposes it.

ZEROOS requires SSE2 for the compiler/runtime ABI. NX is enabled through
IA32_EFER.NXE when CPUID proves support on the BSP and independently on every
AP trampoline; callers still treat capability absence as a reason to disable
an optional protection rather than to write an unsupported MSR. The VMM never
places the NX page-table bit in hardware mappings when the capability is
absent.

## Floating-point baseline and ownership

The mandatory architectural baseline is CPUID FPU, FXSR, SSE and SSE2. The
BSP fails CPU initialization if any is absent. It clears CR0.EM and CR0.TS,
normalizes cache-disable/NW, sets CR0.MP/NE/WP, and enables CR4.OSFXSR and
CR4.OSXMMEXCPT before any FXSAVE64. The AP trampoline applies the same
CR0/CR4 policy; each AP initializes its local architectural FPU state before
`cpu_mark_online()` publishes it to the SMP topology.

`kernel/fpu.c` implements eager task-owned state for x87, MMX, SSE/XMM and
MXCSR using a 16-byte-aligned 512-byte FXSAVE64 image. Each task receives a
reset image at initialization/reuse; reaping clears the saved bytes. The
cooperative and interrupt-reschedule dispatch paths save the outgoing task and
restore the incoming task with interrupts disabled. Consequently a saved task
can migrate across CPUs without a CPU-local lazy-owner protocol. State-image
size and architectural offsets are compile-time asserted; state cookie and
alignment are checked before restore. The `fpu-core-test` host regression
covers clean defaults, alignment, x87 stack/control, XMM, MXCSR, state
isolation, invalid-state rejection and reset.

AVX/XSAVE are deliberately not enabled or claimed: ZEROOS does not set
CR4.OSXSAVE or XCR0 and uses only the legacy 512-byte FXSAVE64 contract. A
future extended-state implementation must discover the xstate mask and size,
initialize XCR0 safely on every CPU, and expand the per-task save/restore and
validation contract before enabling AVX instructions in user code.

### Kernel code is general-purpose-register only

Kernel C remains compiled with `-mgeneral-regs-only`; interrupt and scheduler
handlers must never borrow a task's live FP/SIMD registers. The production
exception is the small, audited FXSAVE64/FXRSTOR64 boundary in `kernel/fpu.c`.
The linked-image `kernel-simd-check` rejects compiler-generated x87/MMX/SSE/AVX
outside that boundary. A scheduler self-test uses explicit inline assembly in
one whitelisted probe to exercise the task state across cooperative yields
and timer preemption. In SMP boots, each FPU probe task is pinned to another
online CPU for a real cross-CPU migration while x87, XMM and MXCSR values are
live, then verifies its state after resuming. The migration marker is required
by the standard, four-vCPU, NX-disabled and fault-recovery QEMU gates. The
probe does not relax the policy for compiler-generated kernel C.

This is a correctness invariant, not an optimisation choice. Before the
flag was added, GCC `-O2` emitted about 1,800 SSE instructions across 131
kernel functions (constant materialisation, zeroing and copies). Any interrupt
or task switch whose code also used XMM silently replaced live values in the
interrupted task. The visible symptoms were intermittent SMP boot failures:
Ring-3 init code built with wrong immediates (`16 -> 0`, `12 -> 0xffffffff`,
giving ENOSYS/EFAULT from valid syscalls), and random IPC and storage
self-test failures. User Ring-3 images now use the normal x86-64 SSE2 ABI;
their architectural state is preserved by the per-task FXSAVE64 context.

## Per-CPU state

`struct cpu_local` is the ownership boundary for:

- logical CPU ID and APIC ID;
- interrupt nesting depth;
- interrupt count;
- scheduler epoch.

Records are statically allocated for the bounded supported CPU capacity.
`cpu_prepare_local()` reserves an AP record, while `cpu_mark_online()`
publishes its GS base only during the AP entry handshake. The AP then installs
its per-CPU GDT/TSS and IDT, enables its Local APIC state, and registers with
the TLB protocol before the SMP startup boundary acknowledges it. The BSP
waits only for a bounded interval, retries a failed AP at most once with a
new generation token, and removes failed APs from the TLB target mask before
entering BSP-only recovery. APs remain out of the BSP scheduler until
per-CPU scheduling and device-IRQ ownership have passed their own gates.

## Time source

The timer layer uses invariant TSC nanoseconds when the frequency and
invariant-TSC capability are available, with the PIT tick as a deterministic
fallback. The PIT remains the bootstrap clock-event source at 100 Hz. CMOS RTC
reads provide a wall-clock Unix-seconds sample; wall clock is never used for
scheduler deadlines.

## Interrupt controller boundary

`kernel/acpi.c` validates the Multiboot2 ACPI RSDP, RSDT/XSDT and MADT
checksum/length chains and records enabled processors, IOAPICs and interrupt
source overrides. `kernel/apic.c` probes the Local APIC MSR and version
register, maps validated controller MMIO pages after VMM initialization, and
publishes a timer-only LAPIC/IOAPIC route only after GSI and redirection
validation. The discovery record retains bounded processor, IOAPIC and
source-override descriptors, not just aggregate counts, so routing is built
from validated firmware records. A failed activation retains the 8259 PIC;
AP startup requires a usable LAPIC and validated MADT processor records, while
non-timer routes and per-CPU device-controller ownership remain separate gates.

## Security and failure policy

Unsupported or malformed capability data must produce an explicit diagnostic.
No code assumes that APIC, NX, invariant TSC, SMEP, SMAP or PCID exists. An
unsupported optional feature is disabled; page-table NX flags are conditional
on the probed capability; a missing mandatory FPU/FXSR/SSE/SSE2 baseline fails
CPU initialization before scheduler startup.

## Validation

The boot certification checks:

- CPU capability milestone;
- allocator and VMM W^X/overflow negative paths;
- synchronization try/bounded paths and rwlock operations;
- APIC/PIC capability report;
- timer clocksource report;
- generation-tagged AP acknowledgement, bounded retry, stale-token quarantine,
  failed-dispatch fault injection and TLB-mask recovery;
- AP CR0/EFER/CR3/IDT policy and shared-root invariants;
- scheduler priority, affinity and starvation-aging metadata;
- repeated QEMU scheduler/process stress boots;
- four-vCPU SMP startup and remote-shootdown certification;
- CPU hot-offline queue evacuation and AP parking certification;
- NX-disabled two-vCPU boot certification.

## Remaining Stage 1 boundary

Full IOAPIC IRQ ownership beyond the timer route, CPU hot-offline evacuation,
remote TLB-shootdown stress beyond boot certification, exact-head QEMU
validation of the new FPU context path, and supported-hardware multi-vCPU
validation remain required before claiming complete SMP hardware support.
The current Stage 1 workspace has host FPU regression evidence and wired guest
markers, but no QEMU boot result for this implementation. The TLB
request/acknowledgement contract and AP startup handshake are implemented and
fail closed when an AP cannot reach the published state. These capabilities
are deliberately isolated behind explicit gates rather than represented by a
fake single-CPU success path.
