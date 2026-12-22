/* SHA-256 / HMAC-SHA256 / HKDF.  See zsha.h for the contract.
 *
 * Design: a straight FIPS 180-4 compression function on a 16-word rolling
 * message schedule (64 bytes of W state on the stack).  All byte/word order
 * conversions are explicit big-endian shifts, so the code is portable and
 * has no alignment assumptions.  Loops are bounded by the input length,
 * which the caller owns. */

#include <zeroos/desktop/zsha.h>

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_compress(uint32_t h[8], const uint8_t *blk) {
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, hh;
    unsigned i;

    for (i = 0; i < 16; ++i)
        w[i] = ((uint32_t)blk[4 * i] << 24) | ((uint32_t)blk[4 * i + 1] << 16) |
               ((uint32_t)blk[4 * i + 2] << 8) | (uint32_t)blk[4 * i + 3];
    for (i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^
                      (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^
                      (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = h[0]; b = h[1]; c = h[2]; d = h[3];
    e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void zsha256_init(struct zsha256 *ctx) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                   0xa54ff53a, 0x510e527f, 0x9b05688c,
                                   0x1f83d9ab, 0x5be0cd19};
    unsigned i;
    for (i = 0; i < 8; ++i)
        ctx->h[i] = iv[i];
    ctx->block_len = 0;
    ctx->total_len = 0;
}

void zsha256_update(struct zsha256 *ctx, const uint8_t *data, size_t len) {
    if (!ctx || (!data && len))
        return;
    ctx->total_len += (uint64_t)len;
    while (len) {
        size_t take = ZSHA256_BLOCK - ctx->block_len;
        if (take > len)
            take = len;
        zd_memcpy(ctx->block + ctx->block_len, data, take);
        ctx->block_len += (uint32_t)take;
        data += take;
        len -= take;
        if (ctx->block_len == ZSHA256_BLOCK) {
            sha256_compress(ctx->h, ctx->block);
            ctx->block_len = 0;
        }
    }
}

void zsha256_final(struct zsha256 *ctx, uint8_t out[ZSHA256_DIGEST]) {
    uint64_t bits = ctx->total_len * 8u;
    uint8_t pad[ZSHA256_BLOCK * 2];
    size_t pad_len;
    unsigned i;

    zd_memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    /* Pad to 56 mod 64, then the 64-bit big-endian bit length. */
    pad_len = (ctx->block_len < 56) ? (56 - ctx->block_len)
                                    : (120 - ctx->block_len);
    for (i = 0; i < 8; ++i)
        pad[pad_len + i] = (uint8_t)(bits >> (56 - 8 * i));
    zsha256_update(ctx, pad, pad_len + 8);
    /* The update above always ends on a block boundary. */
    for (i = 0; i < 8; ++i) {
        out[4 * i] = (uint8_t)(ctx->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(ctx->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(ctx->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)ctx->h[i];
    }
    zd_memset(ctx, 0, sizeof(*ctx));
}

void zsha256_hash(const uint8_t *data, size_t len, uint8_t out[ZSHA256_DIGEST]) {
    struct zsha256 ctx;
    zsha256_init(&ctx);
    zsha256_update(&ctx, data, len);
    zsha256_final(&ctx, out);
}

void zhmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg,
                  size_t msg_len, uint8_t out[ZSHA256_DIGEST]) {
    uint8_t k[ZSHA256_BLOCK];
    uint8_t inner[ZSHA256_DIGEST];
    struct zsha256 ctx;
    unsigned i;

    zd_memset(k, 0, sizeof(k));
    if (key_len > ZSHA256_BLOCK)
        zsha256_hash(key, key_len, k);
    else if (key_len)
        zd_memcpy(k, key, key_len);

    for (i = 0; i < ZSHA256_BLOCK; ++i)
        k[i] ^= 0x36;
    zsha256_init(&ctx);
    zsha256_update(&ctx, k, ZSHA256_BLOCK);
    zsha256_update(&ctx, msg, msg_len);
    zsha256_final(&ctx, inner);

    for (i = 0; i < ZSHA256_BLOCK; ++i)
        k[i] ^= (uint8_t)(0x36 ^ 0x5c);
    zsha256_init(&ctx);
    zsha256_update(&ctx, k, ZSHA256_BLOCK);
    zsha256_update(&ctx, inner, ZSHA256_DIGEST);
    zsha256_final(&ctx, out);

    zd_memset(k, 0, sizeof(k));
    zd_memset(inner, 0, sizeof(inner));
}

void zhkdf_extract(const uint8_t *salt, size_t salt_len, const uint8_t *ikm,
                   size_t ikm_len, uint8_t prk[ZSHA256_DIGEST]) {
    zhmac_sha256(salt, salt_len, ikm, ikm_len, prk);
}

int zhkdf_expand(const uint8_t prk[ZSHA256_DIGEST], const uint8_t *info,
                 size_t info_len, uint8_t *out, size_t out_len) {
    uint8_t t[ZSHA256_DIGEST];
    uint8_t buf[ZSHA256_DIGEST + 256 + 1];
    size_t t_len = 0, done = 0;
    uint32_t counter = 1;

    if (!prk || (!out && out_len) || (!info && info_len))
        return -ZD_EINVAL;
    if (out_len > ZHKDF_MAX_OUT)
        return -ZD_EINVAL;
    /* Bounded info length keeps the HMAC input in a fixed buffer. */
    if (info_len > 256)
        return -ZD_EINVAL;

    while (done < out_len) {
        size_t n = 0, i;
        /* T(i) = HMAC(PRK, T(i-1) | info | i) */
        if (t_len) {
            zd_memcpy(buf, t, t_len);
            n = t_len;
        }
        if (info_len) {
            zd_memcpy(buf + n, info, info_len);
            n += info_len;
        }
        buf[n++] = (uint8_t)counter;
        zhmac_sha256(prk, ZSHA256_DIGEST, buf, n, t);
        t_len = ZSHA256_DIGEST;
        for (i = 0; i < t_len && done < out_len; ++i)
            out[done++] = t[i];
        ++counter;
    }
    zd_memset(t, 0, sizeof(t));
    zd_memset(buf, 0, sizeof(buf));
    return 0;
}
