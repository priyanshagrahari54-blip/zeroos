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

/* ---- SHA-512 / SHA-384 (FIPS 180-4) ------------------------------------ */

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL,
    0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
    0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL,
    0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
    0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL,
    0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL,
    0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL,
    0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL,
    0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
    0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL,
    0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
    0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL,
    0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL,
    0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
    0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL,
    0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
    0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

static uint64_t rotr64(uint64_t x, unsigned n) {
    return (x >> n) | (x << (64u - n));
}

static void sha512_compress(uint64_t h[8], const uint8_t *blk) {
    uint64_t w[80];
    uint64_t a, b, c, d, e, f, g, hh;
    unsigned i;

    for (i = 0; i < 16; ++i) {
        w[i] = 0;
        {
            unsigned k;
            for (k = 0; k < 8; ++k)
                w[i] = (w[i] << 8) | (uint64_t)blk[8 * i + k];
        }
    }
    for (i = 16; i < 80; ++i) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^
                      (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^
                      (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = h[0]; b = h[1]; c = h[2]; d = h[3];
    e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 80; ++i) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = hh + S1 + ch + K512[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha512_init_iv(struct zsha512 *ctx, const uint64_t iv[8]) {
    unsigned i;
    for (i = 0; i < 8; ++i)
        ctx->h[i] = iv[i];
    ctx->block_len = 0;
    ctx->total_lo = 0;
    ctx->total_hi = 0;
}

void zsha512_init(struct zsha512 *ctx) {
    static const uint64_t iv[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
        0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
        0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    sha512_init_iv(ctx, iv);
}

void zsha384_init(struct zsha512 *ctx) {
    static const uint64_t iv[8] = {
        0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL,
        0x152fecd8f70e5939ULL, 0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL,
        0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};
    sha512_init_iv(ctx, iv);
}

void zsha512_update(struct zsha512 *ctx, const uint8_t *data, size_t len) {
    uint64_t old = ctx->total_lo;
    if (!ctx || (!data && len))
        return;
    ctx->total_lo += (uint64_t)len;
    if (ctx->total_lo < old)
        ctx->total_hi++;
    while (len) {
        size_t take = ZSHA512_BLOCK - ctx->block_len;
        if (take > len)
            take = len;
        zd_memcpy(ctx->block + ctx->block_len, data, take);
        ctx->block_len += (uint32_t)take;
        data += take;
        len -= take;
        if (ctx->block_len == ZSHA512_BLOCK) {
            sha512_compress(ctx->h, ctx->block);
            ctx->block_len = 0;
        }
    }
}

/* Shared padding: 0x80, zeros, then the 128-bit big-endian bit length. */
static void sha512_pad(struct zsha512 *ctx) {
    uint64_t bits_hi = (ctx->total_hi << 3) | (ctx->total_lo >> 61);
    uint64_t bits_lo = ctx->total_lo << 3;
    uint8_t pad[ZSHA512_BLOCK * 2];
    size_t pad_len;
    unsigned i;

    zd_memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    pad_len = (ctx->block_len < 112) ? (112 - ctx->block_len)
                                     : (240 - ctx->block_len);
    for (i = 0; i < 8; ++i) {
        pad[pad_len + i] = (uint8_t)(bits_hi >> (56 - 8 * i));
        pad[pad_len + 8 + i] = (uint8_t)(bits_lo >> (56 - 8 * i));
    }
    /* feed the padding through update, but keep the counters stable */
    {
        uint64_t lo = ctx->total_lo, hi = ctx->total_hi;
        zsha512_update(ctx, pad, pad_len + 16);
        ctx->total_lo = lo;
        ctx->total_hi = hi;
    }
}

void zsha512_final(struct zsha512 *ctx, uint8_t out[ZSHA512_DIGEST]) {
    unsigned i;
    sha512_pad(ctx);
    for (i = 0; i < 8; ++i) {
        unsigned k;
        for (k = 0; k < 8; ++k)
            out[8 * i + k] = (uint8_t)(ctx->h[i] >> (56 - 8 * k));
    }
}

void zsha384_final(struct zsha512 *ctx, uint8_t out[ZSHA384_DIGEST]) {
    uint8_t full[ZSHA512_DIGEST];
    zsha512_final(ctx, full);
    zd_memcpy(out, full, ZSHA384_DIGEST);
}

void zsha512_hash(const uint8_t *data, size_t len, uint8_t out[ZSHA512_DIGEST]) {
    struct zsha512 ctx;
    zsha512_init(&ctx);
    zsha512_update(&ctx, data, len);
    zsha512_final(&ctx, out);
}

void zsha384_hash(const uint8_t *data, size_t len, uint8_t out[ZSHA384_DIGEST]) {
    struct zsha512 ctx;
    zsha384_init(&ctx);
    zsha512_update(&ctx, data, len);
    zsha384_final(&ctx, out);
}

/* ---- Keccak-256 (original Keccak, for web3.sha3) --------------------- */

static const uint64_t KEK_RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
    0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
    0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
    0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
    0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
    0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL};

static uint64_t kek_rotl(uint64_t x, int s) {
    return (x << s) | (x >> (64 - s));
}

static void keccakf(uint64_t st[25]) {
    static const int rotc[24] = {1,  3,  6,  10, 15, 21, 28, 36, 45, 55, 2,  14,
                                 27, 41, 56, 8,  25, 43, 62, 18, 39, 61, 20, 44};
    static const int piln[24] = {10, 7,  11, 17, 18, 3, 5,  16, 8,  21, 24, 4,
                                 15, 23, 19, 13, 12, 2, 20, 14, 22, 9,  6,  1};
    int round;
    for (round = 0; round < 24; ++round) {
        uint64_t bc[5], t;
        int i, j;
        /* theta */
        for (i = 0; i < 5; ++i)
            bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        for (i = 0; i < 5; ++i) {
            t = bc[(i + 4) % 5] ^ kek_rotl(bc[(i + 1) % 5], 1);
            for (j = 0; j < 25; j += 5)
                st[j + i] ^= t;
        }
        /* rho + pi */
        t = st[1];
        for (i = 0; i < 24; ++i) {
            int j = piln[i];
            bc[0] = st[j];
            st[j] = kek_rotl(t, rotc[i]);
            t = bc[0];
        }
        /* chi */
        for (j = 0; j < 25; j += 5) {
            uint64_t c0 = st[j], c1 = st[j + 1], c2 = st[j + 2], c3 = st[j + 3],
                     c4 = st[j + 4];
            st[j] = c0 ^ ((~c1) & c2);
            st[j + 1] = c1 ^ ((~c2) & c3);
            st[j + 2] = c2 ^ ((~c3) & c4);
            st[j + 3] = c3 ^ ((~c4) & c0);
            st[j + 4] = c4 ^ ((~c0) & c1);
        }
        /* iota */
        st[0] ^= KEK_RC[round];
    }
}

void zkeccak256_hash(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint64_t st[25];
    uint8_t block[136];
    size_t i, rate = 136;
    zd_memset(st, 0, sizeof(st));
    /* absorb full blocks */
    while (len >= rate) {
        for (i = 0; i < rate / 8; ++i) {
            uint64_t v = 0;
            int b;
            for (b = 7; b >= 0; --b)
                v = (v << 8) | data[i * 8 + b];
            st[i] ^= v;
        }
        keccakf(st);
        data += rate;
        len -= rate;
    }
    /* final block: pad10*1 with domain byte 0x01 (original Keccak) */
    zd_memset(block, 0, sizeof(block));
    for (i = 0; i < len; ++i)
        block[i] = data[i];
    block[len] = 0x01;
    block[rate - 1] |= 0x80;
    for (i = 0; i < rate / 8; ++i) {
        uint64_t v = 0;
        int b;
        for (b = 7; b >= 0; --b)
            v = (v << 8) | block[i * 8 + b];
        st[i] ^= v;
    }
    keccakf(st);
    /* squeeze 32 bytes */
    for (i = 0; i < 4; ++i) {
        int b;
        for (b = 0; b < 8; ++b)
            out[i * 8 + b] = (uint8_t)(st[i] >> (b * 8));
    }
}
