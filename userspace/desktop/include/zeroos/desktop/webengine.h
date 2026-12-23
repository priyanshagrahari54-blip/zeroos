/* ZBrowser engine orchestrator (Stage 7 browser core).
 *
 * One bounded pipeline per navigation: policy gate -> cache probe ->
 * network fetch -> incremental DOM parse -> layout -> paint.  All work
 * is sliced into `zd_webengine_tick()` quanta so the UI never stalls on
 * a G560-class core.  Tabs share one DOM/layout (the focused page owns
 * them) — unfocused pages hold metadata only, so the whole browser
 * keeps one flat memory footprint regardless of tab count.
 */
#ifndef ZEROOS_DESKTOP_WEBENGINE_H
#define ZEROOS_DESKTOP_WEBENGINE_H

#include <stdint.h>
#include <zeroos/desktop/common.h>
#include <zeroos/desktop/webhttp.h>
#include <zeroos/desktop/webcache.h>
#include <zeroos/desktop/webdom.h>
#include <zeroos/desktop/weblayout.h>
#include <zeroos/desktop/webpolicy.h>
#include <zeroos/desktop/browser.h>

#define ZD_WEBENGINE_TABS    8
#define ZD_WEBENGINE_URL     512
#define ZD_WEBENGINE_TITLE   64
#define ZD_WEBENGINE_HIST    6
#define ZD_WEBENGINE_BODY_CAP 65536u
#define ZD_WEBENGINE_PARSE_BUDGET 2048u

enum zd_webengine_stage {
    ZD_WE_IDLE = 0,
    ZD_WE_FETCHING,
    ZD_WE_PARSING,
    ZD_WE_READY,
    ZD_WE_FAILED
};

struct zd_webengine_config {
    zd_webhttp_connect_fn connect;
    zd_webhttp_read_fn read;
    zd_webhttp_write_fn write;
    zd_webhttp_close_fn close;
    zd_webhttp_resolve_fn resolve;
    void *io_ctx;
    uint32_t parse_budget;     /* 0 = default */
    uint8_t private_mode;
    uint8_t allow_downgrade;
};

struct zd_webengine_page {
    uint8_t used;
    uint8_t stage;             /* enum zd_webengine_stage */
    char url[ZD_WEBENGINE_URL];
    char title[ZD_WEBENGINE_TITLE];
    int32_t scroll_y;
    uint8_t zoom;              /* 1..4 */
    uint32_t doc_bytes;
    int last_error;
    char hist[ZD_WEBENGINE_HIST][ZD_WEBENGINE_URL];
    uint32_t hist_count, hist_pos;
    uint32_t tab_id;           /* zd_browser lifecycle id */
};

struct zd_webengine {
    struct zd_webhttp http;
    struct zd_webcache cache;
    struct zd_webdom dom;
    struct zd_weblayout layout;
    struct zd_webpolicy policy;
    struct zd_browser tabs;
    struct zd_webengine_page pages[ZD_WEBENGINE_TABS];
    uint32_t focused;          /* page slot, UINT32_MAX = none */
    char body[ZD_WEBENGINE_BODY_CAP];
    uint32_t body_len;
    char fetch_url[ZD_WEBENGINE_URL];
    uint32_t fetch_hops;
    struct zd_webengine_config cfg;
    uint32_t secure_page;
    struct {
        uint32_t navigations, cache_hits, cache_revalidations, fetches,
                 redirects, blocked, ticks, parse_quanta, layouts,
                 failures, crashes, recoveries;
    } stats;
};

void zd_webengine_init(struct zd_webengine *e,
                       const struct zd_webengine_config *cfg);

/* Tab management (lifecycle is delegated to zd_browser). */
int zd_webengine_new_tab(struct zd_webengine *e, uint32_t *slot_out);
int zd_webengine_close_tab(struct zd_webengine *e, uint32_t slot);
int zd_webengine_focus(struct zd_webengine *e, uint32_t slot);

/* Navigate a tab.  0 accepted (pipeline started), -ZD_EPERM blocked,
 * -ZD_EINVAL bad url, -ZD_ENOSPC capacity. */
int zd_webengine_navigate(struct zd_webengine *e, uint32_t slot,
                          const char *url, uint64_t now_ms);

/* Advance every pipeline by one bounded quantum.  Returns the number
 * of pipelines still busy. */
uint32_t zd_webengine_tick(struct zd_webengine *e, uint64_t now_ms);

/* Focused-page views. */
int zd_webengine_back(struct zd_webengine *e, uint64_t now_ms);
int zd_webengine_forward(struct zd_webengine *e, uint64_t now_ms);
void zd_webengine_scroll(struct zd_webengine *e, int32_t dy);
void zd_webengine_zoom(struct zd_webengine *e, uint8_t zoom);
uint32_t zd_webengine_find(struct zd_webengine *e, const char *needle);
int32_t zd_webengine_link_at(struct zd_webengine *e, int32_t x, int32_t y);
void zd_webengine_paint(struct zd_webengine *e, struct zd_bitmap *bm,
                        const struct zd_weblayout_theme *theme);

/* Renderer isolation: crash the focused renderer and recover it
 * (reload from cache/network). */
void zd_webengine_renderer_crash(struct zd_webengine *e, uint64_t now_ms);
int zd_webengine_recover(struct zd_webengine *e, uint64_t now_ms);

int zd_webengine_stage(const struct zd_webengine *e, uint32_t slot);

/* Incognito: runtime private-browsing toggle. Enabling wipes per-tab
 * history, turns policy private and disables the HTTP cache (existing
 * entries dropped); disabling re-enables recording — history stays empty
 * until the next navigation. */
void zd_webengine_set_private(struct zd_webengine *e, uint8_t on);
const char *zd_webengine_title(const struct zd_webengine *e, uint32_t slot);

#endif /* ZEROOS_DESKTOP_WEBENGINE_H */
