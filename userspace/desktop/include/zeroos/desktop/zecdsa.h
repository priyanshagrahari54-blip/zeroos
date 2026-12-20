#ifndef ZEROOS_DESKTOP_ZECDSA_H
#define ZEROOS_DESKTOP_ZECDSA_H

/* ECDSA over NIST P-256 (secp256r1), verification only (SEC 1 v2 section 4.1.4,
 * FIPS 186-4 section 6.4).  Used for ECDSA certificate chains and TLS 1.2/1.3
 * ecdsa_secp256r1_sha256 signatures.  The message digest is SHA-256 (32 bytes,
 * exactly the group order's bit length, so no truncation happens).
 *
 * Arithmetic: 8 x 32-bit limbs, Montgomery multiplication (CIOS), Jacobian
 * point coordinates.  Verification touches only public data, so variable-time
 * scalar multiplication is acceptable here (no secret scalars are used).
 *
 * RAM: all state on the stack (< 1 KB). */

#include <zeroos/desktop/common.h>

/* Verifies a raw (r, s) signature, both 32-byte big-endian.  The public key is
 * affine (x, y), 32 bytes each.  Returns 0 when valid, -ZD_EPERM when the
 * signature does not verify (including r or s out of range), -ZD_EINVAL when
 * the public key is not a point on the curve or an argument is NULL. */
int zecdsa_p256_verify(const uint8_t pub_x[32], const uint8_t pub_y[32],
                       const uint8_t digest[32], const uint8_t r[32],
                       const uint8_t s[32]);

/* Same, with the signature in strict ASN.1 DER: SEQUENCE { INTEGER r, INTEGER s }
 * (ECDSA-Sig-Value, RFC 3279 section 2.2.3).  Rejects non-minimal integers,
 * negative integers, and trailing bytes.  Returns -ZD_EINVAL for malformed DER. */
int zecdsa_p256_verify_der(const uint8_t pub_x[32], const uint8_t pub_y[32],
                           const uint8_t digest[32], const uint8_t *der, uint32_t len);

#endif
