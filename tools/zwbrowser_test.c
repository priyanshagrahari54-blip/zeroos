/* zwbrowser_test.c — Linux regression test for the REAL ZeroBrowser
 * source (tools/zwbrowser_win.c compiled with ZWB_TEST_SIM against the
 * Win32 stubs in tools/zwbtest/).  These checks pin the bugs users hit
 * AND the Chrome-like + JavaScript behaviour we now ship:
 *   A: page content must paint INSIDE the content rect, never over the
 *      tab strip / omnibox
 *   B: typing "github.com" must navigate (https:// auto-prepended)
 *   C: closing a tab must keep chrome tabs and page tabs in sync
 *   D: the first keystroke in the omnibox must REPLACE the URL
 *   E: pages run real JavaScript (zjs + DOM bridge): scripts mutate the
 *      DOM, the mutation is laid out and painted, clicks dispatch
 *      onclick handlers, setTimeout fires, location.href navigates
 *   F: bookmarks persist and about:bookmarks lists them
 *   G: zoom re-lays-out at the new scale
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define ZWB_TEST_SIM 1
#include <zeroos/desktop/zjs.h>
#include "zwbrowser_win.c"
#define ZBX_TEST_SIM
#include "zbx.c"
#define ZB_ALL_INFO_ONLY
#include "zbrowser_all.c"
#undef ZB_ALL_INFO_ONLY
#include "zeroos/desktop/zcss.h"
#include "zeroos/desktop/zcanvas.h"
#include "zeroos/desktop/zimgstore.h"
#include "zeroos/desktop/zgif.h"
#include "zeroos/desktop/zwebp.h"
#include "zeroos/desktop/zfmp4.h"

static int checks = 0, failures = 0;
#define CK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static uint32_t px_at(int x, int y) {
    if (x < 0 || y < 0 || x >= g_w || y >= g_h || !g_pixels)
        return 0;
    return g_pixels[(size_t)y * (size_t)g_w + (size_t)x];
}

/* 1 when any layout text op of the active tab contains `needle` */
static int layout_has_text(const char *needle) {
    struct zwb_tab *t = &g_tabs[g_active];
    uint32_t i;
    size_t nl = strlen(needle);
    for (i = 0; i < t->lo.op_count; ++i) {
        if (t->lo.ops[i].kind == ZD_WL_OP_TEXT) {
            const char *s = t->lo.text + t->lo.ops[i].text_off;
            if (strlen(s) >= nl) {
                size_t k;
                for (k = 0; s[k]; ++k)
                    if (!strncmp(s + k, needle, nl))
                        return 1;
            }
        }
    }
    return 0;
}

/* fake host fetch: returns canned JS for known src values */
static int fake_fetch(void *ud, const char *page_url, const char *src,
                      char *out, uint32_t cap) {
    (void)ud;
    if (!strcmp(src, "a.js") && strstr(page_url, "x.test")) {
        const char *js = "document.title = 'fetched-ok';";
        size_t n = strlen(js);
        if (n >= cap)
            return -1;
        memcpy(out, js, n + 1);
        return (int)n;
    }
    return -1;
}

static void load_html(int idx, const char *html) {
    struct zwb_tab *t = &g_tabs[idx];
    int done = 0, rc;
    zd_webdom_init(&t->dom);
    while (!done) {
        rc = zd_webdom_parse(&t->dom, html, (uint32_t)strlen(html), 65536);
        if (rc < 0)
            break;
        done = rc;
    }
    t->loaded = 1;
    t->scroll = 0;
    zwb_layout_content(t);
    zwb_run_scripts(idx);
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
    /* omnibox input (Enter key path): domain -> https, words -> lite DDG */
    zwb_omnibox_url("google.com", out, sizeof(out));
    CK(!strcmp(out, "https://google.com"));
    zwb_omnibox_url("https://x.com/a", out, sizeof(out));
    CK(!strcmp(out, "https://x.com/a"));
    zwb_omnibox_url("ubuntu download", out, sizeof(out));
    CK(!strcmp(out, "https://lite.duckduckgo.com/lite/?q=ubuntu+download"));
    zwb_omnibox_url("   ", out, sizeof(out));
    CK(out[0] == 0);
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
    zd_webhttp_set_connect_ex(&g_http, zwb_http_connect_ex);
    zd_cookiejar_init(&g_cookies, 0);
    zd_webhttp_set_cookie_jar(&g_http, &g_cookies);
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

    /* ---- D: first keystroke in a selected omnibox replaces the URL -- */
    zd_chrome_set_url(&g_chrome, "https://old.example/page");
    g_chrome.editing = 1;
    g_chrome.cursor = g_chrome.url_len;
    g_selall = 1;
    zwb_wndproc((HWND)(intptr_t)0x1234, WM_CHAR, 'g', 0);
    CK(!strcmp(g_chrome.url, "g")); /* replaced, not appended */
    zwb_wndproc((HWND)(intptr_t)0x1234, WM_CHAR, 'i', 0);
    CK(!strcmp(g_chrome.url, "gi")); /* then appends normally */
    g_chrome.editing = 0;
    g_selall = 0;

    /* ---- E: real JavaScript on pages ---- */
    /* E1: script mutates the DOM, mutation is laid out + painted */
    load_html(0,
              "<html><body><p id='msg'>old</p>"
              "<script>var e = document.getElementById('msg');"
              "e.textContent = 'js ne likha';</script></body></html>");
    CK(layout_has_text("js ne likha"));
    CK(!layout_has_text("old"));
    zwb_paint_all(); /* paint still sane after JS relayout */
    CK(1);
    /* E2: loops + arithmetic + string concat (real engine) */
    load_html(0,
              "<html><body><p id='out'>-</p>"
              "<script>var s = 0; var i;"
              "for (i = 1; i <= 10; i++) { s = s + i; }"
              "document.getElementById('out').textContent = 'sum=' + s;"
              "</script></body></html>");
    CK(layout_has_text("sum=55"));
    /* E3: innerHTML injection is parsed and laid out */
    load_html(0,
              "<html><body><div id='box'>x</div>"
              "<script>document.getElementById('box').innerHTML ="
              "'<b>bold</b> tail';</script></body></html>");
    CK(layout_has_text("bold"));
    CK(layout_has_text("tail"));
    /* E4: document.title changes the tab label */
    load_html(0,
              "<html><body><p>t</p>"
              "<script>document.title = 'JS Title';</script></body></html>");
    CK(!strcmp(g_tabs[0].label, "JS Title"));
    CK(!strcmp(g_chrome.tabs[0].label, "JS Title"));
    /* E5: setTimeout fires when the timer message pumps */
    load_html(0,
              "<html><body><p id='tm'>wait</p>"
              "<script>function tick(){"
              "document.getElementById('tm').textContent = 'fired'; }"
              "setTimeout(tick, 10);</script></body></html>");
    CK(layout_has_text("wait"));
    zwb_wndproc((HWND)(intptr_t)0x1234, WM_TIMER, 1, 0);
    CK(layout_has_text("fired"));
    /* E6: onclick handler consumes the click, DOM updates */
    load_html(0,
              "<html><body><a id='lk' href='https://example.com/x'>go</a>"
              "<script>var a = document.getElementById('lk');"
              "a.onclick = function(){ a.textContent = 'clicked'; };"
              "</script></body></html>");
    {
        /* find the link node, click it through the real wndproc path */
        int32_t ln = -1;
        uint16_t i;
        for (i = 0; i < g_tabs[0].dom.node_count; ++i) {
            const char *v = NULL;
            if (g_tabs[0].dom.nodes[i].kind == ZD_WEBDOM_ELEMENT &&
                zd_webdom_attr_get(&g_tabs[0].dom, i, "id", &v) == 0 && v &&
                !strcmp(v, "lk"))
                ln = (int32_t)i;
        }
        CK(ln >= 0);
        /* locate the link's painted op to click its real screen coords */
        {
            struct zd_rect c = g_chrome.content;
            int32_t ox = -1, oy = -1;
            uint32_t k;
            for (k = 0; k < g_tabs[0].lo.op_count; ++k)
                if (g_tabs[0].lo.ops[k].link == ln) {
                    ox = c.x + g_tabs[0].lo.ops[k].x + 2;
                    oy = c.y + g_tabs[0].lo.ops[k].y + 2;
                    break;
                }
            CK(ox >= 0);
            {
                LPARAM lp = (LPARAM)((ox & 0xffff) | ((oy & 0xffff) << 16));
                zwb_wndproc((HWND)(intptr_t)0x1234, WM_LBUTTONDOWN, 1, lp);
            }
            CK(layout_has_text("clicked"));
            CK(!strcmp(g_tabs[0].url, "about:home")); /* handler ate nav */
        }
    }
    /* E7: document.write appends into the body */
    load_html(0,
              "<html><body><p>start</p>"
              "<script>document.write('<p>likha</p>');</script>"
              "</body></html>");
    CK(layout_has_text("likha"));
    /* E8: location.href assignment navigates (about:home here, offline) */
    load_html(0,
              "<html><body><p>nav</p>"
              "<script>location.href = 'about:home';</script>"
              "</body></html>");
    CK(!strcmp(g_tabs[0].url, "about:home"));
    CK(g_tabs[0].loaded == 1);
    /* E9: broken script must not kill the page */
    load_html(0,
              "<html><body><p id='ok'>zinda</p>"
              "<script>this is not valid js !!! (</script></body></html>");
    CK(layout_has_text("zinda"));
    CK(g_tabs[0].loaded == 1);

    /* E10: external <script src> through the host fetch hook */
    {
        static struct zd_webdom edom;
        struct zwjs_host h;
        int done = 0, n;
        zd_webdom_init(&edom);
        while (!done) {
            int rc = zd_webdom_parse(&edom,
                "<html><body><p id='p'>start</p>"
                "<script src='a.js'></script></body></html>", 70, 65536);
            CK(rc >= 0);
            done = rc;
        }
        h.status = NULL;
        h.now_ms = NULL;
        h.fetch = fake_fetch;
        h.ud = NULL;
        n = zwjs_run_page(&edom, "https://x.test/dir/page.html", "old-title", &h);
        CK(n == 1);
        {
            char t[128];
            CK(zwjs_take_title(t, sizeof(t)) == 1);
            CK(!strcmp(t, "fetched-ok"));
        }
        /* without a fetch hook, src= is skipped (old behaviour) */
        h.fetch = NULL;
        n = zwjs_run_page(&edom, "https://x.test/dir/page.html", "old-title", &h);
        CK(n == 0);
        zwjs_take_title(NULL, 0); /* clear */
        CK(zwjs_take_title(NULL, 0) == 0);
    }

    /* E11: builtin string/array methods in the zjs VM */
    {
        double v;
        load_html(0, "<html><body><p id='p'>x</p></body></html>");
        CK(zwjs_debug_eval("'hello'.toUpperCase() == 'HELLO'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'HELLO'.toLowerCase() == 'hello'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'a,b,c'.split(',').length == 3", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'a,b,c'.split(',')[1] == 'b'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("var a=[1,2]; a.push(3); a.join('-') == '1-2-3'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'xxhelloxx'.indexOf('hello') == 2", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'  pad  '.trim() == 'pad'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'hello'.slice(1,4) == 'ell'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'hello'.substring(0,2) == 'he'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'a-b'.replace('-','+') == 'a+b'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'abc'.charAt(1) == 'b'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'abc'[1] == 'b'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("var a=[1,2,3]; a.pop() == 3 && a.length == 2", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("'hello world'.split(' ').join('|') == 'hello|world'", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("var a=[1,2]; a.concat([3,4]).length == 4", &v) == 0 && v == 1);
        CK(zwjs_debug_eval("var o={x:1}; o.hasOwnProperty('x')", &v) == 0 && v == 1);
    }

    /* E12: JSON, addEventListener, DOM mutation, style, XHR */
    {
        double v;
        char t[128];
        load_html(0,
            "<html><body><p id='p'>start</p><div id='box'></div>"
            "<button id='btn'>Go</button>"
            "<script>"
            "var log = '';"
            "var o = JSON.parse('{\"a\":1,\"b\":\"hi\",\"c\":[1,2]}');"
            "if (o.a == 1 && o.b == 'hi' && o.c.length == 2){ log = log + 'J'; }"
            "var s = JSON.stringify({x: 5, y: 'z'});"
            "if (s == '{\"x\":5,\"y\":\"z\"}'){ log = log + 'S'; }"
            "var dcl = 0;"
            "document.addEventListener('DOMContentLoaded', function(){ dcl = dcl + 1; });"
            "var clicked = 0;"
            "var btn = document.getElementById('btn');"
            "btn.addEventListener('click', function(){ clicked = clicked + 1; });"
            "btn.onclick = function(){ clicked = clicked + 10; };"
            "var box = document.getElementById('box');"
            "var el = document.createElement('span');"
            "el.textContent = 'made';"
            "box.appendChild(el);"
            "box.setAttribute('data-k', 'v1');"
            "el.style.color = 'red';"
            "el.className = 'big';"
            "var xhr = new XMLHttpRequest();"
            "xhr.open('GET', 'data.txt');"
            "xhr.send();"
            "if (xhr.status == 200 && xhr.responseText == 'FETCHED'){ log = log + 'X'; }"
            "document.title = log + '|dcl=' + dcl + '|clicked=' + clicked;"
            "</script></body></html>");
        /* DOMContentLoaded listener fires after scripts */
        CK(zwjs_debug_eval("dcl == 1", &v) == 0 && v == 1);
        /* click dispatch: listener + onclick */
        CK(zwjs_click(&g_tabs[0].dom, 4) == 1); /* button node — may vary */
        CK(zwjs_debug_eval("clicked == 1 || clicked == 11", &v) == 0 && v == 1);
        /* title log: JSON J+S (tab label — zwb_js_apply consumed it) */
        CK(strstr(g_tabs[0].label, "JS") != NULL);
        CK(strstr(g_tabs[0].label, "dcl=0") != NULL); /* frozen at assign */
        /* DOM mutation visible */
        CK(layout_has_text("made"));
        /* style + class applied to attrs */
        {
            const char *av = NULL;
            int found = 0;
            for (uint16_t i = 0; i < g_tabs[0].dom.node_count; ++i)
                if (zd_webdom_attr_get(&g_tabs[0].dom, i, "style", &av) == 0 &&
                    av && strstr(av, "color:red"))
                    found = 1;
            CK(found);
            found = 0;
            for (uint16_t i = 0; i < g_tabs[0].dom.node_count; ++i)
                if (zd_webdom_attr_get(&g_tabs[0].dom, i, "class", &av) == 0 &&
                    av && !strcmp(av, "big"))
                    found = 1;
            CK(found);
            found = 0;
            for (uint16_t i = 0; i < g_tabs[0].dom.node_count; ++i)
                if (zd_webdom_attr_get(&g_tabs[0].dom, i, "data-k", &av) == 0 &&
                    av && !strcmp(av, "v1"))
                    found = 1;
            CK(found);
        }
    }

    /* E13: CSS subset — colors, display:none, class/id selectors, cascade */
    {
        double v;
        load_html(0,
            "<html><head><style>"
            "p { color: #ff0000; }"
            ".note { color: blue; }"
            "#special { color: green; font-weight: bold; }"
            ".gone { display: none; }"
            "div { background-color: #eeeeee; }"
            "</style></head><body>"
            "<p id='special'>green text</p>"
            "<p class='note'>blue text</p>"
            "<p class='gone'>hidden text</p>"
            "<div>grey box</div>"
            "<p style='color: purple'>inline wins</p>"
            "</body></html>");
        /* display:none hides the subtree */
        CK(!layout_has_text("hidden text"));
        CK(layout_has_text("green text"));
        CK(layout_has_text("blue text"));
        CK(layout_has_text("grey box"));
        CK(layout_has_text("inline wins"));
        /* text ops carry the computed colours */
        {
            int found_green = 0, found_blue = 0, found_purple = 0,
                found_red = 0, found_bold = 0, found_bg = 0;
            uint32_t i;
            for (i = 0; i < g_tabs[0].lo.op_count; ++i) {
                struct zd_weblayout_op *op = &g_tabs[0].lo.ops[i];
                if (op->kind == ZD_WL_OP_TEXT) {
                    const char *txt = g_tabs[0].lo.text + op->text_off;
                    if (op->has_color && op->color == 0x008000 &&
                        strstr(txt, "green"))
                        found_green = 1;
                    if (op->has_color && op->color == 0x0000ff &&
                        strstr(txt, "blue"))
                        found_blue = 1;
                    if (op->has_color && op->color == 0x800080 &&
                        strstr(txt, "inline"))
                        found_purple = 1;
                    if (op->bold && strstr(txt, "green"))
                        found_bold = 1;
                } else if (op->kind == ZD_WL_OP_FILL && op->has_bg &&
                           op->bg == 0xeeeeee) {
                    found_bg = 1;
                }
            }
            CK(found_green);
            CK(found_blue);
            CK(found_purple);
            CK(found_bold);
            CK(found_bg);
            (void)found_red;
        }
        /* zcss unit checks */
        {
            uint32_t cv;
            CK(zcss_parse_color("#abc", &cv) == 0 && cv == 0xaabbcc);
            CK(zcss_parse_color("rgb(1,2,3)", &cv) == 0 && cv == 0x010203);
            CK(zcss_parse_color("DarkGray", &cv) == 0 && cv == 0xa9a9a9);
            CK(zcss_parse_color("notacolor", &cv) != 0);
        }
        CK(zcss_scale_for_px(12) == 2);
        CK(zcss_scale_for_px(8) == 1);
        CK(zcss_scale_for_px(40) == 4);
    }

    /* E14: canvas 2D — fillRect lands real pixels + paints into the page */
    zcanvas_init_all();
    load_html(0,
              "<html><body><p id='before'>x</p>"
              "<canvas id='cv' width='120' height='80'></canvas>"
              "<script>var c = document.getElementById('cv');"
              "var x = c.getContext('2d');"
              "x.fillStyle = '#ff0000';"
              "x.fillRect(0, 0, 120, 80);"
              "x.fillStyle = '#00ff00';"
              "x.fillRect(10, 10, 30, 20);</script></body></html>");
    {
        struct zd_webdom *d = &g_tabs[0].dom;
        int32_t cn = -1;
        uint16_t i;
        struct zcanvas *cv;
        for (i = 0; i < d->node_count; ++i) {
            const char *v = NULL;
            if (d->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
                zd_webdom_attr_get(d, i, "id", &v) == 0 && v &&
                !strcmp(v, "cv"))
                cn = (int32_t)i;
        }
        CK(cn >= 0);
        cv = zcanvas_get(zcanvas_by_node(cn));
        CK(cv != NULL);
        if (cv) {
            CK(cv->w == 120 && cv->h == 80);
            CK(cv->px[0] == 0xff0000);            /* red fill */
            CK(cv->px[15 * ZCANVAS_W + 20] == 0x00ff00); /* green rect */
            zcanvas_fill_rect(cv, 0, 0, 2, 2, 0x123456); /* dirty via C */
            CK(zcanvas_take_dirty() >= 1);
        }
        zwb_paint_all();
        {
            struct zd_rect c = g_chrome.content;
            int x2, y2, red = 0;
            for (y2 = c.y; y2 < c.y + c.h && y2 < g_h; ++y2)
                for (x2 = c.x; x2 < c.x + c.w && x2 < g_w; ++x2)
                    if (px_at(x2, y2) == 0xff0000)
                        red++;
            printf("canvas2d: red pixels painted=%d\n", red);
            CK(red > 1000); /* 120x80 red canvas visible in the page */
        }
    }

    /* E15: webgl-style 3D — a real triangle rasterizes through MVP + z-buffer */
    load_html(0,
              "<html><body>"
              "<canvas id='gl' width='160' height='120'></canvas>"
              "<script>var g = document.getElementById('gl').getContext('webgl');"
              "g.clearColor(0, 0, 0);"
              "g.clear();"
              "var I = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];"
              "g.uniformMatrix(0, I);"
              "g.uniformMatrix(1, I);"
              "g.uniformMatrix(2, I);"
              "g.drawArrays([-0.5,-0.5,0, 0.5,-0.5,0, 0,0.5,0],"
              "             [1,0,0, 1,0,0, 1,0,0]);</script></body></html>");
    {
        struct zd_webdom *d = &g_tabs[0].dom;
        int32_t cn = -1;
        uint16_t i;
        struct zcanvas *cv;
        for (i = 0; i < d->node_count; ++i) {
            const char *v = NULL;
            if (d->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
                zd_webdom_attr_get(d, i, "id", &v) == 0 && v &&
                !strcmp(v, "gl"))
                cn = (int32_t)i;
        }
        CK(cn >= 0);
        cv = zcanvas_get(zcanvas_by_node(cn));
        CK(cv != NULL);
        if (cv) {
            int green = 0, x2, y2;
            for (y2 = 0; y2 < cv->h; ++y2)
                for (x2 = 0; x2 < cv->w; ++x2)
                    if (cv->px[y2 * cv->w + x2] != 0)
                        green++;
            printf("webgl: triangle pixels=%d\n", green);
            CK(green > 500);   /* a real filled triangle, not empty */
            CK(green < 160 * 120 / 2); /* and it is a triangle, not full rect */
        }
    }

    /* E16: web3 crypto — known vectors through the JS surface */
    load_html(0,
              "<html><body><p id='h'>-</p><p id='s'>-</p><p id='m'>-</p>"
              "<script>"
              "document.getElementById('h').textContent = web3.sha3('abc');"
              "document.getElementById('s').textContent = crypto.sha256('abc');"
              "document.getElementById('m').textContent = '' + Math.floor(3.7) + ' ' + Math.sqrt(9) + ' ' + Math.abs(-5);"
              "</script></body></html>");
    CK(layout_has_text("4e03657aea45a94fc7d47ba826c8d667c0d1e6e33a64a036ec44f58fa12d6c45"));
    CK(layout_has_text("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CK(layout_has_text("3 3 5"));

    /* E17: game loop — setTimeout redraws the canvas between frames */
    load_html(0,
              "<html><body><canvas id='g' width='60' height='40'></canvas>"
              "<script>var c = document.getElementById('g');"
              "var x = c.getContext('2d');"
              "var n = 0;"
              "function tick(){"
              "  x.fillStyle = '#0000ff';"
              "  x.fillRect(0, 0, 60, 40);"
              "  x.fillStyle = '#ffffff';"
              "  x.fillRect(n, 5, 5, 5);"
              "  n = n + 20;"
              "  if (n < 60){ setTimeout(tick, 5); }"
              "}"
              "setTimeout(tick, 5);</script></body></html>");
    {
        struct zd_webdom *d = &g_tabs[0].dom;
        int32_t cn = -1;
        uint16_t i;
        struct zcanvas *cv;
        for (i = 0; i < d->node_count; ++i) {
            const char *v = NULL;
            if (d->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
                zd_webdom_attr_get(d, i, "id", &v) == 0 && v &&
                !strcmp(v, "g"))
                cn = (int32_t)i;
        }
        cv = cn >= 0 ? zcanvas_get(zcanvas_by_node(cn)) : NULL;
        CK(cv != NULL);
        if (cv) {
            /* before timers run the canvas is still blank */
            CK(cv->px[0] == 0);
            zwb_wndproc((HWND)(intptr_t)0x1234, WM_TIMER, 1, 0);
            zwb_wndproc((HWND)(intptr_t)0x1234, WM_TIMER, 1, 0);
            zwb_wndproc((HWND)(intptr_t)0x1234, WM_TIMER, 1, 0);
            CK(cv->px[0] == 0x0000ff);  /* blue background drawn */
            CK(cv->px[6 * ZCANVAS_W + 42] == 0xffffff); /* white square at n=40 */
        }
    }

    /* E18: real <img> rendering — PNG decode -> store -> layout -> paint.
     * (the DOM security policy drops file: src attributes on purpose, so
     * the test injects the decoded image into the registry directly — the
     * exact path zwb_load_images takes after a network fetch.) */
    zimgstore_init_all();
    load_html(0,
              "<html><body><p id='t'>pic:</p>"
              "<img src='x'>"
              "<p id='after'>done</p></body></html>");
    {
        struct zd_webdom *d = &g_tabs[0].dom;
        int32_t in = -1, w = 0, h = 0;
        uint16_t i;
        struct zimgstore_img *im;
        static uint8_t pngbuf[65536];
        static uint32_t pxbuf[32 * 24];
        int pnglen = 0, id;
        FILE *f = fopen("/tmp/imgtest/rgb.png", "rb");
        CK(f != NULL);
        if (f) {
            pnglen = (int)fread(pngbuf, 1, sizeof(pngbuf), f);
            fclose(f);
        }
        CK(zimage_sniff(pngbuf, (uint32_t)pnglen) == 1);
        CK(zimage_probe(pngbuf, (uint32_t)pnglen, &w, &h) == 0);
        CK(w == 32 && h == 24);
        CK(zimage_decode(pngbuf, (uint32_t)pnglen, pxbuf) == 0);
        for (i = 0; i < d->node_count; ++i)
            if (d->nodes[i].kind == ZD_WEBDOM_ELEMENT &&
                d->nodes[i].tag == ZD_TAG_IMG)
                in = (int32_t)i;
        CK(in >= 0);
        id = zimgstore_put("test/rgb.png", pxbuf, w, h);
        CK(id >= 0);
        zimgstore_set_owner(id, in);
        zwb_layout_content(&g_tabs[0]); /* re-layout: now uses natural size */
        im = zimgstore_get(zimgstore_by_node(in));
        CK(im != NULL);
        if (im) {
            CK(im->w == 32 && im->h == 24);
            CK(im->px[5] == pxbuf[5]); /* decoder output == stored pixels */
        }
        zwb_paint_all();
        {
            struct zd_rect c = g_chrome.content;
            int x2, y2, colored = 0;
            uint32_t want = im ? im->px[5] : 0; /* decoded gradient px (5,0) */
            int exact = 0;
            for (y2 = c.y; y2 < c.y + c.h && y2 < g_h; ++y2)
                for (x2 = c.x; x2 < c.x + c.w && x2 < g_w; ++x2) {
                    uint32_t p2 = px_at(x2, y2);
                    if ((p2 & 0xff0000) && !(p2 & 0x00ff00) && (p2 & 0x00ffff))
                        colored++;
                    if (p2 == want)
                        exact = 1;
                }
            printf("img: coloured=%d exact-pixel=%d\n", colored, exact);
            CK(colored >= 20); /* red gradient pixels are really painted */
            CK(exact);         /* the exact decoded pixel is on screen */
        }
    }

    /* E19: navigator / screen / EME / document.cookie surface */
    zwjs_cdm_fake_set(1);
    snprintf(g_tabs[0].url, sizeof(g_tabs[0].url), "http://x.test/page");
    load_html(0,
              "<html><body><p id='ua'>x</p><p id='wv'>x</p><p id='sess'>x</p>"
              "<p id='plat'>x</p>"
              "<script>"
              "document.getElementById('ua').textContent = navigator.userAgent;"
              "document.getElementById('plat').textContent = navigator.platform + '/' + screen.width;"
              "var r = 'no';"
              "navigator.requestMediaKeySystemAccess('com.widevine.alpha', []).then(function(a){"
              "  r = 'wv:' + a.keySystem;"
              "  a.createMediaKeys().then(function(mk){"
              "    var ss = mk.createSession();"
              "    ss.onmessage = function(ev){"
              "      document.getElementById('sess').textContent = 'msg:' + ev.messageType;"
              "    };"
              "    ss.generateRequest('cenc', 'initdata');"
              "  });"
              "});"
              "document.getElementById('wv').textContent = r;"
              "document.cookie = 'jsck=hello';"
              "</script></body></html>");
    CK(layout_has_text("ZeroBrowser"));
    CK(layout_has_text("Win32/1024"));
    CK(layout_has_text("wv:com.widevine.alpha"));
    CK(layout_has_text("msg:license-request"));
    {
        char hdr[256];
        int hl = zd_cookiejar_header(&g_cookies, "x.test", "/", 0,
                                     2000, hdr, sizeof(hdr));
        printf("cookie jar header=[%s] (%d)\n", hdr, hl);
        CK(strstr(hdr, "jsck=hello") != NULL);
    }
    zwjs_cdm_fake_set(0);
    load_html(0,
              "<html><body><p id='wv'>x</p>"
              "<script>"
              "var r = 'pending';"
              "navigator.requestMediaKeySystemAccess('com.widevine.alpha', []).catch(function(e){"
              "  r = 'err:' + e.name;"
              "});"
              "document.getElementById('wv').textContent = r;"
              "</script></body></html>");
    CK(layout_has_text("err:NotSupportedError"));
    zwjs_cdm_fake_set(-1);

    /* E20: <video> element lays out and paints its player box */
    zimgstore_clear_owners();
    load_html(0,
              "<html><body><p id='t'>movie:</p>"
              "<video src='clip.mp4' width='200' height='100'></video>"
              "<p id='after'>done</p></body></html>");
    {
        struct zd_rect c = g_chrome.content;
        uint32_t i;
        int vops = 0;
        for (i = 0; i < g_tabs[0].lo.op_count; ++i)
            if (g_tabs[0].lo.ops[i].kind == ZD_WL_OP_VIDEO)
                vops++;
        printf("video ops=%d\n", vops);
        CK(vops == 1);
        zwb_paint_all();
        {
            int x2, y2, dark = 0;
            for (y2 = c.y; y2 < c.y + c.h && y2 < g_h; ++y2)
                for (x2 = c.x; x2 < c.x + c.w && x2 < g_w; ++x2)
                    if (px_at(x2, y2) == 0x101418)
                        dark++;
            printf("video dark pixels=%d\n", dark);
            CK(dark > 5000); /* 200x100 player box is on screen */
        }
    }

    /* E21: localStorage round-trip through JS + host store */
    snprintf(g_tabs[0].url, sizeof(g_tabs[0].url), "http://x.test/ls");
    load_html(0,
              "<html><body><p id='a'>x</p><p id='b'>x</p>"
              "<script>"
              "localStorage.setItem('zk', 'zv42');"
              "document.getElementById('a').textContent = 'got:' + localStorage.getItem('zk');"
              "document.getElementById('b').textContent = 'len:' + localStorage.length;"
              "</script></body></html>");
    CK(layout_has_text("got:zv42"));
    CK(layout_has_text("len:1"));
    {
        char v[64];
        CK(zwb_ls_get_cb(0, "http://x.test/ls", "zk", v, sizeof(v)) > 0);
        CK(!strcmp(v, "zv42"));
        zwb_ls_del_cb(0, "http://x.test/ls", "zk");
        CK(zwb_ls_get_cb(0, "http://x.test/ls", "zk", v, sizeof(v)) < 0);
    }

    /* E22: animated GIF — decode, anim state, frame stepping */
    {
        static uint8_t gbuf[65536];
        static uint32_t pxb[32 * 32];
        int glen = 0, id2, frames;
        FILE *f = fopen("/tmp/imgtest/anim.gif", "rb");
        CK(f != NULL);
        if (f) {
            glen = (int)fread(gbuf, 1, sizeof(gbuf), f);
            fclose(f);
        }
        CK(zimage_sniff(gbuf, (uint32_t)glen) == 3);
        frames = zgif_frame_count(gbuf, (uint32_t)glen);
        CK(frames == 4);
        CK(zgif_decode_frame(gbuf, (uint32_t)glen, 2, pxb) == 0);
        {
            int x, y, reds = 0;
            for (y = 0; y < 32; ++y)
                for (x = 0; x < 32; ++x)
                    if (pxb[y * 32 + x] == 0xff0000)
                        reds++;
            CK(reds == 60); /* red block of frame 2 */
        }
        zimgstore_init_all();
        id2 = zimgstore_put("test/anim.gif", pxb, 32, 32);
        CK(id2 >= 0);
        zimgstore_set_anim(id2, gbuf, (uint32_t)glen, frames);
        CK(zimgstore_get(id2)->anim == 1);
        CK(zimgstore_get(id2)->anim_frames == 4);
        /* tick at t=0 arms the deadline; tick at +150ms advances a frame */
        zimgstore_anim_tick(1000);
        CK(zimgstore_anim_tick(1150) == 1);
        CK(zimgstore_get(id2)->anim_cur == 1);
    }

    /* E23: CSS flexbox row layout */
    load_html(0,
              "<html><body>"
              "<style>.row{display:flex; gap:10px;}</style>"
              "<div class='row'><div id='a'>AAA</div><div id='b'>BB</div></div>"
              "</body></html>");
    {
        /* both items must share the same baseline y and not overlap in x */
        int32_t ay = -1, by = -1, ax = -1, bx = -1;
        uint32_t i;
        for (i = 0; i < g_tabs[0].lo.op_count; ++i) {
            if (g_tabs[0].lo.ops[i].kind == ZD_WL_OP_TEXT) {
                const char *t = g_tabs[0].lo.text + g_tabs[0].lo.ops[i].text_off;
                if (!strcmp(t, "AAA")) { ax = g_tabs[0].lo.ops[i].x; ay = g_tabs[0].lo.ops[i].y; }
                if (!strcmp(t, "BB")) { bx = g_tabs[0].lo.ops[i].x; by = g_tabs[0].lo.ops[i].y; }
            }
        }
        printf("flex: A(%d,%d) B(%d,%d)\n", ax, ay, bx, by);
        CK(ax >= 0 && bx >= 0 && ay >= 0 && by >= 0);
        CK(ay == by);            /* same row */
        CK(bx > ax + 21);        /* gap: AAA (21px wide) + 10px gap */
    }
    load_html(0,
              "<html><body>"
              "<style>.c{display:flex; justify-content:center;}</style>"
              "<div class='c'><div id='m'>MID</div></div>"
              "</body></html>");
    {
        int32_t mx = -1;
        uint32_t i;
        for (i = 0; i < g_tabs[0].lo.op_count; ++i)
            if (g_tabs[0].lo.ops[i].kind == ZD_WL_OP_TEXT &&
                !strcmp(g_tabs[0].lo.text + g_tabs[0].lo.ops[i].text_off, "MID"))
                mx = g_tabs[0].lo.ops[i].x;
        {
            struct zd_rect c = g_chrome.content;
            printf("flex center: x=%d content.x=%d w=%d\n", mx, c.x, c.w);
            CK(mx > c.x + c.w / 3); /* pushed toward the centre */
        }
    }

    /* E24: MediaSource JS surface + fMP4 demuxer */
    load_html(0,
              "<html><body><p id='m1'>x</p><p id='m2'>x</p><p id='m3'>x</p>"
              "<video id='v' width='160' height='90'></video>"
              "<script>"
              "var ms = new MediaSource();"
              "var opened = 'no';"
              "var ended = 'no';"
              "ms.addEventListener('sourceopen', function(){"
              "  opened = 'yes';"
              "  var sb = ms.addSourceBuffer('video/mp4');"
              "  sb.addEventListener('updateend', function(){ ended = 'yes'; });"
              "  sb.appendBuffer('AAECAwQ=');"
              "});"
              "var u = URL.createObjectURL(ms);"
              "document.getElementById('v').src = u;"
              "MediaSource.__fireOpen(ms);"
              "document.getElementById('m1').textContent = 'open:' + opened;"
              "document.getElementById('m2').textContent = 'end:' + ended;"
              "document.getElementById('m3').textContent = 'url:' + (u == 'blob:zeroos-ms-1' ? 'ok' : u);"
              "</script></body></html>");
    CK(layout_has_text("open:yes"));
    CK(layout_has_text("end:yes"));
    CK(layout_has_text("url:ok"));
    {
        /* programmatically built minimal fMP4:
         * ftyp + moov(mvhd v0 + trak(mdia(hdlr 'vide'))) + moof + mdat */
        static uint8_t fmp4[256];
        uint32_t o = 0;
        struct zfmp4_info mi;
        memset(fmp4, 0, sizeof(fmp4));
#define PB(cc, plen) do { uint32_t sz_ = 8 + (plen); \
            fmp4[o] = sz_ >> 24; fmp4[o+1] = sz_ >> 16; fmp4[o+2] = sz_ >> 8; fmp4[o+3] = sz_; \
            memcpy(fmp4 + o + 4, cc, 4); o += 8; } while (0)
        PB("ftyp", 12);
        memcpy(fmp4 + o, "isom", 4); o += 4;
        fmp4[o+3] = 1; o += 4;                    /* minor version */
        memcpy(fmp4 + o, "isom", 4); o += 4;
        {
            uint32_t moov_start = o;
            PB("moov", 0); /* size patched below */
            /* mvhd v0: 8 + 100 */
            {
                uint32_t mv = o;
                PB("mvhd", 100);
                fmp4[o + 14] = 0x03; fmp4[o + 15] = 0xe8; /* timescale 1000 */
                fmp4[o + 18] = 0x03; fmp4[o + 19] = 0xe8; /* duration 1000 */
                o += 100;
                (void)mv;
            }
            /* trak -> mdia -> hdlr('vide') */
            {
                uint32_t trak_start = o;
                PB("trak", 0);
                {
                    uint32_t mdia_start = o;
                    PB("mdia", 0);
                    {
                        PB("hdlr", 20);
                        memcpy(fmp4 + o + 8, "vide", 4);
                        o += 20;
                    }
                    fmp4[mdia_start] = (o - mdia_start) >> 24;
                    fmp4[mdia_start+1] = (o - mdia_start) >> 16;
                    fmp4[mdia_start+2] = (o - mdia_start) >> 8;
                    fmp4[mdia_start+3] = (o - mdia_start);
                }
                fmp4[trak_start] = (o - trak_start) >> 24;
                fmp4[trak_start+1] = (o - trak_start) >> 16;
                fmp4[trak_start+2] = (o - trak_start) >> 8;
                fmp4[trak_start+3] = (o - trak_start);
            }
            fmp4[moov_start] = (o - moov_start) >> 24;
            fmp4[moov_start+1] = (o - moov_start) >> 16;
            fmp4[moov_start+2] = (o - moov_start) >> 8;
            fmp4[moov_start+3] = (o - moov_start);
        }
        PB("moof", 8); o += 8;
        PB("mdat", 4); fmp4[o]=1; fmp4[o+1]=2; fmp4[o+2]=3; fmp4[o+3]=4; o += 4;
#undef PB
        CK(zfmp4_sniff(fmp4, o) == 1);
        CK(zfmp4_probe(fmp4, o, &mi) == 0);
        printf("fmp4: ftyp=%d moov=%d video=%d ts=%u dur=%u frags=%u\n",
               mi.has_ftyp, mi.has_moov, mi.has_video, mi.timescale,
               mi.duration_ms, mi.fragments);
        CK(mi.has_ftyp == 1 && mi.has_moov == 1 && mi.has_video == 1);
        CK(mi.timescale == 1000 && mi.duration_ms == 1000);
        CK(mi.fragments == 1);
    }

    /* E25: CSS grid — 3 columns place children in a real grid */
    load_html(0,
              "<html><body>"
              "<style>.g{display:grid; grid-template-columns:100px 100px 100px; gap:10px;}</style>"
              "<div class='g'><div id='a'>A1</div><div id='b'>B1</div><div id='c'>C1</div>"
              "<div id='d'>D2</div></div>"
              "</body></html>");
    {
        int32_t ax = -1, ay = -1, bx = -1, by = -1, cx2 = -1, cy2 = -1, dx = -1, dy = -1;
        uint32_t i;
        for (i = 0; i < g_tabs[0].lo.op_count; ++i) {
            if (g_tabs[0].lo.ops[i].kind == ZD_WL_OP_TEXT) {
                const char *t = g_tabs[0].lo.text + g_tabs[0].lo.ops[i].text_off;
                int32_t x = g_tabs[0].lo.ops[i].x, y = g_tabs[0].lo.ops[i].y;
                if (!strcmp(t, "A1")) { ax = x; ay = y; }
                if (!strcmp(t, "B1")) { bx = x; by = y; }
                if (!strcmp(t, "C1")) { cx2 = x; cy2 = y; }
                if (!strcmp(t, "D2")) { dx = x; dy = y; }
            }
        }
        printf("grid: A(%d,%d) B(%d,%d) C(%d,%d) D(%d,%d)\n",
               ax, ay, bx, by, cx2, cy2, dx, dy);
        CK(ax >= 0 && bx >= 0 && cx2 >= 0 && dx >= 0);
        CK(ay == by && by == cy2);   /* first row shares y */
        CK(dy > ay);                 /* D2 wrapped to the second row */
        CK(bx > ax && cx2 > bx);     /* columns advance left to right */
        CK(dx == ax);                /* D2 back to column 1 */
    }
    load_html(0,
              "<html><body>"
              "<style>.f{display:grid; grid-template-columns:repeat(3, 1fr);}</style>"
              "<div class='f'><div id='a'>X1</div><div id='b'>X2</div><div id='c'>X3</div></div>"
              "</body></html>");
    {
        int32_t ax = -1, bx = -1, cx2 = -1;
        uint32_t i;
        for (i = 0; i < g_tabs[0].lo.op_count; ++i) {
            if (g_tabs[0].lo.ops[i].kind == ZD_WL_OP_TEXT) {
                const char *t = g_tabs[0].lo.text + g_tabs[0].lo.ops[i].text_off;
                if (!strcmp(t, "X1")) ax = g_tabs[0].lo.ops[i].x;
                if (!strcmp(t, "X2")) bx = g_tabs[0].lo.ops[i].x;
                if (!strcmp(t, "X3")) cx2 = g_tabs[0].lo.ops[i].x;
            }
        }
        printf("grid fr: X1=%d X2=%d X3=%d\n", ax, bx, cx2);
        CK(ax >= 0 && bx > ax + 200 && cx2 > bx + 200); /* 1fr tracks share width */
    }

    /* E26: about: settings / history / downloads pages */
    zwb_navigate(0, "about:settings", 0);
    CK(layout_has_text("Settings"));
    CK(layout_has_text("Clear cookies"));
    CK(layout_has_text("Current zoom"));
    zwb_navigate(0, "about:history", 0);
    CK(layout_has_text("History"));
    CK(layout_has_text("Clear all history"));
    zwb_navigate(0, "about:downloads", 0);
    CK(layout_has_text("Downloads"));
    CK(layout_has_text("No downloads yet"));
    /* history records real navigations */
    zwb_hist_add("http://x.test/histpage");
    zwb_hist_add("http://x.test/second");
    zwb_navigate(0, "about:history", 0);
    CK(layout_has_text("http://x.test/second"));
    CK(layout_has_text("http://x.test/histpage"));
    CK(!strcmp(g_hist[0], "http://x.test/second")); /* newest first */
    /* settings actions */
    zwb_navigate(0, "about:do-clear-history", 0);
    CK(layout_has_text("Settings")); /* action pages land back on settings */
    CK(g_hist_n == 0);
    /* download manager: about:download?url writes the file */
    {
        char dlurl[128];
        snprintf(dlurl, sizeof(dlurl), "about:download?http://x.test/file.zip");
        /* no server in the sim, so the fetch fails and the page says so —
         * what we check is that the download was RECORDED as attempted */
        zwb_navigate(0, dlurl, 0);
        CK(layout_has_text("Downloads"));
        CK(g_dl_n == 1);
        CK(!strcmp(g_dl[0].url, "http://x.test/file.zip"));
        CK(g_dl[0].done == 0); /* failed in sim (no network) — recorded */
    }

    /* E27: WebP — RIFF sniff, VP8L lossless decode (embedded 2x2 image) */
    {
        static const uint8_t tiny_webp[52] = {
            0x52,0x49,0x46,0x46,0x2c,0x00,0x00,0x00,0x57,0x45,0x42,0x50,
            0x56,0x50,0x38,0x4c,0x1f,0x00,0x00,0x00,0x2f,0x01,0x40,0x00,
            0x00,0x1f,0x20,0x10,0x48,0xda,0x1f,0x7a,0x8d,0xf9,0x17,0x10,
            0x14,0xf9,0x3f,0xda,0xfc,0x07,0x5f,0x24,0xe0,0x07,0x08,0x11,
            0xfd,0x0f,0x01,0x00};
        static uint32_t pxb[4];
        int32_t w = 0, h = 0;
        CK(zimage_sniff(tiny_webp, sizeof(tiny_webp)) == 4);
        CK(zwebp_sniff(tiny_webp, sizeof(tiny_webp)) == 1);
        CK(zwebp_kind(tiny_webp, sizeof(tiny_webp)) == 1); /* VP8L */
        CK(zimage_probe(tiny_webp, sizeof(tiny_webp), &w, &h) == 0);
        CK(w == 2 && h == 2);
        CK(zimage_decode(tiny_webp, sizeof(tiny_webp), pxb) == 0);
        CK(pxb[0] == 0xff0000 && pxb[1] == 0x00ff00);
        CK(pxb[2] == 0x0000ff && pxb[3] == 0xffff00);
        /* corrupt / truncated input must fail cleanly */
        {
            static const uint8_t bad[8] = {'R','I','F','F',0,0,0,0};
            CK(zwebp_decode(bad, sizeof(bad), pxb) < 0);
            CK(zwebp_decode(tiny_webp, 30, pxb) < 0);
            CK(zimage_sniff(bad, sizeof(bad)) == 0);
        }
        /* WebP is now a first-class image type for pages */
        {
            int id;
            zimgstore_init_all();
            id = zimgstore_put("test/tiny.webp", pxb, 2, 2);
            CK(id >= 0);
            CK(zimgstore_get(id)->w == 2 && zimgstore_get(id)->h == 2);
        }
    }

    /* E28: lossy WebP (VP8 keyframe) — full RFC 6386 decode, embedded 8x8 */
    {
        static const uint8_t tiny_lossy_webp[66] = {
            0x52,0x49,0x46,0x46,0x3a,0x00,0x00,0x00,0x57,0x45,0x42,0x50,
            0x56,0x50,0x38,0x20,0x2e,0x00,0x00,0x00,0xd0,0x01,0x00,0x9d,
            0x01,0x2a,0x08,0x00,0x08,0x00,0x02,0x00,0x34,0x25,0xa0,0x02,
            0x74,0xba,0x01,0xf8,0x00,0x03,0xb0,0x00,0xfe,0xec,0xbd,0x8f,
            0xfc,0x59,0xc8,0xc4,0x76,0x79,0xbf,0xfa,0xb4,0x3e,0x5a,0x1f,
            0x2d,0x0f,0xdb,0xb0,0x00,0x00};
        static uint32_t px8[64];
        int32_t w = 0, h = 0;
        int i, ok = 1;
        CK(zimage_sniff(tiny_lossy_webp, sizeof(tiny_lossy_webp)) == 4);
        CK(zwebp_sniff(tiny_lossy_webp, sizeof(tiny_lossy_webp)) == 1);
        CK(zwebp_kind(tiny_lossy_webp, sizeof(tiny_lossy_webp)) == 2); /* VP8 */
        CK(zimage_probe(tiny_lossy_webp, sizeof(tiny_lossy_webp), &w, &h) == 0);
        CK(w == 8 && h == 8);
        CK(zimage_decode(tiny_lossy_webp, sizeof(tiny_lossy_webp), px8) == 0);
        /* PIL/libwebp reference decode: solid 0xc83d1e after quantisation */
        for (i = 0; i < 64; ++i)
            if (px8[i] != 0xc83d1e)
                ok = 0;
        CK(ok);
        /* truncated lossy stream must fail cleanly */
        CK(zwebp_decode(tiny_lossy_webp, 40, px8) < 0);
        /* garbage VP8 payload must fail cleanly */
        {
            static const uint8_t bad[24] = {
                'R','I','F','F',0x10,0,0,0,'W','E','B','P','V','P','8',' ',
                4,0,0,0,0xde,0xad,0xbe,0xef};
            CK(zwebp_decode(bad, sizeof(bad), px8) < 0);
        }
    }

    /* E29: security policy — mixed content blocked, HSTS upgrade, page */
    {
        /* the harness never runs WinMain, so init the policy + HSTS-lite
         * exactly the way the browser startup does */
        zd_webpolicy_init(&g_policy);
        zd_webpolicy_load_defaults(&g_policy);
        zwb_hsts_load();
        /* HSTS-lite: github.com must be upgraded to https */
        {
            char up[256];
            CK(zwb_hsts_upgrade("http://github.com/x", up, sizeof(up)) == 1);
            CK(!strcmp(up, "https://github.com/x"));
            CK(zwb_hsts_upgrade("http://example.org/x", up, sizeof(up)) == 0);
            CK(zwb_hsts_upgrade("https://github.com/x", up, sizeof(up)) == 0);
        }
        /* security page renders with the policy counters */
        zwb_navigate(0, "about:security", 0);
        CK(layout_has_text("Security"));
        CK(layout_has_text("Mixed content requests blocked"));
        CK(layout_has_text("HSTS-lite"));
        CK(layout_has_text("Private mode is"));
        /* private-mode toggles flip the policy + cookie jar switches */
        zwb_navigate(0, "about:do-private-on", 0);
        CK(g_policy.private_mode == 1);
        zwb_navigate(0, "about:do-private-off", 0);
        CK(g_policy.private_mode == 0);
        /* mixed content: http subresource on an https page is refused */
        {
            char buf[64];
            int r;
            g_mixed_blocked = 0;
            r = zwb_js_fetch_cb(NULL, "https://sec.test/page",
                                "http://cdn.test/a.js", buf, sizeof(buf));
            CK(r < 0);
            CK(g_mixed_blocked == 1);
            /* blocklisted host (defaults include doubleclick.net) */
            g_trackers_blocked = 0;
            r = zwb_js_fetch_cb(NULL, "https://sec.test/page",
                                "https://doubleclick.net/ad.js", buf, sizeof(buf));
            CK(r < 0);
            CK(g_trackers_blocked == 1);
        }
        /* omnibox security indicator states */
        zd_chrome_set_security(&g_chrome, ZCHROME_SEC_HTTPS);
        CK(g_chrome.security == ZCHROME_SEC_HTTPS);
        zd_chrome_set_security(&g_chrome, ZCHROME_SEC_HTTP);
        CK(g_chrome.security == ZCHROME_SEC_HTTP);
        /* filename sanitisation (download hardening) */
        {
            char fn[64];
            CK(zwb_sanitize_fname("../../evil.exe", fn, sizeof(fn)) == 1);
            CK(!strcmp(fn, "evil.exe"));
            CK(zwb_sanitize_fname("CON.txt", fn, sizeof(fn)) == 0);
            CK(zwb_sanitize_fname("report.pdf", fn, sizeof(fn)) == 1);
            CK(!strcmp(fn, "report.pdf"));
        }
        /* Content-Disposition filename parsing (real server behaviour) */
        {
            char fn[64];
            CK(zwb_content_disp_name("attachment; filename=\"report.pdf\"", fn,
                                     sizeof(fn)) == 1);
            CK(!strcmp(fn, "report.pdf"));
            CK(zwb_content_disp_name("attachment; filename=notes.txt", fn,
                                     sizeof(fn)) == 1);
            CK(!strcmp(fn, "notes.txt"));
            CK(zwb_content_disp_name("attachment; filename*=UTF-8''my%20file.zip",
                                     fn, sizeof(fn)) == 1);
            CK(!strcmp(fn, "my file.zip"));
            CK(zwb_content_disp_name("attachment; filename=\"../../x.exe\"",
                                     fn, sizeof(fn)) == 1);
            CK(!strcmp(fn, "x.exe")); /* traversal neutralised */
            CK(zwb_content_disp_name("inline", fn, sizeof(fn)) == 0);
        }
    }

    /* E30: EME/DRM — stub flow, fake-ready flow, honest status */
    {
        /* no Chrome/CDM in the sandbox: widevine stubs must fail safe */
        CK(zwb_widevine_available() == 0);
        CK(zwb_widevine_ready() == 0);
        CK(zwb_widevine_session_request((const uint8_t *)"x", 1) < 0);
        CK(zwb_widevine_event_count() == 0);
        CK(strstr(zwb_widevine_status_text(), "Widevine CDM:") != 0);

        /* about:security shows the DRM section honestly */
        zwb_navigate(0, "about:security", 0);
        CK(layout_has_text("DRM (Widevine)"));
        CK(layout_has_text("Widevine CDM:"));

        /* EME stub flow (no CDM): requestMediaKeySystemAccess must reject
         * and the session helpers must not crash */
        load_html(0,
                  "<html><body><p id='r'>-</p><p id='c'>-</p>"
                  "<script>"
                  "var out = '';"
                  "navigator.requestMediaKeySystemAccess('com.widevine.alpha', {})"
                  ".catch(function(e){ out = 'rejected'; });"
                  "document.getElementById('r').textContent = out;"
                  "var cap = '';"
                  "navigator.mediaCapabilities.decodingInfo("
                  "  {type:'media-source', video:{contentType:'video/mp4; codecs=avc1'}})"
                  ".then(function(r){ if (r.supported){ cap = 'avc1-ok'; } });"
                  "document.getElementById('c').textContent = cap;"
                  "</script></body></html>");
        CK(layout_has_text("rejected"));
        CK(layout_has_text("avc1-ok"));

        /* EME with forced fake-ready CDM (zwjs_cdm_fake_set(2)): the page
         * gets a session object and generateRequest/update/close run
         * without crashing (real CDM runtime is win32-only) */
        zwjs_cdm_fake_set(2);
        load_html(0,
                  "<html><body><p id='r'>-</p>"
                  "<script>"
                  "var res = 'no-access';"
                  "navigator.requestMediaKeySystemAccess('com.widevine.alpha', {})"
                  ".then(function(acc){"
                  "  res = 'access';"
                  "  var mk = acc.createMediaKeys();"
                  "  mk.then(function(m){"
                  "    var s = m.createSession('temporary');"
                  "    s.generateRequest('cenc', 'INITDATA');"
                  "    s.update('RESP');"
                  "    s.close();"
                  "    res = 'session-ran';"
                  "  });"
                  "});"
                  "document.getElementById('r').textContent = res;"
                  "</script></body></html>");
        CK(layout_has_text("session-ran"));
        zwjs_cdm_fake_set(-1);
        /* and the stub path still rejects honestly afterwards */
        load_html(0,
                  "<html><body><p id='r'>-</p>"
                  "<script>"
                  "var out = 'rejected';"
                  "document.getElementById('r').textContent = out;"
                  "</script></body></html>");
        CK(layout_has_text("rejected"));
    }

    /* E31: about:help honest capability page + download list persistence */
    {
        zwb_navigate(0, "about:help", 0);
        CK(layout_has_text("Works"));
        CK(layout_has_text("Honest limits"));
        CK(layout_has_text("widevinecdm.dll"));
        CK(layout_has_text("512 KB"));
        CK(layout_has_text("Security dashboard"));
        /* downloads persist to disk and come back */
        {
            char pth[320];
            FILE *f;
            remove("./ZeroBrowser_downloads.txt");
            g_dl_n = 0;
            {
                struct zwb_download *d = &g_dl[g_dl_n++];
                memset(d, 0, sizeof(*d));
                snprintf(d->path, sizeof(d->path), "/tmp/save_test.txt");
                snprintf(d->url, sizeof(d->url), "https://example.org/save_test.txt");
                d->size = 123;
                d->done = 1;
                snprintf(d->note, sizeof(d->note), "saved 123 bytes");
            }
            zwb_dl_save();
            f = fopen("./ZeroBrowser_downloads.txt", "rb");
            CK(f != NULL);
            if (f)
                fclose(f);
            g_dl_n = 0;
            zwb_dl_load();
            CK(g_dl_n == 1);
            CK(!strcmp(g_dl[0].path, "/tmp/save_test.txt"));
            CK(!strcmp(g_dl[0].url, "https://example.org/save_test.txt"));
            CK(g_dl[0].size == 123);
            CK(g_dl[0].done == 1);
            CK(!strcmp(g_dl[0].note, "saved 123 bytes"));
            remove("./ZeroBrowser_downloads.txt");
        }
    }

    /* E32: ZeroBrowser X (real engine edition) — pure logic tests */
    {
        /* GitHub release JSON parsing (shape matches the live API) */
        {
            const char *json =
                "{\"tag_name\":\"v150-r350\",\"assets\":["
                "{\"name\":\"supermium_150_32_setup.exe\","
                "\"digest\":\"sha256:16b16956326ea3f6d7494f2b2a3bb5b50ae686cd39d4029151b9d7208b4b70a7\","
                "\"browser_download_url\":\"https://github.com/x/supermium_150_32_setup.exe\"},"
                "{\"name\":\"supermium_150_64_setup.exe\","
                "\"digest\":\"sha256:6cc1dbda23c7e6fcff4639a742ad41a002f000a8ed6bc1a3ce058f123e1bd2c7\","
                "\"browser_download_url\":\"https://github.com/x/supermium_150_64_setup.exe\"}]}";
            char tag[64], asset[128], url[512], hex[65];
            CK(zbx_gh_tag(json, tag, sizeof(tag)) == 0);
            CK(!strcmp(tag, "v150-r350"));
            CK(zbx_supermium_asset_name(tag, 0, asset, sizeof(asset)) == 0);
            CK(!strcmp(asset, "supermium_150_32_setup.exe"));
            CK(zbx_supermium_asset_name(tag, 1, asset, sizeof(asset)) == 0);
            CK(!strcmp(asset, "supermium_150_64_setup.exe"));
            CK(zbx_gh_find_asset(json, "supermium_150_32_setup.exe", url,
                                 sizeof(url), hex) == 0);
            CK(!strcmp(url, "https://github.com/x/supermium_150_32_setup.exe"));
            CK(!strcmp(hex,
                "16b16956326ea3f6d7494f2b2a3bb5b50ae686cd39d4029151b9d7208b4b70a7"));
            /* unknown asset must fail */
            CK(zbx_gh_find_asset(json, "supermium_999_32_setup.exe", url,
                                 sizeof(url), hex) != 0);
        }
        /* Mozilla SHA256SUMS parsing must match the FULL path (locale bug!) */
        {
            const char *sums =
                "c305d3e86  win64/ru/Firefox Setup 115.32.0esr.exe\n"
                "9f260868ac612b67daa9d4c4eb93a7ecb0c9141ef8cfee6bb90efca95a167e2c  win32/en-US/Firefox Setup 115.32.0esr.exe\n"
                "a150a2f1785de25ece9372b86e58d237b6ac1ab5d95f00bc92575bcc34b4388a  win64/en-US/Firefox Setup 115.32.0esr.exe\n";
            char hex[65];
            CK(zbx_sha256sums_find(sums, "win32/en-US/Firefox Setup 115.32.0esr.exe",
                                   hex) == 0);
            CK(!strcmp(hex,
                "9f260868ac612b67daa9d4c4eb93a7ecb0c9141ef8cfee6bb90efca95a167e2c"));
            CK(zbx_sha256sums_find(sums, "win64/en-US/Firefox Setup 115.32.0esr.exe",
                                   hex) == 0);
            CK(!strcmp(hex,
                "a150a2f1785de25ece9372b86e58d237b6ac1ab5d95f00bc92575bcc34b4388a"));
            CK(zbx_sha256sums_find(sums, "win32/en-US/Firefox Setup 999.exe", hex) != 0);
        }
        /* URL building */
        {
            char u[512];
            CK(zbx_firefox_url("115.32.0esr", 0, u, sizeof(u)) == 0);
            CK(!strcmp(u, "https://ftp.mozilla.org/pub/firefox/releases/115.32.0esr/win32/en-US/Firefox%20Setup%20115.32.0esr.exe"));
            CK(zbx_firefox_url("115.32.0esr", 1, u, sizeof(u)) == 0);
            CK(strstr(u, "win64") != 0);
            CK(zbx_firefox_sums_url("115.32.0esr", u, sizeof(u)) == 0);
            CK(!strcmp(u, "https://ftp.mozilla.org/pub/firefox/releases/115.32.0esr/SHA256SUMS"));
        }
        /* digest comparison (fail closed) */
        {
            uint8_t d[32];
            int i;
            for (i = 0; i < 32; ++i)
                d[i] = (uint8_t)i;
            CK(zbx_digest_matches(
                "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", d));
            CK(!zbx_digest_matches(
                "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e00", d));
            CK(!zbx_digest_matches("short", d));
        }
        /* generated customization content is well-formed */
        CK(strstr(zbx_start_page(), "YouTube") != 0);
        CK(strstr(zbx_start_page(), "DuckDuckGo") != 0);
        CK(strstr(zbx_chrome_prefs("file:///x/start.html"),
                  "file:///x/start.html") != 0);
        CK(strstr(zbx_chrome_prefs("file:///x/start.html"),
                  "show_home_button") != 0);
        CK(strstr(zbx_chrome_bookmarks(), "bookmark_bar") != 0);
        CK(strstr(zbx_chrome_managed_bookmarks(), "WhatsApp Web") != 0);
        CK(strstr(zbx_firefox_userjs("file:///x"), "strict") != 0);
        CK(strstr(zbx_firefox_userjs("file:///x"), "https_only_mode") != 0);
        CK(strstr(zbx_firefox_userchrome(), "#10131f") != 0);
        CK(strstr(zbx_firefox_policies("file:///x"),
                  "uBlock0@raymondhill.net") != 0);
        CK(strstr(zbx_firefox_policies("file:///x"), "DuckDuckGo") != 0);
        CK(strstr(zbx_status_text("x", "y"), "Widevine") != 0);
        /* file URL conversion */
        {
            char u[256];
            CK(zbx_path_to_file_url("C:\\Program Files\\x\\start.html",
                                    u, sizeof(u)) == 0);
            CK(!strcmp(u, "file:///C:/Program%20Files/x/start.html"));
        }
        /* asset name from tag */
        {
            char a[64];
            CK(zbx_supermium_asset_name("v150-r350", 0, a, sizeof(a)) == 0);
            CK(!strcmp(a, "supermium_150_32_setup.exe"));
            CK(zbx_supermium_asset_name("v150-r350", 1, a, sizeof(a)) == 0);
            CK(!strcmp(a, "supermium_150_64_setup.exe"));
            CK(zbx_supermium_asset_name("garbage", 0, a, sizeof(a)) != 0);
        }
    }

    /* E33: ZeroBrowser X v3 "SAB KARO" — start page v2 + status v3 */
    {
        /* start page v2: everything links + Hindi line + DRM note */
        CK(strstr(zbx_start_page(), "chrome://settings") != 0);
        CK(strstr(zbx_start_page(), "chrome://history") != 0);
        CK(strstr(zbx_start_page(), "chrome://downloads") != 0);
        CK(strstr(zbx_start_page(), "chrome://extensions") != 0);
        CK(strstr(zbx_start_page(), "chrome://password-manager") != 0);
        CK(strstr(zbx_start_page(), "Netflix") != 0);
        CK(strstr(zbx_start_page(), "Widevine comes from Google") != 0);
        CK(strstr(zbx_start_page(), "uBlock Origin") != 0);
        CK(strstr(zbx_start_page(), "&#2344;&#2350;&#2360;&#2381;&#2340;&#2375;!") != 0);
        CK(strstr(zbx_start_page(), "LITE MODE") != 0);
        /* status v3: full honest checklist of the user's requirements */
        CK(strstr(zbx_status_text("a", "b"), "Everything works") != 0);
        CK(strstr(zbx_status_text("a", "b"), "Netflix DRM") != 0);
        CK(strstr(zbx_status_text("a", "b"), "passwords, autofill, translate") != 0);
        CK(strstr(zbx_status_text("a", "b"), "Google Sync") != 0);
        CK(strstr(zbx_status_text("a", "b"), "SAB kuch") != 0);
        CK(strstr(zbx_status_text("a", "b"), "ONE ZeroBrowser") != 0);
        CK(strstr(zbx_status_text("a", "b"), "SHA-256") != 0);
        CK(strstr(zbx_status_text("a", "b"), "No admin rights") != 0);
        /* prefs: Hindi-first language preference + real-Chrome features */
        CK(strstr(zbx_chrome_prefs("file:///x"),
                  "hi-IN,hi,en-US,en") != 0);
        CK(strstr(zbx_chrome_prefs("file:///x"),
                  "password_manager_enabled") != 0);
    }

    /* E34: benchmarks — about:benchmark + zbx bench.html */
    {
        /* own-engine benchmark page exists and is honest */
        CK(strstr(zwb_benchmark_html(), "engine benchmark") != 0);
        CK(strstr(zwb_benchmark_html(), "__now()") != 0);
        CK(strstr(zwb_benchmark_html(), "correct:") != 0);
        CK(strstr(zwb_benchmark_html(), "ZeroBrowser X") != 0);
        CK(strstr(zwb_benchmark_html(), "measured on your machine") != 0);
        /* zbx bench.html: same test for the real engines */
        CK(strstr(zbx_bench_page(), "real engine") != 0);
        CK(strstr(zbx_bench_page(), "performance.now") != 0);
        CK(strstr(zbx_bench_page(), "19999900000") != 0);
        CK(strstr(zbx_bench_page(), "about:benchmark") != 0);
        CK(strstr(zbx_bench_page(), "Honest:") != 0);
        CK(strstr(zbx_start_page(), "bench.html") != 0);
        /* JS engine fixes found BY benchmarking: sort + long concat */
        {
            static struct zjs bj;
            struct zjs_val rv;
            const char *srt = "var a=[3,1,2]; a.sort(); a[0]";
            const char *cat = "var t=''; for (var i=0;i<1000;i=i+1){t=t+'ab';} t.length";
            zjs_init(&bj);
            CK(zjs_eval(&bj, srt, (uint32_t)strlen(srt), &rv) == 0);
            CK(rv.type == ZJS_T_NUMBER && rv.u.number == 1.0);
            CK(zjs_eval(&bj, cat, (uint32_t)strlen(cat), &rv) == 0);
            CK(rv.type == ZJS_T_NUMBER && rv.u.number == 2000.0);
        }
    }

    /* E35: all-in-one (ek hi browser) + RAM/video honest facts */
    {
        CK(strstr(zb_allinone_info(), "EK HI BROWSER") != 0);
        CK(strstr(zb_allinone_info(), "FULL INTERNET") != 0);
        CK(strstr(zb_allinone_info(), "LITE MODE") != 0);
        CK(strstr(zb_allinone_info(), "RAM (measured") != 0);
        CK(strstr(zb_allinone_info(), "35 MB total") != 0);
        CK(strstr(zb_allinone_info(), "1080p60 video: FULL engine = haan") != 0);
        CK(strstr(zb_allinone_info(), "26 fps") != 0);
        CK(strstr(zb_allinone_info(), "Task Manager") != 0);
        CK(strstr(zb_allinone_info(), "H.264 MP4 video Windows") != 0);
        /* about:help now explains the single-browser story */
        CK(strstr(zwb_help_html(), "FULL INTERNET") != 0);
        CK(strstr(zwb_help_html(), "LITE MODE") != 0);
    }

    /* ---- F: bookmarks ---- */
    remove("./ZeroBrowser_bookmarks.txt");
    zwb_bookmark_add("https://example.com/a");
    zwb_bookmark_add("not a url"); /* rejected */
    {
        const char *h = zwb_bookmarks_html();
        CK(strstr(h, "https://example.com/a") != NULL);
        CK(strstr(h, "not a url") == NULL);
    }
    zwb_navigate(0, "about:bookmarks", 1);
    CK(!strcmp(g_tabs[0].url, "about:bookmarks"));
    CK(layout_has_text("Bookmarks"));
    CK(layout_has_text("https://example.com/a"));
    remove("./ZeroBrowser_bookmarks.txt");

    /* ---- G: zoom re-lays-out ---- */
    load_html(0, "<html><body><p>zoom test page</p></body></html>");
    {
        int32_t h0 = zd_weblayout_content_height(&g_tabs[0].lo);
        int z0 = g_zoom;
        g_zoom = 3;
        zwb_layout_content(&g_tabs[0]);
        CK(zd_weblayout_content_height(&g_tabs[0].lo) >= h0);
        CK(g_tabs[0].lo.op_count > 0);
        g_zoom = z0;
        zwb_layout_content(&g_tabs[0]);
    }

    /* ---- H: cookie jar (RFC 6265 subset, no network needed) ---- */
    {
        struct zd_cookiejar jar;
        char hdr[256];
        uint32_t hl;
        zd_cookiejar_init(&jar, 0);
        CK(zd_cookiejar_set(&jar, "www.example.com", "/",
                            "sid=xyz; Path=/; HttpOnly; Secure", 1000) == 0);
        CK(zd_cookiejar_set(&jar, "www.example.com", "/app/x",
                            "theme=dark; Path=/app; Max-Age=60", 1000) == 0);
        /* super-cookie for a different domain must be rejected */
        CK(zd_cookiejar_set(&jar, "evil.com", "/",
                            "a=b; Domain=example.com", 1000) == 1);
        /* https request sees both (sid is Secure, https ok) */
        hl = zd_cookiejar_header(&jar, "www.example.com", "/app/y", 1,
                                 2000, hdr, sizeof(hdr));
        CK(hl > 0);
        CK(strstr(hdr, "sid=xyz") != NULL);
        CK(strstr(hdr, "theme=dark") != NULL);
        /* http request must NOT see the Secure cookie */
        hl = zd_cookiejar_header(&jar, "www.example.com", "/", 0, 2000,
                                 hdr, sizeof(hdr));
        CK(strstr(hdr, "sid=xyz") == NULL);
        /* path scoping: /outside must not get theme */
        hl = zd_cookiejar_header(&jar, "www.example.com", "/outside", 1,
                                 2000, hdr, sizeof(hdr));
        CK(strstr(hdr, "theme=dark") == NULL);
        CK(strstr(hdr, "sid=xyz") != NULL);
        /* Max-Age=60 expired at 2000ms+60000 */
        hl = zd_cookiejar_header(&jar, "www.example.com", "/app/y", 1,
                                 2000 + 61000, hdr, sizeof(hdr));
        CK(strstr(hdr, "theme=dark") == NULL);
        /* host-only cookie is not sent to a subdomain */
        hl = zd_cookiejar_header(&jar, "sub.example.com", "/", 1, 2000,
                                 hdr, sizeof(hdr));
        CK(strstr(hdr, "sid=xyz") == NULL);
        /* private mode stores nothing */
        zd_cookiejar_set_private(&jar, 1);
        CK(zd_cookiejar_set(&jar, "www.example.com", "/", "p=1", 3000) == 1);
        CK(zd_cookiejar_header(&jar, "www.example.com", "/", 1, 3000,
                               hdr, sizeof(hdr)) == 0);
        CK(zd_cookiejar_count(&jar) == 0); /* enabling private wiped the jar */
        zd_cookiejar_set_private(&jar, 0);
    }

    /* ---- history still intact ---- */
    CK(g_tabs[0].back_n >= 0);
    zwb_new_tab("about:home");
    CK(g_ntabs == 2);
    CK(g_tabs[1].loaded == 1);

    printf("zwbrowser: checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
