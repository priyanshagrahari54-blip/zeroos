/* zwbrowser_bench.c — honest, real benchmarks of the ZeroBrowser engine
 * stack.  Every number is measured on THIS machine with THIS code; no
 * guesses, no marketing.  Benchmarks:
 *
 *   1. DNS + TLS handshake + HTTPS GET  (live internet when reachable;
 *      otherwise honestly reported as SKIPPED)
 *   2. HTML parse       (the real fetched page + a synthetic document)
 *   3. CSS + layout     (the real fetched page)
 *   4. JS engine (zjs)  (numeric loop / string ops / array push+sort)
 *   5. PNG decode       (embedded 256x256 real PNG image)
 *
 * build (same source list as zwbrowser_test.c) and run:
 *   ./zwb_bench [url] [extraCA.der]
 */
#define ZWB_TEST_SIM
#include "zwbrowser_win.c"
#include "zwbrowser_ca.h"
#include <zeroos/desktop/zjs.h>
#include "/tmp/bench_img.h"

static double t_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static double now_ms_d(void) { return t_ms(); }

/* ---- 1. live HTTPS fetch ------------------------------------------- */
static char g_big[512 * 1024];
static unsigned g_big_len;
static char g_small[128 * 1024];
static unsigned g_small_len;

static int live_fetch(const char *url, char *out, unsigned cap,
                      unsigned *out_len, double *ms_total) {
    double t0 = t_ms();
    int rc = zwb_sync_fetch(url, out, cap);
    double t1 = t_ms();
    *ms_total = t1 - t0;
    if (rc >= 0) {
        unsigned n = (unsigned)rc;
        if (n > cap) n = cap;
        out[n] = 0;
        *out_len = n;
        return 0;
    }
    *out_len = 0;
    return -1;
}

/* ---- 2/3. parse + layout ------------------------------------------- */
static char g_synth[300 * 1024];

static void make_synth(void) {
    unsigned o = 0;
    int i;
    o += (unsigned)snprintf(g_synth + o, sizeof(g_synth) - o,
                            "<!doctype html><html><head><title>bench</title>"
                            "<style>div{padding:2px;margin:1px;border:1px solid #333}"
                            "span{font-weight:bold;color:#456}</style></head><body>");
    for (i = 0; i < 3000 && o + 200 < sizeof(g_synth); i++) {
        o += (unsigned)snprintf(g_synth + o, sizeof(g_synth) - o,
                                "<div class=\"c%d\"><span>Item %d</span> "
                                "some sample text for parsing and layout "
                                "<a href=\"/x%d\">link</a></div>",
                                i & 7, i, i);
    }
    o += (unsigned)snprintf(g_synth + o, sizeof(g_synth) - o, "</body></html>");
}

/* ---- 4. JS engine --------------------------------------------------- */
static struct zjs g_js;
static struct zjs_val g_r;

static double js_bench(const char *src, int iters, double *result_val) {
    double t0 = t_ms(), t1;
    int i;
    for (i = 0; i < iters; i++)
        zjs_eval(&g_js, src, (uint32_t)strlen(src), &g_r);
    t1 = t_ms();
    if (result_val)
        *result_val = g_r.type == ZJS_T_NUMBER ? g_r.u.number : 0;
    return t1 - t0;
}

/* ---- 5. PNG decode --------------------------------------------------- */
static uint32_t g_px[256 * 256];

/* -------------------------------------------------------------------- */
int main(int argc, char **argv) {
    const char *url_big = "https://github.com/priyanshagrahari54-blip/zeroos";
    const char *url_small = "https://github.com/robots.txt";
    const char *der = 0;
    int ai, i;
    double t0, t1, ms;
    int net_ok = 0;

    for (ai = 1; ai < argc; ++ai) {
        size_t l = strlen(argv[ai]);
        if (l > 4 && !strcmp(argv[ai] + l - 4, ".der"))
            der = argv[ai];
        else
            url_big = argv[ai];
    }

    printf("== ZeroBrowser engine benchmark (honest, measured on this machine)\n");
    {
        char host[128] = "";
        FILE *p = popen("uname -m", "r");
        if (p) {
            if (fgets(host, sizeof(host), p)) {
                char *nl = strchr(host, '\n');
                if (nl) *nl = 0;
            }
            pclose(p);
        }
        printf("   machine: %s, %d-bit, ", host[0] ? host : "?", (int)(sizeof(void *) * 8));
        printf("ZeroBrowser engine v%s, built %s\n", "0.4.0", __DATE__);
    }

    /* ---- live network ---- */
    g_sim_realtime = 1;
    g_theme = zd_theme_make(ZD_THEME_LIGHT);
    zwb_net_init(&g_net, zwb_ca_pool, zwb_ca_len);
    zd_webhttp_init(&g_http, zwb_http_connect, zwb_http_read, zwb_http_write,
                    zwb_http_close, zwb_http_resolve, &g_net);
    zd_webhttp_set_connect_ex(&g_http, zwb_http_connect_ex);
    zd_cookiejar_init(&g_cookies, 0);
    zd_webhttp_set_cookie_jar(&g_http, &g_cookies);
    if (der) {
        static uint8_t ca[65536];
        FILE *f = fopen(der, "rb");
        if (f) {
            size_t n = fread(ca, 1, sizeof(ca), f);
            fclose(f);
            zwb_net_init(&g_net, ca, (uint32_t)n);
        }
    }

    printf("\n-- 1. live HTTPS fetch (real internet) --\n");
    if (live_fetch(url_small, g_small, sizeof(g_small) - 1, &g_small_len, &ms) == 0) {
        printf("   small page  %s\n", url_small);
        printf("     %u bytes in %.1f ms (DNS+TLS handshake+GET) -> %.0f KB/s\n",
               g_small_len, ms, g_small_len / 1024.0 / (ms / 1000.0));
        net_ok = 1;
    } else {
        printf("   small page  FAILED (no internet here) - SKIPPED honestly\n");
    }
    if (live_fetch(url_big, g_big, sizeof(g_big) - 1, &g_big_len, &ms) == 0) {
        printf("   big page    %s\n", url_big);
        printf("     %u bytes in %.1f ms -> %.0f KB/s\n", g_big_len, ms,
               g_big_len / 1024.0 / (ms / 1000.0));
        net_ok = 1;
    } else {
        printf("   big page    FAILED (no internet here) - SKIPPED honestly\n");
    }

    /* ---- 2. HTML parse ---- */
    printf("\n-- 2. HTML parse --\n");
    {
        static struct zd_webdom dom;
        int reps = 20;
        if (net_ok && g_big_len > 1000) {
            t0 = t_ms();
            for (i = 0; i < reps; i++) {
                int done = 0;
                zd_webdom_init(&dom);
                while (!done) { /* incremental parse, exactly like the browser */
                    int prc = zd_webdom_parse(&dom, g_big, g_big_len, 65536);
                    if (prc < 0) { printf("   parse error %d\n", prc); break; }
                    done = prc;
                }
            }
            t1 = t_ms();
            printf("   real page   %u bytes x%d: %.2f ms/parse -> %.1f KB/s, %.0f nodes/s\n",
                   g_big_len, reps, (t1 - t0) / reps,
                   (g_big_len / 1024.0) / ((t1 - t0) / 1000.0 / reps),
                   (double)dom.node_count / ((t1 - t0) / 1000.0 / reps));
        }
        make_synth();
        {
            int sreps = 20;
            t0 = t_ms();
            for (i = 0; i < sreps; i++) {
                int done = 0;
                zd_webdom_init(&dom);
                while (!done) {
                    int prc = zd_webdom_parse(&dom, g_synth, (uint32_t)strlen(g_synth), 65536);
                    if (prc < 0) break;
                    done = prc;
                }
            }
            t1 = t_ms();
            printf("   synthetic   %u bytes (3000 divs) x%d: %.2f ms/parse -> %.1f KB/s, %.0f nodes/s\n",
                   (unsigned)strlen(g_synth), sreps, (t1 - t0) / sreps,
                   (strlen(g_synth) / 1024.0) / ((t1 - t0) / 1000.0 / sreps),
                   (double)dom.node_count / ((t1 - t0) / 1000.0 / sreps));
        }
    }

    /* ---- 3. CSS + layout ---- */
    printf("\n-- 3. CSS + layout --\n");
    {
        static struct zd_webdom dom;
        static struct zd_weblayout lo;
        static struct zcss_sheet sheet;
        struct zd_weblayout_viewport vp;
        int reps = 20;
        make_synth();
        vp.width = 1024;
        vp.height = 768;
        vp.base_scale = 1;
        if (net_ok && g_big_len > 1000) {
            int done = 0;
            zd_webdom_init(&dom);
            while (!done) {
                int prc = zd_webdom_parse(&dom, g_big, g_big_len, 65536);
                if (prc < 0) break;
                done = prc;
            }
            memset(&sheet, 0, sizeof(sheet));
            t0 = t_ms();
            for (i = 0; i < reps; i++) {
                zd_weblayout_init(&lo);
                zd_weblayout_run_css(&lo, &dom, &vp, &sheet);
            }
            t1 = t_ms();
            printf("   real page   %d nodes x%d: %.2f ms/layout -> %.0f ops/s, height %d\n",
                   dom.node_count, reps, (t1 - t0) / reps,
                   (double)lo.op_count / ((t1 - t0) / 1000.0 / reps),
                   zd_weblayout_content_height(&lo));
        }
        {
            int done = 0;
            zd_webdom_init(&dom);
            while (!done) {
                int prc = zd_webdom_parse(&dom, g_synth, (uint32_t)strlen(g_synth), 65536);
                if (prc < 0) break;
                done = prc;
            }
        }
        memset(&sheet, 0, sizeof(sheet));
        t0 = t_ms();
        for (i = 0; i < reps; i++) {
            zd_weblayout_init(&lo);
            zd_weblayout_run_css(&lo, &dom, &vp, &sheet);
        }
        t1 = t_ms();
        printf("   synthetic   %d nodes x%d: %.2f ms/layout -> %.0f ops/s\n",
               dom.node_count, reps, (t1 - t0) / reps,
               (double)lo.op_count / ((t1 - t0) / 1000.0 / reps));
    }

    /* ---- 4. JS engine (zjs) ---- */
    printf("\n-- 4. JS engine (zjs: bytecode VM + baseline JIT) --\n");
    zjs_init(&g_js);
    {
        double v = 0;
        const char *js_num =
            "var s=0; for (var i=0;i<200000;i=i+1){s=s+i;} s";
        ms = js_bench(js_num, 3, &v);
        printf("   numeric loop 200k iters: %.1f ms/run -> %.0f iters/s (result %.0f %s)\n",
               ms / 3, 200000.0 / (ms / 1000.0 / 3), v,
               v == 19999900000.0 ? "CORRECT" : "WRONG");
    }
    {
        double v = 0;
        const char *js_str =
            "var t=''; for (var i=0;i<2000;i=i+1){t=t+'ab';} t.length";
        ms = js_bench(js_str, 3, &v);
        printf("   string concat 2000x2 chars: %.1f ms/run -> %.0f concat/s (len %.0f %s)\n",
               ms / 3, 2000.0 / (ms / 1000.0 / 3), v,
               v == 4000.0 ? "CORRECT" : "WRONG");
    }
    {
        double v = 0;
        const char *js_arr =
            "var a=[]; for (var i=0;i<2000;i=i+1){a.push(2000-i);} a.sort(); a[0]";
        ms = js_bench(js_arr, 3, &v);
        printf("   array push 2000 + sort: %.1f ms/run -> %.0f elems/s (first %.0f %s)\n",
               ms / 3, 2000.0 / (ms / 1000.0 / 3), v,
               v == 1.0 ? "CORRECT" : "WRONG");
    }

    /* ---- 5. PNG decode ---- */
    printf("\n-- 5. PNG decode (256x256 RGB real PNG, %u bytes) --\n", g_bench_png_len);
    {
        int32_t w = 0, h = 0;
        if (zimage_probe(g_bench_png, g_bench_png_len, &w, &h) == 0) {
            int reps = 10;
            t0 = t_ms();
            for (i = 0; i < reps; i++)
                zimage_decode(g_bench_png, g_bench_png_len, g_px);
            t1 = t_ms();
            printf("   decode %.2f ms (%dx%d) -> %.2f MP/s\n", (t1 - t0) / reps, w, h,
                   (w * (double)h / 1e6) / ((t1 - t0) / 1000.0 / reps));
            printf("   sanity: pixel(0,0)=%06x pixel(255,255)=%06x\n",
                   g_px[0], g_px[255 * 256 + 255]);
        } else {
            printf("   PNG probe FAILED\n");
        }
    }

    printf("\n== done. Compare honestly: ZeroBrowser X runs REAL Chromium 150 /\n");
    printf("   Firefox ESR 115 engines, so its numbers are those real engines'\n");
    printf("   numbers - run the shipped bench.html in both browsers on the\n");
    printf("   target machine for a direct A/B.\n");
    return 0;
}
