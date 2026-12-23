/* zhttp3 — HTTP/3 framing + QPACK static-only (RFC 9114 / RFC 9220). */

#include <zeroos/desktop/zhttp3.h>
#include <zeroos/desktop/zhpack.h>

/* ---- H3 frames ---- */

static uint32_t gv(const uint8_t *p, uint32_t len, uint64_t *v) {
    uint32_t used = 0;
    if (zquic_get_varint(p, len, v, &used) != 0)
        return 0;
    return used;
}

int zhttp3_frame_parse(const uint8_t *p, uint32_t len, struct zhttp3_frame *f,
                       uint32_t *used) {
    uint32_t off = 0, n1, n2;
    uint64_t x;
    if (!p || !f || !used || len == 0)
        return -ZD_EINVAL;
    zd_memset(f, 0, sizeof(*f));
    n1 = gv(p + off, len - off, &x);
    if (!n1)
        return -ZD_EINVAL;
    f->type = x;
    off += n1;
    n2 = gv(p + off, len - off, &x);
    if (!n2)
        return -ZD_EINVAL;
    f->len = x;
    off += n2;
    f->payload = p + off;
    /* the payload bytes present may be fewer than f->len (streaming); the
     * caller checks f->len against what it buffered. */
    if (f->len > (uint64_t)(len - off))
        return -ZD_EOVERFLOW;
    off += (uint32_t)f->len;
    *used = off;
    return 0;
}

uint32_t zhttp3_frame_write(uint8_t *out, uint32_t cap, uint64_t type,
                            const uint8_t *payload, uint32_t plen) {
    uint32_t off = 0, n;
    if (!out || (plen && !payload))
        return 0;
    n = zquic_put_varint(out + off, cap - off, type);
    if (!n)
        return 0;
    off += n;
    n = zquic_put_varint(out + off, cap - off, plen);
    if (!n)
        return 0;
    off += n;
    if (off + plen > cap)
        return 0;
    if (plen)
        zd_memcpy(out + off, payload, plen);
    return off + plen;
}

/* ---- settings ---- */

int zhttp3_settings_parse(struct zhttp3_settings *s, const uint8_t *p,
                          uint32_t len) {
    uint32_t off = 0, n;
    uint64_t id, v;
    uint8_t seen = 0;
    if (!s || (!p && len))
        return -ZD_EINVAL;
    zd_memset(s, 0, sizeof(*s));
    while (off < len) {
        n = gv(p + off, len - off, &id);
        if (!n)
            return -ZD_EINVAL;
        off += n;
        n = gv(p + off, len - off, &v);
        if (!n)
            return -ZD_EINVAL;
        off += n;
        switch (id) {
        case ZHTTP3_SET_QPACK_MAX_TABLE:
            if (seen & 1)
                return -ZD_EINVAL; /* duplicate */
            seen |= 1;
            if (v != 0)
                return -ZD_EPERM; /* static-only */
            s->qpack_max_table_capacity = v;
            break;
        case ZHTTP3_SET_MAX_FIELD_SIZE:
            if (seen & 2)
                return -ZD_EINVAL;
            seen |= 2;
            s->max_field_section_size = v;
            break;
        case ZHTTP3_SET_QPACK_BLOCKED:
            if (seen & 4)
                return -ZD_EINVAL;
            seen |= 4;
            if (v != 0)
                return -ZD_EPERM;
            s->qpack_blocked_streams = v;
            break;
        default:
            if (!(id & 1))
                return -ZD_EINVAL; /* reserved even setting = error */
            break;                 /* unknown: ignore (§7.2.4.1) */
        }
    }
    return 0;
}

uint32_t zhttp3_settings_write0(uint8_t *out, uint32_t cap) {
    uint32_t off = 0, n;
    n = zquic_put_varint(out + off, cap - off, ZHTTP3_SET_QPACK_MAX_TABLE);
    if (!n)
        return 0;
    off += n;
    n = zquic_put_varint(out + off, cap - off, 0);
    if (!n)
        return 0;
    off += n;
    n = zquic_put_varint(out + off, cap - off, ZHTTP3_SET_QPACK_BLOCKED);
    if (!n)
        return 0;
    off += n;
    n = zquic_put_varint(out + off, cap - off, 0);
    if (!n)
        return 0;
    return off + n;
}

int zhttp3_uni_type(const uint8_t *p, uint32_t len, uint32_t *off) {
    uint64_t t;
    uint32_t n;
    if (!p || !off)
        return -ZD_EINVAL;
    n = gv(p, len, &t);
    if (!n)
        return -ZD_EINVAL;
    *off = n;
    if (t > 0xffffffffull)
        return -ZD_EOVERFLOW;
    return (int)t;
}

/* ---- static table ---- */

static const struct zhttp3_qpair qstatic[99] = {
    { (const uint8_t *)":authority", (const uint8_t *)"", 10, 0 }, /* 0 :authority */
    { (const uint8_t *)":path", (const uint8_t *)"/", 5, 1 }, /* 1 :path */
    { (const uint8_t *)"age", (const uint8_t *)"0", 3, 1 }, /* 2 age */
    { (const uint8_t *)"content-disposition", (const uint8_t *)"", 19, 0 }, /* 3 content-disposition */
    { (const uint8_t *)"content-length", (const uint8_t *)"0", 14, 1 }, /* 4 content-length */
    { (const uint8_t *)"cookie", (const uint8_t *)"", 6, 0 }, /* 5 cookie */
    { (const uint8_t *)"date", (const uint8_t *)"", 4, 0 }, /* 6 date */
    { (const uint8_t *)"etag", (const uint8_t *)"", 4, 0 }, /* 7 etag */
    { (const uint8_t *)"if-modified-since", (const uint8_t *)"", 17, 0 }, /* 8 if-modified-since */
    { (const uint8_t *)"if-none-match", (const uint8_t *)"", 13, 0 }, /* 9 if-none-match */
    { (const uint8_t *)"last-modified", (const uint8_t *)"", 13, 0 }, /* 10 last-modified */
    { (const uint8_t *)"link", (const uint8_t *)"", 4, 0 }, /* 11 link */
    { (const uint8_t *)"location", (const uint8_t *)"", 8, 0 }, /* 12 location */
    { (const uint8_t *)"referer", (const uint8_t *)"", 7, 0 }, /* 13 referer */
    { (const uint8_t *)"set-cookie", (const uint8_t *)"", 10, 0 }, /* 14 set-cookie */
    { (const uint8_t *)":method", (const uint8_t *)"CONNECT", 7, 7 }, /* 15 :method */
    { (const uint8_t *)":method", (const uint8_t *)"DELETE", 7, 6 }, /* 16 :method */
    { (const uint8_t *)":method", (const uint8_t *)"GET", 7, 3 }, /* 17 :method */
    { (const uint8_t *)":method", (const uint8_t *)"HEAD", 7, 4 }, /* 18 :method */
    { (const uint8_t *)":method", (const uint8_t *)"OPTIONS", 7, 7 }, /* 19 :method */
    { (const uint8_t *)":method", (const uint8_t *)"POST", 7, 4 }, /* 20 :method */
    { (const uint8_t *)":method", (const uint8_t *)"PUT", 7, 3 }, /* 21 :method */
    { (const uint8_t *)":scheme", (const uint8_t *)"http", 7, 4 }, /* 22 :scheme */
    { (const uint8_t *)":scheme", (const uint8_t *)"https", 7, 5 }, /* 23 :scheme */
    { (const uint8_t *)":status", (const uint8_t *)"103", 7, 3 }, /* 24 :status */
    { (const uint8_t *)":status", (const uint8_t *)"200", 7, 3 }, /* 25 :status */
    { (const uint8_t *)":status", (const uint8_t *)"304", 7, 3 }, /* 26 :status */
    { (const uint8_t *)":status", (const uint8_t *)"404", 7, 3 }, /* 27 :status */
    { (const uint8_t *)":status", (const uint8_t *)"503", 7, 3 }, /* 28 :status */
    { (const uint8_t *)"accept", (const uint8_t *)"*/*", 6, 3 }, /* 29 accept */
    { (const uint8_t *)"accept", (const uint8_t *)"application/dns-message", 6, 23 }, /* 30 accept */
    { (const uint8_t *)"accept-encoding", (const uint8_t *)"gzip, deflate, br", 15, 17 }, /* 31 accept-encoding */
    { (const uint8_t *)"accept-ranges", (const uint8_t *)"bytes", 13, 5 }, /* 32 accept-ranges */
    { (const uint8_t *)"access-control-allow-headers", (const uint8_t *)"cache-control", 28, 13 }, /* 33 access-control-allow-headers */
    { (const uint8_t *)"access-control-allow-headers", (const uint8_t *)"content-type", 28, 12 }, /* 34 access-control-allow-headers */
    { (const uint8_t *)"access-control-allow-origin", (const uint8_t *)"*", 27, 1 }, /* 35 access-control-allow-origin */
    { (const uint8_t *)"cache-control", (const uint8_t *)"max-age=0", 13, 9 }, /* 36 cache-control */
    { (const uint8_t *)"cache-control", (const uint8_t *)"max-age=2592000", 13, 15 }, /* 37 cache-control */
    { (const uint8_t *)"cache-control", (const uint8_t *)"max-age=604800", 13, 14 }, /* 38 cache-control */
    { (const uint8_t *)"cache-control", (const uint8_t *)"no-cache", 13, 8 }, /* 39 cache-control */
    { (const uint8_t *)"cache-control", (const uint8_t *)"no-store", 13, 8 }, /* 40 cache-control */
    { (const uint8_t *)"cache-control", (const uint8_t *)"public, max-age=31536000", 13, 24 }, /* 41 cache-control */
    { (const uint8_t *)"content-encoding", (const uint8_t *)"br", 16, 2 }, /* 42 content-encoding */
    { (const uint8_t *)"content-encoding", (const uint8_t *)"gzip", 16, 4 }, /* 43 content-encoding */
    { (const uint8_t *)"content-type", (const uint8_t *)"application/dns-message", 12, 23 }, /* 44 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"application/javascript", 12, 22 }, /* 45 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"application/json", 12, 16 }, /* 46 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"application/x-www-form-urlencoded", 12, 33 }, /* 47 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"image/gif", 12, 9 }, /* 48 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"image/jpeg", 12, 10 }, /* 49 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"image/png", 12, 9 }, /* 50 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"text/css", 12, 8 }, /* 51 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"text/html; charset=utf-8", 12, 24 }, /* 52 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"text/plain", 12, 10 }, /* 53 content-type */
    { (const uint8_t *)"content-type", (const uint8_t *)"text/plain;charset=utf-8", 12, 24 }, /* 54 content-type */
    { (const uint8_t *)"range", (const uint8_t *)"bytes=0-", 5, 8 }, /* 55 range */
    { (const uint8_t *)"strict-transport-security", (const uint8_t *)"max-age=31536000", 25, 16 }, /* 56 strict-transport-security */
    { (const uint8_t *)"strict-transport-security", (const uint8_t *)"max-age=31536000; includesubdomains", 25, 35 }, /* 57 strict-transport-security */
    { (const uint8_t *)"strict-transport-security", (const uint8_t *)"max-age=31536000; includesubdomains; preload", 25, 44 }, /* 58 strict-transport-security */
    { (const uint8_t *)"vary", (const uint8_t *)"accept-encoding", 4, 15 }, /* 59 vary */
    { (const uint8_t *)"vary", (const uint8_t *)"origin", 4, 6 }, /* 60 vary */
    { (const uint8_t *)"x-content-type-options", (const uint8_t *)"nosniff", 22, 7 }, /* 61 x-content-type-options */
    { (const uint8_t *)"x-xss-protection", (const uint8_t *)"1; mode=block", 16, 13 }, /* 62 x-xss-protection */
    { (const uint8_t *)":status", (const uint8_t *)"100", 7, 3 }, /* 63 :status */
    { (const uint8_t *)":status", (const uint8_t *)"204", 7, 3 }, /* 64 :status */
    { (const uint8_t *)":status", (const uint8_t *)"206", 7, 3 }, /* 65 :status */
    { (const uint8_t *)":status", (const uint8_t *)"302", 7, 3 }, /* 66 :status */
    { (const uint8_t *)":status", (const uint8_t *)"400", 7, 3 }, /* 67 :status */
    { (const uint8_t *)":status", (const uint8_t *)"403", 7, 3 }, /* 68 :status */
    { (const uint8_t *)":status", (const uint8_t *)"421", 7, 3 }, /* 69 :status */
    { (const uint8_t *)":status", (const uint8_t *)"425", 7, 3 }, /* 70 :status */
    { (const uint8_t *)":status", (const uint8_t *)"500", 7, 3 }, /* 71 :status */
    { (const uint8_t *)"accept-language", (const uint8_t *)"", 15, 0 }, /* 72 accept-language */
    { (const uint8_t *)"access-control-allow-credentials", (const uint8_t *)"FALSE", 32, 5 }, /* 73 access-control-allow-credentials */
    { (const uint8_t *)"access-control-allow-credentials", (const uint8_t *)"TRUE", 32, 4 }, /* 74 access-control-allow-credentials */
    { (const uint8_t *)"access-control-allow-headers", (const uint8_t *)"*", 28, 1 }, /* 75 access-control-allow-headers */
    { (const uint8_t *)"access-control-allow-methods", (const uint8_t *)"get", 28, 3 }, /* 76 access-control-allow-methods */
    { (const uint8_t *)"access-control-allow-methods", (const uint8_t *)"get, post, options", 28, 18 }, /* 77 access-control-allow-methods */
    { (const uint8_t *)"access-control-allow-methods", (const uint8_t *)"options", 28, 7 }, /* 78 access-control-allow-methods */
    { (const uint8_t *)"access-control-expose-headers", (const uint8_t *)"content-length", 29, 14 }, /* 79 access-control-expose-headers */
    { (const uint8_t *)"access-control-request-headers", (const uint8_t *)"content-type", 30, 12 }, /* 80 access-control-request-headers */
    { (const uint8_t *)"access-control-request-method", (const uint8_t *)"get", 29, 3 }, /* 81 access-control-request-method */
    { (const uint8_t *)"access-control-request-method", (const uint8_t *)"post", 29, 4 }, /* 82 access-control-request-method */
    { (const uint8_t *)"alt-svc", (const uint8_t *)"clear", 7, 5 }, /* 83 alt-svc */
    { (const uint8_t *)"authorization", (const uint8_t *)"", 13, 0 }, /* 84 authorization */
    { (const uint8_t *)"content-security-policy", (const uint8_t *)"script-src 'none'; object-src 'none'; base-uri 'none'", 23, 53 }, /* 85 content-security-policy */
    { (const uint8_t *)"early-data", (const uint8_t *)"1", 10, 1 }, /* 86 early-data */
    { (const uint8_t *)"expect-ct", (const uint8_t *)"", 9, 0 }, /* 87 expect-ct */
    { (const uint8_t *)"forwarded", (const uint8_t *)"", 9, 0 }, /* 88 forwarded */
    { (const uint8_t *)"if-range", (const uint8_t *)"", 8, 0 }, /* 89 if-range */
    { (const uint8_t *)"origin", (const uint8_t *)"", 6, 0 }, /* 90 origin */
    { (const uint8_t *)"purpose", (const uint8_t *)"prefetch", 7, 8 }, /* 91 purpose */
    { (const uint8_t *)"server", (const uint8_t *)"", 6, 0 }, /* 92 server */
    { (const uint8_t *)"timing-allow-origin", (const uint8_t *)"*", 19, 1 }, /* 93 timing-allow-origin */
    { (const uint8_t *)"upgrade-insecure-requests", (const uint8_t *)"1", 25, 1 }, /* 94 upgrade-insecure-requests */
    { (const uint8_t *)"user-agent", (const uint8_t *)"", 10, 0 }, /* 95 user-agent */
    { (const uint8_t *)"x-forwarded-for", (const uint8_t *)"", 15, 0 }, /* 96 x-forwarded-for */
    { (const uint8_t *)"x-frame-options", (const uint8_t *)"deny", 15, 4 }, /* 97 x-frame-options */
    { (const uint8_t *)"x-frame-options", (const uint8_t *)"sameorigin", 15, 10 }, /* 98 x-frame-options */
};

struct zhttp3_qpair zhttp3_qstatic(uint32_t idx) {
    struct zhttp3_qpair e;
    zd_memset(&e, 0, sizeof(e));
    if (idx >= 99)
        return e;
    return qstatic[idx];
}

int zhttp3_qstatic_find(const uint8_t *name, uint32_t nlen,
                        const uint8_t *value, uint32_t vlen,
                        uint32_t *idx) {
    uint32_t i;
    if (!name || !idx)
        return -ZD_EINVAL;
    for (i = 0; i < 99; ++i) {
        if (qstatic[i].name_len == nlen && qstatic[i].value_len == vlen &&
            zd_memcmp(qstatic[i].name, name, nlen) == 0 &&
            (vlen == 0 || zd_memcmp(qstatic[i].value, value, vlen) == 0)) {
            *idx = i;
            return 0;
        }
    }
    return -ZD_ENOENT;
}

int zhttp3_qstatic_find_name(const uint8_t *name, uint32_t nlen,
                             uint32_t *idx) {
    uint32_t i;
    if (!name || !idx)
        return -ZD_EINVAL;
    for (i = 0; i < 99; ++i) {
        if (qstatic[i].name_len == nlen &&
            zd_memcmp(qstatic[i].name, name, nlen) == 0) {
            *idx = i;
            return 0;
        }
    }
    return -ZD_ENOENT;
}

/* ---- QPACK (RFC 9220) ---- */

/* bounded integer (RFC 7541 §5.1); returns prefix bits consumed. */
static int qint(const uint8_t *p, uint32_t len, uint32_t pfx, uint64_t *out,
                uint32_t *used) {
    uint64_t x;
    uint32_t off = 1, m;
    if (!p || !out || !used || pfx < 1 || pfx > 8 || len == 0)
        return -ZD_EINVAL;
    x = p[0] & ((1u << pfx) - 1);
    if (x < (uint64_t)(1u << pfx) - 1) {
        *out = x;
        *used = 1;
        return 0;
    }
    m = 0;
    while (off < len) {
        x += (uint64_t)(p[off] & 0x7fu) << m;
        m += 7;
        if (m > 56)
            return -ZD_EOVERFLOW;
        if (!(p[off] & 0x80)) {
            *out = x;
            *used = off + 1;
            return 0;
        }
        off++;
    }
    return -ZD_EINVAL;
}

static int qstring(const uint8_t *p, uint32_t len, uint8_t *out,
                   uint32_t cap, uint32_t *out_len, uint32_t *used) {
    uint64_t slen;
    uint32_t n, huff;
    int r;
    if (!p || !out || !out_len || !used || len == 0)
        return -ZD_EINVAL;
    huff = p[0] & 0x80u;
    if (qint(p, len, 7, &slen, &n) != 0)
        return -ZD_EINVAL;
    if (slen > len - n)
        return -ZD_EINVAL;
    if (huff) {
        r = zhpack_huff_decode(out, cap, p + n, (uint32_t)slen, out_len);
        if (r != 0)
            return -ZD_EINVAL;
    } else {
        if (slen > cap)
            return -ZD_EOVERFLOW;
        zd_memcpy(out, p + n, (uint32_t)slen);
        *out_len = (uint32_t)slen;
    }
    *used = n + (uint32_t)slen;
    return 0;
}

int zhttp3_qpack_decode(struct zhttp3_qlist *out, const uint8_t *block,
                        uint32_t len) {
    uint32_t off = 0, n;
    uint64_t ric, s_dbase, dbase;
    if (!out || (!block && len))
        return -ZD_EINVAL;
    zd_memset(out, 0, sizeof(*out));
    /* prefix: Required Insert Count + S + Delta Base (RFC 9220 §4.5.1) */
    if (qint(block, len, 8, &ric, &n) != 0)
        return -ZD_EINVAL;
    off += n;
    if (ric != 0)
        return -ZD_EPERM; /* static-only: never blocked */
    if (off >= len)
        return -ZD_EINVAL;
    s_dbase = block[off] & 0x80u;
    if (qint(block + off, len - off, 7, &dbase, &n) != 0)
        return -ZD_EINVAL;
    off += n;
    if (s_dbase ? dbase != 0 : dbase != 0)
        return -ZD_EPERM; /* no dynamic table: base must stay 0 */
    while (off < len) {
        uint8_t b = block[off];
        if (b & 0x80u) { /* indexed field line, static (T=1) */
            uint64_t idx;
            struct zhttp3_qpair e;
            if (qint(block + off, len - off, 6, &idx, &n) != 0)
                return -ZD_EINVAL;
            off += n;
            if (!(b & 0x40u))
                return -ZD_EPERM; /* dynamic reference */
            if (idx >= 99)
                return -ZD_EOVERFLOW;
            e = qstatic[idx];
            if (out->count >= ZHTTP3_MAX_HEADERS)
                return -ZD_EOVERFLOW;
            out->hdrs[out->count++] = e;
        } else if ((b & 0xc0u) == 0x40u) { /* literal, name ref */
            uint64_t idx, nlen, vlen;
            struct zhttp3_qpair e;
            (void)idx;
            if (qint(block + off, len - off, 4, &idx, &n) != 0)
                return -ZD_EINVAL;
            off += n;
            if (!(b & 0x10u))
                return -ZD_EPERM; /* dynamic name reference */
            if (idx >= 99)
                return -ZD_EOVERFLOW;
            e = qstatic[idx];
            if (out->count >= ZHTTP3_MAX_HEADERS)
                return -ZD_EOVERFLOW;
            {
                struct zhttp3_qpair *h = &out->hdrs[out->count];
                uint32_t ul = 0, us = 0;
                if (out->used + e.name_len > ZHTTP3_QLIST_BUF)
                    return -ZD_EOVERFLOW;
                h->name = out->buf + out->used;
                h->name_len = e.name_len;
                zd_memcpy(out->buf + out->used, e.name, e.name_len);
                out->used += e.name_len;
                if (qstring(block + off, len - off, out->buf + out->used,
                            ZHTTP3_QLIST_BUF - out->used, &ul, &us) != 0)
                    return -ZD_EINVAL;
                h->value = out->buf + out->used;
                h->value_len = ul;
                out->used += ul;
                off += us;
                (void)nlen;
                (void)vlen;
                out->count++;
            }
        } else if ((b & 0xe0u) == 0x20u) { /* literal, literal name */
            uint32_t ul = 0, us = 0;
            struct zhttp3_qpair *h;
            if (out->count >= ZHTTP3_MAX_HEADERS)
                return -ZD_EOVERFLOW;
            h = &out->hdrs[out->count];
            off += 1; /* N bit + 001 prefix consumed via string below */
            /* name string */
            if (qstring(block + off - 1 + 1, len - (off - 1 + 1), out->buf + out->used,
                        ZHTTP3_QLIST_BUF - out->used, &ul, &us) != 0)
                return -ZD_EINVAL;
            h->name = out->buf + out->used;
            h->name_len = ul;
            out->used += ul;
            off += us;
            if (qstring(block + off, len - off, out->buf + out->used,
                        ZHTTP3_QLIST_BUF - out->used, &ul, &us) != 0)
                return -ZD_EINVAL;
            h->value = out->buf + out->used;
            h->value_len = ul;
            out->used += ul;
            off += us;
            out->count++;
        } else {
            return -ZD_EPERM; /* post-base / unknown prefix */
        }
    }
    return (int)out->count;
}

int zhttp3_qpack_encode(uint8_t *out, uint32_t cap,
                        const struct zhttp3_qpair *hdrs, uint32_t n) {
    uint32_t off = 0, i, idx;
    if (!out || (!hdrs && n))
        return -ZD_EINVAL;
    /* RIC = 0, S = 0, Delta Base = 0 */
    if (cap < 2)
        return -ZD_EOVERFLOW;
    out[off++] = 0x00;
    out[off++] = 0x00;
    for (i = 0; i < n; ++i) {
        const struct zhttp3_qpair *h = &hdrs[i];
        if (!h->name)
            return -ZD_EINVAL;
        if (zhttp3_qstatic_find(h->name, h->name_len, h->value, h->value_len,
                                &idx) == 0) {
            /* indexed static: 1|T=1|index(6+) */
            if (off + 8 > cap)
                return -ZD_EOVERFLOW;
            if (idx < 63) {
                out[off++] = (uint8_t)(0xc0u | idx);
            } else {
                uint64_t x = idx - 63;
                out[off++] = 0xff;
                while (x >= 128) {
                    if (off + 2 > cap)
                        return -ZD_EOVERFLOW;
                    out[off++] = (uint8_t)(0x80u | (x & 0x7fu));
                    x >>= 7;
                }
                if (off + 1 > cap)
                    return -ZD_EOVERFLOW;
                out[off++] = (uint8_t)x;
            }
        } else if (zhttp3_qstatic_find_name(h->name, h->name_len, &idx) == 0 &&
                   idx < 15) {
            /* literal with name ref: 01|N=0|T=1|index(4+) + value string */
            if (off + 2 + h->value_len + 4 > cap)
                return -ZD_EOVERFLOW;
            out[off++] = (uint8_t)(0x50u | idx);
            if (h->value_len < 127) {
                out[off++] = (uint8_t)h->value_len;
            } else {
                uint64_t x = h->value_len - 127;
                out[off++] = 0x7f;
                while (x >= 128) {
                    out[off++] = (uint8_t)(0x80u | (x & 0x7fu));
                    x >>= 7;
                }
                out[off++] = (uint8_t)x;
            }
            if (off + h->value_len > cap)
                return -ZD_EOVERFLOW;
            if (h->value_len)
                zd_memcpy(out + off, h->value, h->value_len);
            off += h->value_len;
        } else {
            /* literal with literal name: 001|N=0 + name string + value */
            if (off + 2 > cap)
                return -ZD_EOVERFLOW;
            out[off++] = 0x20;
            if (h->name_len < 127) {
                if (off + 1 + h->name_len + 4 > cap)
                    return -ZD_EOVERFLOW;
                out[off++] = (uint8_t)h->name_len;
            } else {
                uint64_t x = h->name_len - 127;
                if (off + 2 > cap)
                    return -ZD_EOVERFLOW;
                out[off++] = 0x7f;
                while (x >= 128) {
                    out[off++] = (uint8_t)(0x80u | (x & 0x7fu));
                    x >>= 7;
                }
                out[off++] = (uint8_t)x;
            }
            if (off + h->name_len > cap)
                return -ZD_EOVERFLOW;
            if (h->name_len)
                zd_memcpy(out + off, h->name, h->name_len);
            off += h->name_len;
            if (h->value_len < 127) {
                if (off + 1 > cap)
                    return -ZD_EOVERFLOW;
                out[off++] = (uint8_t)h->value_len;
            } else {
                uint64_t x = h->value_len - 127;
                if (off + 2 > cap)
                    return -ZD_EOVERFLOW;
                out[off++] = 0x7f;
                while (x >= 128) {
                    out[off++] = (uint8_t)(0x80u | (x & 0x7fu));
                    x >>= 7;
                }
                out[off++] = (uint8_t)x;
            }
            if (off + h->value_len > cap)
                return -ZD_EOVERFLOW;
            if (h->value_len)
                zd_memcpy(out + off, h->value, h->value_len);
            off += h->value_len;
        }
    }
    return (int)off;
}
