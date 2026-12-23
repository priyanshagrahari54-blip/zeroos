/* ECDSA P-384 (secp384r1) verification.  See zecdsa.h.
 *
 * Same design as the P-256 code in zecdsa.c, widened to 12 x 32-bit
 * limbs: Montgomery CIOS arithmetic, Jacobian coordinates, verification
 * only (public data, so variable-time scalar multiplication is fine).
 * P-384 chains are used by Let's Encrypt (E1/E2 under ISRG Root X2),
 * Google Trust Services and many modern CAs — without this verifier
 * those sites refuse the TLS handshake.
 *
 * FIPS 186-4 / SEC 1 constants; regression-tested against
 * openssl-generated signatures by tools/zwbrowser_test.c and the
 * local TLS matrix. */

#include <zeroos/desktop/zecdsa.h>

typedef uint32_t fe[12]; /* little-endian 32-bit limbs */

/* p = 2^384 - 2^128 - 2^96 + 2^32 - 1 (FIPS 186-4 D.1.2.4) */
static const fe P384_MOD = {0xffffffffu, 0x00000000u, 0x00000000u, 0xffffffffu,
                            0xfffffffeu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
                            0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu};
/* n: order of the base point */
static const fe N384_MOD = {0xccc52973u, 0xecec196au, 0x48b0a77au, 0x581a0db2u,
                            0xf4372ddfu, 0xc7634d81u, 0xffffffffu, 0xffffffffu,
                            0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu};
/* b, Gx, Gy in big-endian byte form */
static const uint8_t B384_BE[48] = {
    0xb3, 0x31, 0x2f, 0xa7, 0xe2, 0x3e, 0xe7, 0xe4, 0x98, 0x8e, 0x05, 0x6b,
    0xe3, 0xf8, 0x2d, 0x19, 0x18, 0x1d, 0x9c, 0x6e, 0xfe, 0x81, 0x41, 0x12,
    0x03, 0x14, 0x08, 0x8f, 0x50, 0x13, 0x87, 0x5a, 0xc6, 0x56, 0x39, 0x8d,
    0x8a, 0x2e, 0xd1, 0x9d, 0x2a, 0x85, 0xc8, 0xed, 0xd3, 0xec, 0x2a, 0xef};
static const uint8_t GX384_BE[48] = {
    0xaa, 0x87, 0xca, 0x22, 0xbe, 0x8b, 0x05, 0x37, 0x8e, 0xb1, 0xc7, 0x1e,
    0xf3, 0x20, 0xad, 0x74, 0x6e, 0x1d, 0x3b, 0x62, 0x8b, 0xa7, 0x9b, 0x98,
    0x59, 0xf7, 0x41, 0xe0, 0x82, 0x54, 0x2a, 0x38, 0x55, 0x02, 0xf2, 0x5d,
    0xbf, 0x55, 0x29, 0x6c, 0x3a, 0x54, 0x5e, 0x38, 0x72, 0x76, 0x0a, 0xb7};
static const uint8_t GY384_BE[48] = {
    0x36, 0x17, 0xde, 0x4a, 0x96, 0x26, 0x2c, 0x6f, 0x5d, 0x9e, 0x98, 0xbf,
    0x92, 0x92, 0xdc, 0x29, 0xf8, 0xf4, 0x1d, 0xbd, 0x28, 0x9a, 0x14, 0x7c,
    0xe9, 0xda, 0x31, 0x13, 0xb5, 0xf0, 0xb8, 0xc0, 0x0a, 0x60, 0xb1, 0xce,
    0x1d, 0x7e, 0x81, 0x9d, 0x7a, 0x43, 0x1d, 0x7c, 0x90, 0xea, 0x0e, 0x5f};

static void be_to_fe(fe r, const uint8_t b[48]) {
    uint32_t i;
    for (i = 0; i < 12; ++i)
        r[i] = ((uint32_t)b[47 - 4 * i]) | ((uint32_t)b[46 - 4 * i] << 8) |
               ((uint32_t)b[45 - 4 * i] << 16) | ((uint32_t)b[44 - 4 * i] << 24);
}

static void fe_to_be(uint8_t b[48], const fe a) {
    uint32_t i;
    for (i = 0; i < 12; ++i) {
        b[47 - 4 * i] = (uint8_t)a[i];
        b[46 - 4 * i] = (uint8_t)(a[i] >> 8);
        b[45 - 4 * i] = (uint8_t)(a[i] >> 16);
        b[44 - 4 * i] = (uint8_t)(a[i] >> 24);
    }
}

static int fe_is_zero(const fe a) {
    uint32_t i, acc = 0;
    for (i = 0; i < 12; ++i)
        acc |= a[i];
    return acc == 0;
}

static int fe_cmp(const fe a, const fe b) {
    int i;
    for (i = 11; i >= 0; --i) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

static uint32_t fe_sub_raw(fe r, const fe a, const fe b) {
    uint64_t borrow = 0;
    uint32_t i;
    for (i = 0; i < 12; ++i) {
        uint64_t d = (uint64_t)a[i] - b[i] - borrow;
        r[i] = (uint32_t)d;
        borrow = (d >> 63) & 1;
    }
    return (uint32_t)borrow;
}

static uint32_t fe_add_raw(fe r, const fe a, const fe b) {
    uint64_t carry = 0;
    uint32_t i;
    for (i = 0; i < 12; ++i) {
        uint64_t s = (uint64_t)a[i] + b[i] + carry;
        r[i] = (uint32_t)s;
        carry = s >> 32;
    }
    return (uint32_t)carry;
}

struct field {
    fe m;
    uint32_t minv;
    fe r2;
};

static void fadd(const struct field *F, fe r, const fe a, const fe b) {
    fe t;
    uint32_t c = fe_add_raw(t, a, b);
    if (c || fe_cmp(t, F->m) >= 0)
        fe_sub_raw(t, t, F->m);
    zd_memcpy(r, t, sizeof(fe));
}

static void fsub(const struct field *F, fe r, const fe a, const fe b) {
    fe t;
    if (fe_sub_raw(t, a, b))
        fe_add_raw(t, t, F->m);
    zd_memcpy(r, t, sizeof(fe));
}

/* Montgomery product: r = a * b * R^-1 mod m (CIOS), 12 limbs. */
static void fmul(const struct field *F, fe r, const fe a, const fe b) {
    uint32_t t[14] = {0};
    uint32_t i, j;
    for (i = 0; i < 12; ++i) {
        uint64_t s, carry = 0;
        uint32_t u;
        for (j = 0; j < 12; ++j) {
            s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + carry;
            t[j] = (uint32_t)s;
            carry = s >> 32;
        }
        s = (uint64_t)t[12] + carry;
        t[12] = (uint32_t)s;
        t[13] = (uint32_t)(s >> 32);
        u = t[0] * F->minv;
        s = (uint64_t)t[0] + (uint64_t)u * F->m[0];
        carry = s >> 32;
        for (j = 1; j < 12; ++j) {
            s = (uint64_t)t[j] + (uint64_t)u * F->m[j] + carry;
            t[j - 1] = (uint32_t)s;
            carry = s >> 32;
        }
        s = (uint64_t)t[12] + carry;
        t[11] = (uint32_t)s;
        carry = s >> 32;
        t[12] = t[13] + (uint32_t)carry;
        t[13] = 0;
    }
    {
        fe res;
        uint32_t i2;
        for (i2 = 0; i2 < 12; ++i2)
            res[i2] = t[i2];
        if (t[12] || fe_cmp(res, F->m) >= 0)
            fe_sub_raw(res, res, F->m);
        zd_memcpy(r, res, sizeof(fe));
    }
}

static void field_init(struct field *F, const fe m) {
    uint32_t inv, i;
    fe x;
    zd_memcpy(F->m, m, sizeof(fe));
    inv = m[0];
    for (i = 0; i < 5; ++i)
        inv *= 2 - m[0] * inv;
    F->minv = (uint32_t)(0u - inv);
    zd_memset(x, 0, sizeof(fe));
    x[0] = 1;
    for (i = 0; i < 768; ++i) /* R^2 mod m: R = 2^384, double 768 times */
        fadd(F, x, x, x);
    zd_memcpy(F->r2, x, sizeof(fe));
}

static void to_mont(const struct field *F, fe r, const fe a) {
    fmul(F, r, a, F->r2);
}

static void from_mont(const struct field *F, fe r, const fe a) {
    fe one;
    zd_memset(one, 0, sizeof(fe));
    one[0] = 1;
    fmul(F, r, a, one);
}

/* a^(m-2) in Montgomery form: inverse for prime m. */
static void finv(const struct field *F, fe r, const fe a) {
    fe e, acc, base, two, one_m;
    int i, bit;
    zd_memset(two, 0, sizeof(fe));
    two[0] = 2;
    fe_sub_raw(e, F->m, two);
    zd_memset(one_m, 0, sizeof(fe));
    one_m[0] = 1;
    to_mont(F, acc, one_m);
    zd_memcpy(base, a, sizeof(fe));
    for (i = 383; i >= 0; --i) {
        fmul(F, acc, acc, acc);
        bit = (e[i / 32] >> (i % 32)) & 1;
        if (bit)
            fmul(F, acc, acc, base);
    }
    zd_memcpy(r, acc, sizeof(fe));
}

struct pt {
    fe X, Y, Z;
};

static void pt_double(const struct field *F, struct pt *r, const struct pt *p) {
    fe delta, gamma, beta, alpha, t1, t2, X3, Y3, Z3;
    fmul(F, delta, p->Z, p->Z);
    fmul(F, gamma, p->Y, p->Y);
    fmul(F, beta, p->X, gamma);
    fsub(F, t1, p->X, delta);
    fadd(F, t2, p->X, delta);
    fmul(F, alpha, t1, t2);
    fadd(F, t1, alpha, alpha);
    fadd(F, alpha, t1, alpha);
    fmul(F, t1, alpha, alpha);
    fadd(F, t2, beta, beta);
    fadd(F, t2, t2, t2);
    fadd(F, t2, t2, t2);
    fsub(F, X3, t1, t2);
    fadd(F, t1, p->Y, p->Z);
    fmul(F, t1, t1, t1);
    fsub(F, t1, t1, gamma);
    fsub(F, Z3, t1, delta);
    fadd(F, t1, beta, beta);
    fadd(F, t1, t1, t1);
    fsub(F, t1, t1, X3);
    fmul(F, t1, alpha, t1);
    fmul(F, t2, gamma, gamma);
    fadd(F, t2, t2, t2);
    fadd(F, t2, t2, t2);
    fadd(F, t2, t2, t2);
    fsub(F, Y3, t1, t2);
    zd_memcpy(r->X, X3, sizeof(fe));
    zd_memcpy(r->Y, Y3, sizeof(fe));
    zd_memcpy(r->Z, Z3, sizeof(fe));
}

static void pt_add(const struct field *F, struct pt *r, const struct pt *p,
                   const struct pt *q) {
    fe z1z1, z2z2, u1, u2, s1, s2, h, rr, i_, j, v, t1, X3, Y3, Z3;
    if (fe_is_zero(p->Z)) {
        *r = *q;
        return;
    }
    if (fe_is_zero(q->Z)) {
        *r = *p;
        return;
    }
    fmul(F, z1z1, p->Z, p->Z);
    fmul(F, z2z2, q->Z, q->Z);
    fmul(F, u1, p->X, z2z2);
    fmul(F, u2, q->X, z1z1);
    fmul(F, t1, q->Z, z2z2);
    fmul(F, s1, p->Y, t1);
    fmul(F, t1, p->Z, z1z1);
    fmul(F, s2, q->Y, t1);
    fsub(F, h, u2, u1);
    fsub(F, rr, s2, s1);
    fadd(F, rr, rr, rr);
    if (fe_is_zero(h)) {
        if (fe_is_zero(rr)) {
            pt_double(F, r, p);
        } else {
            zd_memset(r, 0, sizeof(*r));
        }
        return;
    }
    fadd(F, t1, h, h);
    fmul(F, i_, t1, t1);
    fmul(F, j, h, i_);
    fmul(F, v, u1, i_);
    fmul(F, t1, rr, rr);
    fsub(F, t1, t1, j);
    fadd(F, X3, v, v);
    fsub(F, X3, t1, X3);
    fsub(F, t1, v, X3);
    fmul(F, t1, rr, t1);
    fmul(F, Y3, s1, j);
    fadd(F, Y3, Y3, Y3);
    fsub(F, Y3, t1, Y3);
    fadd(F, t1, p->Z, q->Z);
    fmul(F, t1, t1, t1);
    fsub(F, t1, t1, z1z1);
    fsub(F, t1, t1, z2z2);
    fmul(F, Z3, t1, h);
    zd_memcpy(r->X, X3, sizeof(fe));
    zd_memcpy(r->Y, Y3, sizeof(fe));
    zd_memcpy(r->Z, Z3, sizeof(fe));
}

/* r = k * p, k as 48 big-endian bytes. */
static void pt_mul(const struct field *F, struct pt *r, const uint8_t k[48],
                   const struct pt *p) {
    struct pt acc;
    int i, bit;
    zd_memset(&acc, 0, sizeof(acc));
    for (i = 0; i < 384; ++i) {
        bit = (k[i / 8] >> (7 - (i % 8))) & 1;
        pt_double(F, &acc, &acc);
        if (bit)
            pt_add(F, &acc, &acc, p);
    }
    *r = acc;
}

/* Build the 48-byte big-endian z = leftmost 384 bits of digest (SEC 1
 * section 4.1.4: truncate, or left-pad when the digest is shorter). */
static void digest_to_z(const uint8_t *digest, uint32_t digest_len,
                        uint8_t z[48]) {
    zd_memset(z, 0, 48);
    if (digest_len >= 48) {
        zd_memcpy(z, digest, 48);
    } else {
        zd_memcpy(z + (48 - digest_len), digest, digest_len);
    }
}

int zecdsa_p384_verify(const uint8_t pub_x[48], const uint8_t pub_y[48],
                       const uint8_t *digest, uint32_t digest_len,
                       const uint8_t r_be[48], const uint8_t s_be[48]) {
    struct field FP, FN;
    fe x, y, lhs, rhs, b, t, rr, ss, e, w, u1, u2, one_m, zi, zi2, ax, rmod;
    uint8_t u1b[48], u2b[48], zb[48];
    struct pt Q, G, P1, P2, R;
    fe one_plain = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (!pub_x || !pub_y || !digest || digest_len == 0 || !r_be || !s_be)
        return -ZD_EINVAL;

    field_init(&FP, P384_MOD);
    field_init(&FN, N384_MOD);

    be_to_fe(x, pub_x);
    be_to_fe(y, pub_y);
    if (fe_cmp(x, FP.m) >= 0 || fe_cmp(y, FP.m) >= 0)
        return -ZD_EINVAL;
    /* y^2 == x^3 - 3x + b (mod p) */
    to_mont(&FP, x, x);
    to_mont(&FP, y, y);
    fmul(&FP, t, x, x);
    fmul(&FP, lhs, y, y);
    fmul(&FP, rhs, t, x);
    {
        fe three_x;
        fadd(&FP, three_x, x, x);
        fadd(&FP, three_x, three_x, x);
        fsub(&FP, rhs, rhs, three_x);
    }
    be_to_fe(b, B384_BE);
    to_mont(&FP, b, b);
    fadd(&FP, rhs, rhs, b);
    if (fe_cmp(lhs, rhs) != 0)
        return -ZD_EINVAL;

    /* r and s in [1, n-1] */
    be_to_fe(rr, r_be);
    be_to_fe(ss, s_be);
    if (fe_is_zero(rr) || fe_is_zero(ss) || fe_cmp(rr, FN.m) >= 0 ||
        fe_cmp(ss, FN.m) >= 0)
        return -ZD_EPERM;

    /* e = digest truncated to 384 bits, reduced mod n once */
    digest_to_z(digest, digest_len, zb);
    be_to_fe(e, zb);
    if (fe_cmp(e, FN.m) >= 0)
        fe_sub_raw(e, e, FN.m);

    /* w = s^-1 mod n; u1 = e*w; u2 = r*w */
    to_mont(&FN, ss, ss);
    finv(&FN, w, ss);
    to_mont(&FN, e, e);
    to_mont(&FN, rr, rr);
    fmul(&FN, u1, e, w);
    fmul(&FN, u2, rr, w);
    from_mont(&FN, u1, u1);
    from_mont(&FN, u2, u2);
    fe_to_be(u1b, u1);
    fe_to_be(u2b, u2);

    /* R = u1*G + u2*Q */
    to_mont(&FP, one_m, one_plain);
    zd_memcpy(Q.X, x, sizeof(fe));
    zd_memcpy(Q.Y, y, sizeof(fe));
    zd_memcpy(Q.Z, one_m, sizeof(fe));
    be_to_fe(t, GX384_BE);
    to_mont(&FP, G.X, t);
    be_to_fe(t, GY384_BE);
    to_mont(&FP, G.Y, t);
    zd_memcpy(G.Z, one_m, sizeof(fe));

    pt_mul(&FP, &P1, u1b, &G);
    pt_mul(&FP, &P2, u2b, &Q);
    pt_add(&FP, &R, &P1, &P2);
    if (fe_is_zero(R.Z))
        return -ZD_EPERM;

    /* x = X / Z^2; (x mod n) == r */
    finv(&FP, zi, R.Z);
    fmul(&FP, zi2, zi, zi);
    fmul(&FP, ax, R.X, zi2);
    from_mont(&FP, ax, ax);
    zd_memcpy(rmod, ax, sizeof(fe));
    if (fe_cmp(rmod, FN.m) >= 0)
        fe_sub_raw(rmod, rmod, FN.m);
    {
        fe rplain;
        be_to_fe(rplain, r_be);
        if (fe_cmp(rmod, rplain) != 0)
            return -ZD_EPERM;
    }
    return 0;
}

/* Strict DER INTEGER reader for a non-negative value <= 48 significant bytes. */
static int der_int48(const uint8_t *p, uint32_t avail, uint8_t out[48],
                     uint32_t *used) {
    uint32_t len, start;
    if (avail < 2 || p[0] != 0x02)
        return -ZD_EINVAL;
    len = p[1];
    if (len & 0x80)
        return -ZD_EINVAL;
    if (len == 0 || len > avail - 2)
        return -ZD_EINVAL;
    if (p[2] & 0x80)
        return -ZD_EINVAL;
    if (len > 1 && p[2] == 0 && !(p[3] & 0x80))
        return -ZD_EINVAL;
    start = (p[2] == 0 && len > 1) ? 3 : 2;
    if (2 + len - start > 48)
        return -ZD_EINVAL;
    zd_memset(out, 0, 48);
    {
        uint32_t nbytes = 2 + len - start;
        zd_memcpy(out + (48 - nbytes), p + start, nbytes);
    }
    *used = 2 + len;
    return 0;
}

int zecdsa_p384_verify_der(const uint8_t pub_x[48], const uint8_t pub_y[48],
                           const uint8_t *digest, uint32_t digest_len,
                           const uint8_t *der, uint32_t len) {
    uint32_t seq_len, used_r = 0, used_s = 0;
    uint8_t r[48], s[48];
    int rc;
    if (!der || len < 8 || der[0] != 0x30)
        return -ZD_EINVAL;
    seq_len = der[1];
    if (seq_len & 0x80)
        return -ZD_EINVAL;
    if (seq_len != len - 2)
        return -ZD_EINVAL;
    rc = der_int48(der + 2, len - 2, r, &used_r);
    if (rc != 0)
        return rc;
    rc = der_int48(der + 2 + used_r, len - 2 - used_r, s, &used_s);
    if (rc != 0)
        return rc;
    if (2 + used_r + used_s != len)
        return -ZD_EINVAL;
    return zecdsa_p384_verify(pub_x, pub_y, digest, digest_len, r, s);
}
