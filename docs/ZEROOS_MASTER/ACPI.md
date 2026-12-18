# ZEROOS ACPI and Interrupt-Topology Discovery

## Scope

ZEROOS consumes ACPI only as a validated firmware description during the
bootstrap phase. It does not treat a discovered table as permission to enable
an interrupt controller. The active Stage 1 delivery backend remains the
8259 PIC until all MMIO and routing ownership contracts are installed.

## Discovery path

`acpi_discover(multiboot_info)`:

1. bounds-checks the Multiboot2 information block and tag walk;
2. prefers a valid Multiboot2 ACPI-new RSDP tag and falls back to ACPI-old;
3. validates the RSDP signature, revision, length and checksum;
4. validates the RSDT/XSDT physical window, header, length and checksum;
5. locates and validates the `APIC` MADT;
6. validates every MADT record boundary and minimum record size;
7. retains bounded processor, IOAPIC and interrupt-source-override records.

All firmware addresses consumed by this early parser must be below the
bootstrap identity-map limit. Higher addresses are rejected rather than
accessed through an assumed mapping. A missing or malformed ACPI handoff is
reported in `struct acpi_info.error` and leaves the explicit PIC fallback
available.

## Retained topology

The immutable discovery record contains:

- enabled Local-APIC processor records;
- IOAPIC ID, MMIO address and GSI base records;
- legacy IRQ to GSI source overrides and polarity/trigger flags;
- MADT Local-APIC address and flags;
- physical addresses of the validated RSDP and MADT;
- bounded aggregate counts and an error code.

The arrays have fixed supported bounds. Exceeding a bound fails MADT
validation, so firmware cannot cause an unbounded allocation or silent record
truncation.

## Activation boundary

The parser remains observation-only: it never programs firmware-described
hardware. After the kernel VMM is live, `apic_init()` maps the validated LAPIC
and IOAPIC pages into a reserved supervisor MMIO window, validates the LAPIC
and IOAPIC version registers, and retains the mappings only when all accesses
are within the discovered topology. `apic_activate_timer()` then owns the
narrow first activation boundary, after which the SMP layer may use the LAPIC
for validated INIT/SIPI and IPI delivery:

- it resolves the PIT IRQ through the MADT source-override table;
- programs one masked IOAPIC redirection to the bootstrap LAPIC;
- enables the LAPIC with a known spurious vector and task-priority state;
- unmasks the timer only after the destination and trigger fields are valid;
- masks the legacy PIC before publishing the LAPIC/IOAPIC backend state.

If any timer-route validation fails, activation is not published and the PIC
remains the safe backend. AP startup is attempted only when a valid MADT
contains additional enabled processors and the Local APIC path is usable; the
trampoline, per-CPU setup and TLB registration must all acknowledge before an
AP is published. Each AP gets one bounded retry with a generation token; a
late trampoline from an older generation is quarantined, and a failed-dispatch
fault boot verifies the retry path. A failed AP is removed from the TLB target
mask and remains offline while the BSP continues in an explicitly reported
degraded mode. Non-timer legacy IRQ
routing, per-CPU device-controller state and full rollback for a future
multi-route transition remain separate Stage 1 gates.

## Power management: ACPI S5 soft-off and reset

`kernel/power_core.c` is the pure, host-tested core; `kernel/power.c` owns the
firmware acquisition and the real port I/O.

**Acquisition.** The RSDT/XSDT walk in `acpi_discover()` already validates
every table it visits; it now also records the physical address and length of
the FADT (`FACP`). The FADT is optional: a missing or malformed entry before
the MADT still fails the scan exactly as before, while an unrelated bad entry
after the MADT is skipped because it only powers shutdown. `power_init()`, run
after the VMM is live, parses the FADT and follows its DSDT pointer to the AML
table containing `_S5`. Tables below the 512 MiB direct-map limit are read
through the identity map; a table above it is mapped into a dedicated slice of
the supervisor MMIO window (`VMM_MMIO_BASE + 0x50000000`, clear of the APIC,
PCI BAR and framebuffer mappings) and unmapped after the parse.

**Parsing (fail-closed).**

- FADT: signature `FACP`, declared length in `[0x74, available]`, checksum 0;
  PM1 control block length byte must be 2 or 4; PM1a control block is
  required, PM1b optional; a valid 64-bit I/O-space GAS supersedes the 32-bit
  legacy field; the reset register is used only when `RESET_REG_SUP` (bit 10)
  is set and its GAS is I/O space with a usable width; hardware-reduced ACPI
  (bit 20) is recorded and refuses S5 planning because there is no PM1 block.
- DSDT: signature `DSDT`, declared length and checksum validated, then a
  bounded AML scan for `NameOp` + `_S5_` + `PackageOp`, a real PkgLength
  decoder (1–4 byte forms) and integer operand decoding. Both package forms
  ACPICA accepts are handled: one integer selects PM1a from byte 0 and PM1b
  from byte 1; two or more integers select them element-wise. A sleep type
  above 7 (the 3-bit `SLP_TYP` field) is rejected.
- The embedded `zeroos_power_core_self_test()` exercises parser, AML scanner,
  planner, refusal cases and executor against synthetic tables on every boot
  and in `make hardware-core-test` (`tests/power_core_test.c`, 57 checks).

**S5 plan.** ACPICA parity: PM1 control is always a 16-bit register access
(`ACPI_PM1_REGISTER_WIDTH`), `SLP_TYP` is bits 10..12 and `SLP_EN` is bit 13.
The plan writes `SLP_TYP` first with `SLP_EN` clear, then `SLP_TYP|SLP_EN`,
PM1a before PM1b in each phase (at most four writes). The two-phase order lets
a chipset settle the type before asserting the enable, and is what the
QEMU/SeaBIOS `PM1a_CNT_BLK=0x604`, `_S5=(0,0)` tables produce as
`0x604 <- 0x0000`, then `0x604 <- 0x2000`.

**Power-cut boundary.** The `SLP_EN` write ends the CPU's execution: both
firmware and QEMU leave the guest loop at that port write, so nothing after it
is guaranteed to run. The certification marker that gates the S5 test is
therefore emitted *between* the two phases, not after the whole plan:
`zeroos_power_plan_split_s5()` returns the prefix length (every write before
the first `SLP_EN` write) and `zeroos_power_execute_split_s5()` issues the
prefix, calls the marker callback, then issues the `SLP_EN` tail. Logging the
marker after the full plan was a race with the power cut and is why the first
CI run of the gate failed.

**Reset plan.** The FADT reset register when declared and usable, otherwise
the 8042 keyboard-controller pulse (port `0x64`, value `0xFE`).

**Shutdown sequence.** `power_shutdown()` runs in task context only (the
quiesce step blocks on page-cache writeback completions):

1. `pc_sync_all()` flushes every dirty page;
2. `vfs_sync_clean_all()` asks each filesystem for a clean commit — ZJFS
   commits the running transaction and retires the journal so the next mount
   sees a `CLEAN` superblock instead of replaying;
3. `nvme_shutdown_all()` quiesces NVMe controllers;
4. the plan is issued with interrupts disabled and the CPU halts.

Callers reach it through `ZEROOS_SYS_POWER` (action 0 = power-off, 1 = reboot,
2 = capability query; transitions require uid 0). The Ring-3 shell exposes
`power` (status), `shutdown` and `reboot`.

**QEMU gate.** Most boot gates pass `-no-shutdown` and accept a timeout,
because the production desktop is long-lived. Two gates are the exception:

* **S5 power-off.** `make iso-poweroff` builds the certification image with
  `ZEROOS_TEST_POWER_OFF`, whose monitor task requests S5 once every milestone
  and both auxiliary tasks finished, and `tools/poweroff_test.sh` boots it
  without `-no-shutdown`. QEMU must exit on its own (status 0); a timeout is a
  failure. The serial log must show the power-core self-test, the S5 trigger,
  the storage quiesce line and the plan-issued line, in that order, with the
  plan-issued line as the final serial output before the SLP_EN write
  terminates the emulator.
* **Reboot during active work (section AF).** `make iso-reboot-active` builds
  the certification image with `ZEROOS_TEST_REBOOT_ACTIVE`. Once every
  milestone and both auxiliary tasks finished, the monitor arms one unit of
  active work in each class (a queued write on a paused ramdisk, an
  undelivered IPC message, an in-flight scanout present), runs
  `shutdown_prepare()`, verifies the `io_abandoned`/`ipc_abandoned`/
  `gpu_abandoned` report, and then requests a real platform reset. QEMU runs
  with `-no-reboot` (no `-no-shutdown`), so the guest reset ends the emulator
  with status 0; a timeout means the reset plan was never issued and fails the
  gate (`tools/reboot_active_test.sh`,
  `tools/test_reboot_active_gate_fail_closed.py`).

Physical G560 S5 hardware validation remains a separate gate: the state here is
QEMU-certified, not hardware-validated.

## Diagnostics and validation

Boot diagnostics report MADT validity, enabled processor count, IOAPIC count,
source-override count and the parser error code. The boot invariant rejects a
record marked valid unless it has a MADT, a Local-APIC address and at least one
enabled processor. The QEMU gate also requires an explicit timer-routing
outcome, whether validated LAPIC/IOAPIC activation succeeds or the legacy PIC
fallback is retained. Supported-hardware validation must still cover missing
ACPI, malformed checksums, truncated records, multiple IOAPICs and source
overrides before broader APIC activation is production-ready.
