/* Certificate Transparency SCT parsing and ECDSA P-256 verification.  See zct.h. */

#include <zeroos/desktop/zct.h>
#include <zeroos/desktop/zsha.h>
#include <zeroos/desktop/zecdsa.h>

/* 1.3.6.1.4.1.11129.2.4.2 (embedded SCT list), DER encoded with its tag */
static const uint8_t SCT_OID[12] = {0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0xd6, 0x79, 0x02, 0x04, 0x02};

static uint32_t be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint64_t be64(const uint8_t *p) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < 8; ++i)
        v = (v << 8) | p[i];
    return v;
}

/* Reads one DER TLV header at p[0..n). Returns header length, or 0 on error.
 * *len receives the content length. */
static uint32_t der_header(const uint8_t *p, uint32_t n, uint32_t *len) {
    uint32_t nb, i, v = 0;
    if (n < 2)
        return 0;
    if (p[1] < 0x80) {
        *len = p[1];
        return 2;
    }
    nb = p[1] & 0x7f;
    if (nb == 0 || nb > 3 || n < 2 + nb)
        return 0;
    for (i = 0; i < nb; ++i)
        v = (v << 8) | p[2 + i];
    if (v < 0x80 || (v >> (8 * (nb - 1))) == 0)
        return 0; /* non-minimal length: DER forbids it */
    *len = v;
    return 2 + nb;
}

int zct_find_sct_list(const uint8_t *cert, uint32_t len, const uint8_t **list, uint32_t *list_len) {
    uint32_t i, hl, cl, inner_hl, inner_len;
    if (!cert || !list || !list_len)
        return -ZD_EINVAL;
    for (i = 0; i + sizeof(SCT_OID) <= len; ++i) {
        const uint8_t *p;
        uint32_t rest;
        if (zd_memcmp(cert + i, SCT_OID, sizeof(SCT_OID)) != 0)
            continue;
        /* extnID, [critical BOOLEAN], extnValue OCTET STRING { OCTET STRING { list } } */
        p = cert + i + sizeof(SCT_OID);
        rest = len - (uint32_t)(p - cert);
        if (rest >= 3 && p[0] == 0x01 && p[1] == 0x01) {
            p += 3;
            rest -= 3;
        }
        hl = der_header(p, rest, &cl);
        if (hl == 0 || p[0] != 0x04 || cl > rest - hl)
            return -ZD_EINVAL;
        p += hl;
        rest = cl;
        inner_hl = der_header(p, rest, &inner_len);
        if (inner_hl == 0 || p[0] != 0x04 || inner_len > rest - inner_hl)
            return -ZD_EINVAL;
        *list = p + inner_hl;
        *list_len = inner_len;
        return 0;
    }
    return -ZD_ENOENT;
}

int zct_parse_list(const uint8_t *list, uint32_t len, struct zct_sct *out, uint32_t max) {
    uint32_t total, off = 0, count = 0;
    if (!list || !out || len < 2)
        return -ZD_EINVAL;
    total = be16(list);
    if (total != len - 2)
        return -ZD_EINVAL;
    off = 2;
    while (off < len) {
        uint32_t sl, p = 0, el, ds_len;
        const uint8_t *s;
        struct zct_sct *o;
        if (len - off < 2)
            return -ZD_EINVAL;
        sl = be16(list + off);
        off += 2;
        if (sl == 0 || sl > len - off)
            return -ZD_EINVAL;
        s = list + off;
        off += sl;
        /* SCT: version, log_id, timestamp, extensions, digitally-signed */
        if (sl < 1 + 32 + 8 + 2)
            return -ZD_EINVAL;
        if (count >= max)
            return -ZD_EOVERFLOW;
        o = &out[count];
        o->version = s[0];
        if (o->version != 0)
            return -ZD_EINVAL;
        zd_memcpy(o->log_id, s + 1, 32);
        o->timestamp_ms = be64(s + 33);
        el = be16(s + 41);
        p = 43;
        if (el > sl - p - 4)
            return -ZD_EINVAL;
        o->ext = s + p;
        o->ext_len = el;
        p += el;
        if (sl - p < 4)
            return -ZD_EINVAL;
        o->hash_alg = s[p];
        o->sig_alg = s[p + 1];
        ds_len = be16(s + p + 2);
        p += 4;
        if (ds_len == 0 || ds_len != sl - p)
            return -ZD_EINVAL;
        o->sig = s + p;
        o->sig_len = ds_len;
        ++count;
    }
    return (int)count;
}

/* Common tail: digest the RFC 6962 signed data, verify the log signature. */
static int verify_signed(const struct zct_sct *s, const uint8_t log_id[32], const uint8_t x[32],
                         const uint8_t y[32], struct zsha256 *h, uint64_t now_ms) {
    uint8_t digest[32];
    int r;
    if (zd_memcmp(s->log_id, log_id, 32) != 0)
        return -ZD_EPERM;
    if (s->timestamp_ms > now_ms)
        return -ZD_EPERM; /* SCT from the future */
    if (s->hash_alg != 4 || s->sig_alg != 3)
        return -ZD_EINVAL; /* only SHA-256 / ECDSA */
    zsha256_final(h, digest);
    r = zecdsa_p256_verify_der(x, y, digest, s->sig, s->sig_len);
    return r == 0 ? 0 : (r == -ZD_EINVAL ? -ZD_EINVAL : -ZD_EPERM);
}

/* digitally-signed input common prefix: version, signature_type, timestamp */
static void signed_prefix(struct zsha256 *h, const struct zct_sct *s, uint8_t entry_type_hi, uint8_t entry_type_lo) {
    uint8_t pre[10];
    uint32_t i;
    pre[0] = 0; /* sct_version v1 */
    pre[1] = 0; /* signature_type certificate_timestamp */
    for (i = 0; i < 8; ++i)
        pre[2 + i] = (uint8_t)(s->timestamp_ms >> (8 * (7 - i)));
    zsha256_init(h);
    zsha256_update(h, pre, 10);
    {
        uint8_t et[2] = {entry_type_hi, entry_type_lo};
        zsha256_update(h, et, 2);
    }
}

int zct_verify_x509(const struct zct_sct *s, const uint8_t log_id[ZCT_LOG_ID_LEN], const uint8_t x[32],
                    const uint8_t y[32], const uint8_t *cert, uint32_t cert_len, uint64_t now_ms) {
    struct zsha256 h;
    uint8_t lenb[3], el[2];
    if (!s || !log_id || !x || !y || !cert)
        return -ZD_EINVAL;
    if (cert_len == 0 || cert_len > 0xffffff)
        return -ZD_EINVAL;
    signed_prefix(&h, s, 0, ZCT_ENTRY_X509);
    lenb[0] = (uint8_t)(cert_len >> 16);
    lenb[1] = (uint8_t)(cert_len >> 8);
    lenb[2] = (uint8_t)cert_len;
    zsha256_update(&h, lenb, 3);
    zsha256_update(&h, cert, cert_len);
    el[0] = (uint8_t)(s->ext_len >> 8);
    el[1] = (uint8_t)s->ext_len;
    zsha256_update(&h, el, 2);
    zsha256_update(&h, s->ext, s->ext_len);
    return verify_signed(s, log_id, x, y, &h, now_ms);
}

int zct_verify_precert(const struct zct_sct *s, const uint8_t log_id[ZCT_LOG_ID_LEN], const uint8_t x[32],
                       const uint8_t y[32], const uint8_t issuer_hash[32], const uint8_t *tbs,
                       uint32_t tbs_len, uint64_t now_ms) {
    struct zsha256 h;
    uint8_t lenb[3], el[2];
    if (!s || !log_id || !x || !y || !issuer_hash || !tbs)
        return -ZD_EINVAL;
    if (tbs_len == 0 || tbs_len > 0xffffff)
        return -ZD_EINVAL;
    signed_prefix(&h, s, 0, ZCT_ENTRY_PRECERT);
    zsha256_update(&h, issuer_hash, 32);
    lenb[0] = (uint8_t)(tbs_len >> 16);
    lenb[1] = (uint8_t)(tbs_len >> 8);
    lenb[2] = (uint8_t)tbs_len;
    zsha256_update(&h, lenb, 3);
    zsha256_update(&h, tbs, tbs_len);
    el[0] = (uint8_t)(s->ext_len >> 8);
    el[1] = (uint8_t)s->ext_len;
    zsha256_update(&h, el, 2);
    zsha256_update(&h, s->ext, s->ext_len);
    return verify_signed(s, log_id, x, y, &h, now_ms);
}
