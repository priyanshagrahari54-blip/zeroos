# Lenovo G560 (`20042` / BIOS `29CN38WW V2.15`) — Stage D4 Bring-Up Runbook

Current software baseline: **63/63 hardware cores PASS** + **10/10 unified boot selftest (`mask=0x3ff` / `1023`)** (`build/zeroos.elf` ≈ `838 KB`, `kernel-simd-check: PASS`, `verify_multiboot2: PASS`).

> **Honest Gate:** Physical Stage D4 verification **cannot** run in a cloud sandbox because no real `P6100` laptop or ISO tools (`grub-mkrescue`/`xorriso`/`mtools`/`qemu-system-x86_64`) exist here. Run the steps below on a real Linux or WSL2 PC + your Lenovo G560 (`20042`).

## 1. Install ISO Tools (Linux / WSL2)
```bash
sudo apt-get update && sudo apt-get install -y grub-pc-bin grub-common xorriso mtools python3
```

## 2. Build & Verify Bootable Live ISO
```bash
tools/install/g560_live_usb.sh --build-only
```
This builds `build/zeroos.elf` + `build/zeroos.iso`, verifies Multiboot2 (`1024x768x32`) + El Torito ISO structure, and saves `build/zeroos.iso.sha256`.

## 3. Dry-Run & Flash Removable USB Safely
```bash
# Replace /dev/sdX with your EMPTY USB pen drive (never /dev/sda / ST9500325AS!)
lsblk -o NAME,SIZE,MODEL,TRAN,RM,TYPE,MOUNTPOINT
tools/install/g560_live_usb.sh --flash /dev/sdX --dry-run
sudo tools/install/g560_live_usb.sh --flash /dev/sdX
```
The flasher is **fail-closed**: it refuses partitions, internal disks (`RM=0` & non-USB), and mounted devices.

## 4. Boot Lenovo G560 (`20042`) & Capture Log
1. Keep **SATA Mode = AHCI** in BIOS (`F2`).
2. Insert USB → power on → press **`F12`** (Boot Menu) → choose USB HDD.
3. Capture serial log (`115200 8N1`) OR take clear phone photos of the boot log / desktop.
   - Safe fallback flags if a device misbehaves: boot with `safe_mode` or `g560=0` (skips live HW bind cleanly).

## 5. Automated Pass/Fail Check on Real Log
```bash
python3 tools/g560_serial_verify.py /path/to/g560_boot.log
python3 tools/g560_serial_verify.py /path/to/g560_boot.log --json
```
Checks **11 required** milestones (`foundation`, `cpu_caps`, `pmm`, `acpi`, `smp`, `igpu_bind`, `ahci_bind`, `hda_bind`, `ehci_bind`, `lan_bind`, `hw_complete`), **16 optional** live DMA/engine checks (incl. `CX20585` `14f1:5069`, HDMI `8086:2804`, `r8169-lite`, `HM55 EHCI`, `ST9500325AS` `sata_disks>=1`, desktop paint, and **`drv_selftest10`: `G560 drv selftest PASS 10/10 mask=1023`**), and **4 fatal guards** (panic, fault, HW timeout, DMA failure).

## 6. Post-Boot Silicon Proofs (Required Before Unlocking EC Writes)
- [ ] `i915` `8086:0046`: verify native `1366x768` + HDMI `8086:2804` EDID hotplug & dual-pipe.
- [ ] `CX20585` `14F1:5069`: speaker/headphone jack sense + mic capture + HDMI audio route.
- [ ] `RTL810xE` `10EC:8136`: live link up + DHCP lease + ping.
- [ ] `EHCI` `8086:3B3C/3B34`: USB pen drive (`FAT32/exFAT`), USB mouse, Android `RNDIS/ECM`, `XInput`.
- [ ] `ETD0600`: IRQ12 cursor, 2-finger inertia scroll, tap-and-drag.
- [ ] `ST9500325AS`: read-only SMART/NCQ probe passes cleanly (no resets).
- [ ] `EC0` `0x66/0x62`: read-only thermal curve verified under load **before** ever changing `ec_g560_write_allowed()`.
- [ ] `S3` sleep/resume cycle + `Fn` brightness/volume keys.
- [ ] Optional Wi-Fi: supply valid user-owned `brcmsmac` firmware blob (never spoofed).

Bring back the captured `g560_boot.log` (or photos) here and every real-silicon issue found will be fixed against exact register output.
