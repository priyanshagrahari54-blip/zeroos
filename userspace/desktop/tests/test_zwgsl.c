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
        for (i = 0; i < 60; ++i) { /* ZWGSL_REGS 48: 60 pinned lets overflow */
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


/* §5.3 goldens: the same math builtins as GLSL */
static const char TRIG_SRC[] =
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  let r = radians(180.0);\n"
"  let d = degrees(r);\n"
"  let s = sin(r) + cos(0.0) + tan(0.0);\n"
"  let as = asin(0.5) + acos(0.5);\n"
"  let at = atan(1.0) + atan2(1.0, 1.0);\n"
"  let pw = pow(2.0, 10.0);\n"
"  let ex = exp(0.0) + log(1.0) + exp2(3.0) + log2(8.0);\n"
"  let iv = inverseSqrt(4.0);\n"
"  let sg = sign(-3.0);\n"
"  let ce = ceil(1.2);\n"
"  let fr = fract(1.25);\n"
"  let md = mod(7.0, 3.0);\n"
"  let ss = smoothstep(0.2, 0.6, 0.35);\n"
"  return vec4<f32>(r + s + as + at + pw + ex + iv + sg + ce + fr + md + ss + d,\n"
"                   a.x, 0.0, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";

static void wgsl_builtins_math(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 1, 2, 3, 4 };
    /* r=pi d=180 s=0+1+0=1 as=0.5236+1.0472=1.5708 at=0.7854*2=1.5708
     * pw=1024 ex=1+0+8+3=12 iv=0.5 sg=-1 ce=2 fr=0.25 md=1 ss=0.316406
     * sum = 3.14159+1+1.5708+1.5708+1024+12+0.5-1+2+0.25+1+0.316406+180 */
    float expect = 3.14159265f + 1 + 1.5707963f + 1.5707963f + 1024 + 12 +
                   0.5f - 1 + 2 + 0.25f + 1 + 0.316406f + 180;
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, TRIG_SRC, (uint32_t)sizeof(TRIG_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] > expect - 0.02f && ctx.pos[0] < expect + 0.02f);
}

static const char VEC_SRC[] =
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  let di = distance(vec2<f32>(0.0, 0.0), vec2<f32>(3.0, 4.0));\n"
"  let cr = cross(vec3<f32>(1.0, 0.0, 0.0), vec3<f32>(0.0, 1.0, 0.0));\n"
"  let rf = reflect(vec3<f32>(1.0, -1.0, 0.0), vec3<f32>(0.0, 1.0, 0.0));\n"
"  let ra = refract(vec3<f32>(0.0, -1.0, 0.0), vec3<f32>(0.0, 1.0, 0.0), 1.0);\n"
"  return vec4<f32>(di + cr.z + rf.y + ra.y, a.x, 0.0, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";

static void wgsl_builtins_vec(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 1, 2, 3, 4 };
    /* di=5 cr.z=1 rf.y=1 ra.y=-1 -> 5+1+1-1 = 6 */
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, VEC_SRC, (uint32_t)sizeof(VEC_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] > 5.99f && ctx.pos[0] < 6.01f);
}

static const char LOOP_SRC[] =
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  var i = 0.0;\n"
"  var acc = 0.0;\n"
"  while (i < 3.0) { acc = acc + 0.25; i = i + 1.0; }\n"
"  var j = 0.0;\n"
"  for (var k = 0.0; k < 4.0; k = k + 1.0) { acc = acc + k * 2.0; }\n"
"  return vec4<f32>(acc, a.x, 0.0, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";

static void wgsl_loops(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 1, 2, 3, 4 };
    /* while: 0.75; for: 0+2+4+6 = 12 -> 12.75 */
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, LOOP_SRC, (uint32_t)sizeof(LOOP_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] > 12.74f && ctx.pos[0] < 12.76f);
}

static const char FS_GLSL_STYLE[] =
"@group(0) @binding(1) var samp : sampler;\n"
"@group(0) @binding(0) var tex : texture_2d<f32>;\n"
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  return a;\n"
"}\n"
"@fragment fn fs(@location(0) uv : vec2<f32>) -> @location(0) vec4<f32> {\n"
"  let t = textureSample(tex, samp, uv);\n"
"  let tb = textureSample(tex, samp, uv);\n"
"  return vec4<f32>(t.x + tb.x, t.y, 0.0, 1.0);\n"
"}\n";

static void wgsl_fs_tex(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    static uint8_t tex[2 * 2 * 4];
    uint32_t i;
    for (i = 0; i < 2 * 2 * 4; ++i)
        tex[i] = (uint8_t)(i / 4) * 64;
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, FS_GLSL_STYLE,
                              (uint32_t)sizeof(FS_GLSL_STYLE) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.tex = tex;
    ctx.tex_w = 2;
    ctx.tex_h = 2;
    ctx.tex_wrap_s = 1;
    ctx.tex_wrap_t = 1;
    ctx.varyings[0][0] = 0.5f;
    ctx.varyings[0][1] = 0.5f;
    ZD_CHECK_OK(zwgsl_run(&ir, p.fs_start, p.fs_len, &ctx));
    /* texel bilinear at center = 0.375 avg of row sums -> t.x = 0.5+0.75/.. */
    ZD_CHECK(ctx.frag[3] == 1);
    ZD_CHECK(ctx.frag[0] > ctx.frag[1]); /* 2 samples summed */
}

static void wgsl_swizzle_write(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 1, 2, 3, 4 };
    static const char SRC[] =
    "@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
    "  var v = a;\n"
    "  v.xz = a.wy;\n"
    "  return vec4<f32>(v.x, v.y, v.z, 1.0);\n"
    "}\n"
    "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, SRC, (uint32_t)sizeof(SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    /* v.xz = (a.w, a.y) = (4, 2) -> v = (4, 2, 2, 4) */
    ZD_CHECK(ctx.pos[0] == 4 && ctx.pos[1] == 2 && ctx.pos[2] == 2);
}

static void wgsl_if_nested(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 3, 0, 0, 1 };
    static const char SRC[] =
    "@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
    "  var r = 0.0;\n"
    "  if (a.x > 5.0) { r = 1.0; }\n"
    "  else if (a.x > 2.0) { if (a.x > 4.0) { r = 2.0; } else { r = 3.0; } }\n"
    "  else { r = 4.0; }\n"
    "  return vec4<f32>(r, 0.0, 0.0, 1.0);\n"
    "}\n"
    "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, SRC, (uint32_t)sizeof(SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] == 3); /* else-if branch, inner else */
}


/* §5.3 goldens: user fn, pointer params, arrays */
static const char FN_SRC[] =
"fn add2(a : f32, b : f32) -> f32 {\n"
"  return a + b;\n"
"}\n"
"fn pick(x : f32) -> f32 {\n"
"  if (x > 0.0) { return 10.0; }\n"
"  return -10.0;\n"
"}\n"
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  let s = add2(1.5, 2.25);\n"
"  let t = pick(a.x) + pick(-1.0);\n"
"  return vec4<f32>(s, t, add2(s, s), 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";

static void wgsl_user_fn(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 3, 0, 0, 1 };
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, FN_SRC, (uint32_t)sizeof(FN_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] == 3.75f);   /* add2(1.5, 2.25) */
    ZD_CHECK(ctx.pos[1] == 0);       /* 10 + (-10) */
    ZD_CHECK(ctx.pos[2] == 7.5f);    /* add2(s, s) */
}

static const char PTR_SRC[] =
"fn bump(p : ptr<function, f32>) {\n"
"  *p = *p + 1.0;\n"
"}\n"
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  var n = 0.0;\n"
"  bump(&n);\n"
"  bump(&n);\n"
"  bump(&n);\n"
"  return vec4<f32>(n, a.x, 0.0, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";

static void wgsl_ptr_params(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 1, 2, 3, 4 };
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, PTR_SRC, (uint32_t)sizeof(PTR_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] == 3); /* bumped 3 times */
}

static const char ARR_SRC[] =
"fn sum(p : ptr<function, f32>, n : f32) -> f32 {\n"
"  var s = 0.0;\n"
"  for (var i = 0.0; i < n; i = i + 1.0) {\n"
"    s = s + p[i];\n"
"  }\n"
"  return s;\n"
"}\n"
"@vertex fn vs(@location(0) a : vec4<f32>) -> @builtin(position) vec4<f32> {\n"
"  var v = array<f32, 4>(1.0, 2.0, 3.0, 4.0);\n"
"  v[1] = 10.0;\n"
"  let s = sum(&v, 4.0);\n"
"  return vec4<f32>(s, v[1], 0.0, 1.0);\n"
"}\n"
"@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }\n";

static void wgsl_array(void) {
    static struct zwgsl_ir ir;
    static struct zwgsl_prog p;
    static struct zwgsl_vctx ctx;
    float a[4] = { 1, 2, 3, 4 };
    zwgsl_ir_reset(&ir);
    ZD_CHECK_OK(zwgsl_compile(&ir, &p, ARR_SRC, (uint32_t)sizeof(ARR_SRC) - 1));
    zd_memset(&ctx, 0, sizeof(ctx));
    ctx.attrs[0] = a;
    ZD_CHECK_OK(zwgsl_run(&ir, p.vs_start, p.vs_len, &ctx));
    ZD_CHECK(ctx.pos[0] == 18);  /* 1+10+3+4 */
    ZD_CHECK(ctx.pos[1] == 10);  /* v[1] store visible */
}

void zd_test_zwgsl_suite(void) {
    ZD_RUN(wgsl_compile_basic);
    ZD_RUN(wgsl_run_vs);
    ZD_RUN(wgsl_exprs);
    ZD_RUN(wgsl_std140);
    ZD_RUN(wgsl_neg);
    ZD_RUN(wgsl_builtins_math);
    ZD_RUN(wgsl_builtins_vec);
    ZD_RUN(wgsl_loops);
    ZD_RUN(wgsl_fs_tex);
    ZD_RUN(wgsl_swizzle_write);
    ZD_RUN(wgsl_if_nested);
    ZD_RUN(wgsl_user_fn);
    ZD_RUN(wgsl_ptr_params);
    ZD_RUN(wgsl_array);
}
