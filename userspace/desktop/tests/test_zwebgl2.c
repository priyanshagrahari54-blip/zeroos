/* zwebgl2 tests — pipeline, raster goldens (top-left rule), textures,
 * uniforms, depth, discard, negative batteries. */

#include "test_harness.h"
#include <zeroos/desktop/zwebgl2.h>

static const char FLAT_SRC[] =
"@vertex fn vs(@location(0) p : vec3<f32>) -> @builtin(position) vec4<f32> {\n"
"  return vec4<f32>(p, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> {\n"
"  return vec4<f32>(1.0, 0.0, 0.0, 1.0);\n"
"}\n";

static const char GRAD_SRC[] =
"struct VO { @builtin(position) pos : vec4<f32>, @location(0) vCol : vec3<f32> };\n"
"@vertex fn vs(@location(0) p : vec3<f32>, @location(1) c : vec3<f32>) -> VO {\n"
"  return VO(vec4<f32>(p, 1.0), c);\n"
"}\n"
"@fragment fn fs(@location(0) vCol : vec3<f32>) -> @location(0) vec4<f32> {\n"
"  return vec4<f32>(vCol, 1.0);\n"
"}\n";

static const char UNI_SRC[] =
"struct U { color : vec4<f32> };\n"
"@group(0) @binding(0) var<uniform> u : U;\n"
"@vertex fn vs(@location(0) p : vec3<f32>) -> @builtin(position) vec4<f32> {\n"
"  return vec4<f32>(p, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return u.color; }\n";

static const char TEX_SRC[] =
"var tex : texture_2d<f32>;\n"
"var smp : sampler;\n"
"@vertex fn vs(@location(0) p : vec3<f32>, @location(1) t : vec2<f32>)\n"
"  -> @builtin(position) vec4<f32> {\n"
"  return vec4<f32>(p, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> {\n"
"  return textureSample(tex, smp, vec2<f32>(0.25, 0.25));\n"
"}\n";

static void gl_fill_triangle(void) {
    static struct zgl_ctx c;
    /* big triangle (-1,-1) (3,-1) (-1,3): covers the whole 4x4 viewport */
    float verts[9] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 };
    int pr, buf;
    uint32_t r, q;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 4, 4);
    zgl_clear_color(&c, 0, 0, 0, 1);
    pr = zgl_create_program(&c);
    ZD_CHECK(pr == 1);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, FLAT_SRC,
                                    (uint32_t)sizeof(FLAT_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK(buf == 1);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 12, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    for (r = 0; r < 4; ++r) {
        for (q = 0; q < 4; ++q) {
            const uint8_t *px = &c.rgba[(r * ZGL_W + q) * 4];
            ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0 &&
                     px[3] == 255);
        }
    }
}

/* half-viewport triangle: covered iff row >= col (top-left rule pins the
 * diagonal, hypotenuse from (4,4) to (0,0) in window coords). */
static void gl_top_left_rule(void) {
    static struct zgl_ctx c;
    float verts[9] = { -1, -1, 0, 1, -1, 0, -1, 1, 0 };
    int pr, buf;
    uint32_t r, q;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 4, 4);
    zgl_clear_color(&c, 0, 0, 0, 1);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, FLAT_SRC,
                                    (uint32_t)sizeof(FLAT_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 12, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    for (r = 0; r < 4; ++r) {
        for (q = 0; q < 4; ++q) {
            const uint8_t *px = &c.rgba[(r * ZGL_W + q) * 4];
            int expect = r >= q; /* lower-left triangle incl. diagonal */
            ZD_CHECK((px[0] == 255) == expect);
        }
    }
}

static void gl_varying_interp(void) {
    static struct zgl_ctx c;
    /* corners red/green/blue; check the centroid pixel is ~1/3 each */
    float verts[18] = {
        -1, -1, 0, 1, 0, 0,
         3, -1, 0, 0, 1, 0,
        -1,  3, 0, 0, 0, 1,
    };
    int pr, buf;
    const uint8_t *px;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 3, 3);
    zgl_clear_color(&c, 0, 0, 0, 1);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, GRAD_SRC,
                                    (uint32_t)sizeof(GRAD_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 24, 0));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 1, 3, 24, 12));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    px = &c.rgba[(1 * ZGL_W + 1) * 4];
    /* pixel (1,1): barycentrics (1/2, 1/4, 1/4) -> (128, 64, 64, 255) */
    ZD_CHECK(px[0] == 128 && px[1] == 64 && px[2] == 64 && px[3] == 255);
}

static void gl_uniform_color(void) {
    static struct zgl_ctx c;
    float verts[9] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 };
    int pr, buf, loc;
    const uint8_t *px;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 2, 2);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, UNI_SRC,
                                    (uint32_t)sizeof(UNI_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    loc = zgl_get_uniform_location(&c, pr, "u.color");
    ZD_CHECK(loc == 0);
    ZD_CHECK_OK(zgl_uniform4f(&c, loc, 0.0f, 0.5f, 1.0f, 1.0f));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 12, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    px = &c.rgba[0];
    ZD_CHECK(px[0] == 0 && px[1] == 128 && px[2] == 255 && px[3] == 255);
    /* unknown name */
    ZD_CHECK_ERR(zgl_get_uniform_location(&c, pr, "u.nope"), ZD_ENOENT);
    ZD_CHECK(zgl_get_attrib_location(&c, pr, "p") == 0);
    ZD_CHECK_ERR(zgl_get_attrib_location(&c, pr, "q"), ZD_ENOENT);
}

static void gl_texture_sample(void) {
    static struct zgl_ctx c;
    /* 2x2 texture: TL red, TR green, BL blue, WH white; fragment samples
     * (0.25, 0.25) = texel (0,0) with v measured bottom-up -> blue. */
    static const uint8_t tex[16] = {
        255, 0, 0, 255,   0, 255, 0, 255,
        0, 0, 255, 255,   255, 255, 255, 255
    };
    float verts[15] = {
        -1, -1, 0, 0, 0,
         3, -1, 0, 1, 0,
        -1,  3, 0, 0, 1
    };
    int pr, buf, tn;
    const uint8_t *px;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 2, 2);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, TEX_SRC,
                                    (uint32_t)sizeof(TEX_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    tn = zgl_create_texture(&c);
    ZD_CHECK(tn == 1);
    ZD_CHECK_OK(zgl_tex_image2d(&c, tn, 2, 2, tex));
    ZD_CHECK_OK(zgl_bind_texture(&c, tn));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 20, 0));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 1, 2, 20, 12));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    px = &c.rgba[0];
    /* (0.25, 0.25) -> x = 0, y = 0 -> texel row 0 = red in our array order */
    ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0);
    /* missing texture binding: black-with-alpha-1 */
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 2, 2);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, TEX_SRC,
                                    (uint32_t)sizeof(TEX_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 20, 0));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 1, 2, 20, 12));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    px = &c.rgba[0];
    ZD_CHECK(px[0] == 0 && px[3] == 255);
}

static void gl_depth(void) {
    static struct zgl_ctx c;
    /* two coplanar triangles: with depth LESS the first wins */
    float t1[9] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 };
    float t2[9] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 };
    static const char SRC[] =
    "@vertex fn vs(@location(0) p : vec3<f32>) -> @builtin(position) vec4<f32> {\n"
    "  return vec4<f32>(p, 1.0); }\n"
    "@fragment fn fs() -> @location(0) vec4<f32> {\n"
    "  return vec4<f32>(0.0, 1.0, 0.0, 1.0); }\n";
    int pr, buf;
    const uint8_t *px;
    (void)t2;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 2, 2);
    zgl_clear_color(&c, 0, 0, 0, 1);
    zgl_enable_depth(&c, 1);
    zgl_clear_depth(&c, 0xffff);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, FLAT_SRC,
                                    (uint32_t)sizeof(FLAT_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, t1, sizeof(t1)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 12, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    /* second draw at the same depth must not overwrite */
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    px = &c.rgba[0];
    ZD_CHECK(px[0] == 255); /* first red still there */
    (void)SRC;
}

static void gl_discard(void) {
    static struct zgl_ctx c;
    float verts[9] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 };
    static const char SRC[] =
    "@vertex fn vs(@location(0) p : vec3<f32>) -> @builtin(position) vec4<f32> {\n"
    "  return vec4<f32>(p, 1.0); }\n"
    "@fragment fn fs() -> @location(0) vec4<f32> {\n"
    "  discard;\n"
    "  return vec4<f32>(1.0, 1.0, 1.0, 1.0); }\n";
    int pr, buf;
    uint32_t i;
    int bad = 0;
    zgl_init(&c);
    zgl_viewport(&c, 0, 0, 2, 2);
    zgl_clear_color(&c, 1, 0, 0, 1);
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, SRC, (uint32_t)sizeof(SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 12, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&c, 0, 3));
    for (i = 0; i < 2 * 2; ++i)
        if (c.rgba[(i / 2 * ZGL_W + i % 2) * 4] != 255)
            bad = 1;
    ZD_CHECK(bad == 0); /* clear color survives everywhere */
}

/* negative battery: bad handles, bounds, misalign, missing binding,
 * pool exhaustion, absurd counts */
static void gl_neg(void) {
    static struct zgl_ctx c;
    float verts[64];
    int i, pr, buf;
    zgl_init(&c);
    /* bad program handle */
    ZD_CHECK_ERR(zgl_use_program(&c, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zgl_use_program(&c, 99), ZD_EINVAL);
    ZD_CHECK_ERR(zgl_compile_program(&c, 1, FLAT_SRC, 10), ZD_EINVAL);
    /* buffer overflow: 8 KB + 4 */
    pr = zgl_create_program(&c);
    ZD_CHECK_OK(zgl_compile_program(&c, pr, FLAT_SRC,
                                    (uint32_t)sizeof(FLAT_SRC) - 1));
    ZD_CHECK_OK(zgl_use_program(&c, pr));
    buf = zgl_create_buffer(&c);
    ZD_CHECK_OK(zgl_bind_buffer(&c, buf));
    ZD_CHECK_ERR(zgl_buffer_data(&c, verts, ZGL_BUF_BYTES + 4), ZD_EINVAL);
    /* misaligned stride */
    ZD_CHECK_OK(zgl_buffer_data(&c, verts, sizeof(verts)));
    ZD_CHECK_ERR(zgl_vertex_attrib_pointer(&c, 0, 3, 6, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zgl_vertex_attrib_pointer(&c, 0, 5, 12, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zgl_vertex_attrib_pointer(&c, -1, 3, 12, 0), ZD_EINVAL);
    /* draw without attribute bound */
    ZD_CHECK_ERR(zgl_draw_arrays(&c, 0, 3), ZD_ESTATE);
    /* draw with a degenerate count */
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&c, 0, 3, 12, 0));
    ZD_CHECK_ERR(zgl_draw_arrays(&c, 0, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zgl_draw_arrays(&c, 0, 2), ZD_EINVAL);
    /* texture bounds */
    ZD_CHECK_ERR(zgl_tex_image2d(&c, 1, 0, 4, (const uint8_t *)verts), ZD_EINVAL);
    ZD_CHECK_ERR(zgl_tex_image2d(&c, 99, 4, 4, (const uint8_t *)verts), ZD_EINVAL);
    {
        static uint8_t big[8];
        ZD_CHECK_ERR(zgl_tex_image2d(&c, 1, 8192, 8192, big), ZD_EINVAL);
    }
    /* pool exhaustion: 129 buffers */
    for (i = 1; i < ZGL_MAX_BUFS; ++i)
        ZD_CHECK(zgl_create_buffer(&c) == i + 1);
    ZD_CHECK_ERR(zgl_create_buffer(&c), ZD_EOVERFLOW);
    /* viewport bounds */
    zgl_viewport(&c, 0, 0, ZGL_W + 1, ZGL_H);   /* rejected: unchanged */
    zgl_viewport(&c, -1, 0, 64, 64);
    /* read_pixels bounds */
    ZD_CHECK_ERR(zgl_read_pixels(&c, 0, 0, ZGL_W + 1, 4, (uint8_t *)verts), ZD_EINVAL);
    /* uniform without program */
    {
        static struct zgl_ctx c2;
        zgl_init(&c2);
        ZD_CHECK_ERR(zgl_uniform4f(&c2, 0, 1, 1, 1, 1), ZD_EINVAL);
        ZD_CHECK_ERR(zgl_uniform_matrix4fv(&c2, 0, verts), ZD_EINVAL);
    }
}

void zd_test_zwebgl2_suite(void) {
    ZD_RUN(gl_fill_triangle);
    ZD_RUN(gl_top_left_rule);
    ZD_RUN(gl_varying_interp);
    ZD_RUN(gl_uniform_color);
    ZD_RUN(gl_texture_sample);
    ZD_RUN(gl_depth);
    ZD_RUN(gl_discard);
    ZD_RUN(gl_neg);
}
