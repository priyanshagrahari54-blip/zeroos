#ifndef ZEROOS_DESKTOP_WEBENGINE_H
#define ZEROOS_DESKTOP_WEBENGINE_H

/* Page pipeline for the browser content side (webengine).
 *
 * STATUS: PARTIAL.  Verified on the host only, by unit tests (test_webengine.c).
 *
 * wen_load() takes an HTML document that has already been fetched and does
 * four things, in order:
 *   1. parses it into a webdom tree;
 *   2. checks every subresource reference (img src, script src, link
 *      stylesheet href) against webpolicy for the page URL and its CSP.
 *      Subresources are never fetched here: the caller fetches the allowed
 *      ones.  A blocked reference is counted and nothing is loaded;
 *   3. runs each inline <script> with zjs, when the CSP allows inline script
 *      ('unsafe-inline' under script-src or default-src).  Scripts see no DOM:
 *      they can compute and print() only.  Their output is collected;
 *   4. lays the document out with weblayout for the viewport width.
 *
 * Relative URLs are resolved against the page origin only (no base path, no
 * <base> element).  Documents loaded this way have no network side effects.
 * Known gaps: scripts cannot modify the document, CSS is not applied, and
 * there is no cookie, storage or fetch API. */

#include <zeroos/desktop/webdom.h>
#include <zeroos/desktop/weblayout.h>
#include <zeroos/desktop/webpolicy.h>
#include <zeroos/desktop/zjs.h>

#define WEN_URL_MAX 256
#define WEN_CSP_MAX 512
#define WEN_SCRIPT_OUT 1024
#define WEN_RESOLVED_MAX 512

struct wen_stats {
    uint32_t subresources;      /* references checked */
    uint32_t allowed;           /* may be fetched by the caller */
    uint32_t blocked;           /* refused by webpolicy (mixed, CSP, scheme) */
    uint32_t inline_scripts;    /* inline <script> elements found */
    uint32_t scripts_run;
    uint32_t scripts_blocked;   /* refused by CSP */
    uint32_t script_errors;     /* zjs failure, including output overflow */
};

/* Caller-owned (about 40 KB: includes the zjs VM and the document). */
struct wen_engine {
    char url[WEN_URL_MAX];
    struct wp_origin origin;
    char csp[WEN_CSP_MAX];
    uint32_t csp_len;
    struct wd_doc doc;
    struct wl_layout layout;
    struct zjs_vm vm;
    char script_out[WEN_SCRIPT_OUT];
    uint32_t script_out_len;
    struct wen_stats stats;
    int loaded;
};

void wen_init(struct wen_engine *e);

/* Loads a document for url, with an optional CSP header (csp may be NULL when
 * csp_len is 0) and a viewport width.  Returns 0; -ZD_EINVAL for a bad URL,
 * NULL arguments or a viewport weblayout rejects; -ZD_EOVERFLOW for a URL or
 * CSP longer than its limit; or the webdom/weblayout error. */
int wen_load(struct wen_engine *e, const char *url, const char *html, uint32_t html_len,
             const char *csp, uint32_t csp_len, uint32_t viewport_w);

const struct wen_stats *wen_stats(const struct wen_engine *e);

/* Output of all scripts that ran, in order. */
const char *wen_script_output(const struct wen_engine *e, uint32_t *len);

#endif
