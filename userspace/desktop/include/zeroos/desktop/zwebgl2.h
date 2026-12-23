#ifndef ZEROOS_DESKTOP_ZWEBGL2_H
#define ZEROOS_DESKTOP_ZWEBGL2_H

/* zwebgl2 — software WebGL2-style rasterizer with WGSL shaders (zwgsl IR).
 *
 * zbrowser "zwebgl2": fixed pools, zero heap.
 *   framebuffer  : uint8_t rgba[ZGL_W * ZGL_H * 4] (1920x1080), uint16 depth
 *   textures     : 64 slots sharing a 64 MB byte pool (RGBA8, mip 0 only)
 *   buffers      : 128 VBO slots x 8 KB (float vertex data)
 *   programs     : 16 (zwgsl IR windows in a shared 8192-op pool)
 *   uniforms     : float[256] std140 store per program
 *   varyings     : up to 16 vec4, perspective-correct interpolation
 *   raster       : top-left fill rule, triangles (GL_CCW front), optional
 *                  face cull + depth test (LESS, uint16)
 *
 * Shaders are WGSL subsets compiled with zwgsl_compile.  Uniform names are
 * qualified ("u.mvp"); attribute names come from the vs entry parameters.
 *
 * Errors: -ZD_EINVAL bad args/handles, -ZD_EOVERFLOW pool exhaustion or
 * bounds; all draw inputs are bounds-checked (sizes, strides, offsets). */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/zwgsl.h>

#define ZGL_W 1920
#define ZGL_H 1080
#define ZGL_MAX_TEXTURES 64
#define ZGL_MAX_BUFS 128
#define ZGL_MAX_PROGS 16
#define ZGL_BUF_BYTES 8192
#define ZGL_TEX_MEM (64u * 1024u * 1024u)
#define ZGL_TEX_MAX_DIM 4096

struct zgl_tex {
    uint32_t off;    /* into the texture pool */
    uint16_t w, h;
    uint8_t used;
};

struct zgl_buf {
    uint8_t data[ZGL_BUF_BYTES];
    uint32_t used;
    uint8_t bound;
};

struct zgl_prog {
    struct zwgsl_prog p;
    float uniforms[256];
    uint8_t used;
    uint8_t cur;
};

struct zgl_ctx {
    uint32_t w, h;   /* viewport */
    uint8_t rgba[ZGL_W * ZGL_H * 4];
    uint16_t depth[ZGL_W * ZGL_H];
    struct zgl_tex tex[ZGL_MAX_TEXTURES];
    struct zgl_buf bufs[ZGL_MAX_BUFS];
    struct zgl_prog progs[ZGL_MAX_PROGS];
    struct zwgsl_ir ir;
    uint32_t tex_used;
    /* attribute bindings for the current program */
    const uint8_t *attr_ptr[ZWGSL_MAX_ATTRS];
    uint32_t attr_stride[ZWGSL_MAX_ATTRS]; /* floats */
    uint32_t attr_off[ZWGSL_MAX_ATTRS];    /* floats */
    uint8_t attr_size[ZWGSL_MAX_ATTRS];
    uint8_t attr_live;
    /* state */
    int cur_prog;
    int tex0;
    int depth_test;
    int cull;
    int vp_x, vp_y;
    int idx_buf;  /* bound element array buffer, -1 = none */
    int err;      /* sticky GL error flag */
};

void zgl_init(struct zgl_ctx *c);         /* clears fb+state */
void zgl_viewport(struct zgl_ctx *c, int x, int y, uint32_t w, uint32_t h);
void zgl_clear_color(struct zgl_ctx *c, float r, float g, float b, float a);
void zgl_clear_depth(struct zgl_ctx *c, uint16_t d);

int zgl_create_texture(struct zgl_ctx *c);            /* handle or -err */
int zgl_tex_image2d(struct zgl_ctx *c, int tex, uint32_t w, uint32_t h,
                    const uint8_t *rgba);             /* w*h*4 bytes */
int zgl_bind_texture(struct zgl_ctx *c, int tex);     /* unit 0 */

int zgl_create_buffer(struct zgl_ctx *c);
int zgl_bind_buffer(struct zgl_ctx *c, int buf);
int zgl_buffer_data(struct zgl_ctx *c, const void *data, uint32_t bytes);
int zgl_vertex_attrib_pointer(struct zgl_ctx *c, int loc, int size,
                              uint32_t stride_bytes, uint32_t offset_bytes);

int zgl_create_program(struct zgl_ctx *c);
int zgl_compile_program(struct zgl_ctx *c, int prog, const char *wgsl,
                        uint32_t len);
int zgl_use_program(struct zgl_ctx *c, int prog);
int zgl_get_attrib_location(struct zgl_ctx *c, int prog, const char *name);
int zgl_get_uniform_location(struct zgl_ctx *c, int prog, const char *name);
int zgl_uniform4f(struct zgl_ctx *c, int loc, float x, float y, float z,
                  float w);
int zgl_uniform1f(struct zgl_ctx *c, int loc, float x);
int zgl_uniform_matrix4fv(struct zgl_ctx *c, int loc, const float *m16);

int zgl_enable_depth(struct zgl_ctx *c, int on);
int zgl_enable_cull(struct zgl_ctx *c, int on);

/* GL_TRIANGLES only: first/count vertices from the bound attributes. */
int zgl_draw_arrays(struct zgl_ctx *c, uint32_t first, uint32_t count);

/* Index-buffer drawing.  Bind a buffer of u16/u32 indices, then draw
 * `count` indices starting at byte `offset` inside it. */
#define ZGL_UNSIGNED_SHORT 5123u
#define ZGL_UNSIGNED_INT   5125u
int zgl_bind_index_buffer(struct zgl_ctx *c, int buf);
int zgl_draw_elements(struct zgl_ctx *c, uint32_t count, uint32_t type,
                      uint32_t offset);

/* Sticky GL-style error flag: returns the first error since the last
 * read (0 = none) and clears it. */
int zgl_get_error(struct zgl_ctx *c);

/* readPixels with GL-origin (bottom-left) rows, RGBA8. */
int zgl_read_pixels(struct zgl_ctx *c, int x, int y, uint32_t w, uint32_t h,
                    uint8_t *out);

/* Upload a sub-rectangle of a texture (texImage2D partial update). */
int zgl_tex_sub_image2d(struct zgl_ctx *c, int tex, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h, const uint8_t *rgba);
/* Read back a texture's full rgba8 data (cap >= w*h*4). */
int zgl_get_tex_image(struct zgl_ctx *c, int tex, uint8_t *out, uint32_t cap);

#endif
