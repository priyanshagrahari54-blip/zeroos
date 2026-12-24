# ZEROOS Hardware Architecture

## Supported-device matrix (Stage 4 baseline)

| Area | Detected / implemented | Operational support | Unsupported / explicitly unclaimed |
|---|---|---|---|
| x86-64 CPU, RAM, serial, PIT/PIC | Yes | Boot, memory management, diagnostics, timer | Other architectures |
| ACPI RSDP/root/MADT | Validated discovery | Interrupt topology discovery and existing APIC path; bounded thermal-zone policy core (`thermal_core`) with fault-injection response proven in the `ZEROOS_TEST_THERMAL_PROBE` guest gate (`make iso-thermal-probe`; WARNING continues, CRITICAL drives controlled S5) | AML thermal zone/sensor driver (no hardware sensor feeds the policy; injection is test-only), ACPI battery, suspend/resume |
| PCI segment 0 | Mechanism #1 scan, identity/class, BAR sizing (not display class), bounded capabilities incl. MSI/MSI-X/PCIe; typed resource interval registry (standalone) | Claimed AHCI/NVMe functions: decoding + bus mastering, uncached NX BAR mapping, MSI/MSI-X activation. All others remain unbound. Driver lifecycle core (`driver_core`) with supervisor failure isolation proven in the `ZEROOS_TEST_DRIVER_ISOLATION` guest gate (`make iso-driver-probe`): heartbeat-stall detection, FAILED isolation with full resource release, restart, witness-task continuity (cooperative failure contract only) | ECAM/MCFG, other segments, BAR assignment, overlap validation of BARs against the resource map, surprise-removal hotplug, force-termination of a wedged kernel task (no task-kill API exists), MMIO/DMA fault containment |
| DMA/IOMMU | No IOMMU backend | Owner-scoped DMA map/unmap API contract with bounded mapping tokens and teardown refusal while mappings remain | Hardware translation/cache-coherency implementation, bounce buffers, isolation/domain setup, device reset integration |
| USB/input/display/audio/network | Event-driven bounded `netif` Ethernet frame queue with required caller-provided IRQ-safe lock callbacks; PS/2 keyboard + mouse (i8042, IRQ1/IRQ12, set-1 decode + 3-byte aux packets → input queue → INPUT_POLL/WAIT); no USB HCD | Descriptor framing validator; fixed-capacity input queue/registry; bounded audio ring; display mode validator; Ethernet/VLAN and ARP framing parsers; IPv4 validation; bounded IPv6 extension-header parsing (Hop-by-Hop, Routing, Fragment, AH, Destination; no ESP, jumbograms, or reassembly); default-deny IPv4 policy and bounded flow tracking/routes; UDP framing; host-tested bounded IPv4 UDP ingress dispatcher with destination checks, default-deny firewall policy and checksum verification; bounded owner-tagged UDP endpoint/receive-queue table with generation handles (no syscalls); checked IPv4/UDP Ethernet transmit builder with DF, IPv4 and UDP checksums via caller-resolved next-hop MAC; host-tested IPv4 ARP request/reply validation/builders and fixed-capacity expiring neighbor cache that admits replies only for outstanding, matching local requests (not connected to a NIC or transmit path); limited TCP connection-state helper/timeouts, DHCP lease-state machine and option parsing, DNS message validator; lifecycle/resource cleanup state machine | Mouse wheel/extended aux protocols (4-byte/ID-prefixed), HID decoding, USB HCD/device enumeration, audio device driver (AC97 playback DMA timing is measured only by the `ZEROOS_TEST_AUDIO_PROBE` guest gate, `make iso-audio-probe`; capture unmeasured), DMA engine, display scanout/GPU, NIC, Wi-Fi adapter/driver (kernel driver core `wifi_core` exists with tested-only claim gating and explicit capability reporting, guest-proven by the `ZEROOS_TEST_WIFI_PROBE` gate `make iso-wifi-probe` to claim zero adapters; QEMU 8.2-10.0 has no WLAN device model to test one against, so no adapter is bound or supported), IPv6 sockets and user-visible POSIX/BSD socket syscalls, DNS/DHCP live services, ARP/neighbor lookup integration with a NIC/transmit path, routing integration |
| Storage (Stage 3) | AHCI (SATA disks) and NVMe (namespace 1) drivers | MSI/MSI-X completion, NCQ / multi-queue, timeouts, retries, controller reset with in-flight drain, cooperative removal; GPT; ZJFS journaling filesystem; page cache; file syscalls; see STORAGE.md | Legacy IDE/ATAPI, port multipliers, AHCI INTx (polled fallback only), NVMe multi-namespace, TRIM, IOMMU isolation |

## PCI observation contract

`pci_init()` (`kernel/pci.{h,c}`, run once by the storage manager) scans the
256 buses and 32 slots of legacy configuration mechanism #1 on segment 0,
respecting multifunction headers, into a fixed table of
`ZEROOS_PCI_MAX_DEVICES` (64) functions. Overflow is counted and logged, never
silent. For each function it records:
- identity and class, and the INTx line and pin;
- MSI, MSI-X and PCIe capability offsets, from a walk bounded at 48 entries
  so a cyclic list terminates;
- BAR base, size and type. BARs are sized with I/O and memory decoding
  disabled and restored immediately afterwards.

Display controllers (class 03h) are **not** sized, because their
framebuffer is live (`kernel/fb.c`). Their BAR bases are recorded
read-only and cannot be mapped through `pci_map_bar()`.

Every class-01h function is logged (`PCI storage …`). Discovery alone
changes nothing else. Only a driver that claims a function (currently AHCI
and NVMe, Stage 3) enables decoding and bus mastering
(`pci_enable_device`), maps BARs uncached/NX into the kernel MMIO window
(`pci_map_bar`), and programs MSI or MSI-X targeting the BSP LAPIC.
Unclaimed devices, including legacy IDE, stay unbound. PCIe ECAM and
nonzero segments are not supported.

The Stage 4/5 branch briefly had a separate observation-only
`pci_enumerate()`/`pci_inventory` API. When the branches were merged, it
was folded into this single PCI subsystem, so there is exactly one owner
of configuration space.

Known gaps (PARTIAL):
- BAR ranges are not yet validated for overlap against the
  physical-memory/resource map before mapping. Firmware-assigned addresses
  are trusted, and no BAR is ever reassigned.
- Generic discovery sizes BARs without first quiescing the device. It
  disables decoding only for the brief sizing window.
- DMA runs without an IOMMU. The storage drivers DMA only into
  kernel-owned pages that they allocate and free, so a malicious or
  faulty device is not contained.
- MSI/MSI-X is enabled only by drivers that claim a device. Everything
  else stays disabled.

## Driver lifecycle and safety boundary

Future drivers must implement DISCOVER → MATCH → PROBE → RESOURCE ACQUIRE →
DMA/IRQ SETUP → INITIALIZE → REGISTER → SERVE → ERROR RECOVERY → SUSPEND →
RESUME → REMOVE → CLEANUP. Each acquired resource has one owner and one
release path. Unsupported hardware is reported unbound; no universal hardware
support is claimed. Device-specific execution belongs behind stable interfaces,
not in desktop policy.

## Existing boot target

The current target is x86-64 under GRUB/Multiboot2, with serial COM1, physical
page discovery/allocation, x86-64 virtual memory, IDT/ISR entry, 8259 PIC,
PIT, ACPI RSDP/root/MADT validation, and the bounded APIC/SMP functionality
documented in `ACPI.md`. QEMU and physical-device certification are distinct;
no real-hardware certification is implied by compilation.
\n\n## 10-stage hardware alignment\n\nHardware certification is evidence-gated. The Lenovo G560 class is the reference low-resource profile, but exact CPU, RAM, GPU, display and network adapter must be detected per machine. Native 1366x768 is the reference display target; 1080p source playback is a capability test, not a panel-resolution claim. Network throughput is recorded from the actual adapter/link. Thermal, power, HDD, memory-pressure and long-duration results must be recorded in the validation matrix.\n\nDo not convert detection, enumeration or host tests into support claims. Controller/gamepad support is claimed only for tested devices: the kernel controller core (Stage 8, scope re-authorized 2026-12-17) registers devices fail-closed and claims a controller only when it is registered, tested and connected, with input reports from unclaimed devices refused; production claims zero controllers until a real gamepad passes guest/hardware testing (see kernel/controller_core.h).\n
## Measuring a physical G560 (evidence producer)

The schema-v1 G560 benchmark (`tools/g560_benchmark.py`) is producer-less
without the collection path below; nothing in it may be filled from
examples. To collect a run on a real Lenovo G560 (2048 MiB profile):

1. Build the measurement image (`make iso-g560-measure`) and boot it on
   the machine with serial logging. The guest probe
   (`kernel/g560_measure_probe.c`, `ZEROOS_TEST_G560_MEASURE_PROBE` only)
   waits for the session-launch marker, prints boot time and raw
   managed-page counts, samples zone-0 idle temperature once per second
   for 60 s, prints a settled-desktop page reading, then powers off.
2. Run `tools/g560_hardware_report.py` on the machine (any OS) to produce
   the inventory JSON.
3. Assemble the operator JSON (run identity, device attestations the
   inventory cannot supply, operator-rig measurement sections, artifact
   paths) and run `tools/g560_collect.py` with the serial log, inventory,
   operator JSON, kernel ELF and ISO. It merges sources, refuses any
   missing/conflicting/gapped input (exit 2, no report retained), hashes
   the five raw artifacts, binds commit/tree/ELF/ISO hashes, and writes
   `g560_measurements.json` only after the benchmark validator accepts it.

Honesty boundary: zone-0 temperatures count only when a genuine sensor
reading exists (`temp_mc != 0`). No production path feeds
`thermal_report()` yet, so on current kernels the probe reports gaps and
the collector refuses that data. The QEMU guest gate
(`tools/g560_guest_test.sh`) proves probe execution only. Passing targets
yields `TARGETS_PASS_NOT_CERTIFIED`, never certification; the collector
cannot authenticate that inputs came from real hardware.
