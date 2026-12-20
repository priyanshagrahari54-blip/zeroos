# ZEROOS — Boot Chain and Firmware Edge-Case Policy (Section B)

This document defines the boot-chain and firmware edge-case policy that closes
Section B of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/bootpolicy.h` /
`userspace/desktop/src/bootpolicy.c` (`zd_bp_*`). It layers on the boot
specification (`docs/ZEROOS_MASTER/BOOT_SPEC.md`), the hardware specification
(`docs/ZEROOS_MASTER/HARDWARE.md`, `docs/ZEROOS_MASTER/ACPI.md`), the crash
forensics policy (`docs/ZEROOS_MASTER/CRASH_DUMP_FORENSICS_POLICY.md`) and
the certified boot exercise (`userspace/session/session.c` step 6r, milestone
`ZEROOS: boot chain and firmware edge-case policy passed.`). Freestanding,
fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM,
-16 EBUSY, -28 ENOSPC.

## 1. BIOS/legacy boot path

`zd_bp_set_boot_capabilities(in, bios_supported, uefi_supported)` records the
firmware capabilities (neither supported is refused -22) and
`zd_bp_select_boot_path` chooses the path: native UEFI where offered, else
the BIOS/legacy path when only that is present; no path at all is refused -2.
`zd_bp_boot_path` reports the selected path (`ZD_BP_PATH_BIOS` for a
BIOS-only system).

## 2. UEFI boot path

With UEFI offered the selector picks `ZD_BP_PATH_UEFI`, including a
UEFI-only system, and never treats a legacy-only or UEFI-only platform as a
failure.

## 3. Secure Boot behavior

`zd_bp_secure_boot_configure(in, enabled, require_signed)` records Secure
Boot state and the require-signed policy. `zd_bp_check_image(in, signed_image,
trusted_signer)` is used by the boot path to decide whether an image may
boot: under Secure Boot or require-signed, an unsigned image or one signed by
an untrusted signer is refused -3.

## 4. Unsigned-image failure behavior

An unsigned image (or an untrusted signer) never boots silently: it is refused
-3 and counted in `unsigned_refusals` (`zd_bp_unsigned_refusals`). With both
Secure Boot and require-signed off, an unsigned development image is allowed.

## 5. Unusual memory maps

`zd_bp_memory_map_add(in, base, length, type)` builds a memory map with
usable, reserved, ACPI-reclaim and firmware regions; zero-length, overflowing
or unknown-type entries are refused -22. `zd_bp_memory_map_validate` checks
every range and sums usable bytes and the highest address (refusing an empty
or malformed map -22), so fragmentary maps with holes and mixed types work.

## 6. Low-memory configurations

`zd_bp_memory_plan(in, required_bytes)` records usable/highest/above-4 GiB
bytes and flags `low_memory` when usable RAM is below
`ZD_BP_MIN_USABLE_BYTES` (16 MiB). A full desktop boot is refused -3 in a
low-memory configuration while the usable byte count is still recorded so the
boot can fall back to the minimal text recovery image.

## 7. More than 4 GiB memory

`zd_bp_memory_plan` sums the usable bytes above the 4 GiB boundary into
`usable_above_4g`, reported by `zd_bp_above_4g`, so a >4 GiB system is
recognised and planned correctly.

## 8. Large physical-address configurations

Memory-map validation and above-4 GiB accounting use 64-bit addresses, so
regions in a large physical address space (tested up to 46-bit addresses far
above 4 GiB) validate without truncation.

## 9. Missing framebuffer

`zd_bp_framebuffer_probe(in, present, format)` treats a missing framebuffer
as non-fatal: the boot enters the text-mode fallback (`text_mode_fallback`,
`zd_bp_in_text_fallback`) so panic output and the serial console remain
usable.

## 10. Framebuffer formats other than the primary target

`zd_bp_framebuffer_format_supported(format)` accepts the primary 32bpp linear
format plus 24bpp packed, 16bpp RGB565 and 32bpp BGRX; a supported non-primary
format draws normally, and an unsupported format falls back to text mode
rather than writing garbage to the screen. `zd_bp_framebuffer_format` reports
the detected format.

## 11. Missing ACPI tables and malformed ACPI

`zd_bp_acpi_probe(in, rsdp_present, checksum_ok, table_count)` treats a
missing RSDP, bad checksum or zero tables as non-fatal: the platform is
marked as having no trustworthy ACPI (return -2), `legacy_acpi_probe` is
recorded and the boot continues with legacy probing (PIC/PIT, no ACPI power
management). A valid RSDP validates cleanly.

## 12. APIC/x2APIC capability differences

`zd_bp_apic_configure(in, x2apic_capable)` enables x2APIC only where the CPU
advertises it and otherwise stays on xAPIC; `zd_bp_x2apic_enabled` reports
the choice.

## 13. Systems with one CPU

`zd_bp_cpu_topology(in, cpu_count)` accepts a single-CPU system as normal
(zero CPUs refused -22), with one online CPU and no AP startup required;
`zd_bp_ap_report` for a non-existent AP is refused -22.

## 14. Partial AP startup failure

`zd_bp_ap_report(in, cpu_id, started)` marks an AP online or records a failed
start; a partial AP startup failure never fails the boot — the system
continues with the CPUs that came online (`zd_bp_online_cpus`) and counts the
unstarted APs (`zd_bp_ap_failures`).

## 15. Watchdog behavior

`zd_bp_watchdog_configure(in, timeout_ms)` arms the watchdog with a non-zero
timeout (zero refused -22) and resets its kick count;
`zd_bp_watchdog_kick` counts kicks while armed and does nothing when unarmed.
The default timeout is `ZD_BP_WATCHDOG_DEFAULT_MS`.

## 16. Boot timeout/recovery behavior

`zd_bp_boot_timeout_check(in, elapsed_ms)` passes before the timeout and, at
or past `boot_timeout_ms`, deterministically triggers the recovery path
(return -3, `boot_recovery_triggered`); a zero timeout is refused -22.

## 17. Preserve panic information across reboot when safe

`zd_bp_panic_preserve(in, record, bytes)` stores a bounded panic record
(empty, over-cap or null refused -22) marked valid across a reboot;
`zd_bp_panic_available` and `zd_bp_panic_record` expose it to the next boot so
the panic forensics (`CRASH_DUMP_FORENSICS_POLICY.md`) can report it.

## 18. Kernel image cannot overlap boot modules or firmware regions

`zd_bp_kernel_range` records the kernel image range and `zd_bp_module_add`
the boot modules. `zd_bp_check_overlaps` refuses -3 and counts
`overlap_refusals` any kernel image that overlaps a reserved or firmware
region or a boot module (`zd_bp_check_overlaps` requires a kernel range and a
memory map, else -22).

## 19. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/bootpolicy.h`,
  `userspace/desktop/src/bootpolicy.c`.
- Tests: `userspace/desktop/tests/test_bootpolicy.c` (18 cases, suite
  `boot-chain-firmware-policy`: `test_bp_bios_boot_path`,
  `test_bp_uefi_boot_path`, `test_bp_secure_boot_behavior`,
  `test_bp_unsigned_image_failure`, `test_bp_unusual_memory_map`,
  `test_bp_low_memory_configuration`, `test_bp_memory_above_4g`,
  `test_bp_large_physical_addresses`, `test_bp_missing_framebuffer`,
  `test_bp_framebuffer_formats`, `test_bp_missing_malformed_acpi`,
  `test_bp_apic_x2apic_differences`, `test_bp_single_cpu_system`,
  `test_bp_partial_ap_startup_failure`, `test_bp_watchdog_behavior`,
  `test_bp_boot_timeout_recovery`, `test_bp_panic_preserved_across_reboot`,
  `test_bp_kernel_no_overlap`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_bootpolicy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6r; boot milestone
  `ZEROOS: boot chain and firmware edge-case policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_boot_chain_policy.py`, Makefile target
  `boot-chain-policy-test`.
