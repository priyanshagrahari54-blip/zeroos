#ifndef ZEROOS_Z3D_CORE_H
#define ZEROOS_Z3D_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS Z3D — D3D10-style Command-Buffer 3D Engine & Gen5 Batch Encoder
 *
 * Pure integer Q16 fixed-point, zero-heap, zero-FP/SIMD (-mgeneral-regs-only).
 * Works both inside ZeroOS kernel and Ring-3 userspace apps with zero bloat.
 *
 * Includes:
 *  - Q16 3D math: vec3/vec4, mat4 multiply, translate, rotate X/Y, perspective
 *  - Exact quarter-wave integer sin/cos LUT (zero libm/FPU)
 *  - Incremental edge-function triangle rasterizer with backface culling,
 *    viewport clipping, 16-bit Z-buffer occlusion, and Lambert lighting
 *  - Stateless D3D10-style command buffer ring (CLEAR, SET_LIGHT, DRAW_MESH)
 *  - Real Intel Ironlake Gen5 (8086:0046) 3DPRIMITIVE + MI_BATCH_BUFFER_END
 *    hardware packet encoder (live RCS submission pending G560 bring-up)
 *
 * Honest scope: ZeroOS does NOT spoof Microsoft d3d10.dll / WHQL signatures;
 * this is ZeroOS's native low-latency 3D pipeline built for G560 2 GB RAM.
 * ============================================================================ */

#define Z3D_ONE            65536     /* Q16 1.0 */
#define Z3D_CMD_CAP        64U
#define Z3D_TOPO_TRILIST   0x04U     /* Intel Gen5 3DPRIM_TRILIST */

struct z3d_vec3 {
    int32_t x, y, z; /* Q16 */
};

struct z3d_vec4 {
    int32_t x, y, z, w; /* Q16 */
};

struct z3d_mat4 {
    int32_t m[16]; /* row-major Q16 */
};

struct z3d_mesh {
    const struct z3d_vec3 *verts;
    uint32_t vert_count;
    const uint16_t *indices; /* 3 indices per triangle */
    uint32_t tri_count;
    const uint32_t *tri_colors; /* optional per-tri XRGB8888, else base_color */
    uint32_t base_color;
};

struct z3d_fb {
    uint32_t *color;     /* XRGB8888 */
    uint16_t *zbuf;      /* 16-bit depth, 0=near, 65535=far */
    uint32_t width;
    uint32_t height;
    uint32_t stride_px;
};

struct z3d_stats {
    uint32_t tris_submitted;
    uint32_t tris_culled;
    uint32_t tris_drawn;
    uint32_t pixels_shaded;
    uint32_t pixels_z_rejected;
    uint32_t cmds_executed;
};

enum z3d_cmd_op {
    Z3D_CMD_CLEAR = 1,
    Z3D_CMD_SET_LIGHT = 2,
    Z3D_CMD_SET_MVP = 3,
    Z3D_CMD_DRAW_MESH = 4
};

struct z3d_cmd {
    uint8_t op;
    uint8_t cull_back;
    uint16_t reserved;
    uint32_t color;
    struct z3d_vec3 light_dir;
    uint16_t ambient_q8;
    struct z3d_mat4 mvp;
    const struct z3d_mesh *mesh;
};

struct z3d_cmd_buf {
    struct z3d_cmd cmds[Z3D_CMD_CAP];
    uint32_t count;
};

/* --- Pure integer Q16 trig & matrix math --- */
int32_t z3d_sin_q16(uint8_t angle_256); /* 0..255 == 0..360 deg */
int32_t z3d_cos_q16(uint8_t angle_256);

void z3d_mat4_identity(struct z3d_mat4 *out);
void z3d_mat4_mul(const struct z3d_mat4 *a, const struct z3d_mat4 *b,
                  struct z3d_mat4 *out);
void z3d_mat4_translate(struct z3d_mat4 *out, int32_t tx, int32_t ty, int32_t tz);
void z3d_mat4_rotate_y(struct z3d_mat4 *out, uint8_t angle_256);
void z3d_mat4_rotate_x(struct z3d_mat4 *out, uint8_t angle_256);
void z3d_mat4_perspective(struct z3d_mat4 *out, int32_t focal_q16,
                          int32_t aspect_q16, int32_t znear_q16, int32_t zfar_q16);
struct z3d_vec4 z3d_mat4_mul_vec3(const struct z3d_mat4 *m, struct z3d_vec3 v);

/* --- Framebuffer & Rasterizer --- */
void z3d_clear(struct z3d_fb *fb, uint32_t xrgb);
void z3d_draw_tri(struct z3d_fb *fb,
                  int32_t x0, int32_t y0, uint16_t z0,
                  int32_t x1, int32_t y1, uint16_t z1,
                  int32_t x2, int32_t y2, uint16_t z2,
                  uint32_t xrgb, struct z3d_stats *st);
void z3d_draw_mesh(struct z3d_fb *fb, const struct z3d_mesh *mesh,
                   const struct z3d_mat4 *mvp, struct z3d_vec3 light_dir,
                   uint16_t ambient_q8, uint8_t cull_back,
                   struct z3d_stats *st);

/* --- Texture, UV, Specular & Wireframe support --- */

struct z3d_tex {
    const uint32_t *pixels; /* XRGB8888, power-of-2 w/h */
    uint32_t width;
    uint32_t height;
    uint32_t mask_x; /* width - 1 */
    uint32_t mask_y; /* height - 1 */
};

struct z3d_uv {
    uint16_t u, v; /* Q8 normalized 0..255 */
};

/* --- Built-in unit cube mesh (8 verts, 12 tris, outward CCW winding) --- */
const struct z3d_mesh *z3d_unit_cube_mesh(void);

/* Textured triangle rasterizer (16-bit Z-buf, barycentric UV, diffuse+spec). */
void z3d_draw_tri_uv(struct z3d_fb *fb, const struct z3d_tex *tex,
                     int32_t x0, int32_t y0, uint16_t z0, struct z3d_uv uv0,
                     int32_t x1, int32_t y1, uint16_t z1, struct z3d_uv uv1,
                     int32_t x2, int32_t y2, uint16_t z2, struct z3d_uv uv2,
                     uint16_t light_q8, uint8_t spec_add,
                     struct z3d_stats *st);

/* Fast integer Bresenham line & wireframe mesh overlay (clipped to fb). */
void z3d_draw_line(struct z3d_fb *fb, int32_t x0, int32_t y0,
                   int32_t x1, int32_t y1, uint32_t xrgb);
void z3d_draw_mesh_textured(struct z3d_fb *fb, const struct z3d_mesh *mesh,
                            const struct z3d_tex *tex,
                            const struct z3d_mat4 *mvp,
                            struct z3d_vec3 light_dir, uint16_t ambient_q8,
                            uint8_t spec_strength, uint8_t cull_back,
                            uint32_t wire_xrgb, struct z3d_stats *st);

/* --- Stateless D3D10-style command buffer --- */
void z3d_cmd_reset(struct z3d_cmd_buf *cb);
int  z3d_cmd_clear(struct z3d_cmd_buf *cb, uint32_t xrgb);
int  z3d_cmd_set_light(struct z3d_cmd_buf *cb, struct z3d_vec3 dir, uint16_t ambient_q8);
int  z3d_cmd_set_mvp(struct z3d_cmd_buf *cb, const struct z3d_mat4 *mvp);
int  z3d_cmd_draw_mesh(struct z3d_cmd_buf *cb, const struct z3d_mesh *mesh, uint8_t cull_back);
int  z3d_cmd_execute(const struct z3d_cmd_buf *cb, struct z3d_fb *fb, struct z3d_stats *st);

/* --- Intel Ironlake Gen5 (8086:0046) hardware command packet encoder --- */
/* Emits a 6-dword 3DPRIMITIVE (opcode 0x7B000000) into out[0..5]. */
int z3d_ilk_encode_3dprimitive(uint32_t topology, uint32_t vert_count,
                               uint32_t start_vert, uint32_t inst_count,
                               uint32_t out[6]);
/* Builds a complete Gen5 RCS 3D batch buffer:
 *   PIPELINE_SELECT(3D) + STATE_BASE_ADDRESS + 3DSTATE_VERTEX_BUFFERS +
 *   3DPRIMITIVE + MI_FLUSH + MI_BATCH_BUFFER_END.
 * Returns number of dwords written, or -1 on invalid args/capacity. */
int z3d_ilk_build_rcs_batch(uint32_t state_base_gtt, uint32_t vb_gtt,
                            uint32_t vb_pitch, uint32_t vb_bytes,
                            uint32_t topology, uint32_t vert_count,
                            uint32_t *out_dw, uint32_t out_cap);
/* MI_BATCH_BUFFER_START (2 dwords: opcode 0x18800000 + 64B-aligned GTT). */
int z3d_ilk_encode_batch_start(uint32_t batch_gtt, uint32_t out[2]);
/* MI_BATCH_BUFFER_END (0x05000000) */
uint32_t z3d_ilk_mi_batch_end(void);

#endif
