/* zgif.h — GIF87a/89a decoder (freestanding) for ZeroBrowser.
 *
 * Static GIFs decode exactly like PNG/JPEG (first frame).  Animated GIFs
 * additionally expose their frames: zgif_frame_count() and
 * zgif_decode_frame() composite each frame onto the canvas honouring
 * transparency and the common disposal methods, and zgif_frame_delay()
 * returns the per-frame delay in milliseconds.  No dithering, exact
 * palette colours; transparent pixels composite over white like PNG.
 */
#ifndef ZEROOS_DESKTOP_ZGIF_H
#define ZEROOS_DESKTOP_ZGIF_H

#include <stdint.h>

#define ZGIF_MAX_DIM 4096
#define ZGIF_MAX_FRAMES 64

/* 1 when the buffer starts with GIF87a/GIF89a. */
int zgif_sniff(const uint8_t *d, uint32_t len);

/* Logical screen size.  0 on success. */
int zgif_probe(const uint8_t *d, uint32_t len, int32_t *w, int32_t *h);

/* Decode the FIRST frame into `out` (0x00RRGGBB, w*h, row-major).
 * 0 on success, <0 on malformed data. */
int zgif_decode(const uint8_t *d, uint32_t len, uint32_t *out);

/* Number of image frames in the file (>= 1).  <0 on malformed data. */
int zgif_frame_count(const uint8_t *d, uint32_t len);

/* Delay of frame `idx` in milliseconds (0 => 100ms default).  <0 error. */
int zgif_frame_delay(const uint8_t *d, uint32_t len, int idx);

/* Composite frame `idx` (0-based) into `out` (w*h pixels, full canvas,
 * previous frames already applied).  Frame 0 clears to background first.
 * 0 on success. */
int zgif_decode_frame(const uint8_t *d, uint32_t len, int idx,
                      uint32_t *out);

#endif
