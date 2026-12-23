/* zspeedial — bounded speed-dial tile table.  Zero heap. */

#include <zeroos/desktop/zspeedial.h>

static uint32_t sd_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int sd_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void sd_copy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    if (cap == 0)
        return;
    while (i + 1 < cap && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_speedial_init(struct zd_speedial *s) {
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i)
        s->entries[i].used = 0;
    s->used = 0;
}

static struct zd_speedial_entry *find_url(struct zd_speedial *s,
                                          const char *url) {
    uint32_t i;
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i)
        if (s->entries[i].used && sd_eq(s->entries[i].url, url))
            return &s->entries[i];
    return 0;
}

/* coldest = fewest visits, then oldest visit time */
static uint32_t coldest_slot(const struct zd_speedial *s) {
    uint32_t i, best = 0;
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i) {
        const struct zd_speedial_entry *a = &s->entries[i];
        const struct zd_speedial_entry *b = &s->entries[best];
        if (!a->used)
            return i;
        if (a->visits < b->visits ||
            (a->visits == b->visits && a->last_ms < b->last_ms))
            best = i;
    }
    return best;
}

int zd_speedial_visit(struct zd_speedial *s, const char *url,
                      const char *title, uint64_t now_ms) {
    struct zd_speedial_entry *e;
    uint32_t ul, tl;
    if (!s || !url)
        return -ZD_EINVAL;
    ul = sd_len(url);
    if (ul == 0 || ul >= ZD_SPEEDIAL_URL)
        return 1;
    tl = title ? sd_len(title) : 0;
    if (tl >= ZD_SPEEDIAL_TITLE)
        return 1;
    e = find_url(s, url);
    if (!e) {
        if (s->used >= ZD_SPEEDIAL_TILES) {
            uint32_t c = coldest_slot(s);
            struct zd_speedial_entry *cold = &s->entries[c];
            /* a fresh entry only evicts something at least as cold */
            if (cold->visits > 1 ||
                (cold->visits == 1 && cold->last_ms > now_ms))
                return 1;
            e = cold;
        } else {
            uint32_t i;
            for (i = 0; i < ZD_SPEEDIAL_TILES; ++i)
                if (!s->entries[i].used) {
                    e = &s->entries[i];
                    break;
                }
            e->visits = 0;
            s->used++;
        }
        sd_copy(e->url, ZD_SPEEDIAL_URL, url);
        e->used = 1;
        e->visits = 0;
    }
    if (tl > 0)
        sd_copy(e->title, ZD_SPEEDIAL_TITLE, title);
    if (e->visits < 0xffffffffu)
        e->visits++;
    e->last_ms = now_ms;
    return 0;
}

uint32_t zd_speedial_rank(const struct zd_speedial *s, uint32_t *idx_out,
                          uint32_t cap) {
    uint32_t order[ZD_SPEEDIAL_TILES], n = 0, i, j;
    if (!s || !idx_out || cap == 0)
        return 0;
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i)
        if (s->entries[i].used)
            order[n++] = i;
    /* insertion sort: visits desc, recency desc */
    for (i = 1; i < n; ++i) {
        uint32_t v = order[i];
        j = i;
        while (j > 0) {
            const struct zd_speedial_entry *a = &s->entries[order[j - 1]];
            const struct zd_speedial_entry *b = &s->entries[v];
            if (a->visits > b->visits ||
                (a->visits == b->visits && a->last_ms >= b->last_ms))
                break;
            order[j] = order[j - 1];
            --j;
        }
        order[j] = v;
    }
    if (n > cap)
        n = cap;
    for (i = 0; i < n; ++i)
        idx_out[i] = order[i];
    return n;
}

int zd_speedial_get(const struct zd_speedial *s, const char *url,
                    struct zd_speedial_entry *out) {
    uint32_t i;
    if (!s || !url || !out)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i)
        if (s->entries[i].used && sd_eq(s->entries[i].url, url)) {
            *out = s->entries[i];
            return 0;
        }
    return -ZD_ENOENT;
}

int zd_speedial_remove(struct zd_speedial *s, const char *url) {
    uint32_t i;
    if (!s || !url)
        return -ZD_EINVAL;
    for (i = 0; i < ZD_SPEEDIAL_TILES; ++i)
        if (s->entries[i].used && sd_eq(s->entries[i].url, url)) {
            s->entries[i].used = 0;
            if (s->used)
                s->used--;
            return 0;
        }
    return -ZD_ENOENT;
}

void zd_speedial_clear(struct zd_speedial *s) {
    zd_speedial_init(s);
}
