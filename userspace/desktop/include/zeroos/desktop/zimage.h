/* zimage.h — image decoding for ZeroBrowser (PNG + JPEG + GIF + WebP).
 *
 * Freestanding: decoders write into a CALLER-PROVIDED pixel buffer
 * (0x00RRGGBB, row-major, `w * h` entries).  The browser probes the
 * dimensions first, allocates, then decodes.  Alpha channels are blended
 * against white (what a browser page background does).
 *
 * Honest limits: PNG = non-progressive, all colour types 0/2/3/4/6, bit
 * depths 1/2/4/8/16, Adam7 interlace, zlib inflate (stored/fixed/dynamic).
 * JPEG = baseline sequential (SOF0), 8-bit, any chroma subsampling,
 * restart markers; progressive JPEG (SOF2) is rejected with -ZD_EINVAL.
 * GIF = GIF87a/89a incl. animated frames (see zgif.h).
 * WebP = full lossless VP8L (+VP8X container +ALPH alpha); lossy VP8 is
 * detected but rejected with -2 (alt text fallback) — see zwebp.h.
 * No BMP yet.
 */
#ifndef ZEROOS_DESKTOP_ZIMAGE_H
#define ZEROOS_DESKTOP_ZIMAGE_H

#include <stdint.h>
#include <stddef.h>

/* Identify the format from magic bytes: 1 = PNG, 2 = JPEG, 3 = GIF, 4 = WebP, 0 = unknown. */
int zimage_sniff(const uint8_t *data, uint32_t len);

/* Read dimensions without decoding pixels.  Returns 0 on success. */
int zimage_probe(const uint8_t *data, uint32_t len, int32_t *w, int32_t *h);

/* Decode into `out` which must hold (*out_w) * (*out_h) uint32_t pixels
 * in 0x00RRGGBB order (dims come from zimage_probe).  Returns 0 ok. */
int zimage_decode(const uint8_t *data, uint32_t len, uint32_t *out);

/* Direct format entry points (used by tests). */
int zpng_decode(const uint8_t *data, uint32_t len, uint32_t *out,
                int32_t *out_w, int32_t *out_h);
int zjpg_decode(const uint8_t *data, uint32_t len, uint32_t *out,
                int32_t *out_w, int32_t *out_h);

/* Nearest-neighbour scale `src` (sw x sh, stride src_stride pixels) into
 * a dst rect (dw x dh, stride dst_stride).  Pure, used by layout paint. */
void zimage_scale_blit(const uint32_t *src, int32_t sw, int32_t sh,
                       int32_t src_stride, uint32_t *dst, int32_t dw,
                       int32_t dh, int32_t dst_stride);

#endif
