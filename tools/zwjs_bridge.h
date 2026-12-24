/* zwjs_bridge.h — ZeroBrowser DOM<->JavaScript bridge.
 *
 * Wires the in-tree zjs engine (real JS: lexer->parser->bytecode->VM,
 * freestanding, fixed pools) to the webdom DOM of the current tab, so
 * pages can run <script> blocks that read and modify the document like
 * a real browser:
 *
 *   document.getElementById("x").textContent = "hi"
 *   document.getElementById("x").innerHTML  = "<b>bold</b>"
 *   document.querySelector("#x"), document.title = "..."
 *   document.write("<p>more</p>")
 *   console.log(...) / alert(...)
 *   location.href = "..."          (navigates)
 *   el.onclick = function(){...}   (link clicks dispatch it)
 *   setTimeout(fn, ms)             (pumped from the message loop)
 *   window.onload = function(){...}
 *
 * External <script src=...> are fetched through the host's fetch hook
 * (relative URLs are resolved by the host against the page URL).
 *
 * Honest limits (fixed-pool engine, no heap): no prototypes/closures,
 * no addEventListener, no fetch/XHR yet, strings cap at 160 chars per
 * concat.  Everything is regression-tested by tools/zwbrowser_test.c on
 * Linux.
 */
#ifndef ZWJS_BRIDGE_H
#define ZWJS_BRIDGE_H

#include <stdint.h>
#include <stddef.h>
#include "zeroos/desktop/webdom.h"

struct zwjs_host {
    void (*status)(const char *msg, void *ud);
    uint64_t (*now_ms)(void *ud);
    /* Fetch an external resource such as <script src=...>.  `src` is the
     * raw attribute value and `page_url` the page it appeared on — the
     * host resolves relative URLs.  Writes at most cap bytes to out and
     * returns the byte count, or negative on failure.  Optional: NULL
     * keeps the old "src= skipped" behaviour. */
    int (*fetch)(void *ud, const char *page_url, const char *src,
                 char *out, uint32_t cap);
    /* document.cookie: get = "a=1; b=2" for this page's URL, set = one
     * "name=value; ..." cookie string.  Both optional (NULL = no jar). */
    int (*cookie_get)(void *ud, const char *page_url, char *out, uint32_t cap);
    int (*cookie_set)(void *ud, const char *page_url, const char *cookie);
    /* localStorage: per-origin key/value store (browser persists it). */
    int (*ls_get)(void *ud, const char *page_url, const char *key,
                  char *out, uint32_t cap);
    int (*ls_set)(void *ud, const char *page_url, const char *key,
                  const char *val);
    int (*ls_del)(void *ud, const char *page_url, const char *key);
    int (*ls_clear)(void *ud, const char *page_url);
    int (*ls_len)(void *ud, const char *page_url);
    int (*ls_key)(void *ud, const char *page_url, int idx, char *out,
                  uint32_t cap);
    void *ud;
};

/* Reset the engine for a freshly parsed page and execute every inline
 * <script> in document order.  Returns the number of scripts that ran
 * (>= 0), or -1 on engine bootstrap failure.  DOM mutations made by
 * scripts are applied before returning. */
int zwjs_run_page(struct zd_webdom *dom, const char *url, const char *title,
                  const struct zwjs_host *host);

/* 1 when the engine has a live page (scripts ran or bootstrap ok). */
int zwjs_active(void);

/* 1 when the last run/tick/click changed the DOM (caller re-lays-out). */
int zwjs_take_dirty(void);

/* Pending side effects recorded by scripts; each returns 1 and fills
 * `out` when something was requested. */
int zwjs_take_nav(char *out, size_t cap);
int zwjs_take_title(char *out, size_t cap);

/* Dispatch a click to the element chain starting at DOM node `node`
 * (the <a> node from the layout hit test walks up through parents).
 * Returns 1 when a JS onclick handler consumed the click. */
int zwjs_click(struct zd_webdom *dom, int32_t node);

/* Test/debug: evaluate JS against the live page engine. */
int zwjs_debug_eval(const char *src, double *out);

/* Run due setTimeout callbacks.  Returns the number of callbacks run. */
int zwjs_pump_timers(struct zd_webdom *dom);

/* Dispatch a key press to window.onkeydown + document 'keydown'
 * listeners.  Returns 1 when a handler ran, 2 when it also changed the
 * DOM, 0 when nobody listened. */
int zwjs_key(int keycode);

/* Widevine CDM availability for navigator.requestMediaKeySystemAccess.
 * The browser sets zwjs_cdm_probe_host to 1 when it successfully loaded
 * Google's own widevinecdm.dll; zwjs_cdm_fake_set() forces the answer
 * for tests (-1 restores the host value). */
extern int zwjs_cdm_probe_host;
void zwjs_cdm_fake_set(int v);

/* MediaSource (MSE-lite): the accumulated fMP4 bytes and the pending
 * sourceopen id.  The browser writes the bytes to a temp file and plays
 * it through DirectShow when a <video src="blob:..."> is clicked. */
int zwjs_ms_take_pending(void);
int zwjs_ms_fire_sourceopen(void);
uint32_t zwjs_ms_data(const uint8_t **out);
void zwjs_ms_reset(void);
extern char g_ms_tmp_path[512];

#endif /* ZWJS_BRIDGE_H */
