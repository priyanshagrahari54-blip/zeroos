/* RFC 8439 test vectors for kernel/crypto.c.
 *
 * Sources (exact, fetched from rfc-editor.org/rfc/rfc8439.txt):
 *   2.3.2 ChaCha20 block function   2.4.2 ChaCha20 cipher
 *   2.5.2 Poly1305 MAC              2.6.2 Poly1305 key generation
 *   2.8.2 AEAD_CHACHA20_POLY1305
 * Plus negative cases: wrong key, tampered tag, tampered ciphertext,
 * tampered AAD — all must fail with ZCRYPTO_AUTHFAIL and zero output. */
#include <assert.h>
#include <stdio.h>
#include "../kernel/crypto.h"

static int checks;

static void expect(int cond, const char *what) {
    checks++;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(cond);
    }
}

static int bytes_eq(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int all_zero(const uint8_t *a, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++)
        if (a[i])
            return 0;
    return 1;
}

static void hex_fill(uint8_t *dst, const char *hex, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++) {
        unsigned v = 0, j;
        for (j = 0; j < 2; j++) {
            char c = hex[2 * i + j];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else assert(0);
        }
        dst[i] = (uint8_t)v;
    }
}

/* RFC 8439 2.3.2 — block function */
static void test_block(void) {
    uint8_t key[32], nonce[12], out[64], want[64];

    hex_fill(key, "000102030405060708090a0b0c0d0e0f"
                  "101112131415161718191a1b1c1d1e1f", 32);
    hex_fill(nonce, "000000090000004a00000000", 12);
    hex_fill(want, "10f1e7e4d13b5915500fdd1fa32071c4"
                   "c7d1f4c733c068030422aa9ac3d46c4e"
                   "d2826446079faa0914c2d705d98b02a2"
                   "b5129cd1de164eb9cbd083e8a2503c4e", 64);
    zeroos_chacha20_block(key, 1u, nonce, out);
    expect(bytes_eq(out, want, 64), "chacha20 block vector (2.3.2)");
}

/* RFC 8439 2.4.2 — stream cipher, 114-byte plaintext */
static const uint8_t sunscreen_pt[] =
    "Ladies and Gentlemen of the class of '99: If I "
    "could offer you only one tip for the future, sunscreen would be it.";
enum { SUNSCREEN_PT_LEN = sizeof(sunscreen_pt) - 1U };
_Static_assert(SUNSCREEN_PT_LEN == 114U, "RFC 8439 plaintext length");

static const uint8_t sunscreen_ct_24[SUNSCREEN_PT_LEN] = {
    0x6e,0x2e,0x35,0x9a,0x25,0x68,0xf9,0x80,0x41,0xba,0x07,0x28,0xdd,0x0d,0x69,0x81,
    0xe9,0x7e,0x7a,0xec,0x1d,0x43,0x60,0xc2,0x0a,0x27,0xaf,0xcc,0xfd,0x9f,0xae,0x0b,
    0xf9,0x1b,0x65,0xc5,0x52,0x47,0x33,0xab,0x8f,0x59,0x3d,0xab,0xcd,0x62,0xb3,0x57,
    0x16,0x39,0xd6,0x24,0xe6,0x51,0x52,0xab,0x8f,0x53,0x0c,0x35,0x9f,0x08,0x61,0xd8,
    0x07,0xca,0x0d,0xbf,0x50,0x0d,0x6a,0x61,0x56,0xa3,0x8e,0x08,0x8a,0x22,0xb6,0x5e,
    0x52,0xbc,0x51,0x4d,0x16,0xcc,0xf8,0x06,0x81,0x8c,0xe9,0x1a,0xb7,0x79,0x37,0x36,
    0x5a,0xf9,0x0b,0xbf,0x74,0xa3,0x5b,0xe6,0xb4,0x0b,0x8e,0xed,0xf2,0x78,0x5e,0x42,
    0x87,0x4d
};

static void test_cipher(void) {
    uint8_t key[32], nonce[12], out[SUNSCREEN_PT_LEN], back[SUNSCREEN_PT_LEN];

    hex_fill(key, "000102030405060708090a0b0c0d0e0f"
                  "101112131415161718191a1b1c1d1e1f", 32);
    hex_fill(nonce, "000000000000004a00000000", 12);
    zeroos_chacha20_xor(key, 1u, nonce, sunscreen_pt, out, SUNSCREEN_PT_LEN);
    expect(bytes_eq(out, sunscreen_ct_24, SUNSCREEN_PT_LEN), "chacha20 cipher vector (2.4.2)");
    zeroos_chacha20_xor(key, 1u, nonce, out, back, SUNSCREEN_PT_LEN);
    expect(bytes_eq(back, sunscreen_pt, SUNSCREEN_PT_LEN), "chacha20 decrypt roundtrip");
}

/* RFC 8439 2.5.2 — Poly1305 MAC */
static void test_poly1305(void) {
    uint8_t key[32], tag[16], want[16];
    static const uint8_t msg[] = "Cryptographic Forum Research Group";
    enum { POLY1305_MSG_LEN = sizeof(msg) - 1U };
    _Static_assert(POLY1305_MSG_LEN == 34U, "RFC 8439 Poly1305 message length");

    hex_fill(key, "85d6be7857556d337f4452fe42d506a8"
                  "0103808afb0db2fd4abff6af4149f51b", 32);
    hex_fill(want, "a8061dc1305136c6c22b8baf0c0127a9", 16);
    zeroos_poly1305(key, msg, POLY1305_MSG_LEN, tag);
    expect(bytes_eq(tag, want, 16), "poly1305 vector (2.5.2)");

    /* Streaming split must equal one-shot. */
    {
        struct zeroos_poly1305_ctx ctx;
        uint8_t tag2[16];
        zeroos_poly1305_init(&ctx, key);
        zeroos_poly1305_update(&ctx, msg, 10);
        zeroos_poly1305_update(&ctx, msg + 10, 9);
        zeroos_poly1305_update(&ctx, msg + 19, POLY1305_MSG_LEN - 19U);
        zeroos_poly1305_final(&ctx, tag2);
        expect(bytes_eq(tag2, want, 16), "poly1305 streaming split");
    }
    /* Empty message: tag == s. */
    {
        uint8_t tag3[16];
        zeroos_poly1305(key, 0, 0, tag3);
        expect(bytes_eq(tag3, key + 16, 16), "poly1305 empty message = s");
    }
}

/* RFC 8439 2.6.2 — Poly1305 key generation from ChaCha20 */
static void test_key_gen(void) {
    uint8_t key[32], nonce[12], otk[32], want[32];

    hex_fill(key, "808182838485868788898a8b8c8d8e8f"
                  "909192939495969798999a9b9c9d9e9f", 32);
    hex_fill(nonce, "000000000001020304050607", 12);
    hex_fill(want, "8ad5a08b905f81cc815040274ab29471"
                   "a833b637e3fd0da508dbb8e2fdd1a646", 32);
    zeroos_poly1305_key_gen(key, nonce, otk);
    expect(bytes_eq(otk, want, 32), "poly1305 keygen vector (2.6.2)");
}

/* RFC 8439 2.8.2 — AEAD encrypt, decrypt, and negatives */
static void test_aead(void) {
    uint8_t key[32], nonce[12], aad[12];
    uint8_t ct[SUNSCREEN_PT_LEN], tag[16], want_ct[SUNSCREEN_PT_LEN], want_tag[16];
    uint8_t pt[SUNSCREEN_PT_LEN], key2[32];
    uint32_t i;

    hex_fill(key, "808182838485868788898a8b8c8d8e8f"
                  "909192939495969798999a9b9c9d9e9f", 32);
    hex_fill(nonce, "070000004041424344454647", 12);
    hex_fill(aad, "50515253c0c1c2c3c4c5c6c7", 12);
    hex_fill(want_ct, "d31a8d34648e60db7b86afbc53ef7ec2"
                      "a4aded51296e08fea9e2b5a736ee62d6"
                      "3dbea45e8ca9671282fafb69da92728b"
                      "1a71de0a9e060b2905d6a5b67ecd3b36"
                      "92ddbd7f2d778b8c9803aee328091b58"
                      "fab324e4fad675945585808b4831d7bc"
                      "3ff4def08e4b7a9de576d26586cec64b"
                      "6116", SUNSCREEN_PT_LEN);
    hex_fill(want_tag, "1ae10b594f09e26a7e902ecbd0600691", 16);

    expect(zeroos_aead_encrypt(key, nonce, aad, 12, sunscreen_pt, SUNSCREEN_PT_LEN,
                               ct, tag) == ZCRYPTO_OK,
           "aead encrypt status");
    expect(bytes_eq(ct, want_ct, SUNSCREEN_PT_LEN), "aead ciphertext vector (2.8.2)");
    expect(bytes_eq(tag, want_tag, 16), "aead tag vector (2.8.2)");

    expect(zeroos_aead_decrypt(key, nonce, aad, 12, ct, SUNSCREEN_PT_LEN, tag, pt) ==
               ZCRYPTO_OK,
           "aead decrypt status");
    expect(bytes_eq(pt, sunscreen_pt, SUNSCREEN_PT_LEN), "aead decrypt roundtrip");

    /* Wrong key must fail and zero the output. */
    for (i = 0; i < 32; i++)
        key2[i] = (uint8_t)(key[i] ^ 0xa5);
    for (i = 0; i < SUNSCREEN_PT_LEN; i++)
        pt[i] = 0x5a;
    expect(zeroos_aead_decrypt(key2, nonce, aad, 12, ct, SUNSCREEN_PT_LEN, tag, pt) ==
               ZCRYPTO_AUTHFAIL,
           "aead wrong key rejected");
    expect(all_zero(pt, SUNSCREEN_PT_LEN), "aead wrong key zeroes output");

    /* Tampered tag. */
    for (i = 0; i < SUNSCREEN_PT_LEN; i++)
        pt[i] = 0x5a;
    tag[0] ^= 1;
    expect(zeroos_aead_decrypt(key, nonce, aad, 12, ct, SUNSCREEN_PT_LEN, tag, pt) ==
               ZCRYPTO_AUTHFAIL,
           "aead tampered tag rejected");
    expect(all_zero(pt, SUNSCREEN_PT_LEN), "aead tampered tag zeroes output");
    tag[0] ^= 1;

    /* Tampered ciphertext. */
    for (i = 0; i < SUNSCREEN_PT_LEN; i++)
        pt[i] = 0x5a;
    ct[40] ^= 0x80;
    expect(zeroos_aead_decrypt(key, nonce, aad, 12, ct, SUNSCREEN_PT_LEN, tag, pt) ==
               ZCRYPTO_AUTHFAIL,
           "aead tampered ciphertext rejected");
    expect(all_zero(pt, SUNSCREEN_PT_LEN), "aead tampered ciphertext zeroes output");
    ct[40] ^= 0x80;

    /* Tampered AAD. */
    for (i = 0; i < SUNSCREEN_PT_LEN; i++)
        pt[i] = 0x5a;
    aad[3] ^= 0x10;
    expect(zeroos_aead_decrypt(key, nonce, aad, 12, ct, SUNSCREEN_PT_LEN, tag, pt) ==
               ZCRYPTO_AUTHFAIL,
           "aead tampered aad rejected");
    aad[3] ^= 0x10;

    /* Argument guards. */
    expect(zeroos_aead_encrypt(0, nonce, aad, 12, sunscreen_pt, SUNSCREEN_PT_LEN, ct,
                               tag) == ZCRYPTO_ERR,
           "aead encrypt null key rejected");
    expect(zeroos_aead_decrypt(key, nonce, aad, 12, ct, SUNSCREEN_PT_LEN, 0, pt) ==
               ZCRYPTO_ERR,
           "aead decrypt null tag rejected");
    expect(zeroos_aead_encrypt(key, nonce, 0, 7, sunscreen_pt, SUNSCREEN_PT_LEN, ct,
                               tag) == ZCRYPTO_ERR,
           "aead encrypt null aad with length rejected");
}

/* RFC 8032 section 7.1 Ed25519 vectors plus strict-encoding negatives. */
static void test_ed25519(void) {
    uint8_t public_key[32], signature[64], tampered[64];
    uint8_t bad_key[32], message = 0x72;

    hex_fill(public_key,
             "d75a980182b10ab7d54bfed3c964073a"
             "0ee172f3daa62325af021a68f707511a", 32);
    hex_fill(signature,
             "e5564300c360ac729086e2cc806e828a"
             "84877f1eb8e5d974d873e06522490155"
             "5fb8821590a33bacc61e39701cf9b46b"
             "d25bf5f0595bbe24655141438e7a100b", 64);
    expect(zeroos_ed25519_verify(signature, 0, 0, public_key) == ZCRYPTO_OK,
           "Ed25519 RFC 8032 empty-message vector");

    /* R is a curve point, not an unchecked opaque prefix: canonical encoding,
     * non-identity and prime-order subgroup checks apply to it too. */
    for (uint32_t i = 0; i < 64; ++i)
        tampered[i] = signature[i];
    hex_fill(tampered,
             "edffffffffffffffffffffffffffffffff"
             "ffffffffffffffffffffffffffffff7f", 32);
    expect(zeroos_ed25519_verify(tampered, 0, 0, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 non-canonical R encoding rejected");
    for (uint32_t i = 0; i < 64; ++i)
        tampered[i] = signature[i];
    for (uint32_t i = 0; i < 32; ++i)
        tampered[i] = 0;
    tampered[0] = 1;
    expect(zeroos_ed25519_verify(tampered, 0, 0, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 identity R rejected");
    for (uint32_t i = 0; i < 64; ++i)
        tampered[i] = signature[i];
    hex_fill(tampered,
             "ecffffffffffffffffffffffffffffffff"
             "ffffffffffffffffffffffffffffff7f", 32);
    expect(zeroos_ed25519_verify(tampered, 0, 0, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 low-order R rejected");
    for (uint32_t i = 0; i < 64; ++i)
        tampered[i] = signature[i];
    for (uint32_t i = 1; i < 32; ++i)
        tampered[i] = 0;
    tampered[0] = 1;
    tampered[31] = 0x80;
    expect(zeroos_ed25519_verify(tampered, 0, 0, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 negative-zero R encoding rejected");

    signature[0] ^= 1;
    expect(zeroos_ed25519_verify(signature, 0, 0, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 modified R rejected");
    signature[0] ^= 1;

    /* S=L is the classic malleability case: reject before equation check. */
    for (uint32_t i = 0; i < 32; ++i)
        tampered[i] = signature[i];
    hex_fill(tampered + 32,
             "edd3f55c1a631258d69cf7a2def9de14"
             "00000000000000000000000000000010", 32);
    expect(zeroos_ed25519_verify(tampered, 0, 0, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 non-canonical S=L rejected");

    /* RFC vector 2 validates the non-empty message path. */
    hex_fill(public_key,
             "3d4017c3e843895a92b70aa74d1b7ebc"
             "9c982ccf2ec4968cc0cd55f12af4660c", 32);
    hex_fill(signature,
             "92a009a9f0d4cab8720e820b5f642540"
             "a2b27b5416503f8fb3762223ebdb69da"
             "085ac1e43e15996e458f3613d0f11d8c"
             "387b2eaeb4302aeeb00d291612bb0c00", 64);
    expect(zeroos_ed25519_verify(signature, &message, 1, public_key) ==
               ZCRYPTO_OK,
           "Ed25519 RFC 8032 one-byte-message vector");
    message ^= 1;
    expect(zeroos_ed25519_verify(signature, &message, 1, public_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 modified message rejected");
    message ^= 1;

    /* y=p is a non-canonical encoding; identity and order-two keys are
     * rejected even though they can decode to curve points. */
    hex_fill(bad_key,
             "edffffffffffffffffffffffffffffffff"
             "ffffffffffffffffffffffffffffff7f", 32);
    expect(zeroos_ed25519_verify(signature, &message, 1, bad_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 non-canonical public-key y rejected");
    for (uint32_t i = 0; i < 32; ++i)
        bad_key[i] = 0;
    bad_key[0] = 1;
    expect(zeroos_ed25519_verify(signature, &message, 1, bad_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 identity public key rejected");
    for (uint32_t i = 0; i < 32; ++i)
        bad_key[i] = 0xff;
    bad_key[0] = 0xec;
    bad_key[31] = 0x7f;
    expect(zeroos_ed25519_verify(signature, &message, 1, bad_key) ==
               ZCRYPTO_AUTHFAIL,
           "Ed25519 low-order public key rejected");

    expect(zeroos_ed25519_verify(0, 0, 0, public_key) == ZCRYPTO_ERR,
           "Ed25519 NULL signature rejected");
    expect(zeroos_ed25519_verify(signature, 0, 1, public_key) == ZCRYPTO_ERR,
           "Ed25519 NULL non-empty message rejected");
    expect(zeroos_ed25519_verify(signature, &message,
                                  ZEROOS_ED25519_MAX_MESSAGE_LEN + 1u,
                                  public_key) == ZCRYPTO_ERR,
           "Ed25519 oversized message rejected");
}

int main(void) {
    test_block();
    test_cipher();
    test_poly1305();
    test_key_gen();
    test_aead();
    test_ed25519();
    printf("checks=%d failures=0\n", checks);
    return 0;
}
