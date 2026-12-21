/* zjs (bounded JavaScript-subset interpreter) tests.  Each program is run on a
 * fresh reset of one static VM and checked for exact output and status. */

#include <zeroos/desktop/zjs.h>
#include "test_harness.h"

static struct zjs_vm g_vm;

/* Runs src and checks the status and, for successful runs, the output. */
static void expect_run(const char *src, int status, const char *want) {
    char out[512];
    uint32_t out_len = 0;
    struct zjs_result res;
    int rc = zjs_run(&g_vm, src, (uint32_t)zd_str_length(src), out, sizeof(out), &out_len, &res);
    ZD_CHECK_EQ(rc, status);
    ZD_CHECK_EQ(res.status, status);
    if (status == ZJS_OK) {
        ZD_CHECK_EQ(out_len, (uint32_t)zd_str_length(want));
        ZD_CHECK(out_len == zd_str_length(want) && zd_memcmp(out, want, out_len) == 0);
    }
}

static void test_arithmetic_and_print(void) {
    expect_run("print(1 + 2 * 3);", ZJS_OK, "7\n");
    expect_run("print((1 + 2) * 3, 10 - 4 - 3, 2 * 3 % 4);", ZJS_OK, "9 3 2\n");
    expect_run("print(7 / 2, -7 / 2, 7 % 3, -7 % 3);", ZJS_OK, "3 -3 1 -1\n");
    expect_run("print(-3 * -(2 + 1));", ZJS_OK, "9\n");
    expect_run("print();", ZJS_OK, "\n");
    expect_run("print(9223372036854775807);", ZJS_OK, "9223372036854775807\n");
    expect_run("print(-9223372036854775807 - 1);", ZJS_OK, "-9223372036854775808\n");
}

static void test_variables_and_assignment(void) {
    expect_run("var x = 10; x = x - 4; print(x);", ZJS_OK, "6\n");
    expect_run("let a = 1; var b; print(a, b);", ZJS_OK, "1 undefined\n");
    expect_run("var x = 1; var x = 2; print(x);", ZJS_OK, "2\n");
    /* a re-declaration without initializer keeps the value */
    expect_run("var x = 5; var x; print(x);", ZJS_OK, "5\n");
}

static void test_strings(void) {
    expect_run("let s = \"a\" + 1 + true; print(s);", ZJS_OK, "a1true\n");
    expect_run("print(\"a\\tb\\n\");", ZJS_OK, "a\tb\n\n");
    expect_run("print('it\\'s', \"say \\\"hi\\\"\");", ZJS_OK, "it's say \"hi\"\n");
    expect_run("print(\"abc\" < \"abd\", \"b\" > \"abc\", \"x\" == \"x\", \"\" == \"a\");", ZJS_OK,
               "true true true false\n");
    expect_run("print(\"n=\" + -5);", ZJS_OK, "n=-5\n");
}

static void test_control_flow(void) {
    expect_run("if (1 < 2) { print(\"yes\"); } else { print(\"no\"); }", ZJS_OK, "yes\n");
    expect_run("var n = 5; if (n == 1) { print(\"one\"); } else if (n == 5) { print(\"five\"); }"
               " else { print(\"other\"); }",
               ZJS_OK, "five\n");
    expect_run("var i = 0; var t = 0; while (i < 5) { t = t + i; i = i + 1; } print(t);", ZJS_OK,
               "10\n");
    expect_run("if (0) { print(1); }", ZJS_OK, "");
    expect_run("{ var y = 3; { y = y * 2; } } print(y);", ZJS_OK, "6\n");
    expect_run("; ; print(1);;", ZJS_OK, "1\n");
}

static void test_logic_and_equality(void) {
    /* && and || short-circuit and return operands */
    expect_run("print(0 && undefined_name);", ZJS_OK, "0\n");
    expect_run("print(1 || undefined_name);", ZJS_OK, "1\n");
    expect_run("print(\"\" || \"fallback\", 2 && 3);", ZJS_OK, "fallback 3\n");
    expect_run("print(!0, !\"\", !\"x\", !null);", ZJS_OK, "true true false true\n");
    /* strict: no coercion between types */
    expect_run("print(1 == \"1\", null == null, undefined === undefined, true != false);", ZJS_OK,
               "false true true true\n");
    expect_run("print(0 == false, 1 === 1);", ZJS_OK, "false true\n");
    expect_run("print(1 < 2 == true);", ZJS_OK, "true\n");
}

static void test_comments_and_whitespace(void) {
    expect_run("// leading comment\nprint(1); // trailing\n\tprint(2);", ZJS_OK, "1\n2\n");
}

static void test_reference_and_type_errors(void) {
    expect_run("print(x);", ZJS_REFERENCE, "");
    expect_run("x = 1;", ZJS_REFERENCE, "");
    expect_run("print(alert(1));", ZJS_TYPE, "");
    expect_run("print(1 + true);", ZJS_TYPE, "");
    expect_run("print(\"a\" < 1);", ZJS_TYPE, "");
    expect_run("print(-true);", ZJS_TYPE, "");
    expect_run("print;", ZJS_REFERENCE, "");
}

static void test_range_errors(void) {
    expect_run("print(1 / 0);", ZJS_RANGE, "");
    expect_run("print(1 % 0);", ZJS_RANGE, "");
    expect_run("print(9223372036854775807 + 1);", ZJS_RANGE, "");
    expect_run("print(-9223372036854775807 - 2);", ZJS_RANGE, "");
    expect_run("print(3037000500 * 3037000500);", ZJS_RANGE, "");
    expect_run("print(99999999999999999999);", ZJS_RANGE, "");
}

static void test_syntax_errors(void) {
    expect_run("var 1 = 2;", ZJS_SYNTAX, "");
    expect_run("print(1.5);", ZJS_SYNTAX, "");
    expect_run("print(\"unterminated);", ZJS_SYNTAX, "");
    expect_run("if (1) print(1);", ZJS_SYNTAX, "");
    expect_run("function f() {}", ZJS_SYNTAX, "");
    expect_run("print(1)", ZJS_SYNTAX, "");
    expect_run("1 = 2;", ZJS_SYNTAX, "");
    expect_run("print(1) print(2);", ZJS_SYNTAX, "");
    expect_run("print(\"\\q\");", ZJS_SYNTAX, "");
    expect_run("print(1 @ 2);", ZJS_SYNTAX, "");
    expect_run("{ print(1);", ZJS_SYNTAX, "");
    expect_run("print(1) }", ZJS_SYNTAX, "");
    expect_run("var if = 1;", ZJS_SYNTAX, "");
}

static void test_budget_and_limits(void) {
    /* an endless loop ends with the budget error, not a hang */
    expect_run("while (1) { }", ZJS_BUDGET, "");
    /* deep nesting of parentheses */
    {
        char src[256];
        uint32_t i, n = 0;
        for (i = 0; i < 60; ++i) src[n++] = '(';
        src[n++] = '1';
        for (i = 0; i < 60; ++i) src[n++] = ')';
        src[n] = 0;
        expect_run(src, ZJS_LIMIT, "");
    }
    /* output buffer too small */
    {
        char out[4];
        uint32_t out_len = 0;
        struct zjs_result res;
        int rc = zjs_run(&g_vm, "print(\"hello\");", 15, out, sizeof(out), &out_len, &res);
        ZD_CHECK_EQ(rc, ZJS_LIMIT);
    }
    /* too many nodes: a long run of empty statements */
    {
        static char src[1200];
        uint32_t i;
        for (i = 0; i < 1100; ++i) src[i] = ';';
        src[1100] = 0;
        expect_run(src, ZJS_LIMIT, "");
    }
    /* source over the limit */
    {
        static char big[ZJS_SRC_MAX + 2];
        char out[8];
        uint32_t out_len = 0;
        struct zjs_result res;
        uint32_t i;
        for (i = 0; i < ZJS_SRC_MAX + 1; ++i) big[i] = ' ';
        ZD_CHECK_EQ(zjs_run(&g_vm, big, ZJS_SRC_MAX + 1, out, sizeof(out), &out_len, &res), ZJS_LIMIT);
    }
    /* string heap exhaustion: concatenate until the heap runs out */
    {
        static char src[ZJS_SRC_MAX];
        uint32_t i, n = 0;
        const char *head = "var s = \"";
        const char *tail = "\"; var t = s; ";
        for (i = 0; head[i]; ++i) src[n++] = head[i];
        for (i = 0; i < 2000; ++i) src[n++] = 'x';
        for (i = 0; tail[i]; ++i) src[n++] = tail[i];
        /* 5 doublings of a 2000-byte string exceed the 8 KB heap */
        for (i = 0; i < 5; ++i) {
            const char *step = "t = t + t; ";
            uint32_t k;
            for (k = 0; step[k]; ++k) src[n++] = step[k];
        }
        src[n] = 0;
        expect_run(src, ZJS_LIMIT, "");
    }
}

static void test_reset_between_runs(void) {
    /* state from one run does not leak into the next */
    expect_run("var z = 42; print(z);", ZJS_OK, "42\n");
    expect_run("print(z);", ZJS_REFERENCE, "");
}

void zd_test_zjs_suite(void) {
    ZD_RUN(test_arithmetic_and_print);
    ZD_RUN(test_variables_and_assignment);
    ZD_RUN(test_strings);
    ZD_RUN(test_control_flow);
    ZD_RUN(test_logic_and_equality);
    ZD_RUN(test_comments_and_whitespace);
    ZD_RUN(test_reference_and_type_errors);
    ZD_RUN(test_range_errors);
    ZD_RUN(test_syntax_errors);
    ZD_RUN(test_budget_and_limits);
    ZD_RUN(test_reset_between_runs);
}
