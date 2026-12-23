/* zwgsl tests — WGSL subset compiler + IR interpreter. */

#include "test_harness.h"
#include <zeroos/desktop/zwgsl.h>

static const char BASIC_SRC[] =
"struct U { mvp : mat4x4<f32>, color : vec4<f32> };\n"
"@group(0) @binding(0) var<uniform> u : U;\n"
"struct VO { @builtin(position) pos : vec4<f32>, @location(0) vCol : vec3<f32> };\n"
"@vertex fn vs(@location(0) aPos : vec3<f32>, @location(1) aCol : vec3<f32>) -> VO {\n"
"  return VO(u.mvp * vec4<f32>(aPos, 1.0), aCol);\n"
"}\n"
"@fragment fn fs(@location(0) vCol : vec3<f32>) -> @location(0) vec4<f32> {\n"
"  return vec4<f32>(vCol, 1.0);\n"
"}\n";

static void wgsl_compile_basic(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, BASIC_SRC, (uint32_t)sizeof(BASIC_SRC) - 1));
    ZD_CHECK(p.vs_len > 0 && p.fs_len > 0);
    ZD_CHECK(p.vs_start == 0);
    ZD_CHECK(p.attr_count == 2 && p.attr_size[0] == 3 && p.attr_size[1] == 3);
    ZD_CHECK(p.vary_count == 1 && p.vary_size[0] == 3);
    ZD_CHECK(zd_str_equal(p.attr_names[0], "aPos"));
    ZD_CHECK(zd_str_equal(p.attr_names[1], "aCol"));
    /* std140: mat4 at 0 (64B), vec4 at 64 -> block 80 */
    ZD_CHECK(p.uni_count == 2); /* U (block) + VO (return struct) */
    ZD_CHECK(p.unis[0].is_uni_block && p.unis[0].size == 80);
    ZD_CHECK(p.unis[0].fields[0].offset == 0 && p.unis[0].fields[1].offset == 64);
    ZD_CHECK(p.uni_size == 80);
}

static void wgsl_run_vs(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float mvp[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1 };
    float pos[3] = { 1, 2, 3 }, col[3] = { 0.5f, 0.25f, 0.125f };
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, BASIC_SRC, (uint32_t)sizeof(BASIC_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    zd_memcpy(ctx.uniforms, mvp, sizeof(mvp));
    ctx.uniforms[16] = 0.9f;
    ctx.uniforms[17] = 0.8f;
    ctx.uniforms[18] = 0.7f;
    ctx.uniforms[19] = 1.0f;
    ctx.attrs[0] = pos;
    ctx.attrs[1] = col;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    /* mvp * (1,2,3,1) = (1+1, 2+2, 3+3, 1) */
    ZD_CHECK(ctx.pos[0] == 2 && ctx.pos[1] == 4 && ctx.pos[2] == 6 &&
             ctx.pos[3] == 1);
    ZD_CHECK(ctx.varyings[0][0] == 0.5f && ctx.varyings[0][1] == 0.25f);
    ZD_CHECK_OK(zwgsl_run(&ir, p.fs_start, p.fs_len, &ctx));
    ZD_CHECK(ctx.frag[0] == 0.5f && ctx.frag[3] == 1.0f);
}

/* expression coverage: arithmetic, swizzles, builtins, branches */
static const char EXPR_SRC[] =
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  let s = a.x + a.y * 2.0 - 4.0 / 2.0;\n"
"  let d = dot(a, a);\n"
"  let n = normalize(vec3<f32>(3.0, 0.0, 4.0));\n"
"  let l = length(vec2<f32>(3.0, 4.0));\n"
"  let m = max(vec2<f32>(1.0, 5.0), vec2<f32>(2.0, 3.0));\n"
"  let mn = min(abs(vec2<f32>(-1.0, -7.0)), vec2<f32>(6.0, 6.0));\n"
"  let q = sqrt(vec2<f32>(9.0, 16.0));\n"
"  let fl = floor(vec2<f32>(1.7, -1.2));\n"
"  let mx = mix(0.0, 10.0, 0.25);\n"
"  let cp = clamp(9.0, 0.0, 4.0);\n"
"  let st = step(1.0, 3.0);\n"
"  var acc = 0.0;\n"
"  if (a.x > 0.0) { acc = s + d + l + m.x + mn.y + q.x + fl.y + mx + cp + st; }\n"
"  else { acc = -1.0; }\n"
"  acc = acc + n.x;\n"
"  return vec4<f32>(acc, a.wzyx.x, a.x * -2.0, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> {\n"
"  discard;\n"
"  return vec4<f32>(1.0, 1.0, 1.0, 1.0);\n"
"}\n";

static void wgsl_exprs(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 2, 3, 4, 7 };
    /* s = 2 + 6 - 2 = 6; d = 4+9+16+49 = 78; l = 5; m.x = 2; mn.y = 6;
     * q.x = 3; fl.y = -2; mx = 2.5; cp = 4; st = 1; n.x = 0.6;
     * acc = 6+78+5+2+6+3-2+2.5+4+1 = 105.5 + 0.6 = 106.1 */
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, EXPR_SRC, (uint32_t)sizeof(EXPR_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] > 106.09f && ctx.pos[0] < 106.11f);
    ZD_CHECK(ctx.pos[1] == 7);   /* a.wzyx.x == a.w */
    ZD_CHECK(ctx.pos[2] == -4);  /* a.x * -2 */
    ZD_CHECK(ctx.pos[3] == 1);
    /* else branch */
    a[0] = -1;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] > -0.41f && ctx.pos[0] < -0.39f); /* -1 + 0.6 */
    /* discard */
    zd_memset(&ctx, 0, sizeof(ctx));
    ZD_CHECK_OK(zwgsl_run(&ir, p.fs_start, p.fs_len, &ctx));
    ZD_CHECK(ctx.discard == 1);
}

static void wgsl_std140(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static const char SRC[] =
    "struct S { a : f32, b : vec2<f32>, c : vec3<f32>, d : vec4<f32>,\n"
    "           m : mat4x4<f32> };\n"
    "@group(0) @binding(0) var<uniform> u : S;\n"
    "@vertex fn vs() -> @builtin(position) vec4<f32> {\n"
    "  return vec4<f32>(u.a + u.b.x + u.c.y + u.d.z + u.m[0].x, 0.0, 0.0, 1.0);\n"
    "}\n"
    "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, SRC, (uint32_t)sizeof(SRC) - 1));
    ZD_CHECK(p.unis[0].fields[0].offset == 0);   /* f32 */
    ZD_CHECK(p.unis[0].fields[1].offset == 8);   /* vec2 align 8 */
    ZD_CHECK(p.unis[0].fields[2].offset == 16);  /* vec3 align 16 */
    ZD_CHECK(p.unis[0].fields[3].offset == 32);  /* vec4 align 16 */
    ZD_CHECK(p.unis[0].fields[4].offset == 48);  /* mat4 4x16 */
    ZD_CHECK(p.uni_size == 112);                 /* 48+64 */
    (void)zwgsl_layout(&p.unis[0]);
}

/* negative battery: empty / truncation / overflow / bad-enum / bad-type /
 * absurd count */
static void wgsl_neg(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    zwgsl_ir_reset(&ir);
    /* empty */
    ZD_CHECK_ERR(zwgsl_compile(&ir, &p, "", 0), ZD_EINVAL);
    /* truncated / unbalanced */
    {
        static const char s1[] = "@vertex fn vs() -> vec4<f32> { return";
        ZD_CHECK_ERR(zwgsl_compile(&ir, &p, s1, (uint32_t)sizeof(s1) - 1),
                     ZD_EINVAL);
    }
    /* unknown function (bad enum) */
    {
        static const char s2[] =
        "@vertex fn vs() -> @builtin(position) vec4<f32> {\n"
        "  return vec4<f32>(bogus(1.0), 0.0, 0.0, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
        ZD_CHECK_ERR(zwgsl_compile(&ir, &p, s2, (uint32_t)sizeof(s2) - 1),
                     ZD_EINVAL);
    }
    /* unknown identifier */
    {
        static const char s3[] =
        "@vertex fn vs() -> @builtin(position) vec4<f32> {\n"
        "  return vec4<f32>(nope, 0.0, 0.0, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
        ZD_CHECK_ERR(zwgsl_compile(&ir, &p, s3, (uint32_t)sizeof(s3) - 1),
                     ZD_EINVAL);
    }
    /* bad type name */
    {
        static const char s4[] =
        "@vertex fn vs() -> @builtin(position) vec4<f32> {\n"
        "  var x : qbert = 1.0; return vec4<f32>(1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
        ZD_CHECK_ERR(zwgsl_compile(&ir, &p, s4, (uint32_t)sizeof(s4) - 1),
                     ZD_EINVAL);
    }
    /* missing fragment entry */
    {
        static const char s5[] =
        "@vertex fn vs() -> @builtin(position) vec4<f32> {\n"
        "  return vec4<f32>(1.0); }\n";
        ZD_CHECK_ERR(zwgsl_compile(&ir, &p, s5, (uint32_t)sizeof(s5) - 1),
                     ZD_EINVAL);
    }
    /* absurd register pressure: 25 nested lets */
    {
        static char big[4096];
        uint32_t off = 0, i;
        static const char head[] =
        "@vertex fn vs() -> @builtin(position) vec4<f32> {\n";
        static const char tail[] =
        "  return vec4<f32>(r0, 0.0, 0.0, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
        for (i = 0; i < sizeof(head) - 1; ++i)
            big[off++] = head[i];
        for (i = 0; i < 30; ++i) {
            big[off++] = ' ';
            big[off++] = ' ';
            big[off++] = 'l';
            big[off++] = 'e';
            big[off++] = 't';
            big[off++] = ' ';
            big[off++] = 'r';
            big[off++] = (char)('0' + i / 10);
            big[off++] = (char)('0' + i % 10);
            big[off++] = ' ';
            big[off++] = '=';
            big[off++] = ' ';
            big[off++] = (char)('0' + (i % 9) + 1);
            big[off++] = '.';
            big[off++] = '0';
            big[off++] = ';';
            big[off++] = '\n';
        }
        for (i = 0; i < sizeof(tail) - 1; ++i)
            big[off++] = tail[i];
        ZD_CHECK_ERR(zwgsl_compile(&ir, &p, big, off), ZD_EOVERFLOW);
    }
    /* bad args */
    ZD_CHECK_ERR(zwgsl_compile(NULL, &p, BASIC_SRC, 10), ZD_EINVAL);
    ZD_CHECK_ERR(zwgsl_compile(&ir, NULL, BASIC_SRC, 10), ZD_EINVAL);
    ZD_CHECK_ERR(zwgsl_run(&ir, 0, 0, NULL), ZD_EINVAL);
}

void zd_test_zwgsl_suite(void) {
    ZD_RUN(wgsl_compile_basic);
    ZD_RUN(wgsl_run_vs);
    ZD_RUN(wgsl_exprs);
    ZD_RUN(wgsl_std140);
    ZD_RUN(wgsl_neg);
}
