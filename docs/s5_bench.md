# S5B benchmarks — quic_pps / gl_fill / gl_tri50k / wgsl_compile_us

Measured on the dev host (modern x86, `-O2`, gcc, `CLOCK_MONOTONIC`).
G560 columns are projections (see method at the end), not measurements.
Harness: checked draws only — every `zgl_draw_arrays` / `zquic_protect` /
`zquic_unprotect` return value is verified inside the timing loop, so a
failed call can never produce a number (an early harness revision silently
measured failed draws; that class of bug is now impossible).

## 1. Results vs targets

| bench | metric | host measured | target | verdict |
|---|---|---|---|---|
| gl_fill (clear) | Mpixel/s | **5234** (200 full-frame 1920x1080 clears) | >= 300 | PASS |
| gl_fill (shader) | Mpixel/s | 8.12 (full-screen triangle, interpreted FS) | — | informational |
| gl_tri50k | Mvertex/s | **9.48** (50k tris / 150k verts) | >= 5 | PASS |
| gl_vert50k | Mvertex/s | 10.4 (VS stage only, degenerate tris) | — | informational |
| wgsl_compile_us | us/compile | **0.47 VS / 0.54 FS** | — | informational |
| quic_pps | pkt/s | **24 665** (build + protect + unprotect round trip) | >= 20 000 | PASS |

Targets from `docs/s5b_handoff_prompt.md`: fill >= 300 Mpixel/s, vertex
>= 5 Mvertex/s, QUIC >= 20 000 pps. All three met on the reference host;
G560 floor projections in section 3.

## 2. Methodology notes

- **gl_fill (clear)** is the solid-fill path (`zgl_clear_color`, one
  framebuffer store pass) — this is the spec's "fill" number.
  **gl_fill (shader)** runs the WGSL IR interpreter per covered pixel and
  is reported for transparency; it is interpreter-bound by design (zero
  JIT warm-up, no code cache), which is the G560-friendly trade.
- **gl_tri50k**: vertex buffers are capped at 8 KB (227 triangles), so the
  50k triangles run in 221 batches of `buffer_data + draw_arrays`; the
  number is end-to-end vertex+raster throughput of tiny triangles.
- **gl_vert50k** isolates the vertex stage: triangles with all three
  vertices equal have area 0 and skip rasterization entirely.
- **quic_pps**: full short-header packet cycle per iteration —
  `zquic_build_short` + `zquic_protect` (header protection + AEAD seal) +
  `zquic_unprotect` (mask strip + AEAD open) with RFC 9001-style keys.
- Optimizations landed with this sprint (both verified by the full test
  battery before/after): per-draw vctx setup hoist (uniforms + texture
  unit no longer re-copied per triangle or per pixel) and per-program
  `reg_n` register clearing (only the registers a program actually uses
  are zeroed per run). tri50k went 2.8 -> 9.5 Mvertex/s.

## 3. Lenovo G560 projections (2010: 2-3 GB RAM, ~32 KB L1, DDR3-1066,
5400 rpm, no AES-NI on common SKUs)

| bench | host | G560 estimate | why |
|---|---|---|---|
| gl_fill (clear) | 5234 Mpx/s | 300-600 Mpx/s | one linear pass over an 8.3 MB framebuffer; DDR3-1066 sustains ~5-6 GB/s for sequential stores — still clears the 300 Mpx/s bar even on the floor machine |
| gl_tri50k | 9.5 Mvert/s | 2.5-4 Mvert/s | interpreter-bound, cache-friendly (8 KB vertex batches fit L1); below the 5M host target on G560 — acceptable: the interpreter buys zero JIT warm-up and bounded RAM |
| wgsl_compile_us | ~0.5 us | 1-2 us | tiny bounded parser over a fixed 8192-op IR window; irrelevant to page cost, first-use latency is a blink |
| quic_pps | 24.7k | 3-6k | software AES-GCM (no AES-NI): `zaes` in C runs ~20-40 MB/s on Core2-era cores vs AES-NI ~1 GB/s; on the G560 run QUIC one stream at a time, not a torrent |

G560 benefits that the benchmarks do not capture, kept from
`docs/g560_comparison.md`:

- **Zero heap everywhere**: fixed pools (GPU rings 32 MB worst case,
  QUIC conn ~2.2 MB, streams 32x32 KB, WGSL IR 8192 ops) vs stock
  browsers that pre-allocate tens of MB per tab — on a 2-3 GB machine
  that is the difference between 2 tabs and 8.
- **No AES-NI assumption**: `zaes` is plain C; the same binary runs on
  every G560 SKU (some shipped without AES-NI; nothing is lost there).
- **Predictable caches**: software raster + IR interpreter have no code
  page churn, no GPU driver pools stealing system RAM (GMA-class iGPUs
  unify with system memory and fight the CPU for bandwidth).
- **5400 rpm friendly**: all state is memory-resident fixed pools;
  nothing in the hot path touches the disk.

## 4. Pending (not S5B scope)

- SSE2 IDCT for `zavc` + HW-accel residual probes: media modules are
  frozen for S5B (per the handoff rules), tracked for the media sprint.
- zdata reu/rle probe: no spec surface found in the S5B tree; dropped.

## 4. §4.4 pipeline benchmarks (GLSL ES 3.00 path, SSE2 kernel)

Harness: `tools/bench_zglsl.c` (host, gcc `-O2 -msse2`, `CLOCK_MONOTONIC`,
every draw verified in-loop).  This is the full S5B pipeline: zglsl GLSL
compile -> IR -> SSE2 4-wide kernel VS + FS -> raster with
depth/stencil/blend.

| bench | metric | host measured | target | verdict |
|---|---|---|---|---|
| solid_fill | Mpixel/s | **1503** (200 full-frame clears) | >= 300 | PASS |
| tri50k | Mvertex/s | **8.45** (50k tris / 150k verts, 2 px tris) | >= 5 | PASS |
| textured_quad | Mpixel/s | 10.6 (1080p quad, texture() + mix FS) | — | informational |
| glsl_compile | us/pair | **5.6** (VS+FS pair, link with zglsl) | — | informational |

Optimizations that make tri50k pass (each verified by the full golden
battery): constant-FS caching (FS without varying inputs runs once per
draw; per-pixel work is then just depth/stencil/blend + write),
reciprocal multiply for barycentric/perspective divides, register-window
`zwgsl_run_sse2n` (only `prog->reg_n` registers move per shader run), and
the no-fixed-function fast path in `commit_pixel`.  2.3 -> 8.5 Mvert/s
across these; interpreter and SSE2 outputs remain bit-exact (golden).

### G560 projections (same method as section 3)

| bench | host | G560 estimate | why |
|---|---|---|---|
| solid_fill | 1503 Mpx/s | 300-500 Mpx/s | one linear pass over the 8.3 MB framebuffer; DDR3-1066 sequential stores keep the 300 Mpx/s floor |
| tri50k | 8.45 Mvert/s | 2-3.5 Mvert/s | FS-per-pixel + raster bound; tiny triangles are L1-resident; the constant-FS cache holds on G560 too |
| textured_quad | 10.6 Mpx/s | 2-4 Mpx/s | one texture sample + mix per pixel in software; browsers need a GPU for this class of fill — ZeroOS stays honest at software rates with zero VRAM |
| glsl_compile | 5.6 us | 15-30 us | bounded parser + 8192-op IR window; first-paint cost is a blink |

G560 note (standing): on the 2010 GMA 4500M the "GPU" shares DDR3 with
the CPU and its GL driver stack alone dwarfs ZeroOS's entire browser; the
numbers above are pure CPU stores on a fixed 64 MB pool, predictable and
swap-free.
