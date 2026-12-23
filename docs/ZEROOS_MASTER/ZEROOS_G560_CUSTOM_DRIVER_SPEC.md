# ZEROOS — Lenovo G560 Custom Driver & Z-Stack Master Specification

Status: **LOCKED DESIGN SPEC + PHASE-1 FOUNDATION LANDED**  
Branch: `arena/ed5db496-zeroos` (based on `99910bbb307842ca1e0107047267b23ab12d2c5d`)  
Target: **Lenovo G560 (Core i3 Arrandale, 2 GB DDR3, 5400-RPM SATA HDD, Intel HD Ironlake, HM55)** — runtime-discovered, single ISO with QEMU compatibility intact.

> **Engineering Honesty Rule:** Hardware physics limits (5400-RPM seek time, HDMI 1.3a max bandwidth, Intel Ironlake Gen5 lack of 4K HEVC/AV1 HW decode and modern AAA 3D shaders) are never misrepresented. Every target below is an **engineering target subject to real G560 hardware measurement**, not a measured claim.

---

## 1. Complete Locked Decisions (33 Questions — Zero Ambiguity)

| # | Area | Locked Decision |
| --- | --- | --- |
| Q1 | Target Hardware SKU | Core i3 + 2 GB DDR3 + 5400-RPM SATA HDD + Intel HD (Ironlake) — runtime PCI/CPUID probe always mandatory |
| Q2 | Driver Ring Architecture | **All-in-One Secure Turbo Hybrid**: Hot DMA core (`AHCI`, GPU scanout, `HDA` DMA, NIC RX/TX, Input) in Ring-0 with `Z-Direct` + `Z-Doorbell`; complex/risky services (`USB` cam/BT, audio mixer, WPA supplicant, printers) isolated in Ring-3 with capability handles & guard pages |
| Q3 | CPU / MSR / Power Mode | **Safe Max Turbo + Adaptive C-States** (EIST P-states, Turbo Boost where present, AC: C1/C1E cap, Battery: deep C-states, `BD PROCHOT` read-only diagnostic warning — never blindly cleared) |
| Q4 | Build Target | **Single ISO + Runtime Dispatch** (G560 full fast-path + QEMU/CI 100% green + Pentium/Celeron safe; note: kernel stays strictly `-mgeneral-regs-only` integer-only per `kernel-simd-check`; SIMD belongs in userspace!) |
| Q5 | Memory / PAT-WC / ZAMF | **PAT Write-Combining (`WC` slot 4)** for framebuffer/aperture + 2 MiB hybrid huge pages (kernel/DMA/video/FB) + **ZAMF-LZ4** cold-page compression + dynamic **Z-VRAM** UMA pool |
| Q6 | 5400-RPM HDD Turbo & Power-Loss | **Z-Seek** LBA-sorted elevator (foreground read priority) + **Z-BootTrace** sequential prefetch + **PRDT=64** zero-bounce DMA + AC `ALPM off` / `APM=254` + **ordered ZJFS metadata `FLUSH` barriers with 250–500 ms writeback window** + ultra-lean static pool (~64 KB, zero background daemon!) |
| Q7 | Display / GPU / 1080p / Gaming | **Max Native Ironlake (`i915-lite`)** (1366×768 modeset, PWM backlight, HW cursor plane, 2D BLT, Render ring, HW Gamma LUT eye-protect 0% CPU) + **Zero-Render 0 FPS Idle** + **ZVAE** (1080p30 H.264 certified target, 1080p60 best-effort, HW VLD probe + userspace SSE4.2 fallback + YUV overlay) + Immediate Flip low-latency mode. *(Honest limit: HDMI 1.3a/Ironlake cannot output native 4K60 or run local modern AAA 3D.)* |
| Q8 | Timers & Interrupts | **Simple Periodic 1000 Hz base tick + MSI** (rock-solid, easy debug), paired with **priority-boosted direct IRQ→task wake handoff** to chase `<15 µs` interactive wakeup |
| Q9 | Networking Suite | Keep **RTL8139** (QEMU) + add **Realtek RTL810x/8168 (`r8169-lite`)** & **Atheros AR8132/8152 (`atl1c-lite`)** + **Z-NAPI** adaptive poll/IRQ + **Z-FastNet** (SACK, fast path, `TCP_NODELAY`) + **Native Wi-Fi** (exact SKU, e.g. `AR9285` open first, WPA2-CCMP) + **BT A2DP** Phase-2 roadmap |
| Q10 | USB 2.0 Host | **Minimal USB**: **EHCI + Companion UHCI** + clean BIOS/SMM handoff + **HID + Pendrive BOT** (125 Hz default mouse; minimal RAM/footprint) |
| Q11 | Audio (`Intel HDA 8086:3B56`) | **Safe Buffered (20–30 ms, default 25 ms)** + Ring-3 audio mixer + jack-sense auto-switch + silence D3 power-down (lowest CPU, crackle-free) |
| Q12 | Input / EC / Thermal / Fan | **i8042 zero-wait IRQ** + **D-01 256-entry `0xE0` fix (already in tree!)** + **Synaptics/ALPS/Elan Multitouch** + **Custom EC Fan Curve WITH mandatory watchdog auto-revert to BIOS Auto** + AC/Battery profile switch |
| Q13 | ACPI & Fast Boot | **ACPI S5 shutdown + `MCFG` ECAM + Async Boot** + full GRUB safe-mode flags + `DRV_PROF=1` telemetry (**S3 Sleep/Resume deferred** to Phase 2+) |
| Q14 | Custom Z-Stack | **Full Z-Stack Lean + `Z-Bench` live `rdtsc` latency benchmark suite** |
| Q15 | Driver Security / Dev Mode | **Dev Local Guarded Build** (unsigned local drivers allowed only under explicit dev config while **guard pages, bounds checks, DMA validation & panic rollback stay unconditionally ON**) |
| Q16 | Thermal Ladder | **Cool & Safe Early Ramp: `<50°C` Quiet → `50–65°C` Balanced → `65–78°C` Early Fan Ramp → `>=80°C` Throttle → `>=92°C` Critical** (`3°C` hysteresis + EC watchdog revert to BIOS Auto) |
| Q18 | Storage/RAM Custom Engine | **`Z-CacheX` (pinned hot metadata/launch slab) + `Z-RamFS` (volatile LZ4 RAM tmpfs for temp/caches — zero random HDD writes!)** |
| Q19 | Responsiveness Engine | **`Z-Sched` + `Z-Freeze` + Anti-Freeze Watchdog** *(reconciled with Q32: no separate retro/emulator profile by default; standard desktop priority + optional foreground boost)* |
| Q20 | Graphics Engine | **`Z-Pixel` (userspace SSE4.2 SIMD blitter + damage tree + glyph atlas) + `Z-Scale` (adaptive resolution scaling + sharpen)** |
| Q21 | Reliability / Recovery | **Full Triple: `Z-BlackBox` (512-event flight recorder w/ FNV-1a checksum) + `Z-SafeRevert` (auto safe-mode after 2 failed boots) + `Z-Guard` (heartbeat/DMA watchdog)** |
| Q22 | Boot & App Wake Engine | **`Z-TurboBoot` (contiguous boot extent + LBA-sorted trace + async post-desktop init) + Instant App Freeze/Thaw Snapshot** |
| Q23 | Security Engine | **`Z-Shield` (zero-alloc Ring-0 packet filter + compact DNS Ad/Tracker sinkhole + per-app capability sandbox)** |
| Q24 | Network QoS Engine | **`Z-PulseNet` (lockless RAM DNS cache + stream prebuffer + interactive packet QoS ahead of bulk downloads)** |
| Q26 | Boot Speed Target | **5400-RPM HDD: 6–9 sec interactive desktop** (shell first, non-boot services async) |
| Q27 | Idle RAM Target | **140–220 MB warm-cache idle** (~1.8 GB FREE on 2 GB RAM; discardable `Z-CacheX` auto-shrinks under ZVAE/heavy pressure!) |
| Q28 | Latency Targets | **`<15 µs` IRQ→wake target, `<8 ms` input→pixel (active/immediate flip), `<10 ms` Alt+Tab, `<80 ms` cached app wake** |
| Q29 | Sustained Perf / Thermal | **Max sustained speed bias** (early fan ramp `<75°C` load target, whisper-quiet idle `<50°C`, louder fan allowed under sustained load) |
| Q30 | UI Theme (Resolved — PR #77 MERGED) | **"Clean Custom Premium"** light/dark theme stack (`userspace/desktop/src/theme.c`, `design/ui/11-desktop-dark.png`) |
| Q31 | Browser | **User's own custom native browser** (extending existing `userspace/desktop/src/browser.c` logic core — no bulky external engine forced) |
| Q32 | Gaming / Emulators | **No special retro/emulator profile** — keep standard desktop priority clean |
| Q33 | Install / Boot Media | **Live USB / ISO First** (zero risk to internal HDD until physical G560 hardware test passes) |

---

## 2. Reconciled Engineering Contracts

1. **1000 Hz Periodic Tick + `<15 µs` Wake Target:** Keep the existing 1000 Hz periodic tick as the rock-solid baseline (Q8), and add a direct priority-boosted IRQ→task wake handoff path so input/UI wakes do not wait for a 1 ms timer boundary.
2. **Warm Cache (140–220 MB) on 2 GB RAM:** Pre-warm `Z-CacheX` slabs, glyph atlas, DNS cache, and stream prebuffer for instant desktop feel (~1.8 GB still free), with automatic reclaim when heavy 1080p decoding or app pressure rises.
3. **Audio Safe (20–30 ms) vs Input→Pixel (`<8 ms`):** Audio stays crackle-free and lowest-CPU at 25 ms default buffer (Q11); active display presentation targets `<8 ms` input→pixel (Q28).
4. **Kernel SIMD Safety Invariant (`kernel-simd-check`):** Ring-0 kernel objects are compiled with `-mgeneral-regs-only` and **must never contain x87/MMX/SSE/AVX instructions**. Therefore `Z-Pixel` SSE4.2 blitting, `ZAMF` SIMD paths, and `ZVAE` H.264 SIMD decoding live in **userspace** (or behind future explicit FPU-save gates).

---

## 3. Zero-Duplication Stage Audit (Existing Repo Files → Action)

| Component / Area | Existing Repo File(s) | Current Status | Action (No Duplication!) |
| --- | --- | --- | --- |
| Boot / CPU / Memory / Scheduler / IPC / ELF | `boot/*`, `kernel/kernel.c`, `cpu.c`, `vmm.c`, `memory.c`, `scheduler.c`, `ipc.c`, `process.c`, `elf.c` | `QEMU_CERTIFIED` | **REUSE**; extend `cpu.c` with read-only MSR telemetry & `vmm.c` for PAT-WC slot 4 |
| PS/2 Input & D-01 Fix | `kernel/input.c`, `scancode_core.h/.c`, `mouse_core.c` | `QEMU_CERTIFIED` (`SCANCODER_TABLE_SIZE 256U` already fixed!) | **REUSE**; extend with Synaptics/ALPS/Elan multitouch probe |
| Storage (AHCI / NVMe / Block) | `kernel/storage/ahci.c`, `nvme.c`, `block.c`, `gpt.c`, `ramdisk.c` | `QEMU_CERTIFIED` | **EXTEND** `block.c` with `Z-Seek` + `Z-BootTrace` (~64 KB static) & `ahci.c` PRDT=64 |
| Filesystem / VFS | `kernel/storage/zjfs.c`, `vfs.c`, `pagecache.c` | `IMPLEMENTED` | **EXTEND** with ordered 250–500 ms writeback barriers & `Z-RamFS` tmpfs overlay |
| Display Primitive | `kernel/fb.c`, `display_core.c` | `QEMU_CERTIFIED` (UC MMIO) | **EXTEND** with PAT-WC mapping (via `kernel/pat_wc.h`) + shadow FB; **NEW** `i915-lite` |
| PCI / DMA / Driver Core | `kernel/pci.c`, `dma.c`, `driver_core.c` | `IMPLEMENTED` / `TESTED` | **EXTEND** `pci.c` with ACPI `MCFG`; `dma.c` with <4 GB aligned slab pools; `driver_core.c` with `Z-Guard` |
| ACPI | `kernel/acpi.c` | `QEMU_CERTIFIED` (RSDP/MADT only) | **EXTEND** with `FADT` (S5 shutdown/reset), `MCFG`, `HPET`, `SSDT` |
| Ethernet / Net Stack | `kernel/net_nic.c` (RTL8139), `net_*.c`, `firewall.c`, `dns_core.c`, `dhcp_core.c` | `TESTED` | **REUSE** RTL8139 & stack; **NEW** `r8169-lite`, `atl1c-lite`, `Z-NAPI`, `Z-PulseNet` DNS cache |
| Audio | `kernel/audio_core.c` (PCM ring only) | `TESTED` (stub) | **REUSE** ring; **NEW** Intel HDA (`8086:3B56`) driver |
| USB 2.0 | `kernel/usb_core.c` (descriptor validator only) | `TESTED` (stub) | **REUSE** validator; **NEW** EHCI + UHCI + HID + BOT |
| Wi-Fi / Bluetooth | `userspace/desktop/src/wifi.c`, `bluetooth.c` (host logic) | `TESTED` (userspace logic) | **NEW** kernel `AR9285`/SKU Wi-Fi & Phase-2 BT HCI transport; wire to existing userspace modules |
| Desktop / Governor / Recovery / Browser / AI | `userspace/desktop/src/*.c` (55+ host-tested modules!) | `TESTED` (host logic) | **REUSE & WIRE** to live kernel syscalls (no rewrite!) |
| **Phase-1 G560 Foundation (NEW — Landed!)** | `kernel/pat_wc.h`, `kernel/g560_profile.h/.c`, `kernel/zblackbox.h/.c`, `kernel/zbench.h/.c` + `tests/*` | **IMPLEMENTED + HOST-TESTED** | Ready for boot-path integration in Phase 2 |

---

## 4. Phased Implementation Roadmap

### Phase 1 — Foundation, Safety & Telemetry (**LANDED on this branch**)
- [x] `kernel/pat_wc.h` — IA32_PAT slot-4 Write-Combining encoding helper + `BD PROCHOT` read-only check.
- [x] `kernel/g560_profile.h/.c` — Safe-mode cmdline parser (`safe=1`, `no_i915`, `no_hda`, `no_ehci`, `no_ncq`, `no_msi`, `no_wc`, `no_ec_fan`, `no_zcache`, `no_zamf`, `maxcpus=N`, `thermal_mode=0|1|2`, `dev_unsigned=1`, `zbench=1`, `g560=0|1`), thermal ladder (50/65/80/92°C + 3°C hysteresis + EC watchdog auto-revert to BIOS Auto), G560/QEMU PCI reference classifier.
- [x] `kernel/zblackbox.h/.c` — 512-event flight recorder with FNV-1a header integrity checksum + **Z-SafeRevert** 2-failed-boot auto-fallback latch.
- [x] `kernel/zbench.h/.c` — Integer-only `rdtsc` latency accumulator & 16-bucket histogram (p50/p95/p99 + overflow-safe `cycles_to_ns`).
- [x] Host unit tests: `tests/g560_profile_test.c`, `tests/zblackbox_test.c`, `tests/zbench_test.c`.

### Phase 2 — Core Boot, Display Speed, Storage & ACPI S5 (**CORE WIRED on this branch**)
- [x] Wired `g560_parse_cmdline()` (Multiboot2 tag type 1), `zblackbox_init_or_recover()` + `zblackbox_begin_boot()`, and `zboottrace_init()` into `kernel/kernel.c`. *(Persistent physical-frame backing for `g560_blackbox` & shell `mark_boot_healthy()` hook remain next.)*
- [x] Wired `cpu_enable_pat_wc()` into `kernel/cpu.c` + `vmm_map_wc_page()` into `kernel/vmm.h/.c` (keeping `vmm_map_mmio_page()` strictly UC for register MMIO!), and enabled opt-in WC + `sfence` probe in `kernel/fb.c` gated by `!no_wc && !safe=1`.
- [x] Extended `kernel/acpi.h/.c` in a single root-table pass to parse `FACP`/`FADT` (PM1a/PM1b/PM timer/SCI/reset GAS), `MCFG` (PCIe ECAM segments), and `HPET` without altering MADT invariants; logged in `kernel/kernel.c`. *(Wiring `acpi_power_off_s5()` and `pci.c` ECAM reader remain next.)*
- [x] Expanded `kernel/storage/ahci.c` `AHCI_PRDT_ENTRIES` from 32 → 64 (`1152 B` tables, 128-byte aligned, 10 contiguous DMA pages/port). Note: `kernel/storage/block.h/.c` already implements `BLOCK_MEDIA_HDD` C-SCAN elevator + priority aging — reused without duplication!
- [x] Added `kernel/zboottrace.h/.c` (4 KiB static LBA-sorted sequential extent prefetch recorder w/ coalescing + generation invalidation) + `tests/zboottrace_test.c`.

### Phase 3 — Real G560 Silicon Driver Cores & Power/ECAM (**CORES LANDED on this branch**)
- [x] `kernel/acpi.h/.c` — Added `acpi_power_off_s5(slp_typa, slp_typb)` (FADT PM1a/PM1b) and `acpi_reset_system()` (FADT RESET_REG with safe 8042 keyboard-controller fallback). *(DSDT `_S5_` parser remains next.)*
- [x] `kernel/pci.c` — Added bounded `MCFG` ECAM MMIO config reader (up to 16 buses mapped UC+NX, automatic `0xCF8/0xCFC` fallback) + `g560_classify_pci()` boot-time device logging.
- [x] `kernel/hda_core.h/.c` + `tests/hda_core_test.c` — Intel HDA (`8086:3B56`) CORB/RIRB verb & unsolicited jack-sense decoder, 48 kHz format encoder, 128-byte-aligned BDL builder (25 ms default safe buffering), and idle D3 power-down state machine. *(Reuses `audio_core.h`.)*
- [x] `kernel/net_g560_core.h/.c` + `tests/net_g560_core_test.c` — Realtek `r8169/r810x` 16-byte DMA descriptor helpers w/ HW checksum offload, `Z-NAPI` adaptive poll/IRQ controller, `Z-PulseNet` 64-slot FNV-1a DNS cache w/ TTL expiry, and interactive QoS classifier.
- [x] `kernel/ehci_core.h/.c` + `tests/ehci_core_test.c` — USB 2.0 EHCI (`8086:3B34/3B3C`) BIOS/SMM `USBLEGSUP` handoff helpers, 32-byte-aligned qTD builder (5-page boundary safe, <4 GiB), and `PORTSC` HS vs companion UHCI routing classifier. *(Reuses `usb_core.h`.)*
- Next hardware bind step: PCI probe/MMIO bind wrappers connecting these verified cores to live G560 BARs/MSIs (HDA, r8169/atl1c, EHCI+UHCI, Synaptics/ALPS/Elan multitouch, and verified G560 EC register map).

### Phase 4 — Z-Stack Memory, Zero-Copy IPC & DSDT `_S5_` (**CORES LANDED on this branch**)
- [x] `kernel/zdoorbell.h/.c` + `tests/zdoorbell_test.c` — Cache-line-padded wait-free shared SPSC ring w/ batch pop & sleep-gated doorbell wakeup suppression.
- [x] `kernel/zamf_lz4.h/.c` + `tests/zamf_lz4_test.c` — Zero-heap, integer-only cold-page LZ compressor/decompressor w/ zero-page fast detect & strict bounds/incompressible checks.
- [x] `kernel/zcachex.h/.c` + `tests/zcachex_test.c` — 128-slot LRU/pressure-evictable hot-metadata cache index (pinned vs discardable) w/ `zcachex_shrink_to()` for 2 GB ZVAE pressure relief.
- [x] `kernel/acpi.h/.c` — Bounded DSDT `_S5_` AML package parser (`X_DSDT`/`DSDT`) + zero-arg `acpi_shutdown_s5()`.
- [x] `kernel/i915_ironlake_core.h/.c` + `tests/i915_ironlake_core_test.c` — Intel Ironlake (`8086:0046`) register & display logic core (1366×768 64B-aligned mode validation, signed HW cursor encoder, clamped PWM backlight encoder, 0% CPU 256-entry Gamma LUT eye-protection ramp).
- [x] `kernel/zshield_dns.h/.c` + `tests/zshield_dns_test.c` — Zero-alloc DNS ad/tracker sinkhole (128-slot blocklist + 32-slot allowlist override, reuses `zpulsenet_hash_name`).
- [x] `kernel/zramfs_core.h/.c` + `tests/zramfs_core_test.c` — Zero-HDD-write volatile compressed temp/cache store with arena tail compaction (reuses `zamf_lz4` + `zpulsenet_hash_name`).
- [x] `kernel/g560_hw_bind.h/.c` + `tests/g560_hw_bind_test.c` — Live PCI/BAR/MMIO bind layer wiring `pci_init()` (`storage.c`) to HDA (`GCAP`/`GCTL`/`STATESTS` + D3 idle state machine), EHCI (`CAPLENGTH`/`HCSPARAMS`/`USBLEGSUP` bounded BIOS handoff + `PORTSC` HS/UHCI routing), Realtek/Atheros LAN (`ChipCmd`/`TxConfig` + `Z-NAPI` + `Z-PulseNet` DNS cache + `Z-Shield` filter), and read-only Ironlake BAR0 recording (preserves live display invariant).
- [x] Nehalem+-gated read-only `BD PROCHOT` MSR (`0x1FC`) check in `kernel/cpu.c` (`cpu_read_bd_prochot()`, reuses `pat_cpu_supports_power_ctl_msr()` in `pat_wc.h`) + `kernel_zblackbox_record()` telemetry + `kernel_zblackbox_mark_healthy()` session hook (`kernel/session.c`).
- [x] `kernel/g560_hw_dma.h/.c` + `tests/g560_hw_dma_test.c` — 32-bit-safe (`< 4 GiB`) DMA ring & MSI/IRQ activator tracked by `kernel/dma.h` (HDA 128B-aligned CORB/RIRB/BDL + 25 ms PCM buffer, Realtek `r8169-lite` 32-slot TX/RX rings + `Z-NAPI` MSI ISR, EHCI 128-slot 32B-aligned qTD pool, Ironlake 256-entry Gamma LUT staging table).
- [x] Real ZJFS `/data/.zeroos-blackbox` persistence (`zblackbox_apply_persisted()` in `kernel/zblackbox.{h,c}` + `storage_blackbox_load_and_flush()` in `kernel/storage/storage.c` — non-fatal when `/data` absent/RO, checksum-verified merge preserving `Z-SafeRevert` streak).
- [x] `zboottrace` live AHCI read recording + ZJFS save (`kernel_zboottrace_record()` lock-guarded in `kernel/kernel.c`, hooked after `port->lock` release in `kernel/storage/ahci.c`, finalized/saved to `/data/.zeroos-boottrace` in `kernel/storage/storage.c`).
- [x] `kernel/touchpad_g560_core.h/.c` + `tests/touchpad_g560_core_test.c` — Synaptics/ALPS/Elan PS/2 touchpad ID classifier, 6-byte Synaptics absolute framing/decode, edge palm rejection, and integer-only 2-finger smooth scroll accumulator with jump suppression.
- [x] Live non-destructive `i8042` aux touchpad probe (`touchpad_probe_g560()` in `kernel/input.c`): `E8 00 x4 + E9` status query classified via `touchpad_classify_id()`, logs detected vendor + records `ZBB_EVT_DRIVER_STATE (0x40)` in `zblackbox`, then restores standard `0xF6` PS/2 defaults so QEMU/legacy mice stay 100% compatible.
- [x] `kernel/g560_hw_engines.h/.c` + `tests/g560_hw_engines_test.c` — End-to-end MMIO register programming engines (bounded poll limits, guarded by `!safe=1 && bound && dma_ready`, called from `storage.c`):
  - **Realtek `r8169-lite`**: soft reset, `IDR0..5` MAC read, `RDSAR`/`TNPDS` 64-bit ring bases, `RxMaxSize=0x05F2`/`MaxTxPktSize=0x3B`, `RE|TE`, `IMR`, `PHYstatus`, `g560_r8169_tx_frame()`, `g560_r8169_rx_poll()` (`Z-NAPI`).
  - **Intel HDA (`8086:3B56`)**: `GCTL.CRST` reset, CORB/RIRB DMA base/size/start, `INTCTL`, `OSS0` offset from `GCAP.ISS`, 48 kHz stereo `SD_BDPL`/`SD_CBL`/`SD_LVI`/`SD_FMT`, codec 0 `GET_PARAM` Vendor ID probe, `g560_hda_submit_verb()`, `g560_hda_poll_rirb()`.
  - **Intel EHCI (`8086:3B34/3B3C`)**: halt + `HCRESET`, `CTRLDSSEG=0`, `ASYNCLISTADDR`, `USBINTR`, `CONFIGFLAG=1`.
  - **Intel Ironlake Gen5 (`8086:0046`)**: opt-in guarded MMIO writers (`g560_ilk_arm_mmio()`, `g560_ilk_apply_gamma_lut()`, `g560_ilk_set_cursor_pos()`, `g560_ilk_set_backlight_pct()`).
- [x] `kernel/bcm4313_g560_core.h/.c` + `tests/bcm4313_g560_core_test.c` — Exact installed G560 Wi-Fi SKU locked: **`PCI\VEN_14E4&DEV_4727&SUBSYS_051014E4&REV_01`** (Broadcom BCM4313 802.11b/g/n, BCMA/AI wrapper). Wired read-only into `g560_hw_bind.c` (`CHIPCOMMON.CHIPID` probe + `zblackbox` `0x60` log). Note: `brcmsmac` microcode blob still required before live RF association.
- [x] `kernel/ec_g560_core.h/.c` + `tests/ec_g560_core_test.c` — BIOS **`29CN38WW`**, ACPI EC ports `0x66/0x62`, grounded in user idle dump (`EC6662.txt`: `0x0D=0x34`/52 °C & `0x0E=0x26`/38 °C candidates, `0xA7=0x64`, `0xA8=0x63`, `0xC1=0x80`, `0xF0=0x80`). **Read-only safety lock (`ec_g560_write_allowed()==0`)** until a 2nd under-load EC dump is diffed via `ec_g560_diff_regs()`.
- [x] **Q30 UI Theme Resolution (PR #77 `MERGED`)**: full **"Clean Custom Premium"** light + dark theme stack (`userspace/desktop/src/theme.c`, `draw.c`, `paint.c`, and 15 mockups in `design/ui/`) is already merged in this repo. (Note: open PR #83 also contains a separate `display: full G560-LOCKED driver` branch for optional review.)
- [x] `kernel/r8169_netif_glue.h/.c` + `tests/r8169_netif_glue_test.c` — Bridges `r8169-lite` DMA frames directly into certified `kernel/netif.h` + `kernel/net_l2.h` (EtherType ARP/IPv4/IPv6 accounting, min/max frame bounds, pluggable HW TX callback).
- [x] `kernel/uhci_usb_hid_bot.h/.c` + `tests/uhci_usb_hid_bot_test.c` — USB 1.1 UHCI companion (`16B` TD builder `< 4 GiB` safe + `PORTSC`), HID boot keyboard (`8B` + rollover error) / mouse (`3B`), and Mass-Storage BOT (`31B` `USBC` CBW / `13B` `USBS` CSW + SCSI `READ (10)`).
- [x] **Hardening, Bug-Fix & Optimization Pass (Zero-Leak / Zero-Storm / Live Data-Path):**
  - Fixed Realtek `ISR` W1C ack & real `Z-NAPI` `IMR = 0` masking in `g560_lan_isr()` + `HDA_REG_RIRBSTS` W1C ack in `g560_hda_isr()`.
  - Fixed partial-allocation `< 4 GiB` DMA page leaks in `prepare_hda_dma()` & `prepare_lan_dma()`.
  - Added half-page-packed `< 4 GiB` TX buffer pool (16 pages → 32 × 2048 B slots, **50% RAM reduction**).
  - Fixed hardcoded RX ring-size wrap bug (`g560_lan_rx_ring_count()` + `g560_r8169_ring_wrap()`).
  - Fixed RX frame drop: `g560_r8169_rx_poll()` now verifies `FS|LS`, strips 4-byte CRC, issues `sfence`, and delivers live frames straight into `r8169_netif_glue` (`netif`/`net_l2`).
  - Fixed spec-exact HDA `CORBRP.RST` (`1→wait→0→wait`) handshake, EHCI `ASE/PSE=0` halt ordering, and removed const-cast UB (`g560_hw_state_mut()`).
  - Added Intel UHCI companion controller discovery (`class 0C.03.00`, I/O BAR4) in `g560_hw_bind.c`.
  - Wired ultra-lean event/timer-driven `g560_runtime_service_start()` kernel task (250 ms idle sleep, ~0% CPU) handling `Z-NAPI` RX drain, PHY link transitions, HDA RIRB/jack-sense drain, HDA D0↔D3 idle sleep, and `BD PROCHOT` transitions.
- Verified physical Lenovo G560 (`Model 20042`, BIOS `29CN38WW V2.15`) silicon lock — see `docs/ZEROOS_MASTER/G560_20042_SILICON_LOCK.md` (Pentium P6100 `0x00020655`, 2 GB RAM, Conexant CX20585 `14F1:5069` + Ironlake HDMI `8086:2804`, Elantech `ETD0600`, Realtek `10EC:8136 REV_02` BAR2 `0x92410000`, Broadcom BCM4313 `14E4:4727`, dual HM55 RMH EHCI `3B3C`/`3B34` with 0 UHCI, Seagate `ST9500325AS`, `1366×768@59Hz`, DSDT `_S5_=0x07` on `PM1a=0x0404`, `HPET=0xFED00000`, `MCFG=0xE0000000`, DSDT-proven `EC0.ERAM` read-only map).
- Remaining external inputs: physical G560 Live USB serial-log test (verify live CX20585 pin map & EAPD amp wake + `ETD0600` absolute-mode probe), `brcmsmac` firmware blob for BCM4313 RF TX/RX, custom native browser wiring, and `ZVAE` 1080p30/1080p60-best-effort playback validation.

### Phase 5 — Physical Lenovo G560 Certification & Wi-Fi/BT
- Record real PCI/USB/HDA codec dumps and benchmark logs under `docs/ZEROOS_MASTER/hardware/`.
- Native Wi-Fi driver for the verified installed card (`AR9285` / `BCM4313` / `Intel 1000`) + Phase-2 BT A2DP buds.
- Sign off `G560_VALIDATED` only with real machine measurements (never from docs or QEMU alone).

---

## 5. GRUB Safe-Mode Boot Flags Quick Reference

| Flag | Effect |
| --- | --- |
| `safe=1` | Disables all optional G560 fast paths (`i915`, `hda`, `ehci`, `ncq`, `msi`, `wc`, `ec_fan`, `zcache`, `zamf`) |
| `no_i915` | Forces linear framebuffer fallback |
| `no_wc` | Keeps framebuffer mapping strictly Uncached (UC) |
| `no_ncq` | Forces single-command DMA EXT on AHCI |
| `no_msi` | Forces legacy IOAPIC line interrupts |
| `no_hda` / `no_ehci` | Skips Intel HDA / USB2 EHCI bring-up |
| `no_ec_fan` | Leaves fan strictly under BIOS automatic control |
| `no_zcache` / `no_zamf` | Disables `Z-CacheX` / `ZAMF-LZ4` compression |
| `maxcpus=N` | Caps active logical CPUs (`1..64`) |
| `thermal_mode=0\|1\|2` | Selects Cool-Safe (0) / Quiet (1) / Turbo (2) policy |
| `dev_unsigned=1` | Explicitly permits local unsigned driver experiments (guards stay ON) |
| `zbench=1` | Enables boot/runtime `Z-Bench` `rdtsc` latency ring reporting |
