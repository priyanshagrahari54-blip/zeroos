/* zwasm: WASM 2.0 fixed-capacity runtime tests (hosted).  Hand-built module
 * fixtures exercise decode strictness, the interpreter (numerics, control,
 * memory, SIMD, atomics, tables/refs), traps, and host calls. */
#define _GNU_SOURCE
#include "test_harness.h"
#include <zeroos/desktop/zwasm.h>

#include <string.h>

/* ---- tiny wasm module builder ---- */
struct wb {
    uint8_t b[8192];
    uint32_t n;
};

static void wb_u8(struct wb *w, uint8_t v) {
    if (w->n < sizeof(w->b))
        w->b[w->n++] = v;
}

static void wb_uleb(struct wb *w, uint32_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7f);
        v >>= 7;
        if (v)
            byte |= 0x80;
        wb_u8(w, byte);
    } while (v);
}

static void wb_sleb(struct wb *w, int32_t v) {
    int more = 1;
    while (more) {
        uint8_t byte = (uint8_t)(v & 0x7f);
        v >>= 7;
        if ((v == 0 && !(byte & 0x40)) || (v == -1 && (byte & 0x40)))
            more = 0;
        else
            byte |= 0x80;
        wb_u8(w, byte);
    }
}

static void wb_bytes(struct wb *w, const void *p, uint32_t n) {
    uint32_t i;
    const uint8_t *s = (const uint8_t *)p;
    for (i = 0; i < n; ++i)
        wb_u8(w, s[i]);
}

static void wb_header(struct wb *w) {
    static const uint8_t hdr[8] = { 0x00, 0x61, 0x73, 0x6d, 1, 0, 0, 0 };
    w->n = 0;
    wb_bytes(w, hdr, 8);
}

/* section with size backpatch */
static uint32_t wb_sec_begin(struct wb *w, uint8_t id) {
    uint32_t at;
    wb_u8(w, id);
    at = w->n;
    wb_u8(w, 0); /* placeholder size (1-byte LEB: payloads here < 128
                  * mostly; larger use wb_sec_begin2) */
    return at;
}

static void wb_sec_end1(struct wb *w, uint32_t at) {
    w->b[at] = (uint8_t)(w->n - at - 1);
}

static void wb_name(struct wb *w, const char *s) {
    uint32_t l = (uint32_t)strlen(s);
    wb_uleb(w, l);
    wb_bytes(w, s, l);
}

/* ---- fixture helpers ---- */
static struct zwasm_module g_mod;
static struct zwasm_ctx g_ctx;
static uint8_t g_mem[2][65536];

static int decode_ok(const struct wb *w) {
    return zwasm_decode(&g_mod, w->b, w->n);
}

/* ================= decode strictness ================= */
void zd_test_zwasm_decode_suite(void) {
    struct wb w;

    /* bad magic */
    wb_header(&w);
    w.b[1] = 'x';
    ZD_CHECK_ERR(zwasm_decode(&g_mod, w.b, w.n), ZD_EINVAL);

    /* bad version */
    wb_header(&w);
    w.b[7] = 2;
    ZD_CHECK_ERR(zwasm_decode(&g_mod, w.b, w.n), ZD_EINVAL);

    /* empty module decodes */
    wb_header(&w);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_EQ(g_mod.nfuncs, 0u);
    ZD_CHECK_EQ(g_mod.start_fn, -1);

    /* truncated section */
    wb_header(&w);
    wb_u8(&w, 1);        /* type section */
    wb_uleb(&w, 10);     /* claims 10 bytes */
    wb_u8(&w, 0x60);     /* but only 1 present */
    ZD_CHECK_ERR(zwasm_decode(&g_mod, w.b, w.n), ZD_EINVAL);

    /* unknown section id fails closed */
    wb_header(&w);
    wb_u8(&w, 42);
    wb_uleb(&w, 0);
    ZD_CHECK_ERR(zwasm_decode(&g_mod, w.b, w.n), ZD_EINVAL);

    /* unknown opcode fails closed */
    wb_header(&w);
    {
        uint32_t at;
        at = wb_sec_begin(&w, 1);
        wb_uleb(&w, 1);
        wb_u8(&w, 0x60);
        wb_uleb(&w, 0);
        wb_uleb(&w, 0);
        wb_sec_end1(&w, at);
        at = wb_sec_begin(&w, 3);
        wb_uleb(&w, 1);
        wb_uleb(&w, 0);
        wb_sec_end1(&w, at);
        at = wb_sec_begin(&w, 10);
        wb_uleb(&w, 1);
        wb_uleb(&w, 4);  /* body size */
        wb_uleb(&w, 0);  /* no locals */
        wb_u8(&w, 0xf7); /* bogus opcode */
        wb_u8(&w, 0x0b);
        wb_sec_end1(&w, at);
        ZD_CHECK_ERR(zwasm_decode(&g_mod, w.b, w.n), ZD_EINVAL);
    }

    /* deep br without matching label fails */
    wb_header(&w);
    {
        uint32_t at;
        at = wb_sec_begin(&w, 1);
        wb_uleb(&w, 1);
        wb_u8(&w, 0x60);
        wb_uleb(&w, 0);
        wb_uleb(&w, 0);
        wb_sec_end1(&w, at);
        at = wb_sec_begin(&w, 3);
        wb_uleb(&w, 1);
        wb_uleb(&w, 0);
        wb_sec_end1(&w, at);
        at = wb_sec_begin(&w, 10);
        wb_uleb(&w, 1);
        wb_uleb(&w, 4);
        wb_uleb(&w, 0);
        wb_u8(&w, 0x0c); /* br */
        wb_uleb(&w, 5);  /* depth 5: out of range */
        wb_u8(&w, 0x0b);
        wb_sec_end1(&w, at);
        ZD_CHECK_ERR(zwasm_decode(&g_mod, w.b, w.n), ZD_EINVAL);
    }
}

/* ================= add ================= */
void zd_test_zwasm_add_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val args[2], res;
    int32_t f;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* type: (i32,i32)->i32 */
    wb_uleb(&w, 1);
    wb_u8(&w, 0x60);
    wb_uleb(&w, 2);
    wb_u8(&w, 0x7f);
    wb_u8(&w, 0x7f);
    wb_uleb(&w, 1);
    wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 1);
    wb_uleb(&w, 0);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7); /* export "add" */
    wb_uleb(&w, 1);
    wb_name(&w, "add");
    wb_u8(&w, 0);
    wb_uleb(&w, 0);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 1);
    wb_uleb(&w, 7); /* body size */
    wb_uleb(&w, 0); /* no locals */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x6a); /* i32.add */
    wb_u8(&w, 0x0b);
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));

    f = zwasm_find_func(&g_mod, "add", 3);
    ZD_CHECK_EQ(f, 0);
    ZD_CHECK_EQ(zwasm_find_func(&g_mod, "nope", 4), -1);
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    args[0].kind = ZW_K_I32; args[0].u.i32 = 2;
    args[1].kind = ZW_K_I32; args[1].u.i32 = 3;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 5);

    args[0].u.i32 = -1;
    args[1].u.i32 = 1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 0);

    /* wrong argc fails */
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 0, args, 1, &res, 1), ZD_EINVAL);
}

/* ================= fib (recursion + if/else) ================= */
void zd_test_zwasm_fib_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val arg, res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* type: (i32)->i32 */
    wb_uleb(&w, 1);
    wb_u8(&w, 0x60);
    wb_uleb(&w, 1);
    wb_u8(&w, 0x7f);
    wb_uleb(&w, 1);
    wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 1);
    wb_uleb(&w, 0);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 1);
    wb_name(&w, "fib");
    wb_u8(&w, 0);
    wb_uleb(&w, 0);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 1);
    wb_uleb(&w, 28); /* body size */
    wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 0);      /* local.get 0 */
    wb_u8(&w, 0x41); wb_sleb(&w, 2);      /* i32.const 2 */
    wb_u8(&w, 0x48);                       /* i32.lt_s */
    wb_u8(&w, 0x04); wb_u8(&w, 0x7f);     /* if (result i32) */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);      /*   local.get 0 */
    wb_u8(&w, 0x05);                       /* else */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);      /*   local.get 0 */
    wb_u8(&w, 0x41); wb_sleb(&w, 1);
    wb_u8(&w, 0x6b);                       /*   i32.sub */
    wb_u8(&w, 0x10); wb_uleb(&w, 0);      /*   call 0 */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x41); wb_sleb(&w, 2);
    wb_u8(&w, 0x6b);
    wb_u8(&w, 0x10); wb_uleb(&w, 0);
    wb_u8(&w, 0x6a);                       /*   i32.add */
    wb_u8(&w, 0x0b);                       /* end if */
    wb_u8(&w, 0x0b);                       /* end func */
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    arg.kind = ZW_K_I32;
    arg.u.i32 = 10;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 55);
    arg.u.i32 = 1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 1);
    arg.u.i32 = 0;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 0);
}

/* ================= memory: loads/stores, sign, fill/copy, bounds ==========
 */
void zd_test_zwasm_memory_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val args[2], res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* types: 0: (i32,i32)->i32  1: ()->i32 */
    wb_uleb(&w, 2);
    wb_u8(&w, 0x60);
    wb_uleb(&w, 2); wb_u8(&w, 0x7f); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60);
    wb_uleb(&w, 0);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 2);
    wb_uleb(&w, 0);
    wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 5); /* 1 memory, 2 pages */
    wb_uleb(&w, 1);
    wb_u8(&w, 0x00);
    wb_uleb(&w, 2);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 2);
    wb_name(&w, "stld"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "ld8s"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 2);
    /* func0: stld(a,v): store32 a<-v; load16_s a; return */
    wb_uleb(&w, 14);
    wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x36); wb_uleb(&w, 2); wb_uleb(&w, 0); /* i32.store */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x2e); wb_uleb(&w, 1); wb_uleb(&w, 0); /* i32.load16_s */
    wb_u8(&w, 0x0b);
    /* func1: ld8s(): load8_s at 8 */
    wb_uleb(&w, 7);
    wb_uleb(&w, 0);
    wb_u8(&w, 0x41); wb_sleb(&w, 8);
    wb_u8(&w, 0x2c); wb_uleb(&w, 0); wb_uleb(&w, 0); /* i32.load8_s */
    wb_u8(&w, 0x0b);
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));
    memset(g_mem, 0, sizeof(g_mem));

    args[0].kind = ZW_K_I32; args[0].u.i32 = 64;
    args[1].kind = ZW_K_I32; args[1].u.i32 = 0x1234abcd;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, (int32_t)(int16_t)0xabcd); /* sign-extended */

    /* load8_s sign extension: byte 0x80 at offset 8 */
    g_mem[0][8] = 0x80;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, NULL, 0, &res, 1));
    ZD_CHECK_EQ(res.u.i32, -128);

    /* bounds trap: store near the end of the 2-page memory */
    args[0].u.i32 = (int32_t)(2 * 65536 - 2);
    args[1].u.i32 = 7;
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 0, args, 2, &res, 1), ZD_EINVAL);
}

/* ================= control: loop/br_if, if/else, br_table ================= */
void zd_test_zwasm_control_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val arg, res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* 0: ()->i32, 1: (i32)->i32 */
    wb_uleb(&w, 2);
    wb_u8(&w, 0x60); wb_uleb(&w, 0); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 2); wb_uleb(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 2);
    wb_name(&w, "sum"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "switch"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 2);
    /* func0 sum(): locals acc,i; loop with br_if back-edge */
    wb_uleb(&w, 38);
    wb_uleb(&w, 1); wb_uleb(&w, 2); wb_u8(&w, 0x7f); /* 2 x i32 locals */
    wb_u8(&w, 0x41); wb_sleb(&w, 0); wb_u8(&w, 0x21); wb_uleb(&w, 0);
    wb_u8(&w, 0x41); wb_sleb(&w, 1); wb_u8(&w, 0x21); wb_uleb(&w, 1);
    wb_u8(&w, 0x03); wb_u8(&w, 0x40); /* loop */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x6a); wb_u8(&w, 0x21); wb_uleb(&w, 0); /* acc += i */
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x41); wb_sleb(&w, 1);
    wb_u8(&w, 0x6a); wb_u8(&w, 0x21); wb_uleb(&w, 1); /* i++ */
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x41); wb_sleb(&w, 10);
    wb_u8(&w, 0x4d);                       /* i32.le_s */
    wb_u8(&w, 0x0d); wb_uleb(&w, 0);       /* br_if 0 */
    wb_u8(&w, 0x0b);                       /* end loop */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    /* func1 switch(sel): nested blocks + br_table */
    wb_uleb(&w, 29);
    wb_uleb(&w, 0);
    wb_u8(&w, 0x02); wb_u8(&w, 0x40); /* A */
    wb_u8(&w, 0x02); wb_u8(&w, 0x40); /* B */
    wb_u8(&w, 0x02); wb_u8(&w, 0x40); /* C */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);  /* sel */
    wb_u8(&w, 0x0e);                  /* br_table */
    wb_uleb(&w, 2); wb_uleb(&w, 0); wb_uleb(&w, 1); wb_uleb(&w, 2);
    wb_u8(&w, 0x0b);                  /* end C */
    wb_u8(&w, 0x41); wb_sleb(&w, 111);
    wb_u8(&w, 0x0f);                  /* return */
    wb_u8(&w, 0x0b);                  /* end B */
    wb_u8(&w, 0x41); wb_sleb(&w, 222);
    wb_u8(&w, 0x0f);
    wb_u8(&w, 0x0b);                  /* end A */
    wb_u8(&w, 0x41); wb_sleb(&w, 333);
    wb_u8(&w, 0x0b);
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, NULL, 0, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 55); /* 1+..+10 */

    arg.kind = ZW_K_I32;
    arg.u.i32 = 0;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 111);
    arg.u.i32 = 1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 222);
    arg.u.i32 = 9; /* default */
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 333);
}

/* ================= floats + conversions ================= */
void zd_test_zwasm_float_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val args[2], res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1);
    wb_uleb(&w, 7); /* 0:(f64,f64)->f64 1:(f64)->f64 2:(f64)->i32
                     * 3:(i64)->i32 4:(i32)->i64 5:(f32)->i32 6:(i32)->f64 */
    wb_u8(&w, 0x60); wb_uleb(&w, 2); wb_u8(&w, 0x7c); wb_u8(&w, 0x7c);
    wb_uleb(&w, 1); wb_u8(&w, 0x7c);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7c);
    wb_uleb(&w, 1); wb_u8(&w, 0x7c);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7c);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7e);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7e);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7d);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7c);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 8); /* f0..f7 */
    wb_uleb(&w, 0); wb_uleb(&w, 1); wb_uleb(&w, 1); wb_uleb(&w, 2);
    wb_uleb(&w, 3); wb_uleb(&w, 4); wb_uleb(&w, 5); wb_uleb(&w, 6);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 8);
    wb_name(&w, "fadd"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "fsqrt"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_name(&w, "ffloor"); wb_u8(&w, 0); wb_uleb(&w, 2);
    wb_name(&w, "f2i"); wb_u8(&w, 0); wb_uleb(&w, 3);
    wb_name(&w, "wrap"); wb_u8(&w, 0); wb_uleb(&w, 4);
    wb_name(&w, "ext"); wb_u8(&w, 0); wb_uleb(&w, 5);
    wb_name(&w, "reint"); wb_u8(&w, 0); wb_uleb(&w, 6);
    wb_name(&w, "i2f"); wb_u8(&w, 0); wb_uleb(&w, 7);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 8);
    wb_uleb(&w, 7); wb_uleb(&w, 0);               /* fadd */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0xa0); wb_u8(&w, 0x0b);             /* f64.add */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* fsqrt */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x9f); wb_u8(&w, 0x0b);             /* f64.sqrt */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* ffloor */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x9c); wb_u8(&w, 0x0b);             /* f64.floor */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* f2i */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xaa); wb_u8(&w, 0x0b);             /* i32.trunc_f64_s */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* wrap */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xa7); wb_u8(&w, 0x0b);             /* i32.wrap_i64 */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* ext */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xac); wb_u8(&w, 0x0b);             /* i64.extend_i32_s */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* reint */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xbc); wb_u8(&w, 0x0b);             /* i32.reinterpret_f32 */
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* i2f */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xb7); wb_u8(&w, 0x0b);             /* f64.convert_i32_s */
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    args[0].kind = ZW_K_F64; args[0].u.f64 = 1.5;
    args[1].kind = ZW_K_F64; args[1].u.f64 = 2.25;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 2, &res, 1));
    ZD_CHECK(res.u.f64 == 3.75);

    args[0].u.f64 = 4.0;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, args, 1, &res, 1));
    ZD_CHECK(res.u.f64 == 2.0); /* sqrt(4) exact */

    args[0].u.f64 = -1.5;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 2, args, 1, &res, 1));
    ZD_CHECK(res.u.f64 == -2.0);

    args[0].u.f64 = 3.9;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 3, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 3);

    args[0].u.f64 = 0.0 / 0.0; /* NaN traps on plain trunc */
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 3, args, 1, &res, 1), ZD_EINVAL);
    args[0].u.f64 = 1e18; /* out of i32 range traps */
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 3, args, 1, &res, 1), ZD_EINVAL);

    args[0].kind = ZW_K_I64;
    args[0].u.i64 = 0x100000005ll;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 4, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 5);

    args[0].kind = ZW_K_I32;
    args[0].u.i32 = -1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 5, args, 1, &res, 1));
    ZD_CHECK(res.u.i64 == -1);

    args[0].kind = ZW_K_F32;
    args[0].u.f32 = 1.0f;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 6, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 0x3f800000);

    args[0].kind = ZW_K_I32;
    args[0].u.i32 = 7;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 7, args, 1, &res, 1));
    ZD_CHECK(res.u.f64 == 7.0);
}

/* ================= traps ================= */
void zd_test_zwasm_trap_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val args[2], res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* 0:(i32,i32)->i32 1:()->i32 */
    wb_uleb(&w, 2);
    wb_u8(&w, 0x60); wb_uleb(&w, 2); wb_u8(&w, 0x7f); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 0); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 2); wb_uleb(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 2);
    wb_name(&w, "divs"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "boom"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 2);
    wb_uleb(&w, 7); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x6d); wb_u8(&w, 0x0b); /* i32.div_s */
    wb_uleb(&w, 3); wb_uleb(&w, 0);
    wb_u8(&w, 0x00); wb_u8(&w, 0x0b); /* unreachable */
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    args[0].kind = ZW_K_I32;
    args[1].kind = ZW_K_I32;
    args[0].u.i32 = 7;
    args[1].u.i32 = 2;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 3);
    args[1].u.i32 = 0; /* div by zero */
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 0, args, 2, &res, 1), ZD_EINVAL);
    args[0].u.i32 = (int32_t)0x80000000; /* INT_MIN / -1 */
    args[1].u.i32 = -1;
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 0, args, 2, &res, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 1, NULL, 0, &res, 1), ZD_EINVAL);
}

/* ================= SIMD (WASM 2.0 vector) ================= */
void zd_test_zwasm_simd_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val args[2], res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* 0: ()->i32  1: (i32,i32)->i32 */
    wb_uleb(&w, 2);
    wb_u8(&w, 0x60); wb_uleb(&w, 0); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 2); wb_u8(&w, 0x7f); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 2); wb_uleb(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 2);
    wb_name(&w, "vadd"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "vspl"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 2);
    /* vadd: (1,2,3,4)+(10,20,30,40), extract lane 2 */
    wb_uleb(&w, 44); wb_uleb(&w, 0);
    wb_u8(&w, 0xfd); wb_uleb(&w, 0x0c);         /* v128.const */
    wb_u8(&w, 1); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 2); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 3); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 4); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 0xfd); wb_uleb(&w, 0x0c);
    wb_u8(&w, 10); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 20); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 30); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 40); wb_u8(&w, 0); wb_u8(&w, 0); wb_u8(&w, 0);
    wb_u8(&w, 0xfd); wb_uleb(&w, 0xae);                 /* i32x4.add */
    wb_u8(&w, 0xfd); wb_uleb(&w, 0x1b); wb_u8(&w, 2);   /* extract lane 2 */
    wb_u8(&w, 0x0b);
    /* vspl: splat(a) + splat(b), extract lane 0 = a+b */
    wb_uleb(&w, 16); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xfd); wb_uleb(&w, 0x11); /* i32x4.splat */
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0xfd); wb_uleb(&w, 0x11);
    wb_u8(&w, 0xfd); wb_uleb(&w, 0xae);                 /* i32x4.add */
    wb_u8(&w, 0xfd); wb_uleb(&w, 0x1b); wb_u8(&w, 0);   /* extract lane 0 */
    wb_u8(&w, 0x0b);
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, NULL, 0, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 33);

    args[0].kind = ZW_K_I32; args[0].u.i32 = 7;
    args[1].kind = ZW_K_I32; args[1].u.i32 = 35;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 42);
}

/* ================= atomics (threads proposal) ================= */
void zd_test_zwasm_atomic_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val args[3], res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1);
    wb_uleb(&w, 4); /* 0:(i32)->i32 1:(i32,i32)->i32 2:(i32,i32,i32)->i32
                     * 3:(i32,i32,i64)->i32 */
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 2); wb_u8(&w, 0x7f); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 3);
    wb_u8(&w, 0x7f); wb_u8(&w, 0x7f); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 3);
    wb_u8(&w, 0x7f); wb_u8(&w, 0x7f); wb_u8(&w, 0x7e);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 5); /* 1 memory, 1 page */
    wb_uleb(&w, 1); wb_u8(&w, 0x00); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 6);
    wb_uleb(&w, 0); wb_uleb(&w, 1); wb_uleb(&w, 1); wb_uleb(&w, 2);
    wb_uleb(&w, 3); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 6);
    wb_name(&w, "ald"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "ast"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_name(&w, "aadd"); wb_u8(&w, 0); wb_uleb(&w, 2);
    wb_name(&w, "acas"); wb_u8(&w, 0); wb_uleb(&w, 3);
    wb_name(&w, "await"); wb_u8(&w, 0); wb_uleb(&w, 4);
    wb_name(&w, "antf"); wb_u8(&w, 0); wb_uleb(&w, 5);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 6);
    wb_uleb(&w, 8); wb_uleb(&w, 0);                /* ald */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xfe); wb_uleb(&w, 18); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    wb_uleb(&w, 16); wb_uleb(&w, 0);               /* ast */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0xfe); wb_uleb(&w, 23); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0xfe); wb_uleb(&w, 18); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    wb_uleb(&w, 10); wb_uleb(&w, 0);               /* aadd */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0xfe); wb_uleb(&w, 48); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    wb_uleb(&w, 12); wb_uleb(&w, 0);               /* acas */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x20); wb_uleb(&w, 2);
    wb_u8(&w, 0xfe); wb_uleb(&w, 90); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    wb_uleb(&w, 12); wb_uleb(&w, 0);               /* await */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0x20); wb_uleb(&w, 2);
    wb_u8(&w, 0xfe); wb_uleb(&w, 1); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    wb_uleb(&w, 10); wb_uleb(&w, 0);               /* antf */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 1);
    wb_u8(&w, 0xfe); wb_uleb(&w, 0); wb_uleb(&w, 2); wb_uleb(&w, 0);
    wb_u8(&w, 0x0b);
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));
    memset(g_mem, 0, sizeof(g_mem));

    args[0].kind = ZW_K_I32;
    args[1].kind = ZW_K_I32;
    args[0].u.i32 = 100;
    args[1].u.i32 = 777;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 1, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 777); /* stored + loaded */
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 777);

    args[1].u.i32 = 5;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 2, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 777); /* rmw.add returns old */
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 782); /* 777+5 */

    /* cas: expected matches -> writes, returns old */
    args[0].u.i32 = 100;
    args[1].u.i32 = 782;
    args[2].kind = ZW_K_I32;
    args[2].u.i32 = 42;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 3, args, 3, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 782);
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 42);
    /* cas: mismatch -> no write, returns current */
    args[1].u.i32 = 999;
    args[2].u.i32 = 55;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 3, args, 3, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 42);
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, args, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 42);

    /* wait: mismatched value -> 1; matching -> 2 (timed out) */
    args[0].u.i32 = 100;
    args[1].u.i32 = 7; /* != 42 */
    args[2].kind = ZW_K_I64;
    args[2].u.i64 = 0;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 4, args, 3, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 1);
    args[1].u.i32 = 42; /* == current */
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 4, args, 3, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 2);
    /* notify -> 0 */
    args[1].u.i32 = 1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 5, args, 2, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 0);

    /* misaligned atomic traps */
    args[0].u.i32 = 101;
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 0, args, 1, &res, 1), ZD_EINVAL);
}

/* ================= tables, call_indirect, refs ================= */
void zd_test_zwasm_table_suite(void) {
    struct wb w;
    uint32_t at;
    struct zw_val arg, res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* 0: ()->i32  1: (i32)->i32 */
    wb_uleb(&w, 2);
    wb_u8(&w, 0x60); wb_uleb(&w, 0); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 5);
    wb_uleb(&w, 0); wb_uleb(&w, 0); wb_uleb(&w, 1); wb_uleb(&w, 0);
    wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 4); /* 1 table: funcref, min 2 */
    wb_uleb(&w, 1);
    wb_u8(&w, 0x70); wb_u8(&w, 0x00); wb_uleb(&w, 2);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 9); /* elem: table0 @0 = [f0, f1] */
    wb_uleb(&w, 1);
    wb_u8(&w, 0x00);
    wb_u8(&w, 0x41); wb_sleb(&w, 0); wb_u8(&w, 0x0b);
    wb_uleb(&w, 2); wb_uleb(&w, 0); wb_uleb(&w, 1);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 5);
    wb_name(&w, "one"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_name(&w, "two"); wb_u8(&w, 0); wb_uleb(&w, 1);
    wb_name(&w, "dispatch"); wb_u8(&w, 0); wb_uleb(&w, 2);
    wb_name(&w, "nulls"); wb_u8(&w, 0); wb_uleb(&w, 3);
    wb_name(&w, "tget"); wb_u8(&w, 0); wb_uleb(&w, 4);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 5);
    wb_uleb(&w, 4); wb_uleb(&w, 0);               /* one */
    wb_u8(&w, 0x41); wb_sleb(&w, 1); wb_u8(&w, 0x0b);
    wb_uleb(&w, 4); wb_uleb(&w, 0);               /* two */
    wb_u8(&w, 0x41); wb_sleb(&w, 2); wb_u8(&w, 0x0b);
    wb_uleb(&w, 7); wb_uleb(&w, 0);               /* dispatch */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x11); wb_uleb(&w, 0); wb_uleb(&w, 0); /* call_indirect t0 */
    wb_u8(&w, 0x0b);
    wb_uleb(&w, 5); wb_uleb(&w, 0);               /* nulls */
    wb_u8(&w, 0xd0); wb_u8(&w, 0x6f);             /* ref.null extern */
    wb_u8(&w, 0xd1); wb_u8(&w, 0x0b);             /* ref.is_null */
    wb_uleb(&w, 7); wb_uleb(&w, 0);               /* tget */
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x25); wb_uleb(&w, 0);              /* table.get 0 */
    wb_u8(&w, 0xd1); wb_u8(&w, 0x0b);             /* ref.is_null */
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));

    arg.kind = ZW_K_I32;
    arg.u.i32 = 0;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 2, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 1); /* table[0] = func one */
    arg.u.i32 = 1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 2, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 2); /* table[1] = func two */
    arg.u.i32 = 5;
    ZD_CHECK_ERR(zwasm_exec(&g_ctx, 2, &arg, 1, &res, 1), ZD_EINVAL);

    ZD_CHECK_OK(zwasm_exec(&g_ctx, 3, NULL, 0, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 1); /* ref.null extern is null */

    arg.u.i32 = 0;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 4, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 0); /* table[0] not null */
    arg.u.i32 = 1;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 4, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 0);
}

/* ================= host functions ================= */
static int host_twice(struct zw_val *args, uint32_t argc, struct zw_val *res,
                      uint32_t nres, void *user) {
    int32_t v;
    (void)user;
    if (argc != 1 || nres != 1)
        return -1;
    v = args[0].u.i32 * 2;
    res[0].kind = ZW_K_I32;
    res[0].u.i32 = v;
    return 0;
}

void zd_test_zwasm_host_suite(void) {
    struct wb w;
    uint32_t at, hidx = 0xffffffffu;
    struct zw_val arg, res;

    wb_header(&w);
    at = wb_sec_begin(&w, 1); /* (i32)->i32 */
    wb_uleb(&w, 1);
    wb_u8(&w, 0x60); wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_uleb(&w, 1); wb_u8(&w, 0x7f);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 3);
    wb_uleb(&w, 1); wb_uleb(&w, 0);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 7);
    wb_uleb(&w, 1);
    wb_name(&w, "twice"); wb_u8(&w, 0); wb_uleb(&w, 0);
    wb_sec_end1(&w, at);
    at = wb_sec_begin(&w, 10);
    wb_uleb(&w, 1);
    wb_uleb(&w, 6); wb_uleb(&w, 0);
    wb_u8(&w, 0x20); wb_uleb(&w, 0);
    wb_u8(&w, 0x10); wb_uleb(&w, 1); /* call host (idx = nfuncs + 0) */
    wb_u8(&w, 0x0b);
    wb_sec_end1(&w, at);
    ZD_CHECK_OK(decode_ok(&w));
    ZD_CHECK_OK(zwasm_init(&g_ctx, &g_mod, g_mem, sizeof(g_mem)));
    ZD_CHECK_OK(zwasm_add_host(&g_ctx, host_twice, NULL, 0, &hidx));
    ZD_CHECK_EQ(hidx, 1u); /* nfuncs(1) + slot 0 */

    arg.kind = ZW_K_I32;
    arg.u.i32 = 21;
    ZD_CHECK_OK(zwasm_exec(&g_ctx, 0, &arg, 1, &res, 1));
    ZD_CHECK_EQ(res.u.i32, 42);
}

void zd_test_zwasm_suite(void) {
    zd_test_zwasm_decode_suite();
    zd_test_zwasm_add_suite();
    zd_test_zwasm_fib_suite();
    zd_test_zwasm_memory_suite();
    zd_test_zwasm_control_suite();
    zd_test_zwasm_float_suite();
    zd_test_zwasm_trap_suite();
    zd_test_zwasm_simd_suite();
    zd_test_zwasm_atomic_suite();
    zd_test_zwasm_table_suite();
    zd_test_zwasm_host_suite();
}
