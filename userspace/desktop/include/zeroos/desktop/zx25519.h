#ifndef ZEROOS_DESKTOP_ZX25519_H
#define ZEROOS_DESKTOP_ZX25519_H

/* X25519 Diffie-Hellman (RFC 7748 section 5).
 *
 * Field: GF(2^255 - 19) in 16 signed 64-bit limbs of 16 bits (TweetNaCl
 * layout).  Montgomery ladder over all 255 bits with branch-free conditional
 * swaps, so the control flow does not depend on the scalar.
 *
 * Caller contract: scalar is any 32 bytes (clamped internally per RFC 7748
 * section 5); u is the peer's 32-byte little-endian u-coordinate (bit 255 is
 * masked, as the RFC requires).  The all-zero output (low-order peer point)
 * is rejected with -ZD_EINVAL, as section 6 recommends.
 *
 * RAM: no heap; stack use ~ 1 KB. */

#include <zeroos/desktop/common.h>

#define ZX25519_LEN 32

/* out = X25519(scalar, u) */
int zx25519(uint8_t out[ZX25519_LEN], const uint8_t scalar[ZX25519_LEN],
            const uint8_t u[ZX25519_LEN]);

/* out = X25519(scalar, 9): public key derivation. Never fails for a valid
 * scalar; returns 0. */
int zx25519_base(uint8_t out[ZX25519_LEN], const uint8_t scalar[ZX25519_LEN]);

#endif
