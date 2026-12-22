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
    ZD_CHECK_ERR(check("#version 300 es\nuniform sampler2D s;\nvoid main() {}\n", ZWGSL_STAGE_VERTEX), ZD_EINVAL);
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

void zd_test_zwgsl_suite(void) {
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
