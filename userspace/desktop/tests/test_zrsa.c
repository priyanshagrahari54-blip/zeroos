/* Known-answer tests for zrsa.  Vectors: RSA-2048 and RSA-1024 keys with
 * e = 65537; signatures over SHA-256 of a fixed message, produced by python
 * cryptography (PKCS#1 v1.5, PSS with salt 32 and PSS with salt 0).  A
 * tampered signature, wrong digest, s >= n, and malformed keys must fail. */

#include <zeroos/desktop/zrsa.h>
#include "test_harness.h"

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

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

struct rsa_kat { const char *n, *digest, *pkcs1, *pss32, *pss0; };
static const struct rsa_kat KAT[] = {
    {"97599292efd01f21c99007a365b91f7d4e10b3b70223f9d6e1a1f4141c08b1b804b094abbc4986782b792d99cb1e80ef4cf5b0dffaea13184d1ff63200e740ec0f6a7d36334be7e26cb46f37b1aec2078f730efb7b0d30f85aa342214743b83e1fdb7685f2e12c6c2525a50752bec31d96a0be7d1ab18517846e53c7af6ce26516a04005cf41985336adc646058bf3d6b7e73ae00f6295211791b96ac56153f08effadbef5d991295fc447deb29224bb58ae11fba4655fb900fc4a0900607e9da5aae31d584395c694afe7de0282c8f381e16b7aab1b39bde49324f8326284bfd808d38e60761708142bb87259aa23ee8d23987f46eb1b353910ab3456f6bd3b",
     "83c18a84df7745ce838bc4868cf3e2be413db10da9edee07b17bfa411a900c5a",
     "3c05be0e7bb3de473c93165fb1f4d8a2df6c03e67a6ab9ae9686543fafd8ea1a524882b52614dc990868d4caca6f7a944e7d54962707d943bad51ec7f45461cf465b680982f781c9cae0c0ac8cce06746fa2ae68cd154eaf9de1eff48e87eddde5f032c13f221075eb62a4e3ee2f1d47fa118a8ab639c57c41f2c8921ee5e74878f1ea8c36f6789c914285e947a598fc07aa0b883cf961a1afb3e184983fdd040f581972f18363d91452805c0b031aa2f07810939206239539b9595898e5f6b3a41b6d8edca094a86d4f0963ab0c660f64155ff76cf61de6a194fe5e766c729af423968a5d795f7cda5dbec4612cc6cab841d0fad95bad26f8472e9a7278c6ea",
     "809ee31c5dc58dda5fef4e9dc194cd84f3c6c9106e8473b0011507611837806248243b0ee70ca73c62538359a77fbac6d61414a748cab4084959ac8229b5f4e7766ebec5235b0b568ae75029c320a666af2252a646f851847130605d524cf6e5f06587b426608061cf074f23ce98f50884cc3e5a9480b00459b12084708f04f689f055e4ad258679ba9039b2a9af5596c843cbd123b9739c232df7f93082d79079798038b3fafe036772393d83498024e934ab8479adb92ca8a9d69903aead10f89e3c1400b31f188ca0ac1098592e75f35ef490e61ad4b99ffe52974d4c62138f13bfd86be3e10fac0481c2aaf394c69547af64a364e3d4e2467e510e5fbbef",
     "241b6eeafc048d934d32b6067ea27a78000640791f186851ae7f3a426bd47bd85c9f37c9400a6b7eae89620d2c527a4ccf57838baa471e88feb081f439eccdb18849a6c2ead6f27d1774f88ea5ec04e28344a42cdb157c72df9931779a7b94d94eee2b325058a163a06d2ac38a11eeef8405f58e7ca480476ae5ffccab03f73bd553a0d2e702e65cda2ae0ef6c75585ed0dfe85f185b91d2de9d7c20e4f963dedd325777328ac2bc6fda83890d8fddea1c0c84c7853b14b91bb6d562c6e7a342331e8935987b7a5a0732b2da57f1002db4068791039feb481d98e81125e5d37dab70f7788561729fab73d8a5872e92d6c6cb706909567f7f9f706dc01b734b9d"},

    {"b22e5174203587418a2e94a925ddff5c13ce021d66b45fdce69bb49414777d46b06cc57fad48ffe88e9009932fa566eb1cd6780f9f18f7b6d0d1f87066df333932b57df0adeda731ce1b8addc10217fddd2b58d8b7f2ff61d17a2364653e5f0c2a7164c178431520a5e45a37eed7117682300a22170c044c80f0e7b8f5d37e81",
     "27785b5313bdaa2a4a7a11c3226155c0b58a7f8be5d7c0597a209a33ddfa697c",
     "4ad33f9e895d25271c7e015d99d3b3b225fe73aa9a1756fe405e72f78d73cfc08418fc2e695bfd04038cd1fa81f28f976372d8a26bec34293e0a5d6977d9a5a3b6732c31fb84c7869bea40006f9248eb117034faa569cad4436a5791af905ff4d53481fb853d5f8a7a6f1447fb4f4079bd4d0cc9a6b692d2995f98b465da1221",
     "942be03df8b4ec9f3f1217712ed6a4d70f467d68b729e739baaca1dc7ab4f80d53903ff9ed747c8395799252c7d10e2a6b80090ef153edeb1afca56e90f62d3b31e9d9d372f9f77401c72c8b206d545fc1a9a78ed2db921b3f464cb4d1add1cbbe22f13750691bfa187a7f80510afe806c69d8d4c725b0622bbde66803d0f92c",
     "0d32db6d6fafa5607701f62d82b56adf0c6a8301d298281e86d8d9c5e4b0d6266e9eab25029b708f11286a338a25d9b1ac94a2104ecbca09d332e6efb2a887b0df492bed4bf31fc963dabea430f05834f63501fc40f435c1eca27ed315bca7dc1cc00d72b45ec3f6de6bbd9cce6a88f6e4d73fc00f220b9923b1309f79301653"},
};
static void test_rsa_kat(void) {
    size_t i;
    for (i = 0; i < sizeof(KAT) / sizeof(KAT[0]); ++i) {
        struct zrsa_pub pub;
        uint8_t n[ZRSA_MAX_MODULUS_BYTES], d[32], s[ZRSA_MAX_MODULUS_BYTES];
        static const uint8_t e[3] = {0x01, 0x00, 0x01};
        size_t nl = unhex(KAT[i].n, n, sizeof(n));
        size_t sl;
        ZD_CHECK_OK(zrsa_pub_init(&pub, n, nl, e, 3));
        unhex(KAT[i].digest, d, 32);
        sl = unhex(KAT[i].pkcs1, s, sizeof(s));
        ZD_CHECK_OK(zrsa_verify_pkcs1_sha256(&pub, s, sl, d));
        sl = unhex(KAT[i].pss32, s, sizeof(s));
        ZD_CHECK_OK(zrsa_verify_pss_sha256(&pub, s, sl, d, 32));
        sl = unhex(KAT[i].pss0, s, sizeof(s));
        ZD_CHECK_OK(zrsa_verify_pss_sha256(&pub, s, sl, d, 0));
    }
}

/* Every negative below is a fail-closed check: the verifier must return the
 * error, never accept, never read past the signature length. */
static void test_rsa_negative(void) {
    struct zrsa_pub pub;
    uint8_t n[ZRSA_MAX_MODULUS_BYTES], d[32], s[ZRSA_MAX_MODULUS_BYTES], bad[ZRSA_MAX_MODULUS_BYTES];
    static const uint8_t e[3] = {0x01, 0x00, 0x01};
    size_t nl = unhex(KAT[0].n, n, sizeof(n));
    size_t sl;
    ZD_CHECK_OK(zrsa_pub_init(&pub, n, nl, e, 3));
    unhex(KAT[0].digest, d, 32);

    sl = unhex(KAT[0].pkcs1, s, sizeof(s));
    zd_memcpy(bad, s, sl);
    bad[sl / 2] ^= 0x10;
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, bad, sl, d), ZD_EPERM);
    d[0] ^= 1;
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, s, sl, d), ZD_EPERM);
    d[0] ^= 1;
    /* a PKCS#1 signature must not verify as PSS */
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, s, sl, d, 32), ZD_EPERM);
    /* wrong signature length */
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, s, sl - 1, d), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, s, sl + 1, d), ZD_EINVAL);

    /* PSS: flipping any single bit of the signature is rejected */
    sl = unhex(KAT[0].pss32, s, sizeof(s));
    zd_memcpy(bad, s, sl);
    bad[0] ^= 0x01;
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, bad, sl, d, 32), ZD_EPERM);
    bad[0] ^= 0x01;
    bad[sl - 1] ^= 0x01;
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, bad, sl, d, 32), ZD_EPERM);
    /* wrong salt length must not verify */
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, s, sl, d, 0), ZD_EPERM);
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, s, sl, d, 20), ZD_EPERM);

    /* s >= n is out of range for RSA (RFC 8017 5.2.2): all 0xff is >= n */
    zd_memset(bad, 0xff, sl);
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, bad, sl, d), ZD_EPERM);
    /* all-zero signature decodes to 0, which is not a valid PKCS#1 block */
    zd_memset(bad, 0, sl);
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, bad, sl, d), ZD_EPERM);
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, bad, sl, d, 32), ZD_EPERM);
}

static void test_rsa_key_validation(void) {
    static const uint8_t e[3] = {0x01, 0x00, 0x01};
    static uint8_t n_even[256], n_big[513], e_zero[1] = {0};
    static uint8_t e_long[9] = {1, 0, 0, 0, 0, 0, 0, 0, 1};
    struct zrsa_pub pub;
    zd_memset(n_even, 0x11, sizeof(n_even));
    n_even[255] = 0x10; /* even modulus */
    zd_memset(n_big, 0x33, sizeof(n_big));
    n_big[512] |= 1;
    ZD_CHECK_ERR(zrsa_pub_init(&pub, n_even, 256, e, 3), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_pub_init(&pub, n_big, 513, e, 3), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_pub_init(&pub, n_even, 0, e, 3), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_pub_init(&pub, n_even, 256, e_zero, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_pub_init(&pub, n_even, 256, e_long, 9), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_pub_init(NULL, n_even, 256, e, 3), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_pub_init(&pub, NULL, 256, e, 3), ZD_EINVAL);
}

/* Truncated / empty inputs must fail cleanly, not read out of bounds. */
static void test_rsa_truncated(void) {
    struct zrsa_pub pub;
    uint8_t n[ZRSA_MAX_MODULUS_BYTES], d[32], s[ZRSA_MAX_MODULUS_BYTES];
    static const uint8_t e[3] = {0x01, 0x00, 0x01};
    size_t nl = unhex(KAT[1].n, n, sizeof(n));
    ZD_CHECK_OK(zrsa_pub_init(&pub, n, nl, e, 3));
    unhex(KAT[1].digest, d, 32);
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, s, 0, d), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, s, 1, d, 32), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_verify_pkcs1_sha256(&pub, NULL, 256, d), ZD_EINVAL);
    ZD_CHECK_ERR(zrsa_verify_pss_sha256(&pub, s, 256, d, 1000), ZD_EINVAL);
}

void zd_test_zrsa_suite(void) {
    zd_test_current = "zrsa";
    ZD_RUN(test_rsa_kat);
    ZD_RUN(test_rsa_negative);
    ZD_RUN(test_rsa_key_validation);
    ZD_RUN(test_rsa_truncated);
}
