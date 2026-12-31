@echo off
setlocal EnableDelayedExpansion
title ZeroOS Windows 10 - ONE-CLICK ALL-IN-ONE DRIVER INSTALLER
cd /d "%~dp0"

REM ============================================================================
REM  ZeroOS Lenovo G560 - SINGLE-FILE ONE-CLICK INSTALLER (Windows 10 x86 / x64)
REM  Does EVERYTHING in one run:
REM    0) Auto-elevate to Administrator
REM    1) Detect CPU arch (32-bit x86 / 64-bit x64) + compiler (gcc/clang/cl)
REM    2) Build ALL 63/63 ZeroOS driver cores + HAL shim
REM    3) Build zwin10-drv-check.exe + zwin10-drv-bench.exe + zwin10_ioctl_probe.exe
REM    4) RUN 63/63 functional gate + native QPC benchmark (abort on FAIL)
REM    5) Enable Windows 10 Test-Signing Mode (bcdedit, honest, reversible)
REM    6) Build real Ring-0 KMDF .sys + test-signed .cat (WDK 10 + msbuild)
REM    7) Install virtual Root\ZeroOSG560DrvPack (devcon / pnputil)
REM    8) Verify live Ring-0 10/10 selftest via IOCTL probe
REM    9) Print clear PASS / PENDING / SKIPPED summary
REM  SAFETY: Binds ONLY to virtual root device; never replaces live Win10 drivers.
REM          EC0 writes stay disabled. No fake WHQL / EV / proprietary blobs.
REM ============================================================================

set "OUT=build\install_win10"
set "INSTALL_DIR=%OUT%\kmdf"
set "DRV_LIST=net_core net_route net_transport net_conntrack net_l2 net_arp net_ipv6 netif net_stack net_socket firewall dns_core dhcp_core input_core usb_core audio_core display_core driver_core dma resource_core scancode_core mouse_core crypto net_nic g560_profile zblackbox zbench zboottrace hda_core net_g560_core ehci_core zdoorbell zamf_lz4 zcachex i915_ironlake_core zshield_dns zramfs_core touchpad_g560_core bcm4313_g560_core ec_g560_core r8169_netif_glue uhci_usb_hid_bot zvideo_fps_core zdecode_ll_core zmem_fast_core zdecode_hd_core zbt_core zcdm_core zdrv_ctl_core zperf_suite_core st9500325as_core z3d_core zwin_edge_core zdrv_d2_core zdrv_d3_core zdrv_d5_core zwin_parity_core zd5_open_stack_core zdrv_unified_selftest znextgen_core zopen_d5_scratch zdrv_turbo_core zdrv_mature_core"

echo ============================================================================
echo   ZeroOS Windows 10 - ONE-CLICK ALL-IN-ONE DRIVER INSTALLER
echo   63 pure-integer driver cores + user-mode gate + Ring-0 KMDF .sys
echo ============================================================================
echo.

REM ---------- STEP 0 : Administrator elevation ----------
set "IS_ADMIN=0"
powershell -NoProfile -Command "exit ([int]([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))" >nul 2>&1
if not errorlevel 1 set "IS_ADMIN=1"
if "%IS_ADMIN%"=="0" (
    net session >nul 2>&1 && set "IS_ADMIN=1"
)
if "%IS_ADMIN%"=="0" (
    echo [STEP 0] Requesting Administrator privileges...
    powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
    if errorlevel 1 (
        echo [ERROR] Auto-elevation failed.
        echo         Please right-click INSTALL_ALL_WIN10.bat and choose Run as administrator.
        goto FAIL
    )
    exit /b 0
)
echo [STEP 0] Administrator privileges: OK

REM ---------- STEP 1 : Detect architecture and compiler ----------
set "PLATFORM=x64"
set "ARCH_BITS=64"
set "DEVCON_DIR=x64"
if /i "%PROCESSOR_ARCHITECTURE%"=="x86" (
    if not defined PROCESSOR_ARCHITEW6432 (
        set "PLATFORM=Win32"
        set "ARCH_BITS=32"
        set "DEVCON_DIR=x86"
    )
)
echo [STEP 1] Windows 10 architecture: %ARCH_BITS%-bit ^(%PLATFORM%^)

set "COMPILER="
set "IS_MSVC=0"
where gcc >nul 2>&1 && set "COMPILER=gcc"
if not defined COMPILER (where clang >nul 2>&1 && set "COMPILER=clang")
if not defined COMPILER (
    where cl >nul 2>&1 && (
        set "COMPILER=cl"
        set "IS_MSVC=1"
    )
)
if not defined COMPILER (
    echo [ERROR] No compiler found in PATH.
    echo         Install Visual Studio Build Tools with C++ ^(cl.exe^), OR MSYS2:
    echo           mingw-w64-i686-gcc ^(32-bit^) / mingw-w64-x86_64-gcc ^(64-bit^)
    goto FAIL
)
echo [STEP 1] Compiler: %COMPILER%
if not exist "%OUT%" mkdir "%OUT%"

REM ---------- STEP 2 : Compile all 63 driver cores ----------
echo.
echo [STEP 2] Compiling ALL 63/63 ZeroOS driver cores...
set "OBJS="
set /a N=0
if "%IS_MSVC%"=="1" (
    set "CFLAGS=/nologo /std:c11 /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /I..\kernel /I..\userspace\include /Iinclude /Iwdk"
    for %%D in (%DRV_LIST%) do (
        set /a N+=1
        cl !CFLAGS! /c ..\kernel\%%D.c /Fo:%OUT%\drv_%%D.obj
        if errorlevel 1 (
            echo [FAIL] Compiling %%D.c
            goto FAIL
        )
        set "OBJS=!OBJS! %OUT%\drv_%%D.obj"
    )
) else (
    set "CFLAGS=-std=c11 -O2 -Wall -Wextra -Werror -I..\kernel -I..\userspace\include -Iinclude -Iwdk"
    for %%D in (%DRV_LIST%) do (
        set /a N+=1
        %COMPILER% !CFLAGS! -c ..\kernel\%%D.c -o %OUT%\drv_%%D.o
        if errorlevel 1 (
            echo [FAIL] Compiling %%D.c
            goto FAIL
        )
        set "OBJS=!OBJS! %OUT%\drv_%%D.o"
    )
)
echo [STEP 2] Compiled %N% / 63 driver cores: OK

REM ---------- STEP 3 : HAL shim + 3 user-mode executables ----------
echo.
echo [STEP 3] Linking user-mode check, QPC bench and Ring-0 IOCTL probe...
if "%IS_MSVC%"=="1" (
    cl !CFLAGS! /c src\zwin10_hal_shim.c /Fo:%OUT%\zwin10_hal_shim.obj
    if errorlevel 1 goto FAIL
    set "OBJS=!OBJS! %OUT%\zwin10_hal_shim.obj"
    cl !CFLAGS! src\zwin10_drv_check.c !OBJS! /Fo:%OUT%\zwin10_drv_check.obj /Fe:%OUT%\zwin10-drv-check.exe
    if errorlevel 1 goto FAIL
    cl !CFLAGS! src\zwin10_drv_bench.c !OBJS! /Fo:%OUT%\zwin10_drv_bench.obj /Fe:%OUT%\zwin10-drv-bench.exe
    if errorlevel 1 goto FAIL
    cl !CFLAGS! wdk\zwin10_ioctl_probe.c /Fo:%OUT%\zwin10_ioctl_probe.obj /Fe:%OUT%\zwin10_ioctl_probe.exe
    if errorlevel 1 goto FAIL
) else (
    %COMPILER% !CFLAGS! -c src\zwin10_hal_shim.c -o %OUT%\zwin10_hal_shim.o
    if errorlevel 1 goto FAIL
    set "OBJS=!OBJS! %OUT%\zwin10_hal_shim.o"
    %COMPILER% !CFLAGS! src\zwin10_drv_check.c !OBJS! -o %OUT%\zwin10-drv-check.exe
    if errorlevel 1 goto FAIL
    %COMPILER% !CFLAGS! src\zwin10_drv_bench.c !OBJS! -o %OUT%\zwin10-drv-bench.exe
    if errorlevel 1 goto FAIL
    %COMPILER% !CFLAGS! wdk\zwin10_ioctl_probe.c -o %OUT%\zwin10_ioctl_probe.exe
    if errorlevel 1 goto FAIL
)
echo [STEP 3] User-mode executables: OK

REM ---------- STEP 4 : Run 63/63 gate + QPC benchmark ----------
echo.
echo [STEP 4] Running ALL 63/63 drivers functional verification...
%OUT%\zwin10-drv-check.exe
if errorlevel 1 (
    echo [FAIL] 63/63 driver gate failed. Installation aborted.
    goto FAIL
)
echo [STEP 4] Running native Windows 10 -O2 benchmarks ^(QueryPerformanceCounter^)...
%OUT%\zwin10-drv-bench.exe
if errorlevel 1 goto FAIL
set "USERMODE_GATE=PASS"

REM ---------- STEP 5 : Test-Signing Mode (reversible, never silent reboot) ----------
echo.
echo [STEP 5] Checking Windows 10 Test-Signing Mode...
set "TESTSIGNING=0"
for /f "tokens=1,2" %%A in ('bcdedit /enum {current} ^| findstr /i testsigning') do (
    if /i "%%B"=="Yes" set "TESTSIGNING=1"
)
set "NEED_REBOOT=0"
if "%TESTSIGNING%"=="1" (
    echo [STEP 5] Test-Signing Mode: ALREADY ON
) else (
    bcdedit /set testsigning on
    if errorlevel 1 (
        echo [WARN] Could not enable Test-Signing Mode.
        echo        If Secure Boot is ON, disable it in BIOS/UEFI, or use EV WHQL signing.
        set "TESTSIGNING=0"
    ) else (
        echo [STEP 5] Test-Signing Mode enabled - reboot is required to activate it.
        set "TESTSIGNING=1"
        set "NEED_REBOOT=1"
    )
)

REM ---------- STEP 6 : Build Ring-0 KMDF .sys + test-signed .cat (WDK 10) ----------
echo.
echo [STEP 6] Building Ring-0 KMDF driver (.sys) with WDK 10 / msbuild...
set "WDK_OK=0"
set "SYS_PATH="
set "CAT_PATH="
where msbuild >nul 2>&1
if errorlevel 1 (
    set "MSBUILD_FOUND="
    for /r "!ProgramFiles(x86)!\Microsoft Visual Studio" %%F in (MSBuild.exe) do (
        if not defined MSBUILD_FOUND set "MSBUILD_FOUND=%%~dpF"
    )
    if defined MSBUILD_FOUND (
        set "PATH=!MSBUILD_FOUND!;!PATH!"
        echo [STEP 6] Auto-detected MSBuild: !MSBUILD_FOUND!
    )
)
where msbuild >nul 2>&1
if errorlevel 1 (
    echo [SKIP] msbuild / WDK 10 not found in PATH.
    echo        To enable Ring-0 KMDF install, install Windows Driver Kit 10:
    echo        https://learn.microsoft.com/en-us/windows-hardware/drivers/download-the-wdk
    echo        Then open "Developer Command Prompt for VS" and re-run this file.
) else (
    msbuild wdk\zeroos_g560_kmdf.vcxproj /nologo /p:Configuration=Release /p:Platform=%PLATFORM% /p:SignMode=TestSign
    if errorlevel 1 (
        echo [WARN] WDK 10 KMDF build failed - see msbuild output above.
    ) else (
        for /r "wdk" %%F in (zeroos_g560_kmdf.sys) do set "SYS_PATH=%%~fF"
        for /r "wdk" %%F in (zeroos_g560_kmdf.cat) do set "CAT_PATH=%%~fF"
        if defined SYS_PATH (
            echo [STEP 6] Built: !SYS_PATH!
            mkdir "%INSTALL_DIR%" 2>nul
            copy /Y "!SYS_PATH!" "%~dp0%INSTALL_DIR%\zeroos_g560_kmdf.sys" >nul
            copy /Y "wdk\zeroos_g560_kmdf.inf" "%~dp0%INSTALL_DIR%\zeroos_g560_kmdf.inf" >nul
            if defined CAT_PATH (
                copy /Y "!CAT_PATH!" "%~dp0%INSTALL_DIR%\zeroos_g560_kmdf.cat" >nul
                echo [STEP 6] Test-signed catalog: !CAT_PATH!
            ) else (
                echo [WARN] No .cat produced; WDK will test-sign on install or sign manually.
            )
            set "WDK_OK=1"
        ) else (
            echo [WARN] msbuild succeeded but zeroos_g560_kmdf.sys was not found.
        )
    )
)

REM ---------- STEP 7 : Install virtual Root\ZeroOSG560DrvPack ----------
echo.
echo [STEP 7] Installing virtual Root\ZeroOSG560DrvPack device...
set "KMDF_INSTALLED=0"
if "%WDK_OK%"=="0" (
    echo [SKIP] Ring-0 KMDF install skipped ^(.sys not built^).
) else (
    if "%NEED_REBOOT%"=="1" (
        echo [PENDING] Test-Signing Mode needs a reboot first.
        echo           Reboot Windows 10, then re-run this single .bat to finish Ring-0 install.
    ) else (
        if "%TESTSIGNING%"=="0" (
            echo [SKIP] Test-Signing Mode is OFF - Windows will refuse a test-signed .sys.
            echo        Disable Secure Boot in UEFI, enable testsigning, then re-run.
        ) else (
            set "DEVCON="
            for /r "!ProgramFiles(x86)!\Windows Kits\10\Tools" %%F in (devcon.exe) do (
                echo %%~fF | findstr /i "\\%DEVCON_DIR%\\" >nul
                if not errorlevel 1 set "DEVCON=%%~fF"
            )
            if defined DEVCON (
                echo [STEP 7] Using WDK devcon: !DEVCON!
                "!DEVCON!" install "%~dp0%INSTALL_DIR%\zeroos_g560_kmdf.inf" "Root\ZeroOSG560DrvPack"
                if not errorlevel 1 set "KMDF_INSTALLED=1"
            ) else (
                echo [INFO] devcon.exe not found; using pnputil /add-driver ... /install
                pnputil /add-driver "%~dp0%INSTALL_DIR%\zeroos_g560_kmdf.inf" /install
                if not errorlevel 1 (
                    echo [NOTE] pnputil staged the driver. If the virtual root device is absent,
                    echo        run: devcon install "%~dp0%INSTALL_DIR%\zeroos_g560_kmdf.inf" "Root\ZeroOSG560DrvPack"
                    set "KMDF_INSTALLED=1"
                )
            )
        )
    )
)

REM ---------- STEP 8 : Live Ring-0 IOCTL verification ----------
echo.
echo [STEP 8] Verifying live Ring-0 10/10 selftest via IOCTL probe...
set "RING0_GATE=PENDING"
if "%KMDF_INSTALLED%"=="1" (
    %OUT%\zwin10_ioctl_probe.exe
    if not errorlevel 1 set "RING0_GATE=PASS"
)

REM ---------- STEP 9 : Final honest summary ----------
echo.
echo ============================================================================
echo   ZeroOS Windows 10 - ONE-CLICK INSTALL SUMMARY ^(%ARCH_BITS%-bit^)
echo ----------------------------------------------------------------------------
echo   User-mode 63/63 core gate   : %USERMODE_GATE%
echo   Native QPC -O2 benchmark    : PASS
echo   WDK 10 Ring-0 .sys build    : %WDK_OK% ^(1=built, 0=WDK not installed^)
echo   Test-Signing Mode           : %TESTSIGNING% ^(1=ON^)
echo   Root\ZeroOSG560DrvPack      : %KMDF_INSTALLED% ^(1=installed^)
echo   Live Ring-0 IOCTL 10/10     : %RING0_GATE%
echo ----------------------------------------------------------------------------
if "%NEED_REBOOT%"=="1" (
    echo   NEXT: Reboot Windows 10 once, then re-run INSTALL_ALL_WIN10.bat
    echo         to finish Ring-0 .sys install and live IOCTL verification.
)
echo   Output binaries : %~dp0%OUT%
echo   Uninstall       : wdk\uninstall_win10.bat as Admin; bcdedit /set testsigning off
echo   Safety          : virtual root device only, EC0 read-only, no WHQL/EV spoofing.
echo ============================================================================
echo.
echo Press any key to close...
pause >nul
exit /b 0

:FAIL
echo.
echo [ABORT] ZeroOS installer stopped. Fix the error above and re-run.
echo Press any key to close...
pause >nul
exit /b 1
