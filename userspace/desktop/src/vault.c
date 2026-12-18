/* Vault core — AEAD wrapping via the certified kernel crypto module.
 * The crypto header explicitly assigns nonce generation and key
 * storage policy to this layer; plaintext is never retained. */
#include <zeroos/desktop/vault.h>
#include "crypto.h"

#define V_NONCE  ZEROOS_CHACHA20_NONCE_LEN  /* 12 */
#define V_TAG    ZEROOS_AEAD_TAG_LEN        /* 16 */

/* entry layout: nonce | ciphertext | tag */
static int v_bad(void) { return -22; }
/* Volatile stores prevent the compiler from deleting security-sensitive wipes. */
static void v_wipe(void *memory, uint32_t length) {
    volatile uint8_t *bytes=(volatile uint8_t *)memory;
    while (length--)
        *bytes++=0;
}
static int v_eq(const char *a, const char *b) {
    for (uint32_t i=0; i<ZD_VAULT_NAME; ++i) {
        if (a[i]!=b[i])
            return 0;
        if (a[i]==0)
            return 1;
    }
    return 0; /* unterminated stored names are invalid */
}
static int v_find(const struct zd_vault *v, const char *name) {
    int i;
    for (i = 0; i < ZD_VAULT_MAX; ++i)
        if (v->entries[i].in_use && v_eq(v->entries[i].name, name))
            return i;
    return -1;
}
/* AEAD nonce reuse under one key is catastrophic. The OS must supply a
 * CSPRNG-backed unique-nonce source; also reject collisions with any nonce
 * still represented by a live vault entry. */
static int v_nonce_in_use(const struct zd_vault *v,
                          const uint8_t nonce[V_NONCE]) {
    for (int entry=0; entry<ZD_VAULT_MAX; ++entry) {
        uint8_t difference=0;
        if (!v->entries[entry].in_use ||
            v->entries[entry].ct_len<V_NONCE)
            continue;
        for (uint32_t i=0; i<V_NONCE; ++i)
            difference|=(uint8_t)(v->entries[entry].ct[i]^nonce[i]);
        if (difference==0)
            return 1;
    }
    return 0;
}

void zd_vault_init(struct zd_vault *v) {
    int i;
    if (!v)
        return;
    for (i = 0; i < ZD_VAULT_KEY_LEN; ++i)
        v->key[i] = 0;
    v->unlocked = 0;
    v->nonce_source = 0;
    v->nonce_context = 0;
    for (i = 0; i < ZD_VAULT_MAX; ++i) {
        v->entries[i].name[0] = 0;
        v->entries[i].ct_len = 0;
        v->entries[i].in_use = 0;
    }
    v->stats.puts = v->stats.gets = v->stats.get_denied = 0;
    v->stats.auth_failures = v->stats.wipes = v->stats.rejected = 0;
}

int zd_vault_set_nonce_source(struct zd_vault *v,
                              zd_vault_nonce_source_fn source,
                              void *context) {
    if (!v)
        return v_bad();
    if (v->unlocked || zd_vault_count(v)!=0)
        return -16;
    v->nonce_source=source;
    v->nonce_context=source ? context : 0;
    return 0;
}

int zd_vault_unlock(struct zd_vault *v, const uint8_t key[ZD_VAULT_KEY_LEN]) {
    int i;
    if (!v || !key)
        return v_bad();
    for (i = 0; i < ZD_VAULT_KEY_LEN; ++i)
        v->key[i] = key[i];
    v->unlocked = 1;
    return 0;
}

int zd_vault_lock(struct zd_vault *v) {
    if (!v)
        return v_bad();
    v_wipe(v->key,sizeof(v->key)); /* ciphertext remains */
    v->unlocked = 0;
    v->stats.wipes++;
    return 0;
}

int zd_vault_put(struct zd_vault *v, const char *name,
                 const uint8_t *secret, uint32_t secret_len) {
    int idx, i;
    uint8_t nonce[V_NONCE];
    uint8_t encoded[ZD_VAULT_CT_MAX];
    int r;
    uint32_t slen;

    if (!v)
        return v_bad();
    if (!name || !name[0] || !secret || secret_len == 0 ||
        secret_len > ZD_VAULT_SECRET_MAX) {
        v->stats.rejected++;
        return v_bad();
    }
    for (slen = 0; slen < ZD_VAULT_NAME && name[slen]; ++slen)
        ;
    if (slen >= ZD_VAULT_NAME) {
        v->stats.rejected++;
        return v_bad();
    }
    if (ZD_VAULT_CT_MAX < V_NONCE + secret_len + V_TAG) {
        v->stats.rejected++;
        return v_bad();
    }
    if (!v->unlocked) {
        v->stats.rejected++;
        return -1;
    }
    idx = v_find(v, name);
    if (idx < 0) {
        for (i = 0; i < ZD_VAULT_MAX; ++i)
            if (!v->entries[i].in_use) {
                idx = i;
                break;
            }
    }
    if (idx < 0)
        return -28; /* ENOSPC */
    if (!v->nonce_source ||
        v->nonce_source(v->nonce_context,nonce)!=0 ||
        v_nonce_in_use(v,nonce)) {
        for (i=0; i<(int)V_NONCE; ++i)
            nonce[i]=0;
        v->stats.rejected++;
        return -11; /* EAGAIN: no trustworthy unique nonce */
    }
    for (i=0; i<ZD_VAULT_CT_MAX; ++i)
        encoded[i]=0;
    r = zeroos_aead_encrypt(v->key, nonce, (const uint8_t *)name,
                            slen, secret, secret_len,
                            encoded + V_NONCE,
                            encoded + V_NONCE + secret_len);
    if (r != ZCRYPTO_OK) {
        for (i=0; i<(int)V_NONCE; ++i)
            nonce[i]=0;
        for (i=0; i<ZD_VAULT_CT_MAX; ++i)
            encoded[i]=0;
        return -5;
    }
    for (i=0; i<(int)V_NONCE; ++i)
        encoded[i]=nonce[i];
    /* Publish only after the complete replacement ciphertext is ready. */
    for (i=0; i<ZD_VAULT_CT_MAX; ++i)
        v->entries[idx].ct[i]=0;
    for (i=0; i<(int)(V_NONCE+secret_len+V_TAG); ++i)
        v->entries[idx].ct[i]=encoded[i];
    v->entries[idx].ct_len = V_NONCE + secret_len + V_TAG;
    for (i = 0; i < (int)slen; ++i)
        v->entries[idx].name[i] = name[i];
    v->entries[idx].name[slen] = 0;
    v->entries[idx].in_use = 1;
    for (i=0; i<(int)V_NONCE; ++i)
        nonce[i]=0;
    for (i=0; i<ZD_VAULT_CT_MAX; ++i)
        encoded[i]=0;
    v->stats.puts++;
    return 0;
}

int zd_vault_get(struct zd_vault *v, const char *name,
                 uint8_t *out, uint32_t out_cap, uint32_t *out_len) {
    int idx, r;
    uint32_t pt_len, slen;
    if (!v)
        return v_bad();
    if (!name || !out || !out_len) {
        v->stats.rejected++;
        return v_bad();
    }
    if (!v->unlocked) {
        v->stats.get_denied++;
        return -1;
    }
    idx = v_find(v, name);
    if (idx < 0)
        return -2;
    if (v->entries[idx].ct_len < V_NONCE + V_TAG ||
        v->entries[idx].ct_len > V_NONCE + ZD_VAULT_SECRET_MAX + V_TAG ||
        v->entries[idx].ct_len > ZD_VAULT_CT_MAX)
        return -5;
    pt_len = v->entries[idx].ct_len - V_NONCE - V_TAG;
    if (out_cap < pt_len)
        return -22;
    for (slen = 0; slen < ZD_VAULT_NAME && name[slen]; ++slen)
        ;
    r = zeroos_aead_decrypt(v->key, v->entries[idx].ct,
                            (const uint8_t *)name, slen,
                            v->entries[idx].ct + V_NONCE, pt_len,
                            v->entries[idx].ct + V_NONCE + pt_len, out);
    if (r != ZCRYPTO_OK) {
        v->stats.auth_failures++;
        return -3; /* tamper or wrong key — explicit, never silent */
    }
    v->stats.gets++;
    *out_len = pt_len;
    return 0;
}

int zd_vault_forget(struct zd_vault *v, const char *name) {
    int idx;
    if (!v || !name)
        return v_bad();
    idx = v_find(v, name);
    if (idx < 0)
        return -2;
    v_wipe(v->entries[idx].ct,sizeof(v->entries[idx].ct));
    v_wipe(v->entries[idx].name,sizeof(v->entries[idx].name));
    v->entries[idx].ct_len = 0;
    v->entries[idx].in_use = 0;
    return 0;
}

int zd_vault_count(const struct zd_vault *v) {
    int i, n = 0;
    if (!v)
        return -22;
    for (i = 0; i < ZD_VAULT_MAX; ++i)
        if (v->entries[i].in_use)
            ++n;
    return n;
}
