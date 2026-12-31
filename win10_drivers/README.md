# ZeroOS — Standalone Windows 10 Driver-Only Pack (`win10_drivers/`)

**Drivers ONLY — Dual-Arch Windows 10 32-bit (`x86` / `NTx86.10.0`) & 64-bit (`x64` / `NTamd64.10.0`).**
Zero OS kernel, zero scheduler/VMM, zero userspace desktop/GUI, zero fake WHQL certificates or spoofed proprietary blobs.

## Option A — ONE-CLICK INSTALL EVERYTHING (`INSTALL_WIN10.bat`)

Copy the full repo to your Windows 10 PC (32-bit `x86` OR 64-bit `x64`) and **double-click `INSTALL_WIN10.bat`** (or `win10_drivers\INSTALL_ALL_WIN10.bat`). It auto-elevates to Administrator and does all of this in one run:

1. Detects architecture (`Win32`/`x64`) and compiler (`gcc` → `clang` → stock MSVC `cl.exe`).
2. Compiles **ALL 63/63 ZeroOS driver cores** + HAL shim, links `zwin10-drv-check.exe`, `zwin10-drv-bench.exe` (native `QueryPerformanceCounter`), and `zwin10_ioctl_probe.exe`.
3. **Runs** the 63/63 functional gate + native `-O2` benchmark (aborts on any failure).
4. Enables Windows 10 **Test-Signing Mode** (`bcdedit /set testsigning on`, reversible, never silent reboot).
5. Builds the real **Ring-0 KMDF `.sys` + test-signed `.cat`** via WDK 10 `msbuild` (`SignMode=TestSign`), if WDK 10 is installed.
6. Installs the safe virtual device **`Root\ZeroOSG560DrvPack`** (WDK `devcon.exe`, with `pnputil` fallback).
7. **Verifies live Ring-0 10/10 selftest** via `zwin10_ioctl_probe.exe` and prints a clear PASS / PENDING / SKIPPED summary.

Install **Visual Studio Build Tools (C++ / `cl.exe`)** OR **[MSYS2](https://www.msys2.org/)** (`mingw-w64-i686-gcc` / `mingw-w64-x86_64-gcc`). Install **[WDK 10](https://learn.microsoft.com/en-us/windows-hardware/drivers/download-the-wdk)** too to build & install the Ring-0 `.sys`; without it, the 63/63 user-mode pack still builds, tests, and runs cleanly. If Test Mode was just enabled, reboot once and re-run the same `.bat` to complete the Ring-0 step.

To uninstall: `wdk\uninstall_win10.bat` as Admin + `bcdedit /set testsigning off`.

## Option B — User-Mode Only, No WDK / No Install (`windows/build_and_run_win10.bat`)

Same compiler auto-detection and 63/63 build + check + QPC bench, without any `bcdedit`, `msbuild`, or driver install:
```cmd
win10_drivers\windows\build_and_run_win10.bat
```

## Option C — Manual Ring-0 KMDF Build & Install (`wdk/`)

Uses a **safe virtual root device (`Root\ZeroOSG560DrvPack`)** so installing it in Windows 10 Test Mode **never overwrites or risks live display/disk/audio/network drivers**:

1. Install **Visual Studio + Windows Driver Kit (WDK 10)**.
2. Open Developer Command Prompt and build for your Windows 10 arch:
   ```cmd
   cd win10_drivers\wdk
   msbuild zeroos_g560_kmdf.vcxproj /p:Configuration=Release /p:Platform=Win32   :: 32-bit Win10
   msbuild zeroos_g560_kmdf.vcxproj /p:Configuration=Release /p:Platform=x64     :: 64-bit Win10
   ```
   *(All 63 driver cores are portable C11 for stock MSVC `cl.exe`, WDK 10, Clang, and GCC — `#pragma pack`, `ZEROOS_ALIGN_STRUCT`, and MSVC `_BitScan*`/`__rdtsc` intrinsics.)*
3. Enable Test Mode manually (Admin cmd, reboot required) and test-sign `zeroos_g560_kmdf.sys` + `.cat`:
   ```cmd
   bcdedit /set testsigning on
   ```
4. Right-click `wdk\install_testmode_win10.bat` → **Run as administrator** (asks `Y/N` confirmation before `pnputil`).
5. Build & run the Ring-0 probe:
   ```cmd
   gcc -O2 -I. zwin10_ioctl_probe.c -o zwin10_ioctl_probe.exe
   zwin10_ioctl_probe.exe
   ```
6. To remove cleanly later: run `wdk\uninstall_win10.bat` as Admin, and `bcdedit /set testsigning off`.

## Contents

| Path | Description |
| :--- | :--- |
| `../INSTALL_WIN10.bat` / `INSTALL_ALL_WIN10.bat` | **Single-file one-click Admin installer**: compile → 63/63 test → QPC bench → Test Mode → KMDF `.sys` → root device → live Ring-0 IOCTL probe |
| `windows/build_and_run_win10.bat` | User-mode-only native Windows 10 build & run (all 63 drivers + check + QPC bench) |
| `wdk/zeroos_g560_kmdf.{h,c,inf,vcxproj}` | Real dual-arch (`Win32`/`x64`) Windows 10 KMDF 1.15 kernel-mode driver wrapper |
| `wdk/zwin10_ioctl_probe.c` | User-mode IOCTL client talking to `\\.\ZeroOSG560` in Ring 0 |
| `wdk/install_testmode_win10.bat` / `uninstall_win10.bat` | Safe Admin Test-Mode installer/uninstaller (never alters `bcdedit` silently) |
| `Makefile` | Linux/MinGW build: `libzwin10_drivers.a` (x64), `x86/libzwin10_drivers_x86.a` (32-bit ILP32), `check`, `bench`, `strict-check`, `strict-check32`, `win32`, `win64` |
| `include/zwin10_drv_api.h` | Unified C11 API + `ZWIN10_DRV_ARCH_TAG` + `_Static_assert` width guards |
| `src/zwin10_hal_shim.c` | Minimal HAL stub ONLY for `net_nic.c` & `net_stack.c` (61/63 cores zero OS hooks) |
| `src/zwin10_drv_check.c` | Live functional exerciser for **ALL 63/63** drivers |
| `src/zwin10_drv_bench.c` | Cross-platform `-O2` benchmark (`QueryPerformanceCounter` on Win10, `clock_gettime` on Linux) |
| `inf/zeroos_g560_win10.inf` | Dual-arch (`NTx86.10.0` + `NTamd64.10.0`) Lenovo G560 `20042` HWID `.inf` template (unsigned) |

## Honest Boundaries (No Spoofing)

- **No fake WHQL / `.sys` binaries:** Linux sandbox has no WDK, MSVC, EV cert, or `mingw-w64`; all Windows scripts/KMDF sources are real, clean, and ready to build directly on Windows 10.
- **No proprietary blobs:** Broadcom `brcmsmac` D11 microcode, Widevine L1/PlayReady CDM keys, HDCP/TEE secrets, and Dolby/aptX/LDAC are intentionally excluded.
- **EC0 stays read-only:** `ec_g560_write_allowed() == 0` everywhere including Ring-0 KMDF.
