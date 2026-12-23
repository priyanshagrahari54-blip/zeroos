/* zvpx - fixed-capacity VP8 video decoder (RFC 6386 bitstream).
 * Real decode: key + inter frames, all prediction modes (intra 16x16/4x4
 * B_PRED + chroma), bool-decoder entropy, segmentation, quant, inverse
 * transforms (4x4 IDCT + 4x4 WHT), six-tap / bilinear sub-pel motion
 * compensation, normal + simple loop filters.  Pixel-exact against
 * libvpx (golden-tested via tools/zvpx_golden.py).
 *
 * Memory: caller owns struct zvpx_ctx (place it in a static/bss pool).
 * No heap, no globals.  Multi-tab: only playing tabs hold a ctx; the
 * design budget is 3-4 concurrent decoders (see zavc for the same rule).
 */
#ifndef ZEROOS_DESKTOP_ZVPX_H
#define ZEROOS_DESKTOP_ZVPX_H

#include <zeroos/desktop/common.h>

/* Frame buffer dimensions: 1080p default.  Override at compile time
 * (e.g. -DZVPX_MAX_W=320 -DZVPX_MAX_H=240) for a small-footprint build.
 * Budget at 1080p: ctx ~14.1MB (4 frame buffers x 3.3MB + mode grid +
 * working state). */
#ifndef ZVPX_MAX_W
#define ZVPX_MAX_W 1920
#endif
#ifndef ZVPX_MAX_H
#define ZVPX_MAX_H 1088
#endif

/* Frame-buffer geometry (VP8 border = 32 px, libvpx yv12 layout):
 * y_stride = (align16(w) + 2*border + 31) & ~31, uv_stride = y_stride/2. */
#define ZVPX_BORDER   32
#define ZVPX_FB_YSTRIDE  (((ZVPX_MAX_W + 2 * ZVPX_BORDER) + 31) & ~31)
#define ZVPX_FB_UVSTRIDE (ZVPX_FB_YSTRIDE / 2)
#define ZVPX_FB_YPLANE   ((ZVPX_MAX_H + 2 * ZVPX_BORDER) * ZVPX_FB_YSTRIDE)
#define ZVPX_FB_UVPLANE  ((ZVPX_MAX_H / 2 + ZVPX_BORDER) * ZVPX_FB_UVSTRIDE)
#define ZVPX_FB_SIZE     (ZVPX_FB_YPLANE + 2 * ZVPX_FB_UVPLANE)

struct zvpx_frame {
    uint16_t w, h;           /* crop size from the stream */
    const uint8_t *y, *u, *v;
    int y_stride, uv_stride;
    uint8_t keyframe;
};

/* Opaque decoder state: 4 frame buffers + mode-info grid + entropy state.
 * Internal layout lives in userspace/desktop/src/zvpx_int.h (size-checked
 * with a static assert in zvpx.c). */
#define ZVPX_CTX_SIZE (4 * ZVPX_FB_SIZE + 1048576)

struct zvpx_ctx {
    uint8_t storage[ZVPX_CTX_SIZE] __attribute__((aligned(16)));
};

/* Initialize decoder state (frame buffers, tables).  0 or -ZD_E*. */
int zvpx_init(struct zvpx_ctx *z);

/* Decode one raw VP8 frame (one IVF/EBML block payload; the 3-byte frame
 * tag is the first byte of `data`).  0 on success, -ZD_E* on failure.
 * After a shown frame decodes, zvpx_get_frame() returns its view. */
int zvpx_decode(struct zvpx_ctx *z, const uint8_t *data, uint32_t size);

/* View of the last decoded shown frame.  0 or -ZD_ESTATE if none. */
int zvpx_get_frame(const struct zvpx_ctx *z, struct zvpx_frame *out);

/* Convert the last shown frame to RGBA8888 (w*h*4 bytes at out).
 * 0 or -ZD_E*. */
int zvpx_to_rgba(const struct zvpx_ctx *z, uint8_t *out, uint32_t cap);

#endif /* ZEROOS_DESKTOP_ZVPX_H */
