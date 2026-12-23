#ifndef ZEROOS_DESKTOP_ZRSA_H
#define ZEROOS_DESKTOP_ZRSA_H

/* RSA signature VERIFICATION only (client side of TLS / X.509 chains):
 *   - RSASSA-PKCS1-v1_5 with SHA-256 (RFC 8017 section 8.2.2)
 *   - RSASSA-PSS with SHA-256 and MGF1-SHA256 (RFC 8017 section 8.1.2)
 * Public-key operation only: s^e mod n via Montgomery multiplication on
 * 32-bit limbs.  Inputs are public, so the data-dependent final subtraction
 * is acceptable.  Moduli up to 4096 bits.
 *
 * RAM: struct zrsa_pub = 520 bytes.  Scratch lives on the stack (~1.5 KB at
 * 4096 bits). */

#include <zeroos/desktop/common.h>

#define ZRSA_MAX_MODULUS_BYTES 512 /* 4096-bit */
#define ZRSA_MAX_EXP_BYTES 8

struct zrsa_pub {
    uint8_t n[ZRSA_MAX_MODULUS_BYTES]; /* big-endian modulus */
    uint32_t n_len;                    /* bytes in n, no leading zeros */
    uint8_t e[ZRSA_MAX_EXP_BYTES];     /* big-endian public exponent */
    uint32_t e_len;                    /* 1..8 */
};

/* Parse n and e from big-endian byte strings. Rejects an even or zero
 * modulus, a modulus larger than 4096 bits, and an exponent that is zero or
 * longer than 8 bytes. */
int zrsa_pub_init(struct zrsa_pub *pub, const uint8_t *n, size_t n_len,
                  const uint8_t *e, size_t e_len);

/* PKCS#1 v1.5 verify of a SHA-256 digest (32 bytes). Returns 0 when valid,
 * -ZD_EPERM when the signature does not verify, -ZD_EINVAL on bad args. */
int zrsa_verify_pkcs1_sha256(const struct zrsa_pub *pub, const uint8_t *sig,
                             size_t sig_len, const uint8_t digest[32]);

/* PSS verify with SHA-256 / MGF1-SHA256 and the given salt length (TLS 1.3
 * rsa_pss_rsae_sha256 uses salt_len = 32). Same return convention. */
int zrsa_verify_pss_sha256(const struct zrsa_pub *pub, const uint8_t *sig,
                           size_t sig_len, const uint8_t digest[32],
                           size_t salt_len);

#endif

/* Hash-generic forms: digest_len selects the hash (32 = SHA-256,
 * 48 = SHA-384).  These cover sha384WithRSAEncryption certificate
 * signatures and TLS 1.3 rsa_pss_rsae_sha384. */
int zrsa_verify_pkcs1(const struct zrsa_pub *pub, const uint8_t *sig,
                      size_t sig_len, const uint8_t *digest,
                      size_t digest_len);
int zrsa_verify_pss(const struct zrsa_pub *pub, const uint8_t *sig,
                    size_t sig_len, const uint8_t *digest, size_t digest_len,
                    size_t salt_len);
