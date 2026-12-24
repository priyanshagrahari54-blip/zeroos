/* zwbrowser_win.c — ZeroBrowser: a full Win32 web browser built on the
 * ZeroOS engine stack.  Tabs, address bar (Chrome-style: bare domains,
 * DuckDuckGo search, select-all first keystroke, paste), back/forward/
 * reload history, bookmarks, zoom, live HTTP/1.1 + TLS 1.3 (in-tree
 * ztls13, real CA roots) fetch, real HTML -> DOM -> layout -> paint
 * rendering, AND REAL JAVASCRIPT via the in-tree zjs engine with a DOM
 * bridge (document.getElementById/textContent/innerHTML, querySelector,
 * document.title/write, console.log, alert, location.href, onclick,
 * setTimeout, window.onload).  No external dependencies beyond
 * user32/gdi32/ws2_32.
 *
 * The core (URL handling, tabs, history, painting, JS wiring) is plain
 * C and is exercised by tools/zwbrowser_test.c on Linux against a Win32
 * stub, so the exact shipped code paths are regression-tested before
 * release.
 *
 * Build: tools/build_win32.sh   Run: ZeroBrowser.exe [page.html]
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zwbrowser_net.h"
#include "zeroos/desktop/webcookie.h"
#include "zeroos/desktop/zcss.h"
#include "zeroos/desktop/zcanvas.h"
#include "zeroos/desktop/zimgstore.h"
#include "zeroos/desktop/zgif.h"
#include "zeroos/desktop/zfmp4.h"
#include "zeroos/desktop/zimage.h"
#include "zwbwidevine.h"
#include "zwbvideo.h"
#include "zwjs_bridge.h"
#include "zeroos/desktop/webdom.h"
#include "zeroos/desktop/weblayout.h"
#include "zeroos/desktop/webhttp.h"
#include "zeroos/desktop/url.h"
#include "zeroos/desktop/zchrome.h"
#include "zeroos/desktop/draw.h"
#include "zeroos/desktop/compositor.h"
#include "zeroos/desktop/theme.h"
#include "zwbrowser_ca.h" /* generated: real CA roots (certifi) */

#define ZWB_TABS 8
#define ZWB_HIST 12
#define ZWB_BODY (1 << 19)
#define ZWB_STATUS_H 22
#define ZWB_BTN_W 30

struct zwb_tab {
    int used;
    char url[1024];
    char label[64];
    char back[ZWB_HIST][1024];
    int back_n;
    char fwd[ZWB_HIST][1024];
    int fwd_n;
    int32_t scroll;
    struct zd_webdom dom;
    struct zd_weblayout lo;
    int loaded; /* 0 empty, 1 ok, 2 error page */
};

static struct zwb_tab g_tabs[ZWB_TABS];
static int g_ntabs;
static int g_active;
static struct zd_chrome g_chrome;
static struct zd_theme g_theme;
static struct zd_weblayout_theme g_wtheme;
static struct zd_webhttp g_http;
static struct zd_cookiejar g_cookies; /* RFC 6265 jar (persistent per run) */
static struct zwb_net g_net;
static struct zd_bitmap g_bm;
static uint32_t *g_pixels;
static int g_w = 1024, g_h = 720;
static struct zd_rect g_btn_back, g_btn_fwd, g_btn_reload;
static uint8_t g_body[ZWB_BODY];
static char g_err_html[8192];
static char g_status[300] = "Ready";
static char g_hover_url[300];
static HWND g_hwnd;
static int g_selall;     /* address bar text is selected */
static int g_zoom = 2;   /* layout font scale, 1..4 */
static int g_loading;
static char g_title[600] = "ZeroBrowser";

static const char g_games_html[] =
    "<html><head><style>"
    "body { background-color: #0d1117; color: #e6edf3; }"
    "h1 { color: #58d6ff; }"
    "h2 { color: #ffd166; }"
    ".note { color: #8b98a9; }"
    "a { color: #58d6ff; }"
    "</style></head><body>"
    "<h1>ZeroBrowser Games</h1>"
    "<p class='note'>Real canvas2D and WebGL-style 3D rendered on the CPU - "
    "no GPU, no tricks. Type about:games to come back here.</p>"
    "<h2>Pong (keyboard: W / S or arrow keys)</h2>"
    "<canvas id='game' width='300' height='160'></canvas>"
    "<p class='note' id='score'>Score: 0</p>"
    "<h2>Spinning 3D cube (webgl context: matrices + z-buffer)</h2>"
    "<canvas id='gl' width='300' height='220'></canvas>"
    "<h2>web3 crypto demo</h2>"
    "<p class='note' id='hash'>hashing...</p>"
    "<script>"
    "var cv = document.getElementById('game');"
    "var ctx = cv.getContext('2d');"
    "var py = 60, bx = 150, by = 40, vx = 2, vy = 1, sc = 0;"
    "window.onkeydown = function(e){"
    "  if (e.keyCode == 87 || e.keyCode == 38){ py = py - 12; }"
    "  if (e.keyCode == 83 || e.keyCode == 40){ py = py + 12; }"
    "  if (py < 0){ py = 0; }"
    "  if (py > 120){ py = 120; }"
    "};"
    "function pong_draw(){"
    "  ctx.fillStyle = '#0b3d2e';"
    "  ctx.fillRect(0, 0, 300, 160);"
    "  ctx.fillStyle = '#ffffff';"
    "  ctx.fillRect(8, py, 6, 36);"
    "  ctx.fillRect(bx, by, 5, 5);"
    "  ctx.fillStyle = '#ffd166';"
    "  ctx.fillText('pong  ' + sc, 120, 6);"
    "}"
    "function pong_tick(){"
    "  bx = bx + vx; by = by + vy;"
    "  if (by < 2){ vy = -vy; }"
    "  if (by > 152){ vy = -vy; }"
    "  if (bx > 292){ vx = -vx; }"
    "  if (bx < 18){"
    "    if (by > py - 4 && by < py + 40){ vx = -vx; sc = sc + 1; }"
    "    else { bx = 150; by = 40; sc = 0; }"
    "  }"
    "  document.getElementById('score').textContent = 'Score: ' + sc;"
    "  pong_draw();"
    "  setTimeout(pong_tick, 33);"
    "}"
    "pong_draw();"
    "setTimeout(pong_tick, 33);"
    "var cvg = document.getElementById('gl');"
    "var gl = cvg.getContext('webgl');"
    "var ax = 0.4, ay = 0.3;"
    "var f = 1.9, near = 0.1, far = 30.0;"
    "var proj = [f,0,0,0, 0,f,0,0, 0,0,(far+near)/(near-far),-1, 0,0,2*far*near/(near-far),0];"
    "var view = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,-5,1];"
    "function mmul(a, b){"
    "  var r = [0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0];"
    "  var i, k, s;"
    "  for (i = 0; i < 4; i = i + 1){"
    "    for (k = 0; k < 4; k = k + 1){"
    "      s = a[k] * b[i*4] + a[4+k] * b[i*4+1] + a[8+k] * b[i*4+2] + a[12+k] * b[i*4+3];"
    "      r[i*4+k] = s;"
    "    }"
    "  }"
    "  return r;"
    "}"
    "function rotX(a){ var c = Math.cos(a), s = Math.sin(a);"
    "  return [1,0,0,0, 0,c,s,0, 0,-s,c,0, 0,0,0,1]; }"
    "function rotY(a){ var c = Math.cos(a), s = Math.sin(a);"
    "  return [c,0,-s,0, 0,1,0,0, s,0,c,0, 0,0,0,1]; }"
    "var P = ["
    "  -1,-1,-1,  1,-1,-1,  1,1,-1,   -1,-1,-1,  1,1,-1,  -1,1,-1,"
    "  -1,-1,1,   1,1,1,    1,-1,1,   -1,-1,1,  -1,1,1,   1,1,1,"
    "  -1,-1,-1, -1,1,-1,  -1,1,1,   -1,-1,-1, -1,1,1,  -1,-1,1,"
    "  1,-1,-1,   1,1,1,    1,1,-1,    1,-1,-1,  1,-1,1,   1,1,1,"
    "  -1,1,-1,   1,1,-1,   1,1,1,    -1,1,-1,   1,1,1,  -1,1,1,"
    "  -1,-1,-1,  1,-1,1,   1,-1,-1,  -1,-1,-1, -1,-1,1,  1,-1,1"
    "];"
    "var C = [];"
    "var fi = 0, ci;"
    "while (fi < 6){"
    "  ci = 0;"
    "  while (ci < 6){"
    "    if (fi == 0){ C.push(1); C.push(0.3); C.push(0.3); }"
    "    if (fi == 1){ C.push(0.3); C.push(1); C.push(0.4); }"
    "    if (fi == 2){ C.push(0.4); C.push(0.6); C.push(1); }"
    "    if (fi == 3){ C.push(1); C.push(0.85); C.push(0.3); }"
    "    if (fi == 4){ C.push(0.9); C.push(0.4); C.push(1); }"
    "    if (fi == 5){ C.push(0.3); C.push(1); C.push(1); }"
    "    ci = ci + 1;"
    "  }"
    "  fi = fi + 1;"
    "}"
    "function cube_frame(){"
    "  ay = ay + 0.03; ax = ax + 0.017;"
    "  var m = mmul(rotY(ay), rotX(ax));"
    "  gl.clearColor(0.05, 0.07, 0.12);"
    "  gl.clear();"
    "  gl.uniformMatrix(0, m);"
    "  gl.uniformMatrix(1, view);"
    "  gl.uniformMatrix(2, proj);"
    "  gl.drawArrays(P, C);"
    "  setTimeout(cube_frame, 40);"
    "}"
    "cube_frame();"
    "var h = web3.sha3('ZeroBrowser');"
    "document.getElementById('hash').textContent = 'web3.sha3(\"ZeroBrowser\") = ' + h;"
    "</script>"
    "</body></html>";

static const char g_home_html[] =
    "<html><body>"
    "<h1>ZeroBrowser</h1>"
    "<p>Type a web address in the bar above and press Enter - or type "
    "anything else to search the web (DuckDuckGo).</p>"
    "<h2>Play:</h2><ul>"
    "<li><a href=\"about:games\">about:games</a> - Pong + real 3D cube "
    "(canvas2D + WebGL-style, runs on the CPU)</li>"
    "</ul>"
    "<h2>Browser:</h2><ul>"
    "<li><a href=\"about:settings\">about:settings</a> - zoom, clear "
    "cookies/history/storage</li>"
    "<li><a href=\"about:history\">about:history</a> - pages you visited</li>"
    "<li><a href=\"about:downloads\">about:downloads</a> - saved files</li>"
    "<li><a href=\"about:bookmarks\">about:bookmarks</a></li>"
    "</ul>"
    "<h2>Open a real website:</h2><ul>"
    "<li><a href=\"https://github.com/priyanshagrahari54-blip/zeroos\">ZeroOS "
    "on GitHub</a> (live page)</li>"
    "<li><a href=\"https://github.com\">github.com</a></li>"
    "<li><a href=\"https://en.wikipedia.org\">en.wikipedia.org</a></li>"
    "<li><a href=\"https://pypi.org\">pypi.org</a></li>"
    "<li><a href=\"https://registry.npmjs.org\">registry.npmjs.org</a></li>"
    "</ul>"
    "<h2>Controls:</h2>"
    "<p>Keys: Ctrl+L address/search, Ctrl+T/W tabs, Ctrl+D bookmark, "
    "Ctrl+B bookmarks, Ctrl +/- zoom, Ctrl+V paste. Enter = go, "
    "Ctrl+Tab = next tab, Alt+Left/Right = back/forward, F5 = reload, "
    "wheel or PgUp/PgDn/Home/End = scroll, middle-click a link = open "
    "in new tab, middle-click a tab = close it.</p>"
    "<h2>Status of this build:</h2>"
    "<p>HTTP/1.1 + TLS 1.3 with real CA roots. HTML rendering, links, "
    "tabs, history, bookmarks and zoom. JavaScript is ON: pages run on "
    "the built-in zjs engine (document.getElementById, textContent, "
    "innerHTML, querySelector, document.title, document.write, "
    "console.log, alert, location.href, onclick, setTimeout, "
    "window.onload). Not yet: addEventListener, fetch/XHR, cookies, "
    "external (src=) scripts. Sites using RSA-PSS or P-384 certificates "
    "may refuse the handshake; very large pages may render partially "
    "(fixed memory pools by design).</p>"
    "</body></html>";

static uint64_t now_ms(void) {
#ifdef ZWB_TEST_SIM
    static uint64_t t = 1000;
    return t += 50;
#else
    return GetTickCount64();
#endif
}

static void zwb_paint_all(void);
static void zwb_fix_chrome(void);
static void zwb_navigate(int idx, const char *url, int push_history);
static void zwb_layout_content(struct zwb_tab *t);
static int zwb_sync_fetch(const char *abs_url, char *out, uint32_t cap);

static void pump_ui(void) {
#ifdef ZWB_TEST_SIM
    return;
#else
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage(0);
            return;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
#endif
}

static void zwb_invalidate(void) {
#ifdef ZWB_TEST_SIM
    return;
#else
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
#endif
}

static void zwb_status(const char *s) {
    snprintf(g_status, sizeof(g_status), "%s", s);
    zwb_invalidate();
}

/* ---- URL helpers (pure; regression-tested) -------------------------- */

static int zwb_is_abs(const char *u) {
    return !strncmp(u, "http://", 7) || !strncmp(u, "https://", 8) ||
           !strncmp(u, "about:", 6) || !strncmp(u, "file://", 7);
}

/* Chrome-style input handling: "github.com" -> "https://github.com".
 * Returns 0 when `out` is a navigable absolute URL, -1 when the input is
 * not an address at all. */
static int zwb_normalize_url(const char *base, const char *in, char *out,
                             size_t cap) {
    char tmp[1024];
    size_t i = 0, n;
    const char *s = in;
    if (!in || !out || cap < 16)
        return -1;
    while (*s == ' ' || *s == '\t')
        s++;
    n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
        n--;
    if (n == 0 || n >= sizeof(tmp))
        return -1;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    if (zwb_is_abs(tmp)) {
        snprintf(out, cap, "%s", tmp);
        return 0;
    }
    if (strstr(tmp, "://")) { /* some other scheme (ftp:, mailto:) */
        return -1;
    }
    if (tmp[0] == '/' && base && !strncmp(base, "http", 4)) {
        /* root-relative against base */
        const char *p = strstr(base, "://");
        if (p) {
            const char *slash = strchr(p + 3, '/');
            size_t ol = slash ? (size_t)(slash - base) : strlen(base);
            if (ol + n + 1 < cap) {
                memcpy(out, base, ol);
                memcpy(out + ol, tmp, n);
                out[ol + n] = 0;
                return 0;
            }
        }
        return -1;
    }
    for (i = 0; tmp[i]; ++i)
        if (tmp[i] == ' ' || tmp[i] == '\t')
            return -1; /* spaces: not an address */
    /* bare host / path: prepend https:// like Chrome */
    if (strchr(tmp, '.') || !strncmp(tmp, "localhost", 9)) {
        snprintf(out, cap, "https://%s", tmp);
        return 0;
    }
    return -1;
}

/* not-an-address input -> DuckDuckGo search (like Chrome's omnibox).
 * Returns 0 when out filled with a search URL. */
static int zwb_search_url(const char *in, char *out, size_t cap) {
    static const char prefix[] = "https://duckduckgo.com/html/?q=";
    size_t o = sizeof(prefix) - 1, i;
    if (!in || !in[0] || cap < sizeof(prefix) + 8)
        return -1;
    memcpy(out, prefix, sizeof(prefix) - 1);
    for (i = 0; in[i] && o + 4 < cap; ++i) {
        char ch = in[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.')
            out[o++] = ch;
        else if (ch == ' ')
            out[o++] = '+';
        else {
            static const char hex[] = "0123456789ABCDEF";
            out[o++] = '%';
            out[o++] = hex[(unsigned char)ch >> 4];
            out[o++] = hex[(unsigned char)ch & 15];
        }
    }
    out[o] = 0;
    return 0;
}

/* "google.com" -> https://google.com, "two words" -> web search (lite
 * DuckDuckGo works without JavaScript).  Used for omnibox input. */
static void zwb_omnibox_url(const char *in, char *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o;
    while (*in == ' ')
        in++;
    if (!in[0]) {
        out[0] = 0;
        return;
    }
    if (zwb_is_abs(in)) {
        snprintf(out, cap, "%s", in);
        return;
    }
    if (!strchr(in, ' ') && (strchr(in, '.') || !strncmp(in, "localhost", 9))) {
        snprintf(out, cap, "https://%s", in);
        return;
    }
    snprintf(out, cap, "https://lite.duckduckgo.com/lite/?q=");
    o = strlen(out);
    for (; *in && o + 4 < cap; ++in) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')
            out[o++] = (char)c;
        else if (c == ' ')
            out[o++] = '+';
        else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = 0;
}

/* resolve `rel` against `base` into out (absolute URL). */
static void zwb_resolve(const char *base, const char *rel, char *out,
                        size_t cap) {
    if (zwb_is_abs(rel)) {
        snprintf(out, cap, "%s", rel);
        return;
    }
    if (!base || !base[0] || !strncmp(base, "about:", 6)) {
        snprintf(out, cap, "%s", rel);
        return;
    }
    {
        const char *p = strstr(base, "://");
        char origin[300];
        const char *slash;
        if (!p) {
            snprintf(out, cap, "%s", rel);
            return;
        }
        p += 3;
        slash = strchr(p, '/');
        if (slash) {
            size_t n = (size_t)(slash - base);
            if (n >= sizeof(origin))
                n = sizeof(origin) - 1;
            memcpy(origin, base, n);
            origin[n] = 0;
        } else {
            snprintf(origin, sizeof(origin), "%s", base);
        }
        if (rel[0] == '/' && rel[1] == '/') { /* //host/path */
            snprintf(out, cap, "%s:%s",
                     !strncmp(base, "https", 5) ? "https" : "http", rel);
            return;
        }
        if (rel[0] == '/') { /* /root-relative */
            snprintf(out, cap, "%s%s", origin, rel);
            return;
        }
        /* path-relative: strip after last slash in base path */
        {
            char dir[1024];
            size_t n;
            const char *last;
            snprintf(dir, sizeof(dir), "%s%s", origin, slash ? slash : "/");
            last = strrchr(dir, '/');
            n = last ? (size_t)(last - dir + 1) : 0;
            if (n >= sizeof(dir))
                n = sizeof(dir) - 1;
            dir[n] = 0;
            snprintf(out, cap, "%s%s", dir, rel);
        }
    }
}

static void zwb_host_of(const char *url, char *out, size_t cap) {
    const char *p = strstr(url, "://");
    size_t i = 0;
    out[0] = 0;
    if (!p) {
        snprintf(out, cap, "%s", url);
        return;
    }
    p += 3;
    while (p[i] && p[i] != '/' && p[i] != '?' && p[i] != '#' && i + 1 < cap) {
        out[i] = p[i];
        ++i;
    }
    out[i] = 0;
}

/* ---- bookmarks ------------------------------------------------------- */

static void zwb_bookmark_path(char *out, size_t cap) {
    char base[MAX_PATH];
#ifdef ZWB_TEST_SIM
    snprintf(out, cap, "./ZeroBrowser_bookmarks.txt");
#else
    DWORD n = GetEnvironmentVariableA("APPDATA", base, sizeof(base));
    snprintf(out, cap, "%s\\ZeroBrowser_bookmarks.txt",
             n && n < sizeof(base) ? base : ".");
#endif
}

static void zwb_bookmark_add(const char *url) {
    char path[MAX_PATH];
    FILE *f;
    if (strncmp(url, "http", 4) || strchr(url, '<') || strchr(url, '"') ||
        strchr(url, ' '))
        return;
    zwb_bookmark_path(path, sizeof(path));
    f = fopen(path, "ab");
    if (!f) {
        zwb_status("Bookmark could not be saved");
        return;
    }
    fputs(url, f);
    fputs("\n", f);
    fclose(f);
    zwb_status("Bookmarked (Ctrl+B to see all)");
}

static const char *zwb_bookmarks_html(void) {
    static char html[8192], raw[4096];
    char path[MAX_PATH], *line = raw, *end;
    size_t n = 0, o;
    FILE *f;
    zwb_bookmark_path(path, sizeof(path));
    f = fopen(path, "rb");
    if (f) {
        n = fread(raw, 1, sizeof(raw) - 1, f);
        fclose(f);
    }
    raw[n] = 0;
    snprintf(html, sizeof(html),
             "<html><body><h1>Bookmarks</h1><p>Press Ctrl+D on a page "
             "to add one.</p><ul>");
    while ((end = strchr(line, '\n')) != NULL) {
        *end = 0;
        if (line[0]) {
            o = strlen(html);
            if (o + 2 * strlen(line) + 64 >= sizeof(html))
                break;
            snprintf(html + o, sizeof(html) - o,
                     "<li><a href=\"%s\">%s</a></li>", line, line);
        }
        line = end + 1;
    }
    o = strlen(html);
    snprintf(html + o, sizeof(html) - o, "</ul></body></html>");
    return html;
}

/* ---- tab model: g_tabs is COMPACT and chrome mirrors it 1:1 -------- */

static void zwb_sync_chrome(void) {
    uint32_t i;
    /* rebuild the chrome tab array exactly from g_tabs (no holes, no
     * index drift after closing tabs) */
    for (i = 0; i < ZWB_TABS; ++i) {
        if ((int)i < g_ntabs) {
            memset(&g_chrome.tabs[i], 0, sizeof(g_chrome.tabs[i]));
            snprintf(g_chrome.tabs[i].label, ZCHROME_LABEL, "%s",
                     g_tabs[i].label[0] ? g_tabs[i].label : "tab");
            g_chrome.tabs[i].used = 1;
        } else {
            memset(&g_chrome.tabs[i], 0, sizeof(g_chrome.tabs[i]));
        }
    }
    g_chrome.ntabs = (uint32_t)g_ntabs;
    g_chrome.active = (uint32_t)g_active;
}

/* ---- JavaScript (in-tree zjs engine + DOM bridge) ------------------- */

static void zwb_js_status_cb(const char *msg, void *ud) {
    (void)ud;
    zwb_status(msg);
}

static uint64_t zwb_js_now_cb(void *ud) {
    (void)ud;
    return now_ms();
}

/* ---- localStorage: per-host key/value store, persisted to disk ------ */

#define ZWB_LS_MAX 96
#define ZWB_LS_VAL 384
struct zwb_ls_entry {
    char host[96];
    char key[96];
    char val[ZWB_LS_VAL];
    uint8_t used;
};
static struct zwb_ls_entry g_ls[ZWB_LS_MAX];
static int g_ls_loaded = 0;

static const char *zwb_ls_path(void) {
#ifdef ZWB_TEST_SIM
    return "/tmp/zwb_storage.txt";
#else
    static char p[320];
    char base[256];
    if (GetEnvironmentVariableA("APPDATA", base, sizeof(base))) {
        snprintf(p, sizeof(p), "%s\\ZeroBrowser", base);
        CreateDirectoryA(p, 0);
        snprintf(p, sizeof(p), "%s\\ZeroBrowser\\zstorage.txt", base);
    } else {
        snprintf(p, sizeof(p), "zstorage.txt");
    }
    return p;
#endif
}

static void zwb_ls_load(void) {
    FILE *f;
    static char buf[65536];
    size_t n, pos = 0;
    if (g_ls_loaded)
        return;
    g_ls_loaded = 1;
    f = fopen(zwb_ls_path(), "rb");
    if (!f)
        return;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    /* format per line: host\tkey\tvalue */
    while (pos < n) {
        char *line = buf + pos, *k, *v, *nl;
        int slot = -1, i;
        size_t linelen;
        nl = strchr(line, '\n');
        if (nl) {
            *nl = 0;
            linelen = (size_t)(nl - line) + 1;
        } else {
            linelen = strlen(line);
        }
        pos += linelen;
        for (i = 0; i < ZWB_LS_MAX; ++i)
            if (!g_ls[i].used) {
                slot = i;
                break;
            }
        if (slot < 0)
            break;
        k = strchr(line, '\t');
        if (!k)
            continue;
        *k++ = 0;
        v = strchr(k, '\t');
        if (!v)
            continue;
        *v++ = 0;
        snprintf(g_ls[slot].host, sizeof(g_ls[slot].host), "%s", line);
        snprintf(g_ls[slot].key, sizeof(g_ls[slot].key), "%s", k);
        snprintf(g_ls[slot].val, sizeof(g_ls[slot].val), "%s", v);
        g_ls[slot].used = 1;
    }
}

static void zwb_ls_save(void) {
    FILE *f = fopen(zwb_ls_path(), "w");
    int i;
    if (!f)
        return;
    for (i = 0; i < ZWB_LS_MAX; ++i)
        if (g_ls[i].used)
            fprintf(f, "%s\t%s\t%s\n", g_ls[i].host, g_ls[i].key,
                    g_ls[i].val);
    fclose(f);
}

static void zwb_ls_host_of(const char *url, char *host, uint32_t cap) {
    zwb_host_of(url, host, cap);
}

static int zwb_ls_get_cb(void *ud, const char *page_url, const char *key,
                         char *out, uint32_t cap) {
    char host[96];
    int i;
    (void)ud;
    zwb_ls_load();
    zwb_ls_host_of(page_url, host, sizeof(host));
    for (i = 0; i < ZWB_LS_MAX; ++i)
        if (g_ls[i].used && !strcmp(g_ls[i].host, host) &&
            !strcmp(g_ls[i].key, key)) {
            snprintf(out, cap, "%s", g_ls[i].val);
            return (int)strlen(out);
        }
    return -1;
}

static int zwb_ls_set_cb(void *ud, const char *page_url, const char *key,
                         const char *val) {
    char host[96];
    int i, slot = -1;
    (void)ud;
    zwb_ls_load();
    zwb_ls_host_of(page_url, host, sizeof(host));
    for (i = 0; i < ZWB_LS_MAX; ++i) {
        if (g_ls[i].used && !strcmp(g_ls[i].host, host) &&
            !strcmp(g_ls[i].key, key)) {
            slot = i;
            break;
        }
        if (!g_ls[i].used && slot < 0)
            slot = i;
    }
    if (slot < 0)
        return -1;
    snprintf(g_ls[slot].host, sizeof(g_ls[slot].host), "%s", host);
    snprintf(g_ls[slot].key, sizeof(g_ls[slot].key), "%s", key);
    snprintf(g_ls[slot].val, sizeof(g_ls[slot].val), "%s", val);
    g_ls[slot].used = 1;
    zwb_ls_save();
    return 0;
}

static int zwb_ls_del_cb(void *ud, const char *page_url, const char *key) {
    char host[96];
    int i;
    (void)ud;
    zwb_ls_load();
    zwb_ls_host_of(page_url, host, sizeof(host));
    for (i = 0; i < ZWB_LS_MAX; ++i)
        if (g_ls[i].used && !strcmp(g_ls[i].host, host) &&
            !strcmp(g_ls[i].key, key)) {
            g_ls[i].used = 0;
            zwb_ls_save();
            return 0;
        }
    return -1;
}

static int zwb_ls_clear_cb(void *ud, const char *page_url) {
    char host[96];
    int i;
    (void)ud;
    zwb_ls_load();
    zwb_ls_host_of(page_url, host, sizeof(host));
    for (i = 0; i < ZWB_LS_MAX; ++i)
        if (g_ls[i].used && !strcmp(g_ls[i].host, host))
            g_ls[i].used = 0;
    zwb_ls_save();
    return 0;
}

static int zwb_ls_len_cb(void *ud, const char *page_url) {
    char host[96];
    int i, n = 0;
    (void)ud;
    zwb_ls_load();
    zwb_ls_host_of(page_url, host, sizeof(host));
    for (i = 0; i < ZWB_LS_MAX; ++i)
        if (g_ls[i].used && !strcmp(g_ls[i].host, host))
            ++n;
    return n;
}

static int zwb_ls_key_cb(void *ud, const char *page_url, int idx, char *out,
                         uint32_t cap) {
    char host[96];
    int i, n = 0;
    (void)ud;
    zwb_ls_load();
    zwb_ls_host_of(page_url, host, sizeof(host));
    for (i = 0; i < ZWB_LS_MAX; ++i)
        if (g_ls[i].used && !strcmp(g_ls[i].host, host)) {
            if (n == idx) {
                snprintf(out, cap, "%s", g_ls[i].key);
                return (int)strlen(out);
            }
            ++n;
        }
    return -1;
}

/* ---- global browsing history (persisted) ------------------------------ */

#define ZWB_GHIST_MAX 200
static char g_hist[ZWB_GHIST_MAX][256];
static int g_hist_n = 0;
static int g_hist_loaded = 0;

static const char *zwb_hist_path(void) {
#ifdef ZWB_TEST_SIM
    return "/tmp/zwb_history.txt";
#else
    static char p[320];
    char base[256];
    if (GetEnvironmentVariableA("APPDATA", base, sizeof(base))) {
        snprintf(p, sizeof(p), "%s\\ZeroBrowser", base);
        CreateDirectoryA(p, 0);
        snprintf(p, sizeof(p), "%s\\ZeroBrowser\\zhistory.txt", base);
    } else {
        snprintf(p, sizeof(p), "zhistory.txt");
    }
    return p;
#endif
}

static void zwb_hist_load(void) {
    FILE *f;
    static char buf[65536];
    size_t n, pos = 0;
    if (g_hist_loaded)
        return;
    g_hist_loaded = 1;
    f = fopen(zwb_hist_path(), "rb");
    if (!f)
        return;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    while (pos < n && g_hist_n < ZWB_GHIST_MAX) {
        char *line = buf + pos, *nl = strchr(line, '\n');
        if (nl) {
            *nl = 0;
            pos = (size_t)(nl - buf) + 1;
        } else {
            pos = n;
        }
        if (line[0])
            snprintf(g_hist[g_hist_n++], 256, "%s", line);
    }
}

static void zwb_hist_add(const char *url) {
    int i;
    if (!url || !url[0] || !strncmp(url, "about:", 6))
        return;
    zwb_hist_load();
    /* move to front if already present */
    for (i = 0; i < g_hist_n; ++i)
        if (!strcmp(g_hist[i], url)) {
            if (i == 0)
                return;
            memmove(&g_hist[1], &g_hist[0], (size_t)i * sizeof(g_hist[0]));
            snprintf(g_hist[0], 256, "%s", url);
            return;
        }
    if (g_hist_n == ZWB_GHIST_MAX)
        g_hist_n--;
    memmove(&g_hist[1], &g_hist[0], (size_t)g_hist_n * sizeof(g_hist[0]));
    snprintf(g_hist[0], 256, "%s", url);
    g_hist_n++;
    {
        FILE *f = fopen(zwb_hist_path(), "wb");
        if (f) {
            for (i = 0; i < g_hist_n; ++i)
                fprintf(f, "%s\n", g_hist[i]);
            fclose(f);
        }
    }
}

static void zwb_hist_clear(void) {
    FILE *f;
    g_hist_n = 0;
    g_hist_loaded = 1;
    f = fopen(zwb_hist_path(), "wb");
    if (f)
        fclose(f);
}

static const char *zwb_history_html(void) {
    static char html[16384];
    size_t o;
    int i;
    zwb_hist_load();
    snprintf(html, sizeof(html),
             "<html><body><h1>History</h1><p><a href=\"about:do-clear-history\">"
             "Clear all history</a></p><ul>");
    o = strlen(html);
    for (i = 0; i < g_hist_n && i < 100; ++i) {
        size_t l = strlen(g_hist[i]);
        if (o + 2 * l + 64 >= sizeof(html))
            break;
        snprintf(html + o, sizeof(html) - o, "<li><a href=\"%s\">%s</a></li>",
                 g_hist[i], g_hist[i]);
        o = strlen(html);
    }
    snprintf(html + o, sizeof(html) - o,
             "</ul></body></html>");
    return html;
}

/* ---- download manager ------------------------------------------------- */

#define ZWB_DL_MAX 24
struct zwb_download {
    char url[512];
    char path[320];
    int size;   /* bytes, -1 unknown */
    int done;   /* 1 finished, 0 failed, -1 not started */
};
static struct zwb_download g_dl[ZWB_DL_MAX];
static int g_dl_n = 0;

static int zwb_is_download_url(const char *url) {
    static const char *exts[] = {".zip", ".exe", ".msi", ".pdf", ".mp3",
                                 ".mp4", ".avi", ".mkv", ".gz",  ".tar",
                                 ".7z",  ".doc", ".docx", ".xls", ".xlsx",
                                 ".ppt", ".pptx", ".iso", ".apk", ".wav",
                                 ".ogg", ".webm", ".dmg", ".deb", ".rpm", 0};
    const char *q = strrchr(url, '?');
    char clean[512];
    size_t n;
    int i;
    if (q) {
        n = (size_t)(q - url);
        if (n >= sizeof(clean))
            n = sizeof(clean) - 1;
        memcpy(clean, url, n);
        clean[n] = 0;
    } else {
        snprintf(clean, sizeof(clean), "%s", url);
    }
    for (i = 0; exts[i]; ++i) {
        size_t el = strlen(exts[i]), cl = strlen(clean);
        if (cl > el) {
            size_t k;
            int ok = 1;
            for (k = 0; k < el; ++k) {
                char a = clean[cl - el + k];
                if (a >= 'A' && a <= 'Z')
                    a = (char)(a + 32);
                if (a != exts[i][k]) {
                    ok = 0;
                    break;
                }
            }
            if (ok)
                return 1;
        }
    }
    return 0;
}

static void zwb_downloads_dir(char *out, size_t cap) {
#ifdef ZWB_TEST_SIM
    snprintf(out, cap, "/tmp");
#else
    char base[256];
    if (GetEnvironmentVariableA("USERPROFILE", base, sizeof(base)))
        snprintf(out, cap, "%s\\Downloads", base);
    else
        snprintf(out, cap, ".");
#endif
}

/* download `url` into the Downloads folder; returns 0 on success */
static int zwb_do_download(const char *url) {
    static uint8_t buf[256 * 1024];
    char dir[256], fname[256], path[400];
    const char *slash, *q;
    struct zwb_download *d;
    int nbytes;
    FILE *f;
    if (g_dl_n >= ZWB_DL_MAX) {
        /* drop the oldest */
        memmove(&g_dl[0], &g_dl[1], (ZWB_DL_MAX - 1) * sizeof(g_dl[0]));
        g_dl_n = ZWB_DL_MAX - 1;
    }
    d = &g_dl[g_dl_n++];
    memset(d, 0, sizeof(*d));
    snprintf(d->url, sizeof(d->url), "%s", url);
    d->size = -1;
    d->done = 0;
    /* filename: last path segment, query stripped */
    slash = strrchr(url, '/');
    q = strrchr(url, '?');
    if (slash && (!q || slash < q)) {
        size_t n2;
        const char *st = slash + 1;
        n2 = q && q > st ? (size_t)(q - st) : strlen(st);
        if (n2 == 0)
            n2 = 4;
        if (n2 >= sizeof(fname))
            n2 = sizeof(fname) - 1;
        memcpy(fname, st, n2);
        fname[n2] = 0;
        if (!fname[0])
            snprintf(fname, sizeof(fname), "download.bin");
    } else {
        snprintf(fname, sizeof(fname), "download.bin");
    }
    zwb_downloads_dir(dir, sizeof(dir));
#ifndef ZWB_TEST_SIM
    CreateDirectoryA(dir, 0);
#endif
    snprintf(path, sizeof(path), "%s/%s", dir, fname);
    snprintf(d->path, sizeof(d->path), "%s", path);
    zwb_status("Downloading ...");
    zwb_invalidate();
    nbytes = zwb_sync_fetch(url, (char *)buf, sizeof(buf));
    if (nbytes <= 0)
        return -1;
    f = fopen(path, "wb");
    if (!f)
        return -1;
    fwrite(buf, 1, (size_t)nbytes, f);
    fclose(f);
    d->size = nbytes;
    d->done = 1;
    return 0;
}

static const char *zwb_downloads_html(void) {
    static char html[12288];
    size_t o;
    int i;
    snprintf(html, sizeof(html),
             "<html><body><h1>Downloads</h1>");
    o = strlen(html);
    if (g_dl_n == 0) {
        snprintf(html + o, sizeof(html) - o,
                 "<p>No downloads yet. Click a link to a file "
                 "(zip, pdf, mp3, ...) and it will be saved to your "
                 "Downloads folder.</p>");
        o = strlen(html);
    }
    for (i = g_dl_n - 1; i >= 0; --i) {
        char line[768];
        snprintf(line, sizeof(line),
                 "<p>%s<br>%s - %s (%d bytes)</p>",
                 g_dl[i].url, g_dl[i].path,
                 g_dl[i].done == 1 ? "done" : "failed",
                 g_dl[i].size);
        if (o + strlen(line) + 1 >= sizeof(html))
            break;
        snprintf(html + o, sizeof(html) - o, "%s", line);
        o = strlen(html);
    }
    snprintf(html + o, sizeof(html) - o, "</body></html>");
    return html;
}

/* ---- settings page ---------------------------------------------------- */

static const char *zwb_settings_html(void) {
    static char html[8192];
    snprintf(html, sizeof(html),
             "<html><body><h1>Settings</h1>"
             "<h2>Zoom</h2><p>Current zoom: %d%%. "
             "<a href=\"about:do-zoom-in\">Zoom in</a> | "
             "<a href=\"about:do-zoom-out\">Zoom out</a> | "
             "<a href=\"about:do-zoom-reset\">Reset</a></p>"
             "<h2>Browsing data</h2><ul>"
             "<li><a href=\"about:do-clear-history\">Clear browsing history</a></li>"
             "<li><a href=\"about:do-clear-cookies\">Clear cookies</a></li>"
             "<li><a href=\"about:do-clear-storage\">Clear site storage (localStorage)</a></li>"
             "<li><a href=\"about:do-clear-all\">Clear ALL of the above</a></li>"
             "</ul>"
             "<h2>Pages</h2><ul>"
             "<li><a href=\"about:home\">Home</a></li>"
             "<li><a href=\"about:history\">History</a></li>"
             "<li><a href=\"about:downloads\">Downloads</a></li>"
             "<li><a href=\"about:bookmarks\">Bookmarks</a></li>"
             "<li><a href=\"about:games\">Games</a></li>"
             "</ul>"
             "<h2>About</h2><p>ZeroBrowser %s - an independent browser with "
             "its own HTML/CSS/JS engines, TLS 1.3 stack, PNG/JPEG/GIF "
             "decoders and MediaSource support.  Built for Windows 7.</p>"
             "</body></html>",
             (g_zoom + 2) * 25, "0.4.0");
    return html;
}

/* document.cookie host hooks: the JS surface reads/writes the SAME jar
 * the network engine uses for Cookie: headers. */
static int zwb_cookie_get_cb(void *ud, const char *page_url, char *out,
                             uint32_t cap) {
    char host[128], path[256];
    size_t n;
    (void)ud;
    out[0] = 0;
    if (!page_url)
        return -1;
    zwb_host_of(page_url, host, sizeof(host));
    {
        const char *p = strstr(page_url, "://");
        if (!p)
            return -1;
        p += 3;
        p = strchr(p, '/');
        if (!p)
            p = "/";
        n = strlen(p);
        if (n >= sizeof(path))
            n = sizeof(path) - 1;
        memcpy(path, p, n);
        path[n] = 0;
        {
            char *q = strchr(path, '?');
            if (q)
                *q = 0;
        }
    }
    {
        int n2 = (int)zd_cookiejar_header(&g_cookies, host, path, 0,
                                          now_ms(), out, cap);
        return n2;
    }
}

static int zwb_cookie_set_cb(void *ud, const char *page_url,
                             const char *cookie) {
    char host[128], path[256];
    size_t n;
    (void)ud;
    if (!page_url || !cookie)
        return -1;
    zwb_host_of(page_url, host, sizeof(host));
    {
        const char *p = strstr(page_url, "://");
        if (!p)
            return -1;
        p += 3;
        p = strchr(p, '/');
        if (!p)
            p = "/";
        n = strlen(p);
        if (n >= sizeof(path))
            n = sizeof(path) - 1;
        memcpy(path, p, n);
        path[n] = 0;
        {
            char *q = strchr(path, '?');
            if (q)
                *q = 0;
        }
    }
    return zd_cookiejar_set(&g_cookies, host, path, cookie, now_ms()) == 1
               ? 0
               : -1;
}

/* Apply pending JS side effects (title / navigation / DOM changes) to
 * tab `idx`.  `allow_nav` guards against JS redirect loops. */
static void zwb_js_apply(int idx, int allow_nav) {
    struct zwb_tab *t = &g_tabs[idx];
    char nav[1024], title[128];
    if (!t->used || t->loaded != 1)
        return;
    if (zwjs_take_title(title, sizeof(title)) && title[0]) {
        snprintf(t->label, sizeof(t->label), "%.63s", title);
        zwb_sync_chrome();
        zwb_invalidate();
    }
    if (zwjs_take_dirty()) {
        zwb_layout_content(t);
        zwb_invalidate();
    }
    if (allow_nav && zwjs_take_nav(nav, sizeof(nav)) && nav[0] &&
        strcmp(nav, t->url))
        zwb_navigate(idx, nav, 1);
}

/* ---- external resource fetch (script src=, later XHR/fetch) --------- */

/* Synchronous subresource fetch on the shared http engine.  Called
 * between page loads (state DONE/IDLE); redirects capped, 10s wall
 * budget.  Returns bytes written or <0. */
static int zwb_sync_fetch(const char *abs_url, char *out, uint32_t cap) {
    struct zd_webhttp_request req;
    const char *cur = abs_url;
    int hops = 0, r;
    uint64_t deadline = now_ms() + 10000u;
    if (!abs_url || !out || cap < 2)
        return -1;
    for (;;) {
        memset(&req, 0, sizeof(req));
        req.url = cur;
        req.method = ZD_WEBHTTP_M_GET;
        req.sink = (uint8_t *)out;
        req.sink_cap = cap - 1;
        req.hops = (uint8_t)hops;
        r = zd_webhttp_begin(&g_http, &req, now_ms());
        if (r < 0)
            return -1;
        for (;;) {
            r = zd_webhttp_pump(&g_http, now_ms());
            if (r == ZD_WEBHTTP_P_DONE)
                break;
            if (r == ZD_WEBHTTP_P_REDIRECT) {
                static char next[1024];
                if (hops >= 3)
                    return -1;
                snprintf(next, sizeof(next), "%s", zd_webhttp_location(&g_http));
                cur = next;
                hops++;
                break;
            }
            if (r < 0)
                return -1;
            if (now_ms() > deadline)
                return -1; /* wall-clock budget */
        }
        if (r == ZD_WEBHTTP_P_DONE)
            break;
    }
    if (g_http.status < 200 || g_http.status >= 300)
        return -1;
    out[g_http.sink_len] = 0;
    return (int)g_http.sink_len;
}

/* zwjs host fetch hook: resolve src against the page URL, then http(s)
 * via the engine or a local file for file:// pages. */
static int zwb_js_fetch_cb(void *ud, const char *page_url, const char *src,
                           char *out, uint32_t cap) {
    char abs[1024];
    (void)ud;
    if (!src || !src[0] || !out || cap < 2)
        return -1;
    zwb_resolve(page_url, src, abs, sizeof(abs));
    if (!strncmp(abs, "file://", 7)) {
        const char *path = abs + 7;
        FILE *f = fopen(path, "rb");
        size_t n;
        if (!f)
            return -1;
        n = fread(out, 1, cap - 1, f);
        fclose(f);
        out[n] = 0;
        return (int)n;
    }
    if (!strncmp(abs, "http://", 7) || !strncmp(abs, "https://", 8))
        return zwb_sync_fetch(abs, out, cap);
    return -1;
}

/* Run the page's <script>s on the freshly parsed DOM of tab `idx`. */
static void zwb_run_scripts(int idx) {
    struct zwb_tab *t = &g_tabs[idx];
    struct zwjs_host host;
    int n;
    if (!t->used || t->loaded != 1)
        return;
    host.status = zwb_js_status_cb;
    host.now_ms = zwb_js_now_cb;
    host.fetch = zwb_js_fetch_cb;
    host.cookie_get = zwb_cookie_get_cb;
    host.cookie_set = zwb_cookie_set_cb;
    host.ls_get = zwb_ls_get_cb;
    host.ls_set = zwb_ls_set_cb;
    host.ls_del = zwb_ls_del_cb;
    host.ls_clear = zwb_ls_clear_cb;
    host.ls_len = zwb_ls_len_cb;
    host.ls_key = zwb_ls_key_cb;
    host.ud = NULL;
    n = zwjs_run_page(&t->dom, t->url, t->label, &host);
    if (n > 0) {
        char st[160];
        snprintf(st, sizeof(st), "JS: %d script%s ran", n, n == 1 ? "" : "s");
        zwb_status(st);
    }
    zwb_js_apply(idx, 1);
}

/* ---- pages ---------------------------------------------------------- */

static void zwb_error_page(struct zwb_tab *t, const char *url,
                           const char *why) {
    snprintf(g_err_html, sizeof(g_err_html),
             "<html><body><h1>Cannot open this page</h1><p><b>%s</b></p>"
             "<p>%s</p><p>Check the address, the network cable / Wi-Fi, or "
             "try again later. Sites using certificates this build does "
             "not support, or that need heavy JavaScript, may still "
             "fail.</p></body></html>",
             url, why);
    {
        int done = 0, rc;
        zd_webdom_init(&t->dom);
        while (!done) {
            rc = zd_webdom_parse(&t->dom, g_err_html,
                                 (uint32_t)strlen(g_err_html), 65536);
            if (rc < 0)
                break;
            done = rc;
        }
        t->loaded = 2;
    }
}

/* Build a zcss sheet from every <style> block and every
 * <link rel="stylesheet" href=...> (fetched through the same host hook
 * external scripts use) in the document. */
static void zwb_build_css(struct zwb_tab *t, struct zcss_sheet *sheet) {
    uint16_t i;
    char cssbuf[8192];
    zcss_init(sheet);
    for (i = 0; i < t->dom.node_count; ++i) {
        const struct zd_webdom_node *nd = &t->dom.nodes[i];
        if (nd->kind != ZD_WEBDOM_ELEMENT)
            continue;
        if (nd->tag == ZD_TAG_STYLE) {
            char buf[4096];
            uint32_t len = 0, done = 0;
            const struct zd_webdom_node *c = nd->first_child != ZD_WEBDOM_NIL
                ? &t->dom.nodes[nd->first_child] : NULL;
            /* collect text of the style block */
            while (c && done + 1 < sizeof(buf)) {
                if (c->kind == ZD_WEBDOM_TEXT) {
                    const char *tp = zd_webdom_text(&t->dom, c, &len);
                    uint32_t k;
                    for (k = 0; k < len && done + 1 < sizeof(buf); ++k)
                        buf[done++] = tp[k];
                }
                c = c->next != ZD_WEBDOM_NIL ? &t->dom.nodes[c->next] : NULL;
            }
            buf[done] = 0;
            zcss_parse_sheet(sheet, buf);
        } else if (nd->tag == ZD_TAG_LINK) {
            const char *rel = NULL, *href = NULL;
            int is_css = 0;
            if (zd_webdom_attr_get(&t->dom, i, "rel", &rel) == 0 && rel) {
                /* "stylesheet" token in a space-separated list */
                const char *p = rel;
                while (*p) {
                    const char *st;
                    while (*p == ' ')
                        ++p;
                    st = p;
                    while (*p && *p != ' ')
                        ++p;
                    if ((p - st) == 10 && !strncmp(st, "stylesheet", 10))
                        is_css = 1;
                }
            }
            if (!is_css)
                continue;
            if (zd_webdom_attr_get(&t->dom, i, "href", &href) == 0 && href &&
                href[0]) {
                int n = zwb_js_fetch_cb(NULL, t->url, href, cssbuf,
                                        (uint32_t)sizeof(cssbuf) - 1);
                if (n > 0) {
                    cssbuf[n] = 0;
                    zcss_parse_sheet(sheet, cssbuf);
                }
            }
        }
    }
}

/* ---- image loading (fetch + decode into the zimgstore registry) ---- */

static uint8_t g_img_fetch[1024u * 1024u];      /* raw download scratch */
static uint32_t g_img_decode[1024u * 1024u];    /* decode scratch (bss) */
static uint32_t g_img_scaled[ZIMG_MAX_DIM * ZIMG_MAX_DIM];

static void zwb_load_images(struct zwb_tab *t) {
    static uint32_t imgs_seen;
    uint16_t i;
    if (!t->used || !t->loaded)
        return;
    imgs_seen = 0;
    for (i = 0; i < t->dom.node_count && imgs_seen < 16; ++i) {
        const char *src = NULL;
        char abs[1024];
        int32_t w = 0, h = 0;
        uint16_t n = i;
        if (t->dom.nodes[i].kind != ZD_WEBDOM_ELEMENT ||
            t->dom.nodes[i].tag != ZD_TAG_IMG)
            continue;
        if (zd_webdom_attr_get(&t->dom, n, "src", &src) != 0 || !src ||
            !src[0])
            continue;
        imgs_seen++;
        zwb_resolve(t->url, src, abs, sizeof(abs));
        if (strncmp(abs, "http://", 7) && strncmp(abs, "https://", 8) &&
            strncmp(abs, "file://", 7))
            continue; /* data:/blob: not supported yet */
        if (zimgstore_by_url(abs) >= 0) {
            /* cached: just bind the owner */
            zimgstore_set_owner(zimgstore_by_url(abs), (int32_t)n);
            continue;
        }
        {
            int nbytes;
            if (!strncmp(abs, "file://", 7)) {
                FILE *f = fopen(abs + 7, "rb");
                size_t fn;
                if (!f)
                    continue;
                fn = fread(g_img_fetch, 1, sizeof(g_img_fetch), f);
                fclose(f);
                nbytes = (int)fn;
            } else {
                nbytes = zwb_sync_fetch(abs, (char *)g_img_fetch,
                                        sizeof(g_img_fetch));
            }
            {
            int kind;
            if (nbytes <= 0)
                continue;
            kind = zimage_sniff(g_img_fetch, (uint32_t)nbytes);
            if (!kind)
                continue;
            if (zimage_probe(g_img_fetch, (uint32_t)nbytes, &w, &h) < 0)
                continue;
            if (w <= 0 || h <= 0 || w > 1024 || h > 1024)
                continue; /* honest cap */
            if (zimage_decode(g_img_fetch, (uint32_t)nbytes, g_img_decode) < 0)
                continue;
            if (w > ZIMG_MAX_DIM || h > ZIMG_MAX_DIM) {
                int32_t dw, dh;
                if (w >= h) {
                    dw = ZIMG_MAX_DIM;
                    dh = (int32_t)((int64_t)h * ZIMG_MAX_DIM / w);
                } else {
                    dh = ZIMG_MAX_DIM;
                    dw = (int32_t)((int64_t)w * ZIMG_MAX_DIM / h);
                }
                if (dw < 1) dw = 1;
                if (dh < 1) dh = 1;
                zimage_scale_blit(g_img_decode, w, h, w, g_img_scaled, dw, dh, dw);
                {
                    int id = zimgstore_put(abs, g_img_scaled, dw, dh);
                    if (id >= 0)
                        zimgstore_set_owner(id, (int32_t)n);
                }
            } else {
                int id = zimgstore_put(abs, g_img_decode, w, h);
                if (id >= 0) {
                    zimgstore_set_owner(id, (int32_t)n);
                    if (kind == 3) { /* GIF: attach animation state */
                        int frames =
                            zgif_frame_count(g_img_fetch, (uint32_t)nbytes);
                        if (frames > 1)
                            zimgstore_set_anim(id, g_img_fetch,
                                               (uint32_t)nbytes, frames);
                    }
                }
            }
            }
        }
    }
}

/* <video>/<audio> click: find the OP_VIDEO op under the cursor and
 * start (or stop) DirectShow playback of its src in that box. */
static int zwb_video_click_at(int x, int y) {
    struct zwb_tab *t = &g_tabs[g_active];
    uint32_t i;
    if (!t->used || t->loaded != 1)
        return 0;
    for (i = 0; i < t->lo.op_count; ++i) {
        struct zd_weblayout_op *op = &t->lo.ops[i];
        if (op->kind != ZD_WL_OP_VIDEO)
            continue;
        if (x >= op->x && x < op->x + op->w && y >= op->y + t->scroll &&
            y < op->y + t->scroll + op->h) {
            const char *src = NULL;
            char abs[1024];
            uint16_t node = (uint16_t)op->img_id;
            if (op->img_id < 0)
                return 0;
            if (zd_webdom_attr_get(&t->dom, node, "src", &src) != 0 || !src ||
                !src[0]) {
                zwb_status("Video element has no src");
                return 1;
            }
            zwb_resolve(t->url, src, abs, sizeof(abs));
            if (!strncmp(abs, "blob:", 5)) {
                /* MediaSource (MSE-lite): fire sourceopen, let the page
                 * appendBuffer() its fMP4 segments, then play the
                 * assembled file through DirectShow */
                const uint8_t *msd = NULL;
                uint32_t msn;
                FILE *mf;
                int r2;
                zwjs_ms_fire_sourceopen();
                zwb_js_apply(g_active, 1);
                msn = zwjs_ms_data(&msd);
                if (msn < 8) {
                    zwb_status("MediaSource: no media appended yet");
                    return 1;
                }
                snprintf(g_ms_tmp_path, sizeof(g_ms_tmp_path), "%s",
                         "zb_media_tmp.mp4");
#ifndef ZWB_TEST_SIM
                {
                    char tp[512];
                    if (GetTempPathA(sizeof(tp), tp))
                        snprintf(g_ms_tmp_path, sizeof(g_ms_tmp_path),
                                 "%szb_media_tmp.mp4", tp);
                }
#endif
                mf = fopen(g_ms_tmp_path, "wb");
                if (!mf) {
                    zwb_status("Cannot write media temp file");
                    return 1;
                }
                fwrite(msd, 1, msn, mf);
                fclose(mf);
                {
                    struct zd_rect c = g_chrome.content;
                    int vx = op->x + c.x, vy = op->y - t->scroll + c.y;
                    r2 = zwb_video_play(g_ms_tmp_path, (void *)g_hwnd, vx,
                                        vy, op->w, op->h);
                }
                if (r2 == 0)
                    zwb_status("Playing MediaSource stream");
                else if (r2 == 1)
                    zwb_status("Media stopped");
                else
                    zwb_status("Cannot play this media stream");
                zwb_invalidate();
                return 1;
            }
            {
                struct zd_rect c = g_chrome.content;
                int vx = op->x + c.x, vy = op->y - t->scroll + c.y;
                int r = zwb_video_play(abs, (void *)g_hwnd, vx, vy, op->w,
                                       op->h);
                if (r == 0)
                    zwb_status("Playing video");
                else if (r == 1)
                    zwb_status("Video stopped");
                else
                    zwb_status("Cannot play this media (codec/source)");
                zwb_invalidate();
            }
            return 1;
        }
    }
    return 0;
}

static void zwb_layout_content(struct zwb_tab *t) {
    struct zd_weblayout_viewport vp;
    struct zd_rect c = g_chrome.content;
    static struct zcss_sheet sheet;
    vp.width = c.w > 40 ? c.w : 200;
    vp.height = c.h > 40 ? c.h : 200;
    vp.base_scale = (uint8_t)g_zoom;
    zwb_load_images(t);
    zwb_build_css(t, &sheet);
    zd_weblayout_init(&t->lo);
    zd_weblayout_run_css(&t->lo, &t->dom, &vp, &sheet);
    if (t->scroll > zd_weblayout_content_height(&t->lo) - vp.height)
        t->scroll = zd_weblayout_content_height(&t->lo) - vp.height;
    if (t->scroll < 0)
        t->scroll = 0;
}

static void zwb_set_tab_label(struct zwb_tab *t) {
    zwb_host_of(t->url, t->label, sizeof(t->label));
    if (!t->label[0])
        snprintf(t->label, sizeof(t->label), "page");
    zwb_sync_chrome();
}

/* ---- navigation ----------------------------------------------------- */

static void zwb_fetch_and_show(int idx, const char *url) {
    struct zwb_tab *t = &g_tabs[idx];
    zwb_video_stop(); /* a page change stops any playing media */
    struct zd_webhttp_request req;
    const char *cur = url;
    int hops = 0, r;
    char host[128], msg[256];

    zwb_host_of(url, host, sizeof(host));
    snprintf(msg, sizeof(msg), "Loading %s ...", host);
    zwb_status(msg);
    g_loading = 1;

    for (;;) {
        memset(&req, 0, sizeof(req));
        req.url = cur;
        req.method = ZD_WEBHTTP_M_GET;
        req.sink = g_body;
        req.sink_cap = ZWB_BODY - 1;
        req.hops = (uint8_t)hops;
        r = zd_webhttp_begin(&g_http, &req, now_ms());
        if (r < 0) {
            zwb_error_page(t, cur, r == -ZD_EBUSY
                                       ? "connection failed (server unreachable "
                                         "or TLS refused)"
                                       : "request could not start");
            g_loading = 0;
            return;
        }
        for (;;) {
            r = zd_webhttp_pump(&g_http, now_ms());
            pump_ui();
            if (r == ZD_WEBHTTP_P_DONE)
                break;
            if (r == ZD_WEBHTTP_P_REDIRECT) {
                static char next[1024];
                snprintf(next, sizeof(next), "%s",
                         zd_webhttp_location(&g_http));
                cur = next;
                hops++;
                snprintf(msg, sizeof(msg), "Redirected -> %s", next);
                zwb_status(msg);
                break;
            }
            if (r < 0) {
                char why[200];
                snprintf(why, sizeof(why),
                         "fetch failed (engine state %d, HTTP status %d)",
                         g_http.state, g_http.status);
                zwb_error_page(t, cur, why);
                g_loading = 0;
                return;
            }
            snprintf(msg, sizeof(msg), "Loading %s ... %u KB", host,
                     (unsigned)(g_http.sink_len / 1024));
            zwb_status(msg);
        }
        if (r == ZD_WEBHTTP_P_DONE)
            break;
    }

    g_body[g_http.sink_len] = 0;
    if (g_http.status >= 400) {
        char why[120];
        snprintf(why, sizeof(why), "server returned HTTP %d",
                 g_http.status);
        zwb_error_page(t, cur, why);
        g_loading = 0;
        return;
    }
    {
        const char *ct = zd_webhttp_header(&g_http, "Content-Type");
        int is_html = !ct || strstr(ct, "text/html") || strstr(ct, "xhtml");
        int is_text = ct && (strstr(ct, "text/") || strstr(ct, "json"));
        int done = 0, rc;
        if (is_html) {
            zd_webdom_init(&t->dom);
            while (!done) {
                rc = zd_webdom_parse(&t->dom, (const char *)g_body,
                                     g_http.sink_len, 65536);
                if (rc < 0)
                    break;
                done = rc;
            }
        } else if (is_text) {
            static char wrapped[ZWB_BODY + 4096];
            size_t i, o = 0, n = g_http.sink_len;
            const char *head = "<html><body><h1>Text document</h1><pre>";
            const char *tail = "</pre></body></html>";
            size_t hl = strlen(head), tl = strlen(tail);
            memcpy(wrapped, head, hl);
            o = hl;
            for (i = 0; i < n && o + 8 < sizeof(wrapped) - tl; ++i) {
                char ch = (char)g_body[i];
                if (ch == '<') { memcpy(wrapped + o, "&lt;", 4); o += 4; }
                else if (ch == '&') { memcpy(wrapped + o, "&amp;", 5); o += 5; }
                else wrapped[o++] = ch;
            }
            memcpy(wrapped + o, tail, tl);
            o += tl;
            zd_webdom_init(&t->dom);
            done = 0;
            while (!done) {
                rc = zd_webdom_parse(&t->dom, wrapped, (uint32_t)o, 65536);
                if (rc < 0)
                    break;
                done = rc;
            }
        } else {
            char why[160];
            snprintf(why, sizeof(why),
                     "binary content (%s, %u bytes) - this build renders "
                     "HTML and text only",
                     ct ? ct : "unknown type", (unsigned)g_http.sink_len);
            zwb_error_page(t, cur, why);
            g_loading = 0;
            return;
        }
    }
    snprintf(t->url, sizeof(t->url), "%s", cur);
    t->loaded = 1;
    t->scroll = 0;
    zwb_hist_add(cur); /* global browsing history */
    zwb_set_tab_label(t);
    zwb_layout_content(t);
    {
        char st[200];
        snprintf(st, sizeof(st), "%s - HTTP %d, %u KB%s, %u elements",
                 host, g_http.status, (unsigned)(g_http.sink_len / 1024),
                 g_http.truncated ? " (truncated)" : "",
                 (unsigned)t->dom.node_count);
        zwb_status(st);
    }
    g_loading = 0;
    /* run the page's JavaScript (may mutate the DOM -> re-layout) */
    zwb_run_scripts(idx);
}

static void zwb_navigate(int idx, const char *url, int push_history) {
    struct zwb_tab *t = &g_tabs[idx];
    char resolved[1024];
    if (idx < 0 || idx >= ZWB_TABS || !t->used)
        return;
    /* Chrome-style input: bare domains get https:// prepended, anything
     * else becomes a DuckDuckGo search */
    if (zwb_normalize_url(t->url, url, resolved, sizeof(resolved)) != 0) {
        if (zwb_search_url(url, resolved, sizeof(resolved)) != 0) {
            zwb_error_page(t, url && url[0] ? url : "(empty)",
                           "type something to search or an address like "
                           "github.com");
            zwb_layout_content(t);
            zwb_status("Nothing to open");
            zwb_invalidate();
            return;
        }
        zwb_status("Searching DuckDuckGo ...");
    }
    if (push_history && t->url[0] && strcmp(t->url, resolved)) {
        if (t->back_n < ZWB_HIST) {
            snprintf(t->back[t->back_n], sizeof(t->back[0]), "%s", t->url);
            t->back_n++;
        } else {
            int i;
            for (i = 1; i < ZWB_HIST; ++i)
                memcpy(t->back[i - 1], t->back[i], sizeof(t->back[0]));
            snprintf(t->back[ZWB_HIST - 1], sizeof(t->back[0]), "%s", t->url);
        }
        t->fwd_n = 0;
    }
    /* download manager: file-type URLs download to the Downloads folder */
    if ((zwb_is_download_url(resolved) &&
         (!strncmp(resolved, "http://", 7) ||
          !strncmp(resolved, "https://", 8))) ||
        !strncmp(resolved, "about:download?", 15)) {
        const char *dlurl = resolved;
        char abs[1024];
        if (!strncmp(resolved, "about:download?", 15)) {
            snprintf(abs, sizeof(abs), "%s", resolved + 15);
            dlurl = abs;
        }
        if (zwb_do_download(dlurl) == 0) {
            char msg[256];
            snprintf(msg, sizeof(msg), "Downloaded to %s",
                     g_dl[g_dl_n - 1].path);
            zwb_status(msg);
        } else {
            zwb_status("Download failed");
        }
        zwb_navigate(idx, "about:downloads", 0);
        return;
    }
    if (!strncmp(resolved, "about:home", 10) ||
        !strcmp(resolved, "about:bookmarks") ||
        !strcmp(resolved, "about:games") ||
        !strcmp(resolved, "about:history") ||
        !strcmp(resolved, "about:settings") ||
        !strcmp(resolved, "about:downloads") ||
        !strncmp(resolved, "about:do-", 9)) {
        int done = 0, rc;
        const char *html;
        const char *label;
        const char *st;
        /* action pages: perform, then fall back to the referring page */
        if (!strncmp(resolved, "about:do-", 9)) {
            if (!strcmp(resolved, "about:do-clear-history")) {
                zwb_hist_clear();
                zwb_status("History cleared");
            } else if (!strcmp(resolved, "about:do-clear-cookies")) {
                zd_cookiejar_init(&g_cookies, 0);
                zwb_status("Cookies cleared");
            } else if (!strcmp(resolved, "about:do-clear-storage")) {
                int i;
                for (i = 0; i < ZWB_LS_MAX; ++i)
                    g_ls[i].used = 0;
                zwb_ls_save();
                zwb_status("Site storage cleared");
            } else if (!strcmp(resolved, "about:do-clear-all")) {
                int i;
                zwb_hist_clear();
                zd_cookiejar_init(&g_cookies, 0);
                for (i = 0; i < ZWB_LS_MAX; ++i)
                    g_ls[i].used = 0;
                zwb_ls_save();
                zwb_status("All browsing data cleared");
            } else if (!strcmp(resolved, "about:do-zoom-in")) {
                if (g_zoom < 4)
                    g_zoom++;
            } else if (!strcmp(resolved, "about:do-zoom-out")) {
                if (g_zoom > 1)
                    g_zoom--;
            } else if (!strcmp(resolved, "about:do-zoom-reset")) {
                g_zoom = 2;
            }
            snprintf(resolved, sizeof(resolved), "about:settings");
        }
        if (!strcmp(resolved, "about:bookmarks")) {
            html = zwb_bookmarks_html();
            label = "Bookmarks";
            st = "Bookmarks";
        } else if (!strcmp(resolved, "about:games")) {
            html = g_games_html;
            label = "Games";
            st = "Games - use W/S or arrows";
        } else if (!strcmp(resolved, "about:history")) {
            html = zwb_history_html();
            label = "History";
            st = "History";
        } else if (!strcmp(resolved, "about:settings")) {
            html = zwb_settings_html();
            label = "Settings";
            st = "Settings";
        } else if (!strcmp(resolved, "about:downloads")) {
            html = zwb_downloads_html();
            label = "Downloads";
            st = "Downloads";
        } else {
            html = g_home_html;
            label = "Home";
            st = "Home page";
        }
        snprintf(t->url, sizeof(t->url), "%s", resolved);
        zd_webdom_init(&t->dom);
        while (!done) {
            rc = zd_webdom_parse(&t->dom, html,
                                 (uint32_t)strlen(html), 65536);
            if (rc < 0)
                break;
            done = rc;
        }
        t->loaded = 1;
        t->scroll = 0;
        snprintf(t->label, sizeof(t->label), "%s", label);
        zwb_set_tab_label(t);
        zwb_layout_content(t);
        zd_chrome_set_url(&g_chrome, t->url);
        g_selall = 0;
        zwb_status(st);
        zwb_invalidate();
        zwb_run_scripts(idx);
        return;
    }
    if (!strncmp(resolved, "file://", 7)) {
        /* local file loaded at startup: keep the current document */
        zwb_layout_content(t);
        zwb_invalidate();
        return;
    }
    if (!strncmp(resolved, "http://", 7) || !strncmp(resolved, "https://", 8)) {
        zwb_fetch_and_show(idx, resolved);
        if (t->loaded == 2) { /* show the error page for the new URL */
            snprintf(t->url, sizeof(t->url), "%s", resolved);
            t->scroll = 0;
            zwb_set_tab_label(t);
            zwb_layout_content(t);
        }
        zd_chrome_set_url(&g_chrome, g_tabs[idx].url);
        g_selall = 0;
        zwb_invalidate();
        return;
    }
    zwb_error_page(t, resolved, "only http, https, about:home, about:bookmarks, "
                                "about:games, about:history, about:settings and "
                                "about:downloads are supported");
    zwb_layout_content(t);
    zwb_invalidate();
}

static void zwb_go_back(void) {
    struct zwb_tab *t = &g_tabs[g_active];
    if (t->back_n <= 0)
        return;
    if (t->fwd_n < ZWB_HIST - 1)
        snprintf(t->fwd[t->fwd_n++], sizeof(t->fwd[0]), "%s", t->url);
    t->back_n--;
    snprintf(t->url, sizeof(t->url), "%s", t->back[t->back_n]);
    zwb_navigate(g_active, t->url, 0);
}

static void zwb_go_fwd(void) {
    struct zwb_tab *t = &g_tabs[g_active];
    if (t->fwd_n <= 0)
        return;
    if (t->back_n < ZWB_HIST - 1)
        snprintf(t->back[t->back_n++], sizeof(t->back[0]), "%s", t->url);
    t->fwd_n--;
    snprintf(t->url, sizeof(t->url), "%s", t->fwd[t->fwd_n]);
    zwb_navigate(g_active, t->url, 0);
}

/* ---- tabs ----------------------------------------------------------- */

static void zwb_select_tab(int i) {
    g_active = i;
    zd_chrome_select(&g_chrome, (uint32_t)i);
    zd_chrome_set_url(&g_chrome, g_tabs[i].url);
    g_selall = 0;
    zwb_invalidate();
}

static int zwb_new_tab(const char *url) {
    int i;
    if (g_ntabs >= ZWB_TABS)
        return -1;
    i = g_ntabs++;
    memset(&g_tabs[i], 0, sizeof(g_tabs[i]));
    g_tabs[i].used = 1;
    g_active = i;
    zwb_sync_chrome();
    zwb_fix_chrome();
    zd_chrome_select(&g_chrome, (uint32_t)i);
    zwb_navigate(i, url && url[0] ? url : "about:home", 1);
    return i;
}

static void zwb_close_tab(int idx) {
    int i;
    if (idx < 0 || idx >= g_ntabs)
        return;
    /* keep g_tabs COMPACT: shift down exactly like the chrome does */
    for (i = idx; i + 1 < g_ntabs; ++i) {
        struct zwb_tab tmp = g_tabs[i];
        g_tabs[i] = g_tabs[i + 1];
        g_tabs[i + 1] = tmp;
    }
    memset(&g_tabs[g_ntabs - 1], 0, sizeof(g_tabs[0]));
    g_ntabs--;
    if (g_active > idx)
        g_active--;
    else if (g_active >= g_ntabs && g_ntabs)
        g_active = g_ntabs - 1;
    if (g_ntabs == 0) {
        zwb_new_tab("about:home");
        return;
    }
    zwb_sync_chrome();
    zwb_fix_chrome();
    zd_chrome_select(&g_chrome, (uint32_t)g_active);
    zd_chrome_set_url(&g_chrome, g_tabs[g_active].url);
    zwb_invalidate();
}

/* ---- painting ------------------------------------------------------- */

static void zwb_paint_all(void) {
    struct zwb_tab *t;
    struct zd_rect c, full;

    if (!g_pixels)
        return;
    full.x = 0; full.y = 0; full.w = g_w; full.h = g_h;
    g_bm.pixels = g_pixels;
    g_bm.width = g_w;
    g_bm.height = g_h;
    g_bm.stride_px = g_w;

    zd_draw_clear(&g_bm, g_wtheme.bg);

    /* browser chrome (tabs + omnibox + content surface) */
    zd_chrome_paint(&g_chrome, &g_bm, &g_theme);

    /* nav buttons in front of the omnibox */
    {
        struct zwb_tab *at = &g_tabs[g_active];
        int can_back = at->back_n > 0, can_fwd = at->fwd_n > 0;
        uint32_t dim = 0x00b0b0b0, on = 0x00404040;
        zd_draw_fill_rect(&g_bm, g_btn_back, 0x00f3f3f3);
        zd_draw_fill_rect(&g_bm, g_btn_fwd, 0x00f3f3f3);
        zd_draw_fill_rect(&g_bm, g_btn_reload, 0x00f3f3f3);
        zd_draw_text(&g_bm, g_btn_back.x + 11, g_btn_back.y + 6, "<",
                     can_back ? on : dim, 2);
        zd_draw_text(&g_bm, g_btn_fwd.x + 11, g_btn_fwd.y + 6, ">",
                     can_fwd ? on : dim, 2);
        zd_draw_text(&g_bm, g_btn_reload.x + 9, g_btn_reload.y + 6, "R",
                     on, 2);
    }

    /* web content: painted into a VIEW that starts at the content rect
     * (this used to paint at the window origin, covering the toolbar) */
    t = &g_tabs[g_active];
    c = g_chrome.content;
    if (t->used && t->loaded) {
        struct zd_bitmap view;
        view.pixels = g_pixels + (size_t)c.y * (size_t)g_w + (size_t)c.x;
        view.width = c.w;
        view.height = c.h;
        view.stride_px = g_w;
        zd_draw_clear(&view, g_wtheme.bg);
        zd_weblayout_paint(&t->lo, &view, t->scroll, &g_wtheme);
    }

    /* status bar */
    {
        struct zd_rect sb;
        sb.x = 0; sb.y = g_h - ZWB_STATUS_H; sb.w = g_w; sb.h = ZWB_STATUS_H;
        zd_draw_fill_rect(&g_bm, sb, 0x00f0f0f0);
        zd_draw_text(&g_bm, 8, sb.y + 4,
                     g_hover_url[0] ? g_hover_url : g_status,
                     0x00303030, 1);
    }
}

/* ---- chrome geometry ------------------------------------------------ */

/* zd_chrome_layout() resets these rects, so re-apply after every call
 * (including the ones inside add_tab / close_tab). */
static void zwb_fix_chrome(void) {
    zd_chrome_layout(&g_chrome);
    /* nav buttons in front of the omnibox */
    g_chrome.omnibox.x += (ZWB_BTN_W + 4) * 3 + 8;
    g_chrome.omnibox.w -= (ZWB_BTN_W + 4) * 3 + 8;
    g_btn_back.x = 12; g_btn_back.y = g_chrome.omnibox.y;
    g_btn_back.w = ZWB_BTN_W; g_btn_back.h = g_chrome.omnibox.h;
    g_btn_fwd = g_btn_back; g_btn_fwd.x += ZWB_BTN_W + 4;
    g_btn_reload = g_btn_back; g_btn_reload.x += (ZWB_BTN_W + 4) * 2;
    /* reserve status bar */
    g_chrome.content.h -= ZWB_STATUS_H;
}

static void zwb_layout_chrome(void) {
    struct zd_rect win;
    win.x = 0; win.y = 0; win.w = g_w; win.h = g_h;
    {
        static int inited;
        if (!inited) {
            zd_chrome_init(&g_chrome, win);
            inited = 1;
        } else {
            /* resize: preserve tabs, active tab and typed URL (this
             * used to wipe the address bar on every window resize) */
            char url[512];
            uint32_t i;
            int editing = g_chrome.editing;
            snprintf(url, sizeof(url), "%s", g_chrome.url);
            zd_chrome_init(&g_chrome, win);
            for (i = 0; i < (uint32_t)g_ntabs; ++i)
                zd_chrome_add_tab(&g_chrome, g_tabs[i].label);
            g_chrome.active = (uint32_t)g_active;
            zd_chrome_select(&g_chrome, (uint32_t)g_active);
            zd_chrome_set_url(&g_chrome, url);
            g_chrome.editing = editing;
        }
    }
    zwb_sync_chrome();
    zwb_fix_chrome();
}

static void zwb_resize(int w, int h) {
    int i;
    if (w < 200) w = 200;
    if (h < 150) h = 150;
    if (w > 2560) w = 2560;
    if (h > 1600) h = 1600;
    g_w = w; g_h = h;
    free(g_pixels);
    g_pixels = (uint32_t *)malloc((size_t)g_w * g_h * 4);
    zwb_layout_chrome();
    for (i = 0; i < g_ntabs; ++i)
        if (g_tabs[i].used && g_tabs[i].loaded)
            zwb_layout_content(&g_tabs[i]);
}

/* ---- link hit testing ----------------------------------------------- */

static int32_t zwb_link_at(int x, int y, const char **href) {
    struct zwb_tab *t = &g_tabs[g_active];
    int32_t node;
    struct zd_rect c = g_chrome.content;
    if (!t->used || !t->loaded)
        return -1;
    if (x < c.x || y < c.y || x >= c.x + c.w || y >= c.y + c.h)
        return -1;
    node = zd_weblayout_hit_test(&t->lo, x - c.x, y - c.y + t->scroll, 0);
    if (node < 0)
        return -1;
    if (href) {
        const char *v = NULL;
        if (zd_webdom_attr_get(&t->dom, (uint16_t)node, "href", &v) == 0 && v)
            *href = v;
        else
            *href = NULL;
    }
    return node;
}

/* ---- window --------------------------------------------------------- */

static LRESULT CALLBACK zwb_wndproc(HWND hwnd, UINT msg, WPARAM wp,
                                    LPARAM lp) {
    /* a load is running inside pump_ui(): re-entering would corrupt the
     * shared HTTP engine and body buffer, so ignore input until done */
    if (g_loading && (msg == WM_LBUTTONDOWN || msg == WM_MBUTTONDOWN ||
                      msg == WM_KEYDOWN || msg == WM_CHAR))
        return 0;
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        BITMAPINFO bi;
        zwb_paint_all();
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = g_w;
        bi.bmiHeader.biHeight = -g_h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(dc, 0, 0, g_w, g_h, 0, 0, g_w, g_h, g_pixels, &bi,
                      DIB_RGB_COLORS, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        /* pump page JavaScript timers (setTimeout) */
        if (!g_loading && zwjs_active() && g_tabs[g_active].used &&
            g_tabs[g_active].loaded == 1) {
            struct zwb_tab *t = &g_tabs[g_active];
            int fired = zwjs_pump_timers(&t->dom);
            if (fired > 0) {
                zwb_js_apply(g_active, 1);
                zwb_invalidate();
            } else if (zcanvas_take_dirty()) {
                zwb_invalidate(); /* a <canvas> redrew (game animation) */
            } else if (zimgstore_anim_tick(now_ms())) {
                zwb_invalidate(); /* an animated GIF advanced a frame */
            } else if (zimgstore_take_dirty()) {
                zwb_invalidate(); /* an image finished decoding */
            }
        }
        return 0;
    case WM_SIZE:
        if (LOWORD(lp) > 0 && HIWORD(lp) > 0)
            zwb_resize(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_MOUSEWHEEL: {
        struct zwb_tab *t = &g_tabs[g_active];
        int32_t d = -(int)(short)HIWORD(wp) / 2;
        t->scroll += d;
        {
            int32_t ch = zd_weblayout_content_height(&t->lo);
            if (t->scroll > ch - g_chrome.content.h)
                t->scroll = ch - g_chrome.content.h;
            if (t->scroll < 0)
                t->scroll = 0;
        }
        zwb_invalidate();
        return 0;
    }
    case WM_MOUSEMOVE: {
        int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
        const char *href = NULL;
        if (zwb_link_at(x, y, &href) >= 0 && href) {
            if (strcmp(g_hover_url, href)) {
                snprintf(g_hover_url, sizeof(g_hover_url), "%s", href);
                zwb_invalidate();
            }
        } else if (g_hover_url[0]) {
            g_hover_url[0] = 0;
            zwb_invalidate();
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
        uint32_t hidx = 0;
        if (x >= g_btn_back.x && x < g_btn_back.x + g_btn_back.w &&
            y >= g_btn_back.y && y < g_btn_back.y + g_btn_back.h) {
            zwb_go_back();
            return 0;
        }
        if (x >= g_btn_fwd.x && x < g_btn_fwd.x + g_btn_fwd.w &&
            y >= g_btn_fwd.y && y < g_btn_fwd.y + g_btn_fwd.h) {
            zwb_go_fwd();
            return 0;
        }
        if (x >= g_btn_reload.x && x < g_btn_reload.x + g_btn_reload.w &&
            y >= g_btn_reload.y && y < g_btn_reload.y + g_btn_reload.h) {
            zwb_navigate(g_active, g_tabs[g_active].url, 0);
            return 0;
        }
        {
            enum zd_chrome_hit h = zd_chrome_hit_test(&g_chrome, x, y, &hidx);
            if (h == ZCHROME_HIT_TAB) {
                if ((int)hidx < g_ntabs)
                    zwb_select_tab((int)hidx);
                return 0;
            }
            if (h == ZCHROME_HIT_NEW_TAB) {
                zwb_new_tab("about:home");
                return 0;
            }
            if (h == ZCHROME_HIT_OMNIBOX) {
                g_chrome.editing = 1;
                g_chrome.cursor = g_chrome.url_len;
                g_selall = 1; /* first keystroke replaces the URL (Chrome) */
                zwb_status("Type address or search, then press Enter");
                zwb_invalidate();
                return 0;
            }
            if (h == ZCHROME_HIT_CONTENT) {
                const char *href = NULL;
                int32_t lnode;
                if (zwb_video_click_at(x, y))
                    return 0;
                lnode = zwb_link_at(x, y, &href);
                /* JS onclick handlers get the click first */
                if (lnode >= 0 && zwjs_active() &&
                    zwjs_click(&g_tabs[g_active].dom, lnode)) {
                    zwb_js_apply(g_active, 1);
                    zwb_invalidate();
                    return 0;
                }
                if (lnode >= 0 && href && href[0])
                    zwb_navigate(g_active, href, 1);
                else if (g_chrome.editing) {
                    g_chrome.editing = 0;
                    g_selall = 0;
                    zd_chrome_set_url(&g_chrome, g_tabs[g_active].url);
                    zwb_invalidate();
                }
                return 0;
            }
        }
        return 0;
    }
    case WM_MBUTTONDOWN: {
        int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
        const char *href = NULL;
        uint32_t hidx = 0;
        if (zd_chrome_hit_test(&g_chrome, x, y, &hidx) == ZCHROME_HIT_TAB) {
            if ((int)hidx < g_ntabs)
                zwb_close_tab((int)hidx); /* middle-click closes a tab */
            return 0;
        }
        if (zwb_link_at(x, y, &href) >= 0 && href && href[0]) {
            static char abs[1024];
            zwb_resolve(g_tabs[g_active].url, href, abs, sizeof(abs));
            zwb_new_tab(abs);
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (!g_loading && zwjs_active() && g_tabs[g_active].used &&
            g_tabs[g_active].loaded == 1 && !g_chrome.editing) {
            int kr = zwjs_key((int)wp);
            if (kr > 0) {
                if (kr == 2)
                    zwb_js_apply(g_active, 1);
                zwb_invalidate();
                return 0;
            }
        }
        struct zwb_tab *t = &g_tabs[g_active];
        int ctrl = GetKeyState(VK_CONTROL) < 0;
        int alt = GetKeyState(VK_MENU) < 0;
        if (g_chrome.editing) {
            if (ctrl && (wp == 'A' || wp == 'L')) {
                g_selall = 1;
                zwb_status("Address selected");
                zwb_invalidate();
                return 0;
            }
#ifndef ZWB_TEST_SIM
            if (ctrl && wp == 'V' && OpenClipboard(hwnd)) {
                HANDLE h = GetClipboardData(CF_TEXT);
                const char *p = h ? (const char *)GlobalLock(h) : NULL;
                if (p) {
                    if (g_selall)
                        zd_chrome_set_url(&g_chrome, "");
                    g_selall = 0;
                    g_chrome.editing = 1;
                    for (; *p && *p != '\r' && *p != '\n'; ++p)
                        if (*p >= 32 && *p < 127)
                            zd_chrome_omnibox_char(&g_chrome, *p);
                    GlobalUnlock(h);
                }
                CloseClipboard();
                zwb_invalidate();
                return 0;
            }
#endif
            if (wp == VK_RETURN) {
                char u[1024];
                zwb_omnibox_url(g_chrome.url, u, sizeof(u));
                g_chrome.editing = 0;
                g_selall = 0;
                if (u[0])
                    zwb_navigate(g_active, u, 1);
                else
                    zwb_invalidate();
                return 0;
            }
            if (wp == VK_ESCAPE) {
                g_chrome.editing = 0;
                g_selall = 0;
                zd_chrome_set_url(&g_chrome, t->url);
                zwb_invalidate();
                return 0;
            }
            /* backspace is handled in WM_CHAR (8) only: doing it in
             * both places deleted two characters per keypress */
            return 0;
        }
        if (ctrl && wp == 'L') {
            g_chrome.editing = 1;
            g_chrome.cursor = g_chrome.url_len;
            g_selall = 1;
            zwb_status("Type address or search, then press Enter");
            zwb_invalidate();
            return 0;
        }
        if (ctrl && wp == 'D') {
            zwb_bookmark_add(t->url);
            return 0;
        }
        if (ctrl && wp == 'H') {
                zwb_navigate(g_active, "about:history", 1);
                return 0;
            }
            if (ctrl && wp == 'J') {
                zwb_navigate(g_active, "about:downloads", 1);
                return 0;
            }
            if (ctrl && wp == 'B') {
            zwb_navigate(g_active, "about:bookmarks", 1);
            return 0;
        }
        if (ctrl && (wp == VK_OEM_PLUS || wp == VK_ADD ||
                     wp == VK_OEM_MINUS || wp == VK_SUBTRACT)) {
            int i, d = (wp == VK_OEM_PLUS || wp == VK_ADD) ? 1 : -1;
            if (g_zoom + d >= 1 && g_zoom + d <= 4) {
                g_zoom += d;
                for (i = 0; i < g_ntabs; ++i)
                    if (g_tabs[i].used && g_tabs[i].loaded)
                        zwb_layout_content(&g_tabs[i]);
                zwb_invalidate();
            }
            return 0;
        }
        if (ctrl && wp == 'T') {
            zwb_new_tab("about:home");
            return 0;
        }
        if (ctrl && wp == 'W') {
            zwb_close_tab(g_active);
            return 0;
        }
        if (ctrl && wp == VK_TAB) {
            int i;
            for (i = 1; i <= g_ntabs; ++i) {
                int n = (g_active + i) % g_ntabs;
                if (g_tabs[n].used) {
                    zwb_select_tab(n);
                    break;
                }
            }
            return 0;
        }
        if (alt && wp == VK_LEFT) { zwb_go_back(); return 0; }
        if (alt && wp == VK_RIGHT) { zwb_go_fwd(); return 0; }
        if (wp == VK_F5) {
            zwb_navigate(g_active, t->url, 0);
            return 0;
        }
        {
            int32_t page = g_chrome.content.h - 32;
            if (page < 64) page = 64;
            switch (wp) {
            case VK_UP: t->scroll -= 48; break;
            case VK_DOWN: t->scroll += 48; break;
            case VK_PRIOR: t->scroll -= page; break;
            case VK_NEXT: t->scroll += page; break;
            case VK_HOME: t->scroll = 0; break;
            case VK_END: t->scroll = 1 << 28; break;
            default: return 0;
            }
            {
                int32_t ch = zd_weblayout_content_height(&t->lo);
                if (t->scroll > ch - g_chrome.content.h)
                    t->scroll = ch - g_chrome.content.h;
                if (t->scroll < 0)
                    t->scroll = 0;
            }
            zwb_invalidate();
        }
        return 0;
    }
    case WM_CHAR: {
        if (g_chrome.editing) {
            char ch = (char)wp;
            if (g_selall && (ch == 8 || (ch >= 32 && ch < 127))) {
                /* first keystroke replaces the whole URL (Chrome) */
                zd_chrome_set_url(&g_chrome, "");
                g_chrome.editing = 1;
                g_selall = 0;
            }
            if (ch == 8) {
                zd_chrome_omnibox_backspace(&g_chrome);
                zwb_invalidate();
            } else if (ch >= 32 && ch < 127) {
                zd_chrome_omnibox_char(&g_chrome, ch);
                zwb_invalidate();
            }
        }
        return 0;
    }
    case WM_DESTROY:
#ifndef ZWB_TEST_SIM
        KillTimer(hwnd, 1);
#endif
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ---- install / uninstall support (used by ZeroBrowserSetup) -------- */

static void zwb_install_dir(char *out, size_t cap) {
#ifdef ZWB_TEST_SIM
    snprintf(out, cap, ".\\ZeroBrowser");
#else
    char base[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base));
    if (n == 0 || n >= sizeof(base))
        n = GetEnvironmentVariableA("APPDATA", base, sizeof(base));
    snprintf(out, cap, "%s\\ZeroBrowser", n ? base : ".");
#endif
}

static int zwb_do_uninstall(void) {
    char dir[MAX_PATH], path[MAX_PATH], desk[MAX_PATH], start[MAX_PATH];
#ifdef ZWB_TEST_SIM
    (void)dir; (void)path; (void)desk; (void)start;
    return 0;
#else
    zwb_install_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s\\ZeroBrowser.exe", dir);
    DeleteFileA(path);
    snprintf(path, sizeof(path), "%s\\ZeroBrowser.exe.manifest", dir);
    DeleteFileA(path);
    RemoveDirectoryA(dir);
    {
        DWORD n = GetEnvironmentVariableA("USERPROFILE", desk, sizeof(desk));
        snprintf(path, sizeof(path), "%s\\Desktop\\ZeroBrowser.lnk",
                 n ? desk : ".");
        DeleteFileA(path);
        n = GetEnvironmentVariableA("APPDATA", start, sizeof(start));
        snprintf(path, sizeof(path),
                 "%s\\Microsoft\\Windows\\Start Menu\\Programs\\ZeroBrowser.lnk",
                 n ? start : ".");
        DeleteFileA(path);
    }
    RegDeleteKeyA(HKEY_CURRENT_USER,
                  "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZeroBrowser");
    MessageBoxA(NULL, "ZeroBrowser uninstall ho gaya. Dhanyavaad!",
                "ZeroBrowser", MB_OK | MB_ICONINFORMATION);
    return 0;
#endif
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmdline, int show) {
    WNDCLASSA wc;
    HWND hwnd;
#ifndef ZWB_TEST_SIM
    MSG msg;
    const char *start = NULL;
    static char start_url[1024];
#endif
    (void)hp;
    (void)show;

    if (cmdline && strstr(cmdline, "--uninstall"))
        return zwb_do_uninstall();

    g_theme = zd_theme_make(ZD_THEME_LIGHT);
    g_wtheme.bg = 0x00ffffff;
    g_wtheme.fg = 0x001b1f24;
    g_wtheme.muted = 0x0057606a;
    g_wtheme.link = 0x000969da;
    g_wtheme.accent = 0x00cf222e;
    g_wtheme.border = 0x00d0d7de;
    g_wtheme.fill = 0x00f6f8fa;

    zwb_net_init(&g_net, zwb_ca_pool, zwb_ca_len);
    zd_webhttp_init(&g_http, zwb_http_connect, zwb_http_read, zwb_http_write,
                    zwb_http_close, zwb_http_resolve, &g_net);
    zd_webhttp_set_connect_ex(&g_http, zwb_http_connect_ex);
    zd_cookiejar_init(&g_cookies, 0);
    zd_webhttp_set_cookie_jar(&g_http, &g_cookies);
    zcanvas_init_all();
    zimgstore_init_all();
    zwb_widevine_init();
    zwb_video_init(); /* quartz.dll DirectShow for <video> playback */ /* loads Google's widevinecdm.dll when Chrome is
                          * installed; navigator.requestMediaKeySystemAccess
                          * then advertises Widevine to pages */
    zwjs_cdm_probe_host = zwb_widevine_available() ? 1 : 0;

#ifndef ZWB_TEST_SIM
    /* optional command-line start page: URL or .html file */
    if (cmdline && cmdline[0]) {
        while (cmdline[0] == ' ')
            cmdline++;
        snprintf(start_url, sizeof(start_url), "%s", cmdline);
        {
            char *q = start_url;
            if (q[0] == '"') {
                q++;
                q[strcspn(q, "\"")] = 0;
            }
            start = q;
        }
        if (start && !zwb_is_abs(start)) {
            FILE *f = fopen(start, "rb");
            if (f) {
                size_t n = fread(g_body, 1, ZWB_BODY - 1, f);
                fclose(f);
                g_body[n] = 0;
                g_ntabs = 1;
                memset(&g_tabs[0], 0, sizeof(g_tabs[0]));
                g_tabs[0].used = 1;
                g_tabs[0].loaded = 1;
                snprintf(g_tabs[0].url, sizeof(g_tabs[0].url), "file://%s",
                         start);
                snprintf(g_tabs[0].label, sizeof(g_tabs[0].label), "local");
                {
                    int done = 0, rc;
                    zd_webdom_init(&g_tabs[0].dom);
                    while (!done) {
                        rc = zd_webdom_parse(&g_tabs[0].dom,
                                             (const char *)g_body,
                                             (uint32_t)n, 65536);
                        if (rc < 0)
                            break;
                        done = rc;
                    }
                }
                start = "local-file-loaded";
            }
        }
    }
#endif

    g_pixels = (uint32_t *)malloc((size_t)g_w * g_h * 4);
    zwb_layout_chrome();

#ifndef ZWB_TEST_SIM
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = zwb_wndproc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "ZeroBrowserWnd";
    RegisterClassA(&wc);
    hwnd = CreateWindowA("ZeroBrowserWnd", "ZeroBrowser",
                         WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT,
                         CW_USEDEFAULT, 1064, 800, NULL, NULL, hi, NULL);
    g_hwnd = hwnd;
    if (!hwnd) {
        char err[128];
        snprintf(err, sizeof(err),
                 "Window ban nahi paya (error %lu). Koi antivirus rok raha "
                 "hai?", (unsigned long)GetLastError());
        MessageBoxA(NULL, err, "ZeroBrowser", MB_OK | MB_ICONERROR);
        return 1;
    }
    zwb_resize(1024, 730);
    SetTimer(hwnd, 1, 120, NULL); /* page JavaScript timers */

    if (g_ntabs == 0)
        zwb_new_tab(start ? start : "about:home");
    else {
        g_active = 0;
        zwb_sync_chrome();
        zd_chrome_set_url(&g_chrome, g_tabs[0].url);
        zwb_layout_content(&g_tabs[0]);
    }
    if (start && strcmp(start, "local-file-loaded") && g_ntabs <= 1 &&
        !g_tabs[0].url[0])
        zwb_navigate(0, start, 1);

    while (GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return (int)msg.wParam;
#else
    (void)wc; (void)hwnd;
    zwb_resize(1024, 730);
    if (g_ntabs == 0)
        zwb_new_tab("about:home");
    return 0;
#endif
}
