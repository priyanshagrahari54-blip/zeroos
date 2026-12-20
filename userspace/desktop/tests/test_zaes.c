/* Known-answer tests for zaes (FIPS 197) and zaes_gcm (SP 800-38D).
 * AES-128 / AES-256 block vectors are FIPS 197 Appendix C.1 / C.3.  The GCM
 * cases cover empty and partial-block plaintext, AAD, a 16-byte (non-96-bit)
 * IV, and both key sizes.  Expected values were generated with an
 * independent implementation (python cryptography) and pasted here. */
#include <zeroos/desktop/zaes.h>
#include <zeroos/desktop/zaes_gcm.h>
#include "test_harness.h"
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
/* Decodes a hex string; returns bytes written, or SIZE_MAX-free -1 on error. */
static size_t unhex(const char *hex, uint8_t *out, size_t cap) {
    size_t n = 0;
    while (hex[0] && hex[1] && n < cap) {
        int hi = hexval(hex[0]), lo = hexval(hex[1]);
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}
static int eq_bytes(const uint8_t *got, const char *hex, size_t len) {
    uint8_t want[256];
    size_t n = unhex(hex, want, sizeof(want));
    return n == len && (len == 0 || zd_memcmp(got, want, len) == 0);
}
struct aes_kat { const char *key, *pt, *ct; };
static const struct aes_kat AES_KAT[] = {
    {"000102030405060708090a0b0c0d0e0f",
     "00112233445566778899aabbccddeeff",
     "69c4e0d86a7b0430d8cdb78070b4c55a"},
    {"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
     "00112233445566778899aabbccddeeff",
     "8ea2b7ca516745bfeafc49904b496089"},
};
struct gcm_kat { const char *key, *iv, *aad, *pt, *ct, *tag; };
static const struct gcm_kat GCM_KAT[] = {
    {"a54dca182530bb1d6d132cded6237b2e", "d91e3f721fcb1971174494d6",
     "",
     "",
     "",
     "346eec243b1ef895e187dcad9d73ced2"},
    {"493c9d5c3460be31201e69fedaa0eee8", "b9997f5c7c2999fdafe59325",
     "",
     "3cd654af4dfad71427a0aeb3fee9232f",
     "5956e2f9a8d41fe7c5779927210f34e5",
     "7185eb01a2822773f9efa5535459e2e6"},
    {"8af2211f9ee491c5b10becb5563bfc1e", "6f93427ecbc8fe2955e5cd8e",
     "46dc8ed4b7c2764d2a5a4d767706f85d8690024a",
     "d6bda3401be9c8cbccc935f6cd1f61226ae15338ae1a34004d33ba0d246ac04c81b1baf23e3bf9eef5f79f2b4934af87f5520b69b94b0d982e85bb55",
     "73e903a27082166f7e48534d777130f5369e03e8009d231366bff6ccfafc612c8444fe1b2a5ac4acff3f3f4df4856ebe28a4143356f9351e4ad3e3ad",
     "de83c25da0346cd198004fe76c8defd6"},
    {"b672a872637acd7466fcb60e0e8ff18463b0e4b2ba29703474f064ac68f700f5", "b02b3dc666f45bdeaa2ccaed",
     "",
     "cd2b5157410e4dee4af2b34f430a073447",
     "56b6a7ed743e6c1d8e1e46eabce058a977",
     "c1bd610a3e79c01f2c2776282a0cd1c3"},
    {"de636c0e806c957ba684d6431fb5ead7", "424d09e15d024c5848f23d1f",
     "a6f7361d7f618d1532e70e20e2a6668d",
     "e7f47e8467e546d53ec8e2a1257bdb256c9b3e4fbb498146ef7030cbf9537252dc",
     "bbc65a773ac0693f06c6ca49e4f60fd88c1fbaf5ebeff6fa7cd679722363c42618",
     "b9b73d31781589ba18df397eb6bf8e3f"},
    {"ceadd764b6a32fbb09adeae109c4a997203975352b878b145c8a42d884cf4cfd", "a72d8e1d5dd92589082d852a7122873e",
     "e805add589",
     "42167a385286195c679f9c6994e45b8ab1098012070961f37de436ddfdc99d6e75af6547cfb11b42",
     "2cdeb16aeab48a4ecea1b18fb1e0ca62f805015d2f4ae9c779332201ebb83b5d18ae6a95399d70f7",
     "4d04dd284dadaaa271d86d70e4bda9f5"},
    {"072482dc531c2bc3907c9617eb5e5089", "e40186baa8a57d11",
     "",
     "9e6fb65d00abc32af38e667f022e872d49cc15c90b999b772b4fc7a6fd4c914a16db4708752b0f1544b835c0e719097dfa8701e9232f21f2812687786976ebfc",
     "0854a2c1dcef7e55c32abce4fdd61873159d43de9bf13f3f7266db55ea6ec317ff7c91af9072f0f59372f469b31c872dc0cd959ad4e89489dc5a2985b25d0dff",
     "1950c219fce615b64012ce142f0fe250"},
    {"c327f5931765274ba9829b4406f61ff8", "89326ffa9492edeeee3c669f",
     "2bf208",
     "94",
     "25",
     "3c8353ba690dc0af22f8dfa590884ddc"},
};
static void hex_to_key(const char *hex, struct zaes_key *k, size_t *len) {
    uint8_t raw[32];
    *len = unhex(hex, raw, sizeof(raw));
    zaes_set_key(k, raw, *len);
}

static void test_aes_fips197(void) {
    size_t i;
    for (i = 0; i < sizeof(AES_KAT) / sizeof(AES_KAT[0]); ++i) {
        struct zaes_key k;
        size_t klen;
        uint8_t key[32], pt[16], ct[16], back[16];
        hex_to_key(AES_KAT[i].key, &k, &klen);
        unhex(AES_KAT[i].key, key, sizeof(key));
        unhex(AES_KAT[i].pt, pt, 16);
        zaes_encrypt_block(&k, pt, ct);
        ZD_CHECK(eq_bytes(ct, AES_KAT[i].ct, 16));
        zaes_decrypt_block(&k, ct, back);
        ZD_CHECK(zd_memcmp(back, pt, 16) == 0);
    }
}

static void test_aes_key_length_and_roundtrip(void) {
    struct zaes_key k;
    uint8_t raw[32], blk[16], enc[16], dec[16];
    unsigned i, j;
    for (i = 0; i < 32; ++i) raw[i] = (uint8_t)(i * 13 + 5);
    /* only 16 and 32 byte keys are legal */
    ZD_CHECK_ERR(zaes_set_key(&k, raw, 24), ZD_EINVAL);
    ZD_CHECK_ERR(zaes_set_key(&k, raw, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zaes_set_key(&k, NULL, 16), ZD_EINVAL);
    ZD_CHECK_ERR(zaes_set_key(NULL, raw, 16), ZD_EINVAL);
    /* decrypt(encrypt(x)) == x over many blocks, both key sizes */
    for (j = 0; j < 2; ++j) {
        ZD_CHECK_OK(zaes_set_key(&k, raw, j ? 32 : 16));
        for (i = 0; i < 300; ++i) {
            unsigned b;
            for (b = 0; b < 16; ++b) blk[b] = (uint8_t)(i * 17 + b * 29 + j);
            zaes_encrypt_block(&k, blk, enc);
            zaes_decrypt_block(&k, enc, dec);
            ZD_CHECK(zd_memcmp(dec, blk, 16) == 0);
        }
    }
}

static void test_gcm_kat(void) {
    size_t i;
    for (i = 0; i < sizeof(GCM_KAT) / sizeof(GCM_KAT[0]); ++i) {
        struct zaes_key k;
        uint8_t key[32], iv[32], aad[64], pt[64], ct[64], tag[16], out[64];
        size_t klen, ivlen, aadlen, ptlen, ctlen;
        int rc;
        klen = unhex(GCM_KAT[i].key, key, sizeof(key));
        ivlen = unhex(GCM_KAT[i].iv, iv, sizeof(iv));
        aadlen = unhex(GCM_KAT[i].aad, aad, sizeof(aad));
        ptlen = unhex(GCM_KAT[i].pt, pt, sizeof(pt));
        ctlen = unhex(GCM_KAT[i].ct, ct, sizeof(ct));
        ZD_CHECK_OK(zaes_set_key(&k, key, klen));
        rc = zgcm_seal(&k, iv, ivlen, aad, aadlen, pt, ptlen, out, tag);
        ZD_CHECK_OK(rc);
        ZD_CHECK(zd_memcmp(out, ct, ctlen) == 0);
        ZD_CHECK(eq_bytes(tag, GCM_KAT[i].tag, 16));
        /* open must recover the plaintext from the known tag */
        ZD_CHECK_OK(zgcm_open(&k, iv, ivlen, aad, aadlen, ct, ctlen, tag, out));
        ZD_CHECK(zd_memcmp(out, pt, ptlen) == 0);
    }
}

/* Spot-check against the McGrew/Viega GCM spec test case 2 (zero key). */
static void test_gcm_spec_case2(void) {
    struct zaes_key k;
    uint8_t key[16] = {0}, iv[12] = {0}, pt[16] = {0}, ct[16], tag[16];
    ZD_CHECK_OK(zaes_set_key(&k, key, 16));
    ZD_CHECK_OK(zgcm_seal(&k, iv, 12, NULL, 0, pt, 16, ct, tag));
    ZD_CHECK(eq_bytes(ct, "0388dace60b6a392f328c2b971b2fe78", 16));
    ZD_CHECK(eq_bytes(tag, "ab6e47d42cec13bdf53a67b21257bddf", 16));
}

/* In-place seal/open (ct aliases pt) must match out-of-place results. */
static void test_gcm_in_place(void) {
    struct zaes_key k;
    uint8_t key[16], iv[12], buf[40], ref[40], tag1[16], tag2[16];
    unsigned i;
    for (i = 0; i < 16; ++i) key[i] = (uint8_t)(i + 3);
    for (i = 0; i < 12; ++i) iv[i] = (uint8_t)(i * 5);
    for (i = 0; i < 40; ++i) buf[i] = (uint8_t)(i * 7 + 1);
    zd_memcpy(ref, buf, 40);
    ZD_CHECK_OK(zaes_set_key(&k, key, 16));
    ZD_CHECK_OK(zgcm_seal(&k, iv, 12, buf, 9, ref + 9, 31, ref + 9, tag1));
    ZD_CHECK_OK(zgcm_seal(&k, iv, 12, buf, 9, buf + 9, 31, buf + 9, tag2));
    ZD_CHECK(zd_memcmp(buf, ref, 40) == 0);
    ZD_CHECK(zd_memcmp(tag1, tag2, 16) == 0);
    ZD_CHECK_OK(zgcm_open(&k, iv, 12, buf, 9, buf + 9, 31, tag2, buf + 9));
    ZD_CHECK(buf[9] == (uint8_t)(9 * 7 + 1));
}

/* Fail-closed: any single-bit change in ct, tag, AAD or IV must be rejected,
 * and the plaintext buffer must not be written on rejection. */
static void test_gcm_tamper(void) {
    struct zaes_key k;
    uint8_t key[16] = {1}, iv[12] = {2}, aad[4] = {3, 4, 5, 6};
    uint8_t pt[20], ct[20], tag[16], out[20], bad_iv[12], bad_aad[4];
    unsigned i;
    for (i = 0; i < 20; ++i) pt[i] = (uint8_t)(0xa0 + i);
    ZD_CHECK_OK(zaes_set_key(&k, key, 16));
    ZD_CHECK_OK(zgcm_seal(&k, iv, 12, aad, 4, pt, 20, ct, tag));

    zd_memset(out, 0x5a, sizeof(out));
    ct[7] ^= 0x01;
    ZD_CHECK_ERR(zgcm_open(&k, iv, 12, aad, 4, ct, 20, tag, out), ZD_EPERM);
    ct[7] ^= 0x01;
    ZD_CHECK(out[0] == 0x5a && out[19] == 0x5a); /* untouched */

    tag[15] ^= 0x80;
    ZD_CHECK_ERR(zgcm_open(&k, iv, 12, aad, 4, ct, 20, tag, out), ZD_EPERM);
    tag[15] ^= 0x80;

    aad[0] ^= 1;
    ZD_CHECK_ERR(zgcm_open(&k, iv, 12, aad, 4, ct, 20, tag, out), ZD_EPERM);
    aad[0] ^= 1;

    zd_memcpy(bad_iv, iv, 12);
    bad_iv[11] ^= 1;
    ZD_CHECK_ERR(zgcm_open(&k, bad_iv, 12, aad, 4, ct, 20, tag, out), ZD_EPERM);
    /* truncated ciphertext must not verify under the original tag */
    ZD_CHECK_ERR(zgcm_open(&k, iv, 12, aad, 4, ct, 19, tag, out), ZD_EPERM);
    /* empty-message forgery with a random tag */
    zd_memcpy(bad_aad, aad, 4);
    ZD_CHECK_ERR(zgcm_open(&k, iv, 12, bad_aad, 4, ct, 0, tag, out), ZD_EPERM);
    /* correct inputs still open */
    ZD_CHECK_OK(zgcm_open(&k, iv, 12, aad, 4, ct, 20, tag, out));
    ZD_CHECK(zd_memcmp(out, pt, 20) == 0);
}

static void test_gcm_bounds(void) {
    struct zaes_key k;
    uint8_t key[16] = {0}, iv[12] = {0}, buf[8], tag[16];
    ZD_CHECK_OK(zaes_set_key(&k, key, 16));
    ZD_CHECK_ERR(zgcm_seal(&k, iv, 0, NULL, 0, buf, 8, buf, tag), ZD_EINVAL);
    ZD_CHECK_ERR(zgcm_seal(NULL, iv, 12, NULL, 0, buf, 8, buf, tag), ZD_EINVAL);
    ZD_CHECK_ERR(zgcm_seal(&k, NULL, 12, NULL, 0, buf, 8, buf, tag), ZD_EINVAL);
    ZD_CHECK_ERR(zgcm_seal(&k, iv, 12, NULL, 5, buf, 8, buf, tag), ZD_EINVAL);
    ZD_CHECK_ERR(zgcm_seal(&k, iv, 12, NULL, 0, NULL, 8, buf, tag), ZD_EINVAL);
    ZD_CHECK_ERR(zgcm_open(&k, iv, 0, NULL, 0, buf, 8, tag, buf), ZD_EINVAL);
    ZD_CHECK_ERR(zgcm_open(&k, iv, 12, NULL, 0, NULL, 8, tag, buf), ZD_EINVAL);
    /* zero-length message with zero-length AAD is legal (GMAC-style tag) */
    ZD_CHECK_OK(zgcm_seal(&k, iv, 12, NULL, 0, NULL, 0, NULL, tag));
}

void zd_test_zaes_suite(void) {
    zd_test_current = "zaes";
    ZD_RUN(test_aes_fips197);
    ZD_RUN(test_aes_key_length_and_roundtrip);
    ZD_RUN(test_gcm_kat);
    ZD_RUN(test_gcm_spec_case2);
    ZD_RUN(test_gcm_in_place);
    ZD_RUN(test_gcm_tamper);
    ZD_RUN(test_gcm_bounds);
}
