/* zjs engine tests: real JavaScript programs through the full
 * lexer -> compiler -> VM pipeline. */
#include "test_harness.h"
#include <zeroos/desktop/zjs.h>

#include <stdio.h>
#include <string.h>

/* ---- helpers ---- */

static double eval_num(const char *src, int *ok) {
    struct zjs j;
    struct zjs_val r;
    zjs_init(&j);
    *ok = zjs_eval(&j, src, (uint32_t)strlen(src), &r) == 0;
    return *ok && r.type == ZJS_T_NUMBER ? r.u.number : -1.0;
}

static int eval_bool(const char *src) {
    struct zjs j;
    struct zjs_val r;
    zjs_init(&j);
    if (zjs_eval(&j, src, (uint32_t)strlen(src), &r) != 0)
        return -1;
    return r.type == ZJS_T_BOOL ? (int)r.u.boolean : -2;
}

static int eval_str_is(const char *src, const char *want) {
    struct zjs j;
    struct zjs_val r;
    int ok = 0;
    zjs_init(&j);
    if (zjs_eval(&j, src, (uint32_t)strlen(src), &r) == 0 &&
        r.type == ZJS_T_STRING && r.u.str < j.str_count) {
        const char *s = j.str_arena + j.str_off[r.u.str];
        ok = j.str_len[r.u.str] == strlen(want) &&
             memcmp(s, want, j.str_len[r.u.str]) == 0;
    }
    return ok;
}

/* native that records "print" arguments into j->print */
static struct zjs_val nat_print(struct zjs *j, const struct zjs_val *args,
                                uint32_t argc) {
    uint32_t i;
    struct zjs_val none;
    none.type = ZJS_T_UNDEFINED;
    none.u.number = 0;
    for (i = 0; i < argc; ++i) {
        char buf[32];
        const char *s;
        uint32_t n;
        if (args[i].type == ZJS_T_STRING && args[i].u.str < j->str_count) {
            s = j->str_arena + j->str_off[args[i].u.str];
            n = j->str_len[args[i].u.str];
        } else if (args[i].type == ZJS_T_NUMBER) {
            n = (uint32_t)sprintf(buf, "%g", args[i].u.number);
            s = buf;
        } else {
            s = "?";
            n = 1;
        }
        if (i && j->print_len < ZJS_PRINT_CAP - 1)
            j->print[j->print_len++] = ' ';
        if (j->print_len + n < ZJS_PRINT_CAP) {
            memcpy(j->print + j->print_len, s, n);
            j->print_len += n;
        }
    }
    j->print[j->print_len] = 0;
    return argc ? args[0] : none;
}

/* ---- suites ---- */

static void zjs_arith(void) {
    int ok;
    ZD_CHECK(eval_num("1 + 2 * 3 - 4 / 2", &ok) == 5.0 && ok);
    ZD_CHECK(eval_num("(1 + 2) * 3", &ok) == 9.0 && ok);
    ZD_CHECK(eval_num("7 % 3", &ok) == 1.0 && ok);
    ZD_CHECK(eval_num("-5 + 2", &ok) == -3.0 && ok);
    ZD_CHECK(eval_num("1.5 * 2", &ok) == 3.0 && ok);
    ZD_CHECK(eval_num("2 + 3 * 4 - 6 / 2 % 4", &ok) == 11.0 && ok);
    ZD_CHECK(eval_num("100 / 10 / 2", &ok) == 5.0 && ok);
}

static void zjs_strings(void) {
    int ok;
    ZD_CHECK(eval_str_is("\"foo\" + \"bar\"", "foobar"));
    ZD_CHECK(eval_str_is("\"n=\" + 42", "n=42"));
    ZD_CHECK(eval_str_is("\"a\" + 1 + 2", "a12"));
    ZD_CHECK(eval_str_is("1 + 2 + \"x\"", "3x"));
    ZD_CHECK(eval_num("\"abc\".length", &ok) == 3.0 && ok);
    ZD_CHECK(eval_str_is("\"x\" + true", "xtrue"));
}

static void zjs_logic(void) {
    ZD_CHECK(eval_bool("3 < 5") == 1);
    ZD_CHECK(eval_bool("5 <= 5") == 1);
    ZD_CHECK(eval_bool("2 == 2") == 1);
    ZD_CHECK(eval_bool("2 != 3") == 1);
    ZD_CHECK(eval_bool("\"ab\" == \"ab\"") == 1);
    ZD_CHECK(eval_bool("\"ab\" < \"b\"") == 1);
    ZD_CHECK(eval_bool("!0") == 1);
    ZD_CHECK(eval_bool("!\"\"") == 1);
    int ok;
    ZD_CHECK(eval_num("0 || 7", &ok) == 7.0 && ok);
    ZD_CHECK(eval_num("1 && 0", &ok) == 0.0 && ok);
    ZD_CHECK(eval_num("1 && 2", &ok) == 2.0 && ok);
    ZD_CHECK(eval_num("(1 > 2) ? 10 : 20", &ok) == 20.0 && ok);
    ZD_CHECK(eval_num("(1 < 2) ? 10 : 20", &ok) == 10.0 && ok);
}

static void zjs_vars(void) {
    int ok;
    ZD_CHECK(eval_num("var x = 10; x = x * 2; x", &ok) == 20.0 && ok);
    ZD_CHECK(eval_num("let a = 5; a += 3; a", &ok) == 8.0 && ok);
    ZD_CHECK(eval_num("var s = 10; s -= 4; s", &ok) == 6.0 && ok);
    /* postfix ++ yields the OLD value (JS semantics) */
    ZD_CHECK(eval_num("var i = 5; var j = i++; i * 10 + j", &ok) == 65.0 && ok);
    ZD_CHECK(eval_num("var k = 5; ++k; k", &ok) == 6.0 && ok);
    ZD_CHECK(eval_num("var m = 5; m--; m", &ok) == 4.0 && ok);
    ZD_CHECK(eval_num("var n = 5; var t = n--; n * 10 + t", &ok) == 45.0 && ok);
}

static void zjs_control(void) {
    int ok;
    /* if / else */
    ZD_CHECK(eval_num("var x = -3; var s = 0;"
                      "if (x > 0) s = 1; else if (x < 0) s = -1; s",
                      &ok) == -1.0 && ok);
    /* while */
    ZD_CHECK(eval_num("var i = 0; var sum = 0;"
                      "while (i < 5) { i = i + 1; sum += i; } sum",
                      &ok) == 15.0 && ok);
    /* for + break */
    ZD_CHECK(eval_num("var s = 0; for (var i = 0; i < 10; i++) {"
                      "  if (i == 4) break; s += i; } s",
                      &ok) == 6.0 && ok);
    /* for + continue */
    ZD_CHECK(eval_num("var s = 0; for (var i = 0; i < 5; i++) {"
                      "  if (i == 2) continue; s += i; } s",
                      &ok) == 8.0 && ok);
    /* nested loops + break (inner only) */
    ZD_CHECK(eval_num("var s = 0; for (var i = 0; i < 3; i++) {"
                      "  for (var j = 0; j < 3; j++) {"
                      "    if (j == 1) break; s += 1; } } s",
                      &ok) == 3.0 && ok);
    /* for sum 1..10 */
    ZD_CHECK(eval_num("var s = 0; for (var i = 1; i <= 10; i++) s += i; s",
                      &ok) == 55.0 && ok);
}

static void zjs_functions(void) {
    int ok;
    ZD_CHECK(eval_num("function fact(n) {"
                      "  if (n <= 1) return 1;"
                      "  return n * fact(n - 1);"
                      "} fact(10)",
                      &ok) == 3628800.0 && ok);
    ZD_CHECK(eval_num("function fib(n) {"
                      "  if (n < 2) return n;"
                      "  return fib(n - 1) + fib(n - 2);"
                      "} fib(15)",
                      &ok) == 610.0 && ok);
    /* function as a value */
    ZD_CHECK(eval_num("function add(a, b) { return a + b; }"
                      "var f = add; f(2, 3)",
                      &ok) == 5.0 && ok);
    /* local scope: shadowing */
    ZD_CHECK(eval_num("function f() { var x = 1; return x; }"
                      "var x = 99; f() + x",
                      &ok) == 100.0 && ok);
    /* multiple returns */
    ZD_CHECK(eval_num("function sign(n) {"
                      "  if (n > 0) return 1;"
                      "  if (n < 0) return -1;"
                      "  return 0;"
                      "} sign(-7)",
                      &ok) == -1.0 && ok);
}

static void zjs_objects(void) {
    int ok;
    ZD_CHECK(eval_num("var o = {a: 1, b: 2}; o.a + o.b", &ok) == 3.0 && ok);
    ZD_CHECK(eval_num("var o = {a: 1}; o.c = 7; o.c", &ok) == 7.0 && ok);
    ZD_CHECK(eval_num("var o = {a: {b: 3}}; o.a.b", &ok) == 3.0 && ok);
    ZD_CHECK(eval_num("var o = {n: 1}; o.n += 41; o.n", &ok) == 42.0 && ok);
    ZD_CHECK(eval_num("var k = \"q\"; var o = {}; o[k] = 5; o.q", &ok) == 5.0 && ok);
    ZD_CHECK(eval_num("var o = {v: 2}; var p = \"v\"; o[p] * 10", &ok) == 20.0 && ok);
}

static void zjs_arrays(void) {
    int ok;
    ZD_CHECK(eval_num("var a = [10, 20, 30]; a[1] = 99;"
                      "a[0] + a[1] + a[2]", &ok) == 139.0 && ok);
    ZD_CHECK(eval_num("var a = [1, 2, 3]; a.length", &ok) == 3.0 && ok);
    ZD_CHECK(eval_num("var a = [0, 0, 0];"
                      "for (var i = 0; i < 3; i++) a[i] = i * i;"
                      "a[0] + a[1] + a[2]", &ok) == 5.0 && ok);
    ZD_CHECK(eval_num("var a = [5]; a[1] = 6; a.length", &ok) == 2.0 && ok);
}

static void zjs_class(void) {
    int ok;
    ZD_CHECK(eval_num("class Point {"
                      "  constructor(x, y) { this.x = x; this.y = y; }"
                      "  sum() { return this.x + this.y; }"
                      "}"
                      "var p = new Point(3, 4); p.sum()",
                      &ok) == 7.0 && ok);
    /* instance fields + second instance independent */
    ZD_CHECK(eval_num("class C { constructor(n) { this.n = n; } }"
                      "var a = new C(1); var b = new C(2); a.n * 10 + b.n",
                      &ok) == 12.0 && ok);
    /* method via prototype + field update */
    ZD_CHECK(eval_num("class Counter {"
                      "  constructor() { this.n = 0; }"
                      "  inc() { this.n++; return this.n; }"
                      "}"
                      "var c = new Counter(); c.inc(); c.inc(); c.n",
                      &ok) == 2.0 && ok);
    /* class without an explicit constructor */
    ZD_CHECK(eval_num("class D { hello() { return 7; } }"
                      "var d = new D(); d.hello()",
                      &ok) == 7.0 && ok);
    /* this in methods */
    ZD_CHECK(eval_num("class Box {"
                      "  constructor(v) { this.v = v; }"
                      "  get() { return this.v; }"
                      "}"
                      "var b = new Box(21); b.get() * 2",
                      &ok) == 42.0 && ok);
}

static void zjs_native(void) {
    struct zjs j;
    struct zjs_val r;
    zjs_init(&j);
    ZD_CHECK(zjs_register_native(&j, "print", nat_print) == 0);
    ZD_CHECK(zjs_eval(&j, "print(\"hi\", 1 + 1);",
                      (uint32_t)strlen("print(\"hi\", 1 + 1);"), &r) == 0);
    ZD_CHECK(strcmp(j.print, "hi 2") == 0);
    /* native visible from inside functions */
    zjs_init(&j);
    ZD_CHECK(zjs_register_native(&j, "print", nat_print) == 0);
    ZD_CHECK(zjs_eval(&j, "function go() { print(\"ok\"); } go();",
                      (uint32_t)strlen("function go() { print(\"ok\"); } go();"),
                      &r) == 0);
    ZD_CHECK(strcmp(j.print, "ok") == 0);
}

static void zjs_errors(void) {
    struct zjs j;
    struct zjs_val r;
    zjs_init(&j);
    /* syntax errors */
    ZD_CHECK_ERR(zjs_eval(&j, "1 +", 3, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zjs_eval(&j, "if (", 4, &r), ZD_EINVAL);
    ZD_CHECK_ERR(zjs_eval(&j, "var 1x = 2;", 11, &r), ZD_EINVAL);
    /* runtime error: call to a non-function */
    ZD_CHECK_ERR(zjs_eval(&j, "var q = 1; q();", 15, &r), ZD_EBUSY);
    /* errors do not poison later runs */
    ZD_CHECK(zjs_eval(&j, "2 + 2", 5, &r) == 0);
    ZD_CHECK(r.type == ZJS_T_NUMBER && r.u.number == 4.0);
}

static void zjs_program(void) {
    /* one realistic script mixing everything */
    static const char *prog =
        "function clamp(v, lo, hi) {"
        "  if (v < lo) return lo;"
        "  if (v > hi) return hi;"
        "  return v;"
        "}"
        "class Rect {"
        "  constructor(w, h) { this.w = w; this.h = h; }"
        "  area() { return this.w * this.h; }"
        "  grow(n) { this.w += n; this.h += n; }"
        "}"
        "var total = 0;"
        "var rects = [new Rect(2, 3), new Rect(4, 5)];"
        "for (var i = 0; i < rects.length; i++) {"
        "  rects[i].grow(1);"
        "  total += rects[i].area();"
        "}"
        "total = clamp(total, 0, 100);"
        "total";
    int ok;
    /* rects become 3x4=12 and 5x6=30 -> 42 */
    ZD_CHECK(eval_num(prog, &ok) == 42.0 && ok);
}

void zd_test_zjs_suite(void) {
    ZD_RUN(zjs_arith);
    ZD_RUN(zjs_strings);
    ZD_RUN(zjs_logic);
    ZD_RUN(zjs_vars);
    ZD_RUN(zjs_control);
    ZD_RUN(zjs_functions);
    ZD_RUN(zjs_objects);
    ZD_RUN(zjs_arrays);
    ZD_RUN(zjs_class);
    ZD_RUN(zjs_native);
    ZD_RUN(zjs_errors);
    ZD_RUN(zjs_program);
}
