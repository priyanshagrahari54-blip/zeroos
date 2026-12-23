#ifndef ZEROOS_DESKTOP_ZPASSKEY_H
#define ZEROOS_DESKTOP_ZPASSKEY_H

/* zpasskey — passkey credentials + WebAuthn assertion ceremony
 * (Sprint 6), with vault-backed secret storage.
 *
 * The module owns the credential records and the authenticator-data /
 * signature plumbing of a get-assertion ceremony (rpIdHash binding,
 * UP/UV flags, big-endian signature counter with clone detection,
 * challenge binding via base64url challenge inside clientDataJSON).
 * The signer sits behind the authenticator boundary: the built-in
 * software authenticator is HMAC-SHA256 over authData || clientDataHash
 * with a 32-byte per-credential key — the same shape a hardware signer
 * would replace.  Credential keys live ONLY in the AEAD vault ("pk.N"):
 * a locked vault cannot assert or create.
 *
 * create() takes the caller-supplied 32-byte seed as its entropy
 * parameter (house rule: no hidden clocks or RNG state); key material
 * is derived as SHA-256(seed || label) — deterministic, testable.
 */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/vault.h>

#define ZD_PASSKEY_MAX       8
#define ZD_PASSKEY_RP        64
#define ZD_PASSKEY_USER      32
#define ZD_PASSKEY_CRED_ID   32
#define ZD_PASSKEY_AUTHDATA  37 /* rpIdHash 32 + flags 1 + counter 4 */
#define ZD_PASSKEY_SIG       32
#define ZD_PASSKEY_KEY       32

struct zd_passkey {
    uint8_t in_use;
    char rp_id[ZD_PASSKEY_RP];
    char user_name[ZD_PASSKEY_USER];
    uint8_t cred_id[ZD_PASSKEY_CRED_ID];
    uint8_t user_id[32];
    uint8_t user_id_len;
    uint32_t sign_count;    /* authenticator counter (assert) */
    uint32_t verify_count;  /* verifier high-water (verify) */
};

struct zd_passkey_store {
    struct zd_passkey creds[ZD_PASSKEY_MAX];
    struct zd_vault *vault;
    struct {
        uint32_t created, asserted, verified, rejects, clones;
    } stats;
};

void zd_passkey_init(struct zd_passkey_store *s, struct zd_vault *vault);

/* Register a credential (vault must be unlocked).  seed supplies the
 * entropy; rp_id/user_name are length-capped (oversize rejects).
 * Returns the slot (>= 0), or -ZD_EINVAL / -ZD_EPERM (locked or no
 * vault) / -ZD_ESTATE (table full) / -ZD_ENOENT (vault write failed). */
int zd_passkey_create(struct zd_passkey_store *s, const char *rp_id,
                      const char *user_name, const uint8_t user_id[32],
                      uint8_t user_id_len, const uint8_t seed[32]);

/* get-assertion ceremony: builds 37-byte authenticator data and signs
 * authData || SHA-256(client_data) with the vault-held credential key.
 * Returns 0 or -ZD_EINVAL / -ZD_ENOENT (no such slot) / -ZD_EPERM
 * (vault locked).  sign_count increments per successful assertion. */
int zd_passkey_assert(struct zd_passkey_store *s, uint32_t slot,
                      const char *client_data, uint32_t client_len,
                      uint8_t out_authdata[ZD_PASSKEY_AUTHDATA],
                      uint8_t out_sig[ZD_PASSKEY_SIG]);

/* Verify an assertion: rpIdHash + UP flag + counter monotonicity +
 * signature.  The challenge is bound by requiring its base64url form
 * inside client_data. Returns 0 or -ZD_EINVAL / -ZD_ENOENT /
 * -ZD_EPERM (vault) / -ZD_ESTATE (counter rollback = cloned token,
 * counted in stats.clones) / -ZD_EDATA (signature or binding failed,
 * counted in stats.rejects). */
int zd_passkey_verify(struct zd_passkey_store *s, uint32_t slot,
                      const uint8_t challenge[32],
                      const char *client_data, uint32_t client_len,
                      const uint8_t authdata[ZD_PASSKEY_AUTHDATA],
                      const uint8_t sig[ZD_PASSKEY_SIG]);

int zd_passkey_forget(struct zd_passkey_store *s, uint32_t slot);
uint32_t zd_passkey_count(const struct zd_passkey_store *s);

#endif
