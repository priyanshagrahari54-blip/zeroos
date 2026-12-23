/* zwbrowser_win.c — ZeroBrowser: Win32 GUI shell over the ZeroOS web
 * stack (zd_webdom -> zd_weblayout -> zd_weblayout_paint).  Renders real
 * websites in a plain window: scroll, link click opens the URL, drag of
 * .html via command line.  No external dependencies beyond user32/gdi32/
 * shell32.  Built for the Lenovo G560 class: fixed pools, no allocation
 * during parse/layout/paint.
 *
 * Usage: ZeroBrowser.exe [page.html]
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zeroos/desktop/webdom.h"
#include "zeroos/desktop/weblayout.h"
#include "zeroos/desktop/compositor.h"
#include "zeroos/desktop/draw.h"
#include "zwbrowser_embed.h" /* generated: zwb_embedded_html[], zwb_embedded_len */

static struct zd_webdom g_dom;
static struct zd_weblayout g_lo;
static struct zd_weblayout_theme g_theme;
static uint32_t *g_pixels;
static int g_bw = 1024, g_bh = 720;
static int32_t g_scroll;
static char g_title[512] = "ZeroBrowser";
static char g_source[260] = "embedded: github.com/zeroos snapshot";

static void zwb_layout(void) {
    struct zd_weblayout_viewport vp;
    vp.width = g_bw;
    vp.height = g_bh;
    vp.base_scale = 2;
    zd_weblayout_init(&g_lo);
    zd_weblayout_run(&g_lo, &g_dom, &vp);
    if (g_scroll > zd_weblayout_content_height(&g_lo) - g_bh)
        g_scroll = zd_weblayout_content_height(&g_lo) - g_bh;
    if (g_scroll < 0) g_scroll = 0;
}

static void zwb_paint(void) {
    struct zd_bitmap bm;
    bm.pixels = g_pixels;
    bm.width = g_bw;
    bm.height = g_bh;
    bm.stride_px = g_bw;
    zd_draw_clear(&bm, g_theme.bg);
    zd_weblayout_paint(&g_lo, &bm, g_scroll, &g_theme);
}

static void zwb_load(const char *html, uint32_t len) {
    int done = 0, rc;
    zd_webdom_init(&g_dom);
    while (!done) {
        rc = zd_webdom_parse(&g_dom, html, len, 65536);
        if (rc < 0) break;
        done = rc;
    }
    zwb_layout();
    zwb_paint();
}

static void zwb_scroll(HWND hwnd, int dy) {
    int32_t ch = zd_weblayout_content_height(&g_lo);
    g_scroll += dy;
    if (g_scroll > ch - g_bh) g_scroll = ch - g_bh;
    if (g_scroll < 0) g_scroll = 0;
    InvalidateRect(hwnd, NULL, FALSE);
}

static LRESULT CALLBACK zwb_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        BITMAPINFO bi;
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = g_bw;
        bi.bmiHeader.biHeight = -g_bh; /* top-down */
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(dc, 0, 0, g_bw, g_bh, 0, 0, g_bw, g_bh, g_pixels,
                      &bi, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL:
        zwb_scroll(hwnd, -(int)(short)HIWORD(wp) / 2);
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_UP: zwb_scroll(hwnd, -48); break;
        case VK_DOWN: zwb_scroll(hwnd, 48); break;
        case VK_PRIOR: zwb_scroll(hwnd, -(g_bh - 48)); break;
        case VK_NEXT: zwb_scroll(hwnd, g_bh - 48); break;
        case VK_HOME: zwb_scroll(hwnd, -1000000); break;
        case VK_END: zwb_scroll(hwnd, 1000000); break;
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
        int32_t node = zd_weblayout_hit_test(&g_lo, x, y, g_scroll);
        if (node >= 0) {
            const char *v = NULL;
            if (zd_webdom_attr_get(&g_dom, (uint16_t)node, "href", &v) == 0 &&
                v && v[0]) {
                snprintf(g_title, sizeof(g_title),
                         "ZeroBrowser — %s | link: %s", g_source, v);
                SetWindowTextA(hwnd, g_title);
                if (!strncmp(v, "http://", 7) || !strncmp(v, "https://", 8))
                    ShellExecuteA(hwnd, "open", v, NULL, NULL, SW_SHOWNORMAL);
            }
        }
        return 0;
    }
    case WM_SIZE: {
        int w = LOWORD(lp), h = HIWORD(lp);
        if (w > 32 && h > 32 && (w != g_bw || h != g_bh)) {
            if (w > 2560) w = 2560;
            if (h > 1600) h = 1600;
            g_bw = w; g_bh = h;
            free(g_pixels);
            g_pixels = (uint32_t *)malloc((size_t)g_bw * g_bh * 4);
            zwb_layout();
            zwb_paint();
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmdline, int show) {
    WNDCLASSA wc;
    HWND hwnd;
    MSG msg;
    static char *html = NULL;
    static uint32_t html_len = 0;
    (void)hp;

    /* load source: command-line .html file, else the embedded real page */
    if (cmdline && cmdline[0]) {
        const char *path = cmdline;
        FILE *f;
        if (path[0] == '"') {
            static char tmp[260];
            snprintf(tmp, sizeof(tmp), "%s", path + 1);
            tmp[strcspn(tmp, "\"")] = 0;
            path = tmp;
        }
        f = fopen(path, "rb");
        if (f) {
            long n;
            fseek(f, 0, SEEK_END);
            n = ftell(f);
            fseek(f, 0, SEEK_SET);
            html = (char *)malloc((size_t)n + 1);
            html_len = (uint32_t)fread(html, 1, (size_t)n, f);
            html[html_len] = 0;
            fclose(f);
            snprintf(g_source, sizeof(g_source), "%s", path);
        }
    }
    if (!html) {
        html = (char *)zwb_embedded_html;
        html_len = zwb_embedded_len;
    }

    g_theme.bg = 0x00ffffff;
    g_theme.fg = 0x001b1f24;
    g_theme.muted = 0x0057606a;
    g_theme.link = 0x000969da;
    g_theme.accent = 0x00cf222e;
    g_theme.border = 0x00d0d7de;
    g_theme.fill = 0x00f6f8fa;

    g_pixels = (uint32_t *)malloc((size_t)g_bw * g_bh * 4);
    zwb_load(html, html_len);

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = zwb_wndproc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "ZeroBrowserWnd";
    RegisterClassA(&wc);

    snprintf(g_title, sizeof(g_title),
             "ZeroBrowser — %s | %u nodes, %u ops, %dpx | wheel=scroll "
             "click=link", g_source, g_dom.node_count, g_lo.op_count,
             zd_weblayout_content_height(&g_lo));
    hwnd = CreateWindowA("ZeroBrowserWnd", g_title,
                         WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         CW_USEDEFAULT, CW_USEDEFAULT, 1064, 780,
                         NULL, NULL, hi, NULL);
    (void)show;
    while (GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return (int)msg.wParam;
}
