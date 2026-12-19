/* ZBrowser HTTP cache (Stage 7 browser core).
 *
 * A fixed-capacity, byte-budgeted response cache: the entry pool and
 * the body arena are both inline, so the browser's disk+network working
 * set is one bounded block (the G560 profile targets <= 64 KiB of
 * cache — repeat navigations then cost zero network bytes).
 *
 * Contract:
 *  - LRU eviction by `last_used_ms`; arena compaction keeps bodies
 *    packed, no heap, no fragmentation;
 *  - freshness from Cache-Control max-age (fresh -> served direct),
 *    anything else stale -> conditional revalidation (ETag /
 *    Last-Modified validators round-trip as If-None-Match /
 *    If-Modified-Since and a 304 refreshes freshness in place);
 *  - no-store / private responses are never written; private browsing
 *    disables the cache entirely (read + write bypass);
 *  - body pointers are valid until the next mutating call.
 */
#ifndef ZEROOS_DESKTOP_WEBCACHE_H
#define ZEROOS_DESKTOP_WEBCACHE_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#define ZD_WEBCACHE_ENTRIES 16
#define ZD_WEBCACHE_ARENA   65536u /* total body budget, bytes */
#define ZD_WEBCACHE_URL_MAX 384
#define ZD_WEBCACHE_ETAG_MAX 64
#define ZD_WEBCACHE_TIME_MAX 48

enum zd_webcache_state {
    ZD_WEBCACHE_MISS = 0,   /* not cached */
    ZD_WEBCACHE_FRESH,      /* serve directly */
    ZD_WEBCACHE_STALE       /* revalidate with the stored validators */
};

struct zd_webcache_entry {
    char url[ZD_WEBCACHE_URL_MAX];
    uint64_t url_hash;
    uint32_t body_off;      /* offset into the arena */
    uint32_t body_len;
    uint32_t status;
    uint64_t stored_ms;
    uint64_t fresh_until_ms;
    uint64_t last_used_ms;
    char etag[ZD_WEBCACHE_ETAG_MAX];
    char last_modified[ZD_WEBCACHE_TIME_MAX];
    uint8_t used;
    uint8_t has_etag;
    uint8_t has_last_modified;
};

struct zd_webcache_store_req {
    const char *url;
    uint32_t status;
    const char *etag;            /* may be NULL */
    const char *last_modified;   /* may be NULL */
    uint32_t max_age_secs;       /* 0 = no explicit freshness (stale) */
    const uint8_t *body;
    uint32_t body_len;
    uint64_t now_ms;
    uint8_t no_store;            /* Cache-Control: no-store/private */
};

struct zd_webcache {
    struct zd_webcache_entry entries[ZD_WEBCACHE_ENTRIES];
    uint8_t arena[ZD_WEBCACHE_ARENA];
    uint32_t arena_used;
    uint8_t disabled;            /* private browsing */
    struct {
        uint32_t hits, misses, stale, stores, store_rejects,
                 revalidations, evictions, invalidations, bytes_served;
    } stats;
};

void zd_webcache_init(struct zd_webcache *c);
/* Private browsing: 1 disables reads and writes (fail closed). */
void zd_webcache_set_disabled(struct zd_webcache *c, uint8_t disabled);

/* Classify `url` at `now_ms`; entry_out may be NULL.  Returns the
 * enum zd_webcache_state. */
int zd_webcache_probe(struct zd_webcache *c, const char *url,
                      uint64_t now_ms, const struct zd_webcache_entry **entry_out);

/* Store (or replace) an entry.  Bodies larger than the remaining
 * budget evict LRU entries; if the body can never fit, only the
 * metadata is kept (revalidation record) and -ZD_ENOSPC is returned.
 * no_store/disabled -> 0 with nothing written. */
int zd_webcache_store(struct zd_webcache *c,
                      const struct zd_webcache_store_req *req,
                      const struct zd_webcache_entry **entry_out);

/* A 304 response for `url`: refresh freshness (+ validators) in place. */
int zd_webcache_revalidated(struct zd_webcache *c, const char *url,
                            uint32_t max_age_secs, const char *etag,
                            const char *last_modified, uint64_t now_ms);

void zd_webcache_invalidate(struct zd_webcache *c, const char *url);
void zd_webcache_flush(struct zd_webcache *c);

const uint8_t *zd_webcache_body(const struct zd_webcache *c,
                                const struct zd_webcache_entry *e,
                                uint32_t *len_out);

/* Parse "max-age=N" (+ no-store/no-cache flags) out of a Cache-Control
 * value.  Returns 1 when max-age was present, 0 otherwise. */
int zd_webcache_parse_control(const char *value, uint32_t *max_age_out,
                              uint8_t *no_store_out);

#endif /* ZEROOS_DESKTOP_WEBCACHE_H */
