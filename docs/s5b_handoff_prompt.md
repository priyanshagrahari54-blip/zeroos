# S5B HANDOFF PROMPT — ZeroOS Browser: QUIC/HTTP3 + Graphics Stack (S5 continuation)

> **Hinglish TL;DR:** S5 ka network stack (TLS/X.509/HTTP2/HPACK/DoH + web
> layers) ALREADY DONE hai — tumhe S5 ke BACHE HUE modules implement karne
> hain: (1) `zquic` + `zhttp3` — QUIC v1 + HTTP/3 + QPACK (RFC 9000/9001/
> 9002/9114/9204); (2) `zwebgl2` + `zwgsl` — WebGL2 (OpenGL ES 3.0) software
> rasterizer with SSE2 + GLSL ES 3.00 compiler; (3) `zwebgpu` + `zgpu_proc` —
> WebGPU + WGSL + hybrid GPU process model. Freestanding C11, zero external
> libraries, fixed-size pools (zero heap), G560 CPU + 4GB RAM target. Har
> module ke saath real tests + golden vectors, sab gates green, ek final
> commit. Neeche EK-EK cheez likhi hai. Poora padho.
> **KAAM KA TAREEKA:** poora S5B EK HI CONTINUOUS RUN me khatam karo — har
> chhote step/commit ke baad rukna nahi, "continue?" nahi poochna, beech me
> wait nahi karna (§0.1). Sirf scope-level doubt ho tab ruko aur user se MCQ
> pucho (options + example + benefit/loss bata ke).

---

## 0. HOW TO USE THIS DOCUMENT

This document is **self-contained** for the remaining work. The branch the
user gives you already contains the completed Sprint 5 modules (read on).

1. Read these repo files first, in order:
   1. `docs/zbrowser.md` — the LOCKED product spec. Never change without
      asking the user.
   2. `docs/zbrowser_plan.md` — plan/milestones (M4 = network, M5 = graphics).
   3. `Makefile` — the `desktop-check` gate (§3.4).
   4. `userspace/desktop/include/zeroos/desktop/common.h` — error codes
      (`-ZD_EINVAL`, `-ZD_EPERM`, `-ZD_EOVERFLOW`, ...) + `zd_` helpers
      (`zd_memcpy`, `zd_memcmp`, `zd_str_length`, ...). NEVER use libc
      string functions or `printf`; use the `zd_` helpers only.
   5. `userspace/desktop/tests/test_harness.h` + `tests/test_main.c` — test
      style (`ZD_CHECK`, `ZD_CHECK_EQ`, per-suite `RUN` prints) and how
      suites are registered. Register every new suite in `test_main.c`.
2. Work style: small commits (one per numbered milestone), gates green before
   every commit, terse English commit messages `Sprint 5B: <module> — <what>`.

### 0.1 EXECUTION MODE — ONE CONTINUOUS RUN

1. **Ek baar me poora khatam karo.** Start at Module 4 and do not stop until
   all of §4–§8 are implemented, tested, gated, and committed.
2. **Never ask "continue?", "aage badhu?", "shall I proceed?"** — the answer
   is always yes. Just keep going.
3. **No mid-way status reports that end your turn.** Write code → tests →
   gates → fix → commit → next milestone. One final summary at the end only.
4. **Commits are checkpoints, not stopping points.** After each commit/push,
   continue in the SAME turn.
5. **If your output is cut by a length limit, continue in your next message
   yourself.** Do not wait for the user.

### 0.2 WHAT IS ALREADY DONE (do NOT rebuild these)

On your branch (Sprint 5 commits `5b7ec27..cb71aa6`, plus earlier sprints):

- **Crypto**: `zsha` (SHA-256/HMAC/HKDF), `zaes`+`zaes_gcm` (AES-128/256,
  GCM), `zx25519`, `zrsa` (PKCS#1 v1.5 + PSS verify), `zecdsa` (P-256
  verify, raw + DER).
- **Trust**: `zx509` (strict DER parse, chain verify, hostname match),
  `zct` (RFC 6962 SCT), `zocsp` (RFC 6960), `zcrlite` (cascade revocation).
- **HTTP**: `zhttp2` (framing/SETTINGS/flow control), `zhpack` (RFC 7541,
  dynamic table), `zh2conn` (H2 connection + stream state machine),
  `webhttp` (HTTP/1.x), `webcache`, `webpolicy` (CSP/CORS/mixed content),
  `zdoh` (RFC 1035 wire — DoH wire format DONE).
- **TLS**: `ztls13` (RFC 8446 client: x25519, AES-128-GCM, RSA-PSS +
  ECDSA CertificateVerify, chain verify integrated), `ztls12` (ECDHE-GCM,
  EMS).
- **Runtime**: `zjs` (bounded JS interpreter), `zwasm` (i32 subset),
  `zdemux` (RIFF/WAVE; the branch may also carry an MP4/WebM demuxer from
  the media workstream — leave media modules alone, see §7), `webdom`,
  `weblayout`, `webengine`.
- Tests for every module exist and pass: `make desktop-check` → 131k+
  checks, 0 failures. NEVER regress this number.

Study these before writing code — `zquic` must reuse `zsha`/`zaes`/`ztls13`,
`zwebgl2` is the raster core `zgpu_proc` wraps, and every style rule you need
is already embodied in `zx509.c` (parser discipline) and `zh2conn.c`
(state-machine discipline).

## 1. REPO CONVENTIONS (follow EXACTLY)

1. **File layout**: headers in `userspace/desktop/include/zeroos/desktop/`,
   sources in `userspace/desktop/src/`, tests in `userspace/desktop/tests/`,
   python vector generators in `tools/` (run once, commit the generated
   `tests/test_*_vec.h` golden tables as C arrays).
2. **Error handling**: functions return `0` or `-ZD_E*`. No errno, no
   asserts in library code (asserts only in tests).
3. **Memory**: ZERO heap. Fixed pools + free-lists; pool exhaustion returns
   an error (or the GL/WebGPU documented error object), never crashes.
4. **Byte-level parsing**: never trust a length field; every read goes
   through a bounds-checked cursor; reject non-minimal/absurd encodings;
   hard iteration caps on every loop; negative tests for truncation.
5. **Time**: every state machine takes `now_ms` (or equivalent) as a
   PARAMETER. Never call `time()`/`clock()` in library code.
6. **The Makefile compiles everything with `-Wall -Wextra -Werror`, hosted
   AND freestanding (`-ffreestanding -fno-builtin -m64`).** A stray `printf`
   or libc call fails the whole battery. Gate before every commit:
   ```
   make desktop-check && make hardware-core-test && \
     bash tools/stage7_gpu_media_browser_apps_cert.sh
   ```
   All green or no commit. If a gate is red from pre-existing breakage NOT
   caused by you — stop and tell the user; do not "fix" other workstreams'
   modules.

## 2. PITFALLS FROM EARLIER SPRINTS (do not repeat)

1. Multi-byte order differs per codec: QUIC = network order, QUIC varints =
   2/4/8-byte MSB-tagged forms, TLS = network order, WGSL std140 alignment
   (vec3 aligns to 16). Round-trip-test each codec BEFORE using it.
2. Spec edge cases that look optional but aren't: QUIC header-protection
   sample offset (after the packet-number field — compute it exactly),
   initial-secret salt `38762cf7f55934b34d179ae6a4c80cadccbb7f0a` (v1),
   TLS 1.3 CertificateVerify content strings differ client/server and
   RSA/ECDSA, WebGL **top-left fill rule**, WGSL vec3 16-byte alignment.
3. Static buffers in tests are zero-init; stack arrays are garbage — zero
   them before bit-writers OR into them.
4. Ternary/bit-shift precedence: `a >> 1 + b` is `a >> (1+b)` — parenthesize;
   `-Werror=parentheses` is your friend.
5. Uninitialized pointers in fixed pools: memset pools to NULL at init and
   wire every internal pointer before use.
6. `str.replace` in python patch scripts no-ops silently — assert-then-write.
7. One segfault hides another in big test binaries — keep suites' buffers
   `static`, debug one suite standalone first.
8. Never skip a bounds check "because the encoder always writes sane values".

## 3. MODULE 4 — `zquic` + `zhttp3`: QUIC v1 + HTTP/3 (BIGGEST — budget time)

### 3.1 QUIC core (RFC 9000 + 9001 + 9002)

Implement QUIC v1 (`0x00000001`):

- **Packets** (RFC 9000 §17): Initial (long header), 0-RTT (parse-only),
  Handshake, Retry (accept), Version Negotiation (reject unsupported), 1-RTT
  (short header). Long header: version, DCID/SCID lengths+values, token,
  length (variable-length integer), packet number (1–4 bytes, protected).
- **Variable-length integers** (§16): 2/4/8-byte forms — one helper, tested
  at boundaries 0x3f/0x40/0x3fff/0x4000/0x3fffffff/0x40000000/0xffffffffffff.
- **Frames** (§12–19): PADDING, PING, ACK (ranges + ECN counts), CRYPTO,
  STREAM (off/fin/len), RESET_STREAM, STOP_SENDING, NEW_CONNECTION_ID,
  RETIRE_CONNECTION_ID, PATH_CHALLENGE/RESPONSE (respond only), CLOSE
  (CONNECTION/STREAM), HANDSHAKE_DONE, DATAGRAM (ignore). Unknown frame →
  FRAME_ENCODING_ERROR.
- **Packet protection** (RFC 9001): initial secrets from DCID via HKDF
  (§5.2 — v1 salt `38762cf7f55934b34d179ae6a4c80cadccbb7f0a`), header
  protection (AES-128-ECB single-block sample — reuse `zaes`), AEAD nonce =
  packet-number XOR IV (reuse `zaes_gcm`). Key update (§6): leave a hook,
  v1-optional.
- **TLS over CRYPTO streams**: the handshake is the SAME TLS 1.3 state
  machine from `ztls13`, only the transport differs. Refactor `ztls13`
  behind a small `ztls_io` abstraction (feed crypto bytes in, pull crypto
  bytes out — no record layer inside the handshake logic). Preserve every
  existing ztls13 test. This is the trickiest integration — do it as its own
  green commit before writing zquic.
- **Loss recovery** (RFC 9002): packet-number spaces (Initial/Handshake/App),
  sent-packet ring (`ZQUIC_SENT_PKTS 256`), RTT estimator (min/smoothed/
  variance), PTO timers, ACK processing with largest-acked ranges, loss
  declaration (time threshold 9/8 × max(latest, smoothed_rtt)), NewReno
  congestion control (§B.1 exactly; CUBIC optional).
- **Streams** (RFC 9000 §2–3): bidi + uni, state machine (idle/open/
  half-closed/reset), send+recv flow control (MAX_DATA, MAX_STREAM_DATA,
  MAX_STREAMS), out-of-order reassembly into a fixed ring
  (`ZQUIC_STREAM_BUF 32KB × 32 streams = 1MB` — document the budget).
- **Connection IDs + migration**: parse NEW_CONNECTION_ID, answer
  PATH_CHALLENGE with PATH_RESPONSE. No active migration.

### 3.2 HTTP/3 (RFC 9114) + QPACK (RFC 9204) minimal

- Control stream (uni type 0x00), QPACK encoder/decoder streams (0x02/0x03 —
  create, minimal), request streams (bidi).
- Frames: DATA, HEADERS, SETTINGS, GOAWAY. Set
  `QPACK_MAX_TABLE_CAPACITY = 0` — **static-only QPACK v1** (static table +
  literal names; legal and much simpler; TODO for dynamic).
- Requests: pseudo-headers `:method/:scheme/:authority/:path`, QPACK-coded
  header block; responses into `struct zhttp3_resp`. ALPN `h3`.

### 3.3 `zdoh` over h3/h2 (wire format already exists)

Use `zdoh_build_query`/`zdoh_parse_response` as-is; wire the HTTPS fetch
(`application/dns-message`) through `webhttp`/`zh2conn` (h2) and later h3.
Config flags in `webpolicy`: `use_http3`, `doh_endpoint`.

### 3.4 Tests

- Varint boundaries; ACK range round-trip + fuzz; loss timers with a fake
  clock; stream reassembly: out-of-order, overlapping, gaps, FIN before
  data, flow-control violations.
- Initial packet known-answer test from **RFC 9001 Appendix A** (the
  `8394c8f032b1...` sample — header protection + AEAD must match exactly).
- QPACK static-only round-trip of an RFC 9114 §4.3 sample request.
- Every parser gets the 6-case negative battery: empty, 1-byte-short
  truncation at every field boundary, declared-length overflow, reserved-bit
  set, unknown enum, absurd count.

## 4. MODULE 5 — `zwebgl2` + `zwgsl`: WEBGL2 SOFTWARE RASTER

Real rasterization, real GLSL ES 3.00 execution — no faking. Canvas contract
in `docs/zbrowser.md` is authoritative.

### 4.1 API surface (implement for real)

Context creation (alpha/depth/stencil/antialias/preserveDrawingBuffer),
`viewport`, `scissor`, `clear`, `enable/disable` (BLEND, DEPTH_TEST,
CULL_FACE, SCISSOR_TEST, STENCIL_TEST), `blendFunc/blendFuncSeparate/
blendEquation`, `depthFunc/depthMask`, `cullFace/frontFace`,
`createBuffer/bindBuffer/bufferData/bufferSubData`,
`createVertexArray/bindVertexArray/vertexAttribPointer/
enableVertexAttribArray`, `createProgram/shaderSource/compileShader/
attachShader/linkProgram/getProgramParameter/getShaderParameter/
getAttribLocation/getUniformLocation/uniform*`,
`createTexture/bindTexture/texImage2D/texParameteri/generateMipmap`,
`createFramebuffer/bindFramebuffer/framebufferTexture2D`,
`drawArrays/drawElements`, `readPixels`, `getError`, `finish/flush`,
`getParameter` (common pnames).

Fixed pools: `ZGL_MAX_TEXTURES 64`, `ZGL_MAX_BUFS 128`, `ZGL_MAX_PROGS 16`,
texture RAM `ZGL_TEX_MEM (64<<20)` as one static arena + free-list. Pool
exhaustion → `GL_OUT_OF_MEMORY` behavior (error flag + null object), never
crash. Canvas framebuffer `uint8_t rgba[1920*1080*4]` fixed pool (8MB — one
canvas; document).

### 4.2 `zwgsl` — GLSL ES 3.00 subset compiler + executor

- Lexer/parser: types `float vec2/3/4 mat2/3/4 int ivec* bool bvec*
  sampler2D`, precision qualifiers (parse; map all to highp; document),
  `in/out/uniform/const`, statements (decl, assign, if/else, for, while,
  return, break, continue, blocks), expressions (arithmetic, comparison,
  logical, ternary, swizzles writable, constructors, indexing, user
  functions + builtins).
- Builtins as IR ops: `radians degrees sin cos tan asin acos atan pow exp
  log exp2 log2 sqrt inversesqrt abs sign floor ceil fract mod min max clamp
  mix step smoothstep length distance dot cross normalize reflect refract
  texture(tex,uv) texture(tex,uv,bias)`.
- Architecture: AST → typed 3-address IR (fixed pool `ZGSL_IR_OPS 8192`) →
  two executors from the SAME IR: (1) interpreter VM (always-correct path),
  (2) SSE2 4-wide fragment kernel for the common pattern (vec4 ↔ `__m128`).
  If the interpreter misses the perf target (§4.4), the SIMD executor is
  REQUIRED. Linking: attribute locations, flat uniform array
  `float uniforms[256]`, varyings max 16 vec4.

### 4.3 Rasterizer pipeline

Vertex fetch (indexed/non-indexed, byte/int/float attribs, strides) →
vertex shader → clip (homogeneous, near-plane + guard-band) → viewport
transform → triangle setup (edge functions; **top-left fill rule**), scissor,
depth test (func + write mask), blending (all standard factors), stencil
(basic ops), point + 1px line raster. Perspective-correct varying
interpolation (required). Textures: RGBA8 (+RGBA32F optional), LINEAR/
NEAREST, CLAMP/REPEAT, mipmap chain (box filter), `textureLod` must work
(LOD-0-only + ignored bias allowed if documented). FBO: color texture +
depth renderbuffer; `readPixels`.

### 4.4 Tests + perf

- Shader golden tests via `run_shader(src, in, out)` helper: 15+ shaders
  covering every builtin; syntax errors fail cleanly.
- Raster goldens: red triangle on blue clear with EXACT edge-pixel checks
  (top-left rule), checkerboard-textured quad (NEAREST), depth-tested pair,
  alpha-blended pair, scissor clip. Sampled pixel checks + counts (not full
  images). mat4 vertex transform projecting a cube corner to known pixels
  (expected values in comments). Pool exhaustion: 65th texture → error path.
- Bench (`bench_zwebgl` or standalone): 1080p fullscreen textured quad +
  50k-triangle model. Targets: fill ≥ 300Mpixel/s trivial fragment, vertex
  ≥ 5M verts/s. Record numbers in `docs/s5_bench.md`.

## 5. MODULE 6 — `zwebgpu` + `zgpu_proc`: WEBGPU + WGSL + GPU PROCESS

### 5.1 Hybrid GPU process

1. `zgpu_proc.c` — GPU-side render service executing command buffers on the
   software renderer (reuse the `zwebgl2` raster core behind a WebGPU-shaped
   abstraction).
2. `zgpu_ipc.h` — protocol: fixed-size command buffers in shared-memory
   rings (`struct zgpu_chan { ring of 64 × 256KB }`), 64-byte mailbox
   doorbells, length-prefixed TLV commands (`ZGPU_CMD_CREATE_BUF`,
   `..._MAP_WRITE`, `..._SET_PIPELINE`, `..._DRAW`, `..._PRESENT`, ...),
   bounds-checked on both ends.
3. Hosted tests simulate the process in-address-space (two struct handles).
   Real fork wiring is OS-level (later) — design so swapping it in is
   mechanical; document which struct becomes the process entry. **Structural
   isolation: the service must never dereference a pointer from the channel
   (handles/offsets only) — prove it with a bogus-offset test.**

### 5.2 WebGPU subset (`zwebgpu.h`)

requestAdapter/requestDevice (single software adapter), createBuffer
(mapped-at-creation + mapAsync, fixed pool), createTexture (rgba8unorm, 2d),
createSampler, createShaderModule, createRenderPipeline (vertex+fragment),
beginRenderPass (color attachments, load/store ops, clear),
setPipeline/setVertexBuffer/setIndexBuffer/draw/drawIndexed,
copyTextureToBuffer, queue.writeBuffer/writeTexture/submit,
getCurrentTexture + present (canvas). Errors via simplified error scopes:
`zwebgpu_get_error()` returns first error (validation errors never crash).

### 5.3 WGSL subset (extend `zwgsl` — reuse the IR backend)

C-like syntax: `fn`, `var`, `let`, `struct`, `@location/@builtin`
attributes, `vec3<f32>`, `array`, pointer params, `for/while/if/else`,
operators, swizzles, the same math builtins as GLSL. Vertex+fragment entry
points, uniform/storage buffers with **WGSL alignment rules exactly** (vec3
align 16, etc.), `texture_2d<f32>` + `textureSample`. 10+ golden shader
tests.

### 5.4 Tests

IPC TLV fuzz (truncated, huge lengths, unknown opcodes) + round-trip every
command; WebGPU clear-pass and textured-draw golden pixels, buffer map/
write/read round-trip, validation errors (draw without pipeline → error,
not crash); 10 WGSL compile+run goldens; the isolation contract test (§5.1).

## 6. INTEGRATION

1. `webhttp.c` — scheme selection: `https://` → ztls+zhttp2 (ALPN h2, h1.1
   fallback inside TLS), `h3` via zquic/zhttp3 behind `webpolicy.use_http3`;
   DoH via `zdoh` behind `webpolicy.doh_endpoint`.
2. `browser.c` / canvas: route `getContext("webgl2")` → zwebgl2,
   `getContext("webgpu")` → zwebgpu.
3. `tools/stage7_gpu_media_browser_apps_cert.sh`: append marker strings for
   your modules to the script's `required_patterns` (e.g.
   `zquic_initial_decrypt`, `zhttp3_qpack_decode`, `zgl_raster_triangle`,
   `zgsl_compile`, `zgpu_cmd_dispatch`) as comment/assert markers in your
   code so the grep passes. The script must stay green. NOTE: the media
   workstream adds its own markers there too — append, never edit others'.
4. `docs/zbrowser_plan.md`: tick M4/M5 items as they land.

## 7. DEFINITION OF DONE (ALL must be true)

- [ ] §3–§5 modules exist — real implementations only, no stubs.
- [ ] `make desktop-check` → `RESULT: PASS`, 0 failures, hosted +
      freestanding; previous suites still green (never regress the 131k).
- [ ] `make hardware-core-test` → green.
- [ ] `bash tools/stage7_gpu_media_browser_apps_cert.sh` → PASS with your
      markers present.
- [ ] RFC 9001 Appendix A Initial packet known-answer test passes bit-exact.
- [ ] Golden vectors for every RFC example you can extract (python generator
      → committed `test_*_vec.h`).
- [ ] `docs/s5_bench.md` records quic_pps / gl_fill / gl_tri50k /
      wgsl_compile_us with target verdicts (GL ≥ 300Mpixel/s fill,
      QUIC ≥ 20k pps encode+decode).
- [ ] `docs/zbrowser_plan.md` M4/M5 marked complete with notes.

## 8. WHAT NOT TO DO

- Do NOT modify `docs/zbrowser.md` (locked) without user approval.
- Do NOT touch media modules (`zavc/zaac/zvpx/zopus/zeme/zwebcodecs/
  zmediasource` and their tools/tests) — the media workstream owns them.
- Do NOT add external libraries, submodules, or build-time downloads.
- Do NOT use dynamic allocation for library state.
- Do NOT commit large binaries — golden vectors as small C arrays in tests.
- Do NOT switch/create git branches; commit only to the branch the user
  gives you; push only to it.
- Do NOT ask the user for secrets/tokens/passwords.
- Do NOT regress or "fix" another workstream's modules; if their gate is
  red, report and continue with your own modules' gates green.

---

_Yaad rakho (§0.1): EK HI CONTINUOUS RUN me poora S5B khatam karo — beech me
rukna nahi, "continue?" nahi poochna. Jab tak sab modules + gates + final
commit na ho, tab tak chalte raho. Sirf scope-level doubt ho tab ruko, aur
user se MCQ pucho with examples + benefits + losses._
