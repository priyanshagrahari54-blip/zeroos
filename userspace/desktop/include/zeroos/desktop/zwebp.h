/* zwebp.h — WebP decoder for ZeroBrowser (freestanding).
 *
 * Container: RIFF/WEBP — "VP8L" (lossless) and "VP8X" (extended, with an
 * optional "ALPH" alpha chunk) are decoded.  The lossy "VP8 " format is
 * NOT decoded yet (needs the full RFC 6386 decoder) — such images are
 * rejected cleanly with -2 so callers can fall back to alt text.
 *
 * The VP8L decoder follows Google's published WebP lossless bitstream
 * specification exactly: transforms (predictor / cross-color /
 * subtract-green / color-indexing), canonical Huffman with simple codes,
 * LZ77 with the plane-code distance map, and the ARGB color cache.
 * Transparent pixels composite over white like the PNG decoder.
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
 * -2 = lossy VP8 (not supported yet), other <0 malformed. */
int zwebp_decode(const uint8_t *d, uint32_t len, uint32_t *out);

#endif
