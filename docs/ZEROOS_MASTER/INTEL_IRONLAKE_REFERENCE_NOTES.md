# Ironlake GTT / display references

This note records the external references used for the bounded, read-only Gen5
GGTT snapshot. It does not certify this implementation on the G560.

## Primary hardware references (official Intel PRMs)

Intel's official public Programmer's Reference Manuals landing page:

- https://www.intel.com/content/www/us/en/docs/graphics-for-linux/developer-reference/1-0/intel-core-processor-2010.html
- **Volume 1 Part 2: Graphics Core — MMIO, Media Registers & Programming
  Environment**: https://cdrdv2-public.intel.com/690952/ilk-ihd-os-vol1-part2r2.pdf
  (GTT, memory mapping, graphics address spaces and programming model).
- **Volume 3 Part 2: Display Registers — CPU Registers**:
  https://cdrdv2-public.intel.com/690959/ilk-ihd-os-vol3-part2r2.pdf
  (display mode-set sequence, pipes, planes, interrupts and registers).
- **Volume 3 Part 3: PCH Display Registers**:
  https://cdrdv2-public.intel.com/690960/ilk-ihd-os-vol3-part3r2.pdf
  (PCH PLL, FDI, transcoder, ports and panel power sequence).

The official Volume 3 Part 2 has now been retrieved and parsed. Its mode-set
sequence shows that a complete PCH-driven modeset involves coordinated PCH
clock/FDI setup and training, CPU pipe/plane programming, PCH transcoder and
port setup, and panel power/backlight sequencing. That is why a casual write to
pipe timing or surface registers is not a safe complete modeset. These are the
generation-specific sources; later-generation register layouts are not
substituted for Ironlake.

The Intel PRMs identify themselves as Creative Commons Attribution-NoDerivs.
This repository records technical facts and implements its own code; it does
not copy or adapt PRM text or figures.

## Cross-check against established driver implementation

Linux v6.1 legacy Intel GTT implementation:

- https://github.com/torvalds/linux/blob/v6.1/drivers/char/agp/intel-gtt.c
- `i9xx_setup()` uses a 512 KiB MMIO register map and selects the Ironlake
  GGTT alias at `GTTMMADR + 2 MiB` (`gen == 5`).
- `i965_gtt_total_entries()` decodes the PGETBL_CTL size field and recognizes
  128 KiB, 256 KiB, 512 KiB, 1 MiB, 1.5 MiB and 2 MiB table sizes.
- `i965_write_entry()` encodes physical address bits 35:32 in PTE bits 7:4.

The local implementation uses those layout facts only to make a **read-only**
GTT snapshot on the exact matched G560 subsystem/revision. It reads the live
PGETBL_CTL, validates the declared size before mapping, then checks every PTE
covering each active plane's `stride × source-height` scanout span. The snapshot
reports required/valid PTE counts and the first physical page. It never writes
PGETBL_CTL, GGTT PTEs, plane surfaces, pipe timing, or other modeset registers. Linux code was consulted as a
reference; no Linux driver source was copied into this repository.

## Limits

- PCI display BAR sizing remains disabled; the mapping is a fixed, documented
  BAR0 subwindow and does not establish the BAR's full assigned length.
- Unknown/disabled table size, inactive/missing hardware, invalid PTE, or an
  unavailable mapping is reported as unavailable rather than guessed.
- Build and host tests validate arithmetic and ABI layout only. No physical
  G560 register readback, GGTT scanout validation, modeset, GPU submission, or
  page flip has been tested.
