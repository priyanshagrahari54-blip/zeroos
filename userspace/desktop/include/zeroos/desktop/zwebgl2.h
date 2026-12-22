#ifndef ZEROOS_DESKTOP_ZWEBGL2_H
#define ZEROOS_DESKTOP_ZWEBGL2_H

/* Software WebGL2 raster core (the fallback for hardware without ES 3.0, see
 * docs/zbrowser.md).  This slice covers the framebuffer, clear, scissor and
 * solid-colour triangle fill with the OpenGL top-left fill rule.
 *
 * Geometry is 12.4 fixed point: one pixel is 16 units, and a pixel is sampled
 * at its centre.  The integer edge test is exact, so two triangles that share
 * an edge never double-draw or leave a gap on that edge.
 *
 * Not in this slice: vertex and fragment shaders (zwgsl only checks them), varyings,
 * textures, depth, blending, and the GL object model.  The caller owns the
 * framebuffer memory; nothing here allocates. */

#include <zeroos/desktop/common.h>

#define ZWGL2_MAX_DIM 4096u
#define ZWGL2_SUB 16 /* sub-pixel units per pixel */

struct zwgl2_ctx {
    uint8_t *rgba;     /* w * h * 4 bytes, row-major, top row first */
    uint32_t w, h;
    uint32_t x0, y0, x1, y1; /* scissor, half open, inside the framebuffer */
    uint8_t color[4];  /* fill colour */
    uint64_t pixels;   /* pixels written by fills (for tests and stats) */
};

struct zwgl2_pt {
    int32_t x, y; /* 12.4 fixed point */
};

/* buf must hold w * h * 4 bytes.  w and h are 1..ZWGL2_MAX_DIM. */
int zwgl2_init(struct zwgl2_ctx *c, uint8_t *buf, size_t buf_len, uint32_t w, uint32_t h);
void zwgl2_clear(struct zwgl2_ctx *c, const uint8_t rgba[4]);
void zwgl2_set_color(struct zwgl2_ctx *c, const uint8_t rgba[4]);
/* Clips to the framebuffer.  Returns -ZD_EINVAL for an empty or out-of-range rect. */
int zwgl2_scissor(struct zwgl2_ctx *c, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
/* Fills the triangle.  Degenerate triangles draw nothing; winding does not matter. */
void zwgl2_fill_triangle(struct zwgl2_ctx *c, const struct zwgl2_pt v[3]);


/* canvas.getContext() routing.  Maps a context type name to the backend that
 * serves it.  "webgl2" uses the hardware GL ES 3.0 path when the device has it,
 * otherwise this software raster (G560 has no ES 3.0 hardware).  "webgpu" is
 * not implemented yet (Sprint 5 section 6), so it returns -ZD_ENODEV, which
 * the caller reports as getContext() returning null.  "webgl" (WebGL1) and
 * unknown names are not served either: -ZD_EINVAL. */
enum zwgl_backend {
    ZWGL_BACKEND_2D = 1,
    ZWGL_BACKEND_GL_HW,
    ZWGL_BACKEND_GL_SOFT
};

int zwgl_get_context_route(const char *type, uint32_t len, uint8_t hw_gl_es3,
                           enum zwgl_backend *out);

#endif
