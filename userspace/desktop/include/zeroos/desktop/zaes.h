#ifndef ZEROOS_DESKTOP_ZAES_H
#define ZEROOS_DESKTOP_ZAES_H

/* AES-128 / AES-256 block cipher (FIPS 197) for the ZeroOS TLS client.
 *
 * Implementation: byte-oriented reference rounds (SubBytes/ShiftRows/
 * MixColumns on a 16-byte state) with the S-box derived at first use from
 * GF(2^8) inversion plus the FIPS 197 affine map, so no 256-entry table is
 * hand-typed.  NOT constant-time: the S-box lookups are data-dependent
 * memory accesses (cache-timing prone).  Acceptable for v1 as the design
 * doc states; an AES-NI path behind __AES__ is a later optimisation.
 *
 * RAM: struct zaes_key = 244 bytes (240 round-key bytes + rounds + pad). */

#include <zeroos/desktop/common.h>

#define ZAES_BLOCK 16

struct zaes_key {
    uint8_t rk[240];   /* expanded round keys, up to 15 rounds */
    unsigned rounds;   /* 10 (AES-128) or 14 (AES-256) */
};

/* key_len must be 16 (AES-128) or 32 (AES-256); else -ZD_EINVAL. */
int zaes_set_key(struct zaes_key *key, const uint8_t *raw, size_t key_len);
void zaes_encrypt_block(const struct zaes_key *key, const uint8_t in[ZAES_BLOCK],
                        uint8_t out[ZAES_BLOCK]);
void zaes_decrypt_block(const struct zaes_key *key, const uint8_t in[ZAES_BLOCK],
                        uint8_t out[ZAES_BLOCK]);

#endif
