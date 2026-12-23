/* zpasskey — passkey records + WebAuthn get-assertion ceremony.
 * Software authenticator: HMAC-SHA256.  Zero heap. */

#include <zeroos/desktop/zpasskey.h>
#include <zeroos/desktop/zsha.h>

static uint32_t pk_len(const char *s, uint32_t cap) {
    uint32_t n = 0;
    while (n < cap && s && s[n])
        ++n;
    return n;
}

static void pk_copy(char *dst, uint32_t cap, const char *src, uint32_t n) {
    uint32_t i = 0;
    while (i + 1 < cap && i < n) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int pk_eq_bytes(const uint8_t *a, const uint8_t *b, uint32_t n) {
    uint32_t i;
    uint8_t d = 0;
    for (i = 0; i < n; ++i)
        d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

/* base64url, unpadded (RFC 4648 §5) — for the challenge binding check */
static uint32_t b64url(const uint8_t *in, uint32_t n, char *out,
                       uint32_t cap) {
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
        if (o + 1 >= cap)
            return 0;
        out[o++] = alpha[(v >> 18) & 63u];
        if (o + 1 >= cap)
            return 0;
        out[o++] = alpha[(v >> 12) & 63u];
        if (rem > 1) {
            if (o + 1 >= cap)
                return 0;
            out[o++] = alpha[(v >> 6) & 63u];
        }
        if (rem > 2) {
            if (o + 1 >= cap)
                return 0;
            out[o++] = alpha[v & 63u];
        }
        i += 3;
    }
    out[o] = 0;
    return o;
}

static int contains(const char *hay, uint32_t hay_len, const char *needle,
                    uint32_t needle_len) {
    uint32_t i;
    if (needle_len == 0 || hay_len < needle_len)
        return 0;
    for (i = 0; i + needle_len <= hay_len; ++i) {
        uint32_t k = 0;
        while (k < needle_len && hay[i + k] == needle[k])
            ++k;
        if (k == needle_len)
            return 1;
    }
    return 0;
}

static void vault_name(uint32_t slot, char out[8]) {
    out[0] = 'p';
    out[1] = 'k';
    out[2] = '.';
    out[3] = (char)('0' + slot % 10);
    out[4] = 0;
}

static void derive_key(const uint8_t seed[32], const uint8_t cred_id[32],
                       uint8_t key[ZD_PASSKEY_KEY]) {
    struct zsha256 c;
    static const char label[] = "zpasskey-key";
    zsha256_init(&c);
    zsha256_update(&c, seed, 32);
    zsha256_update(&c, (const uint8_t *)label, sizeof(label) - 1);
    zsha256_update(&c, cred_id, ZD_PASSKEY_CRED_ID);
    zsha256_final(&c, key);
}

static void rp_hash(const char *rp_id, uint32_t rp_len,
                    uint8_t out[ZSHA256_DIGEST]) {
    zsha256_hash((const uint8_t *)rp_id, rp_len, out);
}

static void sign_mac(const uint8_t key[ZD_PASSKEY_KEY],
                     const uint8_t *authdata, uint32_t authdata_len,
                     const uint8_t client_hash[ZSHA256_DIGEST],
                     uint8_t sig[ZD_PASSKEY_SIG]) {
    uint8_t buf[ZD_PASSKEY_AUTHDATA + ZSHA256_DIGEST];
    uint32_t i;
    for (i = 0; i < authdata_len && i < sizeof(buf); ++i)
        buf[i] = authdata[i];
    for (i = 0; i < ZSHA256_DIGEST && authdata_len + i < sizeof(buf); ++i)
        buf[authdata_len + i] = client_hash[i];
    zhmac_sha256(key, ZD_PASSKEY_KEY, buf,
                 authdata_len + ZSHA256_DIGEST, sig);
}

void zd_passkey_init(struct zd_passkey_store *s, struct zd_vault *vault) {
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < ZD_PASSKEY_MAX; ++i)
        s->creds[i].in_use = 0;
    s->vault = vault;
    s->stats.created = 0;
    s->stats.asserted = 0;
    s->stats.verified = 0;
    s->stats.rejects = 0;
    s->stats.clones = 0;
}

int zd_passkey_create(struct zd_passkey_store *s, const char *rp_id,
                      const char *user_name, const uint8_t user_id[32],
                      uint8_t user_id_len, const uint8_t seed[32]) {
    uint32_t rp_len, un_len, i, slot;
    struct zd_passkey *pk;
    char vname[8];
    uint8_t rph[ZSHA256_DIGEST], key[ZD_PASSKEY_KEY];
    struct zsha256 c;
    static const char id_label[] = "zpasskey-id";
    if (!s || !rp_id || !user_name || !user_id || !seed)
        return -ZD_EINVAL;
    if (!s->vault || !s->vault->unlocked)
        return -ZD_EPERM;
    rp_len = pk_len(rp_id, ZD_PASSKEY_RP);
    un_len = pk_len(user_name, ZD_PASSKEY_USER);
    if (rp_len == 0 || rp_len >= ZD_PASSKEY_RP ||
        un_len == 0 || un_len >= ZD_PASSKEY_USER ||
        user_id_len > 32)
        return -ZD_EINVAL;
    slot = ZD_PASSKEY_MAX;
    for (i = 0; i < ZD_PASSKEY_MAX; ++i)
        if (!s->creds[i].in_use) {
            slot = i;
            break;
        }
    if (slot == ZD_PASSKEY_MAX)
        return -ZD_ESTATE;
    pk = &s->creds[slot];
    rp_hash(rp_id, rp_len, rph);
    /* cred_id = SHA-256(seed || label || rpIdHash) */
    zsha256_init(&c);
    zsha256_update(&c, seed, 32);
    zsha256_update(&c, (const uint8_t *)id_label, sizeof(id_label) - 1);
    zsha256_update(&c, rph, ZSHA256_DIGEST);
    zsha256_final(&c, pk->cred_id);
    derive_key(seed, pk->cred_id, key);
    vault_name(slot, vname);
    if (zd_vault_put(s->vault, vname, key, ZD_PASSKEY_KEY) != 0)
        return -ZD_ENOENT;
    pk_copy(pk->rp_id, ZD_PASSKEY_RP, rp_id, rp_len);
    pk_copy(pk->user_name, ZD_PASSKEY_USER, user_name, un_len);
    for (i = 0; i < 32; ++i)
        pk->user_id[i] = i < user_id_len ? user_id[i] : 0;
    pk->user_id_len = user_id_len;
    pk->sign_count = 0;
    pk->verify_count = 0;
    pk->in_use = 1;
    s->stats.created++;
    return (int)slot;
}

static int load_key(struct zd_passkey_store *s, uint32_t slot,
                    uint8_t key[ZD_PASSKEY_KEY]) {
    char vname[8];
    uint32_t n = 0;
    vault_name(slot, vname);
    if (zd_vault_get(s->vault, vname, key, ZD_PASSKEY_KEY, &n) != 0 ||
        n != ZD_PASSKEY_KEY)
        return -ZD_EPERM;
    return 0;
}

int zd_passkey_assert(struct zd_passkey_store *s, uint32_t slot,
                      const char *client_data, uint32_t client_len,
                      uint8_t out_authdata[ZD_PASSKEY_AUTHDATA],
                      uint8_t out_sig[ZD_PASSKEY_SIG]) {
    struct zd_passkey *pk;
    uint8_t key[ZD_PASSKEY_KEY], rph[ZSHA256_DIGEST];
    uint8_t ch[ZSHA256_DIGEST];
    uint32_t rp_len, i, ctr;
    if (!s || !client_data || !out_authdata || !out_sig)
        return -ZD_EINVAL;
    if (slot >= ZD_PASSKEY_MAX || !s->creds[slot].in_use)
        return -ZD_ENOENT;
    if (!s->vault || !s->vault->unlocked)
        return -ZD_EPERM;
    pk = &s->creds[slot];
    rp_len = pk_len(pk->rp_id, ZD_PASSKEY_RP);
    rp_hash(pk->rp_id, rp_len, rph);
    ctr = pk->sign_count + 1;
    if (ctr == 0)
        ctr = 1; /* wrap guard: never emit counter 0 */
    for (i = 0; i < ZSHA256_DIGEST; ++i)
        out_authdata[i] = rph[i];
    out_authdata[32] = 0x05; /* UP | UV */
    out_authdata[33] = (uint8_t)(ctr >> 24);
    out_authdata[34] = (uint8_t)(ctr >> 16);
    out_authdata[35] = (uint8_t)(ctr >> 8);
    out_authdata[36] = (uint8_t)ctr;
    zsha256_hash((const uint8_t *)client_data, client_len, ch);
    if (load_key(s, slot, key) != 0)
        return -ZD_EPERM;
    sign_mac(key, out_authdata, ZD_PASSKEY_AUTHDATA, ch, out_sig);
    pk->sign_count = ctr;
    s->stats.asserted++;
    return 0;
}

int zd_passkey_verify(struct zd_passkey_store *s, uint32_t slot,
                      const uint8_t challenge[32],
                      const char *client_data, uint32_t client_len,
                      const uint8_t authdata[ZD_PASSKEY_AUTHDATA],
                      const uint8_t sig[ZD_PASSKEY_SIG]) {
    struct zd_passkey *pk;
    uint8_t key[ZD_PASSKEY_KEY], rph[ZSHA256_DIGEST];
    uint8_t ch[ZSHA256_DIGEST], expect[ZD_PASSKEY_SIG];
    char cb[48];
    uint32_t rp_len, ctr;
    if (!s || !challenge || !client_data || !authdata || !sig)
        return -ZD_EINVAL;
    if (slot >= ZD_PASSKEY_MAX || !s->creds[slot].in_use)
        return -ZD_ENOENT;
    if (!s->vault || !s->vault->unlocked)
        return -ZD_EPERM;
    pk = &s->creds[slot];
    rp_len = pk_len(pk->rp_id, ZD_PASSKEY_RP);
    rp_hash(pk->rp_id, rp_len, rph);
    if (!pk_eq_bytes(authdata, rph, ZSHA256_DIGEST) ||
        !(authdata[32] & 0x01)) {
        s->stats.rejects++;
        return -ZD_EPERM;
    }
    /* challenge binding: base64url(challenge) must appear in clientData */
    if (b64url(challenge, 32, cb, sizeof(cb)) == 0 ||
        !contains(client_data, client_len, cb, pk_len(cb, sizeof(cb)))) {
        s->stats.rejects++;
        return -ZD_EPERM;
    }
    ctr = ((uint32_t)authdata[33] << 24) | ((uint32_t)authdata[34] << 16) |
          ((uint32_t)authdata[35] << 8) | authdata[36];
    if (ctr != 0 && ctr <= pk->verify_count) {
        s->stats.clones++;
        return -ZD_ESTATE; /* replay / cloned authenticator */
    }
    zsha256_hash((const uint8_t *)client_data, client_len, ch);
    if (load_key(s, slot, key) != 0)
        return -ZD_EPERM;
    sign_mac(key, authdata, ZD_PASSKEY_AUTHDATA, ch, expect);
    if (!pk_eq_bytes(expect, sig, ZD_PASSKEY_SIG)) {
        s->stats.rejects++;
        return -ZD_EPERM;
    }
    if (ctr > pk->verify_count)
        pk->verify_count = ctr;
    s->stats.verified++;
    return 0;
}

int zd_passkey_forget(struct zd_passkey_store *s, uint32_t slot) {
    char vname[8];
    if (!s)
        return -ZD_EINVAL;
    if (slot >= ZD_PASSKEY_MAX || !s->creds[slot].in_use)
        return -ZD_ENOENT;
    s->creds[slot].in_use = 0;
    if (s->vault) {
        vault_name(slot, vname);
        zd_vault_forget(s->vault, vname);
    }
    return 0;
}

uint32_t zd_passkey_count(const struct zd_passkey_store *s) {
    uint32_t i, n = 0;
    if (!s)
        return 0;
    for (i = 0; i < ZD_PASSKEY_MAX; ++i)
        if (s->creds[i].in_use)
            ++n;
    return n;
}
