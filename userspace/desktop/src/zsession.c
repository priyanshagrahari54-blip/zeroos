/* zsession — bounded session serializer for zd_webengine.  Zero heap. */

#include <zeroos/desktop/zsession.h>

/* little-endian put/get with cursor bounds; put returns -1 on output
 * overflow, get -1 when the input runs out. */

static int put_u8(uint8_t *b, uint32_t cap, uint32_t *o, uint32_t v) {
    if (*o + 1 > cap)
        return -1;
    b[*o] = (uint8_t)(v & 0xffu);
    *o += 1;
    return 0;
}

static int put_u16(uint8_t *b, uint32_t cap, uint32_t *o, uint32_t v) {
    if (*o + 2 > cap)
        return -1;
    b[*o] = (uint8_t)(v & 0xffu);
    b[*o + 1] = (uint8_t)((v >> 8) & 0xffu);
    *o += 2;
    return 0;
}

static int put_u32(uint8_t *b, uint32_t cap, uint32_t *o, uint32_t v) {
    if (*o + 4 > cap)
        return -1;
    b[*o] = (uint8_t)(v & 0xffu);
    b[*o + 1] = (uint8_t)((v >> 8) & 0xffu);
    b[*o + 2] = (uint8_t)((v >> 16) & 0xffu);
    b[*o + 3] = (uint8_t)((v >> 24) & 0xffu);
    *o += 4;
    return 0;
}

static int put_bytes(uint8_t *b, uint32_t cap, uint32_t *o,
                     const char *s, uint32_t n) {
    uint32_t i;
    if (*o + n > cap)
        return -1;
    for (i = 0; i < n; ++i)
        b[*o + i] = (uint8_t)s[i];
    *o += n;
    return 0;
}

static int get_u8(const uint8_t *b, uint32_t len, uint32_t *o,
                  uint32_t *out) {
    if (*o + 1 > len)
        return -1;
    *out = b[*o];
    *o += 1;
    return 0;
}

static int get_u16(const uint8_t *b, uint32_t len, uint32_t *o,
                   uint32_t *out) {
    if (*o + 2 > len)
        return -1;
    *out = (uint32_t)b[*o] | ((uint32_t)b[*o + 1] << 8);
    *o += 2;
    return 0;
}

static int get_u32(const uint8_t *b, uint32_t len, uint32_t *o,
                   uint32_t *out) {
    if (*o + 4 > len)
        return -1;
    *out = (uint32_t)b[*o] | ((uint32_t)b[*o + 1] << 8) |
           ((uint32_t)b[*o + 2] << 16) | ((uint32_t)b[*o + 3] << 24);
    *o += 4;
    return 0;
}

/* bounded string length of a fixed char array (never trusts NUL) */
static uint32_t cap_len(const char *s, uint32_t cap) {
    uint32_t n = 0;
    while (n < cap && s[n])
        ++n;
    return n;
}

int zd_session_save(const struct zd_webengine *e, uint8_t *blob,
                    uint32_t cap, uint32_t *out_len) {
    uint32_t o = 0, i, pages = 0;
    if (!e || !blob || !out_len)
        return -ZD_EINVAL;
    if (e->cfg.private_mode)
        return -ZD_EPERM;
    for (i = 0; i < ZD_WEBENGINE_TABS; ++i)
        if (e->pages[i].used)
            ++pages;
    if (put_u32(blob, cap, &o, ZD_SESSION_MAGIC) ||
        put_u16(blob, cap, &o, ZD_SESSION_VERSION) ||
        put_u16(blob, cap, &o, pages))
        return -ZD_EOVERFLOW;
    for (i = 0; i < ZD_WEBENGINE_TABS; ++i) {
        const struct zd_webengine_page *p = &e->pages[i];
        uint32_t ul, tl, h;
        if (!p->used)
            continue;
        ul = cap_len(p->url, ZD_WEBENGINE_URL);
        tl = cap_len(p->title, ZD_WEBENGINE_TITLE);
        if (put_u16(blob, cap, &o, ul) ||
            put_bytes(blob, cap, &o, p->url, ul) ||
            put_u16(blob, cap, &o, tl) ||
            put_bytes(blob, cap, &o, p->title, tl) ||
            put_u32(blob, cap, &o, (uint32_t)p->scroll_y) ||
            put_u8(blob, cap, &o, p->zoom) ||
            put_u8(blob, cap, &o, 0) ||
            put_u16(blob, cap, &o, p->hist_count) ||
            put_u16(blob, cap, &o, p->hist_pos))
            return -ZD_EOVERFLOW;
        for (h = 0; h < p->hist_count && h < ZD_WEBENGINE_HIST; ++h) {
            uint32_t hl = cap_len(p->hist[h], ZD_WEBENGINE_URL);
            if (put_u16(blob, cap, &o, hl) ||
                put_bytes(blob, cap, &o, p->hist[h], hl))
                return -ZD_EOVERFLOW;
        }
    }
    *out_len = o;
    return 0;
}

int zd_session_restore(struct zd_webengine *e, const uint8_t *blob,
                       uint32_t len) {
    uint32_t o = 0, i, pages, restored = 0;
    if (!e || !blob)
        return -ZD_EINVAL;
    if (e->cfg.private_mode)
        return -ZD_EPERM;
    {
        uint32_t magic, ver;
        if (get_u32(blob, len, &o, &magic) ||
            get_u16(blob, len, &o, &ver))
            return -ZD_EINVAL;
        if (magic != ZD_SESSION_MAGIC || ver != ZD_SESSION_VERSION)
            return -ZD_EINVAL;
    }
    if (get_u16(blob, len, &o, &pages))
        return -ZD_EINVAL;
    if (pages > ZD_WEBENGINE_TABS)
        return -ZD_EOVERFLOW;
    for (i = 0; i < ZD_WEBENGINE_TABS; ++i)
        zd_memset(&e->pages[i], 0, sizeof(e->pages[i]));
    for (i = 0; i < pages; ++i) {
        struct zd_webengine_page *p = &e->pages[i];
        uint32_t ul, tl, zoom, hc, hp, h;
        if (get_u16(blob, len, &o, &ul))
            return -ZD_EINVAL;
        if (ul >= ZD_WEBENGINE_URL)
            return -ZD_EOVERFLOW;
        if (o + ul > len)
            return -ZD_EINVAL;
        zd_memcpy(p->url, blob + o, ul);
        p->url[ul] = 0;
        o += ul;
        if (get_u16(blob, len, &o, &tl))
            return -ZD_EINVAL;
        if (tl >= ZD_WEBENGINE_TITLE)
            return -ZD_EOVERFLOW;
        if (o + tl > len)
            return -ZD_EINVAL;
        zd_memcpy(p->title, blob + o, tl);
        p->title[tl] = 0;
        o += tl;
        {
            uint32_t sc, pad;
            if (get_u32(blob, len, &o, &sc))
                return -ZD_EINVAL;
            p->scroll_y = (int32_t)sc;
            if (get_u8(blob, len, &o, &zoom))
                return -ZD_EINVAL;
            if (zoom > 4)
                return -ZD_EINVAL;
            p->zoom = (uint8_t)zoom;
            if (get_u8(blob, len, &o, &pad))
                return -ZD_EINVAL;
        }
        if (get_u16(blob, len, &o, &hc))
            return -ZD_EINVAL;
        if (hc > ZD_WEBENGINE_HIST)
            return -ZD_EOVERFLOW;
        if (get_u16(blob, len, &o, &hp))
            return -ZD_EINVAL;
        if (hp >= ZD_WEBENGINE_HIST)
            return -ZD_EOVERFLOW;
        if (hc == 0 && hp != 0)
            return -ZD_EINVAL;
        p->hist_count = hc;
        p->hist_pos = hp;
        for (h = 0; h < hc; ++h) {
            uint32_t hl;
            if (get_u16(blob, len, &o, &hl))
                return -ZD_EINVAL;
            if (hl >= ZD_WEBENGINE_URL)
                return -ZD_EOVERFLOW;
            if (o + hl > len)
                return -ZD_EINVAL;
            zd_memcpy(p->hist[h], blob + o, hl);
            p->hist[h][hl] = 0;
            o += hl;
        }
        p->used = 1;
        p->stage = ZD_WE_IDLE;
        p->tab_id = 0;
        if (restored == 0)
            e->focused = i;
        ++restored;
    }
    if (restored == 0)
        e->focused = UINT32_MAX;
    return (int)restored;
}
