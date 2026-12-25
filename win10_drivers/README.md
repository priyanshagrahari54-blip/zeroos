# ZeroOS — Standalone Windows 10 Driver-Only Pack (`win10_drivers/`)

**Drivers ONLY — Dual-Arch Windows 10 32-bit (`x86` / `NTx86.10.0`) & 64-bit (`x64` / `NTamd64.10.0`).**
Zero OS kernel, zero scheduler/VMM, zero userspace desktop/GUI, zero fake WHQL certificates or spoofed proprietary blobs.

## Contents

| Path | Description |
| :--- | :--- |
| `Makefile` | Standalone build for `libzwin10_drivers.a` (**64-bit**), `x86/libzwin10_drivers_x86.a` (**32-bit x86 ILP32**, `-m32`), `zwin10-drv-check`, `zwin10-drv-bench`, `strict-check`, `strict-check32`, plus optional `win32` (`i686-w64-mingw32-gcc`) & `win64` (`x86_64-w64-mingw32-gcc`) PE targets |
| `include/zwin10_drv_api.h` | Unified C11 API + `ZWIN10_DRV_ARCH_TAG` (`x86-32` / `x64-64`) + `_Static_assert` width guards |
| `src/zwin10_hal_shim.c` | Minimal HAL stub satisfying only `net_nic.c` and `net_stack.c` (`klog`, `pci_*`, `page_alloc_*`, `spin_*`, `sandbox_*`, `timer_ticks`/`task_*`) — 61 of 63 cores require zero OS hooks |
| `src/zwin10_drv_check.c` | Real live functional exerciser for **ALL 63/63** drivers with per-driver PASS/FAIL table and Windows 10 role/HWID mapping |
| `src/zwin10_drv_bench.c` | Full `-O2` host benchmark across graphics, video (I420 + NV12 bilinear), audio, storage, Wi-Fi, LAN, firewall, USB, input, Bluetooth, EC0/power, crypto, concurrency, and 10/10 gate |
| `inf/zeroos_g560_win10.inf` | Unsigned dual-arch (`NTx86.10.0` + `NTamd64.10.0`) Lenovo G560 (`20042`) Hardware-ID `.inf` template locked directly to `kernel/g560_profile.h` |

## Build & Run

```bash
cd win10_drivers
make                # Build 64-bit libzwin10_drivers.a + check + bench
make check          # Run ALL 63/63 driver functional checks
make bench          # Run full -O2 driver benchmark suite
make strict-check   # Max GCC strict check (64-bit x64, 63/63 -> 0 warnings)
make lib32          # Build real 32-bit x86 (ILP32, -m32) libzwin10_drivers_x86.a
make strict-check32 # Max GCC strict check (32-bit x86, 63/63 -> 0 warnings)
make win32          # Optional: PE32 .exe/.a build once i686-w64-mingw32-gcc is installed
make win64          # Optional: PE64 .exe/.a build once x86_64-w64-mingw32-gcc is installed
```

## Honest Windows 10 32-bit / 64-bit Boundaries

- **What IS real here:** All 63 pure-integer, zero-FP/SIMD, freestanding C11 driver cores compile cleanly for **both 32-bit x86 (`ILP32`, `-m32`) and 64-bit x64 (`LP64`)**, pass 63/63 live functional checks, and pass maximum strict compiler warnings with zero errors.
- **What is NOT spoofed / requires external tools:**
  - Retail Windows 10 32-bit or 64-bit kernel-mode `.sys` (KMDF/WDM) binaries require **MSVC + Windows Driver Kit (WDK) + HLK + EV code-signing certificate** (Microsoft WHQL).
  - `win32` / `win64` MinGW PE cross-compiles require `mingw-w64` (`i686-w64-mingw32-gcc` / `x86_64-w64-mingw32-gcc`, not preinstalled in this Linux sandbox).
  - On Windows 10 32-bit (`NTx86`), total virtual address space is capped by OS design (4 GB physical / 2–3 GB user); ZeroOS driver cores allocate **0 bytes heap** so they are ideal for tight memory envelopes.
  - Proprietary blobs/licenses are intentionally excluded: Broadcom `brcmsmac` D11 microcode, Widevine L1/PlayReady CDM keys, HDCP/TEE secrets, Dolby/aptX/LDAC.
  - Benchmark numbers are measured on the **Linux build host CPU at `-O2`**, not physical Lenovo G560 P6100 silicon or Windows WDF kernel DPC latency.
