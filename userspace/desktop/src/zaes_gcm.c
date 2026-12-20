/* AES-GCM per NIST SP 800-38D.  See zaes_gcm.h. */

#include <zeroos/desktop/zaes_gcm.h>

/* Z = X * Y in GF(2^128), SP 800-38D Algorithm 1.  Bits are MSB-first across
 * the 16 bytes, as the spec defines.  The conditional XORs use masks, not
 * branches on secret bits. */
static void gf_mult(const uint8_t x_in[16], const uint8_t y[16], uint8_t z[16]) {
    uint8_t v[16], x[16];
    unsigned i, j;
    /* x may alias z (ghash_absorb calls gf_mult(y, h, y)); copy it first. */
    zd_memcpy(x, x_in, 16);
    zd_memset(z, 0, 16);
    zd_memcpy(v, y, 16);
    for (i = 0; i < 16; ++i) {
        for (j = 0; j < 8; ++j) {
            uint8_t xbit = (uint8_t)(0u - ((x[i] >> (7 - j)) & 1u)); /* 0x00/0xff */
            unsigned k;
            uint8_t lsb_mask;
            for (k = 0; k < 16; ++k)
                z[k] ^= (uint8_t)(v[k] & xbit);
            /* V = V >> 1, with R = 0xe1 || 0^120 xored in when V's LSB was 1 */
            lsb_mask = (uint8_t)(0u - (v[15] & 1u));
            for (k = 15; k > 0; --k)
                v[k] = (uint8_t)((v[k] >> 1) | ((v[k - 1] & 1u) << 7));
            v[0] = (uint8_t)(v[0] >> 1);
            v[0] ^= (uint8_t)(0xe1 & lsb_mask);
        }
    }
}

/* GHASH_H over a buffer, zero-padding the final partial block. */
static void ghash_absorb(const uint8_t h[16], uint8_t y[16], const uint8_t *data,
                         size_t len) {
    uint8_t blk[16];
    size_t off = 0;
    while (off < len) {
        size_t take = len - off < 16 ? len - off : 16;
        unsigned i;
        zd_memset(blk, 0, 16);
        zd_memcpy(blk, data + off, take);
        for (i = 0; i < 16; ++i)
            y[i] ^= blk[i];
        gf_mult(y, h, y);
        off += take;
    }
}

static void put64(uint8_t *p, uint64_t v) {
    unsigned i;
    for (i = 0; i < 8; ++i)
        p[i] = (uint8_t)(v >> (56 - 8 * i));
}

/* inc32: increment the rightmost 32 bits, modulo 2^32 */
static void inc32(uint8_t ctr[16]) {
    unsigned i;
    for (i = 16; i-- > 12;) {
        ctr[i] = (uint8_t)(ctr[i] + 1);
        if (ctr[i])
            break;
    }
}

/* GCTR_K(ICB, X): XOR the keystream starting at ICB into out (in-place ok). */
static void gctr(const struct zaes_key *key, const uint8_t icb[16],
                 const uint8_t *in, size_t len, uint8_t *out) {
    uint8_t ctr[16], ks[16];
    size_t off = 0;
    zd_memcpy(ctr, icb, 16);
    while (off < len) {
        size_t take = len - off < 16 ? len - off : 16;
        size_t i;
        zaes_encrypt_block(key, ctr, ks);
        for (i = 0; i < take; ++i)
            out[off + i] = (uint8_t)(in[off + i] ^ ks[i]);
        inc32(ctr);
        off += take;
    }
    zd_memset(ks, 0, sizeof(ks));
}

/* Derives H, J0 and the tag mask S-block for this (key, iv). */
static int gcm_setup(const struct zaes_key *key, const uint8_t *iv, size_t iv_len,
                     uint8_t h[16], uint8_t j0[16]) {
    uint8_t zero[16];
    zd_memset(zero, 0, 16);
    zaes_encrypt_block(key, zero, h);
    if (iv_len == 12) {
        zd_memcpy(j0, iv, 12);
        j0[12] = 0;
        j0[13] = 0;
        j0[14] = 0;
        j0[15] = 1;
    } else {
        /* J0 = GHASH_H(IV || 0^(s+64) || [len(IV)]64), SP 800-38D 7.1 step 2 */
        uint8_t y[16], lenblk[16];
        zd_memset(y, 0, 16);
        ghash_absorb(h, y, iv, iv_len);
        zd_memset(lenblk, 0, 16);
        put64(lenblk + 8, (uint64_t)iv_len * 8u);
        ghash_absorb(h, y, lenblk, 16);
        zd_memcpy(j0, y, 16);
    }
    return 0;
}

/* Tag = MSB_t(GCTR(J0, GHASH_H(A || C || [len(A)]64 || [len(C)]64))) */
static void gcm_tag(const struct zaes_key *key, const uint8_t h[16],
                    const uint8_t j0[16], const uint8_t *aad, size_t aad_len,
                    const uint8_t *ct, size_t ct_len, uint8_t tag[ZGCM_TAG]) {
    uint8_t y[16], lenblk[16], s[16];
    zd_memset(y, 0, 16);
    ghash_absorb(h, y, aad, aad_len);
    ghash_absorb(h, y, ct, ct_len);
    zd_memset(lenblk, 0, 16);
    put64(lenblk, (uint64_t)aad_len * 8u);
    put64(lenblk + 8, (uint64_t)ct_len * 8u);
    ghash_absorb(h, y, lenblk, 16);
    gctr(key, j0, y, 16, s);
    zd_memcpy(tag, s, ZGCM_TAG);
}

static int args_ok(size_t iv_len, size_t aad_len, size_t data_len) {
    if (iv_len == 0)
        return 0;
    if ((uint64_t)data_len > ZGCM_MAX_BYTES)
        return 0;
    if ((uint64_t)aad_len > ZGCM_MAX_BYTES)
        return 0;
    return 1;
}

int zgcm_seal(const struct zaes_key *key, const uint8_t *iv, size_t iv_len,
              const uint8_t *aad, size_t aad_len, const uint8_t *pt,
              size_t pt_len, uint8_t *ct, uint8_t tag[ZGCM_TAG]) {
    uint8_t h[16], j0[16], icb[16];
    if (!key || !iv || !tag || (!ct && pt_len) || (!pt && pt_len) ||
        (!aad && aad_len) || !args_ok(iv_len, aad_len, pt_len))
        return -ZD_EINVAL;
    gcm_setup(key, iv, iv_len, h, j0);
    zd_memcpy(icb, j0, 16);
    inc32(icb);
    gctr(key, icb, pt, pt_len, ct);
    gcm_tag(key, h, j0, aad, aad_len, ct, pt_len, tag);
    zd_memset(h, 0, sizeof(h));
    zd_memset(j0, 0, sizeof(j0));
    return 0;
}

int zgcm_open(const struct zaes_key *key, const uint8_t *iv, size_t iv_len,
              const uint8_t *aad, size_t aad_len, const uint8_t *ct,
              size_t ct_len, const uint8_t tag[ZGCM_TAG], uint8_t *pt) {
    uint8_t h[16], j0[16], icb[16], want[ZGCM_TAG];
    uint8_t diff = 0;
    unsigned i;
    if (!key || !iv || !tag || (!ct && ct_len) || (!pt && ct_len) ||
        (!aad && aad_len) || !args_ok(iv_len, aad_len, ct_len))
        return -ZD_EINVAL;
    gcm_setup(key, iv, iv_len, h, j0);
    gcm_tag(key, h, j0, aad, aad_len, ct, ct_len, want);
    /* constant-time compare: accumulate all byte differences */
    for (i = 0; i < ZGCM_TAG; ++i)
        diff |= (uint8_t)(want[i] ^ tag[i]);
    if (diff) {
        zd_memset(h, 0, sizeof(h));
        zd_memset(j0, 0, sizeof(j0));
        return -ZD_EPERM;
    }
    zd_memcpy(icb, j0, 16);
    inc32(icb);
    gctr(key, icb, ct, ct_len, pt);
    zd_memset(h, 0, sizeof(h));
    zd_memset(j0, 0, sizeof(j0));
    return 0;
}
