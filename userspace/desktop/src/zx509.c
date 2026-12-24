/* X.509 parsing and chain validation (RFC 5280 subset).  See zx509.h.
 *
 * Structure: a small strict DER reader (dr_*), then field extractors that walk
 * one TLV at a time, then the chain walker.  Every loop has a hard iteration
 * cap so a crafted certificate cannot make parsing unbounded. */

#include <zeroos/desktop/zx509.h>
#include <zeroos/desktop/zsha.h>
#include <zeroos/desktop/zecdsa.h>

#define DER_MAX_ITEMS 256 /* per SEQUENCE/SET walk */

/* ---- strict DER reader ------------------------------------------------- */

struct dr {
    const uint8_t *p;
    const uint8_t *end;
};

/* Reads one TLV at r->p. Definite lengths only (no 0x80 indefinite form),
 * minimal length encoding, and the value must fit inside the reader. */
static int dr_next(struct dr *r, uint8_t *tag, const uint8_t **val,
                   uint32_t *len, const uint8_t **start, uint32_t *total) {
    uint32_t avail, l, hdr, i;
    uint8_t lb;
    if (!r->p || r->p >= r->end)
        return -ZD_EINVAL;
    avail = (uint32_t)(r->end - r->p);
    if (avail < 2)
        return -ZD_EINVAL;
    if ((r->p[0] & 0x1f) == 0x1f)
        return -ZD_EINVAL; /* high-tag-number form not used by X.509 */
    *tag = r->p[0];
    lb = r->p[1];
    if (lb < 0x80) {
        l = lb;
        hdr = 2;
    } else {
        uint32_t nb = lb & 0x7f;
        if (nb == 0 || nb > 4)
            return -ZD_EINVAL; /* indefinite or absurdly large */
        if (avail < 2 + nb)
            return -ZD_EINVAL;
        if (r->p[2] == 0)
            return -ZD_EINVAL; /* non-minimal length */
        l = 0;
        for (i = 0; i < nb; ++i)
            l = (l << 8) | r->p[2 + i];
        if (l < 0x80)
            return -ZD_EINVAL; /* should have used short form */
        hdr = 2 + nb;
    }
    if (l > avail - hdr)
        return -ZD_EINVAL; /* declared length overruns the buffer */
    if (start)
        *start = r->p;
    if (total)
        *total = hdr + l;
    if (val)
        *val = r->p + hdr;
    if (len)
        *len = l;
    r->p += hdr + l;
    return 0;
}

/* Reads one TLV and requires a given tag; returns content pointer/length and
 * the whole TLV (start/total) if requested. */
static int dr_expect(struct dr *r, uint8_t want, const uint8_t **val,
                     uint32_t *len, const uint8_t **start, uint32_t *total) {
    uint8_t tag;
    const uint8_t *v;
    uint32_t l;
    if (dr_next(r, &tag, &v, &l, start, total) != 0)
        return -ZD_EINVAL;
    if (tag != want)
        return -ZD_EINVAL;
    if (val)
        *val = v;
    if (len)
        *len = l;
    return 0;
}

static int dr_is_empty(const struct dr *r) {
    return r->p >= r->end;
}

static struct dr dr_sub(const uint8_t *v, uint32_t l) {
    struct dr s;
    s.p = v;
    s.end = v + l;
    return s;
}

/* ---- OIDs (content bytes only) ------------------------------------------ */

static const uint8_t OID_RSA_ENC[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
static const uint8_t OID_SHA256_RSA[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b};
static const uint8_t OID_SHA384_RSA[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0c};
static const uint8_t OID_RSASSA_PSS[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a};
static const uint8_t OID_MGF1[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x08};
static const uint8_t OID_HASH_SHA256[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
static const uint8_t OID_HASH_SHA384[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02};
static const uint8_t OID_EC_PUBKEY[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01};
static const uint8_t OID_P256[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
static const uint8_t OID_P384[] = {0x2b, 0x81, 0x04, 0x00, 0x22};
static const uint8_t OID_ECDSA_SHA256[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
static const uint8_t OID_ECDSA_SHA384[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x03};
static const uint8_t OID_CN[] = {0x55, 0x04, 0x03};
static const uint8_t OID_SAN[] = {0x55, 0x1d, 0x11};
static const uint8_t OID_BC[] = {0x55, 0x1d, 0x13};
static const uint8_t OID_KU[] = {0x55, 0x1d, 0x0f};
static const uint8_t OID_SKI[] = {0x55, 0x1d, 0x0e};
static const uint8_t OID_AKI[] = {0x55, 0x1d, 0x23};
static const uint8_t OID_EKU[] = {0x55, 0x1d, 0x25};
static const uint8_t OID_EKU_SERVER[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};
static const uint8_t OID_EKU_ANY[] = {0x55, 0x1d, 0x00};

#define OID_IS(v, l, arr) ((l) == sizeof(arr) && zd_memcmp((v), (arr), (l)) == 0)

/* ---- time ---------------------------------------------------------------- */

static int two_digits(const uint8_t *p, unsigned *out) {
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9')
        return -ZD_EINVAL;
    *out = (unsigned)((p[0] - '0') * 10 + (p[1] - '0'));
    return 0;
}

/* days since 1970-01-01 (proleptic Gregorian, Howard Hinnant's algorithm) */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    int64_t era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* RFC 5280 4.1.2.5: UTCTime YYMMDDHHMMSSZ, GeneralizedTime YYYYMMDDHHMMSSZ */
static int parse_time(uint8_t tag, const uint8_t *v, uint32_t l, int64_t *out) {
    unsigned yy, mo, dd, hh, mi, ss;
    int64_t year;
    if (tag == 0x17) { /* UTCTime */
        if (l != 13 || v[12] != 'Z')
            return -ZD_EINVAL;
        if (two_digits(v, &yy) || two_digits(v + 2, &mo) || two_digits(v + 4, &dd) ||
            two_digits(v + 6, &hh) || two_digits(v + 8, &mi) || two_digits(v + 10, &ss))
            return -ZD_EINVAL;
        year = yy >= 50 ? 1900 + (int64_t)yy : 2000 + (int64_t)yy;
    } else if (tag == 0x18) { /* GeneralizedTime */
        unsigned cc;
        if (l != 15 || v[14] != 'Z')
            return -ZD_EINVAL;
        if (two_digits(v, &cc) || two_digits(v + 2, &yy) || two_digits(v + 4, &mo) ||
            two_digits(v + 6, &dd) || two_digits(v + 8, &hh) || two_digits(v + 10, &mi) ||
            two_digits(v + 12, &ss))
            return -ZD_EINVAL;
        year = (int64_t)cc * 100 + yy;
    } else {
        return -ZD_EINVAL;
    }
    if (mo < 1 || mo > 12 || dd < 1 || dd > 31 || hh > 23 || mi > 59 || ss > 60)
        return -ZD_EINVAL;
    *out = days_from_civil(year, mo, dd) * 86400 + (int64_t)hh * 3600 +
           (int64_t)mi * 60 + (int64_t)ss;
    return 0;
}

/* ---- names --------------------------------------------------------------- */

/* Finds the first commonName in a Name TLV's content. */
static void name_cn(const uint8_t *v, uint32_t l, const uint8_t **cn, uint32_t *cn_len) {
    struct dr rdns = dr_sub(v, l);
    unsigned guard = 0;
    *cn = NULL;
    *cn_len = 0;
    while (!dr_is_empty(&rdns) && guard++ < DER_MAX_ITEMS) {
        const uint8_t *sv;
        uint32_t sl;
        struct dr atvs;
        if (dr_expect(&rdns, 0x31, &sv, &sl, NULL, NULL) != 0)
            return;
        atvs = dr_sub(sv, sl);
        while (!dr_is_empty(&atvs)) {
            const uint8_t *av, *ov, *vv;
            uint32_t al, ol, vl;
            uint8_t vt;
            struct dr atv;
            if (dr_expect(&atvs, 0x30, &av, &al, NULL, NULL) != 0)
                return;
            atv = dr_sub(av, al);
            if (dr_expect(&atv, 0x06, &ov, &ol, NULL, NULL) != 0)
                return;
            if (dr_next(&atv, &vt, &vv, &vl, NULL, NULL) != 0)
                return;
            if (OID_IS(ov, ol, OID_CN) && !*cn) {
                *cn = vv;
                *cn_len = vl;
                return;
            }
        }
    }
}

/* ---- certificate parsing ------------------------------------------------- */

/* RSASSA-PSS-params (RFC 4055): require an explicit sha256/sha384 hash with
 * matching MGF1 hash; extract the salt length (default 20). */
static int parse_pss_params(const uint8_t *v, uint32_t l, uint8_t *out_alg,
                            uint16_t *salt_len) {
    struct dr r = dr_sub(v, l);
    int have_hash = 0, mgf_ok = 0;
    uint16_t halg = 0;
    *salt_len = 20;
    while (!dr_is_empty(&r)) {
        uint8_t t;
        const uint8_t *ev;
        uint32_t el;
        if (dr_next(&r, &t, &ev, &el, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (t == 0xa0) { /* [0] hashAlgorithm */
            struct dr inner = dr_sub(ev, el), aid;
            const uint8_t *av, *ov;
            uint32_t al, ol;
            if (dr_expect(&inner, 0x30, &av, &al, NULL, NULL) != 0)
                return -ZD_EINVAL;
            aid = dr_sub(av, al);
            if (dr_expect(&aid, 0x06, &ov, &ol, NULL, NULL) != 0)
                return -ZD_EINVAL;
            if (OID_IS(ov, ol, OID_HASH_SHA256))
                halg = 256;
            else if (OID_IS(ov, ol, OID_HASH_SHA384))
                halg = 384;
            else
                return -ZD_EINVAL;
            have_hash = 1;
        } else if (t == 0xa1) { /* [1] maskGenAlgorithm: mgf1 + same hash */
            struct dr inner = dr_sub(ev, el), aid;
            const uint8_t *av, *ov;
            uint32_t al, ol;
            if (dr_expect(&inner, 0x30, &av, &al, NULL, NULL) != 0)
                return -ZD_EINVAL;
            aid = dr_sub(av, al);
            if (dr_expect(&aid, 0x06, &ov, &ol, NULL, NULL) != 0 ||
                !OID_IS(ov, ol, OID_MGF1))
                return -ZD_EINVAL;
            {
                struct dr mai;
                const uint8_t *mv;
                uint32_t ml;
                if (dr_expect(&aid, 0x30, &mv, &ml, NULL, NULL) != 0)
                    return -ZD_EINVAL;
                mai = dr_sub(mv, ml);
                if (dr_expect(&mai, 0x06, &ov, &ol, NULL, NULL) != 0)
                    return -ZD_EINVAL;
                if (!((halg == 256 && OID_IS(ov, ol, OID_HASH_SHA256)) ||
                      (halg == 384 && OID_IS(ov, ol, OID_HASH_SHA384))))
                    return -ZD_EINVAL;
            }
            mgf_ok = 1;
        } else if (t == 0xa2) { /* [2] saltLength */
            struct dr inner = dr_sub(ev, el);
            const uint8_t *iv;
            uint32_t il, sl = 0, i;
            if (dr_expect(&inner, 0x02, &iv, &il, NULL, NULL) != 0)
                return -ZD_EINVAL;
            if (il == 0 || il > 2 || (iv[0] & 0x80))
                return -ZD_EINVAL;
            for (i = 0; i < il; ++i)
                sl = (sl << 8) | iv[i];
            if (sl > 64)
                return -ZD_EINVAL;
            *salt_len = (uint16_t)sl;
        } else if (t == 0xa3) { /* [3] trailerField: must be 1 */
            struct dr inner = dr_sub(ev, el);
            const uint8_t *iv;
            uint32_t il;
            if (dr_expect(&inner, 0x02, &iv, &il, NULL, NULL) != 0)
                return -ZD_EINVAL;
            if (il != 1 || iv[0] != 1)
                return -ZD_EINVAL;
        } else {
            return -ZD_EINVAL;
        }
    }
    if (!have_hash || !mgf_ok)
        return -ZD_EINVAL;
    *out_alg = halg == 384 ? ZX509_SIG_RSA_PSS_SHA384 : ZX509_SIG_RSA_PSS_SHA256;
    return 0;
}

/* AlgorithmIdentifier content -> enum zx509_sig_alg (+ PSS salt length). */
static int parse_sig_algid(struct dr *alg, uint8_t *out_alg,
                           uint16_t *salt_len) {
    const uint8_t *ov;
    uint32_t ol;
    *salt_len = 0;
    if (dr_expect(alg, 0x06, &ov, &ol, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (OID_IS(ov, ol, OID_SHA256_RSA)) {
        *out_alg = ZX509_SIG_RSA_PKCS1_SHA256;
    } else if (OID_IS(ov, ol, OID_SHA384_RSA)) {
        *out_alg = ZX509_SIG_RSA_PKCS1_SHA384;
    } else if (OID_IS(ov, ol, OID_ECDSA_SHA256)) {
        *out_alg = ZX509_SIG_ECDSA_SHA256;
    } else if (OID_IS(ov, ol, OID_ECDSA_SHA384)) {
        *out_alg = ZX509_SIG_ECDSA_SHA384;
    } else if (OID_IS(ov, ol, OID_RSASSA_PSS)) {
        const uint8_t *pv;
        uint32_t pl;
        if (dr_is_empty(alg))
            return -ZD_EINVAL; /* absent params = SHA-1: unsupported */
        if (dr_expect(alg, 0x30, &pv, &pl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (parse_pss_params(pv, pl, out_alg, salt_len) != 0)
            return -ZD_EINVAL;
        return dr_is_empty(alg) ? 0 : -ZD_EINVAL;
    } else {
        return -ZD_EINVAL;
    }
    /* non-PSS: NULL parameters tolerated but nothing else */
    if (!dr_is_empty(alg)) {
        uint8_t t;
        const uint8_t *pv;
        uint32_t pl;
        if (dr_next(alg, &t, &pv, &pl, NULL, NULL) != 0 || t != 0x05 || pl != 0)
            return -ZD_EINVAL;
    }
    return dr_is_empty(alg) ? 0 : -ZD_EINVAL;
}

static int parse_spki(struct dr *spki, struct zx509_cert *c) {
    const uint8_t *av, *bv, *nv, *ev;
    uint32_t al, bl, nl, el;
    struct dr alg, bits, key;
    if (dr_expect(spki, 0x30, &av, &al, NULL, NULL) != 0)
        return -ZD_EINVAL;
    alg = dr_sub(av, al);
    if (dr_expect(&alg, 0x06, &av, &al, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (OID_IS(av, al, OID_EC_PUBKEY)) {
        /* parameters: the named curve OID (P-256 or P-384), nothing else */
        const uint8_t *cv;
        uint32_t cl;
        if (dr_expect(&alg, 0x06, &cv, &cl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (!dr_is_empty(&alg))
            return -ZD_EINVAL;
        if (dr_expect(spki, 0x03, &bv, &bl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        /* unused bits = 0, uncompressed point 0x04 || X || Y, nothing else */
        if (OID_IS(cv, cl, OID_P256)) {
            if (bl != 66 || bv[0] != 0x00 || bv[1] != 0x04)
                return -ZD_EINVAL;
            zd_memcpy(c->ec_x, bv + 2, 32);
            zd_memcpy(c->ec_y, bv + 34, 32);
            c->ec_bits = 256;
        } else if (OID_IS(cv, cl, OID_P384)) {
            if (bl != 98 || bv[0] != 0x00 || bv[1] != 0x04)
                return -ZD_EINVAL;
            zd_memcpy(c->ec_x, bv + 2, 48);
            zd_memcpy(c->ec_y, bv + 50, 48);
            c->ec_bits = 384;
        } else {
            return -ZD_EINVAL;
        }
        c->key_is_ec = 1;
        return dr_is_empty(spki) ? 0 : -ZD_EINVAL;
    }
    if (!OID_IS(av, al, OID_RSA_ENC))
        return -ZD_EINVAL;
    /* parameters: NULL, tolerated but must be present and empty */
    {
        uint8_t t;
        const uint8_t *pv;
        uint32_t pl;
        if (dr_next(&alg, &t, &pv, &pl, NULL, NULL) != 0 || t != 0x05 || pl != 0)
            return -ZD_EINVAL;
    }
    if (dr_expect(spki, 0x03, &bv, &bl, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (bl < 2 || bv[0] != 0x00)
        return -ZD_EINVAL; /* no unused bits allowed for a key */
    bits = dr_sub(bv + 1, bl - 1);
    if (dr_expect(&bits, 0x30, &bv, &bl, NULL, NULL) != 0)
        return -ZD_EINVAL;
    key = dr_sub(bv, bl);
    if (dr_expect(&key, 0x02, &nv, &nl, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (dr_expect(&key, 0x02, &ev, &el, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (!dr_is_empty(&key) || !dr_is_empty(&bits))
        return -ZD_EINVAL;
    if (nv[0] & 0x80 || ev[0] & 0x80)
        return -ZD_EINVAL; /* negative RSA parameters */
    if (zrsa_pub_init(&c->pub, nv, nl, ev, el) != 0)
        return -ZD_EINVAL;
    return 0;
}

static int parse_extensions(struct zx509_cert *c, const uint8_t *v, uint32_t l) {
    struct dr exts = dr_sub(v, l);
    unsigned guard = 0;
    while (!dr_is_empty(&exts)) {
        const uint8_t *ev, *ov, *xv;
        uint32_t el, ol, xl;
        struct dr ext;
        uint8_t t;
        int critical = 0, known = 0;
        if (guard++ > DER_MAX_ITEMS)
            return -ZD_EINVAL;
        if (dr_expect(&exts, 0x30, &ev, &el, NULL, NULL) != 0)
            return -ZD_EINVAL;
        ext = dr_sub(ev, el);
        if (dr_expect(&ext, 0x06, &ov, &ol, NULL, NULL) != 0)
            return -ZD_EINVAL;
        /* optional critical BOOLEAN */
        if (!dr_is_empty(&ext)) {
            const uint8_t *bv;
            uint32_t bl;
            struct dr peek = ext;
            if (dr_next(&peek, &t, &bv, &bl, NULL, NULL) != 0)
                return -ZD_EINVAL;
            if (t == 0x01) {
                if (bl != 1)
                    return -ZD_EINVAL;
                critical = bv[0] != 0;
                ext = peek;
            }
        }
        if (dr_expect(&ext, 0x04, &xv, &xl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (!dr_is_empty(&ext))
            return -ZD_EINVAL;

        if (OID_IS(ov, ol, OID_SAN)) {
            struct dr gns;
            const uint8_t *sv;
            uint32_t sl;
            unsigned g = 0;
            known = 1;
            if (dr_expect(&(struct dr){xv, xv + xl}, 0x30, &sv, &sl, NULL, NULL) != 0)
                return -ZD_EINVAL;
            gns = dr_sub(sv, sl);
            c->san_present = 1;
            while (!dr_is_empty(&gns)) {
                uint8_t gt;
                const uint8_t *gv;
                uint32_t gl;
                if (g++ > DER_MAX_ITEMS)
                    return -ZD_EINVAL;
                if (dr_next(&gns, &gt, &gv, &gl, NULL, NULL) != 0)
                    return -ZD_EINVAL;
                if (gt == 0x82 && c->san_count < ZX509_MAX_SAN) { /* dNSName */
                    c->san[c->san_count] = gv;
                    c->san_len[c->san_count] = gl;
                    c->san_count++;
                }
            }
        } else if (OID_IS(ov, ol, OID_BC)) {
            const uint8_t *bv;
            uint32_t bl;
            struct dr b;
            known = 1;
            if (dr_expect(&(struct dr){xv, xv + xl}, 0x30, &bv, &bl, NULL, NULL) != 0)
                return -ZD_EINVAL;
            b = dr_sub(bv, bl);
            c->has_bc = 1;
            c->is_ca = 0;
            c->path_len = -1;
            if (!dr_is_empty(&b)) {
                struct dr peek = b;
                if (dr_next(&peek, &t, &bv, &bl, NULL, NULL) != 0)
                    return -ZD_EINVAL;
                if (t == 0x01) {
                    if (bl != 1)
                        return -ZD_EINVAL;
                    c->is_ca = bv[0] != 0;
                    b = peek;
                }
            }
            if (!dr_is_empty(&b)) {
                if (dr_expect(&b, 0x02, &bv, &bl, NULL, NULL) != 0)
                    return -ZD_EINVAL;
                if (bl == 0 || bl > 4 || (bv[0] & 0x80))
                    return -ZD_EINVAL;
                {
                    uint32_t pl = 0, i;
                    for (i = 0; i < bl; ++i)
                        pl = (pl << 8) | bv[i];
                    if (pl > 0x7fffffffu)
                        return -ZD_EINVAL;
                    c->path_len = (int32_t)pl;
                }
            }
            if (!dr_is_empty(&b))
                return -ZD_EINVAL;
        } else if (OID_IS(ov, ol, OID_EKU)) {
            struct dr oids;
            const uint8_t *seqv;
            uint32_t seql;
            unsigned g = 0;
            known = 1;
            if (dr_expect(&(struct dr){xv, xv + xl}, 0x30, &seqv, &seql, NULL, NULL) != 0)
                return -ZD_EINVAL;
            oids = dr_sub(seqv, seql);
            c->has_eku = 1;
            while (!dr_is_empty(&oids)) {
                const uint8_t *oidv;
                uint32_t oidl;
                if (g++ > DER_MAX_ITEMS)
                    return -ZD_EINVAL;
                if (dr_expect(&oids, 0x06, &oidv, &oidl, NULL, NULL) != 0)
                    return -ZD_EINVAL;
                if (OID_IS(oidv, oidl, OID_EKU_SERVER) || OID_IS(oidv, oidl, OID_EKU_ANY))
                    c->eku_server = 1;
            }
        } else if (OID_IS(ov, ol, OID_KU) || OID_IS(ov, ol, OID_SKI) ||
                   OID_IS(ov, ol, OID_AKI)) {
            known = 1;
        }
        if (critical && !known)
            return -ZD_EINVAL; /* RFC 5280 4.2: unknown critical extension */
    }
    return 0;
}

int zx509_parse(struct zx509_cert *out, const uint8_t *der, uint32_t len) {
    struct dr top, cert, tbs_r;
    const uint8_t *cv, *tv, *sv;
    const uint8_t *tbs_start, *alg_v;
    uint32_t cl, tl, sl, alg_l, tbs_total;
    uint8_t t;
    const uint8_t *bsv;
    uint32_t bsl;
    int have_ext = 0;

    if (!out || !der || len == 0)
        return -ZD_EINVAL;
    zd_memset(out, 0, sizeof(*out));
    out->path_len = -1;

    top = dr_sub(der, len);
    if (dr_expect(&top, 0x30, &cv, &cl, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (!dr_is_empty(&top))
        return -ZD_EINVAL; /* trailing bytes after the certificate */
    out->der = der;
    out->der_len = len;

    cert = dr_sub(cv, cl);
    /* tbsCertificate: keep the full TLV because the signature covers it */
    if (dr_expect(&cert, 0x30, &tv, &tl, &tbs_start, &tbs_total) != 0)
        return -ZD_EINVAL;
    out->tbs = tbs_start;
    out->tbs_len = tbs_total;

    /* signatureAlgorithm */
    if (dr_expect(&cert, 0x30, &alg_v, &alg_l, NULL, NULL) != 0)
        return -ZD_EINVAL;
    {
        struct dr alg = dr_sub(alg_v, alg_l);
        if (parse_sig_algid(&alg, &out->sig_alg, &out->pss_salt_len) != 0)
            return -ZD_EINVAL;
    }
    /* signatureValue BIT STRING */
    if (dr_expect(&cert, 0x03, &sv, &sl, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (!dr_is_empty(&cert))
        return -ZD_EINVAL;
    if (sl < 2 || sv[0] != 0x00)
        return -ZD_EINVAL;
    out->sig = sv + 1;
    out->sig_len = sl - 1;

    /* ---- TBSCertificate ---- */
    tbs_r = dr_sub(tv, tl);
    /* [0] EXPLICIT version: must be v3 (INTEGER 2) when present */
    if (!dr_is_empty(&tbs_r) && tbs_r.p[0] == 0xa0) {
        const uint8_t *vv;
        uint32_t vl;
        struct dr vr;
        if (dr_expect(&tbs_r, 0xa0, &vv, &vl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        vr = dr_sub(vv, vl);
        if (dr_expect(&vr, 0x02, &vv, &vl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (vl != 1 || vv[0] != 2)
            return -ZD_EINVAL;
    }
    /* serialNumber: positive INTEGER */
    if (dr_expect(&tbs_r, 0x02, &bsv, &bsl, NULL, NULL) != 0)
        return -ZD_EINVAL;
    if (bsl == 0 || (bsv[0] & 0x80))
        return -ZD_EINVAL;
    /* signature algorithm inside TBS must match the outer one */
    if (dr_expect(&tbs_r, 0x30, &alg_v, &alg_l, NULL, NULL) != 0)
        return -ZD_EINVAL;
    {
        struct dr alg = dr_sub(alg_v, alg_l);
        uint8_t inner_alg = ZX509_SIG_NONE;
        uint16_t inner_salt = 0;
        if (parse_sig_algid(&alg, &inner_alg, &inner_salt) != 0)
            return -ZD_EINVAL;
        if (inner_alg != out->sig_alg ||
            (inner_alg == ZX509_SIG_RSA_PSS_SHA256 ||
             inner_alg == ZX509_SIG_RSA_PSS_SHA384) &&
                inner_salt != out->pss_salt_len)
            return -ZD_EINVAL;
    }
    /* issuer Name (keep TLV) */
    if (dr_expect(&tbs_r, 0x30, &bsv, &bsl, &out->issuer, &out->issuer_len) != 0)
        return -ZD_EINVAL;
    /* validity */
    {
        const uint8_t *vv;
        uint32_t vl;
        struct dr val;
        uint8_t t1, t2;
        const uint8_t *a1, *a2;
        uint32_t l1, l2;
        struct dr t1r;
        if (dr_expect(&tbs_r, 0x30, &vv, &vl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        val = dr_sub(vv, vl);
        t1r = val;
        (void)t1r;
        if (dr_next(&val, &t1, &a1, &l1, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (dr_next(&val, &t2, &a2, &l2, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (!dr_is_empty(&val))
            return -ZD_EINVAL;
        if (parse_time(t1, a1, l1, &out->not_before) != 0)
            return -ZD_EINVAL;
        if (parse_time(t2, a2, l2, &out->not_after) != 0)
            return -ZD_EINVAL;
        if (out->not_after < out->not_before)
            return -ZD_EINVAL;
    }
    /* subject Name (keep TLV) */
    if (dr_expect(&tbs_r, 0x30, &bsv, &bsl, &out->subject, &out->subject_len) != 0)
        return -ZD_EINVAL;
    name_cn(bsv, bsl, &out->cn, &out->cn_len);
    /* subjectPublicKeyInfo */
    {
        const uint8_t *spv;
        uint32_t spl;
        struct dr spki;
        if (dr_expect(&tbs_r, 0x30, &spv, &spl, NULL, NULL) != 0)
            return -ZD_EINVAL;
        spki = dr_sub(spv, spl);
        if (parse_spki(&spki, out) != 0)
            return -ZD_EINVAL;
        if (!dr_is_empty(&spki))
            return -ZD_EINVAL;
    }
    /* optional issuerUniqueID [1], subjectUniqueID [2] */
    if (!dr_is_empty(&tbs_r) && (tbs_r.p[0] == 0x81 || tbs_r.p[0] == 0x82)) {
        if (dr_next(&tbs_r, &t, &bsv, &bsl, NULL, NULL) != 0)
            return -ZD_EINVAL;
    }
    if (!dr_is_empty(&tbs_r) && (tbs_r.p[0] == 0x82)) {
        if (dr_next(&tbs_r, &t, &bsv, &bsl, NULL, NULL) != 0)
            return -ZD_EINVAL;
    }
    /* [3] EXPLICIT extensions */
    if (!dr_is_empty(&tbs_r)) {
        const uint8_t *ev;
        uint32_t el;
        struct dr er;
        if (dr_expect(&tbs_r, 0xa3, &ev, &el, NULL, NULL) != 0)
            return -ZD_EINVAL;
        er = dr_sub(ev, el);
        if (dr_expect(&er, 0x30, &ev, &el, NULL, NULL) != 0)
            return -ZD_EINVAL;
        if (!dr_is_empty(&er))
            return -ZD_EINVAL;
        if (parse_extensions(out, ev, el) != 0)
            return -ZD_EINVAL;
        have_ext = 1;
    }
    if (!dr_is_empty(&tbs_r))
        return -ZD_EINVAL;
    /* A CA certificate must carry BasicConstraints cA=TRUE, and a leaf used for
     * TLS must not claim to be a CA without the extension present. */
    if (out->is_ca && !out->has_bc)
        return -ZD_EINVAL;
    (void)have_ext;
    return 0;
}

/* ---- hostname matching --------------------------------------------------- */

static int ci_eq(const uint8_t *a, uint32_t al, const char *b, uint32_t bl) {
    uint32_t i;
    if (al != bl)
        return 0;
    for (i = 0; i < al; ++i) {
        uint8_t x = a[i], y = (uint8_t)b[i];
        if (x >= 'A' && x <= 'Z')
            x = (uint8_t)(x + 32);
        if (y >= 'A' && y <= 'Z')
            y = (uint8_t)(y + 32);
        if (x != y)
            return 0;
    }
    return 1;
}

int zx509_hostname_match(const uint8_t *pattern, uint32_t pattern_len,
                         const char *host) {
    uint32_t host_len, dot, i;
    if (!pattern || !host || pattern_len == 0)
        return 0;
    for (host_len = 0; host[host_len]; ++host_len)
        if (host_len > 253)
            return 0;
    if (host_len == 0)
        return 0;
    if (pattern_len >= 2 && pattern[0] == '*' && pattern[1] == '.') {
        /* leftmost label only; the remainder must hold at least two labels */
        const uint8_t *rest = pattern + 1; /* ".example.com" */
        uint32_t rest_len = pattern_len - 1;
        int has_dot = 0;
        /* "*.com" must not match: need a dot after the first label char */
        for (i = 2; i < rest_len; ++i)
            if (rest[i] == '.')
                has_dot = 1;
        if (!has_dot || rest_len < 3)
            return 0;
        /* host's first label: non-empty and dot-free */
        for (dot = 0; dot < host_len && host[dot] != '.'; ++dot)
            ;
        if (dot == 0 || dot == host_len)
            return 0;
        return ci_eq(rest, rest_len, host + dot, host_len - dot);
    }
    /* a '*' anywhere else never matches */
    for (i = 0; i < pattern_len; ++i)
        if (pattern[i] == '*')
            return 0;
    return ci_eq(pattern, pattern_len, host, host_len);
}

/* does the leaf identify this host? SAN dNSName wins; CN only without SAN */
static int cert_matches_host(const struct zx509_cert *c, const char *host) {
    uint32_t i;
    if (c->san_present) {
        for (i = 0; i < c->san_count; ++i)
            if (zx509_hostname_match(c->san[i], c->san_len[i], host))
                return 1;
        return 0;
    }
    if (c->cn)
        return zx509_hostname_match(c->cn, c->cn_len, host);
    return 0;
}

/* ---- chain validation ----------------------------------------------------- */

static int valid_at(const struct zx509_cert *c, int64_t now) {
    return now >= c->not_before && now <= c->not_after;
}

/* Cross-signed roots (GTS R4 signed by the old GlobalSign Root CA, ISRG
 * Root X1 signed by DST Root CA X3, ...): the presented certificate has
 * the same subject and public key as a self-signed anchor in the pool.
 * Browsers dedupe those; so do we. */
static int same_subject_key(const struct zx509_cert *a,
                            const struct zx509_cert *b) {
    if (a->subject_len != b->subject_len ||
        zd_memcmp(a->subject, b->subject, a->subject_len) != 0)
        return 0;
    if (a->key_is_ec != b->key_is_ec)
        return 0;
    if (a->key_is_ec) {
        if (a->ec_bits != b->ec_bits)
            return 0;
        return zd_memcmp(a->ec_x, b->ec_x, sizeof(a->ec_x)) == 0 &&
               zd_memcmp(a->ec_y, b->ec_y, sizeof(a->ec_y)) == 0;
    }
    if (a->pub.n_len != b->pub.n_len || a->pub.e_len != b->pub.e_len)
        return 0;
    return a->pub.n_len != 0 &&
           zd_memcmp(a->pub.n, b->pub.n, a->pub.n_len) == 0 &&
           zd_memcmp(a->pub.e, b->pub.e, a->pub.e_len) == 0;
}

/* Is child signed by issuer (name chaining is checked by the caller)? */
static int signed_by(const struct zx509_cert *child, const struct zx509_cert *issuer) {
    uint8_t digest[48];
    uint32_t dlen;
    switch (child->sig_alg) {
    case ZX509_SIG_RSA_PKCS1_SHA384:
    case ZX509_SIG_RSA_PSS_SHA384:
    case ZX509_SIG_ECDSA_SHA384:
        dlen = 48;
        zsha384_hash(child->tbs, child->tbs_len, digest);
        break;
    case ZX509_SIG_RSA_PKCS1_SHA256:
    case ZX509_SIG_RSA_PSS_SHA256:
    case ZX509_SIG_ECDSA_SHA256:
        dlen = 32;
        zsha256_hash(child->tbs, child->tbs_len, digest);
        break;
    default:
        return 0;
    }
    switch (child->sig_alg) {
    case ZX509_SIG_ECDSA_SHA256:
    case ZX509_SIG_ECDSA_SHA384:
        if (!issuer->key_is_ec)
            return 0;
        if (issuer->ec_bits == 384)
            return zecdsa_p384_verify_der(issuer->ec_x, issuer->ec_y, digest,
                                          dlen, child->sig, child->sig_len) == 0;
        if (issuer->ec_bits == 256)
            return zecdsa_p256_verify_der_digest(issuer->ec_x, issuer->ec_y,
                                                 digest, dlen, child->sig,
                                                 child->sig_len) == 0;
        return 0;
    case ZX509_SIG_RSA_PKCS1_SHA256:
    case ZX509_SIG_RSA_PKCS1_SHA384:
        if (issuer->key_is_ec || issuer->pub.n_len == 0)
            return 0;
        return zrsa_verify_pkcs1(&issuer->pub, child->sig, child->sig_len,
                                 digest, dlen) == 0;
    case ZX509_SIG_RSA_PSS_SHA256:
    case ZX509_SIG_RSA_PSS_SHA384:
        if (issuer->key_is_ec || issuer->pub.n_len == 0)
            return 0;
        return zrsa_verify_pss(&issuer->pub, child->sig, child->sig_len, digest,
                               dlen, child->pss_salt_len) == 0;
    }
    return 0;
}

static int names_chain(const struct zx509_cert *child, const struct zx509_cert *issuer) {
    return child->issuer_len == issuer->subject_len &&
           zd_memcmp(child->issuer, issuer->subject, child->issuer_len) == 0;
}

/* Iterates the trust store: concatenated DER certificates, each a full TLV. */
struct pool_iter {
    const uint8_t *p;
    const uint8_t *end;
    unsigned count;
};

static int pool_next(struct pool_iter *it, struct zx509_cert *out, int *got) {
    /* Scan the concatenated-DER pool.  Anchors that cannot be parsed
     * (unsupported key/signature algorithm, non-cert TLV) are SKIPPED,
     * not fatal: a real root bundle (e.g. certifi's 113 Mozilla roots)
     * always contains algorithms this minimal verifier does not
     * implement, and aborting the scan would break verification for
     * every anchor behind it.  Only a structurally broken TLV (cannot
     * find the next boundary) aborts. */
    *got = 0;
    for (;;) {
        struct dr r;
        uint8_t t;
        const uint8_t *v, *start;
        uint32_t l, total;
        if (it->p >= it->end)
            return 0;
        if (it->count++ >= ZX509_MAX_POOL_CERTS)
            return -ZD_EOVERFLOW;
        r.p = it->p;
        r.end = it->end;
        if (dr_next(&r, &t, &v, &l, &start, &total) != 0 || t != 0x30)
            return -ZD_EINVAL;
        it->p = start + total;
        if (zx509_parse(out, start, total) != 0)
            continue; /* unsupported anchor: skip, keep scanning */
        *got = 1;
        return 0;
    }
}

int zx509_verify_chain(const struct zx509_cert *chain, uint32_t n,
                       const uint8_t *ca_pool, uint32_t ca_len,
                       uint32_t now_unix, const char *hostname) {
    int64_t now = (int64_t)now_unix;
    uint32_t i;

    if (!chain || n == 0 || n > ZX509_MAX_CHAIN || (!ca_pool && ca_len))
        return -ZD_EINVAL;

    /* leaf: validity, EKU and name */
    if (!valid_at(&chain[0], now))
        return -ZD_EPERM;
    if (chain[0].has_eku && !chain[0].eku_server)
        return -ZD_EPERM;
    if (hostname && !cert_matches_host(&chain[0], hostname))
        return -ZD_EPERM;

    for (i = 0; i < n; ++i) {
        const struct zx509_cert *c = &chain[i];
        struct pool_iter it;
        struct zx509_cert anchor;

        /* (1) the presented certificate is itself a trust anchor */
        if (ca_len) {
            it.p = ca_pool;
            it.end = ca_pool + ca_len;
            it.count = 0;
            for (;;) {
                int got = 0;
                if (pool_next(&it, &anchor, &got) != 0)
                    return -ZD_EINVAL;
                if (!got)
                    break;
                if (anchor.der_len == c->der_len &&
                    zd_memcmp(anchor.der, c->der, c->der_len) == 0)
                    return valid_at(&anchor, now) ? 0 : -ZD_EPERM;
                /* cross-signed root presented: same subject + same key as
                 * a pool anchor ends the chain (the anchor's own validity
                 * governs) */
                if (anchor.is_ca && anchor.has_bc && anchor.key_is_ec == c->key_is_ec &&
                    same_subject_key(c, &anchor))
                    return valid_at(&anchor, now) ? 0 : -ZD_EPERM;
            }
        }

        /* (2) next presented certificate is the issuer */
        if (i + 1 < n) {
            const struct zx509_cert *iss = &chain[i + 1];
            if (!names_chain(c, iss) || !signed_by(c, iss))
                return -ZD_EPERM;
            if (!iss->is_ca || !iss->has_bc || !valid_at(iss, now))
                return -ZD_EPERM;
            /* pathLen counts the intermediates below this CA: chain[1..i] */
            if (iss->path_len >= 0 && (int64_t)i > (int64_t)iss->path_len)
                return -ZD_EPERM;
            continue;
        }

        /* (3) last presented certificate: its issuer must be in the pool */
        if (!ca_len)
            return -ZD_ENOENT;
        it.p = ca_pool;
        it.end = ca_pool + ca_len;
        it.count = 0;
        {
            int name_bad_sig = 0; /* a same-named anchor whose signature failed */
            for (;;) {
                int got = 0;
                if (pool_next(&it, &anchor, &got) != 0)
                    return -ZD_EINVAL;
                if (!got)
                    break;
                if (!anchor.is_ca || !anchor.has_bc)
                    continue;
                if (same_subject_key(c, &anchor)) {
                    /* presented cross-signed cert IS this anchor's key:
                     * valid chain even though its own issuer is not in the
                     * pool */
                    if (!valid_at(&anchor, now))
                        return -ZD_EPERM;
                    if (anchor.path_len >= 0 &&
                        (int64_t)(n - 1) > (int64_t)anchor.path_len)
                        return -ZD_EPERM;
                    return 0;
                }
                if (!names_chain(c, &anchor))
                    continue;
                if (!signed_by(c, &anchor)) {
                    name_bad_sig = 1;
                    continue;
                }
                if (!valid_at(&anchor, now))
                    return -ZD_EPERM;
                if (anchor.path_len >= 0 && (int64_t)(n - 1) > (int64_t)anchor.path_len)
                    return -ZD_EPERM;
                return 0;
            }
            return name_bad_sig ? -ZD_EPERM : -ZD_ENOENT;
        }
    }
    return -ZD_ENOENT;
}
