/* WebAssembly subset tests (zwasm).  Modules are hand-encoded byte by byte so
 * each section and opcode is visible in the test.  Large structs are static to
 * keep the test stack small. */

#include <zeroos/desktop/zwasm.h>
#include "test_harness.h"

struct wbuf {
    uint8_t d[1024];
    uint32_t n;
};

static void wb_u8(struct wbuf *b, uint8_t v) { b->d[b->n++] = v; }

static void wb_uleb(struct wbuf *b, uint32_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7F);
        v >>= 7;
        if (v) byte |= 0x80;
        wb_u8(b, byte);
    } while (v);
}

static void wb_bytes(struct wbuf *b, const uint8_t *p, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i) wb_u8(b, p[i]);
}

static void wb_name(struct wbuf *b, const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    wb_uleb(b, n);
    wb_bytes(b, (const uint8_t *)s, n);
}

static void wb_section(struct wbuf *m, uint8_t id, const struct wbuf *payload) {
    wb_u8(m, id);
    wb_uleb(m, payload->n);
    wb_bytes(m, payload->d, payload->n);
}

static void wb_header(struct wbuf *m) {
    static const uint8_t hdr[8] = { 0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00 };
    wb_bytes(m, hdr, 8);
}

/* A function type with np i32 params and nr (0 or 1) i32 results. */
static void wb_type(struct wbuf *t, uint32_t np, uint32_t nr) {
    uint32_t i;
    wb_u8(t, 0x60);
    wb_uleb(t, np);
    for (i = 0; i < np; ++i) wb_u8(t, 0x7F);
    wb_uleb(t, nr);
    for (i = 0; i < nr; ++i) wb_u8(t, 0x7F);
}

/* Code entry: size-prefixed body (locals vector followed by instructions). */
static void wb_body(struct wbuf *c, const uint8_t *body, uint32_t n) {
    wb_uleb(c, n);
    wb_bytes(c, body, n);
}

static struct zwasm_module g_mod;
static struct wbuf g_bin;
static struct wbuf g_p;

/* Single-function module exported under `name`. */
static void build_single(const char *name, uint32_t np, uint32_t nr, const uint8_t *body,
                         uint32_t blen) {
    static struct wbuf t, f, e, c;
    t.n = f.n = e.n = c.n = 0;
    g_bin.n = 0;
    wb_header(&g_bin);
    wb_type(&t, np, nr);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_bytes(&g_p, t.d, t.n);
    wb_section(&g_bin, 1, &g_p);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_uleb(&g_p, 0);
    wb_section(&g_bin, 3, &g_p);
    e.n = 0; wb_uleb(&e, 1); wb_name(&e, name); wb_u8(&e, 0x00); wb_uleb(&e, 0);
    wb_section(&g_bin, 7, &e);
    c.n = 0; wb_uleb(&c, 1); wb_body(&c, body, blen);
    wb_section(&g_bin, 10, &c);
}

static int load_g(void) { return zwasm_load(&g_mod, g_bin.d, g_bin.n); }

/* Runs export 0 (or the named export) with the given args. */
static int run1(const struct zwasm_module *m, uint32_t fi, const uint32_t *args, uint32_t na,
                uint32_t *res, int64_t fuel) {
    static struct zwasm_instance inst;
    if (zwasm_instantiate(&inst, m) != 0) return -100;
    return zwasm_invoke(&inst, fi, args, na, res, fuel);
}

static void test_load_rejects_header(void) {
    static const uint8_t bad_magic[8] = { 0x00, 'a', 's', 'x', 0x01, 0, 0, 0 };
    static const uint8_t bad_ver[8] = { 0x00, 'a', 's', 'm', 0x02, 0, 0, 0 };
    ZD_CHECK_ERR(zwasm_load(&g_mod, bad_magic, 8), ZD_EINVAL);
    ZD_CHECK_ERR(zwasm_load(&g_mod, bad_ver, 8), ZD_EINVAL);
    ZD_CHECK_ERR(zwasm_load(&g_mod, bad_magic, 5), ZD_EINVAL);
    ZD_CHECK_ERR(zwasm_load(&g_mod, NULL, 8), ZD_EINVAL);
}

static void test_add_and_wrap(void) {
    static const uint8_t add[] = { 0x00, 0x20, 0x00, 0x20, 0x01, 0x6A, 0x0B };
    uint32_t args[2], res = 0;
    build_single("add", 2, 1, add, sizeof add);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(zwasm_find_export(&g_mod, "add"), 0);
    ZD_CHECK_EQ(zwasm_find_export(&g_mod, "nope"), -1);

    args[0] = 2; args[1] = 3;
    ZD_CHECK_EQ(run1(&g_mod, 0, args, 2, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 5u);
    args[0] = 0xFFFFFFFFu; args[1] = 1;
    ZD_CHECK_EQ(run1(&g_mod, 0, args, 2, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 0u);

    ZD_CHECK_EQ(run1(&g_mod, 0, args, 1, &res, 1000), ZW_ERR_ARG);
    ZD_CHECK_EQ(run1(&g_mod, 7, args, 2, &res, 1000), ZW_ERR_NOT_FOUND);
}

static void test_loop_sum(void) {
    /* locals: one i32 (acc).  sum(n) = n + (n-1) + ... + 1 */
    static const uint8_t sum[] = {
        0x01, 0x01, 0x7F,                   /* 1 local group: 1 x i32 */
        0x02, 0x40,                         /* block */
        0x03, 0x40,                         /* loop */
        0x20, 0x00, 0x45, 0x0D, 0x01,       /* if n == 0, br_if 1 (exit block) */
        0x20, 0x01, 0x20, 0x00, 0x6A, 0x21, 0x01,   /* acc += n */
        0x20, 0x00, 0x41, 0x01, 0x6B, 0x21, 0x00,   /* n -= 1 */
        0x0C, 0x00,                         /* br 0 (loop again) */
        0x0B,                               /* end loop */
        0x0B,                               /* end block */
        0x20, 0x01,                         /* acc */
        0x0B                                /* end func */
    };
    uint32_t arg = 10, res = 0;
    build_single("sum", 1, 1, sum, sizeof sum);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100000), ZW_OK);
    ZD_CHECK_EQ(res, 55u);
    arg = 0;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100000), ZW_OK);
    ZD_CHECK_EQ(res, 0u);
}

static void test_if_else_and_block_result(void) {
    static const uint8_t pick[] = {
        0x00,
        0x20, 0x00, 0x04, 0x7F,             /* local.get 0; if (result i32) */
        0x41, 0x0A,                         /* 10 */
        0x05,                               /* else */
        0x41, 0x14,                         /* 20 */
        0x0B,                               /* end if */
        0x0B
    };
    static const uint8_t br_val[] = {
        0x00,
        0x02, 0x7F,                         /* block (result i32) */
        0x41, 0x07, 0x0C, 0x00,             /* 7; br 0 */
        0x41, 0x09,                         /* unreachable value */
        0x0B,
        0x0B
    };
    uint32_t arg, res = 0;
    build_single("pick", 1, 1, pick, sizeof pick);
    ZD_CHECK_OK(load_g());
    arg = 1;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 10u);
    arg = 0;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 20u);

    build_single("br", 0, 1, br_val, sizeof br_val);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, NULL, 0, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 7u);
}

static void test_arithmetic_traps(void) {
    static const uint8_t divs[] = { 0x00, 0x20, 0x00, 0x20, 0x01, 0x6D, 0x0B };
    uint32_t args[2], res = 0;
    build_single("div", 2, 1, divs, sizeof divs);
    ZD_CHECK_OK(load_g());

    args[0] = 7; args[1] = 0;
    ZD_CHECK_EQ(run1(&g_mod, 0, args, 2, &res, 1000), ZW_TRAP_DIVIDE);
    args[0] = 0x80000000u; args[1] = 0xFFFFFFFFu;
    ZD_CHECK_EQ(run1(&g_mod, 0, args, 2, &res, 1000), ZW_TRAP_OVERFLOW);
    args[0] = 7; args[1] = 2;
    ZD_CHECK_EQ(run1(&g_mod, 0, args, 2, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 3u);
    args[0] = (uint32_t)-7; args[1] = 2;
    ZD_CHECK_EQ(run1(&g_mod, 0, args, 2, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, (uint32_t)-3);
}

static void test_bit_ops(void) {
    static const uint8_t clz[] = { 0x00, 0x20, 0x00, 0x67, 0x0B };
    static const uint8_t ctz[] = { 0x00, 0x20, 0x00, 0x68, 0x0B };
    static const uint8_t pop[] = { 0x00, 0x20, 0x00, 0x69, 0x0B };
    static const uint8_t rotr[] = { 0x00, 0x20, 0x00, 0x41, 0x04, 0x78, 0x0B };
    uint32_t arg, res = 0;
    build_single("clz", 1, 1, clz, sizeof clz);
    ZD_CHECK_OK(load_g());
    arg = 1;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100), ZW_OK);
    ZD_CHECK_EQ(res, 31u);
    arg = 0;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100), ZW_OK);
    ZD_CHECK_EQ(res, 32u);

    build_single("ctz", 1, 1, ctz, sizeof ctz);
    ZD_CHECK_OK(load_g());
    arg = 8;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100), ZW_OK);
    ZD_CHECK_EQ(res, 3u);

    build_single("pop", 1, 1, pop, sizeof pop);
    ZD_CHECK_OK(load_g());
    arg = 0xFF;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100), ZW_OK);
    ZD_CHECK_EQ(res, 8u);

    build_single("rotr", 1, 1, rotr, sizeof rotr);
    ZD_CHECK_OK(load_g());
    arg = 0x00000011u;
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100), ZW_OK);
    ZD_CHECK_EQ(res, 0x10000001u);
}

static void test_signed_constant(void) {
    static const uint8_t neg[] = { 0x00, 0x41, 0x7F, 0x0B };   /* i32.const -1 */
    uint32_t res = 0;
    build_single("neg", 0, 1, neg, sizeof neg);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, NULL, 0, &res, 100), ZW_OK);
    ZD_CHECK_EQ(res, 0xFFFFFFFFu);
}

static void test_fuel_budget(void) {
    static const uint8_t spin[] = { 0x00, 0x03, 0x40, 0x0C, 0x00, 0x0B, 0x0B };
    build_single("spin", 0, 0, spin, sizeof spin);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, NULL, 0, NULL, 1000), ZW_TRAP_BUDGET);
}

static void test_unreachable_trap(void) {
    static const uint8_t boom[] = { 0x00, 0x00, 0x0B };
    build_single("boom", 0, 0, boom, sizeof boom);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, NULL, 0, NULL, 1000), ZW_TRAP_UNREACHABLE);
}

/* Two functions: store(addr, val) and load(addr), plus a data segment. */
static void build_memory_module(void) {
    static struct wbuf t, f, mem, e, c, d;
    static const uint8_t store_body[] = { 0x00, 0x20, 0x00, 0x20, 0x01, 0x36, 0x02, 0x00, 0x0B };
    static const uint8_t load_body[] = { 0x00, 0x20, 0x00, 0x28, 0x02, 0x00, 0x0B };
    static const uint8_t seg[] = { 'a', 'b', 'c' };
    t.n = f.n = mem.n = e.n = c.n = d.n = 0;
    g_bin.n = 0;
    wb_header(&g_bin);
    wb_type(&t, 2, 0);
    wb_type(&t, 1, 1);
    g_p.n = 0; wb_uleb(&g_p, 2); wb_bytes(&g_p, t.d, t.n);
    wb_section(&g_bin, 1, &g_p);
    g_p.n = 0; wb_uleb(&g_p, 2); wb_uleb(&g_p, 0); wb_uleb(&g_p, 1);
    wb_section(&g_bin, 3, &g_p);
    /* memory: one entry, no max, min 1 page */
    g_p.n = 0; wb_uleb(&g_p, 1); wb_u8(&g_p, 0x00); wb_uleb(&g_p, 1);
    wb_section(&g_bin, 5, &g_p);
    e.n = 0; wb_uleb(&e, 2);
    wb_name(&e, "store"); wb_u8(&e, 0x00); wb_uleb(&e, 0);
    wb_name(&e, "load"); wb_u8(&e, 0x00); wb_uleb(&e, 1);
    wb_section(&g_bin, 7, &e);
    c.n = 0; wb_uleb(&c, 2);
    wb_body(&c, store_body, sizeof store_body);
    wb_body(&c, load_body, sizeof load_body);
    wb_section(&g_bin, 10, &c);
    /* active data segment at offset 16 */
    d.n = 0; wb_uleb(&d, 1); wb_uleb(&d, 0); wb_u8(&d, 0x41); wb_uleb(&d, 16); wb_u8(&d, 0x0B);
    wb_uleb(&d, sizeof seg); wb_bytes(&d, seg, sizeof seg);
    wb_section(&g_bin, 11, &d);
}

static void test_memory_and_data(void) {
    static struct zwasm_instance inst;
    uint32_t args[2], res = 0;
    int store_i, load_i;
    build_memory_module();
    ZD_CHECK_OK(load_g());
    ZD_CHECK_OK(zwasm_instantiate(&inst, &g_mod));
    store_i = zwasm_find_export(&g_mod, "store");
    load_i = zwasm_find_export(&g_mod, "load");
    ZD_CHECK_EQ(store_i, 0);
    ZD_CHECK_EQ(load_i, 1);

    /* data segment: "abc" at 16, the fourth byte stays zero */
    args[0] = 16;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 1, args, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 0x00636261u);

    args[0] = 4; args[1] = 0x11223344u;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 0, args, 2, NULL, 1000), ZW_OK);
    args[0] = 4;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 1, args, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 0x11223344u);

    args[0] = 65532;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 1, args, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 0u);
    args[0] = 65533;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 1, args, 1, &res, 1000), ZW_TRAP_MEMORY);
    args[0] = 0xFFFFFFFCu;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 1, args, 1, &res, 1000), ZW_TRAP_MEMORY);
    args[0] = 65534; args[1] = 1;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 0, args, 2, NULL, 1000), ZW_TRAP_MEMORY);

    /* the instance stays usable after a trap */
    args[0] = 16;
    ZD_CHECK_EQ(zwasm_invoke(&inst, 1, args, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 0x00636261u);
}

static void test_call_and_recursion(void) {
    /* export f(x) = call g(x) + 1, g(x) = x * 2 */
    static const uint8_t f_body[] = { 0x00, 0x20, 0x00, 0x10, 0x01, 0x41, 0x01, 0x6A, 0x0B };
    static const uint8_t g_body[] = { 0x00, 0x20, 0x00, 0x41, 0x02, 0x6C, 0x0B };
    static const uint8_t r_body[] = { 0x00, 0x20, 0x00, 0x10, 0x00, 0x0B };
    static struct wbuf t, f, e, c;
    uint32_t arg = 5, res = 0;

    t.n = f.n = e.n = c.n = 0;
    g_bin.n = 0;
    wb_header(&g_bin);
    wb_type(&t, 1, 1);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_bytes(&g_p, t.d, t.n);
    wb_section(&g_bin, 1, &g_p);
    g_p.n = 0; wb_uleb(&g_p, 2); wb_uleb(&g_p, 0); wb_uleb(&g_p, 0);
    wb_section(&g_bin, 3, &g_p);
    e.n = 0; wb_uleb(&e, 1); wb_name(&e, "f"); wb_u8(&e, 0x00); wb_uleb(&e, 0);
    wb_section(&g_bin, 7, &e);
    c.n = 0; wb_uleb(&c, 2); wb_body(&c, f_body, sizeof f_body); wb_body(&c, g_body, sizeof g_body);
    wb_section(&g_bin, 10, &c);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 1000), ZW_OK);
    ZD_CHECK_EQ(res, 11u);

    build_single("rec", 1, 1, r_body, sizeof r_body);
    ZD_CHECK_OK(load_g());
    ZD_CHECK_EQ(run1(&g_mod, 0, &arg, 1, &res, 100000), ZW_TRAP_CALL_DEPTH);
}

static void test_rejects_invalid_modules(void) {
    static const uint8_t underflow[] = { 0x00, 0x6A, 0x0B };
    static const uint8_t bad_depth[] = { 0x00, 0x0C, 0x05, 0x0B };
    static const uint8_t short_result[] = { 0x00, 0x0B };
    static const uint8_t br_table[] = { 0x00, 0x0E, 0x00, 0x00, 0x0B };
    static const uint8_t bad_local[] = { 0x00, 0x20, 0x03, 0x0B };
    static const uint8_t no_mem_load[] = { 0x00, 0x41, 0x00, 0x28, 0x02, 0x00, 0x0B };

    build_single("u", 0, 0, underflow, sizeof underflow);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);
    build_single("d", 0, 0, bad_depth, sizeof bad_depth);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);
    build_single("s", 0, 1, short_result, sizeof short_result);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);
    build_single("t", 0, 0, br_table, sizeof br_table);
    ZD_CHECK_ERR(load_g(), ZD_ENOSPC);
    build_single("l", 2, 0, bad_local, sizeof bad_local);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);
    build_single("m", 0, 1, no_mem_load, sizeof no_mem_load);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);

    /* import section (id 2) and start section (id 8) are unsupported */
    g_bin.n = 0; wb_header(&g_bin);
    g_p.n = 0; wb_uleb(&g_p, 0);
    wb_section(&g_bin, 2, &g_p);
    ZD_CHECK_ERR(load_g(), ZD_ENOSPC);
    g_bin.n = 0; wb_header(&g_bin);
    g_p.n = 0; wb_uleb(&g_p, 0);
    wb_section(&g_bin, 8, &g_p);
    ZD_CHECK_ERR(load_g(), ZD_ENOSPC);

    /* i64 parameter type */
    g_bin.n = 0; wb_header(&g_bin);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_u8(&g_p, 0x60); wb_uleb(&g_p, 1); wb_u8(&g_p, 0x7E);
    wb_uleb(&g_p, 0);
    wb_section(&g_bin, 1, &g_p);
    ZD_CHECK_ERR(load_g(), ZD_ENOSPC);

    /* memory export is not part of the subset */
    g_bin.n = 0; wb_header(&g_bin);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_u8(&g_p, 0x00); wb_uleb(&g_p, 1);
    wb_section(&g_bin, 5, &g_p);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_name(&g_p, "mem"); wb_u8(&g_p, 0x02); wb_uleb(&g_p, 0);
    wb_section(&g_bin, 7, &g_p);
    ZD_CHECK_ERR(load_g(), ZD_ENOSPC);

    /* sections out of order: function before type */
    g_bin.n = 0; wb_header(&g_bin);
    g_p.n = 0; wb_uleb(&g_p, 1); wb_uleb(&g_p, 0);
    wb_section(&g_bin, 3, &g_p);
    g_p.n = 0; wb_uleb(&g_p, 0);
    wb_section(&g_bin, 1, &g_p);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);

    /* section size past the end of the input */
    g_bin.n = 0; wb_header(&g_bin);
    wb_u8(&g_bin, 1); wb_uleb(&g_bin, 50);
    ZD_CHECK_ERR(load_g(), ZD_EINVAL);
}

void zd_test_zwasm_suite(void) {
    ZD_RUN(test_load_rejects_header);
    ZD_RUN(test_add_and_wrap);
    ZD_RUN(test_loop_sum);
    ZD_RUN(test_if_else_and_block_result);
    ZD_RUN(test_arithmetic_traps);
    ZD_RUN(test_bit_ops);
    ZD_RUN(test_signed_constant);
    ZD_RUN(test_fuel_budget);
    ZD_RUN(test_unreachable_trap);
    ZD_RUN(test_memory_and_data);
    ZD_RUN(test_call_and_recursion);
    ZD_RUN(test_rejects_invalid_modules);
}
