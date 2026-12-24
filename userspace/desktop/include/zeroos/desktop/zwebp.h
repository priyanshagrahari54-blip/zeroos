/* zwebp.h — WebP decoder for ZeroBrowser (freestanding).
 *
 * Container: RIFF/WEBP — "VP8L" (lossless), "VP8 " (lossy, full RFC 6386
 * keyframe decoder) and "VP8X" (extended, with an optional "ALPH" alpha
 * chunk) are all decoded.  Transparent pixels composite over white like the
 * PNG decoder.
 *
 * The VP8L decoder follows Google's published WebP lossless bitstream
 * specification exactly: transforms (predictor / cross-color /
 * subtract-green / color-indexing), canonical Huffman with simple codes,
 * LZ77 with the plane-code distance map, and the ARGB color cache.  The VP8
 * lossy decoder implements the VP8 keyframe bitstream (RFC 6386) end to
 * end: boolean arithmetic, segmentation, quantization, intra prediction,
 * IDCT/WHT, in-loop filtering and fancy YUV420->RGB upsampling.
 */
#ifndef ZEROOS_DESKTOP_ZWEBP_H
#define ZEROOS_DESKTOP_ZWEBP_H

#include <stdint.h>

/* 1 when the buffer is a RIFF/WEBP file. */
int zwebp_sniff(const uint8_t *d, uint32_t len);

/* 1=VP8L lossless, 2=VP8 lossy, 3=VP8X extended, 0=none. */
int zwebp_kind(const uint8_t *d, uint32_t len);

/* Image size (canvas size for VP8X).  0 ok, <0 malformed. */
int zwebp_probe(const uint8_t *d, uint32_t len, int32_t *w, int32_t *h);

/* Decode to 0x00RRGGBB (w*h, caller-allocated).  0 ok,
 * other <0 malformed. */
int zwebp_decode(const uint8_t *d, uint32_t len, uint32_t *out);

/* Internal: decode a raw VP8 keyframe ("VP8 " chunk payload) to 0x00RRGGBB.
 * out must hold w*h pixels.  0 ok, <0 malformed. */
int zwebp_vp8_decode(const uint8_t *d, uint32_t len, uint32_t *out,
                     int32_t *ow, int32_t *oh);

#endif
