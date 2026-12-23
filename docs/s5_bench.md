# Sprint 5 benchmark and status notes

Status of the Sprint 5 browser modules, and the performance targets they are
measured against. Host-only numbers are not evidence for the G560 GMA 4500MHD
target; that hardware has not been measured.

## Targets

| Item | Target | Where measured | Status |
|------|--------|----------------|--------|
| GL fill (zwebgl2 software raster) | >= 300 Mpixel/s | host only | not measured yet |
| QUIC throughput (zquic) | >= 20k packets/s | host only | not measured yet |
| G560 GMA 4500MHD | — | hardware | not verified |

## Module status (as of this note)

- zwebgl2: framebuffer, clear, scissor, solid triangle fill with top-left rule,
  depth buffer with the GL comparison functions and interpolated depth, blending
  with the GL factors, and a shader draw path (zwgl2_use_program,
  zwgl2_draw_triangles, zwgl2_draw_triangles_uv): vec4 position and vec2
  texcoord attributes, gl_Position, one vec2 varying (affine interpolation),
  gl_FragCoord, one vec4 fragment output, discard, RGBA8 textures (nearest,
  clamp-to-edge, 4 units).  Not yet: stencil, the GL object model (buffers,
  VAOs), mipmaps, linear filtering, perspective-correct varyings, and
  near-plane clipping.
- zwgsl: GLSL ES 3.00 front end (lexer, parser, type checker) and an AST
  interpreter (zwgsl_compile / zwgsl_run): locals, globals, user functions,
  control flow, discard, swizzles, constructors, the built-ins, and
  uniform sampler2D with texture() through a host fetch hook
  (zwgsl_set_texture_fn). Values are floats; no bytecode.
- zquic: CRYPTO/TLS bridge, packet, ACK, loss, flow control and stream state
  (zquic_flow), packet-number spaces with handshake and 1-RTT keys taken from
  ztls13, short-header packets, and a 64-packet replay window (zquic_pkt).
  Congestion control (NewReno window, zquic_cc), PTO and persistent-congestion
  arithmetic (RFC 9002 6.2, 7.6) are in zquic_cc. Connection state machine
  (zquic_conn) covers handshake, app streams, loss retransmit, PTO probes
  (PING), a NewReno window gating new data, and peer close. Pacing and key
  update are not started.
- zhttp3: QPACK static-only with Huffman string decoding (RFC 7541 code shared
  with HPACK), HTTP/3 frames, DoH over HTTP/3 (zdoh).
- webhttp: protocol selection (HTTP/3 when ready, else HTTP/2 on ALPN h2, else
  HTTP/1.1; http: never uses HTTP/2 or HTTP/3).
- Canvas routing: `zwgl_get_context_route` maps "2d", "webgl2" (hardware or
  software), and reports "webgpu" as unavailable (section 6 not started).

## Open items

- RFC 9114 has not been re-verified against the zhttp3 frame rules.
- §6 (zwebgpu, zgpu_proc) depends on §5; the user has not yet confirmed this dependency.
