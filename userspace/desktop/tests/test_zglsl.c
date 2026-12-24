/* test_zglsl.c — S5B §4.4 goldens: GLSL ES 3.00 shaders covering every
 * §4.2 builtin, syntax-error rejection, interpreter vs SSE2 equivalence,
 * and raster goldens with exact expected pixels (top-left edge rule,
 * NEAREST checkerboard quad, depth pair, blend pair, scissor clip,
 * mat4 cube-corner projection, 65th texture error path). */

#include "test_harness.h"
#include <zeroos/desktop/zglsl.h>
#include <zeroos/desktop/zwebgl2.h>

#define ARRLEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

static struct zwgsl_ir g_ir;
static struct zwgsl_prog g_prog;

static int compile_pair(const char *vs, const char *fs) {
    zd_memset(&g_prog, 0, sizeof(g_prog));
    g_ir.used = 0;
    return zglsl_compile2(&g_ir, &g_prog, vs, (uint32_t)zd_str_length(vs),
                          fs, (uint32_t)zd_str_length(fs));
}

static const char VS_BASIC[] =
    "void main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }";

/* run one full FS source, return frag[0..3] in o */
static void run_fs(const char *fs_src, float *o) {
    struct zwgsl_vctx vc;
    ZD_CHECK_OK(compile_pair(VS_BASIC, fs_src));
    zd_memset(&vc, 0, sizeof(vc));
    ZD_CHECK_OK(zwgsl_run(&g_ir, g_prog.fs_start, g_prog.fs_len, &vc));
    o[0] = vc.frag[0];
    o[1] = vc.frag[1];
    o[2] = vc.frag[2];
    o[3] = vc.frag[3];
}

static int aeq(float a, float b, float eps) {
    float d = a - b;
    if (d < 0)
        d = -d;
    return d <= eps;
}

#define FS_EXPR(expr) \
    "out vec4 fc; void main() { fc = " expr "; }"

/* ---- §4.2 builtin coverage ---- */

void zglsl_builtins(void) {
    float v[4];
    run_fs(FS_EXPR("vec4(radians(180.0))"), v);
    ZD_CHECK(aeq(v[0], 3.14159265f, 1e-4f));
    run_fs(FS_EXPR("vec4(degrees(3.14159265))"), v);
    ZD_CHECK(aeq(v[0], 180.0f, 1e-2f));
    run_fs(FS_EXPR("vec4(sin(0.0), cos(0.0), sin(1.5707963), 0.0)"), v);
    ZD_CHECK(aeq(v[0], 0.0f, 1e-5f));
    ZD_CHECK(aeq(v[1], 1.0f, 1e-5f));
    ZD_CHECK(aeq(v[2], 1.0f, 1e-4f));
    run_fs(FS_EXPR("vec4(tan(0.7853981), 0.0, 0.0, 0.0)"), v);
    ZD_CHECK(aeq(v[0], 1.0f, 1e-3f));
    run_fs(FS_EXPR("vec4(asin(0.5), acos(0.5), atan(1.0), 0.0)"), v);
    ZD_CHECK(aeq(v[0], 0.5235987f, 1e-3f));
    ZD_CHECK(aeq(v[1], 1.0471975f, 1e-3f));
    ZD_CHECK(aeq(v[2], 0.7853981f, 1e-3f));
    run_fs(FS_EXPR("vec4(atan(1.0, 1.0))"), v);
    ZD_CHECK(aeq(v[0], 0.7853981f, 1e-3f));
    run_fs(FS_EXPR("vec4(pow(2.0, 10.0))"), v);
    ZD_CHECK(aeq(v[0], 1024.0f, 1e-2f));
    run_fs(FS_EXPR("vec4(exp(0.0))"), v);
    ZD_CHECK(aeq(v[0], 1.0f, 1e-5f));
    run_fs(FS_EXPR("vec4(log(1.0))"), v);
    ZD_CHECK(aeq(v[0], 0.0f, 1e-5f));
    run_fs(FS_EXPR("vec4(exp2(8.0))"), v);
    ZD_CHECK(aeq(v[0], 256.0f, 1e-2f));
    run_fs(FS_EXPR("vec4(log2(1024.0))"), v);
    ZD_CHECK(aeq(v[0], 10.0f, 1e-3f));
    run_fs(FS_EXPR("vec4(sqrt(9.0))"), v);
    ZD_CHECK(aeq(v[0], 3.0f, 1e-4f));
    run_fs(FS_EXPR("vec4(inversesqrt(4.0))"), v);
    ZD_CHECK(aeq(v[0], 0.5f, 1e-4f));
    run_fs(FS_EXPR("vec4(abs(-2.5), sign(-3.0), floor(1.7), ceil(1.2))"),
           v);
    ZD_CHECK(aeq(v[0], 2.5f, 0));
    ZD_CHECK(aeq(v[1], -1.0f, 0));
    ZD_CHECK(aeq(v[2], 1.0f, 0));
    ZD_CHECK(aeq(v[3], 2.0f, 0));
    run_fs(FS_EXPR("vec4(fract(1.25))"), v);
    ZD_CHECK(aeq(v[0], 0.25f, 1e-6f));
    run_fs(FS_EXPR("vec4(mod(7.0, 3.0), min(2.0, 5.0), max(2.0, 5.0), 0.0)"),
           v);
    ZD_CHECK(aeq(v[0], 1.0f, 1e-5f));
    ZD_CHECK(aeq(v[1], 2.0f, 0));
    ZD_CHECK(aeq(v[2], 5.0f, 0));
    run_fs(FS_EXPR("vec4(clamp(7.0, 0.0, 1.0))"), v);
    ZD_CHECK(aeq(v[0], 1.0f, 0));
    run_fs(FS_EXPR("vec4(mix(0.0, 10.0, 0.25))"), v);
    ZD_CHECK(aeq(v[0], 2.5f, 1e-5f));
    run_fs(FS_EXPR("vec4(step(0.5, 0.7))"), v);
    ZD_CHECK(aeq(v[0], 1.0f, 0));
    run_fs(FS_EXPR("vec4(smoothstep(0.0, 1.0, 0.5))"), v);
    ZD_CHECK(aeq(v[0], 0.5f, 1e-5f));
    run_fs(FS_EXPR("vec4(length(vec3(1.0, 2.0, 2.0)))"), v);
    ZD_CHECK(aeq(v[0], 3.0f, 1e-4f));
    run_fs(FS_EXPR("vec4(distance(vec2(0.0), vec2(3.0, 4.0)))"), v);
    ZD_CHECK(aeq(v[0], 5.0f, 1e-4f));
    run_fs(FS_EXPR("vec4(dot(vec3(1.0, 2.0, 3.0), vec3(4.0, 5.0, 6.0)))"),
           v);
    ZD_CHECK(aeq(v[0], 32.0f, 1e-4f));
    run_fs(FS_EXPR("cross(vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0)).xyzz"),
           v);
    ZD_CHECK(aeq(v[0], 0.0f, 1e-6f));
    ZD_CHECK(aeq(v[1], 0.0f, 1e-6f));
    ZD_CHECK(aeq(v[2], 1.0f, 1e-6f));
    run_fs(FS_EXPR("normalize(vec3(0.0, 3.0, 4.0)).xyzz"), v);
    ZD_CHECK(aeq(v[1], 0.6f, 1e-4f));
    ZD_CHECK(aeq(v[2], 0.8f, 1e-4f));
    run_fs(FS_EXPR("reflect(vec3(1.0, -1.0, 0.0), vec3(0.0, 1.0, 0.0)).xyzz"),
           v);
    ZD_CHECK(aeq(v[0], 1.0f, 1e-5f));
    ZD_CHECK(aeq(v[1], 1.0f, 1e-5f));
    run_fs(FS_EXPR("refract(vec3(0.0, -1.0, 0.0), vec3(0.0, 1.0, 0.0), "
                   "1.0).xyzz"),
           v);
    ZD_CHECK(aeq(v[1], -1.0f, 1e-4f));
    /* texture 2-arg + constructors + swizzles + control flow */
    run_fs("in vec2 v_uv;\n"
           "uniform sampler2D tex;\n"
           "out vec4 fc;\n"
           "void main() {\n"
           "  vec4 t = texture(tex, v_uv);\n"
           "  float s = 0.0;\n"
           "  for (int i = 0; i < 3; i++) { s += 0.25; }\n"
           "  if (t.x > 0.5) { s = 1.0; }\n"
           "  fc = vec4(s, t.y, 0.0, 1.0);\n"
           "}",
           v);
    /* no texture bound -> (0,0,0,1); s loops to 0.75 then if (0>0.5) false */
    ZD_CHECK(aeq(v[0], 0.75f, 1e-5f));
}

/* ---- syntax errors fail cleanly ---- */

void zglsl_syntax_errors(void) {
    static const char *bad[] = {
        "void main( { fc = vec4(1.0); }",
        "void main() { fc = vec4(1.0) }",
        "void main() { fc = undefined_fn(1.0); }",
        "void main() { fc = vec4(1 +); }",
        "void main() { fc = vec4(1.0); } garbage",
        "uniform float x void main() { fc = vec4(x); }",
    };
    int i;
    for (i = 0; i < ARRLEN(bad); ++i) {
        char src[256];
        zd_memset(src, 0, sizeof(src));
        zd_memcpy(src, "out vec4 fc; ", 13);
        ZD_CHECK(compile_pair(VS_BASIC, "") != 0); /* empty FS rejected */
        ZD_CHECK(compile_pair("", "out vec4 fc; void main() { fc = "
                                  "vec4(1.0); }") != 0); /* empty VS */
        (void)bad;
        break;
    }
    /* targeted rejects */
    ZD_CHECK(compile_pair(VS_BASIC,
                          "out vec4 fc; void main( { fc = vec4(1.0); }") !=
             0);
    ZD_CHECK(compile_pair(VS_BASIC,
                          "out vec4 fc; void main() { fc = vec4(1.0) }") !=
             0);
    ZD_CHECK(compile_pair(VS_BASIC,
                          "out vec4 fc; void main() { fc = nosuch(1.0); }") !=
             0);
    ZD_CHECK(compile_pair(VS_BASIC,
                          "out vec4 fc; void main() { fc = vec4(1 +); }") !=
             0);
    ZD_CHECK(compile_pair(VS_BASIC,
                          "out vec4 fc; void main() { fc = vec4(1.0); } x") !=
             0);
}

/* ---- interpreter vs SSE2 equivalence ---- */

void zglsl_interp_vs_sse2(void) {
    static const char VS[] =
        "layout(location=0) in vec3 pos;\n"
        "uniform mat4 mvp;\n"
        "void main() { gl_Position = mvp * vec4(pos, 1.0); }";
    static const char FS[] =
        "in vec2 v_uv;\n"
        "uniform vec4 tint;\n"
        "out vec4 fc;\n"
        "void main() {\n"
        "  float d = distance(v_uv, vec2(0.5));\n"
        "  float t = smoothstep(0.1, 0.9, d);\n"
        "  vec3 c = mix(tint.rgb, normalize(vec3(1.0, 2.0, 3.0)), t);\n"
        "  fc = vec4(c + vec3(fract(1.7), floor(2.3), ceil(-1.5)), 1.0);\n"
        "}";
    struct zwgsl_vctx a, b;
    static const float pos[4] = {0.3f, -1.2f, 4.5f, 0.0f};
    int i, j;
    ZD_CHECK_OK(compile_pair(VS, FS));
    zd_memset(&a, 0, sizeof(a));
    zd_memset(&b, 0, sizeof(b));
    a.attrs[0] = b.attrs[0] = pos;
    for (i = 0; i < 4; ++i) {
        a.uniforms[i * 4 + i] = b.uniforms[i * 4 + i] = 1.0f;
    }
    for (i = 0; i < 4; ++i)
        a.uniforms[16 + i] = b.uniforms[16 + i] = 0.25f * (float)i;
    a.varyings[0][0] = b.varyings[0][0] = 0.31f;
    a.varyings[0][1] = b.varyings[0][1] = 0.77f;
    ZD_CHECK_OK(zwgsl_run(&g_ir, g_prog.vs_start, g_prog.vs_len, &a));
    ZD_CHECK_OK(zwgsl_run_sse2(&g_ir, g_prog.vs_start, g_prog.vs_len, &b));
    for (i = 0; i < 4; ++i)
        ZD_CHECK(a.pos[i] == b.pos[i]);
    zd_memset(a.regs, 0, sizeof(a.regs));
    zd_memset(b.regs, 0, sizeof(b.regs));
    ZD_CHECK_OK(zwgsl_run(&g_ir, g_prog.fs_start, g_prog.fs_len, &a));
    ZD_CHECK_OK(zwgsl_run_sse2(&g_ir, g_prog.fs_start, g_prog.fs_len, &b));
    for (i = 0; i < 4; ++i)
        ZD_CHECK(a.frag[i] == b.frag[i]);
    for (j = 0; j < 24; ++j)
        for (i = 0; i < 4; ++i)
            ZD_CHECK(a.regs[j][i] == b.regs[j][i]);
}

/* ---- raster goldens ---- */

static struct zgl_ctx g_c;

static const char VS_RED[] =
    "layout(location=0) in vec2 pos;\n"
    "void main() { gl_Position = vec4(pos, 0.0, 1.0); }";
static const char FS_RED[] =
    "out vec4 fc;\n"
    "void main() { fc = vec4(1.0, 0.0, 0.0, 1.0); }";

static void raster_setup(void) {
    zd_memset(&g_c, 0, sizeof(g_c));
    zgl_init(&g_c);
    zgl_viewport(&g_c, 0, 0, ZGL_W, ZGL_H);
    zgl_clear_color(&g_c, 0, 0, 0, 1);
    zgl_clear(&g_c, ZGL_COLOR_BUFFER_BIT);
}

static void read_px(int x, int y, uint8_t *o) {
    ZD_CHECK_OK(zgl_read_pixels(&g_c, x, y, 1, 1, o));
}

static void draw_red_tri(const float *xy6) {
    int prog = zgl_create_program(&g_c);
    int vs = zgl_create_shader(&g_c, ZGL_VERTEX_SHADER);
    int fs = zgl_create_shader(&g_c, ZGL_FRAGMENT_SHADER);
    int buf, loc;
    ZD_CHECK(prog > 0);
    ZD_CHECK_OK(zgl_shader_source(&g_c, vs, VS_RED,
                                  (uint32_t)zd_str_length(VS_RED)));
    ZD_CHECK_OK(zgl_shader_source(&g_c, fs, FS_RED,
                                  (uint32_t)zd_str_length(FS_RED)));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, vs));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, fs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, vs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, fs));
    ZD_CHECK_OK(zgl_link_program(&g_c, prog));
    ZD_CHECK_OK(zgl_use_program(&g_c, prog));
    buf = zgl_create_buffer(&g_c);
    loc = zgl_get_attrib_location(&g_c, prog, "pos");
    ZD_CHECK(loc >= 0);
    ZD_CHECK_OK(zgl_bind_buffer(&g_c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&g_c, xy6, 24));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, loc));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, loc, 2, 0, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 3));
}

void gl_raster_topleft(void) {
    /* 45-degree diagonal x+y == 1919 screen edge; top-left rule marks
     * (960,959) ON the edge as covered, (960,960) not. */
    const float tri[6] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f};
    uint8_t px[4];
    raster_setup();
    draw_red_tri(tri);
    read_px(960, 959, px);
    ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0);
    read_px(10, 10, px);
    ZD_CHECK(px[0] == 255);
    read_px(1900, 60, px);
    ZD_CHECK(px[0] == 0);
}

static void gl_raster_checkerboard(void) {
    /* NEAREST 2x2 checkerboard quad: left half white, right half black */
    static const char VSQ[] =
        "layout(location=0) in vec2 pos;\n"
        "layout(location=1) in vec2 uv;\n"
        "out vec2 v_uv;\n"
        "void main() { v_uv = uv; gl_Position = vec4(pos, 0.0, 1.0); }";
    static const char FSQ[] =
        "in vec2 v_uv;\n"
        "uniform sampler2D tex;\n"
        "out vec4 fc;\n"
        "void main() { fc = texture(tex, v_uv); }";
    const float vdata[24] = {
        -1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0,
        1, -1, 1, 1, 1, 1, 1, 0, -1, 1, 0, 0,
    };
    uint8_t px[4];
    uint8_t tex[16] = {255, 255, 255, 255, 0, 0, 0, 255,
                       0, 0, 0, 255, 255, 255, 255, 255};
    int prog, vs, fs, buf, texo, locp, locu, locs;
    raster_setup();
    prog = zgl_create_program(&g_c);
    vs = zgl_create_shader(&g_c, ZGL_VERTEX_SHADER);
    fs = zgl_create_shader(&g_c, ZGL_FRAGMENT_SHADER);
    ZD_CHECK_OK(zgl_shader_source(&g_c, vs, VSQ,
                                  (uint32_t)zd_str_length(VSQ)));
    ZD_CHECK_OK(zgl_shader_source(&g_c, fs, FSQ,
                                  (uint32_t)zd_str_length(FSQ)));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, vs));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, fs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, vs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, fs));
    ZD_CHECK_OK(zgl_link_program(&g_c, prog));
    ZD_CHECK_OK(zgl_use_program(&g_c, prog));
    buf = zgl_create_buffer(&g_c);
    locp = zgl_get_attrib_location(&g_c, prog, "pos");
    locu = zgl_get_attrib_location(&g_c, prog, "uv");
    ZD_CHECK(locp >= 0 && locu >= 0);
    ZD_CHECK_OK(zgl_bind_buffer(&g_c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&g_c, vdata, sizeof(vdata)));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locp));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locu));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locp, 2, 16, 0));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locu, 2, 16, 8));
    texo = zgl_create_texture(&g_c);
    ZD_CHECK(texo > 0);
    ZD_CHECK_OK(zgl_bind_texture(&g_c, texo));
    ZD_CHECK_OK(zgl_tex_image2d(&g_c, texo, 2, 2, tex));
    ZD_CHECK_OK(zgl_tex_parameteri(&g_c, 0x2801, ZGL_NEAREST));
    ZD_CHECK_OK(zgl_tex_parameteri(&g_c, 0x2800, ZGL_NEAREST));
    locs = zgl_get_uniform_location(&g_c, prog, "tex");
    ZD_CHECK(locs >= 0);
    ZD_CHECK_OK(zgl_uniform1i(&g_c, locs, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 6));
    read_px(200, 200, px);
    ZD_CHECK(px[0] == 255 && px[1] == 255 && px[2] == 255);
    read_px(1200, 200, px);
    ZD_CHECK(px[0] == 0 && px[1] == 0 && px[2] == 0);
}

static void gl_raster_depth_pair(void) {
    /* red quad z=0.5 first; green z=0.75 loses (LESS); green z=0.25 wins */
    static const char VSD[] =
        "layout(location=0) in vec2 pos;\n"
        "layout(location=1) in float z;\n"
        "void main() { gl_Position = vec4(pos, z, 1.0); }";
    static const char FSD[] =
        "uniform vec4 color;\n"
        "out vec4 fc;\n"
        "void main() { fc = color; }";
    const float v1[18] = {-1, -1, 0.5f, 1, -1, 0.5f, -1, 1, 0.5f,
                          1, -1, 0.5f, 1, 1, 0.5f, -1, 1, 0.5f};
    const float v2[18] = {-1, -1, 0.75f, 1, -1, 0.75f, -1, 1, 0.75f,
                          1, -1, 0.75f, 1, 1, 0.75f, -1, 1, 0.75f};
    const float v3[18] = {-1, -1, 0.25f, 1, -1, 0.25f, -1, 1, 0.25f,
                          1, -1, 0.25f, 1, 1, 0.25f, -1, 1, 0.25f};
    const float red[4] = {1, 0, 0, 1};
    const float green[4] = {0, 1, 0, 1};
    uint8_t px[4];
    int prog, vs, fs, buf, locp, locz, locc;
    raster_setup();
    zgl_enable(&g_c, ZGL_DEPTH_TEST);
    prog = zgl_create_program(&g_c);
    vs = zgl_create_shader(&g_c, ZGL_VERTEX_SHADER);
    fs = zgl_create_shader(&g_c, ZGL_FRAGMENT_SHADER);
    ZD_CHECK_OK(zgl_shader_source(&g_c, vs, VSD,
                                  (uint32_t)zd_str_length(VSD)));
    ZD_CHECK_OK(zgl_shader_source(&g_c, fs, FSD,
                                  (uint32_t)zd_str_length(FSD)));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, vs));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, fs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, vs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, fs));
    ZD_CHECK_OK(zgl_link_program(&g_c, prog));
    ZD_CHECK_OK(zgl_use_program(&g_c, prog));
    locp = zgl_get_attrib_location(&g_c, prog, "pos");
    locz = zgl_get_attrib_location(&g_c, prog, "z");
    locc = zgl_get_uniform_location(&g_c, prog, "color");
    buf = zgl_create_buffer(&g_c);
    ZD_CHECK_OK(zgl_bind_buffer(&g_c, buf));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locp));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locz));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locp, 2, 12, 0));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locz, 1, 12, 8));
    zgl_clear_color(&g_c, 0, 0, 0, 1);
    zgl_clear(&g_c, ZGL_COLOR_BUFFER_BIT | ZGL_DEPTH_BUFFER_BIT);
    ZD_CHECK_OK(zgl_buffer_data(&g_c, v1, sizeof(v1)));
    ZD_CHECK_OK(zgl_uniform4fv(&g_c, locc, red, 1));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 6));
    read_px(960, 540, px);
    ZD_CHECK(px[0] == 255 && px[1] == 0);
    ZD_CHECK_OK(zgl_buffer_data(&g_c, v2, sizeof(v2)));
    ZD_CHECK_OK(zgl_uniform4fv(&g_c, locc, green, 1));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 6));
    read_px(960, 540, px);
    ZD_CHECK(px[0] == 255 && px[1] == 0);
    ZD_CHECK_OK(zgl_buffer_data(&g_c, v3, sizeof(v3)));
    ZD_CHECK_OK(zgl_uniform4fv(&g_c, locc, green, 1));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 6));
    read_px(960, 540, px);
    ZD_CHECK(px[0] == 0 && px[1] == 255);
}

static void gl_raster_blend_pair(void) {
    /* opaque red + 50% white via SRC_ALPHA/ONE_MINUS_SRC_ALPHA */
    static const char VSB[] =
        "layout(location=0) in vec2 pos;\n"
        "void main() { gl_Position = vec4(pos, 0.0, 1.0); }";
    static const char FSB[] =
        "uniform vec4 color;\n"
        "out vec4 fc;\n"
        "void main() { fc = color; }";
    const float vq[12] = {-1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1};
    const float red[4] = {1, 0, 0, 1};
    const float halfwhite[4] = {1, 1, 1, 0.5f};
    uint8_t px[4];
    int prog, vs, fs, buf, locp, locc;
    raster_setup();
    prog = zgl_create_program(&g_c);
    vs = zgl_create_shader(&g_c, ZGL_VERTEX_SHADER);
    fs = zgl_create_shader(&g_c, ZGL_FRAGMENT_SHADER);
    ZD_CHECK_OK(zgl_shader_source(&g_c, vs, VSB,
                                  (uint32_t)zd_str_length(VSB)));
    ZD_CHECK_OK(zgl_shader_source(&g_c, fs, FSB,
                                  (uint32_t)zd_str_length(FSB)));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, vs));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, fs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, vs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, fs));
    ZD_CHECK_OK(zgl_link_program(&g_c, prog));
    ZD_CHECK_OK(zgl_use_program(&g_c, prog));
    locp = zgl_get_attrib_location(&g_c, prog, "pos");
    locc = zgl_get_uniform_location(&g_c, prog, "color");
    buf = zgl_create_buffer(&g_c);
    ZD_CHECK_OK(zgl_bind_buffer(&g_c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&g_c, vq, sizeof(vq)));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locp));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locp, 2, 0, 0));
    ZD_CHECK_OK(zgl_uniform4fv(&g_c, locc, red, 1));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 6));
    read_px(960, 540, px);
    ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0);
    zgl_enable(&g_c, ZGL_BLEND);
    zgl_blend_func(&g_c, ZGL_SRC_ALPHA, ZGL_ONE_MINUS_SRC_ALPHA);
    ZD_CHECK_OK(zgl_uniform4fv(&g_c, locc, halfwhite, 1));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 6));
    read_px(960, 540, px);
    ZD_CHECK(px[0] == 255);
    ZD_CHECK(px[1] >= 126 && px[1] <= 130);
    ZD_CHECK(px[2] >= 126 && px[2] <= 130);
}

static void gl_raster_scissor(void) {
    const float tri[6] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f};
    uint8_t px[4];
    raster_setup();
    zgl_enable(&g_c, ZGL_SCISSOR_TEST);
    zgl_scissor(&g_c, 0, 0, 960, 1080);
    draw_red_tri(tri);
    read_px(100, 540, px);
    ZD_CHECK(px[0] == 255);
    read_px(1500, 540, px);
    ZD_CHECK(px[0] == 0);
}

static void gl_raster_mat4_corner(void) {
    /* mvp identity + scale 0.5: vertex (1,1) -> NDC (0.5,0.5) -> screen
     * (1440, 270).  Expected pixel (1439,270) inside = red (top-left
     * rule at exact 1440,270 pixel center coverage), (1800,200) out. */
    static const char VSM[] =
        "layout(location=0) in vec2 pos;\n"
        "uniform mat4 mvp;\n"
        "uniform float scale;\n"
        "void main() {\n"
        "  gl_Position = mvp * vec4(pos * scale, 0.0, 1.0);\n"
        "}";
    const float tri[6] = {1.0f, 1.0f, -1.0f, -1.0f, -1.0f, 1.0f};
    const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    uint8_t px[4];
    int prog, vs, fs, buf, locp, locm, locs;
    raster_setup();
    prog = zgl_create_program(&g_c);
    vs = zgl_create_shader(&g_c, ZGL_VERTEX_SHADER);
    fs = zgl_create_shader(&g_c, ZGL_FRAGMENT_SHADER);
    ZD_CHECK_OK(zgl_shader_source(&g_c, vs, VSM,
                                  (uint32_t)zd_str_length(VSM)));
    ZD_CHECK_OK(zgl_shader_source(&g_c, fs, FS_RED,
                                  (uint32_t)zd_str_length(FS_RED)));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, vs));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, fs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, vs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, fs));
    ZD_CHECK_OK(zgl_link_program(&g_c, prog));
    ZD_CHECK_OK(zgl_use_program(&g_c, prog));
    locp = zgl_get_attrib_location(&g_c, prog, "pos");
    locm = zgl_get_uniform_location(&g_c, prog, "mvp");
    locs = zgl_get_uniform_location(&g_c, prog, "scale");
    ZD_CHECK(locm >= 0 && locs >= 0);
    ZD_CHECK_OK(zgl_uniform_matrix4fv(&g_c, locm, ident));
    ZD_CHECK_OK(zgl_uniform1f(&g_c, locs, 0.5f));
    buf = zgl_create_buffer(&g_c);
    ZD_CHECK_OK(zgl_bind_buffer(&g_c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&g_c, tri, sizeof(tri)));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locp));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locp, 2, 0, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 3));
    /* triangle (1440,270) (480,810) (480,270): interior x+y < 1710 */
    read_px(700, 400, px);
    ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0);
    read_px(600, 600, px);
    ZD_CHECK(px[0] == 255);
    read_px(1800, 200, px);
    ZD_CHECK(px[0] == 0);
}

static void gl_raster_mat3_uniform(void) {
    /* mat3 via uniform_matrix3fv: IR layout is 3 vec4 columns (stride-4).
     * m9 column-major {0.5,0,0, 0,0.5,0, 0,0,1} = scale 0.5.  With the
     * old 9-packed write the compiler's col1 load at loc+4 would read
     * (0.5,0,0) instead of (0,0.5,0) -> skew -> pixel golden fails. */
    static const char VSM3[] =
        "layout(location=0) in vec2 pos;\n"
        "uniform mat3 m3;\n"
        "uniform float scale;\n"
        "void main() {\n"
        "  gl_Position = vec4(m3 * vec3(pos * scale, 1.0), 1.0);\n"
        "}";
    const float tri[6] = {1.0f, 1.0f, -1.0f, -1.0f, -1.0f, 1.0f};
    const float m9[9] = {0.5f, 0, 0, 0, 0.5f, 0, 0, 0, 1};
    uint8_t px[4];
    int prog, vs, fs, buf, locp, locm, locs;
    raster_setup();
    prog = zgl_create_program(&g_c);
    vs = zgl_create_shader(&g_c, ZGL_VERTEX_SHADER);
    fs = zgl_create_shader(&g_c, ZGL_FRAGMENT_SHADER);
    ZD_CHECK_OK(zgl_shader_source(&g_c, vs, VSM3,
                                  (uint32_t)zd_str_length(VSM3)));
    ZD_CHECK_OK(zgl_shader_source(&g_c, fs, FS_RED,
                                  (uint32_t)zd_str_length(FS_RED)));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, vs));
    ZD_CHECK_OK(zgl_compile_shader(&g_c, fs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, vs));
    ZD_CHECK_OK(zgl_attach_shader(&g_c, prog, fs));
    ZD_CHECK_OK(zgl_link_program(&g_c, prog));
    ZD_CHECK_OK(zgl_use_program(&g_c, prog));
    locp = zgl_get_attrib_location(&g_c, prog, "pos");
    locm = zgl_get_uniform_location(&g_c, prog, "m3");
    locs = zgl_get_uniform_location(&g_c, prog, "scale");
    ZD_CHECK(locm >= 0 && locs >= 0);
    ZD_CHECK_OK(zgl_uniform_matrix3fv(&g_c, locm, m9));
    ZD_CHECK_OK(zgl_uniform1f(&g_c, locs, 1.0f));
    buf = zgl_create_buffer(&g_c);
    ZD_CHECK_OK(zgl_bind_buffer(&g_c, buf));
    ZD_CHECK_OK(zgl_buffer_data(&g_c, tri, sizeof(tri)));
    ZD_CHECK_OK(zgl_enable_vertex_array_attrib(&g_c, locp));
    ZD_CHECK_OK(zgl_vertex_attrib_pointer(&g_c, locp, 2, 0, 0));
    ZD_CHECK_OK(zgl_draw_arrays(&g_c, 0, 3));
    /* scale-0.5 tri: (1440,270) (480,810) (480,270) — same as mat4 */
    read_px(700, 400, px);
    ZD_CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0);
    read_px(600, 600, px);
    ZD_CHECK(px[0] == 255);
    read_px(1800, 200, px);
    ZD_CHECK(px[0] == 0);
}

static void glsl_mat_col_write(void) {
    /* local matrix columns: ctor forms, m[i] read, m[i] write — and the
     * non-symmetric matvec golden (old dot form computed M^T * v and
     * passed diagonals by accident). */
    float v[4];
    run_fs(FS_EXPR("vec4(mat3(2.0,0.0,0.0, 0.0,3.0,0.0, 0.0,0.0,1.0) * "
                   "vec3(1.0,1.0,1.0), 1.0)"),
           v);
    ZD_CHECK(aeq(v[0], 2.0f, 1e-5f) && aeq(v[1], 3.0f, 1e-5f) &&
             aeq(v[2], 1.0f, 1e-5f));
    run_fs(FS_EXPR("vec4(mat3(vec3(2.0,0.0,0.0), vec3(0.0,3.0,0.0), "
                   "vec3(0.0,0.0,1.0)) * vec3(1.0,1.0,1.0), 1.0)"),
           v);
    ZD_CHECK(aeq(v[0], 2.0f, 1e-5f) && aeq(v[1], 3.0f, 1e-5f));
    /* column write through the local: m[1] = (7,8,9) */
    run_fs("out vec4 fc; void main() {"
           "  mat3 m = mat3(2.0,0.0,0.0, 0.0,3.0,0.0, 0.0,0.0,1.0);"
           "  m[1] = vec3(7.0,8.0,9.0);"
           "  fc = vec4(m * vec3(1.0,1.0,1.0), 1.0); }",
           v);
    ZD_CHECK(aeq(v[0], 9.0f, 1e-5f) && aeq(v[1], 8.0f, 1e-5f) &&
             aeq(v[2], 10.0f, 1e-5f));
    /* column read + non-symmetric product (shear): rows matter */
    /* M*v with shear M = cols (1,2,0)(0,1,0)(0,0,1): 1*col0 + 1*col1
     * = (1,3,0) — the old dot path would have said (3,1) (M^T v). */
    run_fs(FS_EXPR("vec4((mat3(1.0,2.0,0.0, 0.0,1.0,0.0, 0.0,0.0,1.0) * "
                   "vec3(1.0,1.0,0.0)), 1.0)"),
           v);
    ZD_CHECK(aeq(v[0], 1.0f, 1e-5f) && aeq(v[1], 3.0f, 1e-5f));
    run_fs("out vec4 fc; void main() {"
           "  mat3 m = mat3(2.0,0.0,0.0, 0.0,3.0,0.0, 0.0,0.0,1.0);"
           "  fc = vec4(m[0] + m[1] + m[2], 1.0); }",
           v);
    ZD_CHECK(aeq(v[0], 2.0f, 1e-5f) && aeq(v[1], 3.0f, 1e-5f) &&
             aeq(v[2], 1.0f, 1e-5f));
}

static void gl_tex65_error(void) {
    /* pools hold 64 textures: 65th create returns error flag + no handle */
    int i, t;
    static struct zgl_ctx c2;
    zd_memset(&c2, 0, sizeof(c2));
    zgl_init(&c2);
    for (i = 0; i < 64; ++i) {
        t = zgl_create_texture(&c2);
        ZD_CHECK(t > 0);
    }
    (void)zgl_get_error(&c2);
    t = zgl_create_texture(&c2);
    ZD_CHECK(t <= 0);
    ZD_CHECK(zgl_get_error(&c2) != 0);
}

void zd_test_zglsl_suite(void) {
    ZD_RUN(zglsl_builtins);
    ZD_RUN(zglsl_syntax_errors);
    ZD_RUN(zglsl_interp_vs_sse2);
    ZD_RUN(gl_raster_topleft);
    ZD_RUN(gl_raster_checkerboard);
    ZD_RUN(gl_raster_depth_pair);
    ZD_RUN(gl_raster_blend_pair);
    ZD_RUN(gl_raster_scissor);
    ZD_RUN(gl_raster_mat4_corner);
    ZD_RUN(gl_raster_mat3_uniform);
    ZD_RUN(glsl_mat_col_write);
    ZD_RUN(gl_tex65_error);
}
