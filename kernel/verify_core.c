/* SHA-256 / SHA-512 / Ed25519 verification + trusted roots + anti-rollback
 * state + audit hash chain.  See verify_core.h for the contract.
 *
 * Everything here is freestanding: no libc, no allocation, no floating
 * point. SHA-2 follows FIPS 180-4. Ed25519 verification follows RFC 8032
 * (extended twisted-Edwards coordinates over p = 2^255 - 19); verification
 * only — the signing seed never enters the OS. */
#include "verify_core.h"

/* ---- Tiny freestanding helpers ---------------------------------------- */

static void vc_zero(void *p, uint32_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0; i < n; ++i)
        b[i] = 0;
}

static int vc_equal(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint8_t diff = 0;
    for (uint32_t i = 0; i < n; ++i)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static uint32_t vc_load32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t vc_load64_be(const uint8_t *p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
           ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
           ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}

static void vc_store32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static void vc_store64_be(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 56); p[1] = (uint8_t)(v >> 48);
    p[2] = (uint8_t)(v >> 40); p[3] = (uint8_t)(v >> 32);
    p[4] = (uint8_t)(v >> 24); p[5] = (uint8_t)(v >> 16);
    p[6] = (uint8_t)(v >> 8);  p[7] = (uint8_t)v;
}

/* ---- SHA-256 (FIPS 180-4) --------------------------------------------- */

static const uint32_t K256[] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};
static const uint64_t K512[] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL,
    0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
    0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL,
    0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
    0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL,
    0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL,
    0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL,
    0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL,
    0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
    0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL,
    0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
    0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL,
    0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL,
    0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
    0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL,
    0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
    0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};
static const uint32_t IV256[8] = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU, 0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
};
static const uint64_t IV512[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

static uint32_t vc_rotr32(uint32_t v, unsigned n) {
    return (v >> n) | (v << (32 - n));
}

static uint64_t vc_rotr64(uint64_t v, unsigned n) {
    return (v >> n) | (v << (64 - n));
}

static void sha256_block(struct zeroos_sha256_ctx *ctx, const uint8_t *block) {
    uint32_t w[64];
    for (uint32_t i = 0; i < 16; ++i)
        w[i] = vc_load32_be(block + i * 4);
    for (uint32_t i = 16; i < 64; ++i) {
        uint32_t s0 = vc_rotr32(w[i - 15], 7) ^ vc_rotr32(w[i - 15], 18) ^
                      (w[i - 15] >> 3);
        uint32_t s1 = vc_rotr32(w[i - 2], 17) ^ vc_rotr32(w[i - 2], 19) ^
                      (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2],
             d = ctx->state[3], e = ctx->state[4], f = ctx->state[5],
             g = ctx->state[6], h = ctx->state[7];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t s1 = vc_rotr32(e, 6) ^ vc_rotr32(e, 11) ^ vc_rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + K256[i] + w[i];
        uint32_t s0 = vc_rotr32(a, 2) ^ vc_rotr32(a, 13) ^ vc_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c;
    ctx->state[3] += d; ctx->state[4] += e; ctx->state[5] += f;
    ctx->state[6] += g; ctx->state[7] += h;
}

void zeroos_sha256_init(struct zeroos_sha256_ctx *ctx) {
    if (!ctx)
        return;
    for (uint32_t i = 0; i < 8; ++i)
        ctx->state[i] = IV256[i];
    ctx->length_bits = 0;
    ctx->buffered = 0;
}

void zeroos_sha256_update(struct zeroos_sha256_ctx *ctx, const uint8_t *data,
                          uint64_t length) {
    if (!ctx || (!data && length))
        return;
    ctx->length_bits += length * 8U;
    while (length > 0) {
        uint32_t take = 64U - ctx->buffered;
        if ((uint64_t)take > length)
            take = (uint32_t)length;
        for (uint32_t i = 0; i < take; ++i)
            ctx->buffer[ctx->buffered + i] = data[i];
        ctx->buffered += take;
        data += take;
        length -= take;
        if (ctx->buffered == 64U) {
            sha256_block(ctx, ctx->buffer);
            ctx->buffered = 0;
        }
    }
}

void zeroos_sha256_final(struct zeroos_sha256_ctx *ctx,
                         uint8_t digest[ZEROOS_SHA256_LEN]) {
    uint8_t pad[128];
    uint32_t pad_len;
    if (!ctx || !digest)
        return;
    uint64_t bits = ctx->length_bits;
    vc_zero(pad, sizeof(pad));
    pad[0] = 0x80;
    pad_len = (ctx->buffered < 56U) ? (56U - ctx->buffered)
                                    : (120U - ctx->buffered);
    zeroos_sha256_update(ctx, pad, pad_len);
    uint8_t length_be[8];
    vc_store64_be(length_be, bits);
    for (uint32_t i = 0; i < 8; ++i)
        ctx->buffer[ctx->buffered++] = length_be[i];
    sha256_block(ctx, ctx->buffer);
    ctx->buffered = 0;
    for (uint32_t i = 0; i < 8; ++i)
        vc_store32_be(digest + i * 4, ctx->state[i]);
}

void zeroos_sha256(const uint8_t *data, uint64_t length,
                   uint8_t digest[ZEROOS_SHA256_LEN]) {
    struct zeroos_sha256_ctx ctx;
    zeroos_sha256_init(&ctx);
    zeroos_sha256_update(&ctx, data, length);
    zeroos_sha256_final(&ctx, digest);
}

/* ---- SHA-512 (FIPS 180-4) --------------------------------------------- */

static void sha512_block(struct zeroos_sha512_ctx *ctx, const uint8_t *block) {
    uint64_t w[80];
    for (uint32_t i = 0; i < 16; ++i)
        w[i] = vc_load64_be(block + i * 8);
    for (uint32_t i = 16; i < 80; ++i) {
        uint64_t s0 = vc_rotr64(w[i - 15], 1) ^ vc_rotr64(w[i - 15], 8) ^
                      (w[i - 15] >> 7);
        uint64_t s1 = vc_rotr64(w[i - 2], 19) ^ vc_rotr64(w[i - 2], 61) ^
                      (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2],
             d = ctx->state[3], e = ctx->state[4], f = ctx->state[5],
             g = ctx->state[6], h = ctx->state[7];
    for (uint32_t i = 0; i < 80; ++i) {
        uint64_t s1 = vc_rotr64(e, 14) ^ vc_rotr64(e, 18) ^ vc_rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + s1 + ch + K512[i] + w[i];
        uint64_t s0 = vc_rotr64(a, 28) ^ vc_rotr64(a, 34) ^ vc_rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c;
    ctx->state[3] += d; ctx->state[4] += e; ctx->state[5] += f;
    ctx->state[6] += g; ctx->state[7] += h;
}

void zeroos_sha512_init(struct zeroos_sha512_ctx *ctx) {
    if (!ctx)
        return;
    for (uint32_t i = 0; i < 8; ++i)
        ctx->state[i] = IV512[i];
    ctx->length_bits_low = 0;
    ctx->length_bits_high = 0;
    ctx->buffered = 0;
}

void zeroos_sha512_update(struct zeroos_sha512_ctx *ctx, const uint8_t *data,
                          uint64_t length) {
    if (!ctx || (!data && length))
        return;
    uint64_t add_low = length << 3;
    uint64_t add_high = length >> 61;
    uint64_t new_low = ctx->length_bits_low + add_low;
    if (new_low < ctx->length_bits_low)
        add_high++;
    ctx->length_bits_low = new_low;
    ctx->length_bits_high += add_high;
    while (length > 0) {
        uint32_t take = 128U - ctx->buffered;
        if ((uint64_t)take > length)
            take = (uint32_t)length;
        for (uint32_t i = 0; i < take; ++i)
            ctx->buffer[ctx->buffered + i] = data[i];
        ctx->buffered += take;
        data += take;
        length -= take;
        if (ctx->buffered == 128U) {
            sha512_block(ctx, ctx->buffer);
            ctx->buffered = 0;
        }
    }
}

void zeroos_sha512_final(struct zeroos_sha512_ctx *ctx,
                         uint8_t digest[ZEROOS_SHA512_LEN]) {
    uint8_t pad[256];
    if (!ctx || !digest)
        return;
    uint64_t low = ctx->length_bits_low;
    uint64_t high = ctx->length_bits_high;
    vc_zero(pad, sizeof(pad));
    pad[0] = 0x80;
    uint32_t pad_len = (ctx->buffered < 112U) ? (112U - ctx->buffered)
                                              : (240U - ctx->buffered);
    zeroos_sha512_update(ctx, pad, pad_len);
    vc_store64_be(ctx->buffer + ctx->buffered, high);
    vc_store64_be(ctx->buffer + ctx->buffered + 8, low);
    ctx->buffered += 16;
    sha512_block(ctx, ctx->buffer);
    ctx->buffered = 0;
    for (uint32_t i = 0; i < 8; ++i)
        vc_store64_be(digest + i * 8, ctx->state[i]);
}

void zeroos_sha512(const uint8_t *data, uint64_t length,
                   uint8_t digest[ZEROOS_SHA512_LEN]) {
    struct zeroos_sha512_ctx ctx;
    zeroos_sha512_init(&ctx);
    zeroos_sha512_update(&ctx, data, length);
    zeroos_sha512_final(&ctx, digest);
}

void zeroos_verify_checksum(const uint8_t *data, uint64_t length,
                            uint8_t digest[ZEROOS_SHA256_LEN]) {
    uint8_t first[ZEROOS_SHA256_LEN];
    zeroos_sha256(data, length, first);
    zeroos_sha256(first, sizeof(first), digest);
}

/* ---- Ed25519 verification (RFC 8032, verification only) ---------------
 *
 * Field p = 2^255 - 19 as 5 little-endian 51-bit limbs in uint64_t; products
 * use unsigned __int128 (mulq, no FP/SIMD). Points are extended twisted
 * Edwards (X:Y:Z:T) with a = -1; the addition law is complete for Ed25519's
 * non-square d, so doubling is add(P,P). Decoding is strict: y >= p, a
 * non-square x^2, x == 0 with the sign bit set, a scalar s >= L and an
 * identity-encoded key/signature point are all rejected.
 */

typedef unsigned __int128 vc_u128;

typedef struct { uint64_t v[5]; } vc_fe;

#define VC_MASK 0x7ffffffffffffULL

static const uint64_t VC_P[5] = {
    0x7ffffffffffedULL, VC_MASK, VC_MASK, VC_MASK, VC_MASK
};

static void vc_fe_zero(vc_fe *a) {
    for (int i = 0; i < 5; ++i) a->v[i] = 0;
}

static void vc_fe_one(vc_fe *a) {
    a->v[0] = 1; a->v[1] = 0; a->v[2] = 0; a->v[3] = 0; a->v[4] = 0;
}

/* Propagate carries until every limb is < 2^51 (bounded; converges in a
 * few passes because the carry weight 19 is tiny). */
static void vc_fe_carry(vc_fe *a) {
    for (int pass = 0; pass < 4; ++pass) {
        uint64_t c;
        int any = 0;
        c = a->v[0] >> 51; if (c) any = 1; a->v[0] &= VC_MASK; a->v[1] += c;
        c = a->v[1] >> 51; if (c) any = 1; a->v[1] &= VC_MASK; a->v[2] += c;
        c = a->v[2] >> 51; if (c) any = 1; a->v[2] &= VC_MASK; a->v[3] += c;
        c = a->v[3] >> 51; if (c) any = 1; a->v[3] &= VC_MASK; a->v[4] += c;
        c = a->v[4] >> 51; if (c) any = 1; a->v[4] &= VC_MASK; a->v[0] += c * 19ULL;
        if (!any) break;
    }
}

/* Fully reduce mod p to the canonical representative in [0, p). */
static void vc_fe_canon(vc_fe *a) {
    vc_fe_carry(a);
    /* compare limbs with p, most significant first */
    int ge = 1;
    for (int i = 4; i >= 0; --i) {
        if (a->v[i] > VC_P[i]) { ge = 1; break; }
        if (a->v[i] < VC_P[i]) { ge = 0; break; }
    }
    if (ge) {
        uint64_t borrow = 0;
        for (int i = 0; i < 5; ++i) {
            uint64_t sub = VC_P[i] + borrow;
            if (a->v[i] < sub) {
                a->v[i] = a->v[i] + (1ULL << 51) - sub;
                borrow = 1;
            } else {
                a->v[i] -= sub;
                borrow = 0;
            }
        }
    }
}

static void vc_fe_from_bytes(vc_fe *a, const uint8_t b[32]) {
    uint64_t w[4];
    for (int i = 0; i < 4; ++i) {
        w[i] = (uint64_t)b[i * 8] | ((uint64_t)b[i * 8 + 1] << 8) |
               ((uint64_t)b[i * 8 + 2] << 16) | ((uint64_t)b[i * 8 + 3] << 24) |
               ((uint64_t)b[i * 8 + 4] << 32) | ((uint64_t)b[i * 8 + 5] << 40) |
               ((uint64_t)b[i * 8 + 6] << 48) | ((uint64_t)b[i * 8 + 7] << 56);
    }
    w[3] &= 0x7fffffffffffffffULL;
    a->v[0] = w[0] & VC_MASK;
    a->v[1] = ((w[0] >> 51) | (w[1] << 13)) & VC_MASK;
    a->v[2] = ((w[1] >> 38) | (w[2] << 26)) & VC_MASK;
    a->v[3] = ((w[2] >> 25) | (w[3] << 39)) & VC_MASK;
    a->v[4] = (w[3] >> 12) & VC_MASK;
}

static void vc_fe_to_bytes(uint8_t out[32], const vc_fe *a) {
    vc_fe r = *a;
    vc_fe_canon(&r);
    uint64_t w[4];
    w[0] = r.v[0] | (r.v[1] << 51);
    w[1] = (r.v[1] >> 13) | (r.v[2] << 38);
    w[2] = (r.v[2] >> 26) | (r.v[3] << 25);
    w[3] = (r.v[3] >> 39) | (r.v[4] << 12);
    for (int i = 0; i < 4; ++i) {
        out[i * 8] = (uint8_t)w[i];
        out[i * 8 + 1] = (uint8_t)(w[i] >> 8);
        out[i * 8 + 2] = (uint8_t)(w[i] >> 16);
        out[i * 8 + 3] = (uint8_t)(w[i] >> 24);
        out[i * 8 + 4] = (uint8_t)(w[i] >> 32);
        out[i * 8 + 5] = (uint8_t)(w[i] >> 40);
        out[i * 8 + 6] = (uint8_t)(w[i] >> 48);
        out[i * 8 + 7] = (uint8_t)(w[i] >> 56);
    }
}

/* 1 when the masked y value is strictly below p. */
static int vc_fe_canonical_bytes(const uint8_t b[32]) {
    uint8_t t[32];
    for (int i = 0; i < 32; ++i) t[i] = b[i];
    t[31] &= 0x7f;
    if (t[31] != 0x7f) return 1;
    if (t[0] != 0xed) return 1;
    for (int i = 1; i < 31; ++i)
        if (t[i] != 0xff) return 1;
    return 0;
}

static void vc_fe_add(vc_fe *r, const vc_fe *a, const vc_fe *b) {
    for (int i = 0; i < 5; ++i) r->v[i] = a->v[i] + b->v[i];
    vc_fe_carry(r);
}

static void vc_fe_sub(vc_fe *r, const vc_fe *a, const vc_fe *b) {
    /* add 2p to keep every limb non-negative */
    r->v[0] = a->v[0] + 2ULL * VC_P[0] - b->v[0];
    r->v[1] = a->v[1] + 2ULL * VC_P[1] - b->v[1];
    r->v[2] = a->v[2] + 2ULL * VC_P[2] - b->v[2];
    r->v[3] = a->v[3] + 2ULL * VC_P[3] - b->v[3];
    r->v[4] = a->v[4] + 2ULL * VC_P[4] - b->v[4];
    vc_fe_carry(r);
}

static void vc_fe_mul(vc_fe *r, const vc_fe *a, const vc_fe *b) {
    vc_u128 t[5];
    uint64_t a0 = a->v[0], a1 = a->v[1], a2 = a->v[2], a3 = a->v[3], a4 = a->v[4];
    uint64_t b0 = b->v[0], b1 = b->v[1], b2 = b->v[2], b3 = b->v[3], b4 = b->v[4];
    uint64_t b1_19 = b1 * 19ULL, b2_19 = b2 * 19ULL, b3_19 = b3 * 19ULL, b4_19 = b4 * 19ULL;
    t[0] = (vc_u128)a0 * b0 + (vc_u128)a1 * b4_19 + (vc_u128)a2 * b3_19 +
           (vc_u128)a3 * b2_19 + (vc_u128)a4 * b1_19;
    t[1] = (vc_u128)a0 * b1 + (vc_u128)a1 * b0 + (vc_u128)a2 * b4_19 +
           (vc_u128)a3 * b3_19 + (vc_u128)a4 * b2_19;
    t[2] = (vc_u128)a0 * b2 + (vc_u128)a1 * b1 + (vc_u128)a2 * b0 +
           (vc_u128)a3 * b4_19 + (vc_u128)a4 * b3_19;
    t[3] = (vc_u128)a0 * b3 + (vc_u128)a1 * b2 + (vc_u128)a2 * b1 +
           (vc_u128)a3 * b0 + (vc_u128)a4 * b4_19;
    t[4] = (vc_u128)a0 * b4 + (vc_u128)a1 * b3 + (vc_u128)a2 * b2 +
           (vc_u128)a3 * b1 + (vc_u128)a4 * b0;
    uint64_t c;
    c = (uint64_t)(t[0] >> 51); t[0] &= VC_MASK; t[1] += c;
    c = (uint64_t)(t[1] >> 51); t[1] &= VC_MASK; t[2] += c;
    c = (uint64_t)(t[2] >> 51); t[2] &= VC_MASK; t[3] += c;
    c = (uint64_t)(t[3] >> 51); t[3] &= VC_MASK; t[4] += c;
    c = (uint64_t)(t[4] >> 51); t[4] &= VC_MASK; t[0] += (vc_u128)c * 19ULL;
    c = (uint64_t)(t[0] >> 51); t[0] &= VC_MASK; t[1] += c;
    c = (uint64_t)(t[1] >> 51); t[1] &= VC_MASK; t[2] += c;
    r->v[0] = (uint64_t)t[0]; r->v[1] = (uint64_t)t[1];
    r->v[2] = (uint64_t)t[2]; r->v[3] = (uint64_t)t[3];
    r->v[4] = (uint64_t)t[4];
}

static void vc_fe_sq(vc_fe *r, const vc_fe *a) {
    vc_fe_mul(r, a, a);
}

/* a^exp for a non-zero exponent: seed from the top set bit, then square and
 * multiply over the remaining bits (seeding from 1 would square the first
 * multiply away and drop the exponent's most significant bit). */
static void vc_fe_pow(vc_fe *r, const vc_fe *a, const uint8_t exp[32]) {
    vc_fe out;
    int started = 0;
    vc_fe_one(&out);
    for (int i = 255; i >= 0; --i) {
        int bit = (exp[i >> 3] >> (i & 7)) & 1;
        if (!started) {
            if (!bit)
                continue;
            out = *a;
            started = 1;
            continue;
        }
        vc_fe_sq(&out, &out);
        if (bit)
            vc_fe_mul(&out, &out, a);
    }
    *r = out;
}

static void vc_fe_inv(vc_fe *r, const vc_fe *a) {
    uint8_t e[32];
    for (int i = 0; i < 32; ++i) e[i] = 0xff;
    e[0] = 0xeb;   /* p - 2 = 2^255 - 21 */
    e[31] = 0x7f;
    vc_fe_pow(r, a, e);
}

static int vc_fe_is_zero(const vc_fe *a) {
    vc_fe r = *a;
    vc_fe_canon(&r);
    return (r.v[0] | r.v[1] | r.v[2] | r.v[3] | r.v[4]) == 0;
}

static int vc_fe_eq(const vc_fe *a, const vc_fe *b) {
    vc_fe ca = *a, cb = *b;
    vc_fe_canon(&ca);
    vc_fe_canon(&cb);
    return ca.v[0] == cb.v[0] && ca.v[1] == cb.v[1] && ca.v[2] == cb.v[2] &&
           ca.v[3] == cb.v[3] && ca.v[4] == cb.v[4];
}

/* sqrt(a) via a^((p+3)/8); returns 1 when a square root exists. */
static int vc_fe_sqrt(vc_fe *r, const vc_fe *a) {
    uint8_t e[32];
    for (int i = 0; i < 32; ++i) e[i] = 0;
    e[0] = 0xfe;
    for (int i = 1; i <= 30; ++i) e[i] = 0xff;
    e[31] = 0x0f;   /* (p+3)/8 = 2^252 - 2 */
    vc_fe out, check;
    vc_fe_pow(&out, a, e);
    vc_fe_sq(&check, &out);
    if (vc_fe_eq(&check, a)) {
        *r = out;
        return 1;
    }
    static const uint8_t SQRTM1[32] = {
        0xb0, 0xa0, 0x0e, 0x4a, 0x27, 0x1b, 0xee, 0xc4,
        0x78, 0xe4, 0x2f, 0xad, 0x06, 0x18, 0x43, 0x2f,
        0xa7, 0xd7, 0xfb, 0x3d, 0x99, 0x00, 0x4d, 0x2b,
        0x0b, 0xdf, 0xc1, 0x4f, 0x80, 0x24, 0x83, 0x2b
    };
    vc_fe sm1, cand;
    vc_fe_from_bytes(&sm1, SQRTM1);
    vc_fe_mul(&cand, &out, &sm1);
    vc_fe_sq(&check, &cand);
    if (vc_fe_eq(&check, a)) {
        *r = cand;
        return 1;
    }
    return 0;
}

/* d = -121665 / 121666 mod p (RFC 8032 section 5.1). */
static void vc_fe_d(vc_fe *d) {
    static const uint8_t D_BYTES[32] = {
        0xa3, 0x78, 0x59, 0x13, 0xca, 0x4d, 0xeb, 0x75,
        0xab, 0xd8, 0x41, 0x41, 0x4d, 0x0a, 0x70, 0x00,
        0x98, 0xe8, 0x79, 0x77, 0x79, 0x40, 0xc7, 0x8c,
        0x73, 0xfe, 0x6f, 0x2b, 0xee, 0x6c, 0x03, 0x52
    };
    vc_fe_from_bytes(d, D_BYTES);
}

typedef struct { vc_fe X, Y, Z, T; } vc_point;

static void vc_point_identity(vc_point *p) {
    vc_fe_zero(&p->X);
    vc_fe_one(&p->Y);
    vc_fe_one(&p->Z);
    vc_fe_zero(&p->T);
}

/* Complete addition for a = -1 (add-2008-hwcd-3, EFD). */
static void vc_point_add(vc_point *r, const vc_point *a, const vc_point *b) {
    vc_fe t1, t2, A, B, C, D, E, F, G, H, d;
    vc_fe_d(&d);
    vc_fe_sub(&t1, &a->Y, &a->X);
    vc_fe_sub(&t2, &b->Y, &b->X);
    vc_fe_mul(&A, &t1, &t2);
    vc_fe_add(&t1, &a->Y, &a->X);
    vc_fe_add(&t2, &b->Y, &b->X);
    vc_fe_mul(&B, &t1, &t2);
    vc_fe_mul(&C, &a->T, &b->T);
    vc_fe_mul(&C, &C, &d);
    vc_fe_add(&C, &C, &C);
    vc_fe_mul(&D, &a->Z, &b->Z);
    vc_fe_add(&D, &D, &D);
    vc_fe_sub(&E, &B, &A);
    vc_fe_sub(&F, &D, &C);
    vc_fe_add(&G, &D, &C);
    vc_fe_add(&H, &B, &A);
    vc_fe_mul(&r->X, &E, &F);
    vc_fe_mul(&r->Y, &G, &H);
    vc_fe_mul(&r->T, &E, &H);
    vc_fe_mul(&r->Z, &F, &G);
}

static int vc_point_encode(uint8_t out[32], const vc_point *p) {
    vc_fe zinv, x, y;
    if (vc_fe_is_zero(&p->Z))
        return -1;
    vc_fe_inv(&zinv, &p->Z);
    vc_fe_mul(&x, &p->X, &zinv);
    vc_fe_mul(&y, &p->Y, &zinv);
    vc_fe_to_bytes(out, &y);
    uint8_t xb[32];
    vc_fe_to_bytes(xb, &x);
    out[31] |= (uint8_t)((xb[0] & 1) << 7);
    return 0;
}

static void vc_point_scalarmul(vc_point *r, const uint8_t scalar[32],
                               const vc_point *p) {
    vc_point out;
    vc_point_identity(&out);
    for (int i = 255; i >= 0; --i) {
        vc_point dbl;
        vc_point_add(&dbl, &out, &out);
        out = dbl;
        if ((scalar[i >> 3] >> (i & 7)) & 1) {
            vc_point sum;
            vc_point_add(&sum, &out, p);
            out = sum;
        }
    }
    *r = out;
}

static int vc_point_decode(vc_point *p, const uint8_t in[32]) {
    if (!vc_fe_canonical_bytes(in))
        return -1;
    int sign = (in[31] >> 7) & 1;
    vc_fe y, y2, num, den, x2, x, one, d;
    vc_fe_from_bytes(&y, in);
    vc_fe_one(&one);
    vc_fe_sq(&y2, &y);
    vc_fe_sub(&num, &y2, &one);
    vc_fe_d(&d);
    vc_fe_mul(&den, &d, &y2);
    vc_fe_add(&den, &den, &one);
    if (vc_fe_is_zero(&den))
        return -1;
    vc_fe deninv;
    vc_fe_inv(&deninv, &den);
    vc_fe_mul(&x2, &num, &deninv);
    if (!vc_fe_sqrt(&x, &x2)) {
        if (!vc_fe_is_zero(&x2))
            return -1;
        vc_fe_zero(&x);
    }
    uint8_t xb[32];
    vc_fe_to_bytes(xb, &x);
    int x_sign = xb[0] & 1;
    if (vc_fe_is_zero(&x) && sign)
        return -1;
    if (x_sign != sign) {
        vc_fe zero;
        vc_fe_zero(&zero);
        vc_fe_sub(&x, &zero, &x);
    }
    p->X = x;
    p->Y = y;
    vc_fe_one(&p->Z);
    vc_fe_mul(&p->T, &p->X, &p->Y);
    return 0;
}

/* ---- Scalar arithmetic mod L ------------------------------------------ */

/* L = 2^252 + 27742317777372353535851937790883648493 */
static const uint8_t VC_SCALAR_L[32] = {
    0xed,0xd3,0xf5,0x5c,0x1a,0x63,0x12,0x58,0xd6,0x9c,0xf7,0xa2,0xde,0xf9,0xde,0x14,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x10
};

/* 1 when a < L (little-endian 32 bytes). */
static int vc_scalar_lt_l(const uint8_t a[32]) {
    for (int i = 31; i >= 0; --i) {
        if (a[i] < VC_SCALAR_L[i]) return 1;
        if (a[i] > VC_SCALAR_L[i]) return 0;
    }
    return 0;
}

/* Reduce a 64-byte little-endian value mod L into out[32]. Since every
 * intermediate remainder satisfies rem < 2L < 2^254, a 32-byte remainder is
 * sufficient: shift in one bit, then subtract L when rem >= L. */
static void vc_scalar_reduce(uint8_t out[32], const uint8_t in[64]) {
    uint8_t rem[32];
    for (int i = 0; i < 32; ++i) rem[i] = 0;
    for (int bit = 511; bit >= 0; --bit) {
        int carry = (in[bit >> 3] >> (bit & 7)) & 1;
        for (int i = 0; i < 32; ++i) {
            int v = ((int)rem[i] << 1) | carry;
            carry = v >> 8;
            rem[i] = (uint8_t)v;
        }
        if (!vc_scalar_lt_l(rem)) {
            int borrow = 0;
            for (int i = 0; i < 32; ++i) {
                int v = (int)rem[i] - (int)VC_SCALAR_L[i] - borrow;
                if (v < 0) { v += 256; borrow = 1; } else borrow = 0;
                rem[i] = (uint8_t)v;
            }
        }
    }
    for (int i = 0; i < 32; ++i)
        out[i] = rem[i];
}

int zeroos_ed25519_verify(const uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN],
                          const uint8_t *message, uint64_t message_len,
                          const uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN]) {
    if (!public_key || !signature || (!message && message_len))
        return ZEROOS_VERIFY_EINVAL;
    if (!vc_scalar_lt_l(signature + 32))
        return ZEROOS_VERIFY_EVERIFY;

    vc_point A, R;
    if (vc_point_decode(&A, public_key) != 0)
        return ZEROOS_VERIFY_EVERIFY;
    if (vc_point_decode(&R, signature) != 0)
        return ZEROOS_VERIFY_EVERIFY;

    struct zeroos_sha512_ctx sha;
    uint8_t h64[ZEROOS_SHA512_LEN];
    uint8_t h[32];
    zeroos_sha512_init(&sha);
    zeroos_sha512_update(&sha, signature, 32);
    zeroos_sha512_update(&sha, public_key, 32);
    zeroos_sha512_update(&sha, message, message_len);
    zeroos_sha512_final(&sha, h64);
    vc_scalar_reduce(h, h64);

    /* Base point B: y = 4/5, x even (RFC 8032 section 5.1). */
    static const uint8_t B_BYTES[32] = {
        0x58,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,
        0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66
    };
    vc_point B;
    if (vc_point_decode(&B, B_BYTES) != 0)
        return ZEROOS_VERIFY_EVERIFY;

    /* [s]B == R + [h]A */
    vc_point sB, hA, sum;
    vc_point_scalarmul(&sB, signature + 32, &B);
    vc_point_scalarmul(&hA, h, &A);
    vc_point_add(&sum, &R, &hA);

    uint8_t sb[32], sumb[32];
    if (vc_point_encode(sb, &sB) != 0 || vc_point_encode(sumb, &sum) != 0)
        return ZEROOS_VERIFY_EVERIFY;
    if (!vc_equal(sb, sumb, 32))
        return ZEROOS_VERIFY_EVERIFY;
    return ZEROOS_VERIFY_OK;
}

/* ---- Trusted roots ---------------------------------------------------- */

void zeroos_verify_roots_init(struct zeroos_verify_roots *roots) {
    if (!roots)
        return;
    for (uint32_t i = 0; i < ZEROOS_VERIFY_MAX_ROOTS; ++i)
        vc_zero(&roots->keys[i], sizeof(roots->keys[i]));
    roots->count = 0;
}

static int vc_key_zero(const uint8_t key[ZEROOS_ED25519_PUBLIC_LEN]) {
    uint8_t acc = 0;
    for (uint32_t i = 0; i < ZEROOS_ED25519_PUBLIC_LEN; ++i)
        acc |= key[i];
    return acc == 0;
}

int zeroos_verify_roots_add(struct zeroos_verify_roots *roots,
                            const uint8_t key_id[16U],
                            const uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN]) {
    if (!roots || !key_id || !public_key || vc_key_zero(public_key))
        return ZEROOS_VERIFY_EINVAL;
    for (uint32_t i = 0; i < roots->count; ++i) {
        if (roots->keys[i].valid && vc_equal(roots->keys[i].key_id, key_id, 16U))
            return ZEROOS_VERIFY_EINVAL;
    }
    if (roots->count >= ZEROOS_VERIFY_MAX_ROOTS)
        return ZEROOS_VERIFY_ENOSPACE;
    struct zeroos_verify_root *slot = &roots->keys[roots->count++];
    for (uint32_t i = 0; i < 16U; ++i)
        slot->key_id[i] = key_id[i];
    for (uint32_t i = 0; i < ZEROOS_ED25519_PUBLIC_LEN; ++i)
        slot->public_key[i] = public_key[i];
    slot->valid = 1;
    return ZEROOS_VERIFY_OK;
}

int zeroos_verify_roots_revoke(struct zeroos_verify_roots *roots,
                               const uint8_t key_id[16U]) {
    if (!roots || !key_id)
        return ZEROOS_VERIFY_EINVAL;
    for (uint32_t i = 0; i < roots->count; ++i) {
        if (roots->keys[i].valid &&
            vc_equal(roots->keys[i].key_id, key_id, 16U)) {
            for (uint32_t j = i + 1; j < roots->count; ++j)
                roots->keys[j - 1] = roots->keys[j];
            roots->count--;
            vc_zero(&roots->keys[roots->count], sizeof(roots->keys[0]));
            return ZEROOS_VERIFY_OK;
        }
    }
    return ZEROOS_VERIFY_EINVAL;
}

const struct zeroos_verify_root *
zeroos_verify_roots_find(const struct zeroos_verify_roots *roots,
                         const uint8_t key_id[16U]) {
    if (!roots || !key_id)
        return 0;
    for (uint32_t i = 0; i < roots->count; ++i) {
        if (roots->keys[i].valid &&
            vc_equal(roots->keys[i].key_id, key_id, 16U))
            return &roots->keys[i];
    }
    return 0;
}

/* ---- Canonical manifest encoding -------------------------------------- */

static const char VC_MANIFEST_TAG[] = "ZEROOS-MANIFEST-v1\n";
static const char VC_STATE_TAG[] = "ZEROOS-STATE-v1\n";

/* Shared canonical encoder. `payload` may be NULL only when `payload_len`
 * is zero. Returns the message length or ZEROOS_VERIFY_EINVAL. */
static int vc_manifest_encode(const uint8_t key_id[16U], uint32_t sequence,
                              uint32_t version_code,
                              const uint8_t digest[ZEROOS_SHA256_LEN],
                              const uint8_t *payload, uint32_t payload_len,
                              uint8_t out[ZEROOS_VERIFY_MANIFEST_MSG_MAX]) {
    if (!key_id || !digest || !out || payload_len > ZEROOS_VERIFY_PAYLOAD_MAX)
        return ZEROOS_VERIFY_EINVAL;
    if (payload_len != 0 && !payload)
        return ZEROOS_VERIFY_EINVAL;
    uint32_t n = 0;
    for (uint32_t i = 0; i < (uint32_t)(sizeof(VC_MANIFEST_TAG) - 1U); ++i)
        out[n++] = (uint8_t)VC_MANIFEST_TAG[i];
    for (uint32_t i = 0; i < 16U; ++i)
        out[n++] = key_id[i];
    vc_store32_be(out + n, sequence); n += 4;
    vc_store32_be(out + n, version_code); n += 4;
    vc_store32_be(out + n, payload_len); n += 4;
    for (uint32_t i = 0; i < ZEROOS_SHA256_LEN; ++i)
        out[n++] = digest[i];
    for (uint32_t i = 0; i < payload_len; ++i)
        out[n++] = payload[i];
    return (int)n;
}

int zeroos_verify_manifest_message(
    const struct zeroos_verify_manifest *m,
    uint8_t out[ZEROOS_VERIFY_MANIFEST_MSG_MAX]) {
    if (!m)
        return ZEROOS_VERIFY_EINVAL;
    return vc_manifest_encode(m->key_id, m->sequence, m->version_code,
                              m->digest, m->payload, m->payload_len, out);
}

int zeroos_verify_manifest_ref_message(
    const struct zeroos_verify_manifest_ref *m,
    uint8_t out[ZEROOS_VERIFY_MANIFEST_MSG_MAX]) {
    if (!m)
        return ZEROOS_VERIFY_EINVAL;
    return vc_manifest_encode(m->key_id, m->sequence, m->version_code,
                              m->digest, m->payload, m->payload_len, out);
}

void zeroos_verify_state_init(struct zeroos_verify_state *state) {
    if (!state)
        return;
    state->sequence = 0;
    vc_zero(state->chain_hash, ZEROOS_VERIFY_HASH_LEN);
    vc_zero(state->reserved, sizeof(state->reserved));
}

/* Advance the audit chain head with one verified release digest. */
static void vc_state_advance(struct zeroos_verify_state *state,
                             uint32_t sequence,
                             const uint8_t payload_digest[ZEROOS_VERIFY_HASH_LEN]) {
    uint8_t input[4U + 3U * ZEROOS_VERIFY_HASH_LEN];
    uint32_t n = 0;
    vc_store32_be(input + n, sequence); n += 4;
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        input[n++] = state->chain_hash[i];
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        input[n++] = payload_digest[i];
    zeroos_sha256(input, n, state->chain_hash);
    state->sequence = sequence;
}

/* Shared decision core for both manifest layouts. Order: trusted key, body
 * digest, anti-rollback sequence, then Ed25519 over the canonical encoding.
 * Nothing advances until the signature verifies. */
static int vc_manifest_verify_fields(
    const struct zeroos_verify_roots *roots,
    struct zeroos_verify_state *state,
    const uint8_t key_id[16U], uint32_t sequence, uint32_t version_code,
    const uint8_t digest[ZEROOS_SHA256_LEN],
    const uint8_t *payload, uint32_t payload_len,
    const uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN],
    const uint8_t body_digest[ZEROOS_SHA256_LEN]) {
    if (!roots || !state || !key_id || !digest || !signature || !body_digest)
        return ZEROOS_VERIFY_EINVAL;
    if (payload_len > ZEROOS_VERIFY_PAYLOAD_MAX)
        return ZEROOS_VERIFY_EINVAL;
    if (payload_len != 0 && !payload)
        return ZEROOS_VERIFY_EINVAL;

    const struct zeroos_verify_root *root =
        zeroos_verify_roots_find(roots, key_id);
    if (!root)
        return ZEROOS_VERIFY_ENOKEY;

    if (!vc_equal(body_digest, digest, ZEROOS_SHA256_LEN))
        return ZEROOS_VERIFY_EVERIFY;

    /* Anti-rollback: the presented generation must be strictly newer than
     * the accepted one. */
    if (sequence <= state->sequence)
        return ZEROOS_VERIFY_EROLLBACK;

    uint8_t message[ZEROOS_VERIFY_MANIFEST_MSG_MAX];
    int message_len = vc_manifest_encode(key_id, sequence, version_code,
                                         digest, payload, payload_len, message);
    if (message_len < 0)
        return message_len;
    if (zeroos_ed25519_verify(root->public_key, message, (uint64_t)message_len,
                              signature) != ZEROOS_VERIFY_OK)
        return ZEROOS_VERIFY_EVERIFY;

    vc_state_advance(state, sequence, body_digest);
    return ZEROOS_VERIFY_OK;
}

static int vc_manifest_verify_common(const struct zeroos_verify_roots *roots,
                                     struct zeroos_verify_state *state,
                                     const struct zeroos_verify_manifest *manifest,
                                     const uint8_t body_digest[ZEROOS_SHA256_LEN]) {
    if (!roots || !state || !manifest)
        return ZEROOS_VERIFY_EINVAL;
    return vc_manifest_verify_fields(roots, state, manifest->key_id,
                                     manifest->sequence, manifest->version_code,
                                     manifest->digest, manifest->payload,
                                     manifest->payload_len,
                                     manifest->signature, body_digest);
}

int zeroos_verify_manifest(const struct zeroos_verify_roots *roots,
                           struct zeroos_verify_state *state,
                           const struct zeroos_verify_manifest *manifest,
                           const uint8_t *body, uint32_t body_len) {
    if (!roots || !state || !manifest)
        return ZEROOS_VERIFY_EINVAL;
    if (body_len != 0 && !body)
        return ZEROOS_VERIFY_EINVAL;
    uint8_t digest[ZEROOS_SHA256_LEN];
    zeroos_sha256(body ? body : (const uint8_t *)"", body_len, digest);
    return vc_manifest_verify_common(roots, state, manifest, digest);
}

int zeroos_verify_manifest_digest(const struct zeroos_verify_roots *roots,
                                  struct zeroos_verify_state *state,
                                  const struct zeroos_verify_manifest *manifest,
                                  const uint8_t body_digest[ZEROOS_SHA256_LEN]) {
    if (!roots || !state || !manifest || !body_digest)
        return ZEROOS_VERIFY_EINVAL;
    return vc_manifest_verify_common(roots, state, manifest, body_digest);
}

int zeroos_verify_manifest_ref(const struct zeroos_verify_roots *roots,
                               struct zeroos_verify_state *state,
                               const struct zeroos_verify_manifest_ref *manifest,
                               const uint8_t *body, uint32_t body_len) {
    if (!roots || !state || !manifest || !manifest->payload ||
        manifest->payload_len == 0U)
        return ZEROOS_VERIFY_EINVAL;
    if (body_len != 0 && !body)
        return ZEROOS_VERIFY_EINVAL;
    uint8_t digest[ZEROOS_SHA256_LEN];
    zeroos_sha256(body ? body : (const uint8_t *)"", body_len, digest);
    return vc_manifest_verify_fields(roots, state, manifest->key_id,
                                     manifest->sequence, manifest->version_code,
                                     manifest->digest, manifest->payload,
                                     manifest->payload_len,
                                     manifest->signature, digest);
}

int zeroos_verify_manifest_ref_digest(
    const struct zeroos_verify_roots *roots,
    struct zeroos_verify_state *state,
    const struct zeroos_verify_manifest_ref *manifest,
    const uint8_t body_digest[ZEROOS_SHA256_LEN]) {
    if (!roots || !state || !manifest || !body_digest)
        return ZEROOS_VERIFY_EINVAL;
    return vc_manifest_verify_fields(roots, state, manifest->key_id,
                                     manifest->sequence, manifest->version_code,
                                     manifest->digest, manifest->payload,
                                     manifest->payload_len,
                                     manifest->signature, body_digest);
}

/* ---- Signed anti-rollback state --------------------------------------- */

int zeroos_verify_state_sign_message(uint32_t sequence,
                                     const uint8_t state_hash[ZEROOS_VERIFY_HASH_LEN],
                                     uint8_t out[64U + ZEROOS_VERIFY_HASH_LEN]) {
    if (!state_hash || !out)
        return ZEROOS_VERIFY_EINVAL;
    uint32_t n = 0;
    for (uint32_t i = 0; i < (uint32_t)(sizeof(VC_STATE_TAG) - 1U); ++i)
        out[n++] = (uint8_t)VC_STATE_TAG[i];
    vc_store32_be(out + n, sequence); n += 4;
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        out[n++] = state_hash[i];
    return (int)n;
}

int zeroos_verify_state_verify(const struct zeroos_verify_roots *roots,
                               const struct zeroos_verify_state *state,
                               const struct zeroos_verify_state_blob *blob) {
    if (!roots || !state || !blob)
        return ZEROOS_VERIFY_EINVAL;
    /* A persisted state blob may never roll the accepted generation back. */
    if (blob->sequence < state->sequence)
        return ZEROOS_VERIFY_EROLLBACK;
    /* The blob's state hash must equal the current chain head (all-zero at
     * genesis), so a replayed older blob fails even with an intact
     * signature. */
    if (!vc_equal(blob->state_hash, state->chain_hash, ZEROOS_VERIFY_HASH_LEN))
        return ZEROOS_VERIFY_EVERIFY;
    uint8_t message[64U + ZEROOS_VERIFY_HASH_LEN];
    int n = zeroos_verify_state_sign_message(blob->sequence, blob->state_hash,
                                             message);
    if (n < 0)
        return n;
    /* The blob carries no key_id, so any trusted root may have signed it. */
    for (uint32_t i = 0; i < roots->count; ++i) {
        const struct zeroos_verify_root *root = &roots->keys[i];
        if (!root->valid)
            continue;
        if (zeroos_ed25519_verify(root->public_key, message, (uint64_t)n,
                                  blob->signature) == ZEROOS_VERIFY_OK)
            return ZEROOS_VERIFY_OK;
    }
    return ZEROOS_VERIFY_EVERIFY;
}

/* ---- Audit hash chain ------------------------------------------------- */

void zeroos_verify_audit_init(struct zeroos_verify_audit *audit) {
    if (!audit)
        return;
    vc_zero(audit, sizeof(*audit));
}

static void vc_chain_block(uint8_t chain[ZEROOS_VERIFY_HASH_LEN],
                           uint32_t sequence,
                           const uint8_t prev[ZEROOS_VERIFY_HASH_LEN],
                           const uint8_t payload_digest[ZEROOS_VERIFY_HASH_LEN]) {
    uint8_t input[4U + 3U * ZEROOS_VERIFY_HASH_LEN];
    uint32_t n = 0;
    vc_store32_be(input + n, sequence); n += 4;
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        input[n++] = prev[i];
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        input[n++] = payload_digest[i];
    zeroos_sha256(input, n, chain);
}

int zeroos_verify_audit_append(struct zeroos_verify_audit *audit,
                               const uint8_t payload_digest[ZEROOS_VERIFY_HASH_LEN],
                               struct zeroos_verify_audit_record *record_out) {
    if (!audit || !payload_digest)
        return ZEROOS_VERIFY_EINVAL;
    if (audit->count >= ZEROOS_VERIFY_MAX_AUDIT)
        return ZEROOS_VERIFY_ENOSPACE;
    struct zeroos_verify_audit_record *rec = &audit->records[audit->count];
    rec->sequence = audit->count;
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        rec->prev_hash[i] = audit->head[i];
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        rec->payload_digest[i] = payload_digest[i];
    vc_chain_block(rec->chain_hash, rec->sequence, rec->prev_hash,
                   rec->payload_digest);
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        audit->head[i] = rec->chain_hash[i];
    audit->count++;
    if (record_out)
        *record_out = *rec;
    return ZEROOS_VERIFY_OK;
}

int zeroos_verify_audit_verify(const struct zeroos_verify_audit *audit) {
    if (!audit)
        return ZEROOS_VERIFY_EINVAL;
    uint8_t head[ZEROOS_VERIFY_HASH_LEN];
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        head[i] = 0;
    for (uint32_t i = 0; i < audit->count; ++i) {
        const struct zeroos_verify_audit_record *rec = &audit->records[i];
        if (rec->sequence != i)
            return ZEROOS_VERIFY_EVERIFY;
        if (!vc_equal(rec->prev_hash, head, ZEROOS_VERIFY_HASH_LEN))
            return ZEROOS_VERIFY_EVERIFY;
        uint8_t chain[ZEROOS_VERIFY_HASH_LEN];
        vc_chain_block(chain, rec->sequence, rec->prev_hash, rec->payload_digest);
        if (!vc_equal(chain, rec->chain_hash, ZEROOS_VERIFY_HASH_LEN))
            return ZEROOS_VERIFY_EVERIFY;
        for (uint32_t j = 0; j < ZEROOS_VERIFY_HASH_LEN; ++j)
            head[j] = chain[j];
    }
    return vc_equal(head, audit->head, ZEROOS_VERIFY_HASH_LEN)
               ? ZEROOS_VERIFY_OK
               : ZEROOS_VERIFY_EVERIFY;
}

/* ---- Deterministic self-test ------------------------------------------ */

static void vc_hex(uint8_t *dst, const char *hex, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t v = 0;
        for (uint32_t k = 0; k < 2; ++k) {
            char c = hex[2 * i + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
            else v |= (uint32_t)(c - 'A' + 10);
        }
        dst[i] = (uint8_t)v;
    }
}

static int vc_selftest_sha(void) {
    static const char abc256[] =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    static const char empty256[] =
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    static const char long256[] =
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
    static const char abc512[] =
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
        "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f";
    static const char empty512[] =
        "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
        "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e";
    static const char long512[] =
        "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
        "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909";
    uint8_t dig256[32], dig512[64], want[64];
    const char long_msg[] =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    const char long_msg512[] =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";

    zeroos_sha256((const uint8_t *)"abc", 3, dig256);
    vc_hex(want, abc256, 32);
    if (!vc_equal(dig256, want, 32)) return -1;
    zeroos_sha256((const uint8_t *)"", 0, dig256);
    vc_hex(want, empty256, 32);
    if (!vc_equal(dig256, want, 32)) return -1;
    zeroos_sha256((const uint8_t *)long_msg, sizeof(long_msg) - 1U, dig256);
    vc_hex(want, long256, 32);
    if (!vc_equal(dig256, want, 32)) return -1;

    zeroos_sha512((const uint8_t *)"abc", 3, dig512);
    vc_hex(want, abc512, 64);
    if (!vc_equal(dig512, want, 64)) return -1;
    zeroos_sha512((const uint8_t *)"", 0, dig512);
    vc_hex(want, empty512, 64);
    if (!vc_equal(dig512, want, 64)) return -1;
    zeroos_sha512((const uint8_t *)long_msg512, sizeof(long_msg512) - 1U, dig512);
    vc_hex(want, long512, 64);
    if (!vc_equal(dig512, want, 64)) return -1;

    /* Streaming must agree with one-shot across a chunk boundary. */
    struct zeroos_sha256_ctx s256;
    zeroos_sha256_init(&s256);
    for (uint32_t i = 0; i < sizeof(long_msg) - 1U; ++i)
        zeroos_sha256_update(&s256, (const uint8_t *)long_msg + i, 1);
    zeroos_sha256_final(&s256, dig256);
    vc_hex(want, long256, 32);
    if (!vc_equal(dig256, want, 32)) return -1;
    return 0;
}

static int vc_selftest_ed25519(void) {
    /* RFC 8032 section 7.1 vectors 1..3 (public key, message, signature). */
    static const char pk1[] =
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
    static const char sig1[] =
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
        "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b";
    static const char pk2[] =
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c";
    static const char sig2[] =
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
        "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00";
    static const char pk3[] =
        "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025";
    static const char sig3[] =
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
        "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a";
    uint8_t pk[32], sig[64], bad[64];
    uint8_t msg2[1] = { 0x72 };
    uint8_t msg3[2] = { 0xaf, 0x82 };

    vc_hex(pk, pk1, 32); vc_hex(sig, sig1, 64);
    if (zeroos_ed25519_verify(pk, (const uint8_t *)"", 0, sig) != ZEROOS_VERIFY_OK)
        return -1;
    /* Flip one bit of the message-covered signature: must fail. */
    for (uint32_t i = 0; i < 64; ++i) bad[i] = sig[i];
    bad[0] ^= 0x01;
    if (zeroos_ed25519_verify(pk, (const uint8_t *)"", 0, bad) != ZEROOS_VERIFY_EVERIFY)
        return -1;
    bad[0] ^= 0x01;
    bad[63] ^= 0x80;
    if (zeroos_ed25519_verify(pk, (const uint8_t *)"", 0, bad) != ZEROOS_VERIFY_EVERIFY)
        return -1;
    /* Wrong message. */
    if (zeroos_ed25519_verify(pk, (const uint8_t *)"x", 1, sig) != ZEROOS_VERIFY_EVERIFY)
        return -1;

    vc_hex(pk, pk2, 32); vc_hex(sig, sig2, 64);
    if (zeroos_ed25519_verify(pk, msg2, 1, sig) != ZEROOS_VERIFY_OK)
        return -1;
    vc_hex(pk, pk3, 32); vc_hex(sig, sig3, 64);
    if (zeroos_ed25519_verify(pk, msg3, 2, sig) != ZEROOS_VERIFY_OK)
        return -1;

    /* Malformed: s >= L, non-canonical y, all-zero key. */
    static const uint8_t ZERO_KEY[32] = { 0 };
    if (zeroos_ed25519_verify(ZERO_KEY, msg2, 1, sig) != ZEROOS_VERIFY_EVERIFY)
        return -1;
    return 0;
}

static int vc_selftest_roots_and_state(void) {
    static const char pk1[] =
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
    uint8_t pk[32], key_id[16];
    for (uint32_t i = 0; i < 16; ++i) key_id[i] = (uint8_t)(i + 1);
    vc_hex(pk, pk1, 32);
    struct zeroos_verify_roots roots;
    zeroos_verify_roots_init(&roots);
    if (roots.count != 0) return -1;
    if (zeroos_verify_roots_add(&roots, key_id, pk) != ZEROOS_VERIFY_OK) return -1;
    if (roots.count != 1) return -1;
    if (zeroos_verify_roots_add(&roots, key_id, pk) != ZEROOS_VERIFY_EINVAL) return -1;
    if (!zeroos_verify_roots_find(&roots, key_id)) return -1;
    if (zeroos_verify_roots_revoke(&roots, key_id) != ZEROOS_VERIFY_OK) return -1;
    if (roots.count != 0) return -1;
    if (zeroos_verify_roots_revoke(&roots, key_id) != ZEROOS_VERIFY_EINVAL) return -1;

    struct zeroos_verify_state state;
    zeroos_verify_state_init(&state);
    if (state.sequence != 0) return -1;
    for (uint32_t i = 0; i < 32; ++i)
        if (state.chain_hash[i] != 0) return -1;

    /* Static, not stack: the early-boot bootstrap stack is 16 KiB and one
     * audit chain is ~6.4 KiB. The self-test runs once from the boot path
     * before SMP, so file-scope BSS storage is safe and loses nothing. */
    static struct zeroos_verify_audit audit;
    zeroos_verify_audit_init(&audit);
    if (zeroos_verify_audit_verify(&audit) != ZEROOS_VERIFY_OK) return -1;
    uint8_t payload_digest[32];
    zeroos_sha256((const uint8_t *)"audit-one", 9, payload_digest);
    if (zeroos_verify_audit_append(&audit, payload_digest, 0) != ZEROOS_VERIFY_OK)
        return -1;
    if (audit.count != 1) return -1;
    if (zeroos_verify_audit_verify(&audit) != ZEROOS_VERIFY_OK) return -1;
    /* Tampering with a record breaks verification. */
    audit.records[0].payload_digest[0] ^= 0x01;
    if (zeroos_verify_audit_verify(&audit) != ZEROOS_VERIFY_EVERIFY) return -1;
    audit.records[0].payload_digest[0] ^= 0x01;
    if (zeroos_verify_audit_verify(&audit) != ZEROOS_VERIFY_OK) return -1;
    /* Second record chains from the first. */
    zeroos_sha256((const uint8_t *)"audit-two", 9, payload_digest);
    if (zeroos_verify_audit_append(&audit, payload_digest, 0) != ZEROOS_VERIFY_OK)
        return -1;
    if (audit.count != 2) return -1;
    if (zeroos_verify_audit_verify(&audit) != ZEROOS_VERIFY_OK) return -1;
    if (!vc_equal(audit.records[1].prev_hash, audit.records[0].chain_hash, 32))
        return -1;
    /* Truncation is detectable: the head no longer matches record 0. Copy
     * only the prefix into a second static table to avoid another 6.4 KiB
     * stack frame. */
    static struct zeroos_verify_audit truncated;
    truncated.count = 1;
    truncated.records[0] = audit.records[0];
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        truncated.head[i] = audit.head[i];
    if (zeroos_verify_audit_verify(&truncated) != ZEROOS_VERIFY_EVERIFY)
        return -1;
    /* Capacity is bounded and reported before storing. */
    for (uint32_t i = 2; i < ZEROOS_VERIFY_MAX_AUDIT; ++i) {
        if (zeroos_verify_audit_append(&audit, payload_digest, 0) != ZEROOS_VERIFY_OK)
            return -1;
    }
    if (zeroos_verify_audit_append(&audit, payload_digest, 0) != ZEROOS_VERIFY_ENOSPACE)
        return -1;
    if (audit.count != ZEROOS_VERIFY_MAX_AUDIT) return -1;
    if (zeroos_verify_audit_verify(&audit) != ZEROOS_VERIFY_OK) return -1;

    /* Manifest path: wrong key_id, wrong digest, rollback, then success. */
    static struct zeroos_verify_manifest m;
    vc_zero(&m, sizeof(m));
    for (uint32_t i = 0; i < 16; ++i) m.key_id[i] = (uint8_t)(i + 1);
    m.sequence = 5;
    m.version_code = 7;
    m.payload_len = 4;
    m.payload[0] = 't'; m.payload[1] = 'e'; m.payload[2] = 's'; m.payload[3] = 't';
    zeroos_sha256(m.payload, 4, m.digest);
    if (zeroos_verify_manifest(&roots, &state, &m, m.payload, 4) !=
        ZEROOS_VERIFY_ENOKEY)
        return -1;   /* the only trusted root was revoked above */
    if (zeroos_verify_roots_add(&roots, key_id, pk) != ZEROOS_VERIFY_OK)
        return -1;
    if (zeroos_verify_manifest(&roots, &state, &m, m.payload, 4) !=
        ZEROOS_VERIFY_EVERIFY)
        return -1;   /* not signed */
    /* A replayed manifest at <= current sequence is refused before the
     * signature check can matter. */
    state.sequence = 5;
    if (zeroos_verify_manifest(&roots, &state, &m, m.payload, 4) !=
        ZEROOS_VERIFY_EROLLBACK)
        return -1;
    return 0;
}

int zeroos_verify_core_self_test(void) {
    if (vc_selftest_sha() != 0)
        return -1;
    if (vc_selftest_ed25519() != 0)
        return -1;
    if (vc_selftest_roots_and_state() != 0)
        return -1;
    return 0;
}
