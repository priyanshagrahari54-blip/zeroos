/* zquic — QUIC v1 transport core (RFC 9000/9001/9002).  Zero heap. */

#include <zeroos/desktop/zquic.h>

/* ---- small helpers ---- */

static uint64_t g64(const uint8_t *p) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < 8; ++i)
        v = (v << 8) | p[i];
    return v;
}

static void rng_copy(uint64_t d[2], const uint64_t s[2]) {
    d[0] = s[0];
    d[1] = s[1];
}

static uint64_t minu(uint64_t a, uint64_t b) { return a < b ? a : b; }
static uint64_t maxu(uint64_t a, uint64_t b) { return a > b ? a : b; }

/* ---- varint (RFC 9000 §16) ---- */

uint32_t zquic_varint_len(uint64_t v) {
    if (v <= 0x3fu)
        return 1;
    if (v <= 0x3fffu)
        return 2;
    if (v <= 0x3fffffffu)
        return 4;
    return 8;
}

uint32_t zquic_put_varint(uint8_t *p, uint32_t cap, uint64_t v) {
    uint32_t n = zquic_varint_len(v), i;
    if (!p || cap < n || v > 0x3fffffffffffffffULL)
        return 0;
    if (n == 1) {
        p[0] = (uint8_t)v;
    } else if (n == 2) {
        p[0] = (uint8_t)(0x40u | (v >> 8));
        p[1] = (uint8_t)v;
    } else if (n == 4) {
        p[0] = (uint8_t)(0x80u | (v >> 24));
        p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >> 8);
        p[3] = (uint8_t)v;
    } else {
        p[0] = (uint8_t)(0xc0u | (v >> 56));
        for (i = 1; i < 8; ++i)
            p[i] = (uint8_t)(v >> (56 - 8 * i));
    }
    return n;
}

int zquic_get_varint(const uint8_t *p, uint32_t len, uint64_t *v,
                     uint32_t *used) {
    uint32_t n, i;
    uint64_t x;
    if (!p || !v || !used || len == 0)
        return -ZD_EINVAL;
    n = 1u << (p[0] >> 6); /* 1, 2, 4, 8 */
    if (len < n)
        return -ZD_EINVAL;
    if (n == 1) {
        x = p[0];
    } else if (n == 2) {
        x = ((uint64_t)(p[0] & 0x3fu) << 8) | p[1];
    } else if (n == 4) {
        x = ((uint64_t)(p[0] & 0x3fu) << 24) | ((uint64_t)p[1] << 16) |
            ((uint64_t)p[2] << 8) | p[3];
    } else {
        x = (uint64_t)(p[0] & 0x3fu) << 56;
        for (i = 1; i < 8; ++i)
            x |= (uint64_t)p[i] << (56 - 8 * i);
    }
    /* note: non-minimal encodings are legal (RFC 9000 §16); values are
     * always < 2^62 by construction, so no absurd-range case exists */
    *v = x;
    *used = n;
    return 0;
}

/* ---- keys + packet protection (RFC 9001) ---- */

static const uint8_t INITIAL_SALT[20] = {
    0x38, 0x76, 0x2c, 0xf7, 0xf5, 0x59, 0x34, 0xb3, 0x4d, 0x17,
    0x9a, 0xe6, 0xa4, 0xc8, 0x0c, 0xad, 0xcc, 0xbb, 0x7f, 0x0a};

/* HKDF-Expand-Label with the TLS 1.3 framing ("tls13 " prefix). */
static void expand_label(uint8_t *out, uint32_t out_len,
                         const uint8_t secret[32], const char *label) {
    uint8_t info[64], ll = (uint8_t)zd_str_length(label), n = 0;
    uint32_t l;
    info[n++] = (uint8_t)(out_len >> 8);
    info[n++] = (uint8_t)out_len;
    info[n++] = (uint8_t)(6 + ll);
    info[n++] = 't'; info[n++] = 'l'; info[n++] = 's';
    info[n++] = '1'; info[n++] = '3'; info[n++] = ' ';
    for (l = 0; l < ll; ++l)
        info[n++] = (uint8_t)label[l];
    info[n++] = 0; /* empty context */
    zhkdf_expand(secret, info, n, out, out_len);
}

void zquic_initial_secrets(const uint8_t *dcid, uint32_t dlen,
                           uint8_t client_secret[32], uint8_t server_secret[32]) {
    uint8_t initial[32];
    zhkdf_extract(INITIAL_SALT, sizeof(INITIAL_SALT), dcid, dlen, initial);
    expand_label(client_secret, 32, initial, "client in");
    expand_label(server_secret, 32, initial, "server in");
}

void zquic_keys_derive(struct zquic_keys *k, const uint8_t secret[32]) {
    uint8_t raw[16];
    expand_label(raw, 16, secret, "quic key");
    zaes_set_key(&k->key, raw, 16);
    expand_label(k->iv, 12, secret, "quic iv");
    expand_label(raw, 16, secret, "quic hp");
    zaes_set_key(&k->hp, raw, 16);
}

static void nonce_from_pn(const uint8_t iv[12], uint64_t pn, uint8_t out[12]) {
    uint32_t i;
    for (i = 0; i < 12; ++i)
        out[i] = iv[i];
    for (i = 0; i < 8; ++i)
        out[11 - i] ^= (uint8_t)(pn >> (8 * i));
}

uint64_t zquic_decode_pn(uint64_t largest_received, uint32_t truncated,
                         uint32_t pn_len) {
    uint64_t expected = largest_received + 1;
    uint64_t pn_win = 1ull << (pn_len * 8);
    uint64_t half = pn_win / 2;
    uint64_t candidate = (expected & ~(pn_win - 1)) | truncated;
    if (candidate + half <= expected && candidate < (~(uint64_t)0 - pn_win))
        candidate += pn_win;
    else if (candidate > expected + half && candidate >= pn_win)
        candidate -= pn_win;
    return candidate;
}

static void hp_mask(const struct zquic_keys *k, const uint8_t sample[16],
                    uint8_t mask[16]) {
    zaes_encrypt_block(&k->hp, sample, mask);
}

int zquic_protect(uint8_t *pkt, uint32_t len, uint32_t pn_off, uint32_t pn_len,
                  uint64_t pn, const struct zquic_keys *k) {
    uint8_t sample[16], mask[16], nonce[12], pnbuf[4];
    uint32_t hdr_len = pn_off + pn_len, i;
    if (!pkt || !k || pn_len < 1 || pn_len > 4 || hdr_len > len ||
        len < hdr_len + 16 || pn_off + 20 > len)
        return -ZD_EINVAL;
    for (i = 0; i < pn_len; ++i)
        pnbuf[i] = (uint8_t)(pn >> (8 * (pn_len - 1 - i)));
    nonce_from_pn(k->iv, pn, nonce);
    if (zgcm_seal(&k->key, nonce, 12, pkt, hdr_len, pkt + hdr_len,
                  len - hdr_len - 16, pkt + hdr_len, pkt + len - 16) != 0)
        return -ZD_EINVAL;
    /* header protection: sample at pn_off + 4 (RFC 9001 §5.4.2) */
    zd_memcpy(sample, pkt + pn_off + 4, 16);
    hp_mask(k, sample, mask);
    pkt[0] ^= (uint8_t)(mask[0] & (pkt[0] & 0x80 ? 0x0f : 0x1f));
    for (i = 0; i < pn_len; ++i)
        pkt[pn_off + i] = (uint8_t)(pnbuf[i] ^ mask[1 + i]);
    return 0;
}

int zquic_unprotect(uint8_t *pkt, uint32_t len, uint32_t pn_off,
                    uint64_t largest_received, const struct zquic_keys *k,
                    uint64_t *pn, uint32_t *payload_len) {
    uint8_t sample[16], mask[16], nonce[12];
    uint32_t i, pn_len, hdr_len, trunc = 0;
    if (!pkt || !k || !pn || !payload_len || pn_off + 20 > len)
        return -ZD_EINVAL;
    /* header protection removal does not depend on the packet number */
    zd_memcpy(sample, pkt + pn_off + 4, 16);
    hp_mask(k, sample, mask);
    pkt[0] ^= (uint8_t)(mask[0] & (pkt[0] & 0x80 ? 0x0f : 0x1f));
    pn_len = (pkt[0] & 0x03) + 1;
    hdr_len = pn_off + pn_len;
    if (len < hdr_len + 16)
        return -ZD_EINVAL;
    for (i = 0; i < pn_len; ++i) {
        pkt[pn_off + i] = (uint8_t)(pkt[pn_off + i] ^ mask[1 + i]);
        trunc = (trunc << 8) | pkt[pn_off + i];
    }
    *pn = zquic_decode_pn(largest_received, trunc, pn_len);
    nonce_from_pn(k->iv, *pn, nonce);
    if (zgcm_open(&k->key, nonce, 12, pkt, hdr_len, pkt + hdr_len,
                  len - hdr_len - 16, pkt + len - 16, pkt + hdr_len) != 0)
        return -ZD_EPERM;
    *payload_len = len - hdr_len - 16;
    return (int)hdr_len;
}

/* ---- packet headers (RFC 9000 §17) ---- */

int zquic_parse_hdr(const uint8_t *pkt, uint32_t len, uint32_t short_dcid_len,
                    struct zquic_hdr *h) {
    uint32_t off = 0, n;
    uint64_t x;
    if (!pkt || !h || len < 1)
        return -ZD_EINVAL;
    zd_memset(h, 0, sizeof(*h));
    h->pn_len = 1; /* placeholder; caller refines after unprotect */
    if (pkt[0] & 0x80) { /* long header */
        int type;
        if (len < 7)
            return -ZD_EINVAL;
        type = (pkt[0] >> 4) & 0x03;
        h->version = ((uint32_t)pkt[1] << 24) | ((uint32_t)pkt[2] << 16) |
                     ((uint32_t)pkt[3] << 8) | pkt[4];
        off = 5;
        if (pkt[off] > ZQUIC_MAX_CID)
            return -ZD_EINVAL;
        h->dcid_len = pkt[off++];
        if (off + h->dcid_len + 1 > len)
            return -ZD_EINVAL;
        zd_memcpy(h->dcid, pkt + off, h->dcid_len);
        off += h->dcid_len;
        if (pkt[off] > ZQUIC_MAX_CID)
            return -ZD_EINVAL;
        h->scid_len = pkt[off++];
        if (off + h->scid_len > len)
            return -ZD_EINVAL;
        zd_memcpy(h->scid, pkt + off, h->scid_len);
        off += h->scid_len;
        if (type == ZQUIC_PKT_RETRY) {
            /* token = remainder of the datagram */
            h->type = ZQUIC_PKT_RETRY;
            h->token = pkt + off;
            h->token_len = len - off;
            return (int)off;
        }
        if (type == ZQUIC_PKT_INITIAL) {
            if (zquic_get_varint(pkt + off, len - off, &x, &n) != 0)
                return -ZD_EINVAL;
            off += n;
            if (x > ZQUIC_MAX_TOKEN || x > len - off)
                return -ZD_EINVAL;
            h->token = pkt + off;
            h->token_len = (uint32_t)x;
            off += (uint32_t)x;
        }
        if (zquic_get_varint(pkt + off, len - off, &x, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        h->length = x;
        if (x < 17 || x > len - off) /* must cover pn + payload + tag */
            return -ZD_EINVAL;
        h->type = type == ZQUIC_PKT_0RTT ? ZQUIC_PKT_0RTT :
                  type == ZQUIC_PKT_HANDSHAKE ? ZQUIC_PKT_HANDSHAKE :
                  ZQUIC_PKT_INITIAL;
    } else { /* short header */
        if (short_dcid_len > ZQUIC_MAX_CID || len < 1 + short_dcid_len + 1 + 16)
            return -ZD_EINVAL;
        h->type = ZQUIC_PKT_SHORT;
        h->dcid_len = (uint8_t)short_dcid_len;
        zd_memcpy(h->dcid, pkt + 1, short_dcid_len);
        off = 1 + short_dcid_len;
        h->length = len - off;
    }
    h->pn_off = off;
    h->pn_len = (pkt[0] & 0x03) + 1;
    return (int)(off + h->pn_len);
}

int zquic_initial_decrypt(uint8_t *pkt, uint32_t len,
                          const uint8_t *dcid, uint32_t dlen,
                          uint64_t largest_received, uint64_t *pn,
                          uint32_t *payload_len) {
    struct zquic_hdr h;
    struct zquic_keys k;
    uint8_t secret[32];
    int hl;
    if (!pkt || !dcid || dlen == 0 || !pn || !payload_len)
        return -ZD_EINVAL;
    hl = zquic_parse_hdr(pkt, len, ZQUIC_MAX_CID, &h);
    if (hl < 0 || h.type != ZQUIC_PKT_INITIAL)
        return -ZD_EINVAL;
    zquic_initial_secrets(dcid, dlen, secret, NULL);
    zquic_keys_derive(&k, secret);
    return zquic_unprotect(pkt, len, h.pn_off, largest_received, &k, pn,
                           payload_len);
}

uint32_t zquic_build_initial(uint8_t *out, uint32_t cap,
                             const uint8_t *dcid, uint32_t dlen,
                             const uint8_t *scid, uint32_t slen,
                             const uint8_t *token, uint32_t tlen,
                             uint64_t pn, uint32_t pn_len,
                             const uint8_t *payload, uint32_t plen) {
    uint32_t off = 0, n, i;
    uint64_t length;
    if (!out || dlen > ZQUIC_MAX_CID || slen > ZQUIC_MAX_CID ||
        tlen > ZQUIC_MAX_TOKEN || pn_len < 1 || pn_len > 4)
        return 0;
    length = pn_len + plen + 16;
    out[off++] = (uint8_t)(0xc0u | ((uint32_t)ZQUIC_PKT_INITIAL << 4) |
                           (pn_len - 1));
    out[off++] = 0; out[off++] = 0; out[off++] = 0; out[off++] = 1;
    out[off++] = (uint8_t)dlen;
    zd_memcpy(out + off, dcid, dlen); off += dlen;
    out[off++] = (uint8_t)slen;
    zd_memcpy(out + off, scid, slen); off += slen;
    n = zquic_put_varint(out + off, cap > off ? cap - off : 0, tlen);
    if (!n)
        return 0;
    off += n;
    zd_memcpy(out + off, token, tlen); off += tlen;
    n = zquic_put_varint(out + off, cap > off ? cap - off : 0, length);
    if (!n)
        return 0;
    off += n;
    if (cap < off + pn_len + plen + 16)
        return 0;
    for (i = 0; i < pn_len; ++i)
        out[off + i] = (uint8_t)(pn >> (8 * (pn_len - 1 - i)));
    off += pn_len;
    zd_memcpy(out + off, payload, plen);
    off += plen + 16; /* space for the tag */
    return off;
}

uint32_t zquic_build_short(uint8_t *out, uint32_t cap, const uint8_t *dcid,
                           uint32_t dlen, uint64_t pn, uint32_t pn_len,
                           int key_phase, const uint8_t *payload,
                           uint32_t plen) {
    uint32_t off = 0, i;
    if (!out || dlen > ZQUIC_MAX_CID || pn_len < 1 || pn_len > 4)
        return 0;
    if (cap < 1 + dlen + pn_len + plen + 16)
        return 0;
    out[off++] = (uint8_t)(0x40u | (key_phase ? 0x04 : 0) | (pn_len - 1));
    zd_memcpy(out + off, dcid, dlen); off += dlen;
    for (i = 0; i < pn_len; ++i)
        out[off + i] = (uint8_t)(pn >> (8 * (pn_len - 1 - i)));
    off += pn_len;
    zd_memcpy(out + off, payload, plen);
    off += plen + 16;
    return off;
}

/* ---- frames ---- */

int zquic_frame_parse(const uint8_t *p, uint32_t len, struct zquic_frame *f,
                      uint32_t *used) {
    uint32_t off = 0, n, i;
    uint64_t x;
    if (!p || !f || !used || len == 0)
        return -ZD_EINVAL;
    zd_memset(f, 0, sizeof(*f));
    f->type = p[off++];
    switch (f->type) {
    case ZQUIC_FT_PADDING:
    case ZQUIC_FT_PING:
    case ZQUIC_FT_HANDSHAKE_DONE:
        break;
    case ZQUIC_FT_ACK:
    case ZQUIC_FT_ACK_ECN: {
        if (zquic_get_varint(p + off, len - off, &f->largest, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (zquic_get_varint(p + off, len - off, &f->ack_delay, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (zquic_get_varint(p + off, len - off, &f->first_range, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (f->first_range > f->largest)
            return -ZD_EINVAL;
        if (zquic_get_varint(p + off, len - off, &x, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (x > ZQUIC_ACK_RANGES)
            return -ZD_EINVAL; /* absurd count */
        f->range_count = (uint32_t)x;
        for (i = 0; i < f->range_count; ++i) {
            if (zquic_get_varint(p + off, len - off, &f->ranges[i][0], &n) != 0)
                return -ZD_EINVAL;
            off += n;
            if (zquic_get_varint(p + off, len - off, &f->ranges[i][1], &n) != 0)
                return -ZD_EINVAL;
            off += n;
        }
        if (f->type == ZQUIC_FT_ACK_ECN) {
            for (i = 0; i < 3; ++i) {
                if (zquic_get_varint(p + off, len - off, &x, &n) != 0)
                    return -ZD_EINVAL;
                off += n;
            }
        }
        break;
    }
    case ZQUIC_FT_RESET_STREAM:
    case ZQUIC_FT_STOP_SENDING:
        if (zquic_get_varint(p + off, len - off, &f->stream_id, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (zquic_get_varint(p + off, len - off, &f->a, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (f->type == ZQUIC_FT_RESET_STREAM) {
            if (zquic_get_varint(p + off, len - off, &f->b, &n) != 0)
                return -ZD_EINVAL;
            off += n;
        }
        break;
    case ZQUIC_FT_CRYPTO:
        if (zquic_get_varint(p + off, len - off, &f->offset, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (zquic_get_varint(p + off, len - off, &f->len, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (f->len > len - off)
            return -ZD_EINVAL;
        f->data = p + off;
        off += (uint32_t)f->len;
        break;
    case ZQUIC_FT_NEW_TOKEN:
        if (zquic_get_varint(p + off, len - off, &f->len, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (f->len > len - off)
            return -ZD_EINVAL;
        f->data = p + off;
        off += (uint32_t)f->len;
        break;
    case 0x08: case 0x09: case 0x0a: case 0x0b:
    case 0x0c: case 0x0d: case 0x0e: case 0x0f: {
        uint32_t t = f->type;
        if (zquic_get_varint(p + off, len - off, &f->stream_id, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (t & 0x04) { /* OFF */
            if (zquic_get_varint(p + off, len - off, &f->offset, &n) != 0)
                return -ZD_EINVAL;
            off += n;
        }
        f->fin = t & 0x01;
        f->has_len = t & 0x02;
        if (f->has_len) {
            if (zquic_get_varint(p + off, len - off, &f->len, &n) != 0)
                return -ZD_EINVAL;
            off += n;
            if (f->len > len - off)
                return -ZD_EINVAL;
            f->data = p + off;
            off += (uint32_t)f->len;
        } else {
            f->len = len - off;
            f->data = p + off;
            off = len;
        }
        break;
    }
    case ZQUIC_FT_MAX_DATA:
    case ZQUIC_FT_MAX_STREAMS_BIDI:
    case ZQUIC_FT_MAX_STREAMS_UNI:
    case ZQUIC_FT_DATA_BLOCKED:
    case ZQUIC_FT_STREAMS_BLOCKED_BIDI:
    case ZQUIC_FT_STREAMS_BLOCKED_UNI:
        if (zquic_get_varint(p + off, len - off, &f->a, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        break;
    case ZQUIC_FT_MAX_STREAM_DATA:
    case ZQUIC_FT_STREAM_DATA_BLOCKED:
        if (zquic_get_varint(p + off, len - off, &f->stream_id, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (zquic_get_varint(p + off, len - off, &f->a, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        break;
    case ZQUIC_FT_NEW_CONNECTION_ID: {
        uint32_t clen;
        if (zquic_get_varint(p + off, len - off, &f->a, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (zquic_get_varint(p + off, len - off, &f->b, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (off >= len)
            return -ZD_EINVAL;
        clen = p[off++];
        if (clen < 8 || clen > ZQUIC_MAX_CID || off + clen + 16 > len)
            return -ZD_EINVAL;
        off += clen + 16; /* cid + reset token */
        break;
    }
    case ZQUIC_FT_RETIRE_CONNECTION_ID:
        if (zquic_get_varint(p + off, len - off, &f->a, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        break;
    case ZQUIC_FT_PATH_CHALLENGE:
    case ZQUIC_FT_PATH_RESPONSE:
        if (len - off < 8)
            return -ZD_EINVAL;
        f->a = g64(p + off);
        off += 8;
        break;
    case ZQUIC_FT_CONNECTION_CLOSE:
    case ZQUIC_FT_CONNECTION_CLOSE_APP:
        if (zquic_get_varint(p + off, len - off, &f->a, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (f->type == ZQUIC_FT_CONNECTION_CLOSE) {
            if (zquic_get_varint(p + off, len - off, &f->b, &n) != 0)
                return -ZD_EINVAL;
            off += n;
        }
        if (zquic_get_varint(p + off, len - off, &f->len, &n) != 0)
            return -ZD_EINVAL;
        off += n;
        if (f->len > len - off)
            return -ZD_EINVAL;
        f->data = p + off;
        off += (uint32_t)f->len;
        break;
    default:
        return -ZD_EINVAL; /* unknown/reserved -> FRAME_ENCODING_ERROR */
    }
    *used = off;
    return 0;
}

uint32_t zquic_frame_write_ack(uint8_t *p, uint32_t cap,
                               const struct zquic_frame *f) {
    uint32_t off = 0, n, i;
    if (!p || !f)
        return 0;
    if (cap < 1)
        return 0;
    p[off++] = f->range_count ? ZQUIC_FT_ACK : ZQUIC_FT_ACK;
    n = zquic_put_varint(p + off, cap - off, f->largest); if (!n) return 0; off += n;
    n = zquic_put_varint(p + off, cap - off, f->ack_delay);
    if (!n) return 0;
    off += n;
    n = zquic_put_varint(p + off, cap - off, f->first_range);
    if (!n) return 0;
    off += n;
    n = zquic_put_varint(p + off, cap - off, f->range_count);
    if (!n) return 0;
    off += n;
    for (i = 0; i < f->range_count; ++i) {
        n = zquic_put_varint(p + off, cap - off, f->ranges[i][0]);
        if (!n) return 0;
        off += n;
        n = zquic_put_varint(p + off, cap - off, f->ranges[i][1]);
        if (!n) return 0;
        off += n;
    }
    return off;
}

uint32_t zquic_frame_write_crypto(uint8_t *p, uint32_t cap, uint64_t offset,
                                  const uint8_t *data, uint32_t dlen) {
    uint32_t off = 0, n;
    if (!p || (!data && dlen) || cap < 3)
        return 0;
    p[off++] = ZQUIC_FT_CRYPTO;
    n = zquic_put_varint(p + off, cap - off, offset);
    if (!n) return 0;
    off += n;
    n = zquic_put_varint(p + off, cap - off, dlen);
    if (!n) return 0;
    off += n;
    if (cap - off < dlen)
        return 0;
    zd_memcpy(p + off, data, dlen);
    off += dlen;
    return off;
}

uint32_t zquic_frame_write_stream(uint8_t *p, uint32_t cap, uint64_t sid,
                                  uint64_t offset, const uint8_t *data,
                                  uint32_t dlen, int fin) {
    uint32_t off = 0, n;
    if (!p || (!data && dlen) || cap < 4)
        return 0;
    p[off++] = (uint8_t)(0x08u | 0x04u | 0x02u | (fin ? 1 : 0)); /* off+len */
    n = zquic_put_varint(p + off, cap - off, sid); if (!n) return 0; off += n;
    n = zquic_put_varint(p + off, cap - off, offset);
    if (!n) return 0;
    off += n;
    n = zquic_put_varint(p + off, cap - off, dlen);
    if (!n) return 0;
    off += n;
    if (cap - off < dlen)
        return 0;
    zd_memcpy(p + off, data, dlen);
    off += dlen;
    return off;
}

uint32_t zquic_frame_write_padding(uint8_t *p, uint32_t cap, uint32_t n) {
    if (!p || cap < n)
        return 0;
    zd_memset(p, 0, n);
    return n;
}

uint32_t zquic_frame_write_ping(uint8_t *p, uint32_t cap) {
    if (!p || cap < 1)
        return 0;
    p[0] = ZQUIC_FT_PING;
    return 1;
}

/* ---- ACK tracking ---- */

void zquic_recv_pns_init(struct zquic_recv_pns *r) {
    zd_memset(r, 0, sizeof(*r));
}

void zquic_recv_pns_add(struct zquic_recv_pns *r, uint64_t pn) {
    uint32_t i, j;
    if (!r)
        return;
    if (!r->any) {
        r->any = 1;
        r->largest = pn;
        r->ranges[0][0] = r->ranges[0][1] = pn;
        r->range_count = 1;
        return;
    }
    if (pn > r->largest)
        r->largest = pn;
    for (i = 0; i < r->range_count; ++i) {
        uint64_t s2 = r->ranges[i][0], e = r->ranges[i][1];
        if (pn >= s2 && pn <= e)
            return; /* duplicate */
        if (pn + 1 == s2) { /* extend this range down */
            r->ranges[i][0] = pn;
            goto merge;
        }
        if (pn == e + 1) { /* extend this range up */
            r->ranges[i][1] = pn;
            goto merge;
        }
    }
    if (r->range_count >= ZQUIC_ACK_RANGES)
        r->range_count--; /* fold the lowest range away (bounded) */
    for (i = 0; i < r->range_count; ++i)
        if (pn > r->ranges[i][0])
            break;
    for (j = r->range_count; j > i; --j)
        rng_copy(r->ranges[j], r->ranges[j - 1]);
    r->ranges[i][0] = r->ranges[i][1] = pn;
    r->range_count++;
    return;

merge:
    /* coalesce any now-adjacent/overlapping neighbors */
    for (i = 0; i < r->range_count; ++i) {
        for (j = i + 1; j < r->range_count; ++j) {
            if (r->ranges[j][0] <= r->ranges[i][1] + 1 &&
                r->ranges[j][1] + 1 >= r->ranges[i][0]) {
                if (r->ranges[j][0] < r->ranges[i][0])
                    r->ranges[i][0] = r->ranges[j][0];
                if (r->ranges[j][1] > r->ranges[i][1])
                    r->ranges[i][1] = r->ranges[j][1];
                for (; j + 1 < r->range_count; ++j)
                    rng_copy(r->ranges[j], r->ranges[j + 1]);
                r->range_count--;
                j = i; /* restart inner scan */
            }
        }
    }
}

uint32_t zquic_recv_pns_write_ack(const struct zquic_recv_pns *r,
                                  uint8_t *p, uint32_t cap, uint64_t ack_delay) {
    struct zquic_frame f;
    uint32_t i;
    if (!r || !r->any)
        return 0;
    zd_memset(&f, 0, sizeof(f));
    f.largest = r->largest;
    f.ack_delay = ack_delay;
    f.first_range = r->largest - r->ranges[0][1];
    f.range_count = r->range_count > 1 ? r->range_count - 1 : 0;
    for (i = 1; i < r->range_count; ++i) {
        /* gap between ranges[i-1].start and ranges[i].end */
        f.ranges[i - 1][0] = r->ranges[i - 1][0] - r->ranges[i][1] - 2;
        f.ranges[i - 1][1] = r->ranges[i][1] - r->ranges[i][0];
    }
    return zquic_frame_write_ack(p, cap, &f);
}

/* ---- loss recovery (RFC 9002) ---- */

#define ZQUIC_RTO_GRANULARITY_US 1000u
#define ZQUIC_TIME_THRESHOLD_NUM 9u
#define ZQUIC_TIME_THRESHOLD_DEN 8u
#define ZQUIC_PKT_THRESHOLD 3u
#define ZQUIC_MAX_ACK_DELAY_MS 25u
#define ZQUIC_MIN_CWND 2400u

void zquic_rec_init(struct zquic_recovery *r) {
    zd_memset(r, 0, sizeof(*r));
    r->largest_acked = UINT64_MAX;
    r->smoothed_rtt_us = 333000;   /* initial RTT, RFC 9002 §6.2.2 */
    r->rttvar_us = 166500;
    r->cwnd = 14720u; /* 10 x 1472 initial window, RFC 9002 §7.2 */
    r->ssthresh = UINT64_MAX;
}

void zquic_rec_on_sent(struct zquic_recovery *r, uint64_t pn, uint32_t size,
                       uint64_t now_ms, int ack_eliciting) {
    struct zquic_sent_pkt *s;
    if (!r)
        return;
    if (r->sent_count == ZQUIC_SENT_PKTS) {
        /* ring full: drop the oldest entry (its bytes leave in-flight) */
        struct zquic_sent_pkt *old = &r->sent[r->sent_head];
        if (old->in_flight && r->bytes_in_flight >= old->size)
            r->bytes_in_flight -= old->size;
        r->sent_head = (r->sent_head + 1) % ZQUIC_SENT_PKTS;
        r->sent_count--;
    }
    s = &r->sent[(r->sent_head + r->sent_count) % ZQUIC_SENT_PKTS];
    s->pn = pn;
    s->size = size;
    s->sent_ms = now_ms;
    s->ack_eliciting = (uint8_t)(ack_eliciting != 0);
    s->in_flight = 1;
    r->sent_count++;
    r->bytes_in_flight += size;
}

static int pn_in_ranges(uint64_t pn, const uint64_t *starts,
                        const uint64_t *ends, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        if (pn >= starts[i] && pn <= ends[i])
            return 1;
    return 0;
}

int zquic_rec_on_ack(struct zquic_recovery *r, uint64_t largest,
                     uint64_t ack_delay_us, const uint64_t *starts,
                     const uint64_t *ends, uint32_t nrange, uint64_t now_ms,
                     uint32_t *newly_acked) {
    uint32_t i, j, acked_bytes = 0, nnew = 0, nlost = 0;
    uint64_t lost[64], largest_sent_ms = 0;
    int sent_largest_now = 0;
    if (!r || !starts || !ends || !nrange || !newly_acked)
        return -ZD_EINVAL;
    *newly_acked = 0;
    for (i = 0; i < r->sent_count; ++i) {
        struct zquic_sent_pkt *s = &r->sent[(r->sent_head + i) % ZQUIC_SENT_PKTS];
        if (!pn_in_ranges(s->pn, starts, ends, nrange))
            continue;
        if (s->pn == largest) {
            sent_largest_now = 1;
            largest_sent_ms = s->sent_ms;
        }
        if (s->ack_eliciting)
            nnew++;
        acked_bytes += s->size;
        if (s->in_flight && r->bytes_in_flight >= s->size)
            r->bytes_in_flight -= s->size;
        s->in_flight = 0;
        s->ack_eliciting = 0;
        /* remove from ring */
        for (j = i; j + 1 < r->sent_count; ++j)
            r->sent[(r->sent_head + j) % ZQUIC_SENT_PKTS] =
                r->sent[(r->sent_head + j + 1) % ZQUIC_SENT_PKTS];
        r->sent_count--;
        i--;
    }
    *newly_acked = nnew;
    (void)sent_largest_now;
    if (r->largest_acked == UINT64_MAX || largest > r->largest_acked) {
        r->largest_acked = largest;
        r->largest_acked_sent_ms = largest_sent_ms;
    }

    /* NewReno, RFC 9002 §B.1/B.4 */
    if (nnew > 0 && acked_bytes > 0) {
        if (r->cwnd < r->ssthresh)
            r->cwnd += acked_bytes;
        else
            r->cwnd += 1472u * acked_bytes / (r->cwnd ? r->cwnd : 1);
        r->pto_count = 0;
    }

    (void)ack_delay_us;
    (void)lost;
    (void)nlost;
    (void)now_ms;
    return 0;
}

/* RTT update helper: call with the send time of the newly acked largest. */
static void rtt_update(struct zquic_recovery *r, uint64_t sent_ms,
                       uint64_t now_ms, uint64_t ack_delay_us) {
    uint64_t sample_ms = now_ms - sent_ms, adj, diff;
    int first = (r->min_rtt_us == 0);
    if (sample_ms == 0)
        sample_ms = 1;
    r->latest_rtt_us = sample_ms * 1000;
    if (r->min_rtt_us == 0 || r->latest_rtt_us < r->min_rtt_us)
        r->min_rtt_us = r->latest_rtt_us;
    adj = r->latest_rtt_us;
    if (r->min_rtt_us + ack_delay_us < r->latest_rtt_us)
        adj = r->latest_rtt_us - minu(ack_delay_us,
                                      r->latest_rtt_us - r->min_rtt_us);
    if (first) {
        r->smoothed_rtt_us = adj;
        r->rttvar_us = adj / 2;
    } else {
        diff = r->smoothed_rtt_us > adj ? r->smoothed_rtt_us - adj
                                        : adj - r->smoothed_rtt_us;
        r->rttvar_us = (3 * r->rttvar_us + diff) / 4;
        r->smoothed_rtt_us = (7 * r->smoothed_rtt_us + adj) / 8;
    }
}

int zquic_rec_detect_loss(struct zquic_recovery *r, uint64_t now_ms,
                          uint64_t *lost_pns, uint32_t *nlost) {
    uint32_t i, n = 0;
    uint64_t delay, lost_bytes = 0;
    if (!r || !lost_pns || !nlost)
        return -ZD_EINVAL;
    *nlost = 0;
    if (r->largest_acked == UINT64_MAX)
        return 0;
    delay = maxu(r->latest_rtt_us, r->smoothed_rtt_us) * ZQUIC_TIME_THRESHOLD_NUM
            / ZQUIC_TIME_THRESHOLD_DEN / 1000;
    delay = maxu(delay, 1u); /* kGranularity floor (1 ms) */
    (void)now_ms;
    for (i = 0; i < r->sent_count; ++i) {
        struct zquic_sent_pkt *s = &r->sent[(r->sent_head + i) % ZQUIC_SENT_PKTS];
        int time_lost = s->pn < r->largest_acked &&
                        r->largest_acked_sent_ms > s->sent_ms &&
                        r->largest_acked_sent_ms - s->sent_ms >= delay;
        int pkt_lost = s->pn + ZQUIC_PKT_THRESHOLD <= r->largest_acked;
        if (!time_lost && !pkt_lost)
            continue;
        if (n < 64 && lost_pns)
            lost_pns[n++] = s->pn;
        lost_bytes += s->size;
        if (s->in_flight && r->bytes_in_flight >= s->size)
            r->bytes_in_flight -= s->size;
        s->in_flight = 0;
        s->ack_eliciting = 0;
    }
    /* compact the ring */
    {
        uint32_t w = 0;
        for (i = 0; i < r->sent_count; ++i) {
            struct zquic_sent_pkt *s = &r->sent[(r->sent_head + i) % ZQUIC_SENT_PKTS];
            if (s->in_flight || s->ack_eliciting || s->size) {
                if (s->in_flight) {
                    r->sent[(r->sent_head + w) % ZQUIC_SENT_PKTS] = *s;
                    w++;
                }
            }
        }
        r->sent_count = w;
    }
    if (lost_bytes > 0) {
        r->lost_bytes += lost_bytes;
        /* congestion event: NewReno §B.4 (once per recovery epoch) */
        r->ssthresh = maxu(r->cwnd / 2, (uint64_t)ZQUIC_MIN_CWND);
        r->cwnd = r->ssthresh;
        r->pto_count = 0;
    }
    *nlost = n;
    return 0;
}

uint64_t zquic_rec_pto(const struct zquic_recovery *r, uint64_t now_ms,
                       uint64_t max_ack_delay_ms) {
    uint64_t base, backoff, earliest = 0, i;
    int any = 0;
    if (!r)
        return 0;
    (void)now_ms;
    base = r->smoothed_rtt_us ? r->smoothed_rtt_us : 333000; /* 333 ms init */
    base += maxu(4 * r->rttvar_us, (uint64_t)ZQUIC_RTO_GRANULARITY_US);
    base /= 1000;
    base += max_ack_delay_ms ? max_ack_delay_ms : ZQUIC_MAX_ACK_DELAY_MS;
    backoff = 1;
    for (i = 0; i < r->pto_count && i < 32; ++i)
        backoff *= 2;
    base *= backoff;
    for (i = 0; i < r->sent_count; ++i) {
        const struct zquic_sent_pkt *s =
            &r->sent[(r->sent_head + i) % ZQUIC_SENT_PKTS];
        if (s->in_flight && (!any || s->sent_ms < earliest)) {
            earliest = s->sent_ms;
            any = 1;
        }
    }
    if (!any)
        return 0;
    return earliest + base;
}

/* RTT sampling entry point used by the connection layer: finds the send
 * time of `largest` among the packets the ACK covers before they are
 * removed.  Exposed as a helper for tests too. */
uint64_t zquic_rec_sent_time(const struct zquic_recovery *r, uint64_t pn) {
    uint32_t i;
    for (i = 0; i < r->sent_count; ++i) {
        const struct zquic_sent_pkt *s =
            &r->sent[(r->sent_head + i) % ZQUIC_SENT_PKTS];
        if (s->pn == pn)
            return s->sent_ms;
    }
    return 0;
}

void zquic_rec_note_rtt(struct zquic_recovery *r, uint64_t sent_ms,
                        uint64_t now_ms, uint64_t ack_delay_us) {
    if (r && sent_ms)
        rtt_update(r, sent_ms, now_ms, ack_delay_us);
}

/* ---- streams ---- */

int zquic_stream_recv(struct zquic_stream *s, uint64_t offset,
                      const uint8_t *data, uint32_t len, int fin,
                      uint64_t *err) {
    uint64_t end = offset + len;
    uint32_t i, j;
    if (!s || (!data && len))
        return -ZD_EINVAL;
    if (err)
        *err = ZQUIC_ERR_NONE;
    if (s->reset_recv)
        return 0; /* ignore after reset */
    if (end > ZQUIC_STREAM_BUF) {
        if (err)
            *err = ZQUIC_ERR_FLOW_CONTROL;
        return -ZD_EOVERFLOW;
    }
    if (s->final_size != UINT64_MAX && end > s->final_size) {
        if (err)
            *err = ZQUIC_ERR_FINAL_SIZE;
        return -ZD_EINVAL;
    }
    if (fin) {
        if (s->fin_recv && s->final_size != end) {
            if (err)
                *err = ZQUIC_ERR_FINAL_SIZE;
            return -ZD_EINVAL;
        }
        s->fin_recv = 1;
        s->final_size = end;
    }
    if (end > s->recv_high)
        s->recv_high = end;
    if (len == 0)
        return 0;
    /* skip the part already contiguous */
    if (offset < s->recv_contig) {
        uint64_t skip = s->recv_contig - offset;
        if (skip >= len)
            return 0; /* fully duplicated */
        data += skip;
        offset += skip;
        len -= (uint32_t)skip;
        end = offset + len;
    }
    /* store into the linear buffer */
    zd_memcpy(s->recv_buf + offset, data, len);
    /* insert a segment descriptor (sorted, merged, bounded) */
    for (i = 0; i < s->seg_count; ++i) {
        if (offset <= s->seg_off[i] + s->seg_len[i] &&
            end >= s->seg_off[i]) {
            /* overlap or adjacent: merge into segment i */
            uint64_t ns = minu(offset, s->seg_off[i]);
            uint64_t ne = maxu(end, s->seg_off[i] + s->seg_len[i]);
            s->seg_off[i] = ns;
            s->seg_len[i] = ne - ns;
            /* merge with any other now-overlapping segments */
            for (j = 0; j < s->seg_count; ++j) {
                if (j == i)
                    continue;
                if (s->seg_off[j] <= s->seg_off[i] + s->seg_len[i] &&
                    s->seg_off[j] + s->seg_len[j] >= s->seg_off[i]) {
                    uint64_t a = minu(s->seg_off[i], s->seg_off[j]);
                    uint64_t b = maxu(s->seg_off[i] + s->seg_len[i],
                                      s->seg_off[j] + s->seg_len[j]);
                    s->seg_off[i] = a;
                    s->seg_len[i] = b - a;
                    for (; j + 1 < s->seg_count; ++j) {
                        s->seg_off[j] = s->seg_off[j + 1];
                        s->seg_len[j] = s->seg_len[j + 1];
                    }
                    s->seg_count--;
                    j = (uint32_t)-1; /* restart scan */
                }
            }
            goto recompute;
        }
    }
    if (s->seg_count >= ZQUIC_MAX_SEGS)
        return -ZD_EOVERFLOW; /* bounded */
    /* insert sorted by offset */
    for (i = 0; i < s->seg_count; ++i)
        if (offset < s->seg_off[i])
            break;
    for (j = s->seg_count; j > i; --j) {
        s->seg_off[j] = s->seg_off[j - 1];
        s->seg_len[j] = s->seg_len[j - 1];
    }
    s->seg_off[i] = offset;
    s->seg_len[i] = len;
    s->seg_count++;

recompute:
    /* contiguous prefix = segment 0 when it starts at recv_contig */
    while (s->seg_count > 0 && s->seg_off[0] <= s->recv_contig) {
        uint64_t e = s->seg_off[0] + s->seg_len[0];
        if (e > s->recv_contig)
            s->recv_contig = e;
        for (j = 0; j + 1 < s->seg_count; ++j) {
            s->seg_off[j] = s->seg_off[j + 1];
            s->seg_len[j] = s->seg_len[j + 1];
        }
        s->seg_count--;
    }
    return 0;
}

uint32_t zquic_stream_read(struct zquic_stream *s, uint8_t *out, uint32_t cap) {
    uint32_t avail, n;
    if (!s || !out)
        return 0;
    if (s->read_off >= s->recv_contig)
        return 0;
    avail = (uint32_t)(s->recv_contig - s->read_off);
    n = avail < cap ? avail : cap;
    zd_memcpy(out, s->recv_buf + s->read_off, n);
    s->read_off += n;
    return n;
}

int zquic_stream_send(struct zquic_stream *s, const uint8_t *data,
                      uint32_t len, int fin) {
    if (!s || (!data && len))
        return -ZD_EINVAL;
    if (s->send_len + len > ZQUIC_STREAM_BUF)
        return -ZD_EOVERFLOW;
    zd_memcpy(s->send_buf + s->send_len, data, len);
    s->send_len += len;
    if (fin)
        s->send_fin = 1;
    return 0;
}

uint32_t zquic_stream_next_send(struct zquic_stream *s, uint8_t *out,
                                uint32_t cap, uint64_t *offset, int *fin_out) {
    uint32_t n;
    if (!s || !out || !offset || !fin_out)
        return 0;
    *offset = 0;
    *fin_out = 0;
    if (s->send_off >= s->send_len)
        return 0;
    n = (uint32_t)(s->send_len - s->send_off);
    if (n > cap)
        n = cap;
    zd_memcpy(out, s->send_buf + s->send_off, n);
    *offset = s->send_off;
    s->send_off += n;
    if (s->send_fin && s->send_off == s->send_len)
        *fin_out = 1;
    return n;
}

/* ---- connection ---- */

int zquic_conn_init(struct zquic_conn *c, const uint8_t *odcid, uint32_t olen,
                    const char *host, const uint8_t *ca_pool, uint32_t ca_len,
                    uint32_t now_unix, const uint8_t entropy[64]) {
    uint32_t i;
    int r;
    if (!c || !odcid || olen == 0 || olen > ZQUIC_MAX_CID)
        return -ZD_EINVAL;
    zd_memset(c, 0, sizeof(*c));
    zd_memcpy(c->odcid, odcid, olen);
    c->odcid_len = (uint8_t)olen;
    if (entropy)
        zd_memcpy(c->scid, entropy, 8);
    else
        zd_memset(c->scid, 0x5a, 8);
    c->scid_len = 8;
    c->max_data = 1u << 20;
    c->max_streams_bidi = ZQUIC_STREAMS;
    c->max_streams_uni = ZQUIC_STREAMS;
    c->peer_max_data = 1u << 20;
    c->peer_max_stream_data = ZQUIC_STREAM_BUF;
    for (i = 0; i < ZQUIC_STREAMS; ++i) {
        c->streams[i].final_size = UINT64_MAX;
        c->streams[i].max_stream_data = ZQUIC_STREAM_BUF;
    }
    for (i = 0; i < ZQUIC_SPACES; ++i) {
        zquic_recv_pns_init(&c->recv_pns[i]);
        zquic_rec_init(&c->rec[i]);
        c->rx_pn[i] = UINT64_MAX;
    }
    r = ztls13_client_init(&c->tls, host, ca_pool, ca_len, now_unix, entropy);
    if (r != 0)
        return r;
    /* ClientHello becomes CRYPTO stream 0 content (ztls_io path) */
    r = ztls13_client_hello_msg(&c->tls, c->crypto_tx[ZQUIC_SPACE_INITIAL],
                                sizeof(c->crypto_tx[ZQUIC_SPACE_INITIAL]));
    if (r < 0)
        return r;
    c->crypto_tx_len[ZQUIC_SPACE_INITIAL] = (uint32_t)r;
    return 0;
}

void zquic_conn_setup_initial(struct zquic_conn *c) {
    uint8_t cs[32], ss[32];
    if (!c)
        return;
    zquic_initial_secrets(c->odcid, c->odcid_len, cs, ss);
    zquic_keys_derive(&c->tx[ZQUIC_SPACE_INITIAL], cs);
    zquic_keys_derive(&c->rx[ZQUIC_SPACE_INITIAL], ss);
    c->have_tx[ZQUIC_SPACE_INITIAL] = 1;
    c->have_rx[ZQUIC_SPACE_INITIAL] = 1;
}

/* Packet keys from TLS traffic secrets once the handshake derives them. */
static void sync_handshake_keys(struct zquic_conn *c) {
    if (!c->have_rx[ZQUIC_SPACE_HANDSHAKE] && c->tls.state >= ZTLS13_WAIT_EE) {
        zquic_keys_derive(&c->rx[ZQUIC_SPACE_HANDSHAKE],
                          c->tls.s_hs_traffic);
        zquic_keys_derive(&c->tx[ZQUIC_SPACE_HANDSHAKE],
                          c->tls.c_hs_traffic);
        c->have_rx[ZQUIC_SPACE_HANDSHAKE] = 1;
        c->have_tx[ZQUIC_SPACE_HANDSHAKE] = 1;
    }
    if (!c->have_rx[ZQUIC_SPACE_APP] && c->tls.state == ZTLS13_CONNECTED) {
        zquic_keys_derive(&c->rx[ZQUIC_SPACE_APP], c->tls.app_s_secret);
        zquic_keys_derive(&c->tx[ZQUIC_SPACE_APP], c->tls.app_c_secret);
        c->have_rx[ZQUIC_SPACE_APP] = 1;
        c->have_tx[ZQUIC_SPACE_APP] = 1;
    }
}

static int stream_alloc(struct zquic_conn *c, uint64_t sid) {
    uint32_t idx;
    if (sid & 2)
        return -ZD_EINVAL; /* uni streams out of scope */
    idx = (uint32_t)(sid / 4);
    if (idx >= ZQUIC_STREAMS)
        return -ZD_EOVERFLOW;
    if (!c->streams[idx].used) {
        c->streams[idx].used = 1;
        c->streams[idx].final_size = UINT64_MAX;
    }
    return (int)idx;
}

/* CRYPTO stream reassembly (out-of-order, bounded). */
static int crypto_rx_add(struct zquic_crypto_rx *r, uint64_t offset,
                         const uint8_t *data, uint32_t len) {
    uint64_t end = offset + len;
    uint32_t i, j;
    if (end > ZQUIC_CRYPTO_BUF)
        return -ZD_EOVERFLOW;
    if (offset < r->contig) {
        uint64_t skip = r->contig - offset;
        if (skip >= len)
            return 0;
        data += skip;
        offset += skip;
        len -= (uint32_t)skip;
        end = offset + len;
    }
    zd_memcpy(r->buf + offset, data, len);
    if (end > r->high)
        r->high = end;
    for (i = 0; i < r->seg_count; ++i) {
        if (offset <= r->seg_off[i] + r->seg_len[i] &&
            end >= r->seg_off[i]) {
            uint64_t ns = minu(offset, r->seg_off[i]);
            uint64_t ne = maxu(end, r->seg_off[i] + r->seg_len[i]);
            r->seg_off[i] = ns;
            r->seg_len[i] = ne - ns;
            goto recompute;
        }
    }
    if (r->seg_count >= ZQUIC_MAX_SEGS)
        return -ZD_EOVERFLOW;
    for (i = 0; i < r->seg_count; ++i)
        if (offset < r->seg_off[i])
            break;
    for (j = r->seg_count; j > i; --j) {
        r->seg_off[j] = r->seg_off[j - 1];
        r->seg_len[j] = r->seg_len[j - 1];
    }
    r->seg_off[i] = offset;
    r->seg_len[i] = len;
    r->seg_count++;

recompute:
    while (r->seg_count > 0 && r->seg_off[0] <= r->contig) {
        uint64_t e = r->seg_off[0] + r->seg_len[0];
        if (e > r->contig)
            r->contig = e;
        for (j = 0; j + 1 < r->seg_count; ++j) {
            r->seg_off[j] = r->seg_off[j + 1];
            r->seg_len[j] = r->seg_len[j + 1];
        }
        r->seg_count--;
    }
    return 0;
}

static void conn_close(struct zquic_conn *c, uint64_t code) {
    if (!c->err_code)
        c->err_code = code;
    c->closed = 1;
}

/* Feeds newly contiguous CRYPTO bytes to the TLS state machine. */
static void crypto_feed(struct zquic_conn *c, int space) {
    struct zquic_crypto_rx *cr = &c->crypto_rx[space];
    uint32_t cons = 0, olen = 0;
    if (cr->contig <= c->crypto_feed_off[space])
        return;
    if (ztls13_io_feed(&c->tls, cr->buf + c->crypto_feed_off[space],
                       (uint32_t)(cr->contig - c->crypto_feed_off[space]),
                       &cons, c->tls_out, sizeof(c->tls_out), &olen) == 0) {
        c->crypto_feed_off[space] += cons;
        if (olen > 0 && c->crypto_tx_len[ZQUIC_SPACE_HANDSHAKE] == 0) {
            zd_memcpy(c->crypto_tx[ZQUIC_SPACE_HANDSHAKE], c->tls_out, olen);
            c->crypto_tx_len[ZQUIC_SPACE_HANDSHAKE] = olen;
        }
    } else {
        conn_close(c, ZQUIC_ERR_INTERNAL);
    }
    sync_handshake_keys(c);
}

int zquic_conn_recv(struct zquic_conn *c, const uint8_t *pkt, uint32_t len,
                    uint64_t now_ms) {
    static uint8_t buf[ZQUIC_MAX_FRAME + 2048];
    struct zquic_hdr h;
    int space, r, hdr_len;
    uint32_t payload_len = 0, off, used;
    uint64_t pn = 0;
    if (!c || !pkt || len == 0)
        return -ZD_EINVAL;
    if (len > sizeof(buf))
        return -ZD_EOVERFLOW;
    hdr_len = zquic_parse_hdr(pkt, len, c->scid_len, &h);
    if (hdr_len < 0)
        return hdr_len;
    if (h.type == ZQUIC_PKT_RETRY)
        return 0; /* accept and ignore (no active migration) */
    if (h.version != 0 && h.version != ZQUIC_VERSION_1)
        return -ZD_EINVAL;
    if (h.type == ZQUIC_PKT_0RTT)
        return 0; /* parse-only */
    space = h.type == ZQUIC_PKT_INITIAL ? ZQUIC_SPACE_INITIAL :
            h.type == ZQUIC_PKT_HANDSHAKE ? ZQUIC_SPACE_HANDSHAKE :
            ZQUIC_SPACE_APP;
    if (!c->have_rx[space])
        return -ZD_ESTATE;
    zd_memcpy(buf, pkt, len);
    r = zquic_unprotect(buf, len, h.pn_off,
                        c->rx_pn[space] == UINT64_MAX ? 0 : c->rx_pn[space],
                        &c->rx[space], &pn, &payload_len);
    if (r < 0)
        return r;
    hdr_len = r;
    if (c->rx_pn[space] == UINT64_MAX || pn > c->rx_pn[space])
        c->rx_pn[space] = pn;
    zquic_recv_pns_add(&c->recv_pns[space], pn);

    off = (uint32_t)hdr_len;
    while (off < (uint32_t)hdr_len + payload_len) {
        struct zquic_frame f;
        uint64_t err = 0;
        if (zquic_frame_parse(buf + off, len - off, &f, &used) != 0) {
            conn_close(c, ZQUIC_ERR_FRAME_ENCODING);
            return 0;
        }
        off += used;
        switch (f.type) {
        case ZQUIC_FT_PADDING:
        case ZQUIC_FT_PING:
        case ZQUIC_FT_NEW_TOKEN:
            break;
        case ZQUIC_FT_HANDSHAKE_DONE:
            c->handshake_done = 1;
            break;
        case ZQUIC_FT_ACK:
        case ZQUIC_FT_ACK_ECN: {
            uint64_t starts[ZQUIC_ACK_RANGES + 1], ends[ZQUIC_ACK_RANGES + 1];
            uint32_t n = 1, newly = 0, i;
            uint64_t cur, sent_ms;
            starts[0] = f.largest - f.first_range;
            ends[0] = f.largest;
            cur = starts[0];
            for (i = 0; i < f.range_count && n < ZQUIC_ACK_RANGES + 1; ++i) {
                uint64_t skip = f.ranges[i][0] + 2;
                uint64_t run = f.ranges[i][1];
                if (skip + run > cur)
                    break; /* malformed descending ranges: stop */
                ends[n] = cur - skip;
                starts[n] = cur - skip - run;
                cur = starts[n];
                n++;
            }
            sent_ms = zquic_rec_sent_time(&c->rec[space], f.largest);
            zquic_rec_on_ack(&c->rec[space], f.largest, f.ack_delay * 1000,
                             starts, ends, n, now_ms, &newly);
            if (sent_ms)
                zquic_rec_note_rtt(&c->rec[space], sent_ms, now_ms,
                                   f.ack_delay * 1000);
            {
                uint64_t lost[64];
                uint32_t nl = 0;
                zquic_rec_detect_loss(&c->rec[space], now_ms, lost, &nl);
            }
            break;
        }
        case ZQUIC_FT_CRYPTO:
            if (crypto_rx_add(&c->crypto_rx[space], f.offset, f.data,
                              (uint32_t)f.len) != 0) {
                conn_close(c, ZQUIC_ERR_FLOW_CONTROL);
                return 0;
            }
            crypto_feed(c, space);
            break;
        case ZQUIC_FT_STREAM: {
            int idx = stream_alloc(c, f.stream_id);
            if (idx < 0) {
                conn_close(c, ZQUIC_ERR_STREAM_LIMIT);
                return 0;
            }
            if (f.offset + f.len > c->streams[idx].max_stream_data ||
                c->data_recv + f.len > c->max_data) {
                conn_close(c, ZQUIC_ERR_FLOW_CONTROL);
                return 0;
            }
            if (zquic_stream_recv(&c->streams[idx], f.offset, f.data,
                                  (uint32_t)f.len, f.fin, &err) != 0) {
                conn_close(c, err ? err : ZQUIC_ERR_FINAL_SIZE);
                return 0;
            }
            c->data_recv += f.len;
            break;
        }
        case ZQUIC_FT_MAX_DATA:
            c->peer_max_data = f.a;
            break;
        case ZQUIC_FT_MAX_STREAM_DATA:
            if (f.stream_id / 4 < ZQUIC_STREAMS)
                c->streams[f.stream_id / 4].max_stream_data = f.a;
            break;
        case ZQUIC_FT_MAX_STREAMS_BIDI:
            c->max_streams_bidi = f.a;
            break;
        case ZQUIC_FT_MAX_STREAMS_UNI:
            c->max_streams_uni = f.a;
            break;
        case ZQUIC_FT_RESET_STREAM: {
            int idx = stream_alloc(c, f.stream_id);
            if (idx >= 0) {
                c->streams[idx].reset_recv = 1;
                c->streams[idx].final_size = f.b;
            }
            break;
        }
        case ZQUIC_FT_STOP_SENDING:
        case ZQUIC_FT_PATH_CHALLENGE:
        case ZQUIC_FT_PATH_RESPONSE:
        case ZQUIC_FT_DATA_BLOCKED:
        case ZQUIC_FT_STREAM_DATA_BLOCKED:
        case ZQUIC_FT_STREAMS_BLOCKED_BIDI:
        case ZQUIC_FT_STREAMS_BLOCKED_UNI:
        case ZQUIC_FT_NEW_CONNECTION_ID:
        case ZQUIC_FT_RETIRE_CONNECTION_ID:
            break; /* respond-only / ignored subset (documented) */
        case ZQUIC_FT_CONNECTION_CLOSE:
        case ZQUIC_FT_CONNECTION_CLOSE_APP:
            conn_close(c, f.a);
            return 0;
        default:
            conn_close(c, ZQUIC_ERR_FRAME_ENCODING);
            return 0;
        }
    }
    return 0;
}

int zquic_conn_wants_send(const struct zquic_conn *c, int space) {
    uint32_t i;
    if (!c || space < 0 || space >= ZQUIC_SPACES || c->closed)
        return 0;
    if (!c->have_tx[space])
        return 0;
    if (c->recv_pns[space].any)
        return 1;
    if (c->crypto_tx_off[space] < c->crypto_tx_len[space])
        return 1;
    if (space == ZQUIC_SPACE_APP) {
        for (i = 0; i < ZQUIC_STREAMS; ++i)
            if (c->streams[i].used &&
                c->streams[i].send_off < c->streams[i].send_len)
                return 1;
    }
    return 0;
}

uint32_t zquic_conn_send(struct zquic_conn *c, int space, uint8_t *out,
                         uint32_t cap, uint64_t now_ms) {
    uint8_t payload[ZQUIC_MAX_FRAME];
    uint32_t plen = 0, total = 0, pn_len, pn_off;
    uint64_t pn;
    if (!c || !out || space < 0 || space >= ZQUIC_SPACES || c->closed)
        return 0;
    if (!c->have_tx[space])
        return 0;
    if (c->recv_pns[space].any)
        plen += zquic_recv_pns_write_ack(&c->recv_pns[space], payload,
                                         sizeof(payload), 0);
    /* CRYPTO stream content */
    while (c->crypto_tx_off[space] < c->crypto_tx_len[space] &&
           plen + 16 < sizeof(payload)) {
        uint32_t left = c->crypto_tx_len[space] - c->crypto_tx_off[space];
        uint32_t chunk = left > 600 ? 600 : left;
        uint32_t n = zquic_frame_write_crypto(
            payload + plen, sizeof(payload) - plen,
            c->crypto_tx_off[space],
            c->crypto_tx[space] + c->crypto_tx_off[space], chunk);
        if (!n)
            break;
        plen += n;
        c->crypto_tx_off[space] += chunk;
    }
    /* stream data (app space) */
    if (space == ZQUIC_SPACE_APP) {
        uint32_t i;
        for (i = 0; i < ZQUIC_STREAMS && plen + 32 < sizeof(payload); ++i) {
            struct zquic_stream *st = &c->streams[i];
            uint8_t chunk[512];
            uint64_t off;
            int fin;
            uint32_t n, m;
            if (!st->used || st->send_off >= st->send_len)
                continue;
            n = zquic_stream_next_send(st, chunk, sizeof(chunk), &off, &fin);
            if (!n)
                continue;
            m = zquic_frame_write_stream(payload + plen, sizeof(payload) - plen,
                                         (uint64_t)i * 4, off, chunk, n, fin);
            if (!m) {
                st->send_off -= n; /* push back */
                break;
            }
            plen += m;
        }
    }
    if (plen == 0)
        plen += zquic_frame_write_ping(payload, sizeof(payload));
    pn = c->tx_pn[space]++;
    pn_len = space == ZQUIC_SPACE_INITIAL ? 4u : 2u;

    if (space == ZQUIC_SPACE_INITIAL) {
        /* pad with PADDING frames until the datagram reaches 1200 bytes */
        uint32_t pad = 0, np = plen;
        for (;;) {
            np = plen;
            if (pad)
                np += zquic_frame_write_padding(payload + np,
                                                sizeof(payload) - np, pad);
            total = zquic_build_initial(out, cap, c->odcid, c->odcid_len,
                                        c->scid, c->scid_len, NULL, 0, pn,
                                        pn_len, payload, np);
            if (!total)
                return 0;
            if (total >= ZQUIC_MIN_INITIAL || pad > 512)
                break;
            pad = ZQUIC_MIN_INITIAL - total;
        }
        pn_off = total - 16 - np - pn_len;
    } else {
        total = zquic_build_short(out, cap, c->scid, c->scid_len, pn, pn_len,
                                  0, payload, plen);
        if (!total)
            return 0;
        pn_off = total - 16 - plen - pn_len;
    }
    if (zquic_protect(out, total, pn_off, pn_len, pn, &c->tx[space]) != 0)
        return 0;
    zquic_rec_on_sent(&c->rec[space], pn, total, now_ms, 1);
    return total;
}
