# ZEROOS — DEVELOPMENT PHASES
Version: 1.0 | Stage/Substage Execution Plan

## Phase 0 — Governance and Baseline
### 0.1 Repository contract
Freeze documentation locations, branch policy, commit conventions and CI requirements.
### 0.2 Toolchain
Document compiler, linker, assembler, GRUB/QEMU and host dependencies.
### 0.3 Architecture freeze
Define ownership and ABI boundaries before adding large features.
Exit: reproducible build and documented architecture.

## Phase 1 — Kernel Stabilization
### 1.1 Boot
Validate Multiboot2, CPU transition and kernel entry.
### 1.2 Memory
Validate physical allocator, page tables and mapping permissions.
### 1.3 Interrupts
Validate exceptions, IRQ routing, timer and interrupt-frame ownership.
### 1.4 Scheduler
Fix current-task/context/IRQ-frame invariants. Stress creation, switching, blocking, wakeup and timer preemption.
### 1.5 Process/thread
Validate lifetime, PID/TID generation, address-space association and zombie cleanup.
Exit: QEMU boot CI is green and scheduler/process tests are stable.

## Phase 2 — Userspace Core
### 2.1 Ring-3
Create user address space and safe entry.
### 2.2 Syscall ABI
Implement syscall entry/return and argument validation.
### 2.3 Init
Create first userspace process and service manager.
### 2.4 IPC
Pipes, queues, events and shared memory.
Exit: multiple isolated userspace processes communicate without kernel corruption.

## Phase 3 — Storage and Files
### 3.1 Block layer
Disk enumeration and request queue.
### 3.2 VFS
File/directory abstractions.
### 3.3 Filesystem
Select initial filesystem and implement robust mount/read/write.
### 3.4 Page cache
Cache file data without unbounded growth.
### 3.5 Recovery
fsync, consistency checks and recovery utilities.
Exit: persistent userspace filesystem works reliably.

## Phase 4 — Hardware and Networking
Full locked Lenovo G560 custom-driver & zero-duplication specification:
see `docs/ZEROOS_MASTER/ZEROOS_G560_CUSTOM_DRIVER_SPEC.md` (Single ISO +
runtime dispatch keeping QEMU compatibility; All-in-One Secure Turbo Hybrid
architecture; `-mgeneral-regs-only` integer-only Ring-0 invariant).

### 4.1 PCI/ACPI
Hardware discovery (`kernel/acpi.c` MADT `QEMU_CERTIFIED` + `FADT`/`MCFG`/`HPET`
table parsing + bounded DSDT `_S5_` AML parser + `acpi_shutdown_s5()` /
`acpi_power_off_s5()` / `acpi_reset_system()`; `kernel/pci.c` bounded
`MCFG` ECAM MMIO reader with `0xCF8/0xCFC` fallback, BAR sizing, MSI/MSI-X,
and `g560_classify_pci()` boot logging).
Next: `SSDT` and S3 suspend/resume (deferred).
Phase-1 foundation landed: `kernel/g560_profile.h/.c` (safe-mode cmdline
flags + G560/QEMU PCI reference classifier).

### 4.2 Input
Keyboard, mouse/touch foundations (`kernel/input.c`, `scancode_core.h/.c`
with D-01 256-entry E0 namespace fix already present, `mouse_core.c` —
`QEMU_CERTIFIED`).
Next: Synaptics/ALPS/Elan multitouch protocol, Fn hotkeys, and verified
Lenovo EC (`0x62/0x66`) custom fan curve with mandatory watchdog revert
(`g560_thermal_gov` 50/65/80/92 C ladder + 3 C hysteresis landed).

### 4.3 Display
Framebuffer/basic display (`kernel/fb.c`, `display_core.c` — `QEMU_CERTIFIED`).
Phase-2 PAT-WC landed: `cpu_enable_pat_wc()` (`IA32_PAT` slot 4) +
`vmm_map_wc_page()` (keeping `vmm_map_mmio_page()` strictly UC for register
MMIO) + opt-in WC/`sfence` framebuffer mapping in `kernel/fb.c` gated by
`!no_wc && !safe=1` with automatic UC fallback.
Phase-4 landed: `kernel/i915_ironlake_core.h/.c` (Ironlake `8086:0046`
mode/stride validation, HW cursor sign-bit encoder, PWM backlight clamp,
0% CPU 256-entry Gamma LUT eye-protection helper, host-tested).
Next: live BAR0 MMIO bind + shadow FB + 2D BLT + ZVAE 1080p30 certified /
1080p60 best-effort validation.

### 4.4 Network
Ethernet/Wi-Fi driver strategy, IP stack and sockets (`kernel/net_nic.c`
RTL8139 + `net_*.c`, `firewall.c`, `dns_core.c`, `dhcp_core.c` — `TESTED`;
`userspace/desktop/src/wifi.c` host logic only).
Phase-3 landed: `kernel/net_g560_core.h/.c` (`r8169/r810x` DMA descriptors
w/ HW checksum, `Z-NAPI` adaptive poll/IRQ, `Z-PulseNet` 64-slot DNS cache
+ interactive QoS classifier, host-tested).
Next: live PCI/BAR probe for `r8169-lite`/`atl1c-lite` and native Wi-Fi
for the verified physical G560 SKU (`AR9285` first).

### 4.5 Audio
Playback/capture abstraction (`kernel/audio_core.c` PCM ring — `TESTED`).
Phase-3 landed: `kernel/hda_core.h/.c` (Intel HDA `8086:3B56` CORB/RIRB,
unsolicited jack-sense, 48 kHz encoder, 128B-aligned BDL builder for safe
25 ms buffering, idle D3 power-down state machine, host-tested).
Next: live PCI/BAR/MSI bind + Ring-3 audio mixer wiring.

### 4.6 USB 2.0
Descriptor validation (`kernel/usb_core.c` — `TESTED`).
Phase-3 landed: `kernel/ehci_core.h/.c` (HM55 EHCI `USBLEGSUP` BIOS/SMM
handoff, 32B-aligned qTD builder w/ 5-page safety, `PORTSC` HS vs companion
UHCI routing classifier, host-tested).
Next: live PCI/BAR bring-up + companion UHCI + HID + BOT mass storage.

### 4.7 Custom G560 Reliability, Telemetry & Z-Stack Foundations
Landed (host-tested, freestanding, integer-only, zero heap):
- `kernel/pat_wc.h` — IA32_PAT WC slot-4 & read-only BD PROCHOT helpers.
- `kernel/g560_profile.h/.c` — cmdline safe-mode matrix, thermal/EC watchdog
  state machine, PCI device role classifier.
- `kernel/zblackbox.h/.c` — 512-event flight recorder (FNV-1a checksum) +
  `Z-SafeRevert` 2-failed-boot auto-fallback latch.
- `kernel/zbench.h/.c` — integer-only `rdtsc` latency histogram & stats.
- `kernel/zboottrace.h/.c` — 4 KiB static LBA-sorted boot prefetch recorder.
- `kernel/zdoorbell.h/.c` — cache-line-padded wait-free SPSC shared ring.
- `kernel/zamf_lz4.h/.c` — zero-heap cold-page LZ compressor + zero-page detect.
- `kernel/zcachex.h/.c` — 128-slot LRU/pressure-evictable hot-metadata index.
- `kernel/zshield_dns.h/.c` — zero-alloc DNS ad/tracker sinkhole + allowlist.
- `kernel/zramfs_core.h/.c` — zero-HDD-write compressed temp/cache store.
- `kernel/g560_hw_bind.h/.c` — live PCI/BAR/MMIO bind layer called from
  `storage.c` right after `pci_init()` (HDA, EHCI w/ `USBLEGSUP` handoff,
  LAN w/ `Z-NAPI` + `Z-PulseNet` + `Z-Shield`, read-only Ironlake BAR0).
- `cpu_read_bd_prochot()` — Intel Nehalem+-gated read-only MSR `0x1FC` check
  + `kernel_zblackbox_record()` telemetry + `kernel_zblackbox_mark_healthy()`
  hook in `kernel/session.c`.
- `kernel/g560_hw_dma.h/.c` — `< 4 GiB` DMA ring & MSI activator (HDA
  CORB/RIRB/BDL + 25 ms PCM, Realtek TX/RX + `Z-NAPI` MSI ISR, EHCI qTD pool,
  Ironlake 256-entry Gamma LUT staging table).
- ZJFS `/data/.zeroos-blackbox` persistence (`zblackbox_apply_persisted()` +
  `storage_blackbox_load_and_flush()`, checksum-verified, non-fatal).
- `zboottrace` live AHCI read recording (`kernel_zboottrace_record()` in
  `ahci.c`) + finalized `/data/.zeroos-boottrace` save in `storage.c`.
- `kernel/touchpad_g560_core.h/.c` — Synaptics/ALPS/Elan probe ID classifier,
  6-byte Synaptics absolute decode, edge palm rejection, 2-finger scroll.
- Live non-destructive `i8042` aux touchpad probe (`touchpad_probe_g560()` in
  `kernel/input.c`) preserving standard PS/2 mouse defaults on QEMU/legacy HW.
- `kernel/g560_hw_engines.h/.c` — end-to-end MMIO engines for Realtek
  `r8169-lite`, Intel HDA (`CORB`/`RIRB`/`OSS0`), Intel EHCI (`HCRESET`/
  `ASYNCLISTADDR`/`CONFIGFLAG=1`), and opt-in guarded Ironlake Pipe-A Gamma/
  cursor/PWM writers (called from `storage.c` after `g560_hw_dma_init_all()`).
- `kernel/bcm4313_g560_core.h/.c` — exact installed G560 Wi-Fi SKU
  (`14E4:4727`, subsys `14E4:0510`, rev `01`, Broadcom BCM4313 BCMA/AI),
  wired read-only in `g560_hw_bind.c` (`CHIPCOMMON.CHIPID` probe).
- `kernel/ec_g560_core.h/.c` — BIOS `29CN38WW` ACPI EC `0x66/0x62` read-only
  core grounded in idle `EC6662.txt` dump (writes locked until idle-vs-load
  diff proves fan byte).
- UI Theme confirmed: PR #77 (`MERGED`) **"Clean Custom Premium"** light/dark
  stack (`userspace/desktop/src/theme.c`, `design/ui/`).
- `kernel/r8169_netif_glue.h/.c` — bridges `r8169-lite` DMA frames into
  certified `netif`/`net_l2` stack (zero duplication).
- `kernel/uhci_usb_hid_bot.h/.c` — USB 1.1 UHCI `16B` TD builder, HID boot
  keyboard/mouse decoders, and Mass-Storage BOT (`USBC`/`USBS` + `READ (10)`),
  now live-wired via `g560_hw_dma.{h,c}` (1024-entry terminated FL + TD pool
  per companion controller) and `g560_hw_engines.{h,c}` (BAR4 I/O engine,
  PCI I/O+BM enable, legacy SMI clear `0xC0`, bounded `HCRESET`, 250 ms
  hot-plug `PORTSC` scan, `input_inject()` HID key-diff bridge, and DMA-safe
  BOT `READ (10)` TD builder).
- Hardening/bug-fix/opt pass: W1C IRQ acks + real `Z-NAPI` `IMR` masking,
  DMA error-path cleanup, half-page-packed TX pool (50% RAM saved) +
  `g560_lan_tx_slot_count()` ring cap (zero buffer aliasing), `g560_lan_tx_lock`
  + `g560_hda_lock`, dynamic RX wrap guard, `FS|LS` + CRC-4 strip + live
  `r8169_netif_glue` delivery + `sfence`, HDA 10 ms 128B-aligned 4-period
  cyclic BDL ring (`7680 B <= 2 pages`, fixing `count < 2` init failure),
  spec-exact HDA `CORBRP.RST` + live `CORBRP` sync (prevents 255-verb stall),
  EHCI `ASE/PSE=0`, UHCI companion discovery, `g560_runtime_service_start()`
  with exact `timer_monotonic_ns()` / `timer_frequency_hz() / 4` (250 ms at
  `PIT_HZ=100`), and `kernel/pat_wc.h` `MSR_POWER_CTL` bit-0 comment fix.
- RWEverything + `msinfo32` full silicon lock (Model `20042`, BIOS `29CN38WW`
  V2.15): CPU **Intel Pentium P6100** (`CPUID 0x00020655`, 2C/2T no HT),
  `2.00 GB` RAM (`1.87 GB` usable, MTRR WB `0..2 GB`, UMA UC `0x78000000..0x7FFFFFFF`),
  **Conexant CX20585** (`14F1:5069`, NOT ALC269) + Ironlake HDMI (`8086:2804`),
  **Elantech `ETD0600`** PS/2 touchpad (NOT Synaptics), **Seagate `ST9500325AS`**
  500 GB 5400 RPM SATA-2 HDD, **Realtek `10EC:8136 REV_02`** (BAR0 I/O `0x2000`,
  **BAR2 MMIO `0x92410000`**), **Broadcom BCM4313 `14E4:4727 REV_01`**, dual
  **HM55 RMH EHCI** (`8086:3B3C` & `8086:3B34`, **0 UHCI**), **DSDT-proven
  `EC0.ERAM` map** (`CDTS=0xB5` 70°C, `SKTB=0xB3` 68→66°C, `TMSD=0xAC` 89°C,
  `BRTS=0xB9` 100%, `ADPT=0xA3.5` AC on, `RF=0xBB`), **`_S5_=0x07` on `PM1a=0x0404`**,
  `HPET=0xFED00000` (`USE_PLATFORM_CLOCK=1`), `MCFG=0xE0000000`, `1366×768@59Hz`.
  Updated `ec_g560_core`, `g560_profile`, `g560_hw_dma`, and `g560_hw_engines`
  (dual-EHCI RMH + CX20585/HDMI codec naming); verified with zero warnings.
Next: live USB serial-log test on physical G560 (`ETD0600` Elantech init &
CX20585 pin/amp NIDs), `brcmsmac` firmware blob for BCM4313.
Exit: practical hardware I/O works on defined test hardware.

## Phase 5 — Graphics and Desktop
### 5.1 Graphics service
Display abstraction and GPU interface.
Status: kernel display primitive landed (Multiboot2 framebuffer discovery,
reservation, UC MMIO mapping, `DISPLAY_INFO` syscall, active/degraded boot
milestones) plus the `DISPLAY_PRESENT` pixel-mapping syscall (ID 52,
host-tested bounds/stride validation, ENOENT degraded contract, Ring-3
probe with kernel readback certification). GPU acceleration and the
userspace display-service process are the next batch.
### 5.2 Compositor
Windows, surfaces, damage tracking.
Status: desktop platform core implemented and unit-tested in
`userspace/desktop/` (retained scene, per-owner damage, occlusion
subtraction, frame pacing, LRU surface cache, software raster fallback,
buffer-generation rejection, crash drop path) — see `make desktop-check`.
Event-level input routing (pointer focus, click-to-focus/raise, implicit
grab, overlay priority) is implemented and tested in
`userspace/desktop/src/input.c`, including clamped conversion of PS/2
relative motion to absolute coordinates (`zd_input_pointer_relative`).
Wire-up to a live scanout surface depends on the display-service batch.
### 5.3 Shell
ZERO Bar, launcher, notifications, workspaces.
Status: shell platform services (lifecycle, workspaces, search, settings,
notifications, a11y, i18n, watchdog) are implemented as tested userspace
modules. The display service (`userspace/desktop/src/display.c`) owns the
DISPLAY_INFO/DISPLAY_PRESENT submission path — degraded/paced/empty/
suspended gating, damage merge, rect-local present contract, explicit
re-attach recovery — and is host-tested. The embedded session process
(`userspace/session/session.c`, launched by `kernel/session.c`) binds it
to the real syscalls, runs the compositor window path over a staging
framebuffer and pumps input through the router, with boot milestones
grepped in CI (live and degraded variants); shell UI chrome built on
this session remains. The automation framework
(`userspace/desktop/src/automation.c`) provides bounded, auditable
event/action rules — explicit permission grants, cooldown rate limits,
fire caps, injected actions, drainable audit ring — host-tested;
producers/consumers wire in with the shell chrome.
### 5.4 Settings
System configuration service.
Status: schema-driven settings module implemented (defaults, permissions,
scopes, dependencies, transactions, import/export, v1 migration, stats).
### 5.5 Accessibility
Semantic tree, keyboard navigation, scaling and reduced motion.
Status: semantic tree, focus traversal, announcements and en+hi localization
implemented and tested in `userspace/desktop/`.
Exit: desktop session is usable without kernel debugging tools.

## Phase 6 — Core Native Apps
File manager, terminal, browser foundation, settings, package manager, text editor/notes, PDF reader, media player, screenshot/recorder and hardware center.
Each app must have resource lifecycle policy and crash isolation.
Status/contracts: browser lifecycle core (Phase 8.5), ZERO Bar core
(applets, toggles, badges, focus) and launcher core (registry, query
ranking, launch dedup) are implemented and host-tested; engine,
rendering chrome and app surface remain.  Study Center: the
flashcard/spaced-repetition scheduler (bounded 0/1/3/7/21/60-day
ladder, lapse tracking) and focus-session core are implemented and
host-tested; PDF, OCR, formulas, dictionary and assistant attach on
these contracts later.  Media policy is binding: lawful sources only, no DRM
bypass, and no proprietary codec/container claims without tests.

## Phase 7 — Security, Update and Recovery
Firewall, permissions, encryption integration, antivirus scanning, privacy center, secure vault, update manager, snapshots and rollback.
Status: kernel crypto primitives (RFC 8439 ChaCha20-Poly1305: block,
cipher, Poly1305, key generation, AEAD — vector-tested plus tamper
negatives) landed as `kernel/crypto.c` and are linked into the kernel;
firewall/permissions/vault/privacy/audit and the integrations remain.
Exit: system can recover from controlled update and application failures.

## Phase 8 — Performance/Power
### 8.1 Resource Governor
Budgets and pressure signals.
### 8.2 Thermal
CPU/GPU thermal adaptation.
### 8.3 Battery
Power profiles and suspend.
### 8.4 Storage adaptation
HDD/SSD/NVMe policies.
### 8.5 Browser lifecycle
Active/idle/frozen/discarded tabs (plus navigation history controller:
validated URLs only, bounded back/forward).
Status: implemented and host-tested in
`userspace/desktop/src/browser.c` (clock-injected ladder, discard keeps
metadata and drops the document, crash/reload rules, bounded tabs);
wiring into a real engine remains behind these contracts.
Status: stress/soak suite (`test_stress.c`) runs 41 tab fill/drain
rounds, 100 vault cycles, 20 000 firewall decisions and 10 000 frame
recordings with exact end-state counters — host evidence for the
stress row in `VALIDATION.md`.
Exit: background work is demonstrably controlled.

## Phase 9 — Compatibility
### 9.1 Windows
Start with a narrow Win32 API slice, expand through test suites.
Status: compatibility core (lifecycle, paths, registry, DLL
bookkeeping) and the PE image validator implemented and host-tested
via `make compat-check`; the Win32 API slice starts on top of it.
### 9.2 Android
Integrate isolated Android runtime using the selected AOSP baseline.
Baseline documented: AOSP 14 (API 34), arm64-v8a primary ABI; runtime
isolated in its own userspace compartment.  Claims policy: only
tested-matrix combinations may be claimed — tested matrix is currently
empty, so no Android support is claimed.
### 9.3 Packaging
Make compatibility runtimes independently updateable.
Exit: defined application compatibility matrix, not vague “supports Windows/Android”.

## Phase 10 — AI and Automation
AI broker, local/remote model adapters, system search, diagnostics, coding assistant, study assistant, automation engine and performance explanations.
AI is optional and event-driven.
Status: automation engine landed in 5.3a; the AI broker (permission
grants, backend selection with remote downgrade, bounded queue, wipe-on-
drain, dormant-until-submit) is implemented and host-tested in
`userspace/desktop/src/ai.c`.  Adapters, assistants and explanations
remain.  The ZEROOS AI platform is separate from Forge AI.

## Phase 11 — Ecosystem
Cloud sync, device link, offline maps, smart-home integrations, P2P transfer, themes/widgets, localization expansion, developer SDK and package repository.
Contracts: cloud/device features are offline-first (every surface works
without network) and gate each device/account behind explicit
permissions.  Gaming platform: performance profiles, FPS monitoring and
overlay, controller support, low-latency modes and a cooperative
resource policy sharing the governor — none of these may claim support
without measured evidence.
Status: FPS monitor (clock-injected sliding window, frame-time
percentiles, budget-breach counting) and the three performance
profiles (8/16/33 ms budgets published for the governor) are
implemented and host-tested; overlay, controller support and
device-level low-latency remain — no support claimed for them.

## Phase 12 — Release Engineering
Hardware certification matrix, release channels, LTS branch, security advisories, rollback tests, upgrade tests and long-term maintenance.
Major releases should not require users to accept avoidable regressions.

## Cross-Phase Gate
Every phase must pass:
A. functional tests
B. failure tests
C. resource tests
D. security review
E. documentation update
F. migration/upgrade analysis
G. QEMU/hardware validation as applicable.

## Current Recommended Execution
Do not jump from the current kernel foundation directly to UI/AI.
First stabilize scheduler/process/thread invariants, then establish ring-3 and syscall contracts. Everything above those boundaries becomes substantially safer after that.


## Advanced-First Stage Policy

The following stages are dependency gates, not “basic → advanced” maturity levels.

### Phase/Stage Quality Rule

Every stage targets the production architecture appropriate to its scope:

- Stage 0: production engineering, reproducibility, CI and architecture governance.
- Stage 1: production kernel, scheduler, memory, process/thread and interrupt architecture.
- Stage 2: production userspace, syscall ABI, executable runtime, services and IPC.
- Stage 3: production storage, VFS, filesystem, cache, recovery and persistent-data integrity (implemented; see STORAGE.md, VFS.md, ZJFS.md — PARTIAL items are listed in STORAGE.md §12).
- Stage 4: production hardware, drivers, networking, audio, display, power and thermal architecture.
- Stage 5: production graphics, compositor, window system, shell, search, settings, notifications and accessibility.

Do not create a “basic version” with the intention of replacing it later.

### Production Exit Gate

Every stage must pass:
1. functional tests;
2. negative/failure tests;
3. stress/soak tests where applicable;
4. security review;
5. resource/performance review;
6. recovery validation;
7. CI;
8. QEMU;
9. supported-hardware validation where applicable;
10. documentation synchronization.

A stage may remain PARTIAL when a genuine external dependency blocks activation, but its final production contract must already be defined and its independent implementation must be mature.


## Current Stage Snapshot — 2026-10-04
Implementation estimates: Stage 1 **92%**, Stage 2 **82%**, Stage 3 **45%**, Stage 4 **39%**, Stage 5 **41%**, Stage 6 **20%**, Stage 7 **12%**, Stage 8 **12%**, Stage 9 **12%**, Stage 10 **6%**; overall **~44%**. These are evidence-weighted engineering estimates, not code-line percentages. Stage 2 is the active priority after recent exec/timed-wait/ELF hardening.
