/* zeme.h - AES-128-CTR CENC 'cenc' decrypt (ClearKey) for ZeroOS media.
 *
 * Common Encryption (ISO/IEC 23001-7) subsample decrypt, the ClearKey path
 * a browser uses for MSE/EME streams. Design targets the Lenovo G560 class
 * (2010 Arrandale/Pention, 2-3 GB RAM, no AES-NI on the common SKUs):
 *  - encrypt-only AES-128 core with a single 256-byte S-box (L1-resident),
 *  - zero heap: caller owns the context (~200 bytes) and the sample buffer,
 *  - CTR keystream is pure XOR, so 720p/1080p decrypt is memory-bound, not
 *    CPU-bound even without AES-NI.
 *
 * Semantics (ISO/IEC 23001-7 'cenc' scheme, full-sample and subsample):
 *  - 16-byte IV: counter block starts at the IV and increments as a 128-bit
 *    big-endian integer per AES block.
 *  - Subsamples: `bytes_of_clear_data` bytes pass through untouched; the
 *    following protected bytes are CTR-decrypted. The keystream advances
 *    over protected bytes only and is continuous across subsamples of a
 *    sample (the counter is not reset at subsample boundaries).
 */
#ifndef ZEROOS_DESKTOP_ZEME_H
#define ZEROOS_DESKTOP_ZEME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZEME_KEY_LEN 16
#define ZEME_IV_LEN  16

/* Error codes (negative returns). */
#define ZEME_EINVAL 22   /* bad argument */
#define ZEME_ESTATE 60   /* no key set / state not ready */

struct zeme_subsample {
    uint32_t clear;      /* bytes of clear data at the start */
    uint32_t protected;  /* following encrypted bytes */
};

struct zeme_ctx {
    uint32_t rk[44];   /* AES-128 expanded round keys */
    uint8_t  have_key;
};

/* Install a ClearKey key (AES-128 key schedule). */
int zeme_set_key(struct zeme_ctx *c, const uint8_t key[ZEME_KEY_LEN]);

/* AES-CTR keystream XOR in place over buf[0..len). `iv` is the 16-byte
 * sample counter block; `block_offset` is the starting AES block index
 * within the sample (usually 0; lets a caller continue a stream). */
int zeme_ctr_xor(struct zeme_ctx *c, const uint8_t iv[ZEME_IV_LEN],
                 uint32_t block_offset, uint8_t *buf, uint32_t len);

/* Decrypt one CENC sample in place.
 *  - subs == NULL: full-sample encryption (whole buffer CTR-decrypted).
 *  - subs != NULL: subsample layout; the protected regions are decrypted
 *    with one continuous keystream across the whole sample. */
int zeme_decrypt_sample(struct zeme_ctx *c, const uint8_t iv[ZEME_IV_LEN],
                        uint8_t *buf, uint32_t len,
                        const struct zeme_subsample *subs, uint32_t nsubs);

#ifdef __cplusplus
}
#endif
#endif /* ZEROOS_DESKTOP_ZEME_H */
