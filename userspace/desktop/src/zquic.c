#include <zeroos/desktop/zquic.h>

/* RFC 9001 section 5.2: initial salt for QUIC version 1. */
static const uint8_t INITIAL_SALT_V1[20] = {
    0x38, 0x76, 0x2c, 0xf7, 0xf5, 0x59, 0x34, 0xb3, 0x4d, 0x17,
    0x9a, 0xe6, 0xa4, 0xc8, 0x0c, 0xad, 0xcc, 0xbb, 0x7f, 0x0a,
};

static void wipe(void *p, size_t n) {
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--)
        *v++ = 0;
}

static void put_be(uint8_t *p, uint64_t v, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        p[i] = (uint8_t)(v >> (8 * (n - 1 - i)));
}

static uint64_t get_be(const uint8_t *p, uint32_t n) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < n; ++i)
        v = (v << 8) | p[i];
    return v;
}

/* HKDF-Expand-Label(secret, label, "", L) with the "tls13 " prefix
 * (RFC 8446 section 7.1, used by QUIC in RFC 9001 section 5.1). */
static int expand_label(uint8_t *out, size_t out_len, const uint8_t secret[32], const char *label) {
    static const char PREFIX[] = "tls13 ";
    uint8_t info[2 + 1 + 6 + 16 + 1];
    size_t ll = zd_str_length(label);
    size_t n = 0, i;
    if (ll == 0 || ll > 16 || out_len > 255)
        return -ZD_EINVAL;
    info[n++] = (uint8_t)(out_len >> 8);
    info[n++] = (uint8_t)out_len;
    info[n++] = (uint8_t)(6 + ll);
    for (i = 0; i < 6; ++i)
        info[n++] = (uint8_t)PREFIX[i];
    for (i = 0; i < ll; ++i)
        info[n++] = (uint8_t)label[i];
    info[n++] = 0; /* zero-length context */
    return zhkdf_expand(secret, info, n, out, out_len);
}

static int derive_keys(struct zquic_keys *k, const uint8_t secret[32]) {
    uint8_t key[16], hp[16];
    int r = 0;
    if (expand_label(key, 16, secret, "quic key") != 0 ||
        expand_label(k->iv, 12, secret, "quic iv") != 0 ||
        expand_label(hp, 16, secret, "quic hp") != 0)
        r = -ZD_EINVAL;
    else if (zaes_set_key(&k->aead, key, 16) != 0 || zaes_set_key(&k->hp, hp, 16) != 0)
        r = -ZD_EINVAL;
    wipe(key, sizeof(key));
    wipe(hp, sizeof(hp));
    return r;
}

int zquic_varint_size(uint64_t v) {
    if (v < 64)
        return 1;
    if (v < 16384)
        return 2;
    if (v < (1u << 30))
        return 4;
    if (v <= ZQUIC_VARINT_MAX)
        return 8;
    return -ZD_EINVAL;
}

int zquic_varint_put(uint8_t *out, size_t cap, uint64_t v) {
    int s = zquic_varint_size(v);
    uint8_t prefix;
    if (!out && cap)
        return -ZD_EINVAL;
    if (s < 0)
        return s;
    if (cap < (size_t)s)
        return -ZD_EOVERFLOW;
    switch (s) {
    case 1: prefix = 0x00; break;
    case 2: prefix = 0x40; break;
    case 4: prefix = 0x80; break;
    default: prefix = 0xc0; break;
    }
    put_be(out, v, (uint32_t)s);
    out[0] |= prefix;
    return s;
}

int zquic_varint_get(const uint8_t *in, size_t len, uint64_t *v) {
    uint32_t need;
    if (!in || !v || len == 0)
        return 0;
    need = 1u << (in[0] >> 6);
    if (len < need)
        return 0;
    *v = get_be(in, need) & (((uint64_t)1 << (8 * need - 2)) - 1);
    return (int)need;
}

int zquic_initial_secret(uint8_t out[32], const uint8_t *dcid, size_t dcid_len, int client) {
    uint8_t prk[ZSHA256_DIGEST];
    int r;
    if (!out || !dcid || dcid_len == 0 || dcid_len > ZQUIC_CID_MAX)
        return -ZD_EINVAL;
    zhkdf_extract(INITIAL_SALT_V1, sizeof(INITIAL_SALT_V1), dcid, dcid_len, prk);
    r = expand_label(out, 32, prk, client ? "client in" : "server in");
    wipe(prk, sizeof(prk));
    return r;
}

int zquic_keys_from_secret(struct zquic_keys *k, const uint8_t secret[32]) {
    if (!k || !secret)
        return -ZD_EINVAL;
    return derive_keys(k, secret);
}

static void make_nonce(uint8_t nonce[12], const uint8_t iv[12], uint64_t pn) {
    uint32_t i;
    for (i = 0; i < 12; ++i)
        nonce[i] = iv[i];
    for (i = 0; i < 8; ++i)
        nonce[11 - i] ^= (uint8_t)(pn >> (8 * i));
}

int zquic_protect(const struct zquic_keys *k, const uint8_t *hdr, size_t hdr_len,
                  uint64_t pn, uint32_t pn_len, const uint8_t *pt, size_t pt_len,
                  uint8_t *out, size_t cap) {
    uint8_t nonce[12], mask[ZAES_BLOCK], *ct, *tag;
    size_t total, aad_len;
    uint32_t i;
    if (!k || !hdr || hdr_len == 0 || (!pt && pt_len) || !out)
        return -ZD_EINVAL;
    if (pn_len < 1 || pn_len > 4)
        return -ZD_EINVAL;
    if (pt_len + pn_len < 4)
        return -ZD_EINVAL; /* header-protection sample needs 4 + 16 bytes */
    total = hdr_len + pn_len + pt_len + ZQUIC_TAG_LEN;
    if (total > cap)
        return -ZD_EOVERFLOW;

    zd_memcpy(out, hdr, hdr_len);
    out[0] = (uint8_t)((out[0] & 0xfc) | (pn_len - 1));
    put_be(out + hdr_len, pn, pn_len);
    aad_len = hdr_len + pn_len;
    ct = out + aad_len;
    tag = ct + pt_len;
    make_nonce(nonce, k->iv, pn);
    if (zgcm_seal(&k->aead, nonce, 12, out, aad_len, pt, pt_len, ct, tag) != 0)
        return -ZD_EINVAL;

    /* header protection (RFC 9001 5.4.1): sample starts 4 bytes after the
     * packet number field start, whatever its actual length */
    zaes_encrypt_block(&k->hp, out + hdr_len + 4, mask);
    out[0] ^= (uint8_t)(mask[0] & ((out[0] & 0x80) ? 0x0f : 0x1f));
    for (i = 0; i < pn_len; ++i)
        out[hdr_len + i] ^= mask[1 + i];
    wipe(nonce, sizeof(nonce));
    return (int)total;
}

int zquic_parse_long(const uint8_t *pkt, size_t len, uint8_t *type, size_t *pn_off,
                     size_t *pkt_len) {
    size_t p = 5, cid_len;
    uint64_t v, plen;
    int n;
    if (!pkt || !type || !pn_off || !pkt_len)
        return -ZD_EINVAL;
    if (len < 1)
        return 0;
    if ((pkt[0] & 0x80) == 0 || (pkt[0] & 0x40) == 0)
        return -ZD_EINVAL; /* long form and fixed bit must both be set */
    *type = (uint8_t)((pkt[0] >> 4) & 0x03);
    if (*type == 3)
        return -ZD_EINVAL; /* Retry: not supported in this slice */
    if (len < 6)
        return 0;
    if (get_be(pkt + 1, 4) != ZQUIC_VERSION_1)
        return -ZD_EINVAL;
    cid_len = pkt[5];
    if (cid_len > ZQUIC_CID_MAX)
        return -ZD_EINVAL;
    p = 6 + cid_len;
    if (len < p + 1)
        return 0;
    cid_len = pkt[p];
    if (cid_len > ZQUIC_CID_MAX)
        return -ZD_EINVAL;
    p += 1 + cid_len;
    if (len < p)
        return 0;
    if (*type == 0) { /* Initial carries a token */
        n = zquic_varint_get(pkt + p, len - p, &v);
        if (n == 0)
            return 0;
        p += (size_t)n;
        if (v > len - p)
            return 0;
        p += (size_t)v;
    }
    n = zquic_varint_get(pkt + p, len - p, &plen);
    if (n == 0)
        return 0;
    p += (size_t)n;
    if (plen < 1 + ZQUIC_TAG_LEN)
        return -ZD_EINVAL;
    if (plen > len - p)
        return 0;
    *pn_off = p;
    *pkt_len = p + (size_t)plen;
    return 1;
}

/* RFC 9000 appendix A.3: reconstruct the full packet number from its
 * truncated encoding, given the expected next packet number. */
static uint64_t decode_pn(uint64_t expected, uint64_t truncated, uint32_t nbits) {
    uint64_t win = (uint64_t)1 << nbits;
    uint64_t hwin = win >> 1;
    uint64_t mask = win - 1;
    uint64_t cand = (expected & ~mask) | truncated;
    if (cand + hwin <= expected && cand < ((uint64_t)1 << 62) - win)
        return cand + win;
    if (cand > expected + hwin && cand >= win)
        return cand - win;
    return cand;
}

int zquic_unprotect(const struct zquic_keys *k, uint8_t *pkt, size_t pkt_len, size_t pn_off,
                    uint64_t expected_pn, uint64_t *pn, uint8_t *pt, size_t cap,
                    size_t *pt_len) {
    uint8_t mask[ZAES_BLOCK], nonce[12];
    uint8_t first;
    uint32_t pn_len, i;
    uint64_t trunc = 0, full;
    size_t aad_len, ct_len;
    if (!k || !pkt || !pn || !pt_len || (!pt && cap))
        return -ZD_EINVAL;
    if (pn_off == 0 || pn_off + 4 + ZQUIC_TAG_LEN > pkt_len)
        return -ZD_EINVAL; /* sample must fit (RFC 9001 5.4.2) */

    zaes_encrypt_block(&k->hp, pkt + pn_off + 4, mask);
    first = (uint8_t)(pkt[0] ^ (mask[0] & ((pkt[0] & 0x80) ? 0x0f : 0x1f)));
    pn_len = (uint32_t)(first & 0x03) + 1;
    if (pn_off + pn_len + ZQUIC_TAG_LEN > pkt_len)
        return -ZD_EINVAL;
    for (i = 0; i < pn_len; ++i) {
        uint8_t b = (uint8_t)(pkt[pn_off + i] ^ mask[1 + i]);
        trunc = (trunc << 8) | b;
        pkt[pn_off + i] = b;
    }
    pkt[0] = first;
    full = decode_pn(expected_pn, trunc, 8 * pn_len);

    aad_len = pn_off + pn_len;
    ct_len = pkt_len - aad_len - ZQUIC_TAG_LEN;
    if (ct_len > cap)
        return -ZD_EOVERFLOW;
    make_nonce(nonce, k->iv, full);
    if (zgcm_open(&k->aead, nonce, 12, pkt, aad_len, pkt + aad_len, ct_len,
                  pkt + aad_len + ct_len, pt) != 0) {
        wipe(nonce, sizeof(nonce));
        return -ZD_EPERM;
    }
    wipe(nonce, sizeof(nonce));
    *pn = full;
    *pt_len = ct_len;
    return 0;
}
