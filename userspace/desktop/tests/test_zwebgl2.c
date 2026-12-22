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
    static const struct zwgl2_pt a[3] = {{0, 0}, {64, 0}, {64, 64}};
    static const struct zwgl2_pt b[3] = {{0, 0}, {64, 64}, {0, 64}};
    static const struct zwgl2_pt a_rev[3] = {{0, 0}, {64, 64}, {64, 0}};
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
    static const struct zwgl2_pt t[3] = {{0, 0}, {32, 0}, {0, 32}};
    static const uint8_t white[4] = {255, 255, 255, 255};
    static const uint8_t black[4] = {0, 0, 0, 255};
    ZD_CHECK_OK(zwgl2_init(&g_c, g_fb, sizeof(g_fb), 8, 8));
    zwgl2_clear(&g_c, black);
    zwgl2_set_color(&g_c, white);
    zwgl2_fill_triangle(&g_c, t);
    ZD_CHECK(g_c.pixels == 1 && px_is(0, 0, white) && !px_is(1, 0, white) && !px_is(0, 1, white));
}

static void test_degenerate_and_clipping(void) {
    static const struct zwgl2_pt flat[3] = {{0, 0}, {64, 0}, {128, 0}};
    /* a triangle far outside the buffer on the negative side, and one that
     * covers the whole 4x4 corner while reaching far past it */
    static const struct zwgl2_pt off[3] = {{-100000, -100000}, {-90000, -100000}, {-100000, -90000}};
    /* region x >= -100, y >= -100, x + y <= 200 (pixels): contains all 8x8 centres */
    static const struct zwgl2_pt big[3] = {{-1600, -1600}, {4800, -1600}, {-1600, 4800}};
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
    static const struct zwgl2_pt a[3] = {{0, 0}, {128, 0}, {128, 128}};
    static const struct zwgl2_pt b[3] = {{0, 0}, {128, 128}, {0, 128}};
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

void zd_test_zwebgl2_suite(void) {
    ZD_RUN(test_context_routing);
    ZD_RUN(test_init_and_clear);
    ZD_RUN(test_shared_diagonal_covers_once);
    ZD_RUN(test_fill_rule_on_edge);
    ZD_RUN(test_degenerate_and_clipping);
    ZD_RUN(test_scissor);
}
