/* zpasskey tests — create/assert/verify ceremony, tamper battery,
 * vault integration, negative battery. */

#include "test_harness.h"
#include <zeroos/desktop/zpasskey.h>

static void t_b64url(const uint8_t *in, uint32_t n, char *out) {
    static const char *alpha =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    uint32_t i = 0, o = 0;
    while (i < n) {
        uint32_t v = (uint32_t)in[i] << 16;
        int rem = (int)(n - i);
        if (rem > 1)
            v |= (uint32_t)in[i + 1] << 8;
        if (rem > 2)
            v |= in[i + 2];
        out[o++] = alpha[(v >> 18) & 63u];
        out[o++] = alpha[(v >> 12) & 63u];
        if (rem > 1)
            out[o++] = alpha[(v >> 6) & 63u];
        if (rem > 2)
            out[o++] = alpha[v & 63u];
        i += 3;
    }
    out[o] = 0;
}

static void t_make_client(char *buf, uint32_t cap, const uint8_t ch[32],
                          int with_challenge) {
    char cb[48];
    t_b64url(ch, 32, cb);
    if (with_challenge) {
        uint32_t i = 0, k = 0;
        const char *pre =
            "{\"type\":\"webauthn.get\",\"challenge\":\"";
        const char *post = "\",\"origin\":\"https://rp.test\"}";
        while (pre[i] && k + 1 < cap) {
            buf[k++] = pre[i++];
        }
        i = 0;
        while (cb[i] && k + 1 < cap) {
            buf[k++] = cb[i++];
        }
        i = 0;
        while (post[i] && k + 1 < cap) {
            buf[k++] = post[i++];
        }
        buf[k] = 0;
    } else {
        const char *s = "{\"type\":\"webauthn.get\",\"origin\":\"x\"}";
        uint32_t i = 0;
        while (s[i] && i + 1 < cap) {
            buf[i] = s[i];
            ++i;
        }
        buf[i] = 0;
    }
}

static void t_setup(struct zd_vault *v, struct zd_passkey_store *s) {
    uint8_t key[32];
    uint32_t i;
    for (i = 0; i < 32; ++i)
        key[i] = (uint8_t)(0xa0 + i);
    zd_vault_init(v);
    ZD_CHECK_OK(zd_vault_unlock(v, key));
    zd_passkey_init(s, v);
}

static void pk_lifecycle(void) {
    struct zd_vault v;
    struct zd_passkey_store s;
    uint8_t uid[32], seed[32];
    uint32_t i;
    int a, b;
    for (i = 0; i < 32; ++i) {
        uid[i] = (uint8_t)i;
        seed[i] = (uint8_t)(0x11 + i);
    }
    t_setup(&v, &s);
    a = zd_passkey_create(&s, "https://rp.test", "alice", uid, 8, seed);
    ZD_CHECK(a == 0);
    seed[0] ^= 0xff;
    b = zd_passkey_create(&s, "https://other.test", "bob", uid, 8, seed);
    ZD_CHECK(b == 1);
    ZD_CHECK_EQ(zd_passkey_count(&s), 2);
    ZD_CHECK_OK(zd_passkey_forget(&s, (uint32_t)a));
    ZD_CHECK_ERR(zd_passkey_forget(&s, (uint32_t)a), ZD_ENOENT);
    ZD_CHECK_EQ(zd_passkey_count(&s), 1);
}

static void pk_assert_verify(void) {
    struct zd_vault v;
    struct zd_passkey_store s;
    uint8_t uid[32], seed[32], ch[32];
    uint8_t ad[ZD_PASSKEY_AUTHDATA], sig[ZD_PASSKEY_SIG];
    char cd[160];
    uint32_t i;
    int slot;
    for (i = 0; i < 32; ++i) {
        uid[i] = (uint8_t)i;
        seed[i] = (uint8_t)(0x22 + i);
        ch[i] = (uint8_t)(0x33 + i);
    }
    t_setup(&v, &s);
    slot = zd_passkey_create(&s, "https://rp.test", "alice", uid, 8, seed);
    ZD_CHECK(slot == 0);
    t_make_client(cd, sizeof(cd), ch, 1);
    ZD_CHECK_OK(zd_passkey_assert(&s, (uint32_t)slot, cd,
                                  (uint32_t)strlen(cd), ad, sig));
    ZD_CHECK(ad[32] == 0x05); /* UP | UV */
    ZD_CHECK(ad[33] == 0 && ad[34] == 0 && ad[35] == 0 && ad[36] == 1);
    ZD_CHECK_OK(zd_passkey_verify(&s, (uint32_t)slot, ch, cd,
                                  (uint32_t)strlen(cd), ad, sig));
    ZD_CHECK(s.stats.verified == 1);
    ZD_CHECK(s.creds[slot].sign_count == 1);
    /* replayed assertion: counter rollback = clone */
    ZD_CHECK_ERR(zd_passkey_verify(&s, (uint32_t)slot, ch, cd,
                                   (uint32_t)strlen(cd), ad, sig),
                 ZD_ESTATE);
    ZD_CHECK(s.stats.clones == 1);
    /* fresh assertion moves the counter and verifies */
    ZD_CHECK_OK(zd_passkey_assert(&s, (uint32_t)slot, cd,
                                  (uint32_t)strlen(cd), ad, sig));
    ZD_CHECK(ad[36] == 2);
    ZD_CHECK_OK(zd_passkey_verify(&s, (uint32_t)slot, ch, cd,
                                  (uint32_t)strlen(cd), ad, sig));
    ZD_CHECK(s.stats.verified == 2);
}

static void pk_tamper(void) {
    struct zd_vault v;
    struct zd_passkey_store s;
    uint8_t uid[32], seed[32], ch[32], ch2[32];
    uint8_t ad[ZD_PASSKEY_AUTHDATA], sig[ZD_PASSKEY_SIG];
    char cd[160];
    uint32_t i;
    int slot;
    for (i = 0; i < 32; ++i) {
        uid[i] = (uint8_t)i;
        seed[i] = (uint8_t)(0x44 + i);
        ch[i] = (uint8_t)(0x55 + i);
        ch2[i] = (uint8_t)(0x66 + i);
    }
    t_setup(&v, &s);
    slot = zd_passkey_create(&s, "https://rp.test", "alice", uid, 8, seed);
    ZD_CHECK(slot == 0);
    t_make_client(cd, sizeof(cd), ch, 1);
    ZD_CHECK_OK(zd_passkey_assert(&s, (uint32_t)slot, cd,
                                  (uint32_t)strlen(cd), ad, sig));
    /* tampered rpIdHash */
    ad[0] ^= 0x01;
    ZD_CHECK_ERR(zd_passkey_verify(&s, (uint32_t)slot, ch, cd,
                                   (uint32_t)strlen(cd), ad, sig),
                 ZD_EPERM);
    ad[0] ^= 0x01;
    /* tampered signature */
    sig[0] ^= 0x01;
    ZD_CHECK_ERR(zd_passkey_verify(&s, (uint32_t)slot, ch, cd,
                                   (uint32_t)strlen(cd), ad, sig),
                 ZD_EPERM);
    sig[0] ^= 0x01;
    /* wrong challenge */
    ZD_CHECK_ERR(zd_passkey_verify(&s, (uint32_t)slot, ch2, cd,
                                   (uint32_t)strlen(cd), ad, sig),
                 ZD_EPERM);
    /* clientData without the challenge */
    t_make_client(cd, sizeof(cd), ch, 0);
    ZD_CHECK_ERR(zd_passkey_verify(&s, (uint32_t)slot, ch, cd,
                                   (uint32_t)strlen(cd), ad, sig),
                 ZD_EPERM);
    ZD_CHECK(s.stats.rejects == 4);
}

static void pk_neg(void) {
    struct zd_vault v;
    struct zd_passkey_store s;
    uint8_t uid[32], seed[32], ch[32];
    uint8_t ad[ZD_PASSKEY_AUTHDATA], sig[ZD_PASSKEY_SIG];
    char cd[160], big[ZD_PASSKEY_RP + 1], bigu[ZD_PASSKEY_USER + 1];
    uint32_t i;
    for (i = 0; i < 32; ++i) {
        uid[i] = 0;
        seed[i] = (uint8_t)(0x77 + i);
        ch[i] = 1;
    }
    t_setup(&v, &s);
    t_make_client(cd, sizeof(cd), ch, 1);
    /* NULL args */
    ZD_CHECK_ERR(zd_passkey_create(NULL, "r", "u", uid, 8, seed),
                 ZD_EINVAL);
    ZD_CHECK_ERR(zd_passkey_create(&s, NULL, "u", uid, 8, seed),
                 ZD_EINVAL);
    ZD_CHECK_ERR(zd_passkey_assert(NULL, 0, cd, 1, ad, sig), ZD_EINVAL);
    ZD_CHECK_ERR(zd_passkey_assert(&s, 0, NULL, 1, ad, sig), ZD_EINVAL);
    ZD_CHECK_ERR(zd_passkey_verify(NULL, 0, ch, cd, 1, ad, sig),
                 ZD_EINVAL);
    ZD_CHECK_ERR(zd_passkey_forget(NULL, 0), ZD_EINVAL);
    ZD_CHECK_EQ(zd_passkey_count(NULL), 0);
    /* no such slot */
    ZD_CHECK_ERR(zd_passkey_assert(&s, 3, cd, 1, ad, sig), ZD_ENOENT);
    ZD_CHECK_ERR(zd_passkey_verify(&s, 3, ch, cd, 1, ad, sig), ZD_ENOENT);
    /* oversize rp / user / uid */
    for (i = 0; i < ZD_PASSKEY_RP; ++i)
        big[i] = 'r';
    big[ZD_PASSKEY_RP] = 0;
    ZD_CHECK_ERR(zd_passkey_create(&s, big, "u", uid, 8, seed),
                 ZD_EINVAL);
    for (i = 0; i < ZD_PASSKEY_USER; ++i)
        bigu[i] = 'u';
    bigu[ZD_PASSKEY_USER] = 0;
    ZD_CHECK_ERR(zd_passkey_create(&s, "r", bigu, uid, 8, seed),
                 ZD_EINVAL);
    ZD_CHECK_ERR(zd_passkey_create(&s, "r", "u", uid, 33, seed),
                 ZD_EINVAL);
    /* table full */
    for (i = 0; i < ZD_PASSKEY_MAX; ++i) {
        seed[0] = (uint8_t)i;
        ZD_CHECK(zd_passkey_create(&s, "r", "u", uid, 8, seed) ==
                 (int)i);
    }
    seed[0] = 0x99;
    ZD_CHECK_ERR(zd_passkey_create(&s, "r", "u", uid, 8, seed),
                 ZD_ESTATE);
    /* locked vault: create/assert/verify all fail */
    ZD_CHECK_OK(zd_vault_lock(&v));
    seed[0] = 0x88;
    ZD_CHECK_ERR(zd_passkey_create(&s, "r2", "u2", uid, 8, seed),
                 ZD_EPERM);
    ZD_CHECK_ERR(zd_passkey_assert(&s, 0, cd, 1, ad, sig), ZD_EPERM);
    ZD_CHECK_ERR(zd_passkey_verify(&s, 0, ch, cd, 1, ad, sig), ZD_EPERM);
    /* store without vault */
    zd_passkey_init(&s, NULL);
    ZD_CHECK_ERR(zd_passkey_create(&s, "r", "u", uid, 8, seed),
                 ZD_EPERM);
}

void zd_test_zpasskey_suite(void) {
    ZD_RUN(pk_lifecycle);
    ZD_RUN(pk_assert_verify);
    ZD_RUN(pk_tamper);
    ZD_RUN(pk_neg);
}
