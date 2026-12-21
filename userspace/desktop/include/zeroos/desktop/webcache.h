#ifndef ZEROOS_DESKTOP_WEBCACHE_H
#define ZEROOS_DESKTOP_WEBCACHE_H

/* Private HTTP response cache for the browser (RFC 9111 subset).
 *
 * Fixed storage: WC_SLOTS entries, each with a WC_BODY_MAX body buffer.
 * No heap.  Time is injected in unix seconds, so the cache is deterministic.
 *
 * Rules implemented:
 *   - Storable: GET responses with a cacheable status and no "no-store".
 *     A response with "Vary" is not stored (we do not track request headers).
 *   - Fresh: age < max-age, or age < (Expires - Date) when no max-age.  No
 *     heuristic freshness: a response without explicit lifetime is stale.
 *   - Stale with a validator (ETag or Last-Modified): revalidate with
 *     conditional headers; a 304 refreshes the entry without a new body.
 *   - "no-cache" and "must-revalidate" make an entry revalidate before use.
 *   - Unsafe methods (POST, PUT, DELETE, PATCH) invalidate the URL.
 *
 * Keys are the canonical request URL (scheme://host[:port]/path?query),
 * built by the caller from a validated zd_url. */

#include <zeroos/desktop/common.h>

#define WC_SLOTS 16
#define WC_BODY_MAX 8192
#define WC_KEY_MAX 256
#define WC_VALIDATOR_MAX 128
#define WC_MAX_AGE_CAP 31536000u /* one year, RFC 9111 4.2.3 practice */

enum wc_lookup {
    WC_MISS = 0,
    WC_FRESH = 1,             /* serve the stored body */
    WC_REVALIDATE = 2,        /* send conditional request, then wc_refresh() */
    WC_STALE = 3              /* no validator: fetch the full response */
};

struct wc_view {
    uint16_t status;
    const uint8_t *body;
    uint32_t body_len;
};

/* Parsed inputs for storing one response.  The caller copies the relevant
 * fields out of its webhttp response. */
struct wc_meta {
    uint16_t status;
    const char *cache_control;   /* may be NULL */
    uint32_t cache_control_len;
    const char *expires;         /* HTTP-date or NULL */
    uint32_t expires_len;
    const char *date;            /* HTTP-date or NULL */
    uint32_t date_len;
    const char *etag;            /* may be NULL */
    uint32_t etag_len;
    const char *last_modified;   /* HTTP-date or NULL */
    uint32_t last_modified_len;
    uint8_t has_vary;
};

struct wc_cache {
    uint32_t tick;
    struct wc_slot {
        uint8_t used;
        uint8_t must_revalidate;
        uint16_t status;
        uint16_t key_len;
        uint16_t etag_len;
        uint16_t lm_len;
        uint32_t body_len;
        uint64_t stored_at;      /* unix seconds when received */
        uint64_t fresh_until;    /* unix seconds; 0 = no explicit lifetime */
        uint32_t last_used;
        char key[WC_KEY_MAX];
        char etag[WC_VALIDATOR_MAX];
        char last_modified[WC_VALIDATOR_MAX];
        uint8_t body[WC_BODY_MAX];
    } slot[WC_SLOTS];
};

void wc_init(struct wc_cache *c);

/* Stores a GET response.  Returns 0 when stored, 1 when the response is not
 * storable (no-store, Vary, uncacheable status), -ZD_EINVAL for bad input,
 * -ZD_ENOSPC when the body does not fit a slot.  Evicts the least recently
 * used entry when all slots are taken. */
int wc_store(struct wc_cache *c, const char *key, const struct wc_meta *m,
             const uint8_t *body, uint32_t body_len, uint64_t now);

/* Looks up a URL.  On WC_FRESH or WC_REVALIDATE/WC_STALE, out is filled
 * (for WC_REVALIDATE and WC_STALE the view is the stored response). */
int wc_lookup(struct wc_cache *c, const char *key, uint64_t now, struct wc_view *out);

/* Builds conditional request headers for a revalidation of key.  Writes
 * "If-None-Match: ...\r\nIf-Modified-Since: ...\r\n" lines (only the ones the
 * entry has) into out.  Returns the length, 0 if no validator, or
 * -ZD_ENOENT / -ZD_EOVERFLOW. */
int wc_conditional_headers(struct wc_cache *c, const char *key, char *out, uint32_t cap);

/* Applies a 304 Not Modified: refreshes the stored lifetime from the new
 * Cache-Control / Expires / Date headers.  Returns 0, or -ZD_ENOENT. */
int wc_refresh(struct wc_cache *c, const char *key, const struct wc_meta *m, uint64_t now);

/* Removes one URL.  Returns 1 if an entry was removed, else 0. */
int wc_invalidate(struct wc_cache *c, const char *key);

/* Removes every entry (private browsing, clear-data). */
void wc_clear(struct wc_cache *c);

uint32_t wc_count(const struct wc_cache *c);

/* Parses an IMF-fixdate ("Sun, 06 Nov 1994 08:49:37 GMT") into unix seconds.
 * Returns 0 on success, -ZD_EINVAL otherwise.  Only IMF-fixdate is accepted;
 * the obsolete RFC 850 and asctime forms are rejected. */
int wc_parse_http_date(const char *s, uint32_t len, uint64_t *unix_seconds);

#endif
