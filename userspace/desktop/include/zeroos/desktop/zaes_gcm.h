#ifndef ZEROOS_DESKTOP_ZAES_GCM_H
#define ZEROOS_DESKTOP_ZAES_GCM_H

/* AES-GCM authenticated encryption (NIST SP 800-38D) with a full 16-byte tag,
 * as used by TLS 1.2/1.3 AES-GCM cipher suites.
 *
 * GHASH uses the bit-serial multiply of SP 800-38D Algorithm 1: no tables,
 * no secret-dependent branches (the bit tests are done with masks), but also
 * slow (~1 cycle per bit-ish).  A 4-bit table version is the planned
 * performance follow-up; see docs/s5_bench.md once benchmarks exist.
 *
 * Open is verify-then-decrypt: the tag over the ciphertext is checked in
 * constant time BEFORE any plaintext is written, so a forged message never
 * releases bytes to the caller. */

#include <zeroos/desktop/zaes.h>

#define ZGCM_TAG 16
/* SP 800-38D section 5.2.1.1: plaintext <= 2^39 - 256 bits = 2^36 - 32 bytes. */
#define ZGCM_MAX_BYTES (((uint64_t)1 << 36) - 32)

/* Encrypts pt (pt_len bytes) into ct (may alias pt) and writes the tag.
 * iv_len must be >= 1 (96-bit IVs take the fast J0 path).  Returns 0 or
 * -ZD_EINVAL for bad arguments / oversize input. */
int zgcm_seal(const struct zaes_key *key, const uint8_t *iv, size_t iv_len,
              const uint8_t *aad, size_t aad_len, const uint8_t *pt,
              size_t pt_len, uint8_t *ct, uint8_t tag[ZGCM_TAG]);

/* Verifies tag, then decrypts ct into pt (may alias ct).  Returns 0 on
 * success, -ZD_EINVAL on argument error, and -ZD_EPERM on tag mismatch (in
 * which case pt is not written). */
int zgcm_open(const struct zaes_key *key, const uint8_t *iv, size_t iv_len,
              const uint8_t *aad, size_t aad_len, const uint8_t *ct,
              size_t ct_len, const uint8_t tag[ZGCM_TAG], uint8_t *pt);

#endif
