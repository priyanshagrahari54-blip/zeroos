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
 * Per-pixel fixed-function stages, in GL order: depth test (caller-owned
 * uint16 depth buffer, the GL comparison functions, depth mask), then blending
 * of the fill colour onto the framebuffer with the GL factors.  Depth values
 * are interpolated linearly across the triangle from pt.z (0..65535).
 *
 * Shaders run through zwgsl (see the shader draw path below).  Textures are
 * RGBA8, sampled with the nearest texel and clamp-to-edge; a texel row 0 is the
 * first row of the texture buffer.  One vec2 varying is interpolated across the
 * triangle with affine (screen-space) weights, not perspective-correct ones.
 * Not in this slice: stencil, the GL object model, mipmaps, and near-plane
 * clipping.  The caller owns the framebuffer, depth, and texture memory;
 * nothing here allocates. */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zwgsl.h>

#define ZWGL2_MAX_DIM 4096u
#define ZWGL2_SUB 16 /* sub-pixel units per pixel */

enum zwgl2_func {
    ZWGL2_NEVER = 0,
    ZWGL2_LESS,
    ZWGL2_EQUAL,
    ZWGL2_LEQUAL,
    ZWGL2_GREATER,
    ZWGL2_NOTEQUAL,
    ZWGL2_GEQUAL,
    ZWGL2_ALWAYS
};

enum zwgl2_factor {
    ZWGL2_ZERO = 0,
    ZWGL2_ONE,
    ZWGL2_SRC_ALPHA,
    ZWGL2_ONE_MINUS_SRC_ALPHA,
    ZWGL2_DST_ALPHA,
    ZWGL2_ONE_MINUS_DST_ALPHA
};

#define ZWGL2_TEX_UNITS 4

/* RGBA8 texture, caller-owned storage. */
struct zwgl2_tex {
    uint8_t *rgba; /* w * h * 4 bytes, row 0 first */
    uint32_t w, h;
};

struct zwgl2_ctx {
    uint8_t *rgba;     /* w * h * 4 bytes, row-major, top row first */
    uint32_t w, h;
    uint32_t x0, y0, x1, y1; /* scissor, half open, inside the framebuffer */
    uint8_t color[4];  /* fill colour */
    uint64_t pixels;   /* pixels written by fills (for tests and stats) */
    uint16_t *depth;   /* w * h values, or NULL when no depth buffer is set */
    int depth_test;    /* depth test enabled (needs depth) */
    enum zwgl2_func depth_func;
    int depth_mask;    /* depth writes enabled */
    int blend;         /* blending enabled */
    enum zwgl2_factor blend_src, blend_dst;
    /* shader program (zwgl2_use_program); the programs are caller-owned */
    struct zwgsl_prog *vs, *fs;
    int32_t pos_var;    /* vertex input that receives each position, -1 none */
    int32_t gl_pos_var; /* vertex gl_Position */
    int32_t frag_var;   /* fragment gl_FragCoord */
    int32_t color_var;  /* fragment output colour */
    int32_t uv_attr;    /* vertex vec2 input fed by zwgl2_draw_triangles_uv, -1 none */
    int32_t uv_vs;      /* vertex vec2 output (the varying), -1 none */
    int32_t uv_fs;      /* fragment vec2 input (the varying), -1 none */
    struct zwgl2_tex *units[ZWGL2_TEX_UNITS]; /* bound textures, NULL unbound */
};

struct zwgl2_pt {
    int32_t x, y; /* 12.4 fixed point */
    uint16_t z;   /* depth, 0..65535 */
};

/* buf must hold w * h * 4 bytes.  w and h are 1..ZWGL2_MAX_DIM. */
int zwgl2_init(struct zwgl2_ctx *c, uint8_t *buf, size_t buf_len, uint32_t w, uint32_t h);
void zwgl2_clear(struct zwgl2_ctx *c, const uint8_t rgba[4]);
void zwgl2_set_color(struct zwgl2_ctx *c, const uint8_t rgba[4]);
/* Clips to the framebuffer.  Returns -ZD_EINVAL for an empty or out-of-range rect. */
int zwgl2_scissor(struct zwgl2_ctx *c, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
/* Fills the triangle.  Degenerate triangles draw nothing; winding does not matter. */
void zwgl2_fill_triangle(struct zwgl2_ctx *c, const struct zwgl2_pt v[3]);

/* Shader draw path.  The vertex shader has at most one vec4 input (the
 * attribute that receives each position); gl_Position is its output.  The
 * fragment shader gets gl_FragCoord and has one vec4 output, the colour.  No
 * varyings or textures yet.  vs and fs must come from zwgsl_compile with the
 * matching stage; NULL, NULL detaches.  -ZD_EINVAL for a bad stage or type. */
/* Program interface, found by type and direction (names are not used):
 *   vertex in:  one vec4 (position, optional), one vec2 (texcoord, optional)
 *   vertex out: gl_Position (required), one vec2 varying (optional)
 *   fragment in:  one vec2 varying (must match the vertex out, both or neither)
 *   fragment out: one vec4 colour (required)
 * Anything else is -ZD_EINVAL.  Both programs get the texture hook. */
int zwgl2_use_program(struct zwgl2_ctx *c, struct zwgsl_prog *vs, struct zwgsl_prog *fs);
/* Draws nverts triangles.  pos holds 4 floats per vertex (clip space), nverts
 * is a multiple of 3.  Each vertex runs the vertex shader; each covered pixel
 * runs the fragment shader (discard drops the pixel before depth and blend).
 * Triangles with a vertex at w <= 0 are skipped (no near-plane clipping).
 * -ZD_ESTATE without a program, -ZD_EINVAL for a bad count. */
int zwgl2_draw_triangles(struct zwgl2_ctx *c, const float *pos, uint32_t nverts);
/* As zwgl2_draw_triangles, with uv (2 floats per vertex, may be NULL) feeding
 * the vertex vec2 input when the program has one. */
int zwgl2_draw_triangles_uv(struct zwgl2_ctx *c, const float *pos, const float *uv, uint32_t nverts);

/* Textures.  tex_init checks the buffer holds w * h * 4 bytes (w, h in
 * 1..ZWGL2_MAX_DIM).  bind_texture attaches a texture to a unit (NULL unbinds);
 * -ZD_EINVAL for a unit out of range.  An unbound unit samples (0, 0, 0, 1). */
int zwgl2_tex_init(struct zwgl2_tex *t, uint8_t *buf, size_t buf_len, uint32_t w, uint32_t h);
int zwgl2_bind_texture(struct zwgl2_ctx *c, uint32_t unit, struct zwgl2_tex *t);

/* Sets the depth buffer (w * h uint16 values, buf_len in bytes must cover it).
 * buf NULL detaches it and turns the depth test off.  -ZD_EOVERFLOW when short. */
int zwgl2_set_depth(struct zwgl2_ctx *c, uint16_t *buf, size_t buf_len);
/* Enables the depth test with a comparison.  -ZD_ESTATE without a depth buffer,
 * -ZD_EINVAL for an unknown function. */
int zwgl2_depth_test(struct zwgl2_ctx *c, int enable, enum zwgl2_func f);
void zwgl2_depth_mask(struct zwgl2_ctx *c, int write);
/* Clears depth inside the scissor.  No-op without a depth buffer. */
void zwgl2_clear_depth(struct zwgl2_ctx *c, uint16_t value);
/* Enables blending: result = src * sf + dst * df, per channel, divided by 255
 * with rounding.  -ZD_EINVAL for an unknown factor. */
int zwgl2_blend(struct zwgl2_ctx *c, int enable, enum zwgl2_factor sf, enum zwgl2_factor df);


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
