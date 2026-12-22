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

- zwebgl2: framebuffer, clear, scissor, solid triangle fill with top-left rule.
  Shaders, textures, depth, blending: not implemented.
- zwgsl: GLSL ES 3.00 front end (lexer, parser, type checker). Code generation not started.
- zquic: CRYPTO/TLS bridge, packet, ACK, loss, and flow control / stream state
  (zquic_flow). Connection layer (packet protection tied to handshake keys,
  short-header packets, stream I/O) not started.
- zhttp3: QPACK static-only with Huffman string decoding (RFC 7541 code shared
  with HPACK), HTTP/3 frames, DoH over HTTP/3 (zdoh).
- webhttp: protocol selection (HTTP/3 when ready, else HTTP/2 on ALPN h2, else
  HTTP/1.1; http: never uses HTTP/2 or HTTP/3).
- Canvas routing: `zwgl_get_context_route` maps "2d", "webgl2" (hardware or
  software), and reports "webgpu" as unavailable (section 6 not started).

## Open items

- RFC 9114 has not been re-verified against the zhttp3 frame rules.
- §6 (zwebgpu, zgpu_proc) depends on §5; the user has not yet confirmed this dependency.
