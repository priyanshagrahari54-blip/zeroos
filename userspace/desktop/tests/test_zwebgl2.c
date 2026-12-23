/* Software raster core (zwebgl2): framebuffer, clear, scissor and triangle fill.
 * The shared-diagonal test is the fill-rule property: two triangles that share
 * an edge cover each pixel exactly once. */

#include <zeroos/desktop/zwebgl2.h>
#include "test_harness.h"

static uint8_t g_fb[8 * 8 * 4];
static struct zwgl2_ctx g_c;

static int px_is(uint32_t x, uint32_t y, const uint8_t rgba[4]) {
    const uint8_t *p = g_fb + ((size_t)y * 8u + x) * 4u;
    return p[0] == rgba[0] && p[1] == rgba[1] && p[2] == rgba[2] && p[3] == rgba[3];
}

static int count_color(const uint8_t rgba[4], uint32_t w, uint32_t h) {
    uint32_t x, y;
    int n = 0;
    for (y = 0; y < h; ++y)
        for (x = 0; x < w; ++x)
            n += px_is(x, y, rgba);
    return n;
}

static void test_init_and_clear(void) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    static const uint8_t red[4] = {255, 0, 0, 255};
    uint8_t small[10];
    ZD_CHECK_ERR(zwgl2_init(&g_c, small, sizeof(small), 4, 4), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 0, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl2_init(&g_c, g_fb, sizeof(g_fb), ZWGL2_MAX_DIM + 1, 1), ZD_EINVAL);
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, red);
    ZD_CHECK(count_color(red, 8, 8) == 64);
    zwgl2_clear(&g_c, black);
    ZD_CHECK(count_color(black, 8, 8) == 64);
}

static void test_shared_diagonal_covers_once(void) {
    /* a 4x4 pixel square (64 sub-pixel units) split along its diagonal */
    static const struct zwgl2_pt a[3] = {{0, 0, 0}, {64, 0, 0}, {64, 64, 0}};
    static const struct zwgl2_pt b[3] = {{0, 0, 0}, {64, 64, 0}, {0, 64, 0}};
    static const struct zwgl2_pt a_rev[3] = {{0, 0, 0}, {64, 64, 0}, {64, 0, 0}};
    static const uint8_t green[4] = {0, 255, 0, 255};
    static const uint8_t black[4] = {0, 0, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    zwgl2_set_color(&g_c, green);
    zwgl2_fill_triangle(&g_c, a);
    zwgl2_fill_triangle(&g_c, b);
    ZD_CHECK(g_c.pixels == 16);
    ZD_CHECK(count_color(green, 8, 8) == 16);
    ZD_CHECK(px_is(0, 0, green) && px_is(3, 3, green) && !px_is(4, 0, green) && !px_is(0, 4, green));
    /* winding does not change the result */
    zwgl2_clear(&g_c, black);
    g_c.pixels = 0;
    zwgl2_fill_triangle(&g_c, a_rev);
    zwgl2_fill_triangle(&g_c, b);
    ZD_CHECK(g_c.pixels == 16 && count_color(green, 8, 8) == 16);
}

static void test_fill_rule_on_edge(void) {
    /* the hypotenuse of (0,0),(32,0),(0,32) runs through the centres of two
     * pixels, (1,0) and (0,1); the rule excludes them, so only (0,0) is drawn */
    static const struct zwgl2_pt t[3] = {{0, 0, 0}, {32, 0, 0}, {0, 32, 0}};
    static const uint8_t white[4] = {255, 255, 255, 255};
    static const uint8_t black[4] = {0, 0, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    zwgl2_set_color(&g_c, white);
    zwgl2_fill_triangle(&g_c, t);
    ZD_CHECK(g_c.pixels == 1 && px_is(0, 0, white) && !px_is(1, 0, white) && !px_is(0, 1, white));
}

static void test_degenerate_and_clipping(void) {
    static const struct zwgl2_pt flat[3] = {{0, 0, 0}, {64, 0, 0}, {128, 0, 0}};
    /* a triangle far outside the buffer on the negative side, and one that
     * covers the whole 4x4 corner while reaching far past it */
    static const struct zwgl2_pt off[3] = {{-100000, -100000, 0}, {-90000, -100000, 0}, {-100000, -90000, 0}};
    /* region x >= -100, y >= -100, x + y <= 200 (pixels): contains all 8x8 centres */
    static const struct zwgl2_pt big[3] = {{-1600, -1600, 0}, {4800, -1600, 0}, {-1600, 4800, 0}};
    static const uint8_t blue[4] = {0, 0, 255, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_set_color(&g_c, blue);
    zwgl2_fill_triangle(&g_c, flat);
    ZD_CHECK(g_c.pixels == 0);
    zwgl2_fill_triangle(&g_c, off);
    ZD_CHECK(g_c.pixels == 0);
    zwgl2_fill_triangle(&g_c, big);
    /* the big triangle contains every pixel centre of the 8x8 buffer near the origin */
    ZD_CHECK(g_c.pixels == 64 && count_color(blue, 8, 8) == 64);
}

static void test_scissor(void) {
    static const struct zwgl2_pt a[3] = {{0, 0, 0}, {128, 0, 0}, {128, 128, 0}};
    static const struct zwgl2_pt b[3] = {{0, 0, 0}, {128, 128, 0}, {0, 128, 0}};
    static const uint8_t red[4] = {255, 0, 0, 255};
    static const uint8_t black[4] = {0, 0, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    ZD_CHECK_ERR(zwgl2_scissor(&g_c, 0, 0, 0, 4), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl2_scissor(&g_c, 8, 0, 1, 1), ZD_EINVAL);
    ZD_CHECK_OK(zwgl2_scissor(&g_c, 1, 2, 2, 100));
    ZD_CHECK(g_c.x0 == 1 && g_c.y0 == 2 && g_c.x1 == 3 && g_c.y1 == 8);
    zwgl2_set_color(&g_c, red);
    zwgl2_fill_triangle(&g_c, a);
    zwgl2_fill_triangle(&g_c, b);
    /* the 8x8 square is cut to the scissor: 2 columns by 6 rows, all red */
    ZD_CHECK(g_c.pixels == 12);
    ZD_CHECK(count_color(red, 8, 8) == 12);
    ZD_CHECK(px_is(1, 2, red) && px_is(2, 7, red) && !px_is(0, 2, red) && !px_is(1, 1, red));
    /* clear is limited to the scissor: put red outside it and check it survives */
    g_fb[(0 * 8 + 0) * 4 + 0] = 255; g_fb[(0 * 8 + 0) * 4 + 1] = 0;
    g_fb[(0 * 8 + 0) * 4 + 2] = 0;   g_fb[(0 * 8 + 0) * 4 + 3] = 255;
    zwgl2_clear(&g_c, black);
    ZD_CHECK(px_is(0, 0, red));
    ZD_CHECK(px_is(1, 2, black) && px_is(2, 7, black));
}

static void test_context_routing(void) {
    enum zwgl_backend b = 0;
    ZD_CHECK_OK(zwgl_get_context_route("2d", 2, 0, &b)); ZD_CHECK(b == ZWGL_BACKEND_2D);
    ZD_CHECK_OK(zwgl_get_context_route("webgl2", 6, 1, &b)); ZD_CHECK(b == ZWGL_BACKEND_GL_HW);
    ZD_CHECK_OK(zwgl_get_context_route("webgl2", 6, 0, &b)); ZD_CHECK(b == ZWGL_BACKEND_GL_SOFT);
    /* a prefix or longer name is not a match */
    ZD_CHECK_ERR(zwgl_get_context_route("webgl2x", 7, 0, &b), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl_get_context_route("webgl", 5, 0, &b), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl_get_context_route("webgl2", 5, 0, &b), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl_get_context_route("webgpu", 6, 1, &b), ZD_ENODEV);
    ZD_CHECK_ERR(zwgl_get_context_route(NULL, 2, 0, &b), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl_get_context_route("2d", 0, 0, &b), ZD_EINVAL);
}

/* Full 8x8 square as two triangles, every vertex at depth z. */
static void fill_square(struct zwgl2_ctx *c, uint16_t z) {
    struct zwgl2_pt t1[3] = {{0, 0, z}, {128, 0, z}, {0, 128, z}};
    struct zwgl2_pt t2[3] = {{128, 0, z}, {128, 128, z}, {0, 128, z}};
    zwgl2_fill_triangle(c, t1);
    zwgl2_fill_triangle(c, t2);
}

static uint16_t g_depth[8 * 8];

static void test_depth_test(void) {
    static const uint8_t red[4] = {255, 0, 0, 255};
    static const uint8_t blue[4] = {0, 0, 255, 255};
    static const uint8_t green[4] = {0, 255, 0, 255};
    static const uint8_t black[4] = {0, 0, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    /* no depth buffer yet: the test cannot be enabled */
    ZD_CHECK_ERR(zwgl2_depth_test(&g_c, 1, ZWGL2_LESS), ZD_ESTATE);
    ZD_CHECK_ERR(zwgl2_set_depth(&g_c, g_depth, sizeof(g_depth) - 2), ZD_EOVERFLOW);
    ZD_CHECK_OK(zwgl2_set_depth(&g_c, g_depth, sizeof(g_depth)));
    zwgl2_clear_depth(&g_c, 65535);
    ZD_CHECK_ERR(zwgl2_depth_test(&g_c, 1, (enum zwgl2_func)99), ZD_EINVAL);
    ZD_CHECK_OK(zwgl2_depth_test(&g_c, 1, ZWGL2_LESS));
    zwgl2_clear(&g_c, black);
    zwgl2_set_color(&g_c, red);
    fill_square(&g_c, 20000);
    ZD_CHECK(count_color(red, 8, 8) == 64 && g_depth[0] == 20000 && g_depth[63] == 20000);
    /* 30000 is not less than 20000: every pixel fails, nothing changes */
    zwgl2_set_color(&g_c, blue);
    fill_square(&g_c, 30000);
    ZD_CHECK(count_color(red, 8, 8) == 64 && g_depth[10] == 20000);
    /* 10000 is less: every pixel passes and the depth updates */
    zwgl2_set_color(&g_c, green);
    fill_square(&g_c, 10000);
    ZD_CHECK(count_color(green, 8, 8) == 64 && g_depth[10] == 10000);
    /* depth mask off: the test still runs, but depth is not written */
    zwgl2_depth_mask(&g_c, 0);
    zwgl2_set_color(&g_c, blue);
    fill_square(&g_c, 5000);
    ZD_CHECK(count_color(blue, 8, 8) == 64 && g_depth[10] == 10000);
    /* ZWGL2_NEVER rejects everything, ALWAYS accepts */
    ZD_CHECK_OK(zwgl2_depth_test(&g_c, 1, ZWGL2_NEVER));
    zwgl2_set_color(&g_c, red);
    fill_square(&g_c, 0);
    ZD_CHECK(count_color(red, 8, 8) == 0);
    ZD_CHECK_OK(zwgl2_depth_test(&g_c, 1, ZWGL2_ALWAYS));
    fill_square(&g_c, 0);
    ZD_CHECK(count_color(red, 8, 8) == 64);
}

static void test_depth_interpolation(void) {
    /* vertex depths 0, 0, 65535 on the right triangle (0,0),(128,0),(0,128).
     * Pixel (0,0) has centre (8,8); its barycentric weights are 14336/16384 for
     * the vertex at (0,0), 1024/16384 for each of the other two, so depth is
     * 1024 * 65535 / 16384 = 4095.9, stored as 4095. */
    struct zwgl2_pt t[3] = {{0, 0, 0}, {128, 0, 0}, {0, 128, 65535}};
    static const uint8_t green[4] = {0, 255, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    ZD_CHECK_OK(zwgl2_set_depth(&g_c, g_depth, sizeof(g_depth)));
    zwgl2_clear_depth(&g_c, 65535);
    ZD_CHECK_OK(zwgl2_depth_test(&g_c, 1, ZWGL2_LESS));
    zwgl2_set_color(&g_c, green);
    zwgl2_fill_triangle(&g_c, t);
    ZD_CHECK(g_depth[0] == 4095);
    /* the depth at pixel (0,0) is the same whichever way the triangle is wound */
    {
        struct zwgl2_pt r[3] = {{0, 128, 65535}, {128, 0, 0}, {0, 0, 0}};
        zwgl2_clear_depth(&g_c, 65535);
        zwgl2_fill_triangle(&g_c, r);
        ZD_CHECK(g_depth[0] == 4095);
    }
    /* clear is limited to the scissor and leaves depth outside it alone */
    ZD_CHECK_OK(zwgl2_scissor(&g_c, 1, 1, 7, 7));
    zwgl2_clear_depth(&g_c, 7);
    ZD_CHECK(g_depth[0] == 4095 && g_depth[9] == 7);
}

static void test_blend(void) {
    static const uint8_t blue[4] = {0, 0, 255, 255};
    static const uint8_t src[4] = {255, 0, 0, 128};
    static const uint8_t want[4] = {128, 0, 127, 191};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, blue);
    ZD_CHECK_ERR(zwgl2_blend(&g_c, 1, (enum zwgl2_factor)42, ZWGL2_ONE), ZD_EINVAL);
    ZD_CHECK_OK(zwgl2_blend(&g_c, 1, ZWGL2_SRC_ALPHA, ZWGL2_ONE_MINUS_SRC_ALPHA));
    zwgl2_set_color(&g_c, src);
    fill_square(&g_c, 0);
    /* per channel, (s * sf + d * df + 127) / 255 with sf = 128, df = 127:
     * R (255*128 + 127) / 255 = 128, G 0, B (255*127 + 127) / 255 = 127,
     * A (128*128 + 255*127 + 127) / 255 = 191 */
    ZD_CHECK(count_color(want, 8, 8) == 64);
    /* blending off: plain overwrite again */
    ZD_CHECK_OK(zwgl2_blend(&g_c, 0, ZWGL2_ONE, ZWGL2_ZERO));
    zwgl2_clear(&g_c, blue);
    fill_square(&g_c, 0);
    ZD_CHECK(count_color(src, 8, 8) == 64);
}

/* ---- shader draw path -------------------------------------------------- */

static struct zwgsl_prog g_vs, g_fs;
static struct zwgsl_error g_serr;

static const char g_vs_src[] =
    "#version 300 es\n"
    "in vec4 pos;\n"
    "void main() { gl_Position = pos; }\n";

static const char g_fs_grad[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform vec4 tint;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(gl_FragCoord.x / 8.0, 0.0, 0.0, 1.0) * tint; }\n";

static const char g_fs_cut[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    if (gl_FragCoord.x > 4.0) discard;\n"
    "    color = vec4(0.0, 1.0, 0.0, 1.0);\n"
    "}\n";

/* Two triangles covering the whole clip square. */
static const float g_quad[6 * 4] = {
    -1.0f, -1.0f, 0.0f, 1.0f, 1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 1.0f, 0.0f, 1.0f,
    1.0f,  -1.0f, 0.0f, 1.0f, 1.0f, 1.0f,  0.0f, 1.0f, -1.0f, 1.0f, 0.0f, 1.0f};

static int compile_stage(struct zwgsl_prog *p, const char *src, int stage) {
    return zwgsl_compile(p, src, zd_str_length(src), stage, &g_serr);
}

static void test_shader_draw(void) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    static const float tint[4] = {1.0f, 0.5f, 1.0f, 1.0f};
    int tv;
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    /* programs must match their stages; a fragment shader cannot be the vertex one */
    ZD_CHECK_OK(compile_stage(&g_vs, g_vs_src, ZWGSL_STAGE_VERTEX));
    ZD_CHECK_OK(compile_stage(&g_fs, g_fs_grad, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK_ERR(zwgl2_use_program(&g_c, &g_fs, &g_vs), ZD_EINVAL);
    ZD_CHECK_ERR(zwgl2_draw_triangles(&g_c, g_quad, 6), ZD_ESTATE);
    ZD_CHECK_OK(zwgl2_use_program(&g_c, &g_vs, &g_fs));
    ZD_CHECK_ERR(zwgl2_draw_triangles(&g_c, g_quad, 4), ZD_EINVAL);
    tv = zwgsl_var_find(&g_fs, "tint", 4);
    ZD_CHECK_OK(zwgsl_var_set(&g_fs, tv, tint, 4));
    ZD_CHECK_OK(zwgl2_draw_triangles(&g_c, g_quad, 6));
    /* red follows gl_FragCoord.x / 8: column 0 is (0.5/8)*255 = 16, column 7
     * is (7.5/8)*255 = 239; green is 0 times tint, so 0 */
    ZD_CHECK(g_fb[0] == 16 && g_fb[1] == 0 && g_fb[3] == 255);
    ZD_CHECK(g_fb[(7 * 8 + 0) * 4] == 16 && g_fb[(3 * 8 + 7) * 4] == 239);
    ZD_CHECK(g_c.pixels == 64);
}

static void test_shader_discard_and_depth(void) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    static const uint8_t green[4] = {0, 255, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    ZD_CHECK_OK(compile_stage(&g_fs, g_fs_cut, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK_OK(zwgl2_use_program(&g_c, &g_vs, &g_fs));
    ZD_CHECK_OK(zwgl2_draw_triangles(&g_c, g_quad, 6));
    /* gl_FragCoord.x is px + 0.5, so columns 0..3 pass (x <= 4) and 4..7 are
     * discarded and keep the clear colour */
    ZD_CHECK(count_color(green, 8, 8) == 4 * 8);
    ZD_CHECK(px_is(3, 0, green) && px_is(4, 0, black) && px_is(7, 7, black));
    /* a discarded fragment does not write depth either */
    ZD_CHECK_OK(zwgl2_set_depth(&g_c, g_depth, sizeof(g_depth)));
    zwgl2_clear_depth(&g_c, 65535);
    ZD_CHECK_OK(zwgl2_depth_test(&g_c, 1, ZWGL2_LESS));
    zwgl2_clear(&g_c, black);
    ZD_CHECK_OK(zwgl2_draw_triangles(&g_c, g_quad, 6));
    ZD_CHECK(g_depth[0] == 32768 && g_depth[7] == 65535);
    /* detaching the program leaves the draw path unavailable */
    ZD_CHECK_OK(zwgl2_use_program(&g_c, NULL, NULL));
    ZD_CHECK_ERR(zwgl2_draw_triangles(&g_c, g_quad, 6), ZD_ESTATE);
}

/* ---- textures and varyings ---------------------------------------------- */

static const char g_vs_uv[] =
    "#version 300 es\n"
    "in vec4 pos;\n"
    "in vec2 uv;\n"
    "out vec2 v_uv;\n"
    "void main() { gl_Position = pos; v_uv = uv; }\n";

static const char g_fs_tex[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D tex;\n"
    "in vec2 v_uv;\n"
    "out vec4 color;\n"
    "void main() { color = texture(tex, v_uv); }\n";

static const char g_fs_uvcol[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 v_uv;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(v_uv, 0.0, 1.0); }\n";

static const char g_vs_novary[] =
    "#version 300 es\n"
    "in vec4 pos;\n"
    "void main() { gl_Position = pos; }\n";

static const char g_fs_vec2out[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 v_uv;\n"
    "out vec2 color;\n"
    "void main() { color = v_uv; }\n";

/* uv per vertex of g_quad: ((x + 1) / 2, (y + 1) / 2) */
static const float g_quad_uv[6 * 2] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};

/* 2x2 texels: row 0 is red, green; row 1 is blue, white */
static uint8_t g_tex_px[2 * 2 * 4] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
static struct zwgl2_tex g_tex;

static void test_texture_draw(void) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    static const uint8_t white[4] = {255, 255, 255, 255};
    static const uint8_t red[4] = {255, 0, 0, 255};
    static const uint8_t green[4] = {0, 255, 0, 255};
    static const uint8_t blue[4] = {0, 0, 255, 255};
    uint8_t small[8];
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    /* texture storage is checked: 2x2 needs 16 bytes */
    ZD_CHECK_ERR(zwgl2_tex_init(&g_tex, small, sizeof(small), 2, 2), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zwgl2_tex_init(&g_tex, g_tex_px, sizeof(g_tex_px), 0, 2), ZD_EINVAL);
    ZD_CHECK_OK(zwgl2_tex_init(&g_tex, g_tex_px, sizeof(g_tex_px), 2, 2));
    ZD_CHECK_ERR(zwgl2_bind_texture(&g_c, ZWGL2_TEX_UNITS, &g_tex), ZD_EINVAL);
    ZD_CHECK_OK(zwgl2_bind_texture(&g_c, 0, &g_tex));
    ZD_CHECK_OK(compile_stage(&g_vs, g_vs_uv, ZWGSL_STAGE_VERTEX));
    ZD_CHECK_OK(compile_stage(&g_fs, g_fs_tex, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK_OK(zwgl2_use_program(&g_c, &g_vs, &g_fs));
    zwgl2_clear(&g_c, white);
    ZD_CHECK_OK(zwgl2_draw_triangles_uv(&g_c, g_quad, g_quad_uv, 6));
    /* nearest texel, row 0 at the bottom of the quad (v = 0), row 1 at the top */
    ZD_CHECK(px_is(0, 0, blue) && px_is(7, 0, white));
    ZD_CHECK(px_is(0, 7, red) && px_is(7, 7, green));
    ZD_CHECK(px_is(3, 3, blue) && px_is(4, 3, white));
    ZD_CHECK(px_is(3, 4, red) && px_is(4, 4, green));
    ZD_CHECK(count_color(blue, 8, 8) == 16 && count_color(green, 8, 8) == 16);
    /* an unbound unit samples (0, 0, 0, 1) */
    ZD_CHECK_OK(zwgl2_bind_texture(&g_c, 0, NULL));
    zwgl2_clear(&g_c, white);
    ZD_CHECK_OK(zwgl2_draw_triangles_uv(&g_c, g_quad, g_quad_uv, 6));
    ZD_CHECK(count_color(black, 8, 8) == 64);
    /* a draw without uv data still works: the varying is zero, the texel is (0,0) */
    ZD_CHECK_OK(zwgl2_bind_texture(&g_c, 0, &g_tex));
    zwgl2_clear(&g_c, white);
    ZD_CHECK_OK(zwgl2_draw_triangles_uv(&g_c, g_quad, NULL, 6));
    ZD_CHECK(count_color(red, 8, 8) == 64);
}

static void test_varying_and_program_rules(void) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    /* the varying at a pixel centre: u = 1/16, v = 15/16, affine across the quad */
    ZD_CHECK_OK(compile_stage(&g_vs, g_vs_uv, ZWGSL_STAGE_VERTEX));
    ZD_CHECK_OK(compile_stage(&g_fs, g_fs_uvcol, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK_OK(zwgl2_use_program(&g_c, &g_vs, &g_fs));
    ZD_CHECK_OK(zwgl2_draw_triangles_uv(&g_c, g_quad, g_quad_uv, 6));
    {
        const uint8_t *p = g_fb;
        int du = (int)p[0] - 16, dv = (int)p[1] - 239;
        ZD_CHECK(du >= -1 && du <= 1 && dv >= -1 && dv <= 1 && p[2] == 0 && p[3] == 255);
    }
    /* a varying must have a matching vertex output, and gl_Position is required */
    ZD_CHECK_OK(compile_stage(&g_vs, g_vs_novary, ZWGSL_STAGE_VERTEX));
    ZD_CHECK_ERR(zwgl2_use_program(&g_c, &g_vs, &g_fs), ZD_EINVAL);
    /* the fragment colour must be vec4 */
    ZD_CHECK_OK(compile_stage(&g_vs, g_vs_uv, ZWGSL_STAGE_VERTEX));
    ZD_CHECK_OK(compile_stage(&g_fs, g_fs_vec2out, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK_ERR(zwgl2_use_program(&g_c, &g_vs, &g_fs), ZD_EINVAL);
    ZD_CHECK_OK(compile_stage(&g_fs, g_fs_tex, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK_OK(zwgl2_use_program(&g_c, &g_vs, &g_fs));
}

void zd_test_zwebgl2_suite(void) {
    ZD_RUN(test_context_routing);
    ZD_RUN(test_init_and_clear);
    ZD_RUN(test_shared_diagonal_covers_once);
    ZD_RUN(test_fill_rule_on_edge);
    ZD_RUN(test_degenerate_and_clipping);
    ZD_RUN(test_scissor);
    ZD_RUN(test_depth_test);
    ZD_RUN(test_depth_interpolation);
    ZD_RUN(test_blend);
    ZD_RUN(test_shader_draw);
    ZD_RUN(test_shader_discard_and_depth);
    ZD_RUN(test_texture_draw);
    ZD_RUN(test_varying_and_program_rules);
}
