#ifndef ZEROOS_DESKTOP_ZWEBGL2_H
#define ZEROOS_DESKTOP_ZWEBGL2_H

/* zwebgl2 — software WebGL2 rasterizer (S5B §4.1 API surface).
 *
 * zbrowser "zwebgl2": fixed pools, zero heap.
 *   framebuffer  : uint8_t rgba[ZGL_W * ZGL_H * 4] (1920x1080) + uint16
 *                  depth + uint8 stencil; FBO rendering into RGBA8 texture
 *                  + depth renderbuffer
 *   textures     : 64 slots sharing a 64 MB byte arena (RGBA8; mip chains
 *                  stored, sampling is LOD-0 with bias ignored — documented)
 *   buffers      : 128 VBO slots x 8 KB (float vertex data)
 *   programs     : 16 (IR windows in a shared 8192-op pool)
 *   shaders      : 32 shader objects x 8 KB source (GLSL ES 3.00 via
 *                  zglsl, or WGSL module halves via zwgsl)
 *   VAOs         : 32 (attrib pointers + element binding per array)
 *   uniforms     : float[256] std140 store per program
 *   varyings     : up to 16 vec4, perspective-correct interpolation
 *   raster       : top-left fill rule, triangles, points, 1px lines;
 *                  scissor, depth func + mask, stencil ops, full blend
 *                  factors/equations
 *
 * Pool exhaustion behaves like GL_OUT_OF_MEMORY: sticky error flag + null
 * object (-ZD_EOVERFLOW), never a crash.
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
#define ZGL_MAX_VAOS     32
#define ZGL_MAX_SHADERS  32
#define ZGL_MAX_FBOS     16
#define ZGL_MAX_RBS      16
#define ZGL_SHADER_SRC   8192
#define ZGL_TEX_LEVELS   16

/* GL enums (WebGL2 values) */
#define ZGL_BLEND                0x0BE2
#define ZGL_DEPTH_TEST           0x0B71
#define ZGL_CULL_FACE            0x0B44
#define ZGL_SCISSOR_TEST         0x0C11
#define ZGL_STENCIL_TEST         0x0B90
#define ZGL_ZERO                 0
#define ZGL_ONE                  1
#define ZGL_SRC_COLOR            0x0300
#define ZGL_ONE_MINUS_SRC_COLOR  0x0301
#define ZGL_SRC_ALPHA            0x0302
#define ZGL_ONE_MINUS_SRC_ALPHA  0x0303
#define ZGL_DST_ALPHA            0x0304
#define ZGL_ONE_MINUS_DST_ALPHA  0x0305
#define ZGL_DST_COLOR            0x0306
#define ZGL_ONE_MINUS_DST_COLOR  0x0307
#define ZGL_SRC_ALPHA_SATURATE   0x0308
#define ZGL_CONSTANT_COLOR       0x8001
#define ZGL_ONE_MINUS_CONSTANT_COLOR 0x8002
#define ZGL_CONSTANT_ALPHA       0x8003
#define ZGL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#define ZGL_FUNC_ADD             0x8006
#define ZGL_FUNC_SUBTRACT        0x800A
#define ZGL_FUNC_REVERSE_SUBTRACT 0x800B
#define ZGL_NEVER                0x0200
#define ZGL_LESS                 0x0201
#define ZGL_EQUAL                0x0202
#define ZGL_LEQUAL               0x0203
#define ZGL_GREATER              0x0204
#define ZGL_NOTEQUAL             0x0205
#define ZGL_GEQUAL               0x0206
#define ZGL_ALWAYS               0x0207
#define ZGL_KEEP                 0x1E00
#define ZGL_REPLACE              0x1E01
#define ZGL_INCR                 0x1E02
#define ZGL_DECR                 0x1E03
#define ZGL_INVERT               0x150A
#define ZGL_INCR_WRAP            0x8507
#define ZGL_DECR_WRAP            0x8508
#define ZGL_FRONT                0x0404
#define ZGL_BACK                 0x0405
#define ZGL_FRONT_AND_BACK       0x0408
#define ZGL_CW                   0x0900
#define ZGL_CCW                  0x0901
#define ZGL_COLOR_BUFFER_BIT     0x00004000
#define ZGL_DEPTH_BUFFER_BIT     0x00000100
#define ZGL_STENCIL_BUFFER_BIT   0x00000400
#define ZGL_NEAREST              0x2600
#define ZGL_LINEAR               0x2601
#define ZGL_NEAREST_MIPMAP_NEAREST 0x2700
#define ZGL_LINEAR_MIPMAP_LINEAR  0x2703
#define ZGL_TEXTURE_MAG_FILTER   0x2800
#define ZGL_TEXTURE_MIN_FILTER   0x2801
#define ZGL_TEXTURE_WRAP_S       0x2802
#define ZGL_TEXTURE_WRAP_T       0x2803
#define ZGL_CLAMP_TO_EDGE        0x812F
#define ZGL_REPEAT               0x2901
#define ZGL_TEXTURE_2D           0x0DE1
#define ZGL_FRAMEBUFFER          0x8D40
#define ZGL_COLOR_ATTACHMENT0    0x8CE0
#define ZGL_DEPTH_ATTACHMENT     0x8D00
#define ZGL_RENDERBUFFER         0x8D41
#define ZGL_DEPTH_COMPONENT16    0x81A5
#define ZGL_VERTEX_SHADER        0x8B31
#define ZGL_FRAGMENT_SHADER      0x8B30
#define ZGL_COMPILE_STATUS       0x8B81
#define ZGL_LINK_STATUS          0x8B82
#define ZGL_ATTACHED_SHADERS     0x8B85
#define ZGL_ACTIVE_UNIFORMS      0x8B86
#define ZGL_VIEWPORT             0x0BA2
#define ZGL_SCISSOR_BOX          0x0C10
#define ZGL_COLOR_CLEAR_VALUE    0x0C22
#define ZGL_DEPTH_CLEAR_VALUE    0x0B73
#define ZGL_POINTS               0x0000
#define ZGL_LINES                0x0001
#define ZGL_TRIANGLES            0x0004

struct zgl_tex {
    uint32_t off;    /* into the texture pool */
    uint16_t w, h;
    uint8_t used;
    uint8_t min_filter, mag_filter;  /* default LINEAR */
    uint8_t wrap_s, wrap_t;          /* default CLAMP_TO_EDGE */
    uint8_t levels;                  /* 1 = base only (generateMipmap) */
    uint32_t level_off[ZGL_TEX_LEVELS]; /* mip offsets into the pool */
    uint16_t level_w[ZGL_TEX_LEVELS], level_h[ZGL_TEX_LEVELS];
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
    uint8_t linked;
    uint8_t lang;      /* 0 = WGSL module, 1 = GLSL pair */
    int shaders[2];    /* attached shader handles (vs, fs), 0 = none */
    /* constant-FS cache: FS reads no varyings -> one run per draw */
    uint8_t fs_const;
    uint8_t fs_cdiscard;
    float fs_cfrag[4];
};

struct zgl_vao {
    const uint8_t *attr_ptr[ZWGSL_MAX_ATTRS];
    uint32_t attr_stride[ZWGSL_MAX_ATTRS]; /* floats between vertices */
    uint32_t attr_off[ZWGSL_MAX_ATTRS];    /* floats */
    uint8_t attr_size[ZWGSL_MAX_ATTRS];
    uint8_t attr_live;   /* bitmask of enabled arrays */
    int idx_buf;         /* element array buffer, -1 = none */
    uint8_t used;
};

struct zgl_shader {
    uint8_t used;
    uint8_t type;        /* ZGL_VERTEX_SHADER / ZGL_FRAGMENT_SHADER */
    uint8_t compiled;
    uint32_t src_len;
    char src[ZGL_SHADER_SRC];
};

struct zgl_fbo {
    uint8_t used;
    int color_tex;       /* texture handle, 0 = none */
    int depth_rb;        /* renderbuffer handle, 0 = none */
    uint32_t w, h;       /* from the color attachment */
};

struct zgl_rb {
    uint8_t used;
    uint32_t off;        /* into the texture pool (uint16 storage) */
    uint32_t w, h;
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
    int idx_buf;  /* bound element array buffer (current VAO mirror) */
    int err;      /* sticky GL error flag */
    /* render target (resolved on bind: default canvas or FBO) */
    uint8_t *fb_color;
    uint16_t *fb_depth;
    uint8_t *fb_sten;
    uint32_t fb_w, fb_h;
    /* blend */
    int blend;
    int blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a;
    int blend_eq;
    float blend_const[4];
    /* depth */
    int depth_func;
    int depth_mask;
    /* stencil */
    int stencil_test;
    int stencil_func, stencil_ref, stencil_val_mask;
    int stencil_fail, stencil_zfail, stencil_zpass;
    int stencil_wmask;
    int stencil_clear;
    uint8_t stencil[ZGL_W * ZGL_H];
    /* scissor */
    int scissor_test;
    int sc_x, sc_y;
    uint32_t sc_w, sc_h;
    /* cull */
    int cull_face;
    int front_face;
    /* clear values */
    float clear_rgba[4];
    int depth_clear;
    /* pools */
    struct zgl_vao vaos[ZGL_MAX_VAOS];
    struct zgl_shader shaders[ZGL_MAX_SHADERS];
    struct zgl_fbo fbos[ZGL_MAX_FBOS];
    struct zgl_rb rbs[ZGL_MAX_RBS];
    int cur_vao, cur_fbo, cur_rb;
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

/* ---- full WebGL2-style API (S5B §4.1) ---- */

void zgl_clear(struct zgl_ctx *c, uint32_t mask);

void zgl_enable(struct zgl_ctx *c, int cap);
void zgl_disable(struct zgl_ctx *c, int cap);
void zgl_blend_func(struct zgl_ctx *c, int src, int dst);
void zgl_blend_func_separate(struct zgl_ctx *c, int src_rgb, int dst_rgb,
                             int src_a, int dst_a);
void zgl_blend_equation(struct zgl_ctx *c, int eq);
void zgl_blend_color(struct zgl_ctx *c, float r, float g, float b, float a);
void zgl_depth_func(struct zgl_ctx *c, int func);
void zgl_depth_mask(struct zgl_ctx *c, int on);
void zgl_cull_face(struct zgl_ctx *c, int mode);
void zgl_front_face(struct zgl_ctx *c, int mode);
void zgl_scissor(struct zgl_ctx *c, int x, int y, uint32_t w, uint32_t h);
void zgl_stencil_func(struct zgl_ctx *c, int func, int ref, uint32_t mask);
void zgl_stencil_op(struct zgl_ctx *c, int fail, int zfail, int zpass);
void zgl_stencil_mask(struct zgl_ctx *c, uint32_t mask);
void zgl_finish(struct zgl_ctx *c);
void zgl_flush(struct zgl_ctx *c);
int zgl_get_parameter(struct zgl_ctx *c, int pname, float out[4]);

int zgl_create_vertex_array(struct zgl_ctx *c);
int zgl_bind_vertex_array(struct zgl_ctx *c, int vao);
int zgl_enable_vertex_array_attrib(struct zgl_ctx *c, int loc);
int zgl_disable_vertex_array_attrib(struct zgl_ctx *c, int loc);
int zgl_buffer_sub_data(struct zgl_ctx *c, uint32_t offset,
                        const void *data, uint32_t bytes);

int zgl_create_shader(struct zgl_ctx *c, int type);
int zgl_shader_source(struct zgl_ctx *c, int shader, const char *src,
                      uint32_t len);
int zgl_compile_shader(struct zgl_ctx *c, int shader);
int zgl_attach_shader(struct zgl_ctx *c, int prog, int shader);
int zgl_detach_shader(struct zgl_ctx *c, int prog, int shader);
int zgl_link_program(struct zgl_ctx *c, int prog);
int zgl_get_shader_parameter(struct zgl_ctx *c, int shader, int pname,
                             int *out);
int zgl_get_program_parameter(struct zgl_ctx *c, int prog, int pname,
                              int *out);

int zgl_uniform1i(struct zgl_ctx *c, int loc, int x);
int zgl_uniform2f(struct zgl_ctx *c, int loc, float x, float y);
int zgl_uniform3f(struct zgl_ctx *c, int loc, float x, float y, float z);
int zgl_uniform1fv(struct zgl_ctx *c, int loc, const float *v,
                   uint32_t count);
int zgl_uniform4fv(struct zgl_ctx *c, int loc, const float *v,
                   uint32_t count);
int zgl_uniform_matrix3fv(struct zgl_ctx *c, int loc, const float *m9);

int zgl_tex_parameteri(struct zgl_ctx *c, int pname, int value);
int zgl_generate_mipmap(struct zgl_ctx *c, int target);

int zgl_create_framebuffer(struct zgl_ctx *c);
int zgl_bind_framebuffer(struct zgl_ctx *c, int target, int fbo);
int zgl_framebuffer_texture2d(struct zgl_ctx *c, int target, int attachment,
                              int textarget, int tex, int level);
int zgl_create_renderbuffer(struct zgl_ctx *c);
int zgl_bind_renderbuffer(struct zgl_ctx *c, int target, int rb);
int zgl_renderbuffer_storage(struct zgl_ctx *c, int format, uint32_t w,
                             uint32_t h);
int zgl_framebuffer_renderbuffer(struct zgl_ctx *c, int target,
                                 int attachment, int rbt, int rb);

/* draw modes for zgl_draw_mode */
#define ZGL_POINTS   0x0000
#define ZGL_LINES    0x0001
#define ZGL_TRIANGLES 0x0004
int zgl_draw_mode(struct zgl_ctx *c, int mode, uint32_t first,
                  uint32_t count);

#endif
