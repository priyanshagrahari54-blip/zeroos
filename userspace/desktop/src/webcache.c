#include <zeroos/desktop/webcache.h>

/* Private response cache.  See webcache.h for the rule set. */

static int lower(char c) {
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int str_ci_eq_n(const char *a, uint32_t al, const char *lit) {
    uint32_t i = 0;
    while (lit[i]) ++i;
    if (al != i) return 0;
    for (i = 0; i < al; ++i)
        if (lower(a[i]) != lower(lit[i])) return 0;
    return 1;
}

static uint32_t lit_len(const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int cacheable_status(uint16_t s) {
    switch (s) {
    case 200: case 203: case 204: case 300: case 301: case 308: case 404: case 410:
        return 1;
    default:
        return 0;
    }
}

struct cc_flags {
    uint8_t no_store;
    uint8_t no_cache;
    uint8_t must_revalidate;
    uint8_t has_max_age;
    uint64_t max_age;
    uint8_t bad_max_age;
};

/* Parses a Cache-Control value: comma-separated directives, case-insensitive. */
static void parse_cache_control(const char *v, uint32_t len, struct cc_flags *f) {
    uint32_t i = 0;
    zd_memset(f, 0, sizeof(*f));
    if (!v) return;
    while (i < len) {
        uint32_t start, end, eq, k;
        while (i < len && (v[i] == ' ' || v[i] == '\t' || v[i] == ',')) ++i;
        start = i;
        while (i < len && v[i] != ',') ++i;
        end = i;
        while (end > start && (v[end - 1] == ' ' || v[end - 1] == '\t')) --end;
        if (end == start) continue;
        for (eq = start; eq < end && v[eq] != '='; ++eq) {
        }
        if (str_ci_eq_n(v + start, eq - start, "no-store")) f->no_store = 1;
        else if (str_ci_eq_n(v + start, eq - start, "no-cache")) f->no_cache = 1;
        else if (str_ci_eq_n(v + start, eq - start, "must-revalidate")) f->must_revalidate = 1;
        else if (str_ci_eq_n(v + start, eq - start, "max-age")) {
            uint64_t n = 0;
            if (eq >= end || eq + 1 >= end) { f->bad_max_age = 1; continue; }
            f->has_max_age = 1;
            for (k = eq + 1; k < end; ++k) {
                if (v[k] < '0' || v[k] > '9' || n > 1000000000ull) { f->bad_max_age = 1; break; }
                n = n * 10 + (uint64_t)(v[k] - '0');
            }
            if (!f->bad_max_age) f->max_age = n;
        }
    }
}

static int find_slot(struct wc_cache *c, const char *key) {
    uint32_t i;
    uint32_t kl = lit_len(key);
    for (i = 0; i < WC_SLOTS; ++i) {
        struct wc_slot *s = &c->slot[i];
        if (s->used && s->key_len == kl && zd_memcmp(s->key, key, kl) == 0) return (int)i;
    }
    return -1;
}

void wc_init(struct wc_cache *c) {
    zd_memset(c, 0, sizeof(*c));
}

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian; H. Hinnant's algorithm). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    int64_t era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int dig(char c) {
    return (c >= '0' && c <= '9') ? c - '0' : -1;
}

int wc_parse_http_date(const char *s, uint32_t len, uint64_t *unix_seconds) {
    static const char *months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int day, year, hour, min, sec, mon = -1, i;
    int64_t days;
    if (len != 29) return -ZD_EINVAL;
    /* Sun, 06 Nov 1994 08:49:37 GMT */
    if (s[3] != ',' || s[4] != ' ' || s[7] != ' ' || s[11] != ' ' || s[16] != ' ' ||
        s[19] != ':' || s[22] != ':' || s[25] != ' ')
        return -ZD_EINVAL;
    if (zd_memcmp(s + 26, "GMT", 3) != 0) return -ZD_EINVAL;
    for (i = 0; i < 12; ++i)
        if (zd_memcmp(s + 8, months[i], 3) == 0) mon = i;
    if (mon < 0) return -ZD_EINVAL;
    if (dig(s[5]) < 0 || dig(s[6]) < 0 || dig(s[12]) < 0 || dig(s[13]) < 0 || dig(s[14]) < 0 ||
        dig(s[15]) < 0 || dig(s[17]) < 0 || dig(s[18]) < 0 || dig(s[20]) < 0 ||
        dig(s[21]) < 0 || dig(s[23]) < 0 || dig(s[24]) < 0)
        return -ZD_EINVAL;
    day = dig(s[5]) * 10 + dig(s[6]);
    year = dig(s[12]) * 1000 + dig(s[13]) * 100 + dig(s[14]) * 10 + dig(s[15]);
    hour = dig(s[17]) * 10 + dig(s[18]);
    min = dig(s[20]) * 10 + dig(s[21]);
    sec = dig(s[23]) * 10 + dig(s[24]);
    if (day < 1 || day > 31 || year < 1970 || hour > 23 || min > 59 || sec > 59)
        return -ZD_EINVAL;
    days = days_from_civil(year, (unsigned)(mon + 1), (unsigned)day);
    *unix_seconds = (uint64_t)days * 86400u + (uint64_t)hour * 3600u + (uint64_t)min * 60u +
                    (uint64_t)sec;
    return 0;
}

/* Lifetime in seconds from the response headers, or -1 when not explicit. */
static int64_t lifetime_of(const struct wc_meta *m, const struct cc_flags *f, uint64_t now) {
    uint64_t date = now, exp;
    if (f->has_max_age && !f->bad_max_age) {
        return (int64_t)(f->max_age > WC_MAX_AGE_CAP ? WC_MAX_AGE_CAP : f->max_age);
    }
    if (f->bad_max_age) return -1;
    if (m->expires && m->expires_len) {
        if (wc_parse_http_date(m->expires, m->expires_len, &exp) != 0) return 0; /* invalid: stale */
        if (m->date && m->date_len && wc_parse_http_date(m->date, m->date_len, &date) != 0)
            date = now;
        if (exp <= date) return 0;
        return (int64_t)(exp - date > WC_MAX_AGE_CAP ? WC_MAX_AGE_CAP : exp - date);
    }
    return -1;
}

static void copy_validator(char *dst, uint16_t *dst_len, const char *src, uint32_t len) {
    if (!src || len == 0 || len > WC_VALIDATOR_MAX) {
        *dst_len = 0;
        return;
    }
    zd_memcpy(dst, src, len);
    *dst_len = (uint16_t)len;
}

static int victim_slot(struct wc_cache *c) {
    uint32_t i, best = 0;
    int have = -1;
    for (i = 0; i < WC_SLOTS; ++i) {
        if (!c->slot[i].used) return (int)i;
        if (have < 0 || c->slot[i].last_used < c->slot[best].last_used) {
            best = i;
            have = 1;
        }
    }
    return (int)best; /* all slots used: least recently used */
}

int wc_store(struct wc_cache *c, const char *key, const struct wc_meta *m,
             const uint8_t *body, uint32_t body_len, uint64_t now) {
    struct cc_flags f;
    int64_t life;
    int idx;
    struct wc_slot *s;
    uint32_t kl;
    if (!key || !m) return -ZD_EINVAL;
    kl = lit_len(key);
    if (kl == 0 || kl >= WC_KEY_MAX) return -ZD_EINVAL;
    if (body_len > 0 && !body) return -ZD_EINVAL;
    if (!cacheable_status(m->status) || m->has_vary) return 1;
    parse_cache_control(m->cache_control, m->cache_control_len, &f);
    if (f.no_store) {
        wc_invalidate(c, key);
        return 1;
    }
    life = lifetime_of(m, &f, now);
    /* without an explicit lifetime an entry is only useful with a validator */
    if (life < 0 && !(m->etag && m->etag_len) && !(m->last_modified && m->last_modified_len))
        return 1;
    if (body_len > WC_BODY_MAX) {
        /* the new response supersedes the stored one, even when it cannot be kept */
        wc_invalidate(c, key);
        return -ZD_ENOSPC;
    }

    idx = find_slot(c, key);
    if (idx < 0) idx = victim_slot(c);
    s = &c->slot[idx];
    zd_memset(s, 0, sizeof(*s));
    s->used = 1;
    s->status = m->status;
    s->key_len = (uint16_t)kl;
    zd_memcpy(s->key, key, kl);
    s->must_revalidate = f.no_cache; /* must-revalidate only matters once stale, which always revalidates */
    s->stored_at = now;
    s->fresh_until = (life > 0) ? now + (uint64_t)life : 0;
    if (body_len) zd_memcpy(s->body, body, body_len);
    s->body_len = body_len;
    copy_validator(s->etag, &s->etag_len, m->etag, m->etag_len);
    copy_validator(s->last_modified, &s->lm_len, m->last_modified, m->last_modified_len);
    s->last_used = ++c->tick;
    return 0;
}

int wc_lookup(struct wc_cache *c, const char *key, uint64_t now, struct wc_view *out) {
    int idx;
    struct wc_slot *s;
    int has_validator;
    if (!key || !out) return WC_MISS;
    idx = find_slot(c, key);
    if (idx < 0) return WC_MISS;
    s = &c->slot[idx];
    s->last_used = ++c->tick;
    out->status = s->status;
    out->body = s->body;
    out->body_len = s->body_len;
    has_validator = (s->etag_len > 0) || (s->lm_len > 0);
    if (!s->must_revalidate && s->fresh_until != 0 && now < s->fresh_until) return WC_FRESH;
    return has_validator ? WC_REVALIDATE : WC_STALE;
}

static uint32_t put(char *out, uint32_t cap, uint32_t len, const char *text, uint32_t n) {
    if (len + n > cap) return cap + 1;
    zd_memcpy(out + len, text, n);
    return len + n;
}

int wc_conditional_headers(struct wc_cache *c, const char *key, char *out, uint32_t cap) {
    int idx;
    struct wc_slot *s;
    uint32_t len = 0;
    if (!key || !out) return -ZD_EINVAL;
    idx = find_slot(c, key);
    if (idx < 0) return -ZD_ENOENT;
    s = &c->slot[idx];
    if (s->etag_len) {
        len = put(out, cap, len, "If-None-Match: ", 15);
        if (len > cap) return -ZD_EOVERFLOW;
        len = put(out, cap, len, s->etag, s->etag_len);
        if (len > cap) return -ZD_EOVERFLOW;
        len = put(out, cap, len, "\r\n", 2);
        if (len > cap) return -ZD_EOVERFLOW;
    }
    if (s->lm_len) {
        len = put(out, cap, len, "If-Modified-Since: ", 19);
        if (len > cap) return -ZD_EOVERFLOW;
        len = put(out, cap, len, s->last_modified, s->lm_len);
        if (len > cap) return -ZD_EOVERFLOW;
        len = put(out, cap, len, "\r\n", 2);
        if (len > cap) return -ZD_EOVERFLOW;
    }
    return (int)len;
}

int wc_refresh(struct wc_cache *c, const char *key, const struct wc_meta *m, uint64_t now) {
    int idx;
    struct cc_flags f;
    int64_t life;
    struct wc_slot *s;
    if (!key || !m) return -ZD_EINVAL;
    idx = find_slot(c, key);
    if (idx < 0) return -ZD_ENOENT;
    parse_cache_control(m->cache_control, m->cache_control_len, &f);
    if (f.no_store) {
        c->slot[idx].used = 0;
        return 0;
    }
    s = &c->slot[idx];
    life = lifetime_of(m, &f, now);
    s->must_revalidate = f.no_cache; /* must-revalidate only matters once stale, which always revalidates */
    s->stored_at = now;
    s->fresh_until = (life > 0) ? now + (uint64_t)life : 0;
    if (m->etag && m->etag_len) copy_validator(s->etag, &s->etag_len, m->etag, m->etag_len);
    if (m->last_modified && m->last_modified_len)
        copy_validator(s->last_modified, &s->lm_len, m->last_modified, m->last_modified_len);
    s->last_used = ++c->tick;
    return 0;
}

int wc_invalidate(struct wc_cache *c, const char *key) {
    int idx = key ? find_slot(c, key) : -1;
    if (idx < 0) return 0;
    c->slot[idx].used = 0;
    return 1;
}

void wc_clear(struct wc_cache *c) {
    uint32_t i;
    for (i = 0; i < WC_SLOTS; ++i) c->slot[i].used = 0;
}

uint32_t wc_count(const struct wc_cache *c) {
    uint32_t i, n = 0;
    for (i = 0; i < WC_SLOTS; ++i)
        if (c->slot[i].used) ++n;
    return n;
}
