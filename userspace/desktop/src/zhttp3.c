#include <zeroos/desktop/zhttp3.h>
#include <zeroos/desktop/zquic.h>
#include <zeroos/desktop/zhpack.h>

/* RFC 9204 Appendix A, Table 4.  Index 0 is the first row. */
static const struct {
    const char *name;
    const char *value;
} zh3_static[ZH3_STATIC_COUNT] = {
    {":authority", ""},
    {":path", "/"},
    {"age", "0"},
    {"content-disposition", ""},
    {"content-length", "0"},
    {"cookie", ""},
    {"date", ""},
    {"etag", ""},
    {"if-modified-since", ""},
    {"if-none-match", ""},
    {"last-modified", ""},
    {"link", ""},
    {"location", ""},
    {"referer", ""},
    {"set-cookie", ""},
    {":method", "CONNECT"},
    {":method", "DELETE"},
    {":method", "GET"},
    {":method", "HEAD"},
    {":method", "OPTIONS"},
    {":method", "POST"},
    {":method", "PUT"},
    {":scheme", "http"},
    {":scheme", "https"},
    {":status", "103"},
    {":status", "200"},
    {":status", "304"},
    {":status", "404"},
    {":status", "503"},
    {"accept", "*/*"},
    {"accept", "application/dns-message"},
    {"accept-encoding", "gzip, deflate, br"},
    {"accept-ranges", "bytes"},
    {"access-control-allow-headers", "cache-control"},
    {"access-control-allow-headers", "content-type"},
    {"access-control-allow-origin", "*"},
    {"cache-control", "max-age=0"},
    {"cache-control", "max-age=2592000"},
    {"cache-control", "max-age=604800"},
    {"cache-control", "no-cache"},
    {"cache-control", "no-store"},
    {"cache-control", "public, max-age=31536000"},
    {"content-encoding", "br"},
    {"content-encoding", "gzip"},
    {"content-type", "application/dns-message"},
    {"content-type", "application/javascript"},
    {"content-type", "application/json"},
    {"content-type", "application/x-www-form-urlencoded"},
    {"content-type", "image/gif"},
    {"content-type", "image/jpeg"},
    {"content-type", "image/png"},
    {"content-type", "text/css"},
    {"content-type", "text/html;charset=utf-8"},
    {"content-type", "text/plain"},
    {"content-type", "text/plain;charset=utf-8"},
    {"range", "bytes=0-"},
    {"strict-transport-security", "max-age=31536000"},
    {"strict-transport-security", "max-age=31536000;includesubdomains"},
    {"strict-transport-security", "max-age=31536000;includesubdomains;preload"},
    {"vary", "accept-encoding"},
    {"vary", "origin"},
    {"x-content-type-options", "nosniff"},
    {"x-xss-protection", "1; mode=block"},
    {":status", "100"},
    {":status", "204"},
    {":status", "206"},
    {":status", "302"},
    {":status", "400"},
    {":status", "403"},
    {":status", "421"},
    {":status", "425"},
    {":status", "500"},
    {"accept-language", ""},
    {"access-control-allow-credentials", "FALSE"},
    {"access-control-allow-credentials", "TRUE"},
    {"access-control-allow-headers", "*"},
    {"access-control-allow-methods", "get"},
    {"access-control-allow-methods", "get, post, options"},
    {"access-control-allow-methods", "options"},
    {"access-control-expose-headers", "content-length"},
    {"access-control-request-headers", "content-type"},
    {"access-control-request-method", "get"},
    {"access-control-request-method", "post"},
    {"alt-svc", "clear"},
    {"authorization", ""},
    {"content-security-policy", "script-src 'none'; object-src 'none'; base-uri 'none'"},
    {"early-data", "1"},
    {"expect-ct", ""},
    {"forwarded", ""},
    {"if-range", ""},
    {"origin", ""},
    {"purpose", "prefetch"},
    {"server", ""},
    {"timing-allow-origin", "*"},
    {"upgrade-insecure-requests", "1"},
    {"user-agent", ""},
    {"x-forwarded-for", ""},
    {"x-frame-options", "deny"},
    {"x-frame-options", "sameorigin"},
};

static int zh3_is_reserved_setting(uint64_t id) {
    /* HTTP/2 setting identifiers that HTTP/3 reserves (RFC 9114 section 7.2.4.1) */
    return id == 0x00u || id == 0x02u || id == 0x03u || id == 0x04u || id == 0x05u;
}

static size_t zh3_vint_need(uint8_t first) {
    return (size_t)1 << (first >> 6);
}

/* Writes a prefixed integer (RFC 9204 section 4.1.1) with the bits of `high`
 * above the prefix. */
static int zh3_qint_put(uint8_t *out, size_t cap, size_t *off, uint8_t high,
                        uint8_t prefix_bits, uint64_t v) {
    uint64_t mask = ((uint64_t)1 << prefix_bits) - 1u;
    if (*off >= cap)
        return -ZD_ENOSPC;
    if (v < mask) {
        out[(*off)++] = (uint8_t)(high | v);
        return 0;
    }
    out[(*off)++] = (uint8_t)(high | mask);
    v -= mask;
    while (v >= 128u) {
        if (*off >= cap)
            return -ZD_ENOSPC;
        out[(*off)++] = (uint8_t)(0x80u | (v & 0x7fu));
        v >>= 7;
    }
    if (*off >= cap)
        return -ZD_ENOSPC;
    out[(*off)++] = (uint8_t)v;
    return 0;
}

/* Reads a prefixed integer.  Truncation or overflow is a QPACK error, since
 * a field section is always complete when it is decoded. */
static int zh3_qint_get(const uint8_t *in, size_t len, size_t *off, uint8_t prefix_bits,
                        uint64_t *v) {
    uint64_t mask = ((uint64_t)1 << prefix_bits) - 1u, x;
    unsigned shift = 0;
    uint8_t b;
    if (*off >= len)
        return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
    x = in[(*off)++] & mask;
    if (x < mask) {
        *v = x;
        return 0;
    }
    do {
        if (*off >= len || shift > 56)
            return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
        b = in[(*off)++];
        x += (uint64_t)(b & 0x7fu) << shift;
        shift += 7;
    } while (b & 0x80u);
    *v = x;
    return 0;
}

/* String with H=0 (RFC 9204 section 4.1.2): length prefixed by 7 bits. */
static int zh3_str_put(uint8_t *out, size_t cap, size_t *off, const char *s, size_t n) {
    int r = zh3_qint_put(out, cap, off, 0x00u, 7, n);
    if (r)
        return r;
    if (*off + n > cap)
        return -ZD_ENOSPC;
    zd_memcpy(out + *off, s, n);
    *off += n;
    return 0;
}

static int zh3_name_lower(const char *s, size_t n) {
    size_t i;
    for (i = 0; i < n; ++i) {
        if (s[i] >= 'A' && s[i] <= 'Z')
            return 0;
    }
    return n > 0;
}

static int zh3_static_find(const char *name, size_t nlen, const char *value, size_t vlen,
                           int *name_only) {
    size_t i;
    int first_name = -1;
    for (i = 0; i < ZH3_STATIC_COUNT; ++i) {
        const char *sn = zh3_static[i].name;
        size_t sl = zd_str_length(sn);
        if (sl != nlen || zd_memcmp(sn, name, nlen) != 0)
            continue;
        if (first_name < 0)
            first_name = (int)i;
        if (zd_str_length(zh3_static[i].value) == vlen &&
            zd_memcmp(zh3_static[i].value, value, vlen) == 0) {
            *name_only = 0;
            return (int)i;
        }
    }
    *name_only = 1;
    return first_name;
}

int zhttp3_frame_put(uint8_t *out, size_t cap, uint64_t type, const uint8_t *payload, size_t len) {
    int a, b;
    size_t total;
    if ((!out && cap) || (!payload && len))
        return -ZD_EINVAL;
    a = zquic_varint_size(type);
    b = zquic_varint_size((uint64_t)len);
    if (a < 0 || b < 0)
        return -ZD_EINVAL;
    total = (size_t)a + (size_t)b;
    if (total > cap || len > cap - total)
        return -ZD_ENOSPC;
    if (zquic_varint_put(out, cap, type) != a || zquic_varint_put(out + a, cap - (size_t)a, len) != b)
        return -ZD_EINVAL;
    if (len)
        zd_memcpy(out + total, payload, len);
    return (int)(total + len);
}

int zhttp3_frame_get(const uint8_t *in, size_t len, uint64_t *type, uint64_t *payload_len) {
    int a, b;
    if (!in || !type || !payload_len)
        return -ZD_EINVAL;
    if (len == 0 || len < zh3_vint_need(in[0]))
        return -ZD_EAGAIN;
    a = zquic_varint_get(in, len, type);
    if (a <= 0)
        return -ZD_EAGAIN;
    if ((size_t)a >= len || len - (size_t)a < zh3_vint_need(in[a]))
        return -ZD_EAGAIN;
    b = zquic_varint_get(in + a, len - (size_t)a, payload_len);
    if (b <= 0)
        return -ZD_EAGAIN;
    return a + b;
}

int zhttp3_settings_put(uint8_t *out, size_t cap, const struct zhttp3_setting *set, size_t n) {
    uint8_t tmp[256];
    size_t off = 0, i;
    int r;
    if (!set || (!out && cap) || n == 0)
        return -ZD_EINVAL;
    for (i = 0; i < n; ++i) {
        int a, b;
        if (zh3_is_reserved_setting(set[i].id))
            return -ZD_EINVAL;
        a = zquic_varint_size(set[i].id);
        b = zquic_varint_size(set[i].value);
        if (a < 0 || b < 0)
            return -ZD_EINVAL;
        if (off + (size_t)a + (size_t)b > sizeof(tmp))
            return -ZD_ENOSPC;
        zquic_varint_put(tmp + off, sizeof(tmp) - off, set[i].id);
        off += (size_t)a;
        zquic_varint_put(tmp + off, sizeof(tmp) - off, set[i].value);
        off += (size_t)b;
    }
    r = zhttp3_frame_put(out, cap, ZH3_FRAME_SETTINGS, tmp, off);
    return r;
}

int zhttp3_settings_parse(const uint8_t *p, size_t len, struct zhttp3_settings *s) {
    size_t off = 0;
    if (!s || (!p && len))
        return -ZD_EINVAL;
    zd_memset(s, 0, sizeof(*s));
    while (off < len) {
        uint64_t id, value;
        int a, b;
        a = zquic_varint_get(p + off, len - off, &id);
        if (a <= 0)
            return ZH3_ERR_FRAME_ERROR;
        off += (size_t)a;
        b = zquic_varint_get(p + off, len - off, &value);
        if (b <= 0)
            return ZH3_ERR_FRAME_ERROR;
        off += (size_t)b;
        if (zh3_is_reserved_setting(id))
            return ZH3_ERR_SETTINGS_ERROR;
        /* Unknown identifiers are ignored (RFC 9114 section 7.2.4). A repeated
         * known identifier is a SETTINGS_ERROR. */
        if (id == ZH3_SETTING_QPACK_MAX_TABLE_CAPACITY) {
            if (s->have_qpack_capacity)
                return ZH3_ERR_SETTINGS_ERROR;
            s->have_qpack_capacity = 1;
            s->qpack_max_table_capacity = value;
        } else if (id == ZH3_SETTING_MAX_FIELD_SECTION_SIZE) {
            if (s->have_field_size)
                return ZH3_ERR_SETTINGS_ERROR;
            s->have_field_size = 1;
            s->max_field_section_size = value;
        } else if (id == ZH3_SETTING_QPACK_BLOCKED_STREAMS) {
            if (s->have_blocked)
                return ZH3_ERR_SETTINGS_ERROR;
            s->have_blocked = 1;
            s->qpack_blocked_streams = value;
        }
    }
    return 0;
}

void zhttp3_ctrl_init(struct zhttp3_ctrl *c) {
    c->got_settings = 0;
}

int zhttp3_frame_reserved_h2(uint64_t type) {
    return type == 0x02u || type == 0x06u || type == 0x08u || type == 0x09u;
}

int zhttp3_ctrl_frame(struct zhttp3_ctrl *c, uint64_t type) {
    if (!c)
        return -ZD_EINVAL;
    if (zhttp3_frame_reserved_h2(type))
        return ZH3_ERR_FRAME_UNEXPECTED;
    if (!c->got_settings) {
        if (type != ZH3_FRAME_SETTINGS)
            return ZH3_ERR_MISSING_SETTINGS;
        c->got_settings = 1;
        return 0;
    }
    if (type == ZH3_FRAME_SETTINGS || type == ZH3_FRAME_DATA || type == ZH3_FRAME_HEADERS ||
        type == ZH3_FRAME_PUSH_PROMISE)
        return ZH3_ERR_FRAME_UNEXPECTED;
    return 0;
}

int zhttp3_qpack_encode(uint8_t *out, size_t cap, const struct zhttp3_field *fields, size_t n) {
    size_t off = 0, i;
    int r, name_only;
    if ((!out && cap) || (!fields && n))
        return -ZD_EINVAL;
    if (cap < 2)
        return -ZD_ENOSPC;
    /* prefix: Required Insert Count 0 (8-bit prefix), Delta Base 0 (7-bit) */
    out[off++] = 0x00;
    out[off++] = 0x00;
    for (i = 0; i < n; ++i) {
        const struct zhttp3_field *f = &fields[i];
        int idx;
        if (!f->name || !f->value || !zh3_name_lower(f->name, f->name_len))
            return -ZD_EINVAL;
        idx = zh3_static_find(f->name, f->name_len, f->value, f->value_len, &name_only);
        if (idx >= 0 && !name_only) {
            /* indexed field line, static: 1 1 index(6+) */
            r = zh3_qint_put(out, cap, &off, 0xC0u, 6, (uint64_t)idx);
        } else if (idx >= 0) {
            /* literal with name reference, static: 0 1 N=0 T=1 index(4+) */
            r = zh3_qint_put(out, cap, &off, 0x50u, 4, (uint64_t)idx);
            if (r == 0)
                r = zh3_str_put(out, cap, &off, f->value, f->value_len);
        } else {
            /* literal with literal name: 0 0 1 N=0 H=0 namelen(3+), name, value */
            r = zh3_qint_put(out, cap, &off, 0x20u, 3, f->name_len);
            if (r == 0) {
                if (off + f->name_len > cap)
                    r = -ZD_ENOSPC;
                else {
                    zd_memcpy(out + off, f->name, f->name_len);
                    off += f->name_len;
                }
            }
            if (r == 0)
                r = zh3_str_put(out, cap, &off, f->value, f->value_len);
        }
        if (r)
            return r;
    }
    return (int)off;
}

/* Copies s into scratch at *used and points the output at it. */
static int zh3_scratch_put(uint8_t *scratch, size_t cap, size_t *used, const char *s, size_t n,
                           const char **dst) {
    if (n > cap - *used)
        return -ZD_ENOSPC;
    zd_memcpy(scratch + *used, s, n);
    *dst = (const char *)(scratch + *used);
    *used += n;
    return 0;
}

/* Copies one string literal body (n bytes at in[*off]) into scratch, decoding
 * Huffman coding (RFC 7541 section 5.2, the same code HPACK uses) when huff is
 * set.  Huffman output that does not fit is -ZD_ENOSPC; malformed Huffman
 * coding (bad padding, EOS) is a QPACK error. */
static int zh3_bytes_get(const uint8_t *in, size_t len, size_t *off, int huff, uint64_t n,
                         uint8_t *scratch, size_t cap, size_t *used, const char **dst,
                         size_t *dst_len) {
    int r;
    if (n > (uint64_t)(len - *off))
        return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
    if (huff) {
        uint32_t dl = 0;
        r = zhpack_huff_decode(scratch + *used, (uint32_t)(cap - *used), in + *off, (uint32_t)n, &dl);
        if (r == -ZD_EOVERFLOW)
            return -ZD_ENOSPC;
        if (r)
            return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
        *dst = (const char *)(scratch + *used);
        *dst_len = dl;
        *used += dl;
    } else {
        r = zh3_scratch_put(scratch, cap, used, (const char *)in + *off, (size_t)n, dst);
        if (r)
            return r;
        *dst_len = (size_t)n;
    }
    *off += (size_t)n;
    return 0;
}

/* String literal with its H bit (bit 7 of the first byte) and a 7-bit length. */
static int zh3_str_get(const uint8_t *in, size_t len, size_t *off, uint8_t *scratch, size_t cap,
                       size_t *used, const char **dst, size_t *dst_len) {
    uint64_t n;
    int huff, r;
    if (*off >= len)
        return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
    huff = (in[*off] & 0x80u) != 0;
    r = zh3_qint_get(in, len, off, 7, &n);
    if (r)
        return r;
    return zh3_bytes_get(in, len, off, huff, n, scratch, cap, used, dst, dst_len);
}

static int zh3_field_add(struct zhttp3_field *fields, size_t max_fields, size_t *count,
                         const char *name, size_t nlen, const char *value, size_t vlen) {
    if (*count >= max_fields)
        return -ZD_ENOSPC;
    fields[*count].name = name;
    fields[*count].name_len = nlen;
    fields[*count].value = value;
    fields[*count].value_len = vlen;
    ++*count;
    return 0;
}

int zhttp3_qpack_decode(const uint8_t *in, size_t len, struct zhttp3_field *fields,
                        size_t max_fields, size_t *count, uint8_t *scratch,
                        size_t scratch_cap) {
    size_t off = 0, used = 0;
    uint64_t ric = 0, idx = 0;
    int r;
    if (!in || !fields || !count || !scratch)
        return -ZD_EINVAL;
    *count = 0;
    /* Required Insert Count must be 0: nothing in the dynamic table is needed */
    r = zh3_qint_get(in, len, &off, 8, &ric);
    if (r)
        return r;
    if (ric != 0)
        return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
    /* Delta Base: any value is fine, since every reference below is static */
    r = zh3_qint_get(in, len, &off, 7, &idx);
    if (r)
        return r;
    while (off < len) {
        uint8_t b = in[off];
        if (b & 0x80u) {
            /* indexed field line: 1 T index(6+); T must be 1 (static) */
            if (!(b & 0x40u))
                return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
            r = zh3_qint_get(in, len, &off, 6, &idx);
            if (r)
                return r;
            if (idx >= ZH3_STATIC_COUNT)
                return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
            {
                const char *sn = zh3_static[idx].name, *sv = zh3_static[idx].value;
                const char *dn, *dv;
                size_t nl = zd_str_length(sn), vl = zd_str_length(sv);
                r = zh3_scratch_put(scratch, scratch_cap, &used, sn, nl, &dn);
                if (r)
                    return r;
                r = zh3_scratch_put(scratch, scratch_cap, &used, sv, vl, &dv);
                if (r)
                    return r;
                r = zh3_field_add(fields, max_fields, count, dn, nl, dv, vl);
                if (r)
                    return r;
            }
        } else if (b & 0x40u) {
            /* literal with name reference: 0 1 N T index(4+); T must be 1 */
            const char *dn, *dv;
            size_t vl;
            if (!(b & 0x10u))
                return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
            r = zh3_qint_get(in, len, &off, 4, &idx);
            if (r)
                return r;
            if (idx >= ZH3_STATIC_COUNT)
                return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
            r = zh3_scratch_put(scratch, scratch_cap, &used, zh3_static[idx].name,
                                zd_str_length(zh3_static[idx].name), &dn);
            if (r)
                return r;
            r = zh3_str_get(in, len, &off, scratch, scratch_cap, &used, &dv, &vl);
            if (r)
                return r;
            r = zh3_field_add(fields, max_fields, count, dn, zd_str_length(zh3_static[idx].name),
                              dv, vl);
            if (r)
                return r;
        } else if (b & 0x20u) {
            /* literal with literal name: 0 0 1 N H namelen(3+); H is bit 3 */
            const char *dn, *dv;
            size_t nl, vl;
            uint64_t n64;
            int huff = (b & 0x08u) != 0;
            r = zh3_qint_get(in, len, &off, 3, &n64);
            if (r)
                return r;
            if (n64 == 0)
                return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
            r = zh3_bytes_get(in, len, &off, huff, n64, scratch, scratch_cap, &used, &dn, &nl);
            if (r)
                return r;
            if (!zh3_name_lower(dn, nl))
                return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
            r = zh3_str_get(in, len, &off, scratch, scratch_cap, &used, &dv, &vl);
            if (r)
                return r;
            r = zh3_field_add(fields, max_fields, count, dn, nl, dv, vl);
            if (r)
                return r;
        } else {
            /* 0 0 0 1 and 0 0 0 0 forms are post-base references into the
             * dynamic table, which is always empty here */
            return ZH3_ERR_QPACK_DECOMPRESSION_FAILED;
        }
    }
    return 0;
}
