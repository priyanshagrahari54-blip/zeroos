# ZeroBrowser for Windows — v0.2.2 (tested rebuild)

Windows 7 (32-bit / 64-bit) · Windows 10/11 · no VC++ redist needed.

## Install — one double-click

1. Download the one matching your Windows:
   - **ZeroBrowserSetup32.exe** — Windows 7 32-bit (your 2010 Lenovo G560)
   - **ZeroBrowserSetup64.exe** — 64-bit Windows
2. Double-click it. That's it — it installs to your user folder (no admin
   password needed), creates a Desktop shortcut and a Start-menu entry,
   and opens the browser. Hinglish messages guide you.

Portable: ZeroBrowser32.exe / ZeroBrowser64.exe also run standalone
(double-click, no install).

Uninstall: Control Panel / Programs → ZeroBrowser, or run
`ZeroBrowser32.exe --uninstall`.

## What was broken in v0.2.1 and is fixed in v0.2.2

This build was rebuilt after real user testing found the previous
version unusable. Fixed, each with an automated regression test that
runs the exact shipped source (tools/zwbrowser_test.c, 56 checks):

1. **Pages painted over the toolbar** — content now renders inside its
   own area below the tabs and address bar (was: drawn at the top-left,
   covering everything).
2. **"github.com" didn't open** — the address bar now accepts bare
   domains and adds https:// automatically, exactly like Chrome.
3. **Closing a tab scrambled the others** — tab bookkeeping rebuilt;
   closing any tab keeps the remaining tabs showing the right pages.
4. **Typing in the address bar appended garbage** — the first keystroke
   now replaces the current URL, like Chrome; Ctrl+L selects the bar.

Plus new: typing a non-address (e.g. "ubuntu download") now searches the
web with DuckDuckGo, like Chrome's omnibox.

## What works (tested end-to-end)

- https and http sites, verified live against github.com, wikipedia.org,
  example.com, expired.badssl.com (correctly rejected)
- redirects, chunked pages, gzip/deflate compression, DNS-over-HTTPS
  fallback when the ISP blocks DNS
- real certificate validation against 113 built-in roots
- tabs (8 per window), back/forward/reload/stop, mouse wheel,
  clickable links, hover URL preview, error pages, about:home

## Honest limits (be aware)

- No JavaScript / no cookies — this is a clean-room, dependency-free
  browser core. JavaScript-heavy sites (YouTube, Facebook, modern web
  apps) will not work. Simple document sites work.
- Some modern certificate setups (RSA-PSS / P-384) may be refused with a
  clear error page.
- Very large pages render partially (fixed memory pools).

Releases: https://github.com/priyanshagrahari54-blip/zeroos/releases
