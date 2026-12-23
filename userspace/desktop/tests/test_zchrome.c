/* zchrome tests — Arc browser chrome + cookie manager UI (S6). */

#include "test_harness.h"
#include <zeroos/desktop/zchrome.h>
#include "zeroos/desktop/webdom.h"
#include "zeroos/desktop/weblayout.h"
#include "zeroos/desktop/compositor.h"

static struct zd_rect win1080(void) {
    struct zd_rect r;
    r.x = 100;
    r.y = 40;
    r.w = 1200;
    r.h = 800;
    return r;
}

static void chrome_layout_golden(void) {
    static struct zd_chrome c;
    zd_chrome_init(&c, win1080());
    /* strip floats 8 below the window top */
    ZD_CHECK(c.tab_strip.x == 108 && c.tab_strip.y == 48);
    ZD_CHECK(c.tab_strip.w == 1184 && c.tab_strip.h == 36);
    /* slim omnibox */
    ZD_CHECK(c.omnibox.x == 112 && c.omnibox.y == 92);
    ZD_CHECK(c.omnibox.w == 1176 && c.omnibox.h == 32);
    /* content below omnibox with 8px bottom margin */
    ZD_CHECK(c.content.y == 132 && c.content.h == 700);
    ZD_CHECK(c.new_tab_btn.x == 1252 && c.new_tab_btn.w == 36);
}

static void chrome_tabs(void) {
    static struct zd_chrome c;
    int t0, t1, t2;
    zd_chrome_init(&c, win1080());
    ZD_CHECK(c.ntabs == 0);
    t0 = zd_chrome_add_tab(&c, "Docs");
    t1 = zd_chrome_add_tab(&c, "Mail");
    t2 = zd_chrome_add_tab(&c, NULL);
    ZD_CHECK(t0 == 0 && t1 == 1 && t2 == 2);
    ZD_CHECK(c.ntabs == 3 && c.active == 2);
    ZD_CHECK(zd_str_equal(c.tabs[2].label, "New tab"));
    /* floating capsules: first at x = win.x+12, gap 8 */
    ZD_CHECK(c.tab_rects[0].x == 112 && c.tab_rects[0].y == 48);
    ZD_CHECK(c.tab_rects[1].x == 112 + 160 + 8);
    ZD_CHECK(c.tab_rects[0].h == 36);
    /* tabs never overlap the new-tab button */
    ZD_CHECK(c.tab_rects[2].x + c.tab_rects[2].w <= c.new_tab_btn.x);
    ZD_CHECK(zd_chrome_select(&c, 0) == 0 && c.active == 0);
    ZD_CHECK(zd_chrome_select(&c, 9) == -ZD_ENOENT);
    /* close the active tab at idx 0 -> selection follows */
    ZD_CHECK(zd_chrome_close_tab(&c, 0) == 0);
    ZD_CHECK(c.ntabs == 2 && zd_str_equal(c.tabs[0].label, "Mail"));
    ZD_CHECK(c.active == 0);
    ZD_CHECK(zd_chrome_close_tab(&c, 5) == -ZD_ENOENT);
    /* capacity */
    while (zd_chrome_add_tab(&c, "t") >= 0) {
    }
    ZD_CHECK(c.ntabs == ZCHROME_MAX_TABS);
    ZD_CHECK(zd_chrome_add_tab(&c, "x") == -ZD_EOVERFLOW);
}

static void chrome_omnibox(void) {
    static struct zd_chrome c;
    uint32_t i;
    zd_chrome_init(&c, win1080());
    zd_chrome_set_url(&c, "zeroos.dev");
    ZD_CHECK(c.url_len == 10 && c.cursor == 10 && !c.editing);
    /* edit at end */
    ZD_CHECK(zd_chrome_omnibox_char(&c, '/') == 0);
    ZD_CHECK(zd_chrome_omnibox_char(&c, 'a') == 0);
    ZD_CHECK(c.url_len == 12 && c.editing);
    ZD_CHECK(zd_str_equal(c.url, "zeroos.dev/a"));
    ZD_CHECK(zd_chrome_omnibox_backspace(&c) == 0);
    ZD_CHECK(zd_str_equal(c.url, "zeroos.dev/"));
    /* insert mid-string */
    zd_chrome_set_url(&c, "ab");
    c.cursor = 1;
    ZD_CHECK(zd_chrome_omnibox_char(&c, 'X') == 0);
    ZD_CHECK(zd_str_equal(c.url, "aXb") && c.cursor == 2);
    ZD_CHECK(zd_chrome_omnibox_backspace(&c) == 0);
    ZD_CHECK(zd_str_equal(c.url, "ab") && c.cursor == 1);
    /* backspace at start is a no-op */
    c.cursor = 0;
    ZD_CHECK(zd_chrome_omnibox_backspace(&c) == 0 && c.url_len == 2);
    /* overflow */
    zd_chrome_set_url(&c, NULL);
    for (i = 0; i < ZCHROME_URL + 4; ++i)
        (void)zd_chrome_omnibox_char(&c, 'z');
    ZD_CHECK(c.url_len == ZCHROME_URL - 1);
    ZD_CHECK(zd_chrome_omnibox_char(&c, 'z') == -ZD_EOVERFLOW);
}

static void chrome_hit_test(void) {
    static struct zd_chrome c;
    uint32_t idx = 99;
    zd_chrome_init(&c, win1080());
    (void)zd_chrome_add_tab(&c, "One");
    (void)zd_chrome_add_tab(&c, "Two");
    ZD_CHECK(zd_chrome_hit_test(&c, 120, 60, &idx) == ZCHROME_HIT_TAB &&
             idx == 0);
    ZD_CHECK(zd_chrome_hit_test(&c, 120 + 168, 60, &idx) == ZCHROME_HIT_TAB &&
             idx == 1);
    ZD_CHECK(zd_chrome_hit_test(&c, 1260, 60, &idx) == ZCHROME_HIT_NEW_TAB);
    ZD_CHECK(zd_chrome_hit_test(&c, 200, 100, &idx) == ZCHROME_HIT_OMNIBOX);
    ZD_CHECK(zd_chrome_hit_test(&c, 200, 300, &idx) == ZCHROME_HIT_CONTENT);
    ZD_CHECK(zd_chrome_hit_test(&c, 101, 41, &idx) == ZCHROME_HIT_NONE);
}

static void chrome_paint_smoke(void) {
    static struct zd_chrome c;
    static struct zd_bitmap bm;
    static uint32_t px[64 * 64];
    static struct zd_theme t;
    zd_chrome_init(&c, win1080());
    (void)zd_chrome_add_tab(&c, "Tab");
    bm.width = 64;
    bm.height = 64;
    bm.stride_px = 64;
    bm.pixels = px;
    t.text_primary = 0xffffff;
    t.text_secondary = 0xcccccc;
    t.text_muted = 0x888888;
    t.surface = 0x202020;
    t.surface_glass = 0x303030;
    t.hairline = 0x404040;
    t.accent = 0x3366ff;
    t.accent_alt = 0x6633ff;
    zd_memset(px, 0, sizeof(px));
    zd_chrome_paint(&c, &bm, &t);
    ZD_CHECK(1); /* no crash, no clip overflow */
}

static void cookiemgr_view(void) {
    static struct zd_cookiejar jar;
    static struct zd_cookiemgr m;
    struct zd_cookie ck;
    zd_cookiejar_init(&jar, 0);
    ZD_CHECK_OK(zd_cookiejar_set(&jar, "a.dev", "/", "sid=1", 1000));
    ZD_CHECK_OK(zd_cookiejar_set(&jar, "b.dev", "/", "sid=2", 1000));
    ZD_CHECK_OK(zd_cookiejar_set(&jar, "b.dev", "/", "theme=dark", 1000));
    zd_cookiemgr_init(&m, &jar);
    ZD_CHECK(zd_cookiemgr_rows(&m) == 3);
    /* filter by name */
    zd_cookiemgr_set_filter(&m, "sid");
    ZD_CHECK(zd_cookiemgr_rows(&m) == 2);
    ZD_CHECK_OK(zd_cookiemgr_row(&m, 0, &ck));
    ZD_CHECK(zd_str_equal(ck.name, "sid"));
    /* filter by domain */
    zd_cookiemgr_set_filter(&m, "b.dev");
    ZD_CHECK(zd_cookiemgr_rows(&m) == 2);
    ZD_CHECK(zd_cookiemgr_row(&m, 2, &ck) == -ZD_ENOENT);
    /* select + delete */
    zd_cookiemgr_set_filter(&m, NULL);
    ZD_CHECK_OK(zd_cookiemgr_select(&m, 0));
    ZD_CHECK_OK(zd_cookiemgr_delete_selected(&m));
    ZD_CHECK(zd_cookiemgr_rows(&m) == 2);
    ZD_CHECK(zd_cookiemgr_delete_selected(&m) == 0); /* selection follows */
    ZD_CHECK(zd_cookiemgr_rows(&m) == 1);
    ZD_CHECK(zd_cookiemgr_select(&m, 7) == -ZD_ENOENT);
    /* clear all */
    ZD_CHECK(zd_cookiemgr_clear_all(&m) == 1);
    ZD_CHECK(zd_cookiemgr_rows(&m) == 0);
    ZD_CHECK(zd_cookiemgr_delete_selected(&m) == -ZD_ENOENT);
}

static void test_zrealweb(void) {
  /* Real-website end-to-end: the stripped github.com/zeroos page from
   * tools/realweb parsed by zd_webdom, laid out by zd_weblayout, painted
   * by zd_weblayout_paint.  Pools are sized for real pages (webdom.h). */
  static struct zd_webdom dom;
  static struct zd_weblayout lo;
  static struct zd_bitmap bm;
  static uint32_t rw_pixels[1280 * 768];
  struct zd_weblayout_viewport vp;
  struct zd_weblayout_theme theme;
  FILE *f = fopen("tools/realweb/zeroos.html", "rb");
  static char html[1 << 17];
  size_t len;
  int done = 0, rc, x, y, blue = 0, dark = 0, white = 0;

  ZD_CHECK(f != NULL);
  if (!f) return;
  len = fread(html, 1, sizeof(html) - 1, f);
  fclose(f);
  html[len] = 0;

  zd_webdom_init(&dom);
  while (!done) {
    rc = zd_webdom_parse(&dom, html, (uint32_t)len, 65536);
    ZD_CHECK(rc >= 0);
    if (rc < 0) return;
    done = rc;
  }
  /* pinned parse goldens (github.com repo page snapshot) */
  ZD_CHECK(dom.node_count == 1835);
  ZD_CHECK(dom.attr_count == 1400);
  ZD_CHECK(dom.text_len == 3430);
  ZD_CHECK(zd_webdom_link_count(&dom) == 128);

  zd_weblayout_init(&lo);
  vp.width = 1280;
  vp.height = 768;
  vp.base_scale = 2;
  theme.bg = 0x00ffffff; theme.fg = 0x001b1f24; theme.muted = 0x0057606a;
  theme.link = 0x000969da; theme.accent = 0x00cf222e;
  theme.border = 0x00d0d7de; theme.fill = 0x00f6f8fa;
  ZD_CHECK_OK(zd_weblayout_run(&lo, &dom, &vp));
  ZD_CHECK(lo.op_count == 347);
  ZD_CHECK(lo.text_len == 3469);
  ZD_CHECK(zd_weblayout_content_height(&lo) == 6192);

  bm.pixels = rw_pixels;
  bm.width = 1280;
  bm.height = 768;
  bm.stride_px = 1280;
  zd_draw_clear(&bm, theme.bg);
  zd_weblayout_paint(&lo, &bm, 0, &theme);
  for (y = 0; y < 768; ++y)
    for (x = 0; x < 1280; ++x) {
      uint32_t p = rw_pixels[y * 1280 + x];
      if (p == 0x00ffffff) ++white;
      else if (p == 0x000969da) ++blue;
      else if (p == 0x001b1f24 || (p & 0x00ffffff) == 0) ++dark;
    }
  ZD_CHECK(white > 900000);   /* page body is white */
  ZD_CHECK(blue > 30000);     /* real <a> links painted */
  ZD_CHECK(dark > 2500);      /* real text glyphs painted */
  /* link hit-test on real content */
  ZD_CHECK(zd_weblayout_hit_test(&lo, 40, 60, 0) >= -1);
}

static void cookiemgr_paint_smoke(void) {
    static struct zd_cookiejar jar;
    static struct zd_cookiemgr m;
    static struct zd_bitmap bm;
    static uint32_t px[64 * 64];
    static struct zd_theme t;
    struct zd_rect r;
    zd_cookiejar_init(&jar, 0);
    (void)zd_cookiejar_set(&jar, "a.dev", "/", "sid=1", 1000);
    zd_cookiemgr_init(&m, &jar);
    r.x = 0;
    r.y = 0;
    r.w = 64;
    r.h = 64;
    bm.width = 64;
    bm.height = 64;
    bm.stride_px = 64;
    bm.pixels = px;
    t.text_primary = 0xffffff;
    t.text_secondary = 0xcccccc;
    t.text_muted = 0x888888;
    t.surface = 0x202020;
    t.surface_glass = 0x303030;
    t.hairline = 0x404040;
    t.accent = 0x3366ff;
    t.accent_alt = 0x6633ff;
    zd_memset(px, 0, sizeof(px));
    zd_cookiemgr_paint(&m, &bm, &t, r);
    ZD_CHECK(1);
}

void zd_test_zchrome_suite(void) {
    ZD_RUN(test_zrealweb);
    ZD_RUN(chrome_layout_golden);
    ZD_RUN(chrome_tabs);
    ZD_RUN(chrome_omnibox);
    ZD_RUN(chrome_hit_test);
    ZD_RUN(chrome_paint_smoke);
    ZD_RUN(cookiemgr_view);
    ZD_RUN(cookiemgr_paint_smoke);
}
