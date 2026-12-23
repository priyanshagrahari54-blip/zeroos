# ZeroBrowser 0.2 — Windows builds

- **ZeroBrowser32.exe** — x86, for 32-bit Windows (Lenovo G560 / Win7 32-bit)
- **ZeroBrowser64.exe** — x86_64, for 64-bit Windows

Self-contained: no installer, no DLLs, no .NET. Details and limitations in
the release notes (v0.2.0-zbrowser). Source: `tools/zwbrowser_win.c` +
`tools/zwbrowser_net.h`; rebuild with `bash tools/build_win32.sh <zig>`.
