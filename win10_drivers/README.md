# ZeroOS — Standalone Windows 10 Driver-Only Pack (`win10_drivers/`)

**Drivers ONLY.** Zero OS kernel, zero scheduler/VMM, zero userspace desktop/GUI, zero fake WHQL certificates or spoofed proprietary blobs.

## Contents

| Path | Description |
| :--- | :--- |
| `Makefile` | Standalone build for `libzwin10_drivers.a` (all **63** driver cores + minimal HAL shim), `zwin10-drv-check`, `zwin10-drv-bench`, `strict-check`, and optional `win64` MinGW PE64 target |
| `include/zwin10_drv_api.h` | Unified C11 API + catalog descriptor for all 63 driver cores |
| `src/zwin10_hal_shim.c` | Minimal HAL stub satisfying only `net_nic.c` and `net_stack.c` (`klog`, `pci_*`, `page_alloc_*`, `spin_*`, `sandbox_*`) — 61 of 63 cores require zero OS hooks |
| `src/zwin10_drv_check.c` | Real live functional exerciser for **ALL 63/63** drivers with per-driver PASS/FAIL table and Windows 10 role/HWID mapping |
| `src/zwin10_drv_bench.c` | Full `-O2` host benchmark across graphics, video, audio, storage, Wi-Fi, LAN, firewall, USB, input, Bluetooth, EC0/power, crypto, concurrency, and 10/10 gate |
| `inf/zeroos_g560_win10.inf` | Unsigned Lenovo G560 (`20042`) Windows 10 x64 Hardware-ID `.inf` template locked directly to `g560_profile.h` |

## Build & Run

```bash
cd win10_drivers
make              # Builds libzwin10_drivers.a + zwin10-drv-check + zwin10-drv-bench
make check        # Runs ALL 63/63 driver functional checks
make bench        # Runs full -O2 driver benchmark suite
make strict-check # Compiles ALL 63/63 cores under maximum GCC strict flags
make win64        # Optional: builds PE64 .a + .exe binaries when mingw-w64 is installed
```

## Honest Windows 10 Boundaries

- **What IS real here:** All 63 pure-integer, zero-FP/SIMD, freestanding C11 driver cores compile cleanly into one standalone driver-only static library (`libzwin10_drivers.a`), pass 63/63 live functional checks, and pass maximum strict compiler warnings with zero errors.
- **What is NOT spoofed / requires external tools:**
  - Retail Windows 10 kernel-mode `.sys` (KMDF/WDM) binaries require **MSVC + Windows Driver Kit (WDK) + HLK + EV code-signing certificate** (Microsoft WHQL).
  - `win64` MinGW PE64 cross-compile requires `x86_64-w64-mingw32-gcc` (not preinstalled in this Linux sandbox).
  - Proprietary blobs/licenses are intentionally excluded: Broadcom `brcmsmac` D11 microcode, Widevine L1/PlayReady CDM keys, HDCP/TEE secrets, Dolby/aptX/LDAC.
  - Benchmark numbers are measured on the **Linux build host CPU at `-O2`**, not physical Lenovo G560 P6100 silicon or Windows WDF kernel DPC latency.
