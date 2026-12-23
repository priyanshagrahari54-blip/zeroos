/* ZBrowser HTTP cache.  See webcache.h. */
#include <zeroos/desktop/webcache.h>

static uint32_t c_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static void c_copy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    if (!d || !cap)
        return;
    if (!s) {
        d[0] = 0;
        return;
    }
    while (s[i] && i + 1 < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static char c_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int c_equal_ci(const char *a, const char *b) {
    uint32_t i = 0;
    while (a[i] && b[i]) {
        if (c_lower(a[i]) != c_lower(b[i]))
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static int c_token(const char *s, const char *token) {
    /* case-insensitive token match on comma/; delimited lists */
    uint32_t i = 0, t;
    if (!s || !token)
        return 0;
    while (s[i]) {
        while (s[i] == ',' || s[i] == ';' || s[i] == ' ')
            ++i;
        t = 0;
        while (token[t] && s[i + t] &&
               c_lower(s[i + t]) == c_lower(token[t]))
            ++t;
        if (!token[t] && (s[i + t] == 0 || s[i + t] == ',' ||
                          s[i + t] == ';' || s[i + t] == ' ' ||
                          s[i + t] == '='))
            return 1;
        while (s[i] && s[i] != ',' && s[i] != ';')
            ++i;
    }
    return 0;
}

static int c_parse_u32(const char *s, uint32_t *out) {
    uint32_t v = 0, i = 0;
    if (!s || s[0] < '0' || s[0] > '9')
        return -ZD_EINVAL;
    while (s[i] >= '0' && s[i] <= '9') {
        if (v > (0xffffffffu - (uint32_t)(s[i] - '0')) / 10u)
            return -ZD_EOVERFLOW;
        v = v * 10u + (uint32_t)(s[i] - '0');
        ++i;
    }
    *out = v;
    return 0;
}

int zd_webcache_parse_control(const char *value, uint32_t *max_age_out,
                              uint8_t *no_store_out) {
    uint32_t i = 0;
    int found = 0;

    if (max_age_out)
        *max_age_out = 0;
    if (no_store_out)
        *no_store_out = 0;
    if (!value)
        return 0;
    if (c_token(value, "no-store") || c_token(value, "private")) {
        if (no_store_out)
            *no_store_out = 1;
    }
    while (value[i]) {
        if (c_lower(value[i]) == 'm' &&
            c_lower(value[i + 1]) == 'a' &&
            c_lower(value[i + 2]) == 'x' &&
            c_lower(value[i + 3]) == '-' &&
            c_lower(value[i + 4]) == 'a' &&
            c_lower(value[i + 5]) == 'g' &&
            c_lower(value[i + 6]) == 'e' &&
            value[i + 7] == '=') {
            uint32_t age = 0;
            if (c_parse_u32(value + i + 8, &age) == 0) {
                if (max_age_out)
                    *max_age_out = age;
                found = 1;
            }
        }
        ++i;
    }
    return found;
}

static struct zd_webcache_entry *e_find(struct zd_webcache *c,
                                        const char *url, uint64_t hash) {
    uint32_t i;
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i) {
        struct zd_webcache_entry *e = &c->entries[i];
        if (e->used && e->url_hash == hash && c_equal_ci(e->url, url))
            return e;
    }
    return 0;
}

static struct zd_webcache_entry *e_lru(struct zd_webcache *c) {
    uint32_t i;
    struct zd_webcache_entry *oldest = 0;
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i) {
        struct zd_webcache_entry *e = &c->entries[i];
        if (!e->used)
            return e;
        if (!oldest || e->last_used_ms < oldest->last_used_ms)
            oldest = e;
    }
    return oldest;
}

/* Move live bodies down to be contiguous at offset 0. */
static void arena_compact(struct zd_webcache *c) {
    uint8_t done[ZD_WEBCACHE_ENTRIES];
    uint32_t slot, offset = 0, i;

    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i)
        done[i] = 0;
    for (slot = 0; slot < ZD_WEBCACHE_ENTRIES; ++slot) {
        uint32_t best = ZD_WEBCACHE_ENTRIES;
        for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i) {
            struct zd_webcache_entry *e = &c->entries[i];
            if (!e->used || done[i])
                continue;
            if (best == ZD_WEBCACHE_ENTRIES ||
                e->body_off < c->entries[best].body_off)
                best = i;
        }
        if (best == ZD_WEBCACHE_ENTRIES)
            break;
        {
            struct zd_webcache_entry *e = &c->entries[best];
            if (e->body_len) {
                if (e->body_off != offset) {
                    uint32_t k;
                    for (k = 0; k < e->body_len; ++k)
                        c->arena[offset + k] = c->arena[e->body_off + k];
                }
                e->body_off = offset;
                offset += e->body_len;
            }
            done[best] = 1;
        }
    }
    c->arena_used = offset;
}

void zd_webcache_init(struct zd_webcache *c) {
    if (!c)
        return;
    zd_memset(c, 0, sizeof(*c));
}

void zd_webcache_set_disabled(struct zd_webcache *c, uint8_t disabled) {
    if (!c)
        return;
    c->disabled = disabled ? 1 : 0;
    if (c->disabled)
        zd_webcache_flush(c);
}

int zd_webcache_probe(struct zd_webcache *c, const char *url,
                      uint64_t now_ms,
                      const struct zd_webcache_entry **entry_out) {
    struct zd_webcache_entry *e;

    if (entry_out)
        *entry_out = 0;
    if (!c || !url || !url[0])
        return ZD_WEBCACHE_MISS;
    if (c->disabled) {
        c->stats.misses++;
        return ZD_WEBCACHE_MISS;
    }
    e = e_find(c, url, zd_hash64(url));
    if (!e) {
        c->stats.misses++;
        return ZD_WEBCACHE_MISS;
    }
    e->last_used_ms = now_ms;
    if (entry_out)
        *entry_out = e;
    if (e->fresh_until_ms > now_ms) {
        c->stats.hits++;
        c->stats.bytes_served += e->body_len;
        return ZD_WEBCACHE_FRESH;
    }
    c->stats.stale++;
    return ZD_WEBCACHE_STALE;
}

static struct zd_webcache_entry *e_oldest_used(struct zd_webcache *c) {
    uint32_t i;
    struct zd_webcache_entry *oldest = 0;
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i) {
        struct zd_webcache_entry *e = &c->entries[i];
        if (!e->used)
            continue;
        if (!oldest || e->last_used_ms < oldest->last_used_ms)
            oldest = e;
    }
    return oldest;
}

static void e_free(struct zd_webcache *c, struct zd_webcache_entry *e) {
    e->used = 0;
    e->body_len = 0;
    e->body_off = 0;
    (void)c;
}

int zd_webcache_store(struct zd_webcache *c,
                      const struct zd_webcache_store_req *req,
                      const struct zd_webcache_entry **entry_out) {
    struct zd_webcache_entry *e;
    uint64_t hash;
    uint32_t guard = 0;
    int metadata_only = 0;

    if (entry_out)
        *entry_out = 0;
    if (!c || !req || !req->url || !req->url[0] ||
        c_len(req->url) >= ZD_WEBCACHE_URL_MAX)
        return -ZD_EINVAL;
    if (c->disabled || req->no_store || req->status != 200) {
        /* private mode / no-store / non-200: nothing is written */
        return 0;
    }
    hash = zd_hash64(req->url);

    /* Replace an existing entry for the same URL in place. */
    e = e_find(c, req->url, hash);
    if (e) {
        e_free(c, e);
        arena_compact(c);
    } else {
        e = e_lru(c);
        if (e->used) {
            c->stats.evictions++;
            e_free(c, e);
            arena_compact(c);
        }
    }

    if (req->body_len > ZD_WEBCACHE_ARENA) {
        metadata_only = 1; /* can never fit: keep revalidation data */
    } else {
        /* evict until the body fits the budget */
        while (c->arena_used + req->body_len > ZD_WEBCACHE_ARENA &&
               guard < ZD_WEBCACHE_ENTRIES + 1) {
            struct zd_webcache_entry *victim = e_oldest_used(c);
            if (!victim)
                break;
            c->stats.evictions++;
            e_free(c, victim);
            arena_compact(c);
            ++guard;
        }
        if (c->arena_used + req->body_len > ZD_WEBCACHE_ARENA)
            metadata_only = 1;
    }

    zd_memset(e, 0, sizeof(*e));
    c_copy(e->url, ZD_WEBCACHE_URL_MAX, req->url);
    e->url_hash = hash;
    e->status = req->status;
    e->stored_ms = req->now_ms;
    e->last_used_ms = req->now_ms;
    if (req->max_age_secs)
        e->fresh_until_ms =
            req->now_ms + (uint64_t)req->max_age_secs * 1000u;
    if (req->etag && req->etag[0]) {
        c_copy(e->etag, ZD_WEBCACHE_ETAG_MAX, req->etag);
        e->has_etag = 1;
    }
    if (req->last_modified && req->last_modified[0]) {
        c_copy(e->last_modified, ZD_WEBCACHE_TIME_MAX, req->last_modified);
        e->has_last_modified = 1;
    }
    e->used = 1;
    if (!metadata_only && req->body_len) {
        uint32_t i;
        e->body_off = c->arena_used;
        e->body_len = req->body_len;
        for (i = 0; i < req->body_len; ++i)
            c->arena[e->body_off + i] = req->body[i];
        c->arena_used += req->body_len;
    }
    c->stats.stores++;
    if (metadata_only) {
        c->stats.store_rejects++;
        if (entry_out)
            *entry_out = e;
        return -ZD_ENOSPC;
    }
    if (entry_out)
        *entry_out = e;
    return 0;
}

int zd_webcache_revalidated(struct zd_webcache *c, const char *url,
                            uint32_t max_age_secs, const char *etag,
                            const char *last_modified, uint64_t now_ms) {
    struct zd_webcache_entry *e;

    if (!c || !url || !url[0])
        return -ZD_EINVAL;
    if (c->disabled)
        return 0;
    e = e_find(c, url, zd_hash64(url));
    if (!e)
        return -ZD_ENOENT;
    if (max_age_secs)
        e->fresh_until_ms = now_ms + (uint64_t)max_age_secs * 1000u;
    else
        e->fresh_until_ms = now_ms; /* stale again immediately */
    if (etag && etag[0]) {
        c_copy(e->etag, ZD_WEBCACHE_ETAG_MAX, etag);
        e->has_etag = 1;
    }
    if (last_modified && last_modified[0]) {
        c_copy(e->last_modified, ZD_WEBCACHE_TIME_MAX, last_modified);
        e->has_last_modified = 1;
    }
    e->last_used_ms = now_ms;
    e->stored_ms = now_ms;
    c->stats.revalidations++;
    return 0;
}

void zd_webcache_invalidate(struct zd_webcache *c, const char *url) {
    struct zd_webcache_entry *e;
    if (!c || !url)
        return;
    e = e_find(c, url, zd_hash64(url));
    if (e) {
        e_free(c, e);
        arena_compact(c);
        c->stats.invalidations++;
    }
}

void zd_webcache_flush(struct zd_webcache *c) {
    uint32_t i;
    if (!c)
        return;
    for (i = 0; i < ZD_WEBCACHE_ENTRIES; ++i)
        c->entries[i].used = 0;
    c->arena_used = 0;
}

const uint8_t *zd_webcache_body(const struct zd_webcache *c,
                                const struct zd_webcache_entry *e,
                                uint32_t *len_out) {
    if (len_out)
        *len_out = 0;
    if (!c || !e || !e->used || !e->body_len)
        return 0;
    if (len_out)
        *len_out = e->body_len;
    return c->arena + e->body_off;
}
