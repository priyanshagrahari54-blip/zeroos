# ZeroBrowser for Windows — v0.3.0 (real JavaScript engine)

Windows 7 (32-bit / 64-bit) · Windows 10/11 · no VC++ redist needed.

## Install — one double-click

1. Download the one matching your Windows:
   - **ZeroBrowserSetup32.exe** — Windows 7 32-bit (your 2010 Lenovo G560)
   - **ZeroBrowserSetup64.exe** — 64-bit Windows
2. Double-click it. That's it — installs to your user folder (no admin
   password), creates Desktop + Start-menu shortcuts, opens the
   browser. Hinglish messages guide you.

Portable: ZeroBrowser32.exe / ZeroBrowser64.exe run standalone.
Uninstall: Control Panel / Programs → ZeroBrowser, or
`ZeroBrowser32.exe --uninstall`.

## NEW in v0.3.0 — a real JavaScript engine inside

This is no longer an HTML-only viewer. The browser now embeds ZeroOS's
own JavaScript engine (zjs: lexer → parser → bytecode → VM, written
from scratch in this repo) wired to the page DOM, so web pages
genuinely RUN their scripts:

- document.getElementById("x").textContent = "new" — works
- element.innerHTML = "<b>bold</b>" — parsed and re-rendered
- document.querySelector("#x" / "tag" / ".class")
- document.title = "..." — changes the tab label
- document.write("<p>more</p>")
- console.log(...) and alert(...) — shown in the status bar
- location.href = "..." — navigates
- element.onclick = function(){...} — link clicks run the handler
- setTimeout(fn, ms) — fires from the message loop
- window.onload = function(){...}
- Full language: functions (declarations AND expressions), objects,
  arrays, if/else, while, for, recursion, strings, numbers

Also new (requested): bookmarks (Ctrl+D add, Ctrl+B list,
about:bookmarks page), zoom (Ctrl +/-), paste (Ctrl+V), middle-click
closes a tab, larger page budgets so big pages render further.

## Chrome-like address bar

- "github.com" → https://github.com automatically
- "ubuntu download" → DuckDuckGo search
- first keystroke replaces the whole URL (Ctrl+L / click selects all)
- Ctrl+T new tab, Ctrl+W close, Ctrl+Tab switch, Alt+Left/Right,
  F5 reload, error pages on failures

## How it was tested (v0.2.1 shipped untested — never again)

The exact shipped source runs on Linux against a Win32 stub:
- tools/zwbrowser_test.c — 86 checks: URL handling, tab sync, pixel
  level paint placement, omnibox replace, JS DOM mutation visible in
  layout AND pixels, onclick through the real click path, timers,
  bookmarks, zoom — all green
- tools/zwjs_bridge checks — 25 more covering the JS/DOM bridge alone
- every binary verified: correct PE arch, GUI subsystem, zero
  api-ms-win-crt imports (Windows 7 safe)

## Honest limits (seedhi baat)

- No addEventListener, fetch/XHR, cookies, external (src=) scripts,
  CSS styling engine or images — so YouTube/Facebook/modern web apps
  still will not fully work. Document-style sites and pages using the
  supported JS patterns work.
- The JS engine has fixed pools and no closures/prototypes.
- Sites using RSA-PSS or P-384 certificates may refuse the handshake.

Releases: https://github.com/priyanshagrahari54-blip/zeroos/releases
