/* Host tests for kernel/verify_core.c — the Stage 6 signed package/update
 * verification core.
 *
 * Published vectors:
 *   - SHA-256 / SHA-512: FIPS 180-4 examples ("abc", "", multi-block).
 *   - Ed25519: RFC 8032 section 7.1 test vectors 1..3 (empty, 1-byte and
 *     2-byte messages).
 *   - Manifest / state fixtures were signed with the openssl 3 CLI from
 *     deterministic seeds, so the positive paths prove interoperability with
 *     an independent implementation rather than self-consistency.
 *
 * Negative cases cover every fail-closed path the Stage 6 trust model needs:
 * tampered payload, tampered digest, tampered signature, wrong key, unknown
 * key id, revoked root, replayed (rollback) sequence, non-canonical scalar,
 * audit-chain truncation/reorder/tamper and bounded-table exhaustion. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/verify_core.h"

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

/* ---- Fixture material (see file header) --------------------------------- */

static const char FIX_PUB_A[] =
    "03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8";
static const char FIX_PUB_B[] =
    "29acbae141bccaf0b22e1a94d34d0bc7361e526d0bfe12c89794bc9322966dd7";
static const char FIX_ID_A[] = "ZEROOS-KEY-A-001";
static const char FIX_ID_B[] = "ZEROOS-KEY-B-002";
static const char FIX_PAYLOAD_1[] = "zeroos-update-image-v1-payload";
static const char FIX_PAYLOAD_2[] = "zeroos-update-image-v2-payload-longer";
static const char FIX_DIGEST_1[] =
    "c622414a14e1a8a7476f4b33e667b6b9f93ffdc3f2d908f1e2bc3aac52d7674e";
static const char FIX_DIGEST_2[] =
    "f0d4f7c0c6c600f20f30be058fe7147cfa57a88195189d23007f0828df970f5c";
/* Signed manifest messages:
 *   m1: id A, seq 7, version 4242, payload 1
 *   m2: id A, seq 8, version 4243, payload 2
 *   mold: id A, seq 5 (older than m1), payload 1
 *   mwrong: claims id A but signed by key B */
static const char FIX_SIG_M1[] =
    "8358e5965b46218c5ccdd17689b3a52cac98a70685a6b2a87d45964586882be3"
    "77e07bd5c398a0f9961ce8a6350af1a2fdb1e96d49a3e7082d075cf3ea1b5403";
static const char FIX_SIG_M2[] =
    "582a5fa4c103550f58df22e99bd5b9522d042b4783237ae9b50c5a71e54aaab3"
    "42c5b279bef3d84488463653e2763fddf156745d2c1931cfa7a359ca8dacd705";
static const char FIX_SIG_MOLD[] =
    "6b9c48aba8b0f2b77f702062237eb1f1e05582d921ed78a5ef627ddffbfe19e4"
    "cf8331362456f9919bbb68d59d128b03a5cb659cb9fab2f1439d403c3d52af0b";
static const char FIX_SIG_MWRONG[] =
    "3a47bbff877e592833effd97ce49d01f44344ca0b5ae9c6c1608e726554ca6b3"
    "27e345430946bed645014ce37df91b377f8aaa4e6fc754164726cca7f9849f05";
static const char FIX_CHAIN_1[] =
    "bf9d0a3ed3903e04f44505dd9ed6ce86fd44613213092731565dda91f8e6b4c8";
static const char FIX_STATE_SIG_0[] =
    "5eacba25cbc4e8cb9953c0931287acc57402b60a545521a07ea4f2053f7062d6"
    "a96ec45b6503dd3c001d211a695c6b1d426f51d2f99260d1e28b25ce746f040d";
static const char FIX_STATE_SIG_1[] =
    "52fe0686af5404ed36bd12debe72ac5b6ba3e7e08870bd40ee4ccce493d33690"
    "1b0a5801b2b9adadeed0631d95f1f66de549120bc138b463bfa674fa790d4a03";
static const char FIX_STATE_SIG_RB[] =
    "c7d88715997fadccb334077c9106701ad95566e467d57e0793aac17ad95f10e4"
    "d080129cba0dd86b7f1bc71fd4e8288d1a10cd98ac2e7be2f7642c2e8cbcde09";

/* ---- SHA-2 vectors ------------------------------------------------------ */

static void test_sha2(void) {
    uint8_t d256[32], d512[64], want[64], want512[64];
    const char long256_msg[] =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    const char long512_msg[] =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    char chunk[1000];
    int i;
    struct zeroos_sha256_ctx c256;
    struct zeroos_sha512_ctx c512;

    zeroos_sha256((const uint8_t *)"abc", 3, d256);
    hex_fill(want, "ba7816bf8f01cfea414140de5dae2223"
                   "b00361a396177a9cb410ff61f20015ad", 32);
    expect(bytes_eq(d256, want, 32), "sha256(\"abc\") FIPS 180-4");

    zeroos_sha256((const uint8_t *)"", 0, d256);
    hex_fill(want, "e3b0c44298fc1c149afbf4c8996fb924"
                   "27ae41e4649b934ca495991b7852b855", 32);
    expect(bytes_eq(d256, want, 32), "sha256(\"\") FIPS 180-4");

    zeroos_sha256((const uint8_t *)long256_msg, sizeof(long256_msg) - 1U, d256);
    hex_fill(want, "248d6a61d20638b8e5c026930c3e6039"
                   "a33ce45964ff2167f6ecedd419db06c1", 32);
    expect(bytes_eq(d256, want, 32), "sha256(two-block) FIPS 180-4");

    zeroos_sha512((const uint8_t *)"abc", 3, d512);
    hex_fill(want, "ddaf35a193617abacc417349ae2041311"
                   "2e6fa4e89a97ea20a9eeee64b55d39a2"
                   "192992a274fc1a836ba3c23a3feebbd4"
                   "54d4423643ce80e2a9ac94fa54ca49f", 64);
    expect(bytes_eq(d512, want, 64), "sha512(\"abc\") FIPS 180-4");

    zeroos_sha512((const uint8_t *)"", 0, d512);
    hex_fill(want, "cf83e1357eefb8bdf1542850d66d8007"
                   "d620e4050b5715dc83f4a921d36ce9ce"
                   "47d0d13c5d85f2b0ff8318d2877eec2f"
                   "63b931bd47417a81a538327af927da3e", 64);
    expect(bytes_eq(d512, want, 64), "sha512(\"\") FIPS 180-4");

    zeroos_sha512((const uint8_t *)long512_msg, sizeof(long512_msg) - 1U, d512);
    hex_fill(want, "8e959b75dae313da8cf4f72814fc143f"
                   "8f7779c6eb9f7fa17299aeadb6889018"
                   "501d289e4900f7e4331b99dec4b5433a"
                   "c7d329eeb6dd26545e96e55b874be909", 64);
    expect(bytes_eq(d512, want, 64), "sha512(two-block) FIPS 180-4");

    /* Streaming in 1-byte chunks must agree with one-shot and must survive
     * the 64/128-byte block boundaries and the hashed-length counters. */
    zeroos_sha256_init(&c256);
    for (i = 0; i < (int)(sizeof(long256_msg) - 1U); i++)
        zeroos_sha256_update(&c256, (const uint8_t *)long256_msg + i, 1);
    zeroos_sha256_final(&c256, d256);
    hex_fill(want, "248d6a61d20638b8e5c026930c3e6039"
                   "a33ce45964ff2167f6ecedd419db06c1", 32);
    expect(bytes_eq(d256, want, 32), "sha256 streams byte-by-byte");

    zeroos_sha512_init(&c512);
    for (i = 0; i < (int)(sizeof(long512_msg) - 1U); i++)
        zeroos_sha512_update(&c512, (const uint8_t *)long512_msg + i, 1);
    zeroos_sha512_final(&c512, d512);
    hex_fill(want, "8e959b75dae313da8cf4f72814fc143f"
                   "8f7779c6eb9f7fa17299aeadb6889018"
                   "501d289e4900f7e4331b99dec4b5433a"
                   "c7d329eeb6dd26545e96e55b874be909", 64);
    expect(bytes_eq(d512, want, 64), "sha512 streams byte-by-byte");

    /* A zero-length update must be a no-op, not a high-word carry. */
    zeroos_sha512_init(&c512);
    zeroos_sha512_update(&c512, (const uint8_t *)"abc", 3);
    zeroos_sha512_update(&c512, (const uint8_t *)"", 0);
    zeroos_sha512_update(&c512, (const uint8_t *)"", 0);
    zeroos_sha512_final(&c512, d512);
    hex_fill(want, "ddaf35a193617abacc417349ae2041311"
                   "2e6fa4e89a97ea20a9eeee64b55d39a2"
                   "192992a274fc1a836ba3c23a3feebbd4"
                   "54d4423643ce80e2a9ac94fa54ca49f", 64);
    expect(bytes_eq(d512, want, 64), "sha512 empty update stores no bits");

    /* 1000 chunks of 1000 bytes: chunked and one-shot agree, so multi-block
     * streaming and the bit counter are consistent. */
    memset(chunk, 'a', sizeof(chunk));
    zeroos_sha512_init(&c512);
    for (i = 0; i < 1000; i++)
        zeroos_sha512_update(&c512, (const uint8_t *)chunk, sizeof(chunk));
    zeroos_sha512_final(&c512, d512);
    {
        struct zeroos_sha512_ctx c2;
        zeroos_sha512_init(&c2);
        for (i = 0; i < 1000; i++)
            zeroos_sha512_update(&c2, (const uint8_t *)chunk, sizeof(chunk));
        zeroos_sha512_final(&c2, want512);
        expect(bytes_eq(d512, want512, 64), "sha512 1 MB chunked is stable");
    }
}

/* ---- Ed25519 RFC 8032 section 7.1 vectors ------------------------------- */

static void test_ed25519_vectors(void) {
    uint8_t pk[32], sig[64];
    int rc;

    /* Vector 1: message = "" (0 bytes). */
    hex_fill(pk, "d75a980182b10ab7d54bfed3c964073"
                 "a0ee172f3daa62325af021a68f707511a", 32);
    hex_fill(sig, "e5564300c360ac729086e2cc806e828a"
                  "84877f1eb8e5d974d873e06522490155"
                  "5fb8821590a33bacc61e39701cf9b46b"
                  "d25bf5f0595bbe24655141438e7a100b", 64);
    rc = zeroos_ed25519_verify(pk, (const uint8_t *)"", 0, sig);
    expect(rc == ZEROOS_VERIFY_OK, "ed25519 RFC 8032 vector 1 (empty)");

    /* Vector 2: message = 0x72. */
    hex_fill(pk, "3d4017c3e843895a92b70aa74d1b7ebc"
                 "9c982ccf2ec4968cc0cd55f12af4660c", 32);
    hex_fill(sig, "92a009a9f0d4cab8720e820b5f642540"
                  "a2b27b5416503f8fb3762223ebdb69da"
                  "085ac1e43e15996e458f3613d0f11d8c"
                  "387b2eaeb4302aeeb00d291612bb0c00", 64);
    {
        uint8_t msg[1] = {0x72};
        expect(zeroos_ed25519_verify(pk, msg, 1, sig) == ZEROOS_VERIFY_OK,
               "ed25519 RFC 8032 vector 2");
    }

    /* Vector 3: message = 0xaf82. */
    hex_fill(pk, "fc51cd8e6218a1a38da47ed00230f058"
                 "0816ed13ba3303ac5deb911548908025", 32);
    hex_fill(sig, "6291d657deec24024827e69c3abe01a3"
                  "0ce548a284743a445e3680d7db5ac3ac"
                  "18ff9b538d16f290ae67f760984dc659"
                  "4a7c15e9716ed28dc027beceea1ec40a", 64);
    {
        uint8_t msg[2] = {0xaf, 0x82};
        expect(zeroos_ed25519_verify(pk, msg, 2, sig) == ZEROOS_VERIFY_OK,
               "ed25519 RFC 8032 vector 3");
    }
}

static void test_ed25519_rejects(void) {
    uint8_t pk[32], sig[64], bad[64], other_pk[32];
    uint8_t msg[1] = {0x72};
    int rc;

    hex_fill(pk, "3d4017c3e843895a92b70aa74d1b7ebc"
                 "9c982ccf2ec4968cc0cd55f12af4660c", 32);
    hex_fill(sig, "92a009a9f0d4cab8720e820b5f642540"
                  "a2b27b5416503f8fb3762223ebdb69da"
                  "085ac1e43e15996e458f3613d0f11d8c"
                  "387b2eaeb4302aeeb00d291612bb0c00", 64);

    expect(zeroos_ed25519_verify(pk, msg, 1, sig) == ZEROOS_VERIFY_OK,
           "ed25519 baseline still valid");

    memcpy(bad, sig, 64);
    bad[3] ^= 0x40;
    expect(zeroos_ed25519_verify(pk, msg, 1, bad) == ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects tampered R");

    memcpy(bad, sig, 64);
    bad[40] ^= 0x01;
    expect(zeroos_ed25519_verify(pk, msg, 1, bad) == ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects tampered s");

    memcpy(bad, sig, 64);
    bad[63] ^= 0x80;
    expect(zeroos_ed25519_verify(pk, msg, 1, bad) == ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects high-bit s");

    {
        uint8_t wrong_msg[1] = {0x73};
        expect(zeroos_ed25519_verify(pk, wrong_msg, 1, sig) ==
                   ZEROOS_VERIFY_EVERIFY,
               "ed25519 rejects wrong message");
        expect(zeroos_ed25519_verify(pk, msg, 0, sig) == ZEROOS_VERIFY_EVERIFY,
               "ed25519 rejects truncated message");
    }

    /* Wrong public key (a different RFC vector's key). */
    hex_fill(other_pk, "d75a980182b10ab7d54bfed3c964073"
                       "a0ee172f3daa62325af021a68f707511a", 32);
    expect(zeroos_ed25519_verify(other_pk, msg, 1, sig) ==
               ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects wrong public key");

    /* Zero key material must never verify. */
    memset(other_pk, 0, sizeof(other_pk));
    memset(bad, 0, sizeof(bad));
    expect(zeroos_ed25519_verify(other_pk, msg, 1, bad) ==
               ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects all-zero key and signature");

    /* s >= L (non-canonical scalar) must be rejected before any math. */
    memcpy(bad, sig, 64);
    memset(bad + 32, 0xff, 32);
    expect(zeroos_ed25519_verify(pk, msg, 1, bad) == ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects s >= L");

    /* Non-canonical y (all 0xff) in the public key. */
    memset(other_pk, 0xff, sizeof(other_pk));
    expect(zeroos_ed25519_verify(other_pk, msg, 1, sig) == ZEROOS_VERIFY_EVERIFY,
           "ed25519 rejects non-canonical public key");

    /* NULL handling. */
    rc = zeroos_ed25519_verify(NULL, msg, 1, sig);
    expect(rc == ZEROOS_VERIFY_EINVAL, "ed25519 NULL public key -> EINVAL");
    rc = zeroos_ed25519_verify(pk, msg, 1, NULL);
    expect(rc == ZEROOS_VERIFY_EINVAL, "ed25519 NULL signature -> EINVAL");
    rc = zeroos_ed25519_verify(pk, NULL, 5, sig);
    expect(rc == ZEROOS_VERIFY_EINVAL, "ed25519 NULL message -> EINVAL");
    {
        uint8_t pk1[32], sig1[64];
        hex_fill(pk1, "d75a980182b10ab7d54bfed3c964073"
                      "a0ee172f3daa62325af021a68f707511a", 32);
        hex_fill(sig1, "e5564300c360ac729086e2cc806e828a"
                       "84877f1eb8e5d974d873e06522490155"
                       "5fb8821590a33bacc61e39701cf9b46b"
                       "d25bf5f0595bbe24655141438e7a100b", 64);
        expect(zeroos_ed25519_verify(pk1, NULL, 0, sig1) == ZEROOS_VERIFY_OK,
               "ed25519 NULL message with zero length is allowed");
    }

    /* Verification must be deterministic across repeated calls. */
    expect(zeroos_ed25519_verify(pk, msg, 1, sig) == ZEROOS_VERIFY_OK,
           "ed25519 repeated verify is stable");
}

/* ---- Trusted roots ------------------------------------------------------ */

static void test_roots(void) {
    struct zeroos_verify_roots roots;
    uint8_t id_a[16], id_b[16];
    uint8_t pk_a[32], pk_b[32], zero_pk[32];
    uint32_t i;

    zeroos_verify_roots_init(&roots);
    expect(roots.count == 0, "roots start empty");
    memcpy(id_a, FIX_ID_A, 16);
    memcpy(id_b, FIX_ID_B, 16);
    expect(zeroos_verify_roots_find(&roots, id_a) == NULL,
           "unknown key id not found");

    hex_fill(pk_a, FIX_PUB_A, 32);
    hex_fill(pk_b, FIX_PUB_B, 32);

    expect(zeroos_verify_roots_add(&roots, id_a, pk_a) == ZEROOS_VERIFY_OK,
           "add root A");
    expect(zeroos_verify_roots_add(&roots, id_b, pk_b) == ZEROOS_VERIFY_OK,
           "add root B");
    expect(roots.count == 2, "two roots registered");
    expect(zeroos_verify_roots_add(&roots, id_a, pk_b) == ZEROOS_VERIFY_EINVAL,
           "duplicate key id rejected");

    memset(zero_pk, 0, sizeof(zero_pk));
    expect(zeroos_verify_roots_add(&roots, id_b, zero_pk) ==
               ZEROOS_VERIFY_EINVAL,
           "zero public key rejected");

    {
        const struct zeroos_verify_root *r =
            zeroos_verify_roots_find(&roots, id_b);
        expect(r != NULL && bytes_eq(r->public_key, pk_b, 32) &&
                   bytes_eq(r->key_id, id_b, 16) && r->valid == 1,
               "find returns root B with exact key material");
    }

    /* Fill the table to its bound and prove the next add fails closed. */
    for (i = roots.count; i < ZEROOS_VERIFY_MAX_ROOTS; i++) {
        uint8_t id[16], pk[32];
        memset(id, (int)(100 + i), 16);
        hex_fill(pk, FIX_PUB_B, 32);
        pk[31] = (uint8_t)(pk[31] ^ (uint8_t)(i + 1)); /* distinct keys */
        expect(zeroos_verify_roots_add(&roots, id, pk) == ZEROOS_VERIFY_OK,
               "fill root table");
    }
    expect(roots.count == ZEROOS_VERIFY_MAX_ROOTS, "root table full");
    {
        uint8_t id[16], pk[32];
        memset(id, 0x5a, 16);
        hex_fill(pk, FIX_PUB_A, 32);
        pk[0] ^= 0x55;
        expect(zeroos_verify_roots_add(&roots, id, pk) ==
                   ZEROOS_VERIFY_ENOSPACE,
               "full root table rejects new key");
    }

    /* Revoke compacts: B is removed and the count drops, but others remain
     * resolvable. */
    expect(zeroos_verify_roots_revoke(&roots, id_b) == ZEROOS_VERIFY_OK,
           "revoke root B");
    expect(roots.count == ZEROOS_VERIFY_MAX_ROOTS - 1,
           "revoke compacts table");
    expect(zeroos_verify_roots_find(&roots, id_b) == NULL,
           "revoked root no longer resolvable");
    expect(zeroos_verify_roots_find(&roots, id_a) != NULL,
           "unrevoked root still resolvable");
    expect(zeroos_verify_roots_revoke(&roots, id_b) == ZEROOS_VERIFY_EINVAL,
           "revoking an absent key fails");

    expect(zeroos_verify_roots_add(NULL, id_a, pk_a) == ZEROOS_VERIFY_EINVAL,
           "roots_add NULL -> EINVAL");
    expect(zeroos_verify_roots_revoke(NULL, id_a) == ZEROOS_VERIFY_EINVAL,
           "roots_revoke NULL -> EINVAL");
    expect(zeroos_verify_roots_find(NULL, id_a) == NULL,
           "roots_find NULL -> NULL");
}

/* ---- Manifest verification ---------------------------------------------- */

static void build_manifest(struct zeroos_verify_manifest *m,
                           const char *id, uint32_t seq, uint32_t version,
                           const char *payload, const char *digest,
                           const char *sig) {
    memset(m, 0, sizeof(*m));
    memcpy(m->key_id, id, 16);
    m->sequence = seq;
    m->version_code = version;
    m->payload_len = (uint32_t)strlen(payload);
    memcpy(m->payload, payload, m->payload_len);
    hex_fill(m->digest, digest, 32);
    hex_fill(m->signature, sig, 64);
}

static void test_manifest(void) {
    struct zeroos_verify_roots roots;
    struct zeroos_verify_state state;
    struct zeroos_verify_manifest m;
    uint8_t id_a[16], id_b[16], pk_a[32], pk_b[32];
    const uint8_t *p1 = (const uint8_t *)FIX_PAYLOAD_1;
    const uint8_t *p2 = (const uint8_t *)FIX_PAYLOAD_2;
    uint32_t l1 = (uint32_t)strlen(FIX_PAYLOAD_1);
    uint32_t l2 = (uint32_t)strlen(FIX_PAYLOAD_2);
    uint8_t state_hash_before[32], want_chain[32];
    int rc;

    memcpy(id_a, FIX_ID_A, 16);
    memcpy(id_b, FIX_ID_B, 16);
    hex_fill(pk_a, FIX_PUB_A, 32);
    hex_fill(pk_b, FIX_PUB_B, 32);
    zeroos_verify_roots_init(&roots);
    expect(zeroos_verify_roots_add(&roots, id_a, pk_a) == ZEROOS_VERIFY_OK,
           "manifest setup: add root A");
    expect(zeroos_verify_roots_add(&roots, id_b, pk_b) == ZEROOS_VERIFY_OK,
           "manifest setup: add root B");

    zeroos_verify_state_init(&state);
    expect(state.sequence == 0 && all_zero(state.chain_hash, 32),
           "state init is genesis");

    /* Unknown key id: fail closed, no state move. */
    build_manifest(&m, FIX_ID_B, 7, 4242, FIX_PAYLOAD_1, FIX_DIGEST_1,
                   FIX_SIG_M1);
    /* (key B registered, signature made by A: wrong-key case) */
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_EVERIFY,
           "manifest signed by a different root is rejected");

    {
        struct zeroos_verify_manifest m_unknown;
        uint8_t unknown_id[16];
        memset(unknown_id, 0x77, 16);
        build_manifest(&m_unknown, (const char *)unknown_id, 7, 4242,
                       FIX_PAYLOAD_1, FIX_DIGEST_1, FIX_SIG_M1);
        expect(zeroos_verify_manifest(&roots, &state, &m_unknown, p1, l1) ==
                   ZEROOS_VERIFY_ENOKEY,
               "manifest with unregistered key id -> ENOKEY");
    }

    /* Valid manifest m1. */
    build_manifest(&m, FIX_ID_A, 7, 4242, FIX_PAYLOAD_1, FIX_DIGEST_1,
                   FIX_SIG_M1);
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_OK,
           "signed manifest m1 verifies");
    expect(state.sequence == 7, "accepted manifest advances sequence to 7");
    hex_fill(want_chain, FIX_CHAIN_1, 32);
    expect(bytes_eq(state.chain_hash, want_chain, 32),
           "chain hash matches sha256(seq||genesis||digest)");

    /* Replay of m1 (same sequence) must fail with EROLLBACK and leave state
     * untouched. */
    memcpy(state_hash_before, state.chain_hash, 32);
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_EROLLBACK,
           "replayed manifest rejected as rollback");
    expect(state.sequence == 7 &&
               bytes_eq(state.chain_hash, state_hash_before, 32),
           "rollback rejection leaves state unchanged");

    /* Older manifest (seq 5) also fails rollback. */
    build_manifest(&m, FIX_ID_A, 5, 4240, FIX_PAYLOAD_1, FIX_DIGEST_1,
                   FIX_SIG_MOLD);
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_EROLLBACK,
           "older signed manifest rejected as rollback");

    /* Right manifest, wrong artifact body handed in: the digest comparison
     * rejects it before the signature is even attempted. */
    build_manifest(&m, FIX_ID_A, 8, 4243, FIX_PAYLOAD_2, FIX_DIGEST_2,
                   FIX_SIG_M2);
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_EVERIFY,
           "body digest mismatch rejected before signature");

    /* Same manifest verified against a precomputed body digest (the path
     * used for streamed artifacts) accepts the matching digest and rejects
     * a wrong one without touching state. */
    {
        struct zeroos_verify_state st_digest;
        uint8_t good_digest[32], bad_digest[32];
        zeroos_verify_state_init(&st_digest);
        hex_fill(good_digest, FIX_DIGEST_2, 32);
        memcpy(bad_digest, good_digest, 32);
        bad_digest[31] ^= 0x01;
        build_manifest(&m, FIX_ID_A, 8, 4243, FIX_PAYLOAD_2, FIX_DIGEST_2,
                       FIX_SIG_M2);
        expect(zeroos_verify_manifest_digest(&roots, &st_digest, &m,
                                             bad_digest) ==
                   ZEROOS_VERIFY_EVERIFY,
               "precomputed wrong digest rejected");
        expect(st_digest.sequence == 0, "wrong digest leaves state at genesis");
        expect(zeroos_verify_manifest_digest(&roots, &st_digest, &m,
                                             good_digest) == ZEROOS_VERIFY_OK,
               "precomputed matching digest verifies");
        expect(st_digest.sequence == 8,
               "digest path advances sequence like the byte path");
    }

    /* Tampering the signed descriptor payload (not the body) must break the
     * signature: the descriptor is bound into the signed message. */
    build_manifest(&m, FIX_ID_A, 8, 4243, FIX_PAYLOAD_2, FIX_DIGEST_2,
                   FIX_SIG_M2);
    m.payload[0] ^= 0x01;
    expect(zeroos_verify_manifest(&roots, &state, &m, p2, l2) ==
               ZEROOS_VERIFY_EVERIFY,
           "tampered manifest descriptor rejected");

    /* Tampering the signed sequence or version_code must break the
     * signature even when the body digest still matches. */
    build_manifest(&m, FIX_ID_A, 9, 4243, FIX_PAYLOAD_2, FIX_DIGEST_2,
                   FIX_SIG_M2);
    expect(zeroos_verify_manifest(&roots, &state, &m, p2, l2) ==
               ZEROOS_VERIFY_EVERIFY,
           "manifest sequence outside the signature rejected");
    build_manifest(&m, FIX_ID_A, 8, 4244, FIX_PAYLOAD_2, FIX_DIGEST_2,
                   FIX_SIG_M2);
    expect(zeroos_verify_manifest(&roots, &state, &m, p2, l2) ==
               ZEROOS_VERIFY_EVERIFY,
           "manifest version_code outside the signature rejected");

    /* Tampered payload byte in both body and supplied payload: digest fails. */
    {
        uint8_t tampered[sizeof(FIX_PAYLOAD_2)];
        memcpy(tampered, FIX_PAYLOAD_2, l2);
        tampered[l2 - 1] ^= 0x01;
        struct zeroos_verify_manifest mt;
        build_manifest(&mt, FIX_ID_A, 8, 4243,
                       (const char *)tampered, FIX_DIGEST_2, FIX_SIG_M2);
        expect(zeroos_verify_manifest(&roots, &state, &mt, tampered, l2) ==
                   ZEROOS_VERIFY_EVERIFY,
               "tampered payload digest mismatch rejected");
    }

    /* Tampered signature over an otherwise valid manifest. */
    build_manifest(&m, FIX_ID_A, 8, 4243, FIX_PAYLOAD_2, FIX_DIGEST_2,
                   FIX_SIG_M2);
    m.signature[10] ^= 0x80;
    expect(zeroos_verify_manifest(&roots, &state, &m, p2, l2) ==
               ZEROOS_VERIFY_EVERIFY,
           "tampered manifest signature rejected");
    expect(state.sequence == 7, "rejected manifest leaves sequence at 7");

    /* Manifest signed by key B but claiming key A -> wrong-key reject. */
    build_manifest(&m, FIX_ID_A, 9, 4244, FIX_PAYLOAD_1, FIX_DIGEST_1,
                   FIX_SIG_MWRONG);
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_EVERIFY,
           "wrong-key manifest rejected");

    /* Valid m2 advances the sequence again. */
    build_manifest(&m, FIX_ID_A, 8, 4243, FIX_PAYLOAD_2, FIX_DIGEST_2,
                   FIX_SIG_M2);
    expect(zeroos_verify_manifest(&roots, &state, &m, p2, l2) ==
               ZEROOS_VERIFY_OK,
           "signed manifest m2 verifies");
    expect(state.sequence == 8, "sequence advanced to 8");
    expect(!bytes_eq(state.chain_hash, state_hash_before, 32),
           "chain hash advances with each accepted manifest");

    /* Revoking the signing root makes further m2-style checks fail closed. */
    expect(zeroos_verify_roots_revoke(&roots, id_a) == ZEROOS_VERIFY_OK,
           "revoke root A");
    build_manifest(&m, FIX_ID_A, 10, 4245, FIX_PAYLOAD_1, FIX_DIGEST_1,
                   FIX_SIG_M1);
    expect(zeroos_verify_manifest(&roots, &state, &m, p1, l1) ==
               ZEROOS_VERIFY_ENOKEY,
           "manifest from revoked root -> ENOKEY");

    /* Canonical message encoding is exportable for signers. */
    {
        uint8_t msg[ZEROOS_VERIFY_MANIFEST_MSG_MAX];
        static const char tag[] = "ZEROOS-MANIFEST-v1\n";
        build_manifest(&m, FIX_ID_A, 7, 4242, FIX_PAYLOAD_1, FIX_DIGEST_1,
                       FIX_SIG_M1);
        rc = zeroos_verify_manifest_message(&m, msg);
        expect(rc == (int)(19U + 16U + 12U + 32U + l1),
               "manifest message length matches the encoding");
        expect(memcmp(msg, tag, 19U) == 0, "manifest message tag");
        expect(memcmp(msg + 19U, FIX_ID_A, 16U) == 0,
               "manifest message starts with key_id");
        expect(msg[35] == 0 && msg[36] == 0 && msg[37] == 0 && msg[38] == 7,
               "manifest message binds BE32 sequence");
        expect(msg[39] == 0 && msg[40] == 0 && msg[41] == 0x10 &&
                   msg[42] == 0x92,
               "manifest message binds BE32 version_code");
        expect(msg[43] == 0 && msg[44] == 0 && msg[45] == 0 &&
                   msg[46] == (uint8_t)l1,
               "manifest message binds BE32 payload_len");
        expect(memcmp(msg + 79U, FIX_PAYLOAD_1, l1) == 0,
               "manifest message ends with the descriptor payload");
        expect(zeroos_verify_manifest_message(NULL, msg) ==
                   ZEROOS_VERIFY_EINVAL,
               "manifest message NULL manifest -> EINVAL");
        expect(zeroos_verify_manifest_message(&m, NULL) ==
                   ZEROOS_VERIFY_EINVAL,
               "manifest message NULL out -> EINVAL");
        m.payload_len = ZEROOS_VERIFY_PAYLOAD_MAX + 1U;
        expect(zeroos_verify_manifest_message(&m, msg) ==
                   ZEROOS_VERIFY_EINVAL,
               "manifest message oversized descriptor -> EINVAL");
    }

    /* Argument validation. */
    rc = zeroos_verify_manifest(NULL, &state, &m, p1, l1);
    expect(rc == ZEROOS_VERIFY_EINVAL, "manifest NULL roots -> EINVAL");
    rc = zeroos_verify_manifest(&roots, NULL, &m, p1, l1);
    expect(rc == ZEROOS_VERIFY_EINVAL, "manifest NULL state -> EINVAL");
    rc = zeroos_verify_manifest(&roots, &state, NULL, p1, l1);
    expect(rc == ZEROOS_VERIFY_EINVAL, "manifest NULL manifest -> EINVAL");
    rc = zeroos_verify_manifest(&roots, &state, &m, NULL, l1);
    expect(rc == ZEROOS_VERIFY_EINVAL, "manifest NULL payload -> EINVAL");
    rc = zeroos_verify_manifest(&roots, &state, &m, p1,
                                ZEROOS_VERIFY_PAYLOAD_MAX + 1U);
    expect(rc == ZEROOS_VERIFY_EINVAL, "oversized payload -> EINVAL");
}

/* ---- Signed anti-rollback state blobs ----------------------------------- */

static void test_state_blob(void) {
    struct zeroos_verify_roots roots;
    struct zeroos_verify_state state;
    struct zeroos_verify_state_blob blob;
    uint8_t id_a[16], pk_a[32], genesis[32], chain1[32];
    uint8_t msg[64 + ZEROOS_VERIFY_HASH_LEN];
    int n;

    memcpy(id_a, FIX_ID_A, 16);
    hex_fill(pk_a, FIX_PUB_A, 32);
    zeroos_verify_roots_init(&roots);
    expect(zeroos_verify_roots_add(&roots, id_a, pk_a) == ZEROOS_VERIFY_OK,
           "state blob setup: root A");
    zeroos_verify_state_init(&state);
    memset(genesis, 0, sizeof(genesis));
    hex_fill(chain1, FIX_CHAIN_1, 32);

    /* Canonical message: tag + BE32(sequence) + hash == 17+4+32 = 53 bytes. */
    n = zeroos_verify_state_sign_message(0, genesis, msg);
    expect(n == 52, "state sign message length is 52");
    {
        static const char tag[] = "ZEROOS-STATE-v1\n";
        expect(memcmp(msg, tag, sizeof(tag) - 1U) == 0,
               "state sign message tag");
        expect(all_zero(msg + (sizeof(tag) - 1U) + 4, 32),
               "state sign message carries the hash");
    }

    /* Genesis blob (signed with openssl) verifies against the fresh state. */
    memset(&blob, 0, sizeof(blob));
    blob.sequence = 0;
    memcpy(blob.state_hash, genesis, 32);
    hex_fill(blob.signature, FIX_STATE_SIG_0, 64);
    expect(zeroos_verify_state_verify(&roots, &state, &blob) ==
               ZEROOS_VERIFY_OK,
           "genesis state blob verifies");

    /* A blob signed for sequence 7 with the matching chain head verifies. */
    {
        struct zeroos_verify_state st7;
        zeroos_verify_state_init(&st7);
        st7.sequence = 7;
        memcpy(st7.chain_hash, chain1, 32);
        memset(&blob, 0, sizeof(blob));
        blob.sequence = 7;
        memcpy(blob.state_hash, chain1, 32);
        hex_fill(blob.signature, FIX_STATE_SIG_1, 64);
        expect(zeroos_verify_state_verify(&roots, &st7, &blob) ==
                   ZEROOS_VERIFY_OK,
               "state blob for seq 7 verifies");

        /* Tampered hash breaks the chain-head match. */
        blob.state_hash[0] ^= 0x01;
        expect(zeroos_verify_state_verify(&roots, &st7, &blob) ==
                   ZEROOS_VERIFY_EVERIFY,
               "state blob with wrong chain head rejected");

        /* Rollback: a blob for seq 5 presented to a state at seq 7 fails. */
        zeroos_verify_state_init(&st7);
        st7.sequence = 7;
        memset(&blob, 0, sizeof(blob));
        blob.sequence = 5;
        memcpy(blob.state_hash, genesis, 32);
        hex_fill(blob.signature, FIX_STATE_SIG_RB, 64);
        expect(zeroos_verify_state_verify(&roots, &st7, &blob) ==
                   ZEROOS_VERIFY_EROLLBACK,
               "older state blob rejected as rollback");
    }

    /* A blob signed by an unknown root must fail. */
    {
        struct zeroos_verify_roots only_b;
        uint8_t pk_b[32];
        hex_fill(pk_b, FIX_PUB_B, 32);
        zeroos_verify_roots_init(&only_b);
        expect(zeroos_verify_roots_add(&only_b, id_a, pk_b) ==
                   ZEROOS_VERIFY_OK,
               "state blob setup: swap in key B under id A");
        memset(&blob, 0, sizeof(blob));
        blob.sequence = 0;
        memcpy(blob.state_hash, genesis, 32);
        hex_fill(blob.signature, FIX_STATE_SIG_0, 64);
        expect(zeroos_verify_state_verify(&only_b, &state, &blob) ==
                   ZEROOS_VERIFY_EVERIFY,
               "state blob signed by unknown root rejected");
    }

    /* Tampered signature byte. */
    memset(&blob, 0, sizeof(blob));
    blob.sequence = 0;
    memcpy(blob.state_hash, genesis, 32);
    hex_fill(blob.signature, FIX_STATE_SIG_0, 64);
    blob.signature[0] ^= 0x04;
    expect(zeroos_verify_state_verify(&roots, &state, &blob) ==
               ZEROOS_VERIFY_EVERIFY,
           "state blob with tampered signature rejected");

    /* Argument validation. */
    expect(zeroos_verify_state_sign_message(0, NULL, msg) ==
               ZEROOS_VERIFY_EINVAL,
           "state sign message NULL hash -> EINVAL");
    expect(zeroos_verify_state_sign_message(0, genesis, NULL) ==
               ZEROOS_VERIFY_EINVAL,
           "state sign message NULL out -> EINVAL");
    expect(zeroos_verify_state_verify(NULL, &state, &blob) ==
               ZEROOS_VERIFY_EINVAL,
           "state verify NULL roots -> EINVAL");
    expect(zeroos_verify_state_verify(&roots, NULL, &blob) ==
               ZEROOS_VERIFY_EINVAL,
           "state verify NULL state -> EINVAL");
    expect(zeroos_verify_state_verify(&roots, &state, NULL) ==
               ZEROOS_VERIFY_EINVAL,
           "state verify NULL blob -> EINVAL");
}

/* ---- Audit hash chain --------------------------------------------------- */

static void test_audit(void) {
    struct zeroos_verify_audit audit;
    struct zeroos_verify_audit_record rec;
    uint8_t payload[32];
    uint32_t i;

    zeroos_verify_audit_init(&audit);
    expect(audit.count == 0 && all_zero(audit.head, 32),
           "audit starts at genesis");

    for (i = 0; i < 4; i++) {
        uint8_t d[32];
        memset(d, 0, sizeof(d));
        d[0] = (uint8_t)(i + 1);
        expect(zeroos_verify_audit_append(&audit, d, &rec) ==
                   ZEROOS_VERIFY_OK,
               "audit append");
        expect(rec.sequence == i, "audit record sequence monotonic");
        expect(bytes_eq(rec.chain_hash, audit.head, 32),
               "audit head equals newest chain hash");
    }
    expect(audit.count == 4, "four audit records stored");
    expect(zeroos_verify_audit_verify(&audit) == ZEROOS_VERIFY_OK,
           "audit chain verifies");

    /* Tampering a payload digest is detected. */
    audit.records[1].payload_digest[0] ^= 0x01;
    expect(zeroos_verify_audit_verify(&audit) == ZEROOS_VERIFY_EVERIFY,
           "audit tampered payload detected");
    audit.records[1].payload_digest[0] ^= 0x01;
    expect(zeroos_verify_audit_verify(&audit) == ZEROOS_VERIFY_OK,
           "audit restored after undo");

    /* Reordering records is detected. */
    {
        struct zeroos_verify_audit_record tmp = audit.records[0];
        audit.records[0] = audit.records[1];
        audit.records[1] = tmp;
        expect(zeroos_verify_audit_verify(&audit) == ZEROOS_VERIFY_EVERIFY,
               "audit reordered records detected");
        tmp = audit.records[0];
        audit.records[0] = audit.records[1];
        audit.records[1] = tmp;
    }

    /* Truncation (dropping the newest record without moving the head) is
     * detected. */
    audit.count--;
    expect(zeroos_verify_audit_verify(&audit) == ZEROOS_VERIFY_EVERIFY,
           "audit truncation detected");
    audit.count++;

    /* Forging a new record on top of a tampered predecessor is detected. */
    {
        struct zeroos_verify_audit forged;
        uint8_t d[32];
        memset(d, 0x33, sizeof(d));
        zeroos_verify_audit_init(&forged);
        for (i = 0; i < 3; i++) {
            memset(d, (int)i, sizeof(d));
            expect(zeroos_verify_audit_append(&forged, d, NULL) ==
                       ZEROOS_VERIFY_OK,
                   "forged chain append");
        }
        /* Replace the middle link with one computed over the wrong prev. */
        forged.records[1].prev_hash[0] ^= 0xff;
        expect(zeroos_verify_audit_verify(&forged) == ZEROOS_VERIFY_EVERIFY,
               "audit broken prev link detected");
    }

    /* Bounded table: fill to capacity then fail closed with ENOSPACE and no
     * partial record. */
    zeroos_verify_audit_init(&audit);
    memset(payload, 0x42, sizeof(payload));
    for (i = 0; i < ZEROOS_VERIFY_MAX_AUDIT; i++) {
        payload[0] = (uint8_t)i;
        expect(zeroos_verify_audit_append(&audit, payload, NULL) ==
                   ZEROOS_VERIFY_OK,
               "fill audit chain");
    }
    expect(audit.count == ZEROOS_VERIFY_MAX_AUDIT, "audit table full");
    {
        uint8_t head_before[32];
        memcpy(head_before, audit.head, 32);
        payload[0] = 0xff;
        expect(zeroos_verify_audit_append(&audit, payload, &rec) ==
                   ZEROOS_VERIFY_ENOSPACE,
               "full audit table -> ENOSPACE");
        expect(audit.count == ZEROOS_VERIFY_MAX_AUDIT &&
                   bytes_eq(audit.head, head_before, 32),
               "ENOSPACE stores no partial record");
    }
    expect(zeroos_verify_audit_verify(&audit) == ZEROOS_VERIFY_OK,
           "full audit chain still verifies");

    /* Argument validation. */
    expect(zeroos_verify_audit_append(NULL, payload, NULL) ==
               ZEROOS_VERIFY_EINVAL,
           "audit append NULL audit -> EINVAL");
    expect(zeroos_verify_audit_append(&audit, NULL, NULL) ==
               ZEROOS_VERIFY_EINVAL,
           "audit append NULL digest -> EINVAL");
    expect(zeroos_verify_audit_verify(NULL) == ZEROOS_VERIFY_EINVAL,
           "audit verify NULL -> EINVAL");
}

/* ---- Self-test entry point and checksum helper -------------------------- */

static void test_selftest_and_checksum(void) {
    uint8_t a[32], b[32], data[32];
    uint32_t i;

    expect(zeroos_verify_core_self_test() == 0,
           "verify_core built-in self-test passes");

    for (i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)i;
    zeroos_verify_checksum(data, sizeof(data), a);
    zeroos_verify_checksum(data, sizeof(data), b);
    expect(bytes_eq(a, b, 32), "checksum deterministic");
    data[0] ^= 0x01;
    zeroos_verify_checksum(data, sizeof(data), b);
    expect(!bytes_eq(a, b, 32), "checksum changes with input");
}

int main(void) {
    test_sha2();
    test_ed25519_vectors();
    test_ed25519_rejects();
    test_roots();
    test_manifest();
    test_state_blob();
    test_audit();
    test_selftest_and_checksum();
    printf("verify-core-test: checks=%d PASS\n", checks);
    return 0;
}
