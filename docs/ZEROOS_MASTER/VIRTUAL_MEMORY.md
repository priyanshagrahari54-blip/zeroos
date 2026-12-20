# ZEROOS Virtual Memory

## Architecture

ZEROOS uses the x86-64 four-level paging hierarchy:

    Virtual address
          |
          v
        PML4
          |
          v
        PDPT
          |
          v
         PD
          |
          +---- 2 MiB huge page
          |
          v
         PT
          |
          v
       4 KiB page
          |
          v
      Physical memory

In the current x86-64 paging mode, the kernel's page-table code uses 2-MiB PDE mappings where `PS` is set and ordinary 4-KiB PTE mappings for fine-grained regions. See `kernel/vmm.c` and the architecture constraints below.

## Current implementation

- Creates a dedicated PML4 and switches CR3 to it.
- Builds missing paging levels from physical pages supplied by the allocator.
- Establishes a compact 2 MiB identity/direct mapping for the current 512 MiB bootstrap physical range.
- Keeps the first 2 MiB executable for the bootstrap/kernel image.
- Marks the remaining bootstrap RAM mappings non-executable.
- Supports 4 KiB map, unmap and software translation for isolated address-space objects.
- Automatically splits a 2 MiB mapping into a 4 KiB PT when a fine-grained mapping is requested.
- Tracks the root loaded in CR3, exposes an explicit kernel-root activation path and rejects destruction of the active address space.
- Kernel-root leaf changes account for shared kernel/identity/MMIO page-table subtrees and shoot down all online CPUs; per-address-space leaf changes shoot down when that root is active on any CPU.
- Uses a CR3 reload when changing a paging-structure level during huge-page splitting, so stale translations cannot survive the page-size transition.
- Removes parent entries and completes the required full-flush acknowledgement before returning empty private PT, PD and PDPT pages to the allocator; the root is retained until the address space is destroyed.
- Address-space destruction is an explicit success/failure operation; it rejects any active root, preflights owned leaf references, detaches the private user subtree, and only then releases frames and page-table pages.
- Explicit leaf mappings require a usable, currently allocated physical page, retain a frame reference and enforce W^X flags; active unmap releases the mapping reference only after page invalidation and all remote acknowledgements complete.
- W^X requests remain explicit when NX is absent, but the hardware NX bit is emitted only after CPUID capability detection so unsupported CPUs never consume it as a reserved bit.
- Each isolated address space tracks owned mapped pages and an explicit nonzero page ceiling; the process mapping wrappers use this counter for quota enforcement and cross-check it during teardown.
- Isolated user-range validation walks the space's own page tables and checks present, user and writable permissions without trusting the active kernel root.
- Validated supervisor MMIO pages can be mapped without pretending device registers are allocator-owned RAM; the reserved high-half MMIO window is used by the LAPIC/IOAPIC activation path and is unmapped on failed setup.

ZEROOS uses hierarchical x86-64 page tables rather than allocating a flat table for the unused virtual address space. Large mappings can reduce page-table depth and TLB pressure, but their benefit and safety depend on alignment, memory-type boundaries, and workload; they are not a universal optimization.

## Huge-page policy

ZEROOS does not blindly use 4 KiB pages for everything.

| Mapping | Policy |
|---|---|
| Kernel/bootstrap | 2 MiB where alignment/layout permit |
| Large contiguous regions | Prefer 2 MiB mappings |
| Fine-grained mappings | 4 KiB |
| Partial huge-page mapping | Split only the affected 2 MiB region |
| User address spaces | 4 KiB isolated mappings through process-owned quota wrappers |

The current page-size policy is implemented in `kernel/vmm.c`; it uses 2 MiB mappings only where the physical/virtual alignment and layout permit and splits mappings for fine-grained regions. The 1 GiB mapping path remains deferred. Benchmark any change on the supported target and preserve memory-type boundaries.

## TLB discipline

Changing a page-table entry without invalidating cached translations can leave the processor using stale mappings. ZEROOS tracks the active CR3 root. Because process roots share the kernel identity/direct-map and MMIO subtrees, mutations through the kernel root invalidate across every online CPU; private-space mutations invalidate when that root is active on any CPU. Active unmap clears the leaf, completes local INVLPG plus synchronous remote acknowledgements, and only then releases the mapping reference. Empty private table levels are detached and full-flush-acknowledged before their frames are freed. An inactive space can be destroyed only after an ownership preflight and only while no CPU has that root active; a CR3 switch away flushes its non-PCID translations.

The TLB service owns a sequence-numbered shootdown request and acknowledgement
protocol. The bootstrap CPU is registered locally; additional CPUs are refused
unless an IPI sender is installed, and a missing acknowledgement is a hard
failure rather than a silent stale-translation risk. The certification-only
pre-scheduler multi-CPU probe exercises a per-page sequence: prime a remote
translation, verify the mapping frame is still referenced in the remote handler
before acknowledgement, release/reuse that frame, install a different frame
without a second shootdown, and verify that the remote read follows the
replacement mapping. The test is implemented in `kernel/vmm.c` and `kernel/tlb.c`.
Its exact marker is required by the Build workflow's four-vCPU/NX-disabled guest
assertions and the Stage 1 certification contract; the shared boot milestone
file documents the marker but does not require it for production boots. The
full-flush marker remains an ordinary SMP boot milestone. These deterministic
startup assertions are not a substitute for repeated QEMU runs, address-space
concurrency stress, the ten-minute soak, or physical-hardware evidence.

## Current limits

Still intentionally not implemented:

- page-fault-driven demand allocation
- copy-on-write
- memory-mapped files
- swap/reclaim
- PCID/INVPCID
- prolonged SMP TLB shootdown/race/soak coverage beyond deterministic startup probes
- 1 GiB mapping policy
- user/kernel higher-half layout
- complete per-process VM lifetime integration and fault recovery

These are the next advanced VM layers, not replacements for the current page-table interface.
