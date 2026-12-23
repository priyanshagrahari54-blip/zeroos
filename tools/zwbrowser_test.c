/* zwbrowser_test.c — Linux regression test for the REAL ZeroBrowser
 * source (tools/zwbrowser_win.c compiled with ZWB_TEST_SIM against the
 * Win32 stubs in tools/zwbtest/).  These checks pin the bugs users hit:
 *   A: page content must paint INSIDE the content rect, never over the
 *      tab strip / omnibox
 *   B: typing "github.com" must navigate (https:// auto-prepended)
 *   C: closing a tab must keep chrome tabs and page tabs in sync
 *   D: the first keystroke in the omnibox must REPLACE the URL
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define ZWB_TEST_SIM 1
#include "zwbrowser_win.c"

static int checks = 0, failures = 0;
#define CK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static uint32_t px_at(int x, int y) {
    if (x < 0 || y < 0 || x >= g_w || y >= g_h || !g_pixels)
        return 0;
    return g_pixels[(size_t)y * (size_t)g_w + (size_t)x];
}

int main(void) {
    char out[512];

    /* ---- B: URL normalization (what users type into the omnibox) ---- */
    CK(zwb_normalize_url("about:home", "github.com", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://github.com"));
    CK(zwb_normalize_url("about:home", "  www.google.com  ", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://www.google.com"));
    CK(zwb_normalize_url("about:home", "http://example.com/a?b=1", out, sizeof(out)) == 0);
    CK(!strcmp(out, "http://example.com/a?b=1"));
    CK(zwb_normalize_url("about:home", "https://example.com", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://example.com"));
    CK(zwb_normalize_url("about:home", "about:home", out, sizeof(out)) == 0);
    CK(!strcmp(out, "about:home"));
    CK(zwb_normalize_url("https://a.com/x/y", "/z", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://a.com/z"));
    CK(zwb_normalize_url("about:home", "hello world", out, sizeof(out)) == -1);
    CK(zwb_normalize_url("about:home", "", out, sizeof(out)) == -1);
    CK(zwb_normalize_url("about:home", "localhost:8080", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://localhost:8080"));
    /* non-addresses become a DuckDuckGo search, like Chrome */
    CK(zwb_search_url("hello world", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://duckduckgo.com/html/?q=hello+world"));
    CK(zwb_search_url("a&b", out, sizeof(out)) == 0);
    CK(!strcmp(out, "https://duckduckgo.com/html/?q=a%26b"));
    CK(zwb_search_url("", out, sizeof(out)) == -1);
    /* relative link resolution */
    zwb_resolve("https://a.com/x/y", "z", out, sizeof(out));
    CK(!strcmp(out, "https://a.com/x/z"));
    zwb_resolve("https://a.com/x/y", "/z", out, sizeof(out));
    CK(!strcmp(out, "https://a.com/z"));
    zwb_resolve("https://a.com/x/y", "//b.com/p", out, sizeof(out));
    CK(!strcmp(out, "https://b.com/p"));

    /* ---- boot the browser core (no window, no network) ---- */
    g_theme = zd_theme_make(ZD_THEME_LIGHT);
    g_wtheme.bg = 0x00ffffff; g_wtheme.fg = 0x001b1f24;
    g_wtheme.muted = 0x0057606a; g_wtheme.link = 0x000969da;
    g_wtheme.accent = 0x00cf222e; g_wtheme.border = 0x00d0d7de;
    g_wtheme.fill = 0x00f6f8fa;
    zwb_net_init(&g_net, zwb_ca_pool, zwb_ca_len);
    zd_webhttp_init(&g_http, zwb_http_connect, zwb_http_read, zwb_http_write,
                    zwb_http_close, zwb_http_resolve, &g_net);
    g_pixels = (uint32_t *)malloc((size_t)g_w * g_h * 4);
    zwb_resize(1024, 730);
    CK(g_ntabs == 0);
    zwb_new_tab("about:home");
    CK(g_ntabs == 1);
    CK(g_tabs[0].loaded == 1);
    CK(!strcmp(g_tabs[0].url, "about:home"));
    CK(g_chrome.ntabs == 1);
    CK(g_chrome.active == 0);
    CK(g_chrome.tabs[0].used == 1);

    /* ---- C: tab create/close keeps chrome and pages in sync ---- */
    zwb_new_tab("about:home");
    zwb_new_tab("about:home");
    CK(g_ntabs == 3);
    CK(g_chrome.ntabs == 3);
    snprintf(g_tabs[0].label, sizeof(g_tabs[0].label), "AAA");
    snprintf(g_tabs[1].label, sizeof(g_tabs[1].label), "BBB");
    snprintf(g_tabs[2].label, sizeof(g_tabs[2].label), "CCC");
    zwb_sync_chrome();
    CK(!strcmp(g_chrome.tabs[0].label, "AAA"));
    CK(!strcmp(g_chrome.tabs[1].label, "BBB"));
    CK(!strcmp(g_chrome.tabs[2].label, "CCC"));
    g_active = 1;
    zwb_close_tab(1); /* close middle: BBB gone, CCC must move to slot 1 */
    CK(g_ntabs == 2);
    CK(!strcmp(g_tabs[0].label, "AAA"));
    CK(!strcmp(g_tabs[1].label, "CCC"));
    CK(!strcmp(g_chrome.tabs[0].label, "AAA"));
    CK(!strcmp(g_chrome.tabs[1].label, "CCC"));
    CK(g_chrome.ntabs == 2);
    zwb_close_tab(0);
    CK(g_ntabs == 1);
    CK(!strcmp(g_tabs[0].label, "CCC"));
    CK(!strcmp(g_chrome.tabs[0].label, "CCC"));
    CK(g_active == 0);
    zwb_close_tab(0); /* closing the last tab opens a fresh home tab */
    CK(g_ntabs == 1);
    CK(!strcmp(g_tabs[0].url, "about:home"));

    /* ---- A: content paints inside the content rect ---- */
    zwb_paint_all();
    {
        struct zd_rect c = g_chrome.content;
        int x, y, blue_above = 0, blue_inside = 0, dark_inside = 0;
        for (y = 0; y < c.y && y < g_h; ++y)
            for (x = 0; x < g_w; ++x)
                if (px_at(x, y) == 0x000969da)
                    blue_above++;
        for (y = c.y; y < c.y + c.h && y < g_h; ++y)
            for (x = c.x; x < c.x + c.w && x < g_w; ++x) {
                uint32_t p = px_at(x, y);
                if (p == 0x000969da) blue_inside++;
                if (p == 0x001b1f24) dark_inside++;
            }
        printf("paint: content=(%d,%d,%d,%d) blue_above=%d blue_inside=%d dark_inside=%d\n",
               c.x, c.y, c.w, c.h, blue_above, blue_inside, dark_inside);
        CK(blue_above == 0);   /* bug A regression: no page pixels over chrome */
        CK(blue_inside > 100); /* home page links painted in content area */
        CK(dark_inside > 500); /* home page text painted in content area */
    }

    /* ---- D: first keystroke in a fresh omnibox replaces the URL ---- */
    zd_chrome_set_url(&g_chrome, "https://old.example/page");
    g_chrome.editing = 1;
    g_chrome.cursor = g_chrome.url_len;
    g_omnibox_fresh = 1;
    zwb_wndproc((HWND)(intptr_t)0x1234, WM_CHAR, 'g', 0);
    CK(!strcmp(g_chrome.url, "g")); /* replaced, not appended */
    zwb_wndproc((HWND)(intptr_t)0x1234, WM_CHAR, 'i', 0);
    CK(!strcmp(g_chrome.url, "gi")); /* then appends normally */
    g_chrome.editing = 0;
    g_omnibox_fresh = 0;

    /* ---- history: navigate home -> back/forward stacks ---- */
    CK(g_tabs[0].back_n >= 0);
    zwb_new_tab("about:home");
    CK(g_ntabs == 2);
    CK(g_tabs[1].loaded == 1);

    printf("zwbrowser: checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
