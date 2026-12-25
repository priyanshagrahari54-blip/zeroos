#include "z3d_core.h"

/* Quarter-wave Q16 sine LUT (0..90 deg mapped to indices 0..64, exact int). */
static const uint16_t z3d_sin_q[65] = {
        0,  1608,  3216,  4821,  6424,  8022,  9616, 11204,
    12785, 14359, 15924, 17479, 19024, 20557, 22078, 23586,
    25080, 26558, 28020, 29466, 30893, 32303, 33692, 35062,
    36410, 37736, 39040, 40320, 41576, 42806, 44011, 45190,
    46341, 47464, 48559, 49624, 50660, 51665, 52639, 53581,
    54491, 55368, 56212, 57022, 57798, 58538, 59244, 59914,
    60547, 61145, 61705, 62228, 62714, 63162, 63572, 63944,
    64277, 64571, 64827, 65043, 65220, 65358, 65457, 65516,
    65535
};

int32_t z3d_sin_q16(uint8_t a) {
    if (a <= 64U)
        return (int32_t)z3d_sin_q[a];
    if (a <= 128U)
        return (int32_t)z3d_sin_q[128U - a];
    if (a <= 192U)
        return -(int32_t)z3d_sin_q[a - 128U];
    return -(int32_t)z3d_sin_q[256U - (uint32_t)a];
}

int32_t z3d_cos_q16(uint8_t a) {
    return z3d_sin_q16((uint8_t)(a + 64U));
}

static inline int32_t q16_mul(int32_t a, int32_t b) {
    return (int32_t)(((int64_t)a * (int64_t)b) >> 16);
}

void z3d_mat4_identity(struct z3d_mat4 *out) {
    if (!out) return;
    for (int i = 0; i < 16; ++i)
        out->m[i] = 0;
    out->m[0] = out->m[5] = out->m[10] = out->m[15] = Z3D_ONE;
}

void z3d_mat4_mul(const struct z3d_mat4 *a, const struct z3d_mat4 *b,
                  struct z3d_mat4 *out) {
    if (!a || !b || !out) return;
    struct z3d_mat4 tmp;
    for (int r = 0; r < 4; ++r) {
        int ro = r * 4;
        for (int c = 0; c < 4; ++c) {
            int64_t acc = 0;
            for (int k = 0; k < 4; ++k)
                acc += (int64_t)a->m[ro + k] * (int64_t)b->m[k * 4 + c];
            tmp.m[ro + c] = (int32_t)(acc >> 16);
        }
    }
    *out = tmp;
}

void z3d_mat4_translate(struct z3d_mat4 *out, int32_t tx, int32_t ty, int32_t tz) {
    z3d_mat4_identity(out);
    if (!out) return;
    out->m[3] = tx;
    out->m[7] = ty;
    out->m[11] = tz;
}

void z3d_mat4_rotate_y(struct z3d_mat4 *out, uint8_t angle_256) {
    z3d_mat4_identity(out);
    if (!out) return;
    int32_t c = z3d_cos_q16(angle_256);
    int32_t s = z3d_sin_q16(angle_256);
    out->m[0] = c;  out->m[2] = s;
    out->m[8] = -s; out->m[10] = c;
}

void z3d_mat4_rotate_x(struct z3d_mat4 *out, uint8_t angle_256) {
    z3d_mat4_identity(out);
    if (!out) return;
    int32_t c = z3d_cos_q16(angle_256);
    int32_t s = z3d_sin_q16(angle_256);
    out->m[5] = c; out->m[6] = -s;
    out->m[9] = s; out->m[10] = c;
}

void z3d_mat4_perspective(struct z3d_mat4 *out, int32_t focal_q16,
                          int32_t aspect_q16, int32_t znear_q16, int32_t zfar_q16) {
    if (!out) return;
    for (int i = 0; i < 16; ++i) out->m[i] = 0;
    if (aspect_q16 <= 0 || zfar_q16 <= znear_q16)
        return;
    out->m[0] = (int32_t)(((int64_t)focal_q16 << 16) / (int64_t)aspect_q16);
    out->m[5] = focal_q16;
    int64_t range = (int64_t)(zfar_q16 - znear_q16);
    out->m[10] = (int32_t)(((int64_t)zfar_q16 << 16) / range);
    out->m[11] = (int32_t)(-(((int64_t)zfar_q16 * (int64_t)znear_q16) / range));
    out->m[14] = Z3D_ONE; /* +Z forward LH clip w = +z */
}

struct z3d_vec4 z3d_mat4_mul_vec3(const struct z3d_mat4 *m, struct z3d_vec3 v) {
    struct z3d_vec4 o = { 0, 0, 0, Z3D_ONE };
    if (!m) return o;
    o.x = q16_mul(m->m[0], v.x) + q16_mul(m->m[1], v.y) + q16_mul(m->m[2], v.z) + m->m[3];
    o.y = q16_mul(m->m[4], v.x) + q16_mul(m->m[5], v.y) + q16_mul(m->m[6], v.z) + m->m[7];
    o.z = q16_mul(m->m[8], v.x) + q16_mul(m->m[9], v.y) + q16_mul(m->m[10], v.z) + m->m[11];
    o.w = q16_mul(m->m[12], v.x) + q16_mul(m->m[13], v.y) + q16_mul(m->m[14], v.z) + m->m[15];
    return o;
}

void z3d_clear(struct z3d_fb *fb, uint32_t xrgb) {
    if (!fb || !fb->color) return;
    for (uint32_t y = 0; y < fb->height; ++y) {
        uint32_t *row = fb->color + (uint64_t)y * fb->stride_px;
        for (uint32_t x = 0; x < fb->width; ++x)
            row[x] = xrgb;
        if (fb->zbuf) {
            uint16_t *zrow = fb->zbuf + (uint64_t)y * fb->width;
            for (uint32_t x = 0; x < fb->width; ++x)
                zrow[x] = 0xFFFFU;
        }
    }
}

static inline int32_t edge_fn(int32_t ax, int32_t ay, int32_t bx, int32_t by,
                              int32_t px, int32_t py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static inline uint32_t z3d_shade_color(uint32_t xrgb, uint32_t light_q8) {
    if (light_q8 > 256U) light_q8 = 256U;
    uint32_t r = (((xrgb >> 16) & 0xFFU) * light_q8) >> 8;
    uint32_t g = (((xrgb >> 8) & 0xFFU) * light_q8) >> 8;
    uint32_t b = ((xrgb & 0xFFU) * light_q8) >> 8;
    return (r << 16) | (g << 8) | b;
}

void z3d_draw_tri(struct z3d_fb *fb,
                  int32_t x0, int32_t y0, uint16_t z0,
                  int32_t x1, int32_t y1, uint16_t z1,
                  int32_t x2, int32_t y2, uint16_t z2,
                  uint32_t xrgb, struct z3d_stats *st) {
    if (!fb || !fb->color || !fb->width || !fb->height)
        return;

    int32_t area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (area == 0)
        return;
    /* Normalize winding so positive edge values lie inside. */
    if (area < 0) {
        int32_t tx = x1; x1 = x2; x2 = tx;
        int32_t ty = y1; y1 = y2; y2 = ty;
        uint16_t tz = z1; z1 = z2; z2 = tz;
        area = -area;
    }

    int32_t minx = x0; if (x1 < minx) minx = x1; if (x2 < minx) minx = x2;
    int32_t maxx = x0; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    int32_t miny = y0; if (y1 < miny) miny = y1; if (y2 < miny) miny = y2;
    int32_t maxy = y0; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;

    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= (int32_t)fb->width) maxx = (int32_t)fb->width - 1;
    if (maxy >= (int32_t)fb->height) maxy = (int32_t)fb->height - 1;
    if (minx > maxx || miny > maxy)
        return;

    /* Incremental edge steppers — ZERO per-pixel multiplies in inner loop! */
    int32_t a01 = y0 - y1, b01 = x1 - x0;
    int32_t a12 = y1 - y2, b12 = x2 - x1;
    int32_t a20 = y2 - y0, b20 = x0 - x2;

    int32_t w0_row = edge_fn(x1, y1, x2, y2, minx, miny);
    int32_t w1_row = edge_fn(x2, y2, x0, y0, minx, miny);
    int32_t w2_row = edge_fn(x0, y0, x1, y1, minx, miny);

    /* Flat depth fast-path or reciprocal Q16 barycentric depth (1 idiv/tri). */
    uint32_t avg_z = ((uint32_t)z0 + (uint32_t)z1 + (uint32_t)z2) / 3U;
    int flat_z = (z0 == z1 && z1 == z2);
    int64_t inv_area = flat_z ? 0 : (((int64_t)1 << 24) / (int64_t)area);
    uint32_t shaded = 0U, zrej = 0U;

    for (int32_t y = miny; y <= maxy; ++y) {
        int32_t w0 = w0_row, w1 = w1_row, w2 = w2_row;
        uint32_t *crow = fb->color + (uint64_t)y * fb->stride_px;
        uint16_t *zrow = fb->zbuf ? (fb->zbuf + (uint64_t)y * fb->width) : 0;
        int entered = 0;

        for (int32_t x = minx; x <= maxx; ++x) {
            if ((w0 | w1 | w2) >= 0) {
                entered = 1;
                if (zrow) {
                    uint16_t z;
                    if (flat_z) {
                        z = z0;
                    } else {
                        int64_t num = (int64_t)w0 * (int64_t)z0 +
                                      (int64_t)w1 * (int64_t)z1 +
                                      (int64_t)w2 * (int64_t)z2;
                        int64_t zv = (num * inv_area) >> 24;
                        if (zv < 0) zv = 0;
                        else if (zv > 65535) zv = 65535;
                        z = (uint16_t)zv;
                    }
                    if (z < zrow[x]) {
                        zrow[x] = z;
                        crow[x] = xrgb;
                        shaded++;
                    } else {
                        zrej++;
                    }
                } else {
                    crow[x] = xrgb;
                    shaded++;
                }
            } else if (entered) {
                break; /* convex triangle: exiting span ends this row! */
            }
            w0 += a12;
            w1 += a20;
            w2 += a01;
        }
        w0_row += b12;
        w1_row += b20;
        w2_row += b01;
    }
    (void)avg_z;
    if (st) {
        st->tris_drawn++;
        st->pixels_shaded += shaded;
        st->pixels_z_rejected += zrej;
    }
}

static uint32_t z3d_isqrt_u64(uint64_t n) {
    if (n == 0ULL) return 0U;
    uint64_t x = n;
    uint64_t y = (x + 1ULL) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return (uint32_t)x;
}

void z3d_draw_mesh(struct z3d_fb *fb, const struct z3d_mesh *mesh,
                   const struct z3d_mat4 *mvp, struct z3d_vec3 light_dir,
                   uint16_t ambient_q8, uint8_t cull_back,
                   struct z3d_stats *st) {
    if (!fb || !mesh || !mesh->verts || !mesh->indices || !mvp)
        return;

    int32_t hw = (int32_t)(fb->width >> 1);
    int32_t hh = (int32_t)(fb->height >> 1);

    /* Normalize light direction once per mesh (Q16). */
    uint64_t l2 = (uint64_t)((int64_t)light_dir.x * light_dir.x +
                             (int64_t)light_dir.y * light_dir.y +
                             (int64_t)light_dir.z * light_dir.z);
    int32_t llen = (int32_t)z3d_isqrt_u64(l2);
    int32_t lx = 0, ly = 0, lz = -Z3D_ONE;
    if (llen > 0) {
        lx = (int32_t)(((int64_t)light_dir.x << 16) / llen);
        ly = (int32_t)(((int64_t)light_dir.y << 16) / llen);
        lz = (int32_t)(((int64_t)light_dir.z << 16) / llen);
    }

    for (uint32_t t = 0; t < mesh->tri_count; ++t) {
        uint16_t i0 = mesh->indices[t * 3U];
        uint16_t i1 = mesh->indices[t * 3U + 1U];
        uint16_t i2 = mesh->indices[t * 3U + 2U];
        if (i0 >= mesh->vert_count || i1 >= mesh->vert_count || i2 >= mesh->vert_count)
            continue;
        if (st) st->tris_submitted++;

        struct z3d_vec4 p0 = z3d_mat4_mul_vec3(mvp, mesh->verts[i0]);
        struct z3d_vec4 p1 = z3d_mat4_mul_vec3(mvp, mesh->verts[i1]);
        struct z3d_vec4 p2 = z3d_mat4_mul_vec3(mvp, mesh->verts[i2]);
        if (p0.w <= 1024 || p1.w <= 1024 || p2.w <= 1024) {
            if (st) st->tris_culled++;
            continue; /* behind near plane */
        }

        /* Perspective divide -> screen space. */
        int32_t sx0 = hw + (int32_t)(((int64_t)p0.x * hw) / p0.w);
        int32_t sy0 = hh - (int32_t)(((int64_t)p0.y * hh) / p0.w);
        int32_t sx1 = hw + (int32_t)(((int64_t)p1.x * hw) / p1.w);
        int32_t sy1 = hh - (int32_t)(((int64_t)p1.y * hh) / p1.w);
        int32_t sx2 = hw + (int32_t)(((int64_t)p2.x * hw) / p2.w);
        int32_t sy2 = hh - (int32_t)(((int64_t)p2.y * hh) / p2.w);

        /* Screen-space backface cull (cuts ~50% fill cost on closed meshes!). */
        if (cull_back && edge_fn(sx0, sy0, sx1, sy1, sx2, sy2) >= 0) {
            if (st) st->tris_culled++;
            continue;
        }

        int32_t dz0 = (int32_t)(((int64_t)p0.z * 65535LL) / p0.w);
        int32_t dz1 = (int32_t)(((int64_t)p1.z * 65535LL) / p1.w);
        int32_t dz2 = (int32_t)(((int64_t)p2.z * 65535LL) / p2.w);
        if (dz0 < 0) dz0 = 0; else if (dz0 > 65535) dz0 = 65535;
        if (dz1 < 0) dz1 = 0; else if (dz1 > 65535) dz1 = 65535;
        if (dz2 < 0) dz2 = 0; else if (dz2 > 65535) dz2 = 65535;

        /* True view-space face normal (p.w == view_z, un-warped by perspective!). */
        int64_t ux = (int64_t)(p1.x - p0.x), uy = (int64_t)(p1.y - p0.y), uz = (int64_t)(p1.w - p0.w);
        int64_t vx = (int64_t)(p2.x - p0.x), vy = (int64_t)(p2.y - p0.y), vz = (int64_t)(p2.w - p0.w);
        int64_t nx = (uy * vz - uz * vy) >> 16;
        int64_t ny = (uz * vx - ux * vz) >> 16;
        int64_t nz = (ux * vy - uy * vx) >> 16;
        uint32_t nlen = z3d_isqrt_u64((uint64_t)(nx * nx + ny * ny + nz * nz));
        uint32_t light_q8 = ambient_q8;
        if (nlen > 0U) {
            int64_t dot = (nx * lx + ny * ly + nz * lz) / (int64_t)nlen;
            if (dot < 0) dot = -dot;
            uint32_t diff_q8 = (uint32_t)((dot * (256 - ambient_q8)) >> 16);
            light_q8 += diff_q8;
        }

        uint32_t base = mesh->tri_colors ? mesh->tri_colors[t] : mesh->base_color;
        z3d_draw_tri(fb, sx0, sy0, (uint16_t)dz0,
                     sx1, sy1, (uint16_t)dz1,
                     sx2, sy2, (uint16_t)dz2,
                     z3d_shade_color(base, light_q8), st);
    }
}

/* Built-in unit cube (6 colorful faces = 12 triangles). */
static const struct z3d_vec3 z3d_cube_verts[8] = {
    { -Z3D_ONE, -Z3D_ONE, -Z3D_ONE },
    {  Z3D_ONE, -Z3D_ONE, -Z3D_ONE },
    {  Z3D_ONE,  Z3D_ONE, -Z3D_ONE },
    { -Z3D_ONE,  Z3D_ONE, -Z3D_ONE },
    { -Z3D_ONE, -Z3D_ONE,  Z3D_ONE },
    {  Z3D_ONE, -Z3D_ONE,  Z3D_ONE },
    {  Z3D_ONE,  Z3D_ONE,  Z3D_ONE },
    { -Z3D_ONE,  Z3D_ONE,  Z3D_ONE },
};

static const uint16_t z3d_cube_idx[36] = {
    0, 2, 1,  0, 3, 2, /* front  */
    5, 7, 4,  5, 6, 7, /* back   */
    4, 3, 0,  4, 7, 3, /* left   */
    1, 6, 5,  1, 2, 6, /* right  */
    3, 6, 2,  3, 7, 6, /* top    */
    4, 1, 5,  4, 0, 1  /* bottom */
};

static const uint32_t z3d_cube_cols[12] = {
    0x5EF5C4U, 0x5EF5C4U, /* mint  */
    0x4AE6F6U, 0x4AE6F6U, /* cyan  */
    0x3CC0F8U, 0x3CC0F8U, /* sky   */
    0xF8B84EU, 0xF8B84EU, /* amber */
    0xF26860U, 0xF26860U, /* coral */
    0x76FBB8U, 0x76FBB8U  /* aqua  */
};

static const struct z3d_mesh z3d_cube_mesh_obj = {
    z3d_cube_verts, 8U, z3d_cube_idx, 12U, z3d_cube_cols, 0x5EF5C4U
};

const struct z3d_mesh *z3d_unit_cube_mesh(void) {
    return &z3d_cube_mesh_obj;
}

static inline uint32_t z3d_shade_spec(uint32_t xrgb, uint32_t light_q8,
                                      uint8_t spec_add) {
    if (light_q8 > 256U) light_q8 = 256U;
    uint32_t r = (((xrgb >> 16) & 0xFFU) * light_q8) >> 8;
    uint32_t g = (((xrgb >> 8) & 0xFFU) * light_q8) >> 8;
    uint32_t b = ((xrgb & 0xFFU) * light_q8) >> 8;
    r += spec_add; if (r > 255U) r = 255U;
    g += spec_add; if (g > 255U) g = 255U;
    b += spec_add; if (b > 255U) b = 255U;
    return (r << 16) | (g << 8) | b;
}

void z3d_draw_line(struct z3d_fb *fb, int32_t x0, int32_t y0,
                   int32_t x1, int32_t y1, uint32_t xrgb) {
    if (!fb || !fb->color || !fb->width || !fb->height)
        return;
    int32_t dx = x1 - x0; if (dx < 0) dx = -dx;
    int32_t dy = y1 - y0; if (dy < 0) dy = -dy;
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx - dy;
    int32_t max_steps = (int32_t)(fb->width + fb->height + 64U);

    for (int32_t step = 0; step < max_steps; ++step) {
        if ((uint32_t)x0 < fb->width && (uint32_t)y0 < fb->height)
            fb->color[(uint64_t)y0 * fb->stride_px + (uint32_t)x0] = xrgb;
        if (x0 == x1 && y0 == y1)
            break;
        int32_t e2 = err << 1;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

void z3d_draw_tri_uv(struct z3d_fb *fb, const struct z3d_tex *tex,
                     int32_t x0, int32_t y0, uint16_t z0, struct z3d_uv uv0,
                     int32_t x1, int32_t y1, uint16_t z1, struct z3d_uv uv1,
                     int32_t x2, int32_t y2, uint16_t z2, struct z3d_uv uv2,
                     uint16_t light_q8, uint8_t spec_add,
                     struct z3d_stats *st) {
    if (!fb || !fb->color || !tex || !tex->pixels || !tex->width || !tex->height)
        return;

    int32_t area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (area == 0)
        return;
    if (area < 0) {
        int32_t tx = x1; x1 = x2; x2 = tx;
        int32_t ty = y1; y1 = y2; y2 = ty;
        uint16_t tz = z1; z1 = z2; z2 = tz;
        struct z3d_uv tu = uv1; uv1 = uv2; uv2 = tu;
        area = -area;
    }

    int32_t minx = x0; if (x1 < minx) minx = x1; if (x2 < minx) minx = x2;
    int32_t maxx = x0; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    int32_t miny = y0; if (y1 < miny) miny = y1; if (y2 < miny) miny = y2;
    int32_t maxy = y0; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= (int32_t)fb->width) maxx = (int32_t)fb->width - 1;
    if (maxy >= (int32_t)fb->height) maxy = (int32_t)fb->height - 1;
    if (minx > maxx || miny > maxy)
        return;

    int32_t a01 = y0 - y1, b01 = x1 - x0;
    int32_t a12 = y1 - y2, b12 = x2 - x1;
    int32_t a20 = y2 - y0, b20 = x0 - x2;
    int32_t w0_row = edge_fn(x1, y1, x2, y2, minx, miny);
    int32_t w1_row = edge_fn(x2, y2, x0, y0, minx, miny);
    int32_t w2_row = edge_fn(x0, y0, x1, y1, minx, miny);
    int64_t inv_area = ((int64_t)1 << 24) / (int64_t)area;
    uint32_t shaded = 0U, zrej = 0U;

    for (int32_t y = miny; y <= maxy; ++y) {
        int32_t w0 = w0_row, w1 = w1_row, w2 = w2_row;
        uint32_t *crow = fb->color + (uint64_t)y * fb->stride_px;
        uint16_t *zrow = fb->zbuf ? (fb->zbuf + (uint64_t)y * fb->width) : 0;
        int entered = 0;
        for (int32_t x = minx; x <= maxx; ++x) {
            if ((w0 | w1 | w2) >= 0) {
                entered = 1;
                int64_t zv = (((int64_t)w0 * z0 + (int64_t)w1 * z1 + (int64_t)w2 * z2) * inv_area) >> 24;
                if (zv < 0) zv = 0; else if (zv > 65535) zv = 65535;
                if (!zrow || (uint16_t)zv < zrow[x]) {
                    if (zrow) zrow[x] = (uint16_t)zv;
                    int64_t u_q8 = (((int64_t)w0 * uv0.u + (int64_t)w1 * uv1.u + (int64_t)w2 * uv2.u) * inv_area) >> 24;
                    int64_t v_q8 = (((int64_t)w0 * uv0.v + (int64_t)w1 * uv1.v + (int64_t)w2 * uv2.v) * inv_area) >> 24;
                    uint32_t tx = ((uint32_t)((u_q8 * (int64_t)tex->width) >> 8)) & tex->mask_x;
                    uint32_t ty = ((uint32_t)((v_q8 * (int64_t)tex->height) >> 8)) & tex->mask_y;
                    uint32_t texel = tex->pixels[ty * tex->width + tx];
                    crow[x] = z3d_shade_spec(texel, light_q8, spec_add);
                    shaded++;
                } else {
                    zrej++;
                }
            } else if (entered) {
                break;
            }
            w0 += a12; w1 += a20; w2 += a01;
        }
        w0_row += b12; w1_row += b20; w2_row += b01;
    }
    if (st) {
        st->tris_drawn++;
        st->pixels_shaded += shaded;
        st->pixels_z_rejected += zrej;
    }
}

void z3d_draw_mesh_textured(struct z3d_fb *fb, const struct z3d_mesh *mesh,
                            const struct z3d_tex *tex,
                            const struct z3d_mat4 *mvp,
                            struct z3d_vec3 light_dir, uint16_t ambient_q8,
                            uint8_t spec_strength, uint8_t cull_back,
                            uint32_t wire_xrgb, struct z3d_stats *st) {
    if (!fb || !mesh || !mesh->verts || !mesh->indices || !mvp)
        return;

    int32_t hw = (int32_t)(fb->width >> 1);
    int32_t hh = (int32_t)(fb->height >> 1);
    uint64_t l2 = (uint64_t)((int64_t)light_dir.x * light_dir.x +
                             (int64_t)light_dir.y * light_dir.y +
                             (int64_t)light_dir.z * light_dir.z);
    int32_t llen = (int32_t)z3d_isqrt_u64(l2);
    int32_t lx = 0, ly = 0, lz = Z3D_ONE;
    if (llen > 0) {
        lx = (int32_t)(((int64_t)light_dir.x << 16) / llen);
        ly = (int32_t)(((int64_t)light_dir.y << 16) / llen);
        lz = (int32_t)(((int64_t)light_dir.z << 16) / llen);
    }
    /* Half-vector (light + view(0,0,1)) for fast Blinn-Phong specular sheen! */
    int64_t hx = lx, hy = ly, hz = lz + Z3D_ONE;
    int32_t hlen = (int32_t)z3d_isqrt_u64((uint64_t)(hx * hx + hy * hy + hz * hz));
    if (hlen > 0) {
        hx = (hx << 16) / hlen;
        hy = (hy << 16) / hlen;
        hz = (hz << 16) / hlen;
    }

    for (uint32_t t = 0; t < mesh->tri_count; ++t) {
        uint16_t i0 = mesh->indices[t * 3U];
        uint16_t i1 = mesh->indices[t * 3U + 1U];
        uint16_t i2 = mesh->indices[t * 3U + 2U];
        if (i0 >= mesh->vert_count || i1 >= mesh->vert_count || i2 >= mesh->vert_count)
            continue;
        if (st) st->tris_submitted++;

        struct z3d_vec4 p0 = z3d_mat4_mul_vec3(mvp, mesh->verts[i0]);
        struct z3d_vec4 p1 = z3d_mat4_mul_vec3(mvp, mesh->verts[i1]);
        struct z3d_vec4 p2 = z3d_mat4_mul_vec3(mvp, mesh->verts[i2]);
        if (p0.w <= 1024 || p1.w <= 1024 || p2.w <= 1024) {
            if (st) st->tris_culled++;
            continue;
        }
        int32_t sx0 = hw + (int32_t)(((int64_t)p0.x * hw) / p0.w);
        int32_t sy0 = hh - (int32_t)(((int64_t)p0.y * hh) / p0.w);
        int32_t sx1 = hw + (int32_t)(((int64_t)p1.x * hw) / p1.w);
        int32_t sy1 = hh - (int32_t)(((int64_t)p1.y * hh) / p1.w);
        int32_t sx2 = hw + (int32_t)(((int64_t)p2.x * hw) / p2.w);
        int32_t sy2 = hh - (int32_t)(((int64_t)p2.y * hh) / p2.w);
        if (cull_back && edge_fn(sx0, sy0, sx1, sy1, sx2, sy2) >= 0) {
            if (st) st->tris_culled++;
            continue;
        }
        int32_t dz0 = (int32_t)(((int64_t)p0.z * 65535LL) / p0.w);
        int32_t dz1 = (int32_t)(((int64_t)p1.z * 65535LL) / p1.w);
        int32_t dz2 = (int32_t)(((int64_t)p2.z * 65535LL) / p2.w);
        if (dz0 < 0) dz0 = 0; else if (dz0 > 65535) dz0 = 65535;
        if (dz1 < 0) dz1 = 0; else if (dz1 > 65535) dz1 = 65535;
        if (dz2 < 0) dz2 = 0; else if (dz2 > 65535) dz2 = 65535;

        int64_t ux = (int64_t)(p1.x - p0.x), uy = (int64_t)(p1.y - p0.y), uz = (int64_t)(p1.w - p0.w);
        int64_t vx = (int64_t)(p2.x - p0.x), vy = (int64_t)(p2.y - p0.y), vz = (int64_t)(p2.w - p0.w);
        int64_t nx = (uy * vz - uz * vy) >> 16;
        int64_t ny = (uz * vx - ux * vz) >> 16;
        int64_t nz = (ux * vy - uy * vx) >> 16;
        uint32_t nlen = z3d_isqrt_u64((uint64_t)(nx * nx + ny * ny + nz * nz));
        uint32_t light_q8 = ambient_q8;
        uint8_t spec = 0U;
        if (nlen > 0U) {
            int64_t dot = (nx * lx + ny * ly + nz * lz) / (int64_t)nlen;
            if (dot < 0) dot = -dot;
            light_q8 += (uint32_t)((dot * (256 - ambient_q8)) >> 16);
            if (spec_strength > 0U) {
                int64_t ndh = (nx * hx + ny * hy + nz * hz) / (int64_t)nlen;
                if (ndh < 0) ndh = -ndh;
                int64_t s2 = (ndh * ndh) >> 16;
                int64_t s4 = (s2 * s2) >> 16;
                int64_t s8 = (s4 * s4) >> 16;
                uint32_t sp = (uint32_t)((s8 * spec_strength) >> 16);
                spec = (sp > 255U) ? 255U : (uint8_t)sp;
            }
        }

        if (tex && tex->pixels) {
            /* Match z3d_cube_idx winding: even=(BL,TR,BR), odd=(BL,TL,TR). */
            struct z3d_uv u0 = { 0, 255 };
            struct z3d_uv u1 = (t & 1U) ? (struct z3d_uv){ 0, 0 } : (struct z3d_uv){ 255, 0 };
            struct z3d_uv u2 = (t & 1U) ? (struct z3d_uv){ 255, 0 } : (struct z3d_uv){ 255, 255 };
            z3d_draw_tri_uv(fb, tex, sx0, sy0, (uint16_t)dz0, u0,
                            sx1, sy1, (uint16_t)dz1, u1,
                            sx2, sy2, (uint16_t)dz2, u2,
                            (uint16_t)(light_q8 > 256U ? 256U : light_q8), spec, st);
        } else {
            uint32_t base = mesh->tri_colors ? mesh->tri_colors[t] : mesh->base_color;
            z3d_draw_tri(fb, sx0, sy0, (uint16_t)dz0,
                         sx1, sy1, (uint16_t)dz1,
                         sx2, sy2, (uint16_t)dz2,
                         z3d_shade_spec(base, light_q8, spec), st);
        }
        if (wire_xrgb) {
            z3d_draw_line(fb, sx0, sy0, sx1, sy1, wire_xrgb);
            z3d_draw_line(fb, sx1, sy1, sx2, sy2, wire_xrgb);
            z3d_draw_line(fb, sx2, sy2, sx0, sy0, wire_xrgb);
        }
    }
}

/* --- Stateless D3D10-style command buffer --- */

void z3d_cmd_reset(struct z3d_cmd_buf *cb) {
    if (cb) cb->count = 0U;
}

int z3d_cmd_clear(struct z3d_cmd_buf *cb, uint32_t xrgb) {
    if (!cb || cb->count >= Z3D_CMD_CAP) return -1;
    struct z3d_cmd *c = &cb->cmds[cb->count++];
    c->op = Z3D_CMD_CLEAR;
    c->color = xrgb;
    return 0;
}

int z3d_cmd_set_light(struct z3d_cmd_buf *cb, struct z3d_vec3 dir, uint16_t ambient_q8) {
    if (!cb || cb->count >= Z3D_CMD_CAP) return -1;
    struct z3d_cmd *c = &cb->cmds[cb->count++];
    c->op = Z3D_CMD_SET_LIGHT;
    c->light_dir = dir;
    c->ambient_q8 = (ambient_q8 > 256U) ? 256U : ambient_q8;
    return 0;
}

int z3d_cmd_set_mvp(struct z3d_cmd_buf *cb, const struct z3d_mat4 *mvp) {
    if (!cb || !mvp || cb->count >= Z3D_CMD_CAP) return -1;
    struct z3d_cmd *c = &cb->cmds[cb->count++];
    c->op = Z3D_CMD_SET_MVP;
    c->mvp = *mvp;
    return 0;
}

int z3d_cmd_draw_mesh(struct z3d_cmd_buf *cb, const struct z3d_mesh *mesh, uint8_t cull_back) {
    if (!cb || !mesh || cb->count >= Z3D_CMD_CAP) return -1;
    struct z3d_cmd *c = &cb->cmds[cb->count++];
    c->op = Z3D_CMD_DRAW_MESH;
    c->mesh = mesh;
    c->cull_back = cull_back;
    return 0;
}

int z3d_cmd_execute(const struct z3d_cmd_buf *cb, struct z3d_fb *fb, struct z3d_stats *st) {
    if (!cb || !fb) return -1;
    struct z3d_mat4 mvp;
    z3d_mat4_identity(&mvp);
    struct z3d_vec3 light = { -Z3D_ONE / 2, Z3D_ONE, -Z3D_ONE };
    uint16_t amb = 76U;

    for (uint32_t i = 0; i < cb->count; ++i) {
        const struct z3d_cmd *c = &cb->cmds[i];
        switch (c->op) {
        case Z3D_CMD_CLEAR:
            z3d_clear(fb, c->color);
            break;
        case Z3D_CMD_SET_LIGHT:
            light = c->light_dir;
            amb = c->ambient_q8;
            break;
        case Z3D_CMD_SET_MVP:
            mvp = c->mvp;
            break;
        case Z3D_CMD_DRAW_MESH:
            z3d_draw_mesh(fb, c->mesh, &mvp, light, amb, c->cull_back, st);
            break;
        default:
            return -1;
        }
        if (st) st->cmds_executed++;
    }
    return 0;
}

/* --- Intel Ironlake Gen5 (8086:0046) 3DPRIMITIVE hardware packet encoder --- */
/* Intel G45/Ironlake PRM Vol 2: 3DPRIMITIVE = opcode 0x7B000000 (6 dwords). */
int z3d_ilk_encode_3dprimitive(uint32_t topology, uint32_t vert_count,
                               uint32_t start_vert, uint32_t inst_count,
                               uint32_t out[6]) {
    if (!out || vert_count == 0U || inst_count == 0U || topology > 0x1FU)
        return -1;
    out[0] = 0x7B000004U | ((topology & 0x1FU) << 10); /* len = 6-2 = 4 */
    out[1] = vert_count;
    out[2] = start_vert;
    out[3] = inst_count;
    out[4] = 0U; /* start instance location */
    out[5] = 0U; /* base vertex location */
    return 0;
}

int z3d_ilk_encode_batch_start(uint32_t batch_gtt, uint32_t out[2]) {
    if (!out || (batch_gtt & 0x3FU) != 0U) /* 64-byte aligned GTT address */
        return -1;
    out[0] = 0x18800000U; /* MI_BATCH_BUFFER_START (non-secure, GGTT) */
    out[1] = batch_gtt & 0xFFFFFFFCU;
    return 0;
}

int z3d_ilk_build_rcs_batch(uint32_t state_base_gtt, uint32_t vb_gtt,
                            uint32_t vb_pitch, uint32_t vb_bytes,
                            uint32_t topology, uint32_t vert_count,
                            uint32_t *out_dw, uint32_t out_cap) {
    /* Total size: 1 (PIPELINE_SELECT) + 8 (STATE_BASE_ADDR) +
     *             5 (3DSTATE_VERTEX_BUFFERS) + 6 (3DPRIMITIVE) +
     *             1 (MI_FLUSH) + 1 (MI_BATCH_BUFFER_END) = 22 dwords. */
    if (!out_dw || out_cap < 22U || vert_count == 0U || vb_bytes == 0U)
        return -1;
    if ((state_base_gtt & 0xFFFU) != 0U || (vb_gtt & 0x3U) != 0U)
        return -1; /* Gen5 alignment rules */

    uint32_t n = 0U;
    /* 1. PIPELINE_SELECT -> 3D pipeline (Gen5 opcode 0x69040000 | 0x01). */
    out_dw[n++] = 0x69040001U;

    /* 2. STATE_BASE_ADDRESS (8 dwords, Gen5 PRM Vol 2 1.1.3). */
    out_dw[n++] = 0x61010006U;
    out_dw[n++] = state_base_gtt | 1U; /* General state base + modify enable */
    out_dw[n++] = state_base_gtt | 1U; /* Surface state base */
    out_dw[n++] = state_base_gtt | 1U; /* Indirect object base */
    out_dw[n++] = state_base_gtt | 1U; /* Instruction base */
    out_dw[n++] = 0x00000001U;         /* General state upper bound */
    out_dw[n++] = 0x00000001U;         /* Indirect object upper bound */
    out_dw[n++] = 0x00000001U;         /* Instruction access upper bound */

    /* 3. 3DSTATE_VERTEX_BUFFERS (1 buffer = 5 dwords). */
    out_dw[n++] = 0x78080003U;
    out_dw[n++] = (vb_pitch & 0x07FFU); /* Buffer 0, vertex data, pitch */
    out_dw[n++] = vb_gtt;
    out_dw[n++] = vb_gtt + vb_bytes - 1U; /* max index / end addr */
    out_dw[n++] = 0U;                     /* instance data step rate */

    /* 4. 3DPRIMITIVE (6 dwords). */
    if (z3d_ilk_encode_3dprimitive(topology, vert_count, 0U, 1U, &out_dw[n]) != 0)
        return -1;
    n += 6U;

    /* 5. MI_FLUSH + MI_BATCH_BUFFER_END. */
    out_dw[n++] = 0x02000000U;
    out_dw[n++] = z3d_ilk_mi_batch_end();
    return (int)n;
}

uint32_t z3d_ilk_mi_batch_end(void) {
    return 0x05000000U;
}
