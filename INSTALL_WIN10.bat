@echo off
REM ZeroOS Windows 10 - one-click entry point (calls the all-in-one installer).
if not exist "%~dp0win10_drivers\INSTALL_ALL_WIN10.bat" (
    echo [ERROR] win10_drivers\INSTALL_ALL_WIN10.bat not found.
    echo         Copy the full ZeroOS repo to Windows 10 and try again.
    pause
    exit /b 1
)
call "%~dp0win10_drivers\INSTALL_ALL_WIN10.bat" %*
exit /b %ERRORLEVEL%
