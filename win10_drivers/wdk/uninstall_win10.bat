@echo off
setlocal
REM Safe Admin Uninstaller for ZeroOS G560 KMDF Lab Driver
net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please right-click and "Run as administrator".
    exit /b 1
)
echo Removing ZeroOSG560 service/driver (if installed)...
sc stop ZeroOSG560 >nul 2>&1
sc delete ZeroOSG560 >nul 2>&1
echo Tip: To remove the INF package from Driver Store, find its oemXX.inf with:
echo      pnputil /enum-drivers ^| findstr /i zeroos
echo      pnputil /delete-driver oemXX.inf /uninstall
endlocal
