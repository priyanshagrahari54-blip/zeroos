#ifndef ZEROOS_DESKTOP_ZSHA_H
#define ZEROOS_DESKTOP_ZSHA_H

/* SHA-256 (FIPS 180-4), HMAC-SHA256 (RFC 2104) and HKDF (RFC 5869) for the
 * ZeroOS TLS client (ztls).  Freestanding: no heap, no libc.
 *
 * RAM: struct zsha256 = 108 bytes; all functions use caller storage only.
 * Not constant-time with respect to message length (inherent to Merkle-
 * Damgard padding), which is fine: the key-dependent work is branch-free in
 * the secret. */

#include <zeroos/desktop/common.h>

#define ZSHA256_DIGEST 32
#define ZSHA256_BLOCK 64
/* RFC 5869 section 2.3: L <= 255 * HashLen. */
#define ZHKDF_MAX_OUT (255 * ZSHA256_DIGEST)

struct zsha256 {
    uint32_t h[8];
    uint8_t block[ZSHA256_BLOCK];
    uint32_t block_len;
    uint64_t total_len; /* bytes hashed so far */
};

void zsha256_init(struct zsha256 *ctx);
void zsha256_update(struct zsha256 *ctx, const uint8_t *data, size_t len);
void zsha256_final(struct zsha256 *ctx, uint8_t out[ZSHA256_DIGEST]);
void zsha256_hash(const uint8_t *data, size_t len, uint8_t out[ZSHA256_DIGEST]);

/* HMAC-SHA256 one-shot. Keys longer than the block size are hashed first
 * (RFC 2104 section 2). */
void zhmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg,
                  size_t msg_len, uint8_t out[ZSHA256_DIGEST]);

/* HKDF-Extract(salt, IKM) -> PRK (RFC 5869 section 2.2).  An empty salt is
 * treated as HashLen zero bytes by HMAC itself. */
void zhkdf_extract(const uint8_t *salt, size_t salt_len, const uint8_t *ikm,
                   size_t ikm_len, uint8_t prk[ZSHA256_DIGEST]);

/* HKDF-Expand(PRK, info, L) (RFC 5869 section 2.3).
 * Returns 0, or -ZD_EINVAL when out_len > ZHKDF_MAX_OUT or prk is NULL. */
int zhkdf_expand(const uint8_t prk[ZSHA256_DIGEST], const uint8_t *info,
                 size_t info_len, uint8_t *out, size_t out_len);

/* ---- SHA-512 / SHA-384 (FIPS 180-4) ------------------------------------
 * Needed for modern certificate chains (ecdsa-with-SHA384, sha384WithRSA,
 * RSA-PSS-SHA384) and TLS 1.3 rsa_pss_rsae_sha384 / ecdsa_secp384r1_sha384.
 * Same house rules: freestanding, caller storage, explicit big-endian. */

#define ZSHA512_DIGEST 64
#define ZSHA384_DIGEST 48
#define ZSHA512_BLOCK 128

struct zsha512 {
    uint64_t h[8];
    uint8_t block[ZSHA512_BLOCK];
    uint32_t block_len;
    uint64_t total_lo, total_hi; /* 128-bit byte counter */
};

void zsha512_init(struct zsha512 *ctx);
void zsha512_update(struct zsha512 *ctx, const uint8_t *data, size_t len);
void zsha512_final(struct zsha512 *ctx, uint8_t out[ZSHA512_DIGEST]);
void zsha512_hash(const uint8_t *data, size_t len, uint8_t out[ZSHA512_DIGEST]);

/* SHA-384: SHA-512 compression, different IV, truncated to 48 bytes. */
void zsha384_init(struct zsha512 *ctx); /* same context type */
void zsha384_final(struct zsha512 *ctx, uint8_t out[ZSHA384_DIGEST]);
void zsha384_hash(const uint8_t *data, size_t len, uint8_t out[ZSHA384_DIGEST]);

#endif /* ZEROOS_DESKTOP_ZSHA_H */

/* ---- Keccak-256 (original Keccak, Ethereum's hash) --------------------
 * Used by web3.sha3() in the browser JS surface.  rate = 136 bytes,
 * domain byte 0x01 (NOT NIST SHA3's 0x06). */
void zkeccak256_hash(const uint8_t *data, size_t len,
                     uint8_t out[32]);
