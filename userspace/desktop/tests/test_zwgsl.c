/* GLSL ES 3.00 front end (zwgsl): accepted shaders report their interface,
 * rejected shaders report the first error with its position. */

#include <zeroos/desktop/zwgsl.h>
#include "test_harness.h"

static struct zwgsl_info g_info;
static struct zwgsl_error g_err;

static int check(const char *src, int stage) {
    return zwgsl_check(src, zd_str_length(src), stage, &g_info, &g_err);
}

static int msg_has(const char *needle) {
    return zd_str_contains_ci(g_err.msg, needle);
}

static const char VS_OK[] =
    "#version 300 es\n"
    "// a vertex shader with two inputs, one output and one uniform\n"
    "in vec4 a_position;\n"
    "in vec2 a_uv;\n"
    "uniform float u_scale;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_uv * u_scale;\n"
    "    gl_Position = vec4(a_position.xy * u_scale, 0.0, 1.0);\n"
    "}\n";

static const char FS_OK[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 v_uv;\n"
    "out vec4 fragColor;\n"
    "uniform vec4 u_tint;\n"
    "float sq(float x) { return x * x; }\n"
    "void main() {\n"
    "    float d = dot(v_uv, v_uv);\n"
    "    if (d > 1.0) {\n"
    "        discard;\n"
    "    } else {\n"
    "        d = sq(d);\n"
    "    }\n"
    "    vec3 c = vec3(v_uv, 0.5);\n"
    "    fragColor = vec4(c, 1.0) * u_tint;\n"
    "    fragColor.rgb *= min(0.9, max(d, 0.1));\n"
    "}\n";

static void test_accepts_vertex(void) {
    ZD_CHECK_OK(check(VS_OK, ZWGSL_STAGE_VERTEX));
    ZD_CHECK(g_info.inputs == 2 && g_info.outputs == 1 && g_info.uniforms == 1);
    ZD_CHECK(g_info.functions == 1 && g_info.has_main);
}

static void test_accepts_fragment(void) {
    ZD_CHECK_OK(check(FS_OK, ZWGSL_STAGE_FRAGMENT));
    ZD_CHECK(g_info.inputs == 1 && g_info.outputs == 1 && g_info.uniforms == 1);
    ZD_CHECK(g_info.functions == 2 && g_info.has_main);
}

static void test_accepts_misc(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision highp float;\n"
        "const float k = 2.0;\n"
        "const vec2 o = vec2(1.0);\n"
        "float g(float a, float b) { return a * b + k; }\n"
        "vec4 h(vec3 p) {\n"
        "    vec4 c = vec4(0.0);\n"
        "    c.rgb = p;\n"
        "    c.a = length(p) + abs(-1.0);\n"
        "    return c;\n"
        "}\n"
        "void main() {\n"
        "    bool b = !(1.0 < 2.0) || true && 3.5e2 >= 1.0E-3;\n"
        "    int n = int(2.0);\n"
        "    float f = float(3) + g(1.0, 2.0);\n"
        "    vec3 v = normalize(vec3(o, 1.0));\n"
        "    f /= 2.0;\n"
        "    v *= 2.0;\n"
        "    gl_Position = h(v) + vec4(0.0);\n"
        "    if (b != false) { f = f - 1.0; }\n"
        "}\n";
    ZD_CHECK_OK(check(src, ZWGSL_STAGE_VERTEX));
    ZD_CHECK(g_info.has_main && g_info.functions == 3);
}

static void test_rejects_version(void) {
    ZD_CHECK_ERR(check("void main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(g_err.line == 1 && msg_has("first line"));
    ZD_CHECK_ERR(check("#version 310 es\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("300 es"));
    /* a missing main is reported at the end of the source */
    ZD_CHECK_ERR(check("#version 300 es\nfloat f() { return 1.0; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(g_err.line == 0 && msg_has("main"));
}

static void test_rejects_preprocessor_and_suffix(void) {
    ZD_CHECK_ERR(check("#version 300 es\n#define X 1\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(g_err.line == 2 && msg_has("preprocessor"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { float a = 1.0f; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("suffix"));
    ZD_CHECK_ERR(check("#version 300 es\nuniform mat4 m;\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("type"));
}

static void test_rejects_types(void) {
    /* the int literal and the float literal do not mix */
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() {\n    float a = 1 + 1.0;\n}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(g_err.line == 3 && msg_has("operand"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { float a = 1; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("initialiser"));
    ZD_CHECK_ERR(check("#version 300 es\nfloat f() { return 1; }\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("return type"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { vec3 v = vec3(1.0, 2.0); }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("components"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { if (1.0) { } }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("bool"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { float a = 1.0 ? 2.0 : 3.0; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
}

static void test_rejects_names_and_assignments(void) {
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { gl_Position = vec4(q); }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("undeclared identifier"));
    ZD_CHECK_ERR(check("#version 300 es\nuniform float u;\nvoid main() { u = 1.0; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("cannot assign"));
    ZD_CHECK_ERR(check("#version 300 es\nconst float k = 1.0;\nvoid main() { k = 2.0; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("cannot assign"));
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nvoid main() { gl_FragCoord = vec4(1.0); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    ZD_CHECK(msg_has("cannot assign"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { float a; float a; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("redeclaration"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { vec2 v; v.xx = vec2(1.0); }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("repeated"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { vec2 v; float x = v.z; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("outside"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { vec2 v; float x = v.xr; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("swizzle"));
    ZD_CHECK_OK(check("#version 300 es\nfloat g; void main() { g = 1.0; float a = g; }\n", ZWGSL_STAGE_VERTEX));
    ZD_CHECK_ERR(check("#version 300 es\nfloat g = 1.0; void main() { }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("only const"));
}

static void test_rejects_functions_and_main(void) {
    /* no recursion: a function is not visible inside its own body */
    ZD_CHECK_ERR(check("#version 300 es\nfloat f(float x) { return f(x); }\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("undeclared function"));
    ZD_CHECK_ERR(check("#version 300 es\nfloat f(float x) { return x; }\nvoid main() { float a = f(1.0, 2.0); }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("arguments"));
    ZD_CHECK_ERR(check("#version 300 es\nfloat f(float x) { return x; }\nvoid main() { float a = f(1); }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("argument type"));
    ZD_CHECK_ERR(check("#version 300 es\nfloat f() { return 1.0; }\nfloat f() { return 2.0; }\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("redefined"));
    ZD_CHECK_ERR(check("#version 300 es\nfloat main() { return 1.0; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("void main"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main(float x) { }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("void main"));
}

static void test_rejects_stage_and_control(void) {
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { discard; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("fragment"));
    /* a fragment shader needs a float precision before its first float */
    ZD_CHECK_ERR(check("#version 300 es\nin float f;\nvoid main() { }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    ZD_CHECK(msg_has("precision"));
    ZD_CHECK_OK(check("#version 300 es\nin float f;\nvoid main() { }\n", ZWGSL_STAGE_VERTEX));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { for (;;) { } }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("not supported"));
    ZD_CHECK_ERR(check("#version 300 es\nlayout(location = 0) uniform float u;\nvoid main() { }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { float a[2]; }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { float a = 1.0 }\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("';'"));
    ZD_CHECK_ERR(check("#version 300 es\nvoid main() { /* open\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
    ZD_CHECK(msg_has("comment"));
}

static void test_limits_and_arguments(void) {
    /* 100 nested parentheses exceed ZWGSL_MAX_NEST (64): a limit, not a parse */
    static char deep[1024];
    size_t i, p = 0;
    int r;
    const char head[] = "#version 300 es\nvoid main() { float a = ";
    const char tail[] = "; }\n";
    for (i = 0; head[i]; ++i) deep[p++] = head[i];
    for (i = 0; i < 100; ++i) deep[p++] = '(';
    deep[p++] = '1';
    deep[p++] = '.';
    deep[p++] = '0';
    for (i = 0; i < 100; ++i) deep[p++] = ')';
    for (i = 0; tail[i]; ++i) deep[p++] = tail[i];
    deep[p] = '\0';
    r = zwgsl_check(deep, p, ZWGSL_STAGE_VERTEX, &g_info, &g_err);
    ZD_CHECK(r == -ZD_ENOSPC);
    /* a moderate depth is fine */
    p = 0;
    for (i = 0; head[i]; ++i) deep[p++] = head[i];
    for (i = 0; i < 20; ++i) deep[p++] = '(';
    deep[p++] = '1';
    deep[p++] = '.';
    deep[p++] = '0';
    for (i = 0; i < 20; ++i) deep[p++] = ')';
    for (i = 0; tail[i]; ++i) deep[p++] = tail[i];
    ZD_CHECK_OK(zwgsl_check(deep, p, ZWGSL_STAGE_VERTEX, &g_info, &g_err));
    /* bad arguments are refused before parsing */
    ZD_CHECK_ERR(zwgsl_check(NULL, 4, ZWGSL_STAGE_VERTEX, &g_info, &g_err), ZD_EINVAL);
    ZD_CHECK_ERR(zwgsl_check("#version 300 es\n", 16, 7, &g_info, &g_err), ZD_EINVAL);
    ZD_CHECK_ERR(zwgsl_check("#version 300 es\n", 16, ZWGSL_STAGE_VERTEX, NULL, &g_err), ZD_EINVAL);
}

/* ---- executor ---------------------------------------------------------- */

static struct zwgsl_prog g_prog;

static int near(float a, float b) {
    float d = a - b;
    return d < 0.0001f && d > -0.0001f;
}

static int compile_frag(const char *src) {
    return zwgsl_compile(&g_prog, src, zd_str_length(src), ZWGSL_STAGE_FRAGMENT, &g_err);
}

static int var_is(const char *name, const float *want, int n) {
    float got[4];
    int gn = 0, i;
    int v = zwgsl_var_find(&g_prog, name, zd_str_length(name));
    if (v < 0 || zwgsl_var_get(&g_prog, v, got, &gn) != 0 || gn != n)
        return 0;
    for (i = 0; i < n; ++i) {
        if (!near(got[i], want[i]))
            return 0;
    }
    return 1;
}

static void test_exec_uniform_and_in(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision mediump float;\n"
        "uniform float u;\n"
        "in vec4 v;\n"
        "out vec4 color;\n"
        "void main() { color = vec4(u * 0.5, v.y, 0.25, 1.0); }\n";
    static const float uval[1] = {0.5f};
    static const float vval[4] = {0.0f, 0.5f, 0.0f, 0.0f};
    static const float want[4] = {0.25f, 0.5f, 0.25f, 1.0f};
    float out[4];
    int n = 0;
    ZD_CHECK_OK(compile_frag(src));
    ZD_CHECK(zwgsl_var_find(&g_prog, "u", 1) >= 0);
    ZD_CHECK(zwgsl_var_find(&g_prog, "color", 5) >= 0);
    ZD_CHECK(zwgsl_var_find(&g_prog, "missing", 7) < 0);
    /* in and uniform are set by the caller; out is read back */
    ZD_CHECK_OK(zwgsl_var_set(&g_prog, zwgsl_var_find(&g_prog, "u", 1), uval, 1));
    ZD_CHECK_OK(zwgsl_var_set(&g_prog, zwgsl_var_find(&g_prog, "v", 1), vval, 4));
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(var_is("color", want, 4));
    ZD_CHECK_OK(zwgsl_var_get(&g_prog, zwgsl_var_find(&g_prog, "color", 5), out, &n));
    ZD_CHECK(n == 4);
    /* an out variable cannot be set */
    ZD_CHECK_ERR(zwgsl_var_set(&g_prog, zwgsl_var_find(&g_prog, "color", 5), vval, 4), ZD_EINVAL);
    /* wrong component count is refused */
    ZD_CHECK_ERR(zwgsl_var_set(&g_prog, zwgsl_var_find(&g_prog, "v", 1), vval, 3), ZD_EINVAL);
}

static void test_exec_functions_and_flow(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision mediump float;\n"
        "float sq(float x) { return x * x; }\n"
        "vec3 mix2(vec3 a, vec3 b, float t) { return a + (b - a) * t; }\n"
        "out vec4 o;\n"
        "void main() {\n"
        "    float s = sq(3.0);\n"
        "    vec3 c = mix2(vec3(0.0), vec3(1.0, 2.0, 3.0), 0.5);\n"
        "    if (s > 8.0) { o = vec4(c, s); } else { o = vec4(0.0); }\n"
        "    if (s < 0.0) o = vec4(9.0);\n"
        "}\n";
    static const float want[4] = {0.5f, 1.0f, 1.5f, 9.0f};
    ZD_CHECK_OK(compile_frag(src));
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(var_is("o", want, 4));
    ZD_CHECK(zwgsl_discarded(&g_prog) == 0);
}

static void test_exec_builtins(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision mediump float;\n"
        "out vec4 o;\n"
        "void main() {\n"
        "    o = vec4(sqrt(16.0), floor(2.7), fract(2.75), abs(-3.0));\n"
        "    vec2 n = normalize(vec2(3.0, 4.0));\n"
        "    o.z = o.z + dot(n, n) + length(vec2(3.0, 4.0)) * 0.0;\n"
        "    o.w = min(o.w, 1.5) + max(0.0, 0.5);\n"
        "}\n";
    static const float want[4] = {4.0f, 2.0f, 1.75f, 2.0f};
    ZD_CHECK_OK(compile_frag(src));
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(var_is("o", want, 4));
}

static void test_exec_trig_and_swizzle(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision mediump float;\n"
        "out vec4 o;\n"
        "void main() {\n"
        "    vec4 p = vec4(0.0);\n"
        "    p.xz = vec2(1.0, 2.0);\n"
        "    p.y += 3.0;\n"
        "    o = p.wzyx;\n"
        "    o.x = sin(0.0) + cos(0.0);\n"
        "}\n";
    static const float want[4] = {1.0f, 2.0f, 3.0f, 1.0f};
    ZD_CHECK_OK(compile_frag(src));
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(var_is("o", want, 4));
}

static void test_exec_discard(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision mediump float;\n"
        "uniform float u;\n"
        "out vec4 o;\n"
        "void main() {\n"
        "    if (u > 0.5) discard;\n"
        "    o = vec4(1.0);\n"
        "}\n";
    static const float on[1] = {0.7f};
    static const float off[1] = {0.2f};
    static const float ones[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    static const float zeros[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int u;
    ZD_CHECK_OK(compile_frag(src));
    u = zwgsl_var_find(&g_prog, "u", 1);
    ZD_CHECK_OK(zwgsl_var_set(&g_prog, u, on, 1));
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(zwgsl_discarded(&g_prog) == 1);
    ZD_CHECK(var_is("o", zeros, 4));
    ZD_CHECK_OK(zwgsl_var_set(&g_prog, u, off, 1));
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(zwgsl_discarded(&g_prog) == 0);
    ZD_CHECK(var_is("o", ones, 4));
}

static void test_exec_errors(void) {
    ZD_CHECK_ERR(compile_frag("#version 300 es\nprecision mediump float;\nvoid f() {}\n"), ZD_EINVAL);
    ZD_CHECK_ERR(zwgsl_run(&g_prog), ZD_EINVAL); /* the failed compile left no main */
    ZD_CHECK_ERR(zwgsl_compile(NULL, "", 0, ZWGSL_STAGE_FRAGMENT, &g_err), ZD_EINVAL);
    ZD_CHECK_ERR(zwgsl_var_set(&g_prog, 0, NULL, 1), ZD_EINVAL);
}

static int g_tex_calls, g_tex_unit;
static float g_tex_s, g_tex_t;

static void test_tex_fn(void *ctx, int unit, float s, float t, float out[4]) {
    (void)ctx;
    g_tex_calls++;
    g_tex_unit = unit;
    g_tex_s = s;
    g_tex_t = t;
    out[0] = s;
    out[1] = t;
    out[2] = 0.0f;
    out[3] = 1.0f;
}

static void test_sampler_rules(void) {
    /* a uniform sampler and texture(sampler2D, vec2) check */
    ZD_CHECK_OK(check("#version 300 es\nprecision mediump float;\nuniform sampler2D s;\n"
                      "in vec2 uv;\nout vec4 c;\nvoid main() { c = texture(s, uv) + vec4(0.0); }\n",
                      ZWGSL_STAGE_FRAGMENT));
    /* sampler2D is a uniform-only type: no locals, parameters, non-uniform globals, or returns */
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nout vec4 c;\n"
                       "void main() { sampler2D s; c = vec4(0.0); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nout vec4 c;\n"
                       "void f(sampler2D s) { }\nvoid main() { c = vec4(0.0); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nin sampler2D s;\nout vec4 c;\n"
                       "void main() { c = vec4(0.0); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nout vec4 c;\n"
                       "void main() { c = vec4(sampler2D(0.0)); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    /* texture needs a sampler and a vec2 */
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nuniform sampler2D s;\nout vec4 c;\n"
                       "void main() { c = texture(s, 1.0); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
    ZD_CHECK_ERR(check("#version 300 es\nprecision mediump float;\nuniform sampler2D s;\nout vec4 c;\n"
                       "void main() { c = texture(vec4(0.0), vec2(0.0)); }\n", ZWGSL_STAGE_FRAGMENT), ZD_EINVAL);
}

static void test_exec_texture(void) {
    static const char src[] =
        "#version 300 es\n"
        "precision mediump float;\n"
        "uniform sampler2D tex;\n"
        "in vec2 v_uv;\n"
        "out vec4 color;\n"
        "void main() { color = texture(tex, v_uv) * 0.5; }\n";
    static const float unit[1] = {3.0f};
    static const float uv[2] = {0.25f, 0.75f};
    static const float want[4] = {0.125f, 0.375f, 0.0f, 0.5f};
    static const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ZD_CHECK_OK(compile_frag(src));
    ZD_CHECK_OK(zwgsl_var_set(&g_prog, zwgsl_var_find(&g_prog, "tex", 3), unit, 1));
    ZD_CHECK_OK(zwgsl_var_set(&g_prog, zwgsl_var_find(&g_prog, "v_uv", 4), uv, 2));
    zwgsl_set_texture_fn(&g_prog, test_tex_fn, NULL);
    g_tex_calls = 0;
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(g_tex_calls == 1 && g_tex_unit == 3);
    ZD_CHECK(g_tex_s == 0.25f && g_tex_t == 0.75f);
    ZD_CHECK(var_is("color", want, 4));
    /* without a hook texture() gives zero */
    zwgsl_set_texture_fn(&g_prog, NULL, NULL);
    ZD_CHECK_OK(zwgsl_run(&g_prog));
    ZD_CHECK(var_is("color", zero, 4));
}

void zd_test_zwgsl_suite(void) {
    ZD_RUN(test_exec_uniform_and_in);
    ZD_RUN(test_exec_functions_and_flow);
    ZD_RUN(test_exec_builtins);
    ZD_RUN(test_exec_trig_and_swizzle);
    ZD_RUN(test_exec_discard);
    ZD_RUN(test_exec_errors);
    ZD_RUN(test_sampler_rules);
    ZD_RUN(test_exec_texture);
    ZD_RUN(test_accepts_vertex);
    ZD_RUN(test_accepts_fragment);
    ZD_RUN(test_accepts_misc);
    ZD_RUN(test_rejects_version);
    ZD_RUN(test_rejects_preprocessor_and_suffix);
    ZD_RUN(test_rejects_types);
    ZD_RUN(test_rejects_names_and_assignments);
    ZD_RUN(test_rejects_functions_and_main);
    ZD_RUN(test_rejects_stage_and_control);
    ZD_RUN(test_limits_and_arguments);
}
