# Lenovo G560 one-run hardware capture

## Dedicated ZEROOS diagnostic ISO

The repository now has a dedicated auto-start diagnostic image:

```bash
make g560-diagnostic-iso
```

The exact artifact path is:

```text
build-g560-diagnostic/zeroos.iso
```

In Codespaces, use the Explorer to open `build-g560-diagnostic/` and download `zeroos.iso`. The image boots straight into a bounded diagnostic path: CPU/memory/ACPI summary, read-only PCI identities and assigned BAR bases, boot framebuffer geometry, read-only Ironlake pipe/plane/GGTT snapshot, and transparent compatibility warnings. Its deterministic advisory rules object is size-checked below 1 MiB; it is **not a general AI model** and cannot find arbitrary bugs.

Safety: this diagnostic build skips PCI BAR sizing writes, skips Ironlake vblank-interrupt register setup, and halts before storage, network, input, scheduler, or desktop services are started. It does not write disks. It reports PCI storage-controller identities only; it deliberately does not issue disk commands. Modesetting and GPU submission are not attempted.

**Important capture limitation:** the ISO filesystem is read-only while booted, and ZEROOS currently has no USB mass-storage/filesystem write path. So a physical boot can display/mirror the report to its framebuffer and serial console, but cannot yet persist it to a drive. `make g560-diagnostic-qemu` saves `build-g560-diagnostic/diagnostics/qemu-serial.log`, but that is QEMU's virtual profile, not the G560. Persistent physical capture needs a separately approved output mechanism (for example, implementing USB storage safely or an external serial capture); this ISO does not silently write to an internal disk.

This capture is for a **physical Lenovo G560**. A Codespaces shell inventories the cloud VM, not the G560. The separate Linux host collector below is inventory-only: it does not write disks, run benchmarks, reset devices, change firmware, or install drivers.

## Output location

From a checkout of ZEROOS on the G560, the default output is:

```text
artifacts/hardware-profile/G560-<UTC timestamp>/
```

The main report is `hardware-inventory.txt`. EDID decoding/hex files are saved alongside it when available. The directory is created with owner-only permissions and the report files are created locally; no data is uploaded. Review the report before sharing it.

To choose another already-writable location (for example, a directory on a mounted data drive), pass it as the only argument:

```bash
sudo bash tools/collect_g560_hardware_profile.sh /path/to/already-mounted/data/G560-profile
```

This only writes files inside the specified directory. It does not format or select a disk. Do not point it at an unverified device path.

## One-run procedure

1. Use the physical G560's existing Linux installation or an already-prepared Linux environment. Do not run this from Codespaces if the goal is physical hardware information.
2. Ensure the repository/script is available on that system. For the most complete report, optional standard utilities are `pciutils`, `usbutils`, `dmidecode`, `edid-decode`, `smartmontools`, `acpica-tools`, `rfkill`, `alsa-utils`, and `util-linux`. The script still runs if some are missing and records which were unavailable.
3. Run once:

   ```bash
   sudo bash tools/collect_g560_hardware_profile.sh
   ```

4. Copy the printed output path and the whole `G560-<timestamp>` directory into the repository's `artifacts/hardware-profile/` in Codespaces (upload/download through the Codespaces UI is fine). Keep the raw copy private; inspect it before sharing.
5. Use the inventory to revise the hardware profile and target-specific driver plan. It is data collection, not a driver/hardware pass result.

## What it records

DMI product/board/BIOS identifiers (serial/UUID fields redacted); CPU/topology; memory and firmware memory map; PCI IDs, bound driver names, capabilities and resource ranges; USB IDs/topology; display connectors, supported modes and EDID; storage model/interface/capacity; network-controller identities without IP/MAC addresses; audio controller and ALSA device listing; power/battery/thermal sensor presence; ACPI table names/sizes/hashes; relevant kernel messages; and missing-tool notes.

## Limits and privacy

- Hardware hidden by firmware, disabled in BIOS, inaccessible without a vendor tool, or not exposed by the running OS may be absent. The script cannot recover every firmware register, undocumented panel signal, GPU microcode behavior, or proprietary sensor reading.
- A report from a virtual machine is not a G560 profile. Verify the DMI model and virtualization section before using it.
- Machine serial/UUID/asset-tag fields and MAC addresses are redacted on a best-effort basis. Review the file manually for personal identifiers before uploading it. The collector does not gather passwords, Wi-Fi keys, IP addresses, or user files.
- This report cannot certify ZEROOS drivers. It only inventories what the host OS exposes. Physical ZEROOS boot/display/input/storage testing remains a separate gate.
- This procedure does not instruct the user to create or erase boot media. If no Linux environment is already available, choose and confirm a safe boot method and exact target device before any USB-writing instructions.
