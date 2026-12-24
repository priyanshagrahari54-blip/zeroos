/* RSA public-key verification (PKCS#1 v1.5 and PSS, SHA-256).  See zrsa.h.
 *
 * Bignum design: little-endian uint32_t limbs, Montgomery form with the CIOS
 * product (Koc et al.).  R = 2^(32*k) where k = limb count of the modulus.
 * R^2 mod n is computed by doubling 1 modulo n, which avoids a general
 * division routine. */

#include <zeroos/desktop/zrsa.h>
#include <zeroos/desktop/zsha.h>

#define LIMBS_MAX (ZRSA_MAX_MODULUS_BYTES / 4)

struct bn {
    uint32_t w[LIMBS_MAX];
    unsigned k; /* active limbs */
};

/* big-endian bytes -> limbs in exactly k limbs; caller checks fit */
static int bn_from_be(struct bn *x, const uint8_t *be, size_t len, unsigned k) {
    size_t i;
    zd_memset(x->w, 0, sizeof(x->w));
    x->k = k;
    for (i = 0; i < len; ++i) {
        size_t bit_index = (len - 1 - i); /* byte weight from LSB */
        unsigned limb = (unsigned)(bit_index / 4);
        if (limb >= k) {
            if (be[i] != 0)
                return -ZD_EINVAL;
            continue;
        }
        x->w[limb] |= (uint32_t)be[i] << (8 * (bit_index % 4));
    }
    return 0;
}

static void bn_to_be(const struct bn *x, uint8_t *out, size_t len) {
    size_t i;
    for (i = 0; i < len; ++i) {
        size_t weight = len - 1 - i;
        unsigned limb = (unsigned)(weight / 4);
        out[i] = limb < x->k ? (uint8_t)(x->w[limb] >> (8 * (weight % 4))) : 0;
    }
}

/* returns <0, 0, >0 comparing a and b over k limbs */
static int bn_cmp(const uint32_t *a, const uint32_t *b, unsigned k) {
    unsigned i = k;
    while (i--) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

/* a -= b over k limbs, returns borrow */
static uint32_t bn_sub(uint32_t *a, const uint32_t *b, unsigned k) {
    uint64_t borrow = 0;
    unsigned i;
    for (i = 0; i < k; ++i) {
        uint64_t d = (uint64_t)a[i] - b[i] - borrow;
        a[i] = (uint32_t)d;
        borrow = (d >> 63) & 1; /* wrapped negative */
    }
    return (uint32_t)borrow;
}

/* Montgomery product: r = a * b * R^-1 mod n, with n0inv = -n^-1 mod 2^32.
 * a, b < n.  Result in r (k limbs). CIOS algorithm. */
static void mont_mul(uint32_t *r, const uint32_t *a, const uint32_t *b,
                     const uint32_t *n, unsigned k, uint32_t n0inv) {
    uint32_t t[LIMBS_MAX + 2];
    unsigned i, j;
    zd_memset(t, 0, sizeof(t));
    for (i = 0; i < k; ++i) {
        uint64_t c = 0, uv;
        uint32_t m;
        for (j = 0; j < k; ++j) {
            uv = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c;
            t[j] = (uint32_t)uv;
            c = uv >> 32;
        }
        uv = (uint64_t)t[k] + c;
        t[k] = (uint32_t)uv;
        t[k + 1] = (uint32_t)(uv >> 32);

        m = t[0] * n0inv;
        uv = (uint64_t)t[0] + (uint64_t)m * n[0];
        c = uv >> 32;
        for (j = 1; j < k; ++j) {
            uv = (uint64_t)t[j] + (uint64_t)m * n[j] + c;
            t[j - 1] = (uint32_t)uv;
            c = uv >> 32;
        }
        uv = (uint64_t)t[k] + c;
        t[k - 1] = (uint32_t)uv;
        c = uv >> 32;
        t[k] = t[k + 1] + (uint32_t)c;
    }
    /* t < 2n: one conditional subtraction */
    if (t[k] != 0 || bn_cmp(t, n, k) >= 0) {
        uint32_t tmp[LIMBS_MAX];
        zd_memcpy(tmp, t, k * sizeof(uint32_t));
        bn_sub(tmp, n, k);
        zd_memcpy(r, tmp, k * sizeof(uint32_t));
    } else {
        zd_memcpy(r, t, k * sizeof(uint32_t));
    }
}

/* -n^-1 mod 2^32 for odd n0 by Newton iteration */
static uint32_t neg_inv32(uint32_t n0) {
    uint32_t x = n0; /* correct to 3 bits */
    unsigned i;
    for (i = 0; i < 5; ++i)
        x *= 2u - n0 * x;
    return (uint32_t)(0u - x);
}

/* R^2 mod n where R = 2^(32k): start from 1, double 64k times mod n */
static void r2_mod_n(uint32_t *r2, const uint32_t *n, unsigned k) {
    uint32_t x[LIMBS_MAX + 1];
    unsigned step, i;
    zd_memset(x, 0, sizeof(x));
    x[0] = 1;
    for (step = 0; step < 64u * k; ++step) {
        uint32_t carry = 0;
        for (i = 0; i <= k; ++i) {
            uint32_t next = (x[i] >> 31);
            x[i] = (x[i] << 1) | carry;
            carry = next;
        }
        /* x may now be >= n (possibly with the extra limb set) */
        if (x[k] != 0 || bn_cmp(x, n, k) >= 0) {
            /* the borrow comes out of the extra top limb, which clears it */
            uint32_t borrow = bn_sub(x, n, k);
            x[k] -= borrow;
        }
    }
    zd_memcpy(r2, x, k * sizeof(uint32_t));
}

/* out = base^e mod n, base < n. */
static void modexp(uint32_t *out, const uint32_t *base, const uint8_t *e,
                   unsigned e_len, const uint32_t *n, unsigned k) {
    uint32_t r2[LIMBS_MAX], base_m[LIMBS_MAX], acc[LIMBS_MAX], one[LIMBS_MAX];
    uint32_t n0inv = neg_inv32(n[0]);
    unsigned byte_i, bit;
    zd_memset(one, 0, sizeof(one));
    one[0] = 1;
    r2_mod_n(r2, n, k);
    mont_mul(base_m, base, r2, n, k, n0inv); /* base * R mod n */
    /* acc = R mod n = mont(1, R^2) */
    mont_mul(acc, one, r2, n, k, n0inv);
    for (byte_i = 0; byte_i < e_len; ++byte_i) {
        for (bit = 8; bit-- > 0;) {
            mont_mul(acc, acc, acc, n, k, n0inv);
            if ((e[byte_i] >> bit) & 1)
                mont_mul(acc, acc, base_m, n, k, n0inv);
        }
    }
    /* leave Montgomery form */
    mont_mul(out, acc, one, n, k, n0inv);
    zd_memset(r2, 0, sizeof(r2));
    zd_memset(base_m, 0, sizeof(base_m));
    zd_memset(acc, 0, sizeof(acc));
}

/* Computes EM = sig^e mod n as k_bytes big-endian bytes. */
static int rsa_public_op(const struct zrsa_pub *pub, const uint8_t *sig,
                         size_t sig_len, uint8_t *em, size_t em_len) {
    struct bn n, s, res;
    unsigned k = (pub->n_len + 3) / 4;
    unsigned i;
    if (sig_len != pub->n_len)
        return -ZD_EINVAL;
    if (bn_from_be(&n, pub->n, pub->n_len, k) != 0)
        return -ZD_EINVAL;
    if (bn_from_be(&s, sig, sig_len, k) != 0)
        return -ZD_EINVAL;
    /* RFC 8017 section 5.2.2: signature representative must be < n */
    if (bn_cmp(s.w, n.w, k) >= 0)
        return -ZD_EPERM;
    modexp(res.w, s.w, pub->e, pub->e_len, n.w, k);
    res.k = k;
    for (i = 0; i < LIMBS_MAX; ++i) {
        if (i >= k)
            res.w[i] = 0;
    }
    bn_to_be(&res, em, em_len);
    zd_memset(&s, 0, sizeof(s));
    return 0;
}

int zrsa_pub_init(struct zrsa_pub *pub, const uint8_t *n, size_t n_len,
                  const uint8_t *e, size_t e_len) {
    size_t i = 0;
    if (!pub || !n || !e)
        return -ZD_EINVAL;
    while (i < n_len && n[i] == 0)
        ++i;
    n_len -= i;
    n += i;
    if (n_len == 0 || n_len > ZRSA_MAX_MODULUS_BYTES)
        return -ZD_EINVAL;
    if ((n[n_len - 1] & 1) == 0)
        return -ZD_EINVAL; /* RSA moduli are odd; Montgomery needs it */
    i = 0;
    while (i < e_len && e[i] == 0)
        ++i;
    e_len -= i;
    e += i;
    if (e_len == 0 || e_len > ZRSA_MAX_EXP_BYTES)
        return -ZD_EINVAL;
    zd_memset(pub, 0, sizeof(*pub));
    zd_memcpy(pub->n, n, n_len);
    pub->n_len = (uint32_t)n_len;
    zd_memcpy(pub->e, e, e_len);
    pub->e_len = (uint32_t)e_len;
    return 0;
}

/* DigestInfo prefixes (RFC 8017 section 9.2 note 1) */
static const uint8_t SHA256_DI[19] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60,
                                      0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                                      0x01, 0x05, 0x00, 0x04, 0x20};
static const uint8_t SHA384_DI[19] = {0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60,
                                      0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                                      0x02, 0x05, 0x00, 0x04, 0x30};

/* hash id by digest length: 32 -> SHA-256, 48 -> SHA-384 */
static int hid_of(size_t digest_len) {
    if (digest_len == 32)
        return 256;
    if (digest_len == 48)
        return 384;
    return 0;
}

static void hash_of(int hid, const uint8_t *d, size_t n, uint8_t *out) {
    if (hid == 384)
        zsha384_hash(d, n, out);
    else
        zsha256_hash(d, n, out);
}

int zrsa_verify_pkcs1(const struct zrsa_pub *pub, const uint8_t *sig,
                      size_t sig_len, const uint8_t *digest,
                      size_t digest_len) {
    uint8_t em[ZRSA_MAX_MODULUS_BYTES], want[ZRSA_MAX_MODULUS_BYTES];
    const uint8_t *di;
    size_t k, ps, i;
    int rc, hid;
    if (!pub || !sig || !digest || pub->n_len == 0)
        return -ZD_EINVAL;
    hid = hid_of(digest_len);
    if (!hid)
        return -ZD_EINVAL;
    di = hid == 384 ? SHA384_DI : SHA256_DI;
    k = pub->n_len;
    if (k < 11 + 19 + digest_len)
        return -ZD_EINVAL;
    rc = rsa_public_op(pub, sig, sig_len, em, k);
    if (rc)
        return rc;
    /* EM = 0x00 || 0x01 || PS (0xff..) || 0x00 || DigestInfo */
    ps = k - 3 - 19 - digest_len;
    want[0] = 0x00;
    want[1] = 0x01;
    for (i = 0; i < ps; ++i)
        want[2 + i] = 0xff;
    want[2 + ps] = 0x00;
    zd_memcpy(want + 3 + ps, di, 19);
    zd_memcpy(want + 3 + ps + 19, digest, digest_len);
    return zd_memcmp(em, want, k) == 0 ? 0 : -ZD_EPERM;
}

int zrsa_verify_pkcs1_sha256(const struct zrsa_pub *pub, const uint8_t *sig,
                             size_t sig_len, const uint8_t digest[32]) {
    return zrsa_verify_pkcs1(pub, sig, sig_len, digest, 32);
}

/* MGF1 with SHA-256 or SHA-384 (RFC 8017 appendix B.2.1) */
static void mgf1_gen(int hid, const uint8_t *seed, size_t seed_len,
                     uint8_t *mask, size_t mask_len) {
    uint32_t counter = 0;
    size_t done = 0, hl = hid == 384 ? 48 : 32;
    while (done < mask_len) {
        uint8_t c[4], h[48];
        size_t take = mask_len - done < hl ? mask_len - done : hl;
        c[0] = (uint8_t)(counter >> 24);
        c[1] = (uint8_t)(counter >> 16);
        c[2] = (uint8_t)(counter >> 8);
        c[3] = (uint8_t)counter;
        {
            uint8_t buf[ZRSA_MAX_MODULUS_BYTES + 4];
            if (seed_len > ZRSA_MAX_MODULUS_BYTES)
                return;
            zd_memcpy(buf, seed, seed_len);
            zd_memcpy(buf + seed_len, c, 4);
            hash_of(hid, buf, seed_len + 4, h);
        }
        zd_memcpy(mask + done, h, take);
        done += take;
        ++counter;
    }
}

int zrsa_verify_pss(const struct zrsa_pub *pub, const uint8_t *sig,
                    size_t sig_len, const uint8_t *digest, size_t digest_len,
                    size_t salt_len) {
    uint8_t em[ZRSA_MAX_MODULUS_BYTES];
    uint8_t db[ZRSA_MAX_MODULUS_BYTES];
    uint8_t mprime_h[48];
    uint8_t mprime[8 + 48 + 64];
    uint8_t *masked_db, *h;
    size_t k, em_len, db_len, top_bits, i, hl;
    unsigned em_bits;
    int rc, hid;

    if (!pub || !sig || !digest || pub->n_len == 0)
        return -ZD_EINVAL;
    hid = hid_of(digest_len);
    if (!hid)
        return -ZD_EINVAL;
    hl = digest_len;
    if (salt_len > 64)
        return -ZD_EINVAL;
    k = pub->n_len;
    /* modBits = bit length of n; emBits = modBits - 1 (RFC 8017 9.1.2) */
    {
        uint8_t top = pub->n[0];
        unsigned bits = 0;
        while (top) {
            ++bits;
            top >>= 1;
        }
        em_bits = (unsigned)(8 * (k - 1) + bits - 1);
    }
    em_len = (em_bits + 7) / 8;
    if (em_len < hl + salt_len + 2)
        return -ZD_EINVAL;
    rc = rsa_public_op(pub, sig, sig_len, em, k);
    if (rc)
        return rc;
    /* EM is the low em_len bytes of the k-byte value */
    for (i = 0; i + em_len < k; ++i) {
        if (em[i] != 0)
            return -ZD_EPERM;
    }
    {
        uint8_t *emp = em + (k - em_len);
        if (emp[em_len - 1] != 0xbc)
            return -ZD_EPERM;
        db_len = em_len - hl - 1;
        masked_db = emp;
        h = emp + db_len;
        top_bits = 8 * em_len - em_bits;
        if (masked_db[0] & (uint8_t)~(0xffu >> top_bits))
            return -ZD_EPERM;
        mgf1_gen(hid, h, hl, db, db_len);
        for (i = 0; i < db_len; ++i)
            db[i] ^= masked_db[i];
        db[0] &= (uint8_t)(0xffu >> top_bits);
        /* DB = PS (zeros) || 0x01 || salt */
        for (i = 0; i + salt_len + 1 < db_len; ++i) {
            if (db[i] != 0)
                return -ZD_EPERM;
        }
        if (db[db_len - salt_len - 1] != 0x01)
            return -ZD_EPERM;
        /* M' = 0^8 || mHash || salt ; H' = Hash(M') */
        zd_memset(mprime, 0, 8);
        zd_memcpy(mprime + 8, digest, hl);
        zd_memcpy(mprime + 8 + hl, db + db_len - salt_len, salt_len);
        hash_of(hid, mprime, 8 + hl + salt_len, mprime_h);
        if (zd_memcmp(mprime_h, h, hl) != 0)
            return -ZD_EPERM;
    }
    return 0;
}

int zrsa_verify_pss_sha256(const struct zrsa_pub *pub, const uint8_t *sig,
                           size_t sig_len, const uint8_t digest[32],
                           size_t salt_len) {
    return zrsa_verify_pss(pub, sig, sig_len, digest, 32, salt_len);
}
