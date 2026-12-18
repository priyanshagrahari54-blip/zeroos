/* Strict Ed25519 detached-signature verification for ZeroOS.
 *
 * The arithmetic and RFC 8032 equation are provided by the vendored ORLP
 * implementation in ed25519_vendor/. This wrapper rejects non-canonical
 * scalars and points, small-order public keys, and identity keys before
 * invoking the reference verifier. All inputs are public; the variable-time
 * subgroup test is therefore appropriate for verification only.
 */
#include "ed25519_vendor/portable_types.h"
#include "crypto.h"
#include "ed25519_vendor/ed25519.h"
#include "ed25519_vendor/fe.h"
#include "ed25519_vendor/ge.h"

static const uint8_t ed25519_order[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
    0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
};

static const uint8_t field_prime[32] = {
    0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f
};

static int bytes_equal(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint8_t diff = 0;
    uint32_t i;
    for (i = 0; i < n; ++i)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

/* Little-endian scalar must be strictly less than the group order L. */
static int scalar_is_canonical(const uint8_t s[32]) {
    int i;
    for (i = 31; i >= 0; --i) {
        if (s[i] < ed25519_order[i])
            return 1;
        if (s[i] > ed25519_order[i])
            return 0;
    }
    return 0; /* S == L is invalid. */
}

/* The compressed Edwards y-coordinate (excluding its sign bit) must be
 * less than p = 2^255 - 19. Equal-to-p and larger encodings are noncanonical.
 */
static int point_y_is_canonical(const uint8_t point[32]) {
    int i;
    for (i = 31; i >= 0; --i) {
        uint8_t y = point[i];
        if (i == 31)
            y &= 0x7fu;
        if (y < field_prime[i])
            return 1;
        if (y > field_prime[i])
            return 0;
    }
    return 0;
}

static int point_is_identity(const uint8_t encoded[32]) {
    static const uint8_t identity[32] = {1};
    return bytes_equal(encoded, identity, 32);
}

/* Reject non-canonical encodings, identity, negative-zero, and points
 * outside the prime-order subgroup. ge_frombytes_* returns -A; multiplying
 * by L still yields identity iff the decoded point is in the main subgroup.
 * This is used for both public key A and signature commitment R: permissive R
 * decoding admits small-order/malleable encodings in some verifiers.
 */
static int point_is_strict(const uint8_t public_key[32]) {
    static const uint8_t zero_scalar[32] = {0};
    static const uint8_t identity[32] = {1};
    ge_p3 a;
    ge_p2 l_a;
    uint8_t encoded[32];
    uint8_t negated_encoding[32];
    uint8_t expected_negated[32];
    uint32_t i;

    if (!point_y_is_canonical(public_key) ||
        point_is_identity(public_key))
        return 0;
    if (ge_frombytes_negate_vartime(&a, public_key) != 0)
        return 0;

    /* x=0 has only one canonical sign bit: zero. */
    if (!fe_isnonzero(a.X) && (public_key[31] & 0x80u))
        return 0;

    /* Round-trip the decoded negative point and require a unique encoding. */
    ge_p3_tobytes(negated_encoding, &a);
    for (i = 0; i < 32; ++i)
        expected_negated[i] = public_key[i];
    expected_negated[31] ^= 0x80u;
    if (!bytes_equal(negated_encoding, expected_negated, 32))
        return 0;

    ge_double_scalarmult_vartime(&l_a, ed25519_order, &a, zero_scalar);
    ge_tobytes(encoded, &l_a);
    return bytes_equal(encoded, identity, 32);
}

int zeroos_ed25519_public_key_valid(
    const uint8_t public_key[ZEROOS_ED25519_PUBLIC_KEY_LEN]) {
    return public_key && point_is_strict(public_key);
}

int zeroos_ed25519_verify(const uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN],
                          const uint8_t *message, uint32_t message_len,
                          const uint8_t public_key[ZEROOS_ED25519_PUBLIC_KEY_LEN]) {
    if (!signature || !public_key || (!message && message_len != 0) ||
        message_len > ZEROOS_ED25519_MAX_MESSAGE_LEN)
        return ZCRYPTO_ERR;
    if (!scalar_is_canonical(signature + 32) ||
        !point_is_strict(signature) || !point_is_strict(public_key))
        return ZCRYPTO_AUTHFAIL;
    if (!ed25519_verify(signature, message, (size_t)message_len, public_key))
        return ZCRYPTO_AUTHFAIL;
    return ZCRYPTO_OK;
}
