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

## Round 2 — modern platform lock (user-confirmed)

### Graphics
- WebGL2 (OpenGL ES 3.0) + WebGPU (WGSL, compute, storage buffers) — both
- G560 GMA 4500MHD has no ES 3.0 hardware: **software WebGL2 fallback**
  (SSE2-optimized), hardware GL 2.1 path where available
- GPU-accelerated Canvas 2D + compositing (ZERO render-idle preserved)
- Target: 3D games + Maps/design apps at 60fps
- **Hybrid GPU process**: separate GPU process for heavy 3D/games,
  in-process for normal browsing (RAM + safety balance)

### JS + platform
- **ES2024 full** (classes, async/await, generators, modules, proxies,
  BigInt, optional chaining)
- **3-tier JIT**: bytecode interpreter -> baseline JIT -> optimizing JIT
  (profiling + recompile of hot code), pure C + asm, with hardening
- **WASM 2.0 + SIMD + threads + reference types**
- **Modern CSS full**: Grid, Flexbox, custom properties, cascade layers,
  container queries, animations
- **Full modern API set with zero-overhead design**: Fetch, Service
  Workers, IndexedDB, IntersectionObserver, Web Storage, SSE, WebSockets
  — all lazy-init, shared fixed arenas, 0 CPU at idle, <256 MB total
- Browser auto-update: **notify + manual**

### Security
- **TLS 1.2 + 1.3** (audited library embed)
- **Full modern headers**: CSP3 + COOP/COEP/CORP + HSTS + SRI + XCTO
- **Single-process** core (user choice for lowest RAM) — compensated by
  full JIT hardening, WASM sandbox, strict CSP
- **Certificate Transparency + OCSP stapling + CRLite**
- **Passkeys (WebAuthn/FIDO2) + encrypted password vault** (vault.c)
- **Full JIT hardening**: CFI + constant blinding + W^X + ASLR

### Media
- **DRM (EME/Widevine-class)** — Netflix/Prime Video
- **WebCodecs + MediaSource** adaptive bitrate streaming
- 1080p60 smooth + 4K best-effort; H.264/AAC + VP9/Opus + AV1
