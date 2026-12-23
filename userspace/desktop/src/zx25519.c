/* X25519 (RFC 7748).  Field arithmetic follows the radix-2^16 signed-limb
 * layout: each limb is kept in roughly [-2^16, 2^16) after carry passes.
 * See zx25519.h for the contract. */

#include <zeroos/desktop/zx25519.h>

typedef int64_t gf[16];

static const gf GF_121665 = {0xDB41, 1};
static const uint8_t BASE_U[ZX25519_LEN] = {9};

/* Propagate carries so every limb is back in 16-bit range; the top carry
 * wraps around multiplied by 38 (2^256 = 38 mod p). */
static void car25519(gf o) {
    int i;
    int64_t c;
    for (i = 0; i < 16; ++i) {
        o[i] += (int64_t)1 << 16;
        c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

/* Constant-time conditional swap of p and q when b == 1. */
static void sel25519(gf p, gf q, int b) {
    int64_t t, c = ~((int64_t)b - 1);
    int i;
    for (i = 0; i < 16; ++i) {
        t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

/* Fully reduce mod p and serialise little-endian. */
static void pack25519(uint8_t *o, const gf n) {
    int i, j, b;
    gf m, t;
    for (i = 0; i < 16; ++i)
        t[i] = n[i];
    car25519(t);
    car25519(t);
    car25519(t);
    for (j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xffed;
        for (i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel25519(t, m, 1 - b);
    }
    for (i = 0; i < 16; ++i) {
        o[2 * i] = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void unpack25519(gf o, const uint8_t *n) {
    int i;
    for (i = 0; i < 16; ++i)
        o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff; /* bit 255 is ignored (RFC 7748 section 5) */
}

static void gf_add(gf o, const gf a, const gf b) {
    int i;
    for (i = 0; i < 16; ++i)
        o[i] = a[i] + b[i];
}

static void gf_sub(gf o, const gf a, const gf b) {
    int i;
    for (i = 0; i < 16; ++i)
        o[i] = a[i] - b[i];
}

static void gf_mul(gf o, const gf a, const gf b) {
    int64_t t[31];
    int i, j;
    for (i = 0; i < 31; ++i)
        t[i] = 0;
    for (i = 0; i < 16; ++i)
        for (j = 0; j < 16; ++j)
            t[i + j] += a[i] * b[j];
    /* 2^256 == 38 (mod p) */
    for (i = 0; i < 15; ++i)
        t[i] += 38 * t[i + 16];
    for (i = 0; i < 16; ++i)
        o[i] = t[i];
    car25519(o);
    car25519(o);
}

static void gf_sq(gf o, const gf a) {
    gf_mul(o, a, a);
}

/* o = i^(p-2) = i^-1 (mod p), by the fixed addition chain of the exponent
 * p-2 = 2^255 - 21: square every step, multiply except at bits 2 and 4. */
static void gf_inv(gf o, const gf i) {
    gf c;
    int a;
    for (a = 0; a < 16; ++a)
        c[a] = i[a];
    for (a = 253; a >= 0; --a) {
        gf_sq(c, c);
        if (a != 2 && a != 4)
            gf_mul(c, c, i);
    }
    for (a = 0; a < 16; ++a)
        o[a] = c[a];
}

static int scalarmult(uint8_t q[ZX25519_LEN], const uint8_t n[ZX25519_LEN],
                      const uint8_t p[ZX25519_LEN]) {
    uint8_t z[32];
    gf x, a, b, c, d, e, f;
    int i, r;
    unsigned acc = 0;

    for (i = 0; i < 32; ++i)
        z[i] = n[i];
    z[31] = (uint8_t)((z[31] & 127) | 64); /* RFC 7748 clamping */
    z[0] = (uint8_t)(z[0] & 248);

    unpack25519(x, p);
    for (i = 0; i < 16; ++i) {
        b[i] = x[i];
        a[i] = c[i] = d[i] = 0;
    }
    a[0] = d[0] = 1;

    for (i = 254; i >= 0; --i) {
        r = (z[i >> 3] >> (i & 7)) & 1;
        sel25519(a, b, r);
        sel25519(c, d, r);
        gf_add(e, a, c);
        gf_sub(a, a, c);
        gf_add(c, b, d);
        gf_sub(b, b, d);
        gf_sq(d, e);
        gf_sq(f, a);
        gf_mul(a, c, a);
        gf_mul(c, b, e);
        gf_add(e, a, c);
        gf_sub(a, a, c);
        gf_sq(b, a);
        gf_sub(c, d, f);
        gf_mul(a, c, GF_121665);
        gf_add(a, a, d);
        gf_mul(c, c, a);
        gf_mul(a, d, f);
        gf_mul(d, b, x);
        gf_sq(b, e);
        sel25519(a, b, r);
        sel25519(c, d, r);
    }
    gf_inv(c, c);
    gf_mul(a, a, c);
    pack25519(q, a);

    for (i = 0; i < 32; ++i)
        acc |= q[i];
    zd_memset(z, 0, sizeof(z));
    /* all-zero shared secret means a low-order peer point: reject */
    return acc == 0 ? -ZD_EINVAL : 0;
}

int zx25519(uint8_t out[ZX25519_LEN], const uint8_t scalar[ZX25519_LEN],
            const uint8_t u[ZX25519_LEN]) {
    if (!out || !scalar || !u)
        return -ZD_EINVAL;
    return scalarmult(out, scalar, u);
}

int zx25519_base(uint8_t out[ZX25519_LEN], const uint8_t scalar[ZX25519_LEN]) {
    if (!out || !scalar)
        return -ZD_EINVAL;
    return scalarmult(out, scalar, BASE_U);
}
