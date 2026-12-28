@echo off
setlocal enabledelayedexpansion
REM ============================================================================
REM ZeroOS Windows 10 Driver-Only Pack (32-bit x86 / 64-bit x64)
REM One-Click Native Build & Run INSIDE Windows 10 (no WDK required!)
REM ============================================================================
cd /d "%~dp0\.."

echo ===========================================================================
echo  ZeroOS Windows 10 Driver-Only Pack — Native Build & Run (x86 / x64)
echo ===========================================================================

set "COMPILER="
set "IS_MSVC=0"
where gcc >nul 2>&1 && set "COMPILER=gcc"
if not defined COMPILER (
    where clang >nul 2>&1 && set "COMPILER=clang"
)
if not defined COMPILER (
    where cl >nul 2>&1 && (
        set "COMPILER=cl"
        set "IS_MSVC=1"
    )
)
if not defined COMPILER (
    echo [ERROR] No GCC/MinGW, Clang, or MSVC cl.exe found in PATH.
    echo         Choose either:
    echo           1^) Visual Studio Build Tools / Developer Command Prompt ^(cl.exe^), OR
    echo           2^) MSYS2 ^(https://www.msys2.org/^):
    echo              * 32-bit Windows 10: pacman -S mingw-w64-i686-gcc
    echo              * 64-bit Windows 10: pacman -S mingw-w64-x86_64-gcc
    exit /b 1
)

echo [INFO] Using compiler: %COMPILER%
if "%IS_MSVC%"=="0" (
    %COMPILER% --version | findstr /r "." | more +0 >nul
)
if not exist build\win mkdir build\win

set "DRV_LIST=net_core net_route net_transport net_conntrack net_l2 net_arp net_ipv6 netif net_stack net_socket firewall dns_core dhcp_core input_core usb_core audio_core display_core driver_core dma resource_core scancode_core mouse_core crypto net_nic g560_profile zblackbox zbench zboottrace hda_core net_g560_core ehci_core zdoorbell zamf_lz4 zcachex i915_ironlake_core zshield_dns zramfs_core touchpad_g560_core bcm4313_g560_core ec_g560_core r8169_netif_glue uhci_usb_hid_bot zvideo_fps_core zdecode_ll_core zmem_fast_core zdecode_hd_core zbt_core zcdm_core zdrv_ctl_core zperf_suite_core st9500325as_core z3d_core zwin_edge_core zdrv_d2_core zdrv_d3_core zdrv_d5_core zwin_parity_core zd5_open_stack_core zdrv_unified_selftest znextgen_core zopen_d5_scratch zdrv_turbo_core zdrv_mature_core"

set "OBJS="

echo [STEP 1/4] Compiling ALL 63 ZeroOS driver cores...
if "%IS_MSVC%"=="1" (
    set "CLFLAGS=/nologo /std:c11 /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /I..\kernel /I..\userspace\include /Iinclude"
    for %%D in (%DRV_LIST%) do (
        cl !CLFLAGS! /c ..\kernel\%%D.c /Fo:build\win\drv_%%D.obj
        if errorlevel 1 (
            echo [FAIL] Failed compiling %%D.c
            exit /b 1
        )
        set "OBJS=!OBJS! build\win\drv_%%D.obj"
    )
    echo [STEP 2/4] Compiling minimal Windows HAL shim + linking executables...
    cl !CLFLAGS! /c src\zwin10_hal_shim.c /Fo:build\win\zwin10_hal_shim.obj
    if errorlevel 1 exit /b 1
    set "OBJS=!OBJS! build\win\zwin10_hal_shim.obj"
    cl !CLFLAGS! src\zwin10_drv_check.c !OBJS! /Fo:build\win\zwin10_drv_check.obj /Fe:build\win\zwin10-drv-check.exe
    if errorlevel 1 exit /b 1
    cl !CLFLAGS! src\zwin10_drv_bench.c !OBJS! /Fo:build\win\zwin10_drv_bench.obj /Fe:build\win\zwin10-drv-bench.exe
    if errorlevel 1 exit /b 1
) else (
    set "CFLAGS=-std=c11 -O2 -Wall -Wextra -Werror -I..\kernel -I..\userspace\include -Iinclude"
    for %%D in (%DRV_LIST%) do (
        %COMPILER% !CFLAGS! -c ..\kernel\%%D.c -o build\win\drv_%%D.o
        if errorlevel 1 (
            echo [FAIL] Failed compiling %%D.c
            exit /b 1
        )
        set "OBJS=!OBJS! build\win\drv_%%D.o"
    )
    echo [STEP 2/4] Compiling minimal Windows HAL shim + linking executables...
    %COMPILER% !CFLAGS! -c src\zwin10_hal_shim.c -o build\win\zwin10_hal_shim.o
    if errorlevel 1 exit /b 1
    set "OBJS=!OBJS! build\win\zwin10_hal_shim.o"
    %COMPILER% !CFLAGS! src\zwin10_drv_check.c !OBJS! -o build\win\zwin10-drv-check.exe
    if errorlevel 1 exit /b 1
    %COMPILER% !CFLAGS! src\zwin10_drv_bench.c !OBJS! -o build\win\zwin10-drv-bench.exe
    if errorlevel 1 exit /b 1
)

echo [STEP 3/4] Running ALL 63/63 drivers verification in Windows 10...
build\win\zwin10-drv-check.exe
if errorlevel 1 exit /b 1

echo.
echo [STEP 4/4] Running native Windows 10 -O2 benchmarks (QueryPerformanceCounter)...
build\win\zwin10-drv-bench.exe
if errorlevel 1 exit /b 1

echo.
echo [DONE] Native Windows 10 executables ready:
echo        build\win\zwin10-drv-check.exe
echo        build\win\zwin10-drv-bench.exe
echo.
echo Note: For Ring-0 KMDF .sys kernel driver installation, see wdk\ folder.
endlocal
