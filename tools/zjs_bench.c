/* tools/zjs_bench.c - zjs JIT benchmark harness (hosted).
 *
 * Runs microbenchmarks interpreted vs tiered-JIT and prints the speedup.
 * Usage: tools/zjs_bench [iters_scale]
 * The same binary on the target laptop gives the G560 numbers.
 */
#define _GNU_SOURCE
#include <zeroos/desktop/zjs.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>

#define BUF_SZ (1u << 20)

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void *jitbuf;

static struct zjs *setup(struct zjs *j) {
    zjs_init(j);
    if (!jitbuf) {
        jitbuf = mmap(NULL, BUF_SZ, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (jitbuf == MAP_FAILED) return NULL;
    }
    zjs_jit_init(j, jitbuf, BUF_SZ);
    return j;
}

static double run(struct zjs *j, const char *src, double *out, int *err) {
    struct zjs_val r;
    double t0, t1;
    t0 = now_ms();
    *err = zjs_eval(j, src, (uint32_t)strlen(src), &r);
    t1 = now_ms();
    *out = (r.type == ZJS_T_NUMBER) ? r.u.number : 0.0;
    return t1 - t0;
}

static void bench(const char *name, const char *src) {
    struct zjs ji, jj;
    double vi = 0, vj = 0, ti, tj;
    int ei = 0, ej = 0;

    if (!setup(&ji) || !setup(&jj))
        return;
    ji.jit_force_interp = 1;
    ti = run(&ji, src, &vi, &ei);
    tj = run(&jj, src, &vj, &ej);
    printf("%-22s interp %8.2f ms   jit %8.2f ms   %s%5.2fx   (val %g%s)\n",
           name, ti, tj, tj > 0.001 ? "speedup " : "n/a     ",
           tj > 0.001 ? ti / tj : 0.0, vj,
           (ei == 0 && ej == 0 && vi == vj) ? "" : "  MISMATCH!");
}

int main(int argc, char **argv) {
    long n = (argc > 1) ? strtol(argv[1], NULL, 0) : 1;
    char src[4096];
    if (n < 1) n = 1;

    snprintf(src, sizeof(src),
        "function fib(n){if(n<2)return n;return fib(n-1)+fib(n-2);}fib(%ld);",
        20L + (n > 4 ? 4 : n));
    bench("fib(recursive)", src);

    snprintf(src, sizeof(src),
        "var s=0;var i=0;while(i<%ld){s=s+i*2.5;i=i+1;}s", 2000000L * n);
    bench("numeric loop", src);

    snprintf(src, sizeof(src),
        "function hot(x){return x*3+1;}var a=0;var i=0;while(i<%ld){a=hot(a%%97);i=i+1;}a",
        800000L * n);
    bench("hot function calls", src);

    snprintf(src, sizeof(src),
        "var o={a:1,b:2};var i=0;var t=0;while(i<%ld){o.a=o.a+1;t=t+o.b;i=i+1;}t",
        600000L * n);
    bench("object props", src);

    snprintf(src, sizeof(src),
        "var s=0;var i=0;while(i<%ld){if(i%%3==0){s=s+1;}else if(i%%3==1){s=s+2;}else{s=s+3;}i=i+1;}s",
        1000000L * n);
    bench("branchy loop", src);
    return 0;
}
