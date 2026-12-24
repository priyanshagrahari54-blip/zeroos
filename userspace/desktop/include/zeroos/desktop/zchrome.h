/* Arc browser chrome + cookie manager UI (S6 remainder).
 *
 * The browser UI surface of docs/zbrowser.md: "Arc-style floating rounded
 * tabs + slim omnibox" and the "full cookie manager" dialog.  Layout is
 * pure integer geometry (golden-testable); painting composes paint.h
 * vocabulary (chips, glass, pills) over draw.h text.  Freestanding: no
 * libc, no heap.  The chrome is a view-model: it never owns documents,
 * it owns presentation state (tab labels, omnibox text, selection).
 *
 * Layout contract (all rects absolute, integer):
 *   tab strip   y = win.y + 8,  h = 36          (floating capsules)
 *   each tab    w = min(160, avail/ntabs), gap 8, first x = win.x + 12
 *   new-tab     36 x 36, at the right end of the strip
 *   omnibox     y = win.y + 52, h = 32, x = win.x + 12, w = win.w - 24
 *   content     y = omnibox.y + 40 .. win.y + win.h - 8
 */
#ifndef ZEROOS_DESKTOP_ZCHROME_H
#define ZEROOS_DESKTOP_ZCHROME_H

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/draw.h>
#include <zeroos/desktop/paint.h>
#include <zeroos/desktop/theme.h>
#include <zeroos/desktop/webcookie.h>

#define ZCHROME_MAX_TABS 12u
#define ZCHROME_LABEL 32u
#define ZCHROME_URL 256u
#define ZCHROME_FILTER 32u
#define ZCHROME_ROWS 8u

struct zd_chrome_tab {
    char label[ZCHROME_LABEL];
    uint8_t used;
    uint8_t loading;
};

/* security indicator states for the omnibox */
enum zd_chrome_security {
    ZCHROME_SEC_NONE = 0,     /* about:/file: — neutral */
    ZCHROME_SEC_HTTPS,        /* TLS — show lock + host */
    ZCHROME_SEC_HTTP,         /* plain http — "Not secure" warning */
    ZCHROME_SEC_MIXED         /* https page with blocked mixed content */
};

struct zd_chrome {
    struct zd_rect win;
    struct zd_chrome_tab tabs[ZCHROME_MAX_TABS];
    uint32_t ntabs;
    uint32_t active;
    /* omnibox state */
    char url[ZCHROME_URL];
    uint32_t url_len;
    uint32_t cursor;   /* byte cursor 0..url_len */
    uint8_t editing;
    uint8_t security;  /* enum zd_chrome_security — lock / Not secure chip */
    /* layout cache (filled by zd_chrome_layout) */
    struct zd_rect tab_strip;
    struct zd_rect tab_rects[ZCHROME_MAX_TABS];
    struct zd_rect new_tab_btn;
    struct zd_rect omnibox;
    struct zd_rect content;
};

enum zd_chrome_hit {
    ZCHROME_HIT_NONE = 0,
    ZCHROME_HIT_TAB,      /* *out_idx = tab index */
    ZCHROME_HIT_NEW_TAB,
    ZCHROME_HIT_OMNIBOX,
    ZCHROME_HIT_CONTENT
};

void zd_chrome_init(struct zd_chrome *c, struct zd_rect win);
/* returns tab index or negative desktop error */
int zd_chrome_add_tab(struct zd_chrome *c, const char *label);
int zd_chrome_close_tab(struct zd_chrome *c, uint32_t idx);
int zd_chrome_select(struct zd_chrome *c, uint32_t idx);
void zd_chrome_set_url(struct zd_chrome *c, const char *url);
/* set the omnibox security indicator (enum zd_chrome_security) */
void zd_chrome_set_security(struct zd_chrome *c, int state);
/* omnibox editing; returns 0 ok, -ZD_EOVERFLOW when full */
int zd_chrome_omnibox_char(struct zd_chrome *c, char ch);
int zd_chrome_omnibox_backspace(struct zd_chrome *c);
void zd_chrome_layout(struct zd_chrome *c);
enum zd_chrome_hit zd_chrome_hit_test(const struct zd_chrome *c, int32_t x,
                                      int32_t y, uint32_t *out_idx);
void zd_chrome_paint(struct zd_chrome *c, struct zd_bitmap *bm,
                     const struct zd_theme *t);

/* ---- cookie manager UI over webcookie ---- */
struct zd_cookiemgr {
    struct zd_cookiejar *jar;
    char filter[ZCHROME_FILTER];
    uint32_t scroll;
    int32_t selected; /* index into the FILTERED view, -1 = none */
};

void zd_cookiemgr_init(struct zd_cookiemgr *m, struct zd_cookiejar *j);
void zd_cookiemgr_set_filter(struct zd_cookiemgr *m, const char *text);
uint32_t zd_cookiemgr_rows(const struct zd_cookiemgr *m);
/* row i of the filtered view -> out; 0 ok, -ZD_ENOENT past end */
int zd_cookiemgr_row(const struct zd_cookiemgr *m, uint32_t i,
                     struct zd_cookie *out);
int zd_cookiemgr_select(struct zd_cookiemgr *m, int32_t i);
/* delete the selected cookie; 0 ok, -ZD_ENOENT none selected/gone */
int zd_cookiemgr_delete_selected(struct zd_cookiemgr *m);
uint32_t zd_cookiemgr_clear_all(struct zd_cookiemgr *m);
void zd_cookiemgr_paint(const struct zd_cookiemgr *m, struct zd_bitmap *bm,
                        const struct zd_theme *t, struct zd_rect r);

#endif /* ZEROOS_DESKTOP_ZCHROME_H */
