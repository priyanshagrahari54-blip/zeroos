/* OCSP basic response parsing, signature check, and status lookup.  See zocsp.h. */

#include <zeroos/desktop/zocsp.h>
#include <zeroos/desktop/zsha.h>
#include <zeroos/desktop/zecdsa.h>

static const uint8_t OID_BASIC[9] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x30, 0x01, 0x01};
static const uint8_t OID_SHA256[9] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
static const uint8_t OID_ECDSA_SHA256[8] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
static const uint8_t OID_RSA_SHA256[9] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b};

/* Reads one TLV from *p (advancing it) with the given tag.  Enforces minimal
 * DER lengths.  When non-NULL, whole/whole_len receive the entire element. */
static int rd_any(const uint8_t **p, uint32_t *n, uint8_t *tag_out, const uint8_t **val, uint32_t *vlen,
                  const uint8_t **whole, uint32_t *whole_len) {
    const uint8_t *q = *p;
    uint32_t hl, len = 0, i, nb;
    if (*n < 2)
        return -ZD_EINVAL;
    if (q[1] < 0x80) {
        len = q[1];
        hl = 2;
    } else {
        nb = q[1] & 0x7f;
        if (nb == 0 || nb > 3 || *n < 2 + nb)
            return -ZD_EINVAL;
        for (i = 0; i < nb; ++i)
            len = (len << 8) | q[2 + i];
        if (len < 0x80 || (len >> (8 * (nb - 1))) == 0)
            return -ZD_EINVAL;
        hl = 2 + nb;
    }
    if (len > *n - hl)
        return -ZD_EINVAL;
    if (tag_out)
        *tag_out = q[0];
    if (val)
        *val = q + hl;
    if (vlen)
        *vlen = len;
    if (whole)
        *whole = q;
    if (whole_len)
        *whole_len = hl + len;
    *p = q + hl + len;
    *n -= hl + len;
    return 0;
}

static int rd(const uint8_t **p, uint32_t *n, uint8_t tag, const uint8_t **val, uint32_t *vlen) {
    uint8_t t = 0;
    int r = rd_any(p, n, &t, val, vlen, NULL, NULL);
    if (r != 0)
        return r;
    return t == tag ? 0 : -ZD_EINVAL;
}

static int oid_is(const uint8_t *v, uint32_t vl, const uint8_t *want, uint32_t wl) {
    return vl == wl && zd_memcmp(v, want, wl) == 0;
}

/* GeneralizedTime "YYYYMMDDHHMMSSZ" to Unix seconds (proleptic Gregorian). */
static int gentime_unix(const uint8_t *v, uint32_t vl, uint64_t *out) {
    uint32_t i, y, mo, d, h, mi, s;
    int64_t days, yy;
    if (vl != 15 || v[14] != 'Z')
        return -ZD_EINVAL;
    for (i = 0; i < 14; ++i)
        if (v[i] < '0' || v[i] > '9')
            return -ZD_EINVAL;
    y = (v[0] - '0') * 1000u + (v[1] - '0') * 100u + (v[2] - '0') * 10u + (v[3] - '0');
    mo = (v[4] - '0') * 10u + (v[5] - '0');
    d = (v[6] - '0') * 10u + (v[7] - '0');
    h = (v[8] - '0') * 10u + (v[9] - '0');
    mi = (v[10] - '0') * 10u + (v[11] - '0');
    s = (v[12] - '0') * 10u + (v[13] - '0');
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60)
        return -ZD_EINVAL;
    /* days from civil (Howard Hinnant's algorithm) */
    yy = (int64_t)y - (mo <= 2);
    {
        int64_t era = (yy >= 0 ? yy : yy - 399) / 400;
        int64_t yoe = yy - era * 400;
        int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        days = era * 146097 + doe - 719468;
    }
    *out = (uint64_t)days * 86400u + h * 3600u + mi * 60u + s;
    return 0;
}

static int parse_serial(const uint8_t *v, uint32_t vl, uint8_t *dst, uint8_t *dst_len) {
    if (vl == 0)
        return -ZD_EINVAL;
    if (v[0] & 0x80)
        return -ZD_EINVAL; /* negative serials are not valid */
    if (vl > 1 && v[0] == 0) {
        if (!(v[1] & 0x80))
            return -ZD_EINVAL; /* non-minimal INTEGER */
        v++;
        vl--;
    }
    if (vl > ZOCSP_MAX_SERIAL)
        return -ZD_EOVERFLOW;
    zd_memcpy(dst, v, vl);
    *dst_len = (uint8_t)vl;
    return 0;
}

static int parse_single(const uint8_t *v, uint32_t vl, struct zocsp_single *s) {
    const uint8_t *p = v, *x;
    uint32_t n = vl, xl;
    uint8_t tag;
    int r;
    /* CertID */
    r = rd(&p, &n, 0x30, &x, &xl);
    if (r) return r;
    {
        const uint8_t *q = x;
        uint32_t m = xl, al;
        const uint8_t *alg;
        if ((r = rd(&q, &m, 0x30, &alg, &al)) != 0) return r;
        {
            const uint8_t *o; uint32_t ol;
            const uint8_t *a2 = alg; uint32_t a2n = al;
            if ((r = rd(&a2, &a2n, 0x06, &o, &ol)) != 0) return r;
            if (!oid_is(o, ol, OID_SHA256, sizeof(OID_SHA256)))
                return -ZD_EINVAL; /* only SHA-256 CertIDs */
        }
        {
            const uint8_t *h; uint32_t hl;
            if ((r = rd(&q, &m, 0x04, &h, &hl)) != 0) return r;
            if (hl != 32) return -ZD_EINVAL;
            zd_memcpy(s->issuer_name_hash, h, 32);
            if ((r = rd(&q, &m, 0x04, &h, &hl)) != 0) return r;
            if (hl != 32) return -ZD_EINVAL;
            zd_memcpy(s->issuer_key_hash, h, 32);
        }
        {
            const uint8_t *sv; uint32_t sl;
            if ((r = rd(&q, &m, 0x02, &sv, &sl)) != 0) return r;
            if ((r = parse_serial(sv, sl, s->serial, &s->serial_len)) != 0) return r;
        }
        if (m != 0) return -ZD_EINVAL;
    }
    /* certStatus */
    {
        uint32_t tl;
        const uint8_t *cv;
        if ((r = rd_any(&p, &n, &tag, &cv, &tl, NULL, NULL)) != 0) return r;
        if (tag == 0x80 && tl == 0) s->status = ZOCSP_GOOD;
        else if (tag == 0x82 && tl == 0) s->status = ZOCSP_UNKNOWN;
        else if (tag == 0xa1) {
            /* RevokedInfo: revocationTime GeneralizedTime, optional reason ignored */
            const uint8_t *t; uint32_t tll = tl;
            uint64_t ignore;
            if ((r = rd(&cv, &tll, 0x18, &t, &tl)) != 0) return r;
            if ((r = gentime_unix(t, tl, &ignore)) != 0) return r;
            s->status = ZOCSP_REVOKED;
        } else return -ZD_EINVAL;
    }
    /* thisUpdate, optional nextUpdate */
    {
        const uint8_t *t; uint32_t tl;
        if ((r = rd(&p, &n, 0x18, &t, &tl)) != 0) return r;
        if ((r = gentime_unix(t, tl, &s->this_update)) != 0) return r;
        s->next_update = 0;
        if (n > 0 && p[0] == 0xa0) {
            const uint8_t *w; uint32_t wl;
            if ((r = rd(&p, &n, 0xa0, &w, &wl)) != 0) return r;
            if ((r = rd(&w, &wl, 0x18, &t, &tl)) != 0) return r;
            if ((r = gentime_unix(t, tl, &s->next_update)) != 0) return r;
            if (wl != 0) return -ZD_EINVAL;
        }
    }
    return 0; /* singleExtensions ignored */
}

int zocsp_parse(struct zocsp_resp *out, const uint8_t *der, uint32_t len) {
    const uint8_t *p = der, *v, *w;
    uint32_t n = len, vl, wl;
    int r;
    if (!out || !der)
        return -ZD_EINVAL;
    zd_memset(out, 0, sizeof(*out));
    if ((r = rd(&p, &n, 0x30, &v, &vl)) != 0) return r;
    if (n != 0) return -ZD_EINVAL;
    p = v; n = vl;
    if ((r = rd(&p, &n, 0x0a, &v, &vl)) != 0) return r;
    if (vl != 1) return -ZD_EINVAL;
    out->response_status = v[0];
    if (out->response_status != 0) {
        /* error statuses carry no responseBytes */
        return n == 0 ? 0 : -ZD_EINVAL;
    }
    /* responseBytes [0] EXPLICIT SEQUENCE { responseType, response OCTET STRING } */
    if ((r = rd(&p, &n, 0xa0, &v, &vl)) != 0) return r;
    if (n != 0) return -ZD_EINVAL;
    p = v; n = vl;
    if ((r = rd(&p, &n, 0x30, &v, &vl)) != 0) return r;
    {
        const uint8_t *q = v; uint32_t m = vl;
        const uint8_t *oidv; uint32_t oidl;
        if ((r = rd(&q, &m, 0x06, &oidv, &oidl)) != 0) return r;
        if (!oid_is(oidv, oidl, OID_BASIC, sizeof(OID_BASIC))) return -ZD_EINVAL;
        if ((r = rd(&q, &m, 0x04, &w, &wl)) != 0) return r;
        if (m != 0) return -ZD_EINVAL;
    }
    /* BasicOCSPResponse ::= SEQUENCE { tbsResponseData, signatureAlgorithm, signature, certs [0] } */
    {
        const uint8_t *basic = w;
        uint32_t basic_len = wl;
        if ((r = rd(&basic, &basic_len, 0x30, &w, &wl)) != 0) return r;
        if (basic_len != 0) return -ZD_EINVAL; /* nothing after BasicOCSPResponse */
    }
    p = w; n = wl;
    {
        const uint8_t *tbs_w; uint32_t tbs_wl;
        uint8_t t = 0;
        if ((r = rd_any(&p, &n, &t, &v, &vl, &tbs_w, &tbs_wl)) != 0) return r;
        if (t != 0x30) return -ZD_EINVAL;
        out->tbs = tbs_w;
        out->tbs_len = tbs_wl;
        /* the signed bytes are the TLV itself; the body is parsed here */
        {
            const uint8_t *q = v; uint32_t m = vl;
            if (m && q[0] == 0xa0) { /* version [0] EXPLICIT INTEGER */
                const uint8_t *x; uint32_t xl;
                if ((r = rd(&q, &m, 0xa0, &x, &xl)) != 0) return r;
            }
            /* responderID: byName [1] or byKey [2] */
            {
                const uint8_t *x; uint32_t xl;
                if (m == 0) return -ZD_EINVAL;
                if (q[0] == 0xa1) { if ((r = rd(&q, &m, 0xa1, &x, &xl)) != 0) return r; }
                else if (q[0] == 0xa2) { if ((r = rd(&q, &m, 0xa2, &x, &xl)) != 0) return r; }
                else return -ZD_EINVAL;
            }
            {
                const uint8_t *t; uint32_t tl; uint64_t ignore;
                if ((r = rd(&q, &m, 0x18, &t, &tl)) != 0) return r;
                if ((r = gentime_unix(t, tl, &ignore)) != 0) return r;
            }
            {
                const uint8_t *s;
                const uint8_t *list; uint32_t listl;
                if ((r = rd(&q, &m, 0x30, &list, &listl)) != 0) return r;
                s = list;
                while (listl > 0) {
                    const uint8_t *one; uint32_t onel;
                    struct zocsp_single *dst;
                    if (out->n_single >= ZOCSP_MAX_SINGLE) return -ZD_EOVERFLOW;
                    if ((r = rd_any(&s, &listl, &t, &one, &onel, NULL, NULL)) != 0) return r;
                    if (t != 0x30) return -ZD_EINVAL;
                    dst = &out->single[out->n_single];
                    if ((r = parse_single(one, onel, dst)) != 0) return r;
                    out->n_single++;
                }
                /* responseExtensions [1] are ignored; anything else is malformed */
                if (m != 0 && q[0] != 0xa1) return -ZD_EINVAL;
            }
        }
        /* signatureAlgorithm */
        {
            const uint8_t *alg; uint32_t al;
            const uint8_t *o; uint32_t ol;
            if ((r = rd(&p, &n, 0x30, &alg, &al)) != 0) return r;
            if ((r = rd(&alg, &al, 0x06, &o, &ol)) != 0) return r;
            if (oid_is(o, ol, OID_ECDSA_SHA256, sizeof(OID_ECDSA_SHA256))) out->sig_alg = 2;
            else if (oid_is(o, ol, OID_RSA_SHA256, sizeof(OID_RSA_SHA256))) out->sig_alg = 1;
            else return -ZD_EINVAL;
        }
        /* signature BIT STRING with no unused bits */
        {
            const uint8_t *b; uint32_t bl;
            if ((r = rd(&p, &n, 0x03, &b, &bl)) != 0) return r;
            if (bl < 2 || b[0] != 0) return -ZD_EINVAL;
            out->sig = b + 1;
            out->sig_len = bl - 1;
        }
        /* optional certs [0]: ignored, the signer is pinned by the caller */
        if (n != 0 && p[0] == 0xa0) {
            if ((r = rd(&p, &n, 0xa0, &v, &vl)) != 0) return r;
        }
        if (n != 0) return -ZD_EINVAL;
    }
    return 0;
}

static void digest_tbs(const struct zocsp_resp *r, uint8_t digest[32]) {
    struct zsha256 h;
    zsha256_init(&h);
    zsha256_update(&h, r->tbs, r->tbs_len);
    zsha256_final(&h, digest);
}

int zocsp_verify_rsa(struct zocsp_resp *r, const struct zrsa_pub *issuer) {
    uint8_t digest[32];
    if (!r || !issuer)
        return -ZD_EINVAL;
    if (r->response_status != 0 || r->tbs == NULL)
        return -ZD_EINVAL;
    if (r->sig_alg != 1)
        return -ZD_EINVAL;
    digest_tbs(r, digest);
    if (zrsa_verify_pkcs1_sha256(issuer, r->sig, r->sig_len, digest) != 0)
        return -ZD_EPERM;
    r->verified = 1;
    return 0;
}

int zocsp_verify_ecdsa(struct zocsp_resp *r, const uint8_t x[32], const uint8_t y[32]) {
    uint8_t digest[32];
    int e;
    if (!r || !x || !y)
        return -ZD_EINVAL;
    if (r->response_status != 0 || r->tbs == NULL)
        return -ZD_EINVAL;
    if (r->sig_alg != 2)
        return -ZD_EINVAL;
    digest_tbs(r, digest);
    e = zecdsa_p256_verify_der(x, y, digest, r->sig, r->sig_len);
    if (e == -ZD_EINVAL)
        return -ZD_EINVAL;
    if (e != 0)
        return -ZD_EPERM;
    r->verified = 1;
    return 0;
}

int zocsp_status(const struct zocsp_resp *r, const uint8_t name_hash[32], const uint8_t key_hash[32],
                 const uint8_t *serial, uint32_t serial_len, uint64_t now_unix, uint8_t *status) {
    uint32_t i;
    const struct zocsp_single *s = NULL;
    if (!r || !name_hash || !key_hash || !serial || !status)
        return -ZD_EINVAL;
    if (r->response_status != 0)
        return -ZD_EINVAL;
    if (!r->verified)
        return -ZD_EPERM;
    for (i = 0; i < r->n_single; ++i) {
        const struct zocsp_single *c = &r->single[i];
        if (zd_memcmp(c->issuer_name_hash, name_hash, 32) != 0)
            continue;
        if (zd_memcmp(c->issuer_key_hash, key_hash, 32) != 0)
            continue;
        if (c->serial_len != serial_len || zd_memcmp(c->serial, serial, serial_len) != 0)
            continue;
        s = c;
        break;
    }
    if (s == NULL)
        return -ZD_ENOENT;
    if (s->this_update > now_unix + ZOCSP_SKEW_S)
        return -ZD_EPERM;
    if (s->next_update == 0 || now_unix >= s->next_update)
        return -ZD_EPERM; /* stale, or no nextUpdate */
    *status = s->status;
    return 0;
}
