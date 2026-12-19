# ZBrowser — G560 Browser Engine (locked spec)

Status: Phase 1 core engine IMPLEMENTED + TESTED (`make desktop-check`,
`test_zbrowser.c`, 125k+ checks green). Later phases listed below.

Target hardware: **Lenovo G560** (Core i3 baseline, 2–4 GB DDR3, 5400rpm
SATA HDD, 1366x768, Intel GMA 4500MHD, Windows 7 host + ZEROOS native).

## Locked decisions (user-confirmed)

| Area | Decision |
|---|---|
| Platform | ZEROOS native engine + Windows host demo |
| Language | Pure C (JIT in C + assembly) |
| JavaScript | Full JIT engine (bytecode VM + JIT tiers) |
| Web scope | Real sites (Google/YouTube/Facebook), HTML5 |
| Network | HTTP/1.1 + HTTP/2 + HTTP/3 (QUIC), DNS cache |
| TLS | Audited library embed (mbedTLS-class) |
| Video | 1080p60 smooth + 4K best-effort; H.264/AAC + VP9/Opus + AV1 |
| RAM / cold start | <= 256 MB total / < 1 s |
| Cache | 256 MB, Smart 2-tier (RAM hot + HDD cold, seek-free RAM index) |
| Background tabs | Smart freeze (zd_browser lifecycle) |
| UI | Arc-style floating rounded tabs + slim omnibox |
| Theme | Light + Aurora dark, auto day/night switch |
| Features | Incognito, Reader mode, Speed dial, Session restore + crash recovery, full bookmarks/history + autocomplete, find-in-page, zoom, downloads |
| Dev tools | skipped (user choice) |
| Defaults | English UI, Ctrl+T/W/L/F/R/D, F11 fullscreen, WOFF/TTF fonts, WebSockets+SSE, pop-up block, full filter-list ad-block, full cookie manager |

## Phase 1 — implemented (this change)

Freestanding C11, zero-heap, fixed-capacity, clock-injected (house rules);
every module compiles hosted and freestanding and is covered by
`userspace/desktop/tests/test_zbrowser.c`:

- `webhttp` — HTTP/1.1 fetch engine: incremental response parser
  (identity + chunked + trailers), keep-alive connection pool, TTL DNS
  cache with negative caching, redirect policy (hop cap + HTTPS->HTTP
  downgrade refusal), strict header limits, relative URL resolution.
- `webcache` — byte-budgeted LRU response cache (64 KiB arena default,
  16 entries), max-age freshness, ETag/Last-Modified revalidation (304),
  no-store/private refusal, arena compaction, private-mode bypass.
- `webdom` — resumable HTML tokenizer + bounded DOM (256 nodes / 8 KiB
  text / 160 attrs, depth 16). Security by design: script/style content
  captured inert (no JS engine => no XSS), `on*` handlers dropped,
  `javascript:`/`vbscript:`/`data:`/`file:` URLs dropped, entity decode.
- `weblayout` — display list (runs + rects) with 8x8 font metrics, word
  wrap, headings/lists/quotes/hr/image placeholders, link underline +
  hit-test, zoom 50-200%, find-in-page, semantic colour roles painted
  through the Light/Aurora themes (no re-layout on theme switch).
- `webpolicy` — fail-closed gate: EasyList-style blocklist (host-suffix +
  path-prefix rules, tracker defaults), per-origin permissions (ASK
  denies), mixed-content refusal, private mode.
- `webengine` — orchestrator: policy -> cache -> fetch -> parse -> layout
  -> paint in bounded tick quanta; tab lifecycle via `zd_browser`
  (focus/freeze/discard/crash), compact per-tab history, back/forward,
  scroll/zoom/find, crash + cache-backed recovery, cache-hit navigation
  with zero network I/O.

## Phase 2 — JS engine (planned)

Bytecode VM + baseline JIT + optimizing JIT (pure C + asm), ES2020
subset first; DOM bindings over `webdom`; sandboxed per-tab isolate.

## Phase 3 — media (planned)

Demux (MP4/WebM) -> software decode: H.264 + AAC + VP8/9 + Opus
(SSE2-optimized for 1080p60 on the G560), GMA hardware-decode hook,
4K pipeline ready for newer hardware (best-effort on G560).

## Phase 4 — network stack-out (planned)

TLS 1.3 via audited library, HTTP/2 framing + HPACK, HTTP/3/QUIC,
DNS-over-HTTPS, WebSockets + SSE, full cookie manager UI, incognito
window, reader mode, speed dial, session restore persistence.

## Resource envelope

Engine state ~250 KB pools (DOM+layout+cache+http inline); page body cap
64 KiB; disk cache 256 MB cold tier with lazy RAM index (seek-free
lookups, <1 s cold start on the 5400rpm HDD).
