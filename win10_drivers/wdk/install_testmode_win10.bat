@echo off
setlocal
REM ============================================================================
REM Safe Admin Installer for ZeroOS G560 KMDF Lab Driver (Windows 10 x86 / x64)
REM Installs ONLY onto virtual device Root\ZeroOSG560DrvPack (safe, reversible).
REM Does NOT modify boot config silently.
REM ============================================================================
cd /d "%~dp0"

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please right-click and "Run as administrator".
    exit /b 1
)

if not exist zeroos_g560_kmdf.sys (
    echo [ERROR] zeroos_g560_kmdf.sys not found in wdk\.
    echo         Build it first using Visual Studio + WDK 10:
    echo           msbuild zeroos_g560_kmdf.vcxproj /p:Configuration=Release /p:Platform=Win32   ^(32-bit^)
    echo           msbuild zeroos_g560_kmdf.vcxproj /p:Configuration=Release /p:Platform=x64     ^(64-bit^)
    exit /b 1
)

echo.
echo [CHECK] This driver is NOT WHQL-signed. For local lab use on Windows 10:
echo         1^) Run manually if needed:  bcdedit /set testsigning on   ^(then reboot^)
echo         2^) Sign zeroos_g560_kmdf.sys + .cat with a local test cert (MakeCert/SignTool).
echo         3^) To revert Test Mode later: bcdedit /set testsigning off ^(then reboot^)
echo.
set /p GO="Install Root\ZeroOSG560DrvPack via pnputil now? (Y/N): "
if /i not "%GO%"=="Y" (
    echo Cancelled.
    exit /b 0
)

pnputil /add-driver zeroos_g560_kmdf.inf /install
echo.
echo [NEXT] Run zwin10_ioctl_probe.exe to verify live Ring-0 10/10 selftest!
endlocal
