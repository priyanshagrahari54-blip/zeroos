/* HPACK (RFC 7541).  See zhpack.h.
 *
 * Layout: the dynamic table keeps entry metadata in a 128-slot ring and the
 * name/value bytes in a 4096-byte byte ring.  Eviction is FIFO, so the byte
 * ring and the entry ring drain in the same order.  Huffman decoding walks a
 * binary trie built once from the RFC 7541 Appendix B codes. */

#include <zeroos/desktop/zhpack.h>

extern const uint32_t zhpack_huff_code[257];
extern const uint8_t zhpack_huff_len[257];
extern const char *const zhpack_static_name[61];
extern const char *const zhpack_static_value[61];

#define HUFF_EOS 256
#define HUFF_NODES 600

static int16_t huff_child[HUFF_NODES][2];
static int16_t huff_sym[HUFF_NODES];
static uint8_t huff_leaf[HUFF_NODES];
static uint32_t huff_count;
static int huff_ready;

static void huff_build(void) {
    uint32_t sym;
    if (huff_ready)
        return;
    for (uint32_t i = 0; i < HUFF_NODES; ++i) {
        huff_child[i][0] = -1;
        huff_child[i][1] = -1;
        huff_sym[i] = -1;
        huff_leaf[i] = 0;
    }
    huff_count = 1; /* root = node 0 */
    for (sym = 0; sym < 257; ++sym) {
        uint32_t code = zhpack_huff_code[sym];
        unsigned len = zhpack_huff_len[sym];
        uint32_t node = 0;
        unsigned bit;
        for (bit = len; bit-- > 0;) {
            unsigned b = (code >> bit) & 1u;
            if (huff_child[node][b] < 0) {
                if (huff_count >= HUFF_NODES)
                    return; /* table is fixed; cannot happen with RFC codes */
                huff_child[node][b] = (int16_t)huff_count++;
            }
            node = (uint32_t)huff_child[node][b];
        }
        huff_leaf[node] = 1;
        huff_sym[node] = (int16_t)sym;
    }
    huff_ready = 1;
}

/* ---- Huffman ------------------------------------------------------------ */

int zhpack_huff_encode(uint8_t *out, uint32_t cap, const uint8_t *in, uint32_t len) {
    uint64_t acc = 0;
    unsigned nbits = 0;
    uint32_t pos = 0, i;
    if (!out && cap)
        return -ZD_EINVAL;
    if (!in && len)
        return -ZD_EINVAL;
    for (i = 0; i < len; ++i) {
        unsigned s = in[i];
        acc = (acc << zhpack_huff_len[s]) | zhpack_huff_code[s];
        nbits += zhpack_huff_len[s];
        while (nbits >= 8) {
            if (pos >= cap)
                return -ZD_EOVERFLOW;
            out[pos++] = (uint8_t)(acc >> (nbits - 8));
            nbits -= 8;
        }
        acc &= ((uint64_t)1 << nbits) - 1;
    }
    if (nbits) { /* pad with the most significant bits of EOS (all ones) */
        if (pos >= cap)
            return -ZD_EOVERFLOW;
        out[pos++] = (uint8_t)((acc << (8 - nbits)) | ((1u << (8 - nbits)) - 1));
    }
    return (int)pos;
}

/* Bits of Huffman output for len input bytes (used to choose a representation). */
static uint32_t huff_encoded_len(const uint8_t *in, uint32_t len) {
    uint64_t bits = 0;
    uint32_t i;
    for (i = 0; i < len; ++i)
        bits += zhpack_huff_len[in[i]];
    return (uint32_t)((bits + 7) / 8);
}

int zhpack_huff_decode(uint8_t *out, uint32_t cap, const uint8_t *in, uint32_t len,
                       uint32_t *out_len) {
    uint32_t node = 0, n = 0, i;
    unsigned depth = 0;
    int all_ones = 1;
    if (!in && len)
        return -ZD_EINVAL;
    huff_build();
    for (i = 0; i < len; ++i) {
        unsigned bit;
        for (bit = 8; bit-- > 0;) {
            unsigned b = (in[i] >> bit) & 1u;
            int16_t nxt = huff_child[node][b];
            if (nxt < 0)
                return -ZD_EINVAL;
            node = (uint32_t)nxt;
            ++depth;
            all_ones = all_ones && b;
            if (huff_leaf[node]) {
                int sym = huff_sym[node];
                if (sym == HUFF_EOS)
                    return -ZD_EINVAL; /* EOS inside a string is an error */
                if (n >= cap)
                    return -ZD_EOVERFLOW;
                out[n++] = (uint8_t)sym;
                node = 0;
                depth = 0;
                all_ones = 1;
            }
        }
    }
    /* RFC 7541 5.2: padding is at most 7 bits of the EOS prefix (all ones) */
    if (depth > 7 || !all_ones)
        return -ZD_EINVAL;
    *out_len = n;
    return 0;
}

/* ---- integers and strings ------------------------------------------------ */

/* RFC 7541 5.1: N-bit prefix integer. Caps the continuation loop and rejects
 * values beyond 32 bits. */
static int dec_int(const uint8_t **p, const uint8_t *end, unsigned prefix,
                   uint32_t *val) {
    uint64_t v;
    uint32_t mask = (1u << prefix) - 1;
    unsigned m = 0;
    if (*p >= end)
        return -ZD_EINVAL;
    v = **p & mask;
    ++*p;
    if (v < mask) {
        *val = (uint32_t)v;
        return 0;
    }
    do {
        uint8_t b;
        if (*p >= end || m > 28)
            return -ZD_EINVAL;
        b = **p;
        ++*p;
        v += (uint64_t)(b & 127u) << m;
        m += 7;
        if (v > 0xffffffffu)
            return -ZD_EINVAL;
        if (!(b & 128))
            break;
    } while (1);
    *val = (uint32_t)v;
    return 0;
}

static int enc_int(uint8_t *out, uint32_t cap, uint32_t pos, unsigned prefix,
                   uint8_t high, uint32_t value) {
    uint32_t mask = (1u << prefix) - 1;
    if (pos >= cap)
        return -ZD_EOVERFLOW;
    if (value < mask) {
        out[pos++] = (uint8_t)(high | value);
        return (int)pos;
    }
    out[pos++] = (uint8_t)(high | mask);
    value -= mask;
    while (value >= 128) {
        if (pos >= cap)
            return -ZD_EOVERFLOW;
        out[pos++] = (uint8_t)((value & 127) | 128);
        value >>= 7;
    }
    if (pos >= cap)
        return -ZD_EOVERFLOW;
    out[pos++] = (uint8_t)value;
    return (int)pos;
}

/* ---- dynamic table --------------------------------------------------------- */

static uint32_t dyn_count(const struct zhpack_dec *d) {
    return d->next_seq - d->first_seq;
}

static void ring_read(const struct zhpack_dec *d, uint32_t off, uint32_t len,
                      uint8_t *dst) {
    uint32_t i;
    for (i = 0; i < len; ++i)
        dst[i] = d->ring[(off + i) % ZHPACK_RING];
}

static void ring_write(struct zhpack_dec *d, uint32_t off, const uint8_t *src,
                       uint32_t len) {
    uint32_t i;
    for (i = 0; i < len; ++i)
        d->ring[(off + i) % ZHPACK_RING] = src[i];
}

static void evict_oldest(struct zhpack_dec *d) {
    struct zhpack_dyn_entry *e = &d->ent[d->first_seq % ZHPACK_MAX_DYN];
    uint32_t bytes = (uint32_t)e->name_len + e->value_len;
    d->ring_start = (d->ring_start + bytes) % ZHPACK_RING;
    d->ring_used -= bytes;
    d->size -= bytes + ZHPACK_ENTRY_OVERHEAD;
    d->first_seq++;
}

static void set_table_size(struct zhpack_dec *d, uint32_t new_max) {
    d->max_size = new_max;
    while (dyn_count(d) > 0 && d->size > d->max_size)
        evict_oldest(d);
}

static void dyn_insert(struct zhpack_dec *d, const uint8_t *name, uint32_t nl,
                       const uint8_t *value, uint32_t vl) {
    uint32_t esz = nl + vl + ZHPACK_ENTRY_OVERHEAD;
    struct zhpack_dyn_entry *e;
    uint32_t off;
    if (esz > d->max_size) { /* RFC 7541 4.4: too large -> table is emptied */
        while (dyn_count(d) > 0)
            evict_oldest(d);
        return;
    }
    while (dyn_count(d) > 0 &&
           (d->size + esz > d->max_size || dyn_count(d) >= ZHPACK_MAX_DYN))
        evict_oldest(d);
    off = (d->ring_start + d->ring_used) % ZHPACK_RING;
    ring_write(d, off, name, nl);
    ring_write(d, (off + nl) % ZHPACK_RING, value, vl);
    e = &d->ent[d->next_seq % ZHPACK_MAX_DYN];
    e->seq = d->next_seq;
    e->off = off;
    e->name_len = (uint16_t)nl;
    e->value_len = (uint16_t)vl;
    d->next_seq++;
    d->size += esz;
    d->ring_used += nl + vl;
}

/* ---- output helpers ------------------------------------------------------- */

static int out_put(struct zhpack_out *out, const uint8_t *src, uint32_t len,
                   uint32_t *off) {
    if (len > sizeof(out->buf) - out->used)
        return -ZD_EOVERFLOW;
    if (len && src)
        zd_memcpy(out->buf + out->used, src, len);
    if (off)
        *off = out->used;
    out->used += len;
    return 0;
}

static int out_add(struct zhpack_out *out, uint32_t noff, uint32_t nl, uint32_t voff,
                   uint32_t vl) {
    struct zhpack_hdr *h;
    if (out->count >= ZD_ARRAY_COUNT(out->hdrs))
        return -ZD_EOVERFLOW;
    h = &out->hdrs[out->count++];
    h->name = out->buf + noff;
    h->name_len = nl;
    h->value = out->buf + voff;
    h->value_len = vl;
    return 0;
}

/* Reads a string literal (RFC 7541 5.2) and appends it to out. */
static int read_string(const uint8_t **p, const uint8_t *end, struct zhpack_out *out,
                       uint32_t *off, uint32_t *len) {
    uint32_t slen;
    int huff;
    if (*p >= end)
        return -ZD_EINVAL;
    huff = (**p & 0x80) != 0;
    if (dec_int(p, end, 7, &slen) != 0)
        return -ZD_EINVAL;
    if (slen > (uint32_t)(end - *p))
        return -ZD_EINVAL;
    if (!huff) {
        if (out_put(out, *p, slen, off) != 0)
            return -ZD_EOVERFLOW;
        *len = slen;
    } else {
        uint32_t dec_len = 0;
        uint32_t room = (uint32_t)(sizeof(out->buf) - out->used);
        *off = out->used;
        if (zhpack_huff_decode(out->buf + out->used, room, *p, slen, &dec_len) != 0)
            return -ZD_EINVAL;
        out->used += dec_len;
        *len = dec_len;
    }
    *p += slen;
    return 0;
}

/* Copies a table entry's name (and optional value) into out. */
static int lookup_name(const struct zhpack_dec *d, uint32_t index, struct zhpack_out *out,
                       uint32_t *noff, uint32_t *nl) {
    if (index == 0)
        return -ZD_EINVAL;
    if (index <= ZHPACK_STATIC_COUNT) {
        uint32_t l = 0;
        const char *s = zhpack_static_name[index - 1];
        while (s[l])
            ++l;
        if (out_put(out, (const uint8_t *)s, l, noff) != 0)
            return -ZD_EOVERFLOW;
        *nl = l;
        return 0;
    } else {
        uint32_t pos = index - ZHPACK_STATIC_COUNT - 1;
        const struct zhpack_dyn_entry *e;
        if (pos >= dyn_count(d))
            return -ZD_EINVAL;
        e = &d->ent[(d->next_seq - 1 - pos) % ZHPACK_MAX_DYN];
        if (out->used + e->name_len > sizeof(out->buf))
            return -ZD_EOVERFLOW;
        ring_read(d, e->off, e->name_len, out->buf + out->used);
        *noff = out->used;
        *nl = e->name_len;
        out->used += e->name_len;
        return 0;
    }
}

/* Full indexed header (name and value). */
static int lookup_pair(const struct zhpack_dec *d, uint32_t index, struct zhpack_out *out,
                       uint32_t *noff, uint32_t *nl, uint32_t *voff, uint32_t *vl) {
    if (index == 0)
        return -ZD_EINVAL;
    if (index <= ZHPACK_STATIC_COUNT) {
        const char *s = zhpack_static_value[index - 1];
        uint32_t l = 0;
        if (lookup_name(d, index, out, noff, nl) != 0)
            return -ZD_EOVERFLOW;
        while (s[l])
            ++l;
        if (out_put(out, (const uint8_t *)s, l, voff) != 0)
            return -ZD_EOVERFLOW;
        *vl = l;
        return 0;
    } else {
        uint32_t pos = index - ZHPACK_STATIC_COUNT - 1;
        const struct zhpack_dyn_entry *e;
        if (pos >= dyn_count(d))
            return -ZD_EINVAL;
        e = &d->ent[(d->next_seq - 1 - pos) % ZHPACK_MAX_DYN];
        if (out->used + e->name_len + e->value_len > sizeof(out->buf))
            return -ZD_EOVERFLOW;
        ring_read(d, e->off, e->name_len, out->buf + out->used);
        *noff = out->used;
        *nl = e->name_len;
        out->used += e->name_len;
        ring_read(d, (e->off + e->name_len) % ZHPACK_RING, e->value_len, out->buf + out->used);
        *voff = out->used;
        *vl = e->value_len;
        out->used += e->value_len;
        return 0;
    }
}

/* ---- public API ------------------------------------------------------------ */

void zhpack_dec_init(struct zhpack_dec *d, uint32_t limit) {
    zd_memset(d, 0, sizeof(*d));
    d->limit = limit > ZHPACK_RING ? ZHPACK_RING : limit;
    d->max_size = d->limit;
}

int zhpack_dec_set_limit(struct zhpack_dec *d, uint32_t limit) {
    if (!d)
        return -ZD_EINVAL;
    d->limit = limit > ZHPACK_RING ? ZHPACK_RING : limit;
    /* the decoder may not grow past the limit; shrink now if needed */
    if (d->max_size > d->limit)
        set_table_size(d, d->limit);
    return 0;
}

int zhpack_decode(struct zhpack_dec *d, const uint8_t *block, uint32_t len,
                  struct zhpack_out *out) {
    const uint8_t *p = block, *end;
    int seen_field = 0;
    if (!d || !out || (!block && len))
        return -ZD_EINVAL;
    end = block + len;
    out->used = 0;
    out->count = 0;
    while (p < end) {
        uint8_t b = *p;
        uint32_t idx = 0, noff = 0, nl = 0, voff = 0, vl = 0;
        int rc = 0;
        if (b & 0x80) { /* 1xxxxxxx indexed header field */
            if (dec_int(&p, end, 7, &idx) != 0)
                return -ZD_EINVAL;
            rc = lookup_pair(d, idx, out, &noff, &nl, &voff, &vl);
            if (rc != 0)
                return rc == -ZD_EOVERFLOW ? rc : -ZD_EINVAL;
            if (out_add(out, noff, nl, voff, vl) != 0)
                return -ZD_EOVERFLOW;
            seen_field = 1;
        } else if (b & 0x40) { /* 01xxxxxx literal with incremental indexing */
            uint32_t vnoff = 0;
            if (dec_int(&p, end, 6, &idx) != 0)
                return -ZD_EINVAL;
            if (idx == 0) {
                if ((rc = read_string(&p, end, out, &noff, &nl)) != 0)
                    return rc == -ZD_EOVERFLOW ? rc : -ZD_EINVAL;
            } else {
                if (lookup_name(d, idx, out, &noff, &nl) != 0)
                    return -ZD_EINVAL;
            }
            if ((rc = read_string(&p, end, out, &voff, &vl)) != 0)
                return rc == -ZD_EOVERFLOW ? rc : -ZD_EINVAL;
            (void)vnoff;
            if (out_add(out, noff, nl, voff, vl) != 0)
                return -ZD_EOVERFLOW;
            dyn_insert(d, out->buf + noff, nl, out->buf + voff, vl);
            seen_field = 1;
        } else if (b & 0x20) { /* 001xxxxx dynamic table size update */
            uint32_t newsz;
            if (seen_field)
                return -ZD_ESTATE;
            if (dec_int(&p, end, 5, &newsz) != 0)
                return -ZD_EINVAL;
            if (newsz > d->limit)
                return -ZD_EINVAL;
            set_table_size(d, newsz);
        } else { /* 0000xxxx without indexing, 0001xxxx never indexed */
            if (dec_int(&p, end, 4, &idx) != 0)
                return -ZD_EINVAL;
            if (idx == 0) {
                if ((rc = read_string(&p, end, out, &noff, &nl)) != 0)
                    return rc == -ZD_EOVERFLOW ? rc : -ZD_EINVAL;
            } else {
                if (lookup_name(d, idx, out, &noff, &nl) != 0)
                    return -ZD_EINVAL;
            }
            if ((rc = read_string(&p, end, out, &voff, &vl)) != 0)
                return rc == -ZD_EOVERFLOW ? rc : -ZD_EINVAL;
            if (out_add(out, noff, nl, voff, vl) != 0)
                return -ZD_EOVERFLOW;
            seen_field = 1;
        }
    }
    return 0;
}

int zhpack_encode_literal(uint8_t *out, uint32_t cap, const uint8_t *name,
                          uint32_t name_len, const uint8_t *value, uint32_t value_len) {
    uint32_t pos = 0;
    int r;
    uint8_t *tmp;
    uint32_t hl;
    if (!out || (!name && name_len) || (!value && value_len))
        return -ZD_EINVAL;
    if (name_len == 0)
        return -ZD_EINVAL; /* HTTP/2 forbids empty header names */
    if (cap < 1)
        return -ZD_EOVERFLOW;
    out[pos++] = 0x00; /* literal without indexing, new name */

    /* name and value strings, Huffman-coded when that is shorter */
    {
        uint32_t parts[2][2];
        const uint8_t *src[2];
        uint32_t i;
        parts[0][0] = name_len;
        parts[1][0] = value_len;
        src[0] = name;
        src[1] = value;
        for (i = 0; i < 2; ++i) {
            uint32_t n = parts[i][0];
            hl = huff_encoded_len(src[i], n);
            if (hl < n) {
                r = enc_int(out, cap, pos, 7, 0x80, hl);
                if (r < 0)
                    return r;
                pos = (uint32_t)r;
                if (cap - pos < hl)
                    return -ZD_EOVERFLOW;
                tmp = out + pos;
                r = zhpack_huff_encode(tmp, cap - pos, src[i], n);
                if (r < 0)
                    return r;
                pos += (uint32_t)r;
            } else {
                r = enc_int(out, cap, pos, 7, 0x00, n);
                if (r < 0)
                    return r;
                pos = (uint32_t)r;
                if (cap - pos < n)
                    return -ZD_EOVERFLOW;
                if (n)
                    zd_memcpy(out + pos, src[i], n);
                pos += n;
            }
        }
    }
    return (int)pos;
}
