/* WGSL compute subset (zwgpu_wgsl): compile errors with positions, and
 * dispatch results on storage buffers. */

#include <zeroos/desktop/zwgpu_wgsl.h>
#include "test_harness.h"

static struct zwgpu_wgsl_prog g_p;
static struct zwgpu_wgsl_error g_e;

static int compile(const char *src) {
    return zwgpu_wgsl_compile(&g_p, src, zd_str_length(src), &g_e);
}

static void put_u32(uint8_t *d, uint32_t k, uint32_t v) {
    d[k * 4] = (uint8_t)v;
    d[k * 4 + 1] = (uint8_t)(v >> 8);
    d[k * 4 + 2] = (uint8_t)(v >> 16);
    d[k * 4 + 3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *d, uint32_t k) {
    return (uint32_t)d[k * 4] | ((uint32_t)d[k * 4 + 1] << 8) | ((uint32_t)d[k * 4 + 2] << 16) |
           ((uint32_t)d[k * 4 + 3] << 24);
}

static float get_f32(const uint8_t *d, uint32_t k) {
    union { float f; uint32_t u; } x;
    x.u = get_u32(d, k);
    return x.f;
}

static void put_f32(uint8_t *d, uint32_t k, float f) {
    union { float f; uint32_t u; } x;
    x.f = f;
    put_u32(d, k, x.u);
}

static void test_compile_accepts(void) {
    /* a compute entry point with a storage array, a for loop and a let */
    static const char src[] =
        "@group(0) @binding(0) var<storage, read_write> data: array<u32>;\n"
        "@compute @workgroup_size(4)\n"
        "fn main(@builtin(global_invocation_id) id: vec3<u32>) {\n"
        "    let i = id.x;\n"
        "    var acc: u32 = 0u;\n"
        "    for (var k = 0u; k < 3u; k++) {\n"
        "        acc += k;\n"
        "    }\n"
        "    if (i < arrayLength(&data)) {\n"
        "        data[i] = acc + i;\n"
        "    }\n"
        "}\n";
    ZD_CHECK_OK(compile(src));
    ZD_CHECK(g_p.ok && g_p.nbind == 1 && g_p.bind[0].elem == ZWGPU_WT_U32 && g_p.bind[0].read_only == 0);
    ZD_CHECK(g_p.wg[0] == 4 && g_p.wg[1] == 1 && g_p.wg[2] == 1);
}

static void test_compile_rejects(void) {
    /* a read-only storage array cannot be assigned */
    ZD_CHECK_ERR(compile("@group(0) @binding(0) var<storage> a: array<u32>;\n"
                         "@compute @workgroup_size(1) fn main() { a[0] = 1u; }\n"), ZD_EINVAL);
    ZD_CHECK(zd_str_contains_ci(g_e.msg, "read-only"));
    /* types must agree */
    ZD_CHECK_ERR(compile("@group(0) @binding(0) var<storage, read_write> a: array<f32>;\n"
                         "@compute @workgroup_size(1) fn main() { a[0] = 1u; }\n"), ZD_EINVAL);
    ZD_CHECK(g_e.line == 2 && zd_str_contains_ci(g_e.msg, "type"));
    /* let cannot be assigned, undeclared names fail, and a bool if needs bool */
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { let x = 1u; x = 2u; }\n"), ZD_EINVAL);
    ZD_CHECK(zd_str_contains_ci(g_e.msg, "let"));
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { y = 2u; }\n"), ZD_EINVAL);
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { if (1u) { } }\n"), ZD_EINVAL);
    /* the entry point needs @compute and @workgroup_size; the size is limited */
    ZD_CHECK_ERR(compile("@workgroup_size(1) fn main() { }\n"), ZD_EINVAL);
    ZD_CHECK_ERR(compile("@compute fn main() { }\n"), ZD_EINVAL);
    ZD_CHECK_ERR(compile("@compute @workgroup_size(16, 16, 2) fn main() { }\n"), ZD_EINVAL);
    /* a second entry point, a helper function, and a return type are refused */
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { }\n"
                         "@compute @workgroup_size(1) fn other() { }\n"), ZD_EINVAL);
    ZD_CHECK_ERR(compile("fn helper() { }\n@compute @workgroup_size(1) fn main() { }\n"), ZD_EINVAL);
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() -> u32 { }\n"), ZD_EINVAL);
    /* a float literal is not an index, and a let needs an initialiser */
    ZD_CHECK_ERR(compile("@group(0) @binding(0) var<storage, read_write> a: array<u32>;\n"
                         "@compute @workgroup_size(1) fn main() { a[1.0] = 1u; }\n"), ZD_EINVAL);
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { let x: u32; }\n"), ZD_EINVAL);
    /* break outside a loop */
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { break; }\n"), ZD_EINVAL);
    /* an unterminated block */
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1) fn main() { let x = 1u;\n"), ZD_EINVAL);
    /* the source error has a position */
    ZD_CHECK_ERR(compile("@compute @workgroup_size(1)\nfn main() {\n    let x = @;\n}\n"), ZD_EINVAL);
    ZD_CHECK(g_e.line == 3);
}

static void test_run_arith_and_loop(void) {
    /* out[i] = (i * 3 + 1) for the first half, and a float path too */
    static const char src[] =
        "@group(0) @binding(0) var<storage, read_write> out: array<u32>;\n"
        "@group(0) @binding(1) var<storage, read> inp: array<f32>;\n"
        "@group(0) @binding(2) var<storage, read_write> fout: array<f32>;\n"
        "@compute @workgroup_size(8)\n"
        "fn main(@builtin(global_invocation_id) id: vec3<u32>) {\n"
        "    let i = id.x;\n"
        "    var s = 0u;\n"
        "    for (var k = 0u; k < i; k++) {\n"
        "        if (k == 3u) { break; }\n"
        "        s = s + 1u;\n"
        "    }\n"
        "    out[i] = s * 10u + i * 3u;\n"
        "    fout[i] = inp[i] * 2.0 + 0.5;\n"
        "}\n";
    static uint8_t inp[8 * 4], fout[8 * 4], outb[8 * 4];
    struct zwgpu_wgsl_bind binds[3];
    uint32_t i;
    ZD_CHECK_OK(compile(src));
    for (i = 0; i < 8; ++i)
        put_f32(inp, i, (float)i);
    binds[0].group = 0; binds[0].binding = 0; binds[0].data = outb; binds[0].size = 32;
    binds[1].group = 0; binds[1].binding = 1; binds[1].data = inp; binds[1].size = 32;
    binds[2].group = 0; binds[2].binding = 2; binds[2].data = fout; binds[2].size = 32;
    ZD_CHECK_OK(zwgpu_wgsl_dispatch(&g_p, binds, 3, 1, 1, 1));
    /* s counts k < i up to 3: i=0..3 -> s=i, i>=4 -> s=3 */
    ZD_CHECK(get_u32(outb, 0) == 0u + 0u);
    ZD_CHECK(get_u32(outb, 2) == 2u * 10u + 6u);
    ZD_CHECK(get_u32(outb, 5) == 3u * 10u + 15u);
    ZD_CHECK(get_f32(fout, 3) == 6.5f && get_f32(fout, 7) == 14.5f);
    ZD_CHECK(g_p.oob_count == 0);
}

static void test_run_builtins_and_oob(void) {
    /* builtins: local and workgroup ids; an out-of-bounds write is dropped and
     * a read yields 0 */
    static const char src[] =
        "@group(0) @binding(0) var<storage, read_write> a: array<i32>;\n"
        "@compute @workgroup_size(2, 2)\n"
        "fn main(@builtin(global_invocation_id) g: vec3<u32>,\n"
        "        @builtin(local_invocation_id) l: vec3<u32>,\n"
        "        @builtin(workgroup_id) w: vec3<u32>) {\n"
        "    let gi = g.y * 4u + g.x;\n"
        "    a[gi] = i32(l.x * 10u + l.y) + i32(w.x) * 100;\n"
        "    a[gi + 100u] = 5;\n"
        "    let z = a[gi + 1000u];\n"
        "    a[gi] = a[gi] + min(max(z, -1), 7) + abs(-2);\n"
        "}\n";
    static uint8_t buf[4 * 4 * 4];
    struct zwgpu_wgsl_bind b;
    uint32_t i;
    ZD_CHECK_OK(compile(src));
    for (i = 0; i < 16; ++i)
        put_u32(buf, i, 0u);
    b.group = 0; b.binding = 0; b.data = buf; b.size = sizeof(buf);
    /* a 4x2 dispatch of 2x2 workgroups: the second workgroup row has w.x = 1 */
    ZD_CHECK_OK(zwgpu_wgsl_dispatch(&g_p, &b, 1, 2, 1, 1));
    /* gi = 0: local (0,0), workgroup (0,0): 0 + 0 + min(max(0,-1),7)=0 + abs(-2)=2 */
    ZD_CHECK((int32_t)get_u32(buf, 0) == 2);
    /* gi = 3 is global (3,0): workgroup (1,0), local (1,0): 10 + 1*100 + 2 */
    ZD_CHECK((int32_t)get_u32(buf, 3) == 112);
    /* per invocation one write past the end is dropped and one read gives 0:
     * 8 invocations, 2 out-of-bounds accesses each */
    ZD_CHECK(g_p.oob_count == 16);
}

static void test_run_budget_and_binding(void) {
    /* an endless loop runs out of steps; missing bindings are refused */
    static const char src[] =
        "@group(0) @binding(0) var<storage, read_write> a: array<u32>;\n"
        "@compute @workgroup_size(1)\n"
        "fn main() {\n"
        "    var n = 0u;\n"
        "    for (var k = 0u; k < 1u; k = k) { n = n + 1u; }\n"
        "    a[0] = n;\n"
        "}\n";
    static uint8_t buf[4];
    struct zwgpu_wgsl_bind b;
    ZD_CHECK_OK(compile(src));
    b.group = 0; b.binding = 1; b.data = buf; b.size = 4;
    ZD_CHECK_ERR(zwgpu_wgsl_dispatch(&g_p, &b, 1, 1, 1, 1), ZD_ENOENT);
    b.binding = 0;
    ZD_CHECK_ERR(zwgpu_wgsl_dispatch(&g_p, &b, 1, 1, 1, 1), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zwgpu_wgsl_dispatch(&g_p, &b, 1, 65536, 1, 1), ZD_EINVAL);
    ZD_CHECK_OK(zwgpu_wgsl_dispatch(&g_p, &b, 1, 0, 1, 1));
}

void zd_test_zwgpu_wgsl_suite(void) {
    ZD_RUN(test_compile_accepts);
    ZD_RUN(test_compile_rejects);
    ZD_RUN(test_run_arith_and_loop);
    ZD_RUN(test_run_builtins_and_oob);
    ZD_RUN(test_run_budget_and_binding);
}
