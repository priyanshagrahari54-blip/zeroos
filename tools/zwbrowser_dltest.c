/* zwbrowser_dltest.c — LIVE end-to-end test of the ZeroBrowser download
 * manager against the real internet (sandbox: github.com is allowlisted).
 * Exercises the exact shipped code path (zwb_do_download -> zwb_sync_fetch
 * -> zd_webhttp -> ztls13 -> POSIX sockets), including filename
 * sanitisation, collision handling and truncation detection.
 *
 * build (same source list as zwbrowser_test.c) and run:
 *   ./zwb_dltest [url] [extraCA.der]
 */
#define ZWB_TEST_SIM
#include "zwbrowser_win.c"
#include "zwbrowser_ca.h"

static void slurp_check(const char *path, int expect_min) {
    FILE *f = fopen(path, "rb");
    static char buf[65536];
    size_t n;
    if (!f) { printf("  file %s: MISSING\n", path); return; }
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    printf("  file %s: %u bytes %s\n", path, (unsigned)n,
           (int)n >= expect_min ? "OK" : "TOO SMALL");
}

int main(int argc, char **argv) {
    const char *url = "https://github.com/robots.txt";
    int i, ai;
    const char *der = 0;
    for (ai = 1; ai < argc; ++ai) {
        size_t l = strlen(argv[ai]);
        if (l > 4 && !strcmp(argv[ai] + l - 4, ".der"))
            der = argv[ai];
        else
            url = argv[ai];
    }

    g_sim_realtime = 1; /* live network: real clock for deadlines */
    g_theme = zd_theme_make(ZD_THEME_LIGHT);
    zwb_net_init(&g_net, zwb_ca_pool, zwb_ca_len);
    if (der) {
        static uint8_t ca[65536];
        FILE *f = fopen(der, "rb");
        if (f) {
            size_t n = fread(ca, 1, sizeof(ca), f);
            fclose(f);
            zwb_net_init(&g_net, ca, (uint32_t)n);
            printf("using extra CA %s (%u bytes)\n", der, (unsigned)n);
        }
    }
    zd_webhttp_init(&g_http, zwb_http_connect, zwb_http_read, zwb_http_write,
                    zwb_http_close, zwb_http_resolve, &g_net);
    zd_webhttp_set_connect_ex(&g_http, zwb_http_connect_ex);
    zd_cookiejar_init(&g_cookies, 0);
    zd_webhttp_set_cookie_jar(&g_http, &g_cookies);

    printf("== live download: %s\n", url);
    i = zwb_do_download(url);
    printf("  zwb_do_download rc=%d\n", i);
    if (g_dl_n > 0) {
        printf("  record: url=%s\n  path=%s\n  size=%d done=%d note=%s\n",
               g_dl[g_dl_n - 1].url, g_dl[g_dl_n - 1].path,
               g_dl[g_dl_n - 1].size, g_dl[g_dl_n - 1].done,
               g_dl[g_dl_n - 1].note);
        if (g_dl[g_dl_n - 1].done)
            slurp_check(g_dl[g_dl_n - 1].path, 10);
    }

    /* filename sanitisation (pure function, no network) */
    {
        char out[64];
        int ok;
        ok = zwb_sanitize_fname("../../evil.exe", out, sizeof(out));
        printf("sanitize('../../evil.exe') -> '%s' (%d)\n", out, ok);
        ok = zwb_sanitize_fname("C:\\x\\y:*.txt", out, sizeof(out));
        printf("sanitize('C:\\\\x\\\\y:*.txt') -> '%s' (%d)\n", out, ok);
        ok = zwb_sanitize_fname("CON.txt", out, sizeof(out));
        printf("sanitize('CON.txt') -> '%s' (%d, expect 0)\n", out, ok);
        ok = zwb_sanitize_fname(".hidden", out, sizeof(out));
        printf("sanitize('.hidden') -> '%s' (%d, expect 1, dot stripped)\n", out, ok);
        ok = zwb_sanitize_fname("report 2024.pdf", out, sizeof(out));
        printf("sanitize('report 2024.pdf') -> '%s' (%d)\n", out, ok);
    }

    /* bad URLs must fail cleanly, never crash */
    i = zwb_do_download("https://nonexistent.invalid/x.zip");
    printf("bad host: rc=%d note='%s' (expect <0)\n", i, g_dl[g_dl_n - 1].note);
    i = zwb_do_download("ftp://example.com/x.zip");
    printf("bad scheme: rc=%d note='%s' (expect <0)\n", i, g_dl[g_dl_n - 1].note);

    printf("== downloads page renders: %s\n",
           strstr(zwb_downloads_html(), "Downloads") ? "OK" : "FAIL");
    return 0;
}
