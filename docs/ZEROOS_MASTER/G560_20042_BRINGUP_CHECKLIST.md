# Lenovo G560 (`20042` / `29CN38WW V2.15`) — Physical Live USB Bring-Up & Serial-Log Checklist

Use this checklist when flashing and booting ZeroOS on real G560 hardware to convert declared Stage 10 targets into **measured** silicon sign-off. Zero PII should ever be pasted into commits or PR logs.

## 0. Pre-Flight Build & USB Prep (host Linux/WSL with `nasm` + `grub-mkrescue`)
- [ ] `make elf && make iso` (requires `nasm`, `grub-mkrescue`, `xorriso` — not installed inside the cloud sandbox)
- [ ] Flash `build/zeroos.iso` to FAT32/raw USB: `sudo dd if=build/zeroos.iso of=/dev/sdX bs=4M status=progress conv=fsync`
- [ ] Connect optional USB-to-serial / BIOS serial capture if available, or photograph early VGA boot screen.
- [ ] BIOS `29CN38WW`: set **Boot Priority = USB**, keep **AHCI mode enabled** (`8086:3B29`).

## 1. Early Boot & Memory Map
- [ ] Multiboot2 magic accepted; `build/zeroos.elf` loads cleanly above 1 MB.
- [ ] Confirm usable RAM ≈ `1.87 GB` (`2.00 GB` single-channel DDR3-1066 installed).
- [ ] Confirm ACPI tables detected (`LENOVO` / `CB-01`):
  - `PM1a_CNT = 0x404`, `_S5_ = 0x07`
  - `HPET = 0xFED00000`, `MCFG = 0xE0000000`, `IOAPIC = 0xFEC00000`
- [ ] Confirm APIC + SMP brings up **2C/2T** Pentium P6100 (`CPUID 0x00020655`, patch `0x02`).

## 2. Read-Only EC0 Thermal & Power Check (`0x66/0x62`)
- [ ] Verify non-destructive reads only (do NOT write unknown EC offsets):
  - `0x9F.1` `LIDS` (lid state toggles on close/open)
  - `0xA3.5` `ADPT` (AC adapter plugged/unplugged)
  - `0xB5` `CDTS` → `TZ00._TMP = 2732 + CDTS * 10` (sensible room/load °C)
  - `0xB9` `BRTS` (brightness index)
  - `0xC1..0xD7` battery voltage/current/charge%

## 3. Input — Elantech `ACPI\ETD0600` (`i8042` / IRQ12)
- [ ] Keyboard `ACPI\PNP0303` types cleanly.
- [ ] Run non-destructive `ETD0600` FW probe (`0x41U`) and record printed FW version bytes.
- [ ] Opt-in v3 IRQ12 hookup (`0x42U`): verify single-finger cursor move, left/right tap, and clean fallback to PS/2 relative mode if packets desync.

## 4. Audio — Intel HDA `8086:3B56` + CX20585 `14F1:5069`
- [ ] Verify BAR0 `0x98400000`, IRQ22, CORB/RIRB reset OK.
- [ ] Confirm CX20585 pin scan (`0x57U` / `0x58U`) finds speaker, headphone jack, internal mic, and HDMI `8086:2804` (`def_dev=0x05U`).
- [ ] Verify **4 × 10 ms BDL refill bridge** plays a clean 48 kHz stereo test tone with zero clicks/underruns.
- [ ] Plug/unplug 3.5 mm jack → confirm jack-sense unsol event switches speaker ↔ headphones cleanly.

## 5. Display, Ironlake Gen5 (`8086:0046`) & `Z-VideoFPS`
- [ ] Confirm native mode `1366×768@59Hz` on BAR0 `0x90000000` / BAR2 `0x80000000`.
- [ ] Measure `zmem_rdtsc_read()` cycles for full `1366×768` `zmem_fast_fill32()` vs dirty-rect `zmem_copy_dirty_rect32()`.
- [ ] Test `Z-VideoFPS` playback:
  - `720p60` H.264: expect smooth (`ILK_DECODE_HW_GUARANTEED`).
  - `1080p30` H.264: expect smooth (`ILK_DECODE_HW_GUARANTEED`).
  - `1080p60` H.264 on 2 GB single-channel RAM: expect honest fallback (`ILK_DECODE_UNSUPPORTED_SW_ONLY`).
  - Verify DRM streams remain cleanly refused (`refusals_drm++`, zero bypass).

## 6. Storage & Network
- [ ] AHCI `8086:3B29` enumerates `ST9500325AS` 500 GB SATA-2 HDD (read-only first before any writes).
- [ ] Realtek `RTL810xE` (`10EC:8136`, BAR2 `0x92410000`, IRQ18): link up + DHCP lease + ping.
- [ ] Broadcom `BCM4313` (`14E4:4727`): record PCI BAR detection (firmware blob remains external).
- [ ] Dual RMH EHCI (`8086:3B3C`/`3B34`, 0 UHCI): USB flash drive + external mouse + optional USB BT `0xE0/0x01/0x01` earbuds dongle enumerate.
- [ ] Bluetooth Earbuds check (`zbt_core`): scan RMH EHCI (`8086:3B3C`/`3B34`) for the **internal USB Bluetooth daughterboard** (working on Win11; `EC0.BTPS` `0xB8`, VIDs like Broadcom `0x0A5C`, Foxconn `0x0489`, Atheros `0x0CF3`, Realtek `0x0BDA`, CSR `0x0A12`) or an external `0xE0/0x01/0x01` dongle; verify HCI `RESET (0x0C03)`, Swift Pair toast, L/R/Case battery, and A2DP SBC packet bridge (`136 B` L2CAP+RTP+SBC). Record exact `USB\VID_XXXX&PID_YYYY` from Win11 Device Manager if useful.

## 7. Optional Windows RWEverything MSR Reads (for CPU/MTRR Lock)
Record these 5 hex values from the G560 under Windows/RWEverything (no personal serials/MACs):
- [ ] `MSR 0x1FC` (POWER_CTL)
- [ ] `MSR 0x1A2` (TEMPERATURE_TARGET / TjMax)
- [ ] `MSR 0x1A0` (IA32_MISC_ENABLE)
- [ ] `MSR 0xCE` (PLATFORM_INFO)
- [ ] `MSR 0x277` (IA32_PAT)

## 8. Power Off Test
- [ ] Confirm ACPI `_S5_` write to `PM1a_CNT (0x404)` powers machine off cleanly with no hang.
