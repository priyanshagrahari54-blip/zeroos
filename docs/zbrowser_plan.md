# ZBrowser — Master Plan & Team Charter

Branch policy: all work lands on the session branch (the ZBrowser
integration branch). No side branches.

## 1. Team roster (roles owned by the build agent, one charter each)

| # | Role | Owns | Deliverables |
|---|------|------|--------------|
| 1 | **Chief Architect / Tech Lead** | design, integration, reviews | architecture docs, merge gates, `make check` green |
| 2 | **Engine Core Engineer** | webengine, webdom, weblayout | Phase 1 done; DOM extensions, form controls |
| 3 | **Network Engineer** | webhttp, TLS, HTTP/2+3, DNS, WS/SSE | TLS 1.2+1.3 (lib), HPACK, QUIC, WebSockets |
| 4 | **JS JIT Engineer** | zjs: parser, bytecode VM, 3-tier JIT | ES2024 full, WASM 2.0+SIMD+threads |
| 5 | **Graphics Engineer** | WebGL2, WebGPU/WGSL, raster | software ES3.0 raster (SSE2), GPU process hybrid |
| 6 | **Security Engineer** | webpolicy, CSP3, sandbox, hardening | COOP/COEP, CT+OCSP+CRLite, CFI, W^X, ASLR |
| 7 | **Media Engineer** | codecs, WebCodecs, DRM | H.264/AAC/VP9/Opus/AV1, EME, MediaSource |
| 8 | **UI/UX Engineer** | chrome, themes, features | Arc layout, Light/Aurora auto, cookie mgr, reader, speed dial |
| 9 | **QA / Test Engineer** | suites, cert gates, fuzzing | per-module suites, stage cert markers, fuzzers |
| 10 | **Performance Engineer** | budgets, profiling, G560 tuning | <256MB, <1s cold start, latency dashboards |

Rules of engagement (every engineer):
- freestanding C11, zero-heap, fixed pools, clock/IO injected;
- every module: hosted + freestanding compile, unit suite, cert marker;
- `make desktop-check` must stay green (125k+ checks) on every commit;
- fail-closed security defaults; bounded work per tick.

## 2. Sprint plan

### Sprint 1 — JS core (Phase 2a) — NEXT
Owner: JS JIT Engineer + QA
- `zjs.h` public API + bytecode ISA (done: scaffold)
- Lexer (done) -> tokenizer for ES2024
- Parser -> AST (expressions, statements, functions, classes)
- Bytecode compiler + tree-walking VM (values: number/string/bool/
  null/undefined/object/array/function, hidden classes)
- DOM bindings over webdom (getElementById, textContent, events)
Exit: simple ES2024 scripts drive DOM in test pages.

### Sprint 2 — Baseline JIT (Phase 2b)
- Template JIT for hot bytecode (x86-64, C + asm), inline caches
- Hardening pass 1: W^X, constant blinding, ASLR layout
Exit: JS microbenchmarks >= 10x interpreter.

### Sprint 3 — Optimizing JIT + WASM (Phase 2c)
- Profiling counters, type feedback, recompile tier (CFG, register
  allocation, CFI-checked exits)
- WASM 2.0: decoder, SIMD, threads, reference types (shared IR)
Exit: benchmark-class JIT; WASM apps run.
- DONE 3a-3c: tier ladder (interp -> baseline -> typed-specialized with
  deopt + CFI), WASM v1 integer/linear-memory, W^X sealed code, constant
  blinding, persistent zjs_eval (cross-fn names/globals/call targets).
- DONE 3d: hidden classes (shapes), 48 monomorphic inline caches per
  engine, dense-array element fast paths. Bench vs interp: numeric 4.43x,
  branchy 4.17x, object props 3.92x, fib 2.55x, hot-calls 2.61x.
- NEXT: register allocator, second-level tiering, WASM SIMD/threads.

### Sprint 4 — Media (Phase 3)
- Demux MP4/WebM; decode H.264+AAC+VP8/9+Opus (SSE2, 1080p60 on i3)
- WebCodecs + MediaSource (adaptive bitrate), EME DRM, AV1 (future hw)

### Sprint 5 — Network + Graphics (Phase 4)
- TLS 1.2+1.3 audited lib, HTTP/2 (HPACK), HTTP/3 (QUIC), DoH
- WebGL2 software ES3.0 raster + WebGPU/WGSL; hybrid GPU process
- Certificates: CT + OCSP stapling + CRLite
- DONE S5B M4 (network): ztls_io raw-mode feed/pull, zquic v1 (RFC 9001
  KATs), zhttp3 frames + QPACK static table; webhttp h3/DoH caps +
  Alt-Svc parse. Bench: quic_pps 24.7k (target 20k).
- DONE S5B M5 (graphics): zwgsl WGSL-subset -> flat IR compiler/interp,
  zwebgl2 software raster (top-left rule, perspective-correct, depth/
  cull/discard), zwebgpu + zgpu_proc + zgpu_ipc (64x256KB TLV rings,
  handles+offsets, bogus-offset battery). Bench: gl_fill 5234 Mpx/s
  (target 300), gl_tri50k 9.5 Mvertex/s (target 5M); numbers in
  docs/s5_bench.md. stage7 cert markers live.
- DONE S5B M6: G560 profiling pass — docs/s6_g560_profile.md (all
  Sprint 6 paths < 25 us projected on the T4500, ~14 KB resident).
  Windows 7 demo .exe port: not buildable in this sandbox (no Windows
  toolchain); code paths certified instead.

### S5 FORMAL MERGE — closed at PR #104
- S5 review (`docs/s5_review.md`, incl. final-state addendum) + combined
  gates green; merged to main. S5B depth (4.1/4.2/4.4/5.3) pending from
  the parallel builder as a follow-up PR.

### Sprint 6 — UI + polish + ports
- DONE webcookie (RFC 6265 jar + manager), incognito (engine/cache/
  jar private mode), reader (zreader extract + clean DOM), speed dial
  (zspeedial tiles + rank), session restore (zsession blob), passkeys
  + vault (zpasskey WebAuthn assertion ceremony), auto-update (notify)
  (zautoupdate pipeline + bus), G560 profiling (docs/s6_g560_profile.md)
- Windows 7 demo .exe port: not buildable in sandbox (M6 G560 half done)

## 3. Memory budget (enforced by Performance Engineer)

| Block | Cap |
|---|---|
| Engine pools (DOM/layout/http/cache) | 250 KB |
| Active page body | 64 KB |
| JS heap (per isolate) | 48 MB |
| WASM memory cap | 64 MB |
| GPU/software raster buffers | 32 MB |
| Disk cache (cold tier) | 256 MB |
| TOTAL working set target | < 256 MB |

## 4. Milestone gates
M1 JS core green -> M2 JIT green -> M3 media 1080p60 -> M4 TLS/HTTP2+3
-> M5 WebGL2/WebGPU -> M6 Windows demo + G560 report.
Each gate: tests + cert markers + bench numbers before the next sprint.
