# Lenovo G560 (Model 20042) Verified Silicon Lock

**BIOS:** `LENOVO 29CN38WW (V2.15), 2011-01-28`  
**Source:** RWEverything read-only hardware captures (`PciAll`, `AcpiTbls`, `CpuMtrr`, `EC6662` × 2) + system summary hardware IDs (no personal/identifying data stored).

## 1. Platform Summary
- **CPU:** Intel Pentium P6100 @ 2.00 GHz (`CPUID 0x00020655`, Arrandale/Westmere, **2 Cores / 2 Threads**, no HT, microcode patch `0x02`)
- **RAM:** 2.00 GB installed (1.87 GB OS-usable)
- **MTRR Map:**
  - `0x00000000–0x7FFFFFFF` (2048 MB): Write-Back (RAM)
  - `0x77800000–0x77FFFFFF` (8 MB): Uncacheable
  - `0x78000000–0x7FFFFFFF` (128 MB): Uncacheable (Intel Ironlake UMA aperture)
  - `0xFFE00000–0xFFFFFFFF` (2 MB): Write-Protected (SPI BIOS flash)
- **Display:** Intel HD Graphics (Ironlake `8086:0046`, `SUBSYS 17AA:3920`), **1366 × 768 @ 59 Hz**
- **Storage:** Seagate `ST9500325AS` (500 GB 5400 RPM SATA-2 HDD) on HM55 AHCI (`8086:3B29`)
- **Audio:** **Conexant CX20585** (`HDAUDIO\FUNC_01&VEN_14F1&DEV_5069&SUBSYS_17AAC00B&REV_1003`) + **Intel Ironlake HDMI Audio** (`8086:2804`) — **NOT Realtek ALC269**
- **Touchpad:** **Elantech PS/2 (`ACPI\ETD0600`)** — **NOT Synaptics**
- **LAN:** Realtek RTL810xE (`PCI\VEN_10EC&DEV_8136&SUBSYS_392E17AA&REV_02`) — **BAR0 is I/O (`0x2000`), MMIO is BAR2 (`0x92410000`, 64-bit)**
- **Wi-Fi:** Broadcom BCM4313 (`PCI\VEN_14E4&DEV_4727&SUBSYS_051014E4&REV_01`, BAR0 `0x96400000`)
- **USB Topology:** Dual **Intel HM55 Rate-Matching Hub (RMH) EHCI** (`00:1A.0` `8086:3B3C` IRQ16 + `00:1D.0` `8086:3B34` IRQ23), **0 UHCI controllers**

## 2. ACPI / Power / Timer Constants
- `PM1a_EVT_BLK = 0x0400`, **`PM1a_CNT_BLK = 0x0404`**, `PM1b = 0`, `PM_TMR_BLK = 0x0408` (24-bit), `GPE0_BLK = 0x0420` (len 16)
- `SCI = IRQ 9`, `SMI = 0xB2`, `ACPI Enable = 0xA0`, `ACPI Disable = 0xA1`, `RESET_REG_SUP = 1`
- **DSDT `_S5_`:** `Package(4) { 0x07, 0, 0, 0 }` → write `0x3C00` to `0x0404`
- **HPET:** `0xFED00000` (`USE_PLATFORM_CLOCK = 1`)
- **MCFG ECAM:** `0xE0000000`
- **APIC:** Local APIC `0xFEE00000`, 2 enabled CPUs, I/O APIC `0xFEC00000`
- **SSDTs:** `CpuPm` (`CPU0IST`, `APIST`, `CPU0CST`, `APCST`), `Cpu0Tst`, `ApTst`

## 3. DSDT-Proven `EC0.ERAM` Map (`0x66` / `0x62`, Read-Only Lock)
| Offset | Field | Meaning | Observed Values |
|---|---|---|---|
| `0x05.0` | `WINV` | OS ACPI flag | `0x01` |
| `0x9F.1` | `LIDS` | Lid switch bit | `0` |
| `0xA3.5` | `ADPT` | AC adapter online (`OSTS = [2:0]`) | `0x23` (AC on) |
| `0xAB` | `TMPI` | Thermal interval | `0x08` |
| `0xAC` | `TMSD` | Thermal shutdown threshold | `0x59` (89°C) |
| `0xAD` | `FASN/FASU` | Fan speed notice / unit | `0x18` |
| `0xB3` | `SKTB` | Board/skin sensor B | `0x44` (68°C) → `0x42` (66°C) |
| `0xB5` | `CDTS` | CPU Die Temp °C (`TZ00._TMP = 2732 + CDTS*10`, `_CRT = 127°C`) | `0x46` (70°C) |
| `0xB6/B7` | `EVTS/EVTC` | Event status / code counters | `0x7F/0x7A` → `0xDB/0xD6` |
| `0xB9` | `BRTS` | Backlight level `0..10` (`10 × BRTS = %`) | `0x0A` (100%) |
| `0xBB` | RF bitmap | `WLAT\|BTAT\|WLEX\|BTEX\|KLSW` | `0x9F` |
| `0xC1` | `BST0` | Battery status | `0x80` |
| `0xC2..CF` | `BRC0..CYC0` | Remaining mAh, voltage, design/full cap, gauge %, cycles | read-only |

**Safety invariant:** `ec_g560_write_allowed()` remains `0` (BIOS Auto fan curve stays authoritative).

## 4. Exact PCI Device Table
| VEN:DEV | SUBSYS | Class | BARs | IRQ |
|---|---|---|---|---|
| `8086:0044` | `17AA:391E` | `060000` Host Bridge | — | — |
| `8086:0046` | `17AA:3920` | `030000` Ironlake iGPU | BAR0 `0x90000000`, BAR2 `0x80000000`, BAR4 `0x5050` | INTA |
| `8086:3B64` | `17AA:38A5` | `078000` MEI | BAR0 `0x98406100` | IRQ16 |
| `8086:3B3C` | `17AA:38AA` | `0C0320` EHCI #2 (RMH) | BAR0 `0x98405C00` | IRQ16 |
| `8086:3B56` | `17AA:38AF` | `040300` HD Audio | BAR0 `0x98400000` | IRQ22 |
| `8086:3B34` | `17AA:38B8` | `0C0320` EHCI #1 (RMH) | BAR0 `0x98405800` | IRQ23 |
| `8086:3B09` | `17AA:38BE` | `060100` HM55 LPC | — | — |
| `8086:3B29` | `17AA:38C1` | `010601` HM55 AHCI | BAR5 `0x98405000` (ABAR) | IRQ19 |
| `8086:3B30` | `17AA:38BF` | `0C0500` SMBus | BAR0 `0x98406000`, BAR4 `0x5000` | IRQ10 |
| `8086:3B32` | `17AA:38C0` | `118000` Thermal | BAR0 `0x98404000` | IRQ11 |
| `14E4:4727` | `14E4:0510` | `028000` BCM4313 Wi-Fi | BAR0 `0x96400000` | IRQ17 |
| `10EC:8136` | `17AA:392E` | `020000` RTL810xE LAN | BAR0 `0x2000` I/O, **BAR2 `0x92410000`**, BAR4 `0x92400000` | IRQ18 |

## 5. Remaining External Inputs
- Physical Lenovo G560 Live USB serial log (verify live CX20585 widget tree & `ETD0600` init).
- Broadcom `brcmsmac` microcode firmware blobs for BCM4313 RF TX/RX.
