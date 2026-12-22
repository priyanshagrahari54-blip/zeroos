/* zjs tier-2 baseline JIT tests (hosted): the same programs must produce
 * identical results interpreted and natively compiled, hot functions must
 * promote to compiled code, and a full/failed code arena must fall back to
 * the interpreter without changing behaviour. */
#define _GNU_SOURCE
#include "test_harness.h"
#include <zeroos/desktop/zjs.h>

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define JIT_BUF_SZ (1u << 20)

static void *g_jitbuf;

static struct zjs *jit_setup(struct zjs *j, uint32_t cap) {
    zjs_init(j);
    if (!g_jitbuf) {
        g_jitbuf = mmap(NULL, JIT_BUF_SZ, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    if (g_jitbuf == MAP_FAILED || !g_jitbuf) {
        g_jitbuf = NULL;
        return NULL;
    }
    zjs_jit_init(j, g_jitbuf, cap ? cap : JIT_BUF_SZ);
    return j;
}

/* ---- inline caches: monomorphic hits and shape-change invalidation ---- */

static void jit_ic(void) {
    struct zjs j;
    struct zjs_val r;

    /* monomorphic property reads in a loop: second iteration onwards the
     * inline cache must hit */
    if (jit_setup(&j, 0)) {
        static const char *src =
            "var o = {a: 1, b: 2, c: 3}; var s = 0; var i = 0;"
            "while (i < 50) { s = s + o.a + o.b + o.c; i = i + 1; } s";
        uint32_t n = 0;
        while (src[n])
            n++;
        ZD_CHECK_OK(zjs_eval(&j, src, n, &r));
        ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 300.0);
        ZD_CHECK(j.stats.ic_hits > 0);
    }

    /* shape change mid-loop: adding a property must invalidate the cached
     * entry (miss) and re-cache; values must stay correct throughout */
    if (jit_setup(&j, 0)) {
        static const char *src =
            "var o = {a: 1}; var s = 0; var i = 0;"
            "while (i < 40) { s = s + o.a; if (i == 20) { o.b = 5; }"
            " i = i + 1; } s + o.b";
        uint32_t n = 0, before;
        while (src[n])
            n++;
        ZD_CHECK_OK(zjs_eval(&j, src, n, &r));
        ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 45.0);
        before = j.stats.ic_misses;
        ZD_CHECK(j.stats.ic_hits > 0);
        ZD_CHECK(before > 0); /* the o.b create missed at least once */
    }

    /* monomorphic writes: x = x + 1 style updates through the cache */
    if (jit_setup(&j, 0)) {
        static const char *src =
            "var o = {n: 0}; var i = 0; while (i < 30) { o.n = o.n + 1;"
            " i = i + 1; } o.n";
        uint32_t n = 0;
        while (src[n])
            n++;
        ZD_CHECK_OK(zjs_eval(&j, src, n, &r));
        ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 30.0);
        ZD_CHECK(j.stats.ic_hits > 0);
    }

    /* dense-array elements in a loop (type-guarded path, no IC needed) */
    if (jit_setup(&j, 0)) {
        static const char *src =
            "var a = [1, 2, 3, 4]; var s = 0; var i = 0;"
            "while (i < 25) { s = s + a[0] + a[3]; a[1] = a[1] + 1;"
            " i = i + 1; } s + a[1]";
        uint32_t n = 0;
        while (src[n])
            n++;
        ZD_CHECK_OK(zjs_eval(&j, src, n, &r));
        ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 152.0);
        ZD_CHECK(j.stats.ic_hits > 0);
    }

    /* two engines must agree on cached-path results */
    {
        static const char *src =
            "var o = {x: 7, y: 1}; var i = 0; while (i < 30) { o.x = o.x + o.y;"
            " i = i + 1; } o.x";
        uint32_t n = 0;
        struct zjs j2;
        struct zjs_val r2;
        while (src[n])
            n++;
        if (jit_setup(&j, 0) && jit_setup(&j2, 0)) {
            ZD_CHECK_OK(zjs_eval(&j, src, n, &r));
            ZD_CHECK_OK(zjs_eval(&j2, src, n, &r2));
            ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 37.0);
            ZD_CHECK(r2.type == r.type && r2.u.number == r.u.number);
            ZD_CHECK(j.stats.ic_hits > 0 && j2.stats.ic_hits > 0);
            }
    }
}

/* ---- A/B equivalence: jit vs interpreter on one program ---- */

static void ab_num(const char *src, double want) {
    struct zjs ji, jj;
    struct zjs_val ri, rj;
    int ok = 0;

    jit_setup(&ji, 0);
    ji.jit_force_interp = 1;
    ZD_CHECK_OK(zjs_eval(&ji, src, (uint32_t)strlen(src), &ri));

    if (jit_setup(&jj, 0)) {
        ZD_CHECK_OK(zjs_eval(&jj, src, (uint32_t)strlen(src), &rj));
        ok = 1;
    }

    ZD_CHECK(ri.type == ZJS_T_NUMBER && ri.u.number == want);
    if (ok) {
        ZD_CHECK(rj.type == ri.type);
        if (rj.type == ZJS_T_NUMBER)
            ZD_CHECK(rj.u.number == ri.u.number);
    }
}

static void ab_bool(const char *src, int want) {
    struct zjs ji, jj;
    struct zjs_val ri, rj;

    jit_setup(&ji, 0);
    ji.jit_force_interp = 1;
    ZD_CHECK_OK(zjs_eval(&ji, src, (uint32_t)strlen(src), &ri));
    ZD_CHECK(ri.type == ZJS_T_BOOL && (int)ri.u.boolean == want);

    if (jit_setup(&jj, 0)) {
        ZD_CHECK_OK(zjs_eval(&jj, src, (uint32_t)strlen(src), &rj));
        ZD_CHECK(rj.type == ZJS_T_BOOL && (int)rj.u.boolean == want);
    }
}

static void ab_str(const char *src, const char *want) {
    struct zjs ji, jj;
    struct zjs_val ri, rj;

    jit_setup(&ji, 0);
    ji.jit_force_interp = 1;
    ZD_CHECK_OK(zjs_eval(&ji, src, (uint32_t)strlen(src), &ri));
    ZD_CHECK(ri.type == ZJS_T_STRING && ri.u.str < ji.str_count);
    if (ri.type == ZJS_T_STRING && ri.u.str < ji.str_count)
        ZD_CHECK(ji.str_len[ri.u.str] == strlen(want) &&
                 memcmp(ji.str_arena + ji.str_off[ri.u.str], want,
                        strlen(want)) == 0);

    if (jit_setup(&jj, 0)) {
        ZD_CHECK_OK(zjs_eval(&jj, src, (uint32_t)strlen(src), &rj));
        ZD_CHECK(rj.type == ZJS_T_STRING && rj.u.str < jj.str_count);
        if (rj.type == ZJS_T_STRING && rj.u.str < jj.str_count)
            ZD_CHECK(jj.str_len[rj.u.str] == strlen(want) &&
                     memcmp(jj.str_arena + jj.str_off[rj.u.str], want,
                            strlen(want)) == 0);
    }
}

/* ---- suites ---- */

static void jit_arith(void) {
    ab_num("1 + 2 * 3 - 6 / 2 % 4", 4.0);
    ab_num("var x = 10; x = x * 2; x + 1", 21.0);
    ab_num("var s = 0; for (var i = 0; i < 1000; i++) s += i; s", 499500.0);
    ab_num("var i = 0; var n = 0; while (i < 500) { i++; n = n + i; } n",
           125250.0);
    ab_num("var s = 0; for (var i = 0; i < 100; i++) { for (var j = 0; j < "
           "10; j++) s += j; } s",
           4500.0);
    ab_num("var a = 7; a += 3; a -= 2; a = a * 4; a", 32.0);
}

static void jit_compare(void) {
    ab_bool("1 < 2 && 3 >= 3", 1);
    ab_bool("7 == 7 && 7 != 8", 1);
    ab_bool("5 > 9 || 2 <= 2", 1);
    ab_bool("\"a\" == \"a\" && \"a\" != \"b\"", 1);
    ab_num("var x = 5; var y = x > 3 ? 100 : 200; y", 100.0);
    ab_bool("!0", 1);
}

static void jit_functions(void) {
    ab_num("function f(n) { return n + 1; } f(41)", 42.0);
    ab_num("function g(x) { return x + 1; } function f(a, b) { return a * b "
           "+ g(a); } f(3, 4)",
           16.0);
    ab_num("function fib(n) { if (n < 2) return n; return fib(n - 1) + "
           "fib(n - 2); } fib(18)",
           2584.0);
    ab_num("function sum(n) { if (n == 0) return 0; return n + sum(n - 1); } "
           "sum(100)",
           5050.0);
    ab_num("function f() { return 42; } f()", 42.0);
}

static void jit_objects(void) {
    ab_num("var o = {a: 1, b: 2}; o.a + o.b", 3.0);
    ab_num("var a = [1, 2, 3]; a[0] + a[1] * a[2]", 7.0);
    ab_num("var o = {x: 5}; o.x = o.x + 1; o.x", 6.0);
    ab_num("var a = []; a[0] = 3; a[1] = 4; a[0] * a[1]", 12.0);
    ab_str("\"foo\" + \"bar\"", "foobar");
    ab_str("\"x\" + 5", "x5");
}

static void jit_classes(void) {
    ab_num("class C { constructor(n) { this.n = n; } get() { return this.n * "
           "2; } } var c = new C(21); c.get()",
           42.0);
}

/* engagement: native code must actually run, and hot functions promote */
static void jit_engagement(void) {
    struct zjs j;
    struct zjs_val r;
    const char *src =
        "function fib(n) { if (n < 2) return n; return fib(n - 1) + "
        "fib(n - 2); } var s = 0; for (var i = 0; i < 1000; i++) s += i; "
        "fib(12) + s";
    uint32_t k;
    int promoted = 0;

    if (!jit_setup(&j, 0))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 144.0 + 499500.0);
    /* top-level native entry + at least one hot function body */
    ZD_CHECK(j.stats.jit_entries > 0);
    ZD_CHECK(j.stats.jit_compiles > 0);
    /* fib ran ~260 times: it must have been promoted out of the
     * interpreter at the call threshold */
    for (k = 0; k < j.obj_count; ++k) {
        const struct zjs_obj *o = &j.objects[k];
        if (o->kind == ZJS_T_FUNCTION && o->jit_off >= 0)
            promoted = 1;
    }
    ZD_CHECK(promoted);
}

/* NaN comparisons must follow JS semantics on every tier */
static void jit_nan(void) {
    ab_bool("0 / 0 < 1", 0);
    ab_bool("1 < 0 / 0", 0);
    ab_bool("0 / 0 <= 1", 0);
    ab_bool("1 <= 0 / 0", 0);
    ab_bool("0 / 0 > 1", 0);
    ab_bool("0 / 0 >= 1", 0);
    ab_bool("0 / 0 == 0 / 0", 0);
    ab_bool("0 / 0 != 0 / 0", 1);
}

/* tier 3: hot functions recompile type-specialized and stay correct */
static void jit_hot_parity(void) {
    struct zjs j;
    struct zjs_val r;
    const char *src =
        "function fib(n) { if (n < 2) return n; return fib(n - 1) + "
        "fib(n - 2); } var i = 0; var acc = 0; while (i < 20) { acc = "
        "fib(10); i = i + 1; } acc";

    if (!jit_setup(&j, 0))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 55.0);
    ZD_CHECK(j.stats.jit_hot_compiles > 0);
}

/* a specialized function called with a wrong-type argument must deopt
 * and produce the interpreted result */
static void jit_hot_deopt(void) {
    struct zjs j;
    struct zjs_val r;
    const char *src =
        "function f(n) { return n + 1; } var i = 0; var last = 0;"
        "while (i < 30) { last = f(i); i = i + 1; } last + f(\"x\")";

    if (!jit_setup(&j, 0))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    ZD_CHECK(r.type == ZJS_T_STRING && r.u.str < j.str_count);
    if (r.type == ZJS_T_STRING && r.u.str < j.str_count)
        ZD_CHECK(j.str_len[r.u.str] == 4 &&
                 memcmp(j.str_arena + j.str_off[r.u.str], "30x1", 4) == 0);
    ZD_CHECK(j.stats.jit_deopts > 0);
}

/* mixed argument types keep the function polymorphic: no specialization */
static void jit_hot_poly(void) {
    struct zjs j;
    struct zjs_val r;
    const char *src =
        "function g(n) { return n; } var i = 0; var acc = 0;"
        "while (i < 30) { acc = i > 15 ? g(1) : g(\"s\"); i = i + 1; } acc";

    if (!jit_setup(&j, 0))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 1.0);
    ZD_CHECK(j.stats.fb_poly > 0);
    ZD_CHECK_EQ(j.stats.jit_hot_compiles, 0u);
}

/* CFI: only registered entry offsets are callable */
static void jit_cfi(void) {
    struct zjs j;
    struct zjs_val r;
    const char *src = "function f(n) { return n; } f(1)";

    if (!jit_setup(&j, 0))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    /* recompile something so the arena has entries */
    zjs_jit_invalidate(&j);
    zjs_eval(&j, src, (uint32_t)strlen(src), &r);
    {
        /* top-level entry is past the randomized INT3 pad */
        int32_t top = j.jit_nent ? (int32_t)j.jit_ent[j.jit_nent - 1] : -1;
        ZD_CHECK(top > 0);
        ZD_CHECK(zjs_jit_valid_entry(&j, top));
    }
    ZD_CHECK(!zjs_jit_valid_entry(&j, 0)); /* pad: must trap, not run */
    ZD_CHECK(!zjs_jit_valid_entry(&j, -1));
    ZD_CHECK(!zjs_jit_valid_entry(&j, 99999));
    ZD_CHECK(!zjs_jit_valid_entry(&j, 12345));
}

/* re-eval invalidates old native code: stale arena offsets must not be
 * callable and the fresh compilation must still be correct */
static void jit_reval(void) {
    struct zjs j;
    struct zjs_val r;
    const char *s1 = "function f(n) { return n + 1; } var i = 0; var a = 0;"
                     "while (i < 10) { a = f(i); i = i + 1; } a";
    const char *s2 = "var s = 0; for (var i = 0; i < 10; i++) s += i; s";

    if (!jit_setup(&j, 0))
        return;
    ZD_CHECK_OK(zjs_eval(&j, s1, (uint32_t)strlen(s1), &r));
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 10.0);
    ZD_CHECK_OK(zjs_eval(&j, s2, (uint32_t)strlen(s2), &r));
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 45.0);
    /* old mid-arena entries were dropped by invalidate */
    ZD_CHECK(!zjs_jit_valid_entry(&j, 100));
    ZD_CHECK(!zjs_jit_valid_entry(&j, 250));
    /* the fresh top-level entry is registered (past the INT3 pad) */
    {
        int32_t top = j.jit_nent ? (int32_t)j.jit_ent[j.jit_nent - 1] : -1;
        ZD_CHECK(top > 0);
        ZD_CHECK(zjs_jit_valid_entry(&j, top));
        ZD_CHECK(!zjs_jit_valid_entry(&j, 0)); /* pad is not callable */
    }
    ZD_CHECK(j.jit_nent <= 32);
}

/* a code arena too small to compile anything must fall back cleanly */
static void jit_fallback(void) {
    struct zjs j;
    struct zjs_val r;
    const char *src = "var s = 0; for (var i = 0; i < 100; i++) s += i; s";

    if (!jit_setup(&j, 32))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 4950.0);
    ZD_CHECK_EQ(j.stats.jit_compiles, 0u);
}

/* ---- hardening (Sprint 3c): W^X, blinding, randomized layout ---- */

static struct zjs *jit_setup_own(struct zjs *j, void **buf) {
    zjs_init(j);
    *buf = mmap(NULL, JIT_BUF_SZ, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!*buf || *buf == MAP_FAILED) {
        *buf = NULL;
        return NULL;
    }
    zjs_jit_init(j, *buf, JIT_BUF_SZ);
    return j;
}

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__ && defined(__linux__)
static int region_has_w(const void *p, uint32_t len) {
    uintptr_t lo = (uintptr_t)p, hi = lo + len;
    char line[256];
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f)
        return -1;
    while (fgets(line, sizeof(line), f)) {
        unsigned long a1 = 0, a2 = 0;
        char perm[8] = {0};
        if (sscanf(line, "%lx-%lx %7s", &a1, &a2, perm) == 3) {
            if (a2 > lo && a1 < hi && perm[1] == 'w') {
                fclose(f);
                return 1;
            }
        }
    }
    fclose(f);
    return 0;
}
#endif

static void jit_wx(void) {
    struct zjs j;
    void *buf = NULL;
    struct zjs_val r;
    static const char src[] =
        "function f(n){var s=0;var i=0;while(i<n){s=s+i*2;i=i+1;}return s;}"
        "f(20);";

    if (!jit_setup_own(&j, &buf))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)sizeof(src) - 1, &r));
    ZD_CHECK_EQ(r.type, ZJS_T_NUMBER);
    ZD_CHECK(r.u.number == 380.0);
    ZD_CHECK(j.stats.jit_compiles > 0); /* tier-up actually happened */
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__ && defined(__linux__)
    /* sealed code pages must not be writable (W^X: never RWX) */
    if (j.jit_used)
        ZD_CHECK_EQ(region_has_w(j.jit_code, j.jit_used), 0);
#endif
    /* and still runs after sealing */
    {
        struct zjs_val r2;
        ZD_CHECK_OK(zjs_eval(&j, "f(5);", 5, &r2));
        ZD_CHECK(r2.u.number == 20.0);
    }
}

static void jit_blind(void) {
    struct zjs j;
    void *buf = NULL;
    struct zjs_val r;
    static const char lit[] = "1.2345678901234567e+300";
    char src[160];
    double d;
    uint64_t bits = 0;
    uint32_t i;
    int found = 0;

    snprintf(src, sizeof(src),
             "function g(x){return x+%s;}g(1);g(2);g(3);g(4);g(0);", lit);

    if (!jit_setup_own(&j, &buf))
        return;
    ZD_CHECK_OK(zjs_eval(&j, src, (uint32_t)strlen(src), &r));
    ZD_CHECK(j.stats.jit_compiles > 0);
    ZD_CHECK_EQ(r.type, ZJS_T_NUMBER);
    d = r.u.number;            /* the engine's exact constant */
    zd_memcpy(&bits, &d, sizeof(bits));
    /* the raw constant must not appear in the code stream (blinded) */
    for (i = 0; i + 8 <= j.jit_used; ++i) {
        uint64_t v = 0;
        zd_memcpy(&v, j.jit_code + i, 8);
        if (v == bits) {
            found = 1;
            break;
        }
    }
    ZD_CHECK(!found);
    /* behaviour unchanged */
    {
        struct zjs_val r2;
        ZD_CHECK_OK(zjs_eval(&j, "g(1);", 5, &r2));
        ZD_CHECK(r2.type == ZJS_T_NUMBER);
        ZD_CHECK(r2.u.number == d + 1.0);
    }
}

static void jit_layout_random(void) {
    struct zjs j1, j2, j3;
    void *b1 = NULL, *b2 = NULL, *b3 = NULL;
    struct zjs_val r;
    static const char src[] = "function h(x){return x*3+1;}h(4);";

    /* different seeds -> different code layout / blinded constants */
    if (jit_setup_own(&j1, &b1)) {
        zjs_jit_seed(&j1, 0x1111222233334444ull);
        ZD_CHECK_OK(zjs_eval(&j1, src, (uint32_t)sizeof(src) - 1, &r));
    }
    if (jit_setup_own(&j2, &b2)) {
        zjs_jit_seed(&j2, 0xaaaabbbbccccddddull);
        ZD_CHECK_OK(zjs_eval(&j2, src, (uint32_t)sizeof(src) - 1, &r));
    }
    if (j1.jit_used && j2.jit_used) {
        uint32_t n = j1.jit_used < j2.jit_used ? j1.jit_used : j2.jit_used;
        ZD_CHECK(j1.jit_used != j2.jit_used ||
                 zd_memcmp(j1.jit_code, j2.jit_code, n) != 0);
    }
    /* same seed -> reproducible code (deterministic builds) */
    if (jit_setup_own(&j3, &b3)) {
        zjs_jit_seed(&j3, 0x1111222233334444ull);
        ZD_CHECK_OK(zjs_eval(&j3, src, (uint32_t)sizeof(src) - 1, &r));
    }
    if (j1.jit_used && j3.jit_used) {
        ZD_CHECK_EQ(j1.jit_used, j3.jit_used);
        ZD_CHECK(zd_memcmp(j1.jit_code, j3.jit_code, j1.jit_used) == 0);
    }
}

void zd_test_zjs_jit_suite(void) {
    ZD_RUN(jit_arith);
    ZD_RUN(jit_compare);
    ZD_RUN(jit_functions);
    ZD_RUN(jit_objects);
    ZD_RUN(jit_classes);
    ZD_RUN(jit_engagement);
    ZD_RUN(jit_nan);
    ZD_RUN(jit_hot_parity);
    ZD_RUN(jit_hot_deopt);
    ZD_RUN(jit_hot_poly);
    ZD_RUN(jit_cfi);
    ZD_RUN(jit_reval);
    ZD_RUN(jit_fallback);
  ZD_RUN(jit_ic);
  ZD_RUN(jit_wx);
  ZD_RUN(jit_blind);
  ZD_RUN(jit_layout_random);
}
