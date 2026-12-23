# ZeroBrowser 0.2.1 — Windows builds (Windows 7+ ready!)

**Double-click `ZeroBrowserSetup32.exe` (or `...64.exe`) — that's it.**
The installer copies the browser to %LOCALAPPDATA%\ZeroBrowser, creates
Desktop + Start Menu shortcuts, registers in Programs and Features, and
launches the browser. No repo, no DLLs, no admin rights, no .NET.

- ZeroBrowserSetup32.exe — installer, x86 (Lenovo G560 / Win7 32-bit) ★
- ZeroBrowserSetup64.exe — installer, x86_64
- ZeroBrowser32.exe — portable browser, x86 (run directly, no install)
- ZeroBrowser64.exe — portable browser, x86_64

0.2.1 FIX: the 0.2.0 exes imported api-ms-win-crt-*.dll (the Windows 10
Universal CRT) which does not exist on Windows 7 — they refused to start
("dll missing"). These builds are CRT-less and link only msvcrt.dll +
kernel32/user32/gdi32/ws2_32/advapi32/ole32 — present on every Windows
since 95/NT4. Verified by import-table inspection.

Uninstall: Control Panel > Programs > ZeroBrowser (or run
"ZeroBrowser.exe --uninstall").
