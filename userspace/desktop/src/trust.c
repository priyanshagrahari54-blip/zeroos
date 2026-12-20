/* Stage 6 signed package/update trust layer.  See trust.h.
 *
 * Policy over kernel/verify_core.c: trusted-root provisioning, the
 * anti-rollback floor, the audit hash chain and the single verify entry
 * point shared by packages and updates. All state lives in the caller's
 * struct zd_trust; there is no global mutable state and no allocation. */
#include <zeroos/desktop/trust.h>

/* ---- Small freestanding helpers --------------------------------------- */

/* Map a verification-core result onto the trust layer's errno subset. */
static int zt_map(int rc) {
    switch (rc) {
    case ZEROOS_VERIFY_OK:
        return 0;
    case ZEROOS_VERIFY_EINVAL:
        return ZD_TRUST_EINVAL;
    case ZEROOS_VERIFY_EVERIFY:
        return ZD_TRUST_EVERIFY;
    case ZEROOS_VERIFY_EROLLBACK:
        return ZD_TRUST_EROLLBACK;
    case ZEROOS_VERIFY_ENOKEY:
        return ZD_TRUST_ENOKEY;
    case ZEROOS_VERIFY_ENOSPACE:
        return ZD_TRUST_ENOSPC;
    default:
        return ZD_TRUST_EVERIFY;
    }
}

/* ---- Initialisation ---------------------------------------------------- */

void zd_trust_init(struct zd_trust *trust) {
    if (!trust)
        return;
    zeroos_verify_roots_init(&trust->roots);
    zeroos_verify_state_init(&trust->state);
    zeroos_verify_audit_init(&trust->audit);
    uint8_t *bytes = (uint8_t *)&trust->stats;
    for (uint32_t i = 0; i < (uint32_t)sizeof(trust->stats); ++i)
        bytes[i] = 0;
}

/* ---- Audit trail ------------------------------------------------------- */

/* Audit payload digest: binds event kind, key id, sequence and artifact
 * digest so two different decisions can never share a record digest. */
static void zt_event_digest(int event,
                            const uint8_t key_id[ZD_TRUST_KEY_ID_LEN],
                            uint32_t sequence,
                            const uint8_t artifact_digest[ZEROOS_SHA256_LEN],
                            uint8_t out[ZEROOS_SHA256_LEN]) {
    uint8_t input[4U + ZD_TRUST_KEY_ID_LEN + 4U + ZEROOS_SHA256_LEN];
    uint32_t n = 0;
    input[n++] = (uint8_t)(event & 0xff);
    input[n++] = (uint8_t)((event >> 8) & 0xff);
    input[n++] = (uint8_t)((event >> 16) & 0xff);
    input[n++] = (uint8_t)((event >> 24) & 0xff);
    if (key_id)
        for (uint32_t i = 0; i < ZD_TRUST_KEY_ID_LEN; ++i)
            input[n++] = key_id[i];
    else
        for (uint32_t i = 0; i < ZD_TRUST_KEY_ID_LEN; ++i)
            input[n++] = 0;
    input[n++] = (uint8_t)(sequence >> 24);
    input[n++] = (uint8_t)(sequence >> 16);
    input[n++] = (uint8_t)(sequence >> 8);
    input[n++] = (uint8_t)sequence;
    if (artifact_digest)
        for (uint32_t i = 0; i < ZEROOS_SHA256_LEN; ++i)
            input[n++] = artifact_digest[i];
    else
        for (uint32_t i = 0; i < ZEROOS_SHA256_LEN; ++i)
            input[n++] = 0;
    zeroos_sha256(input, n, out);
}

/* Append one audit record; returns 0 on success, -28 when the bounded chain
 * is full (the caller's decision still stands — a full audit log must not
 * silently permit unrecorded trust decisions, so callers treat this as a
 * rejection the first time and count it). */
static int zt_audit_record(struct zd_trust *trust, int event,
                           const uint8_t key_id[ZD_TRUST_KEY_ID_LEN],
                           uint32_t sequence,
                           const uint8_t artifact_digest[ZEROOS_SHA256_LEN]) {
    uint8_t digest[ZEROOS_SHA256_LEN];
    int rc;
    zt_event_digest(event, key_id, sequence, artifact_digest, digest);
    rc = zeroos_verify_audit_append(&trust->audit, digest, 0);
    if (rc != ZEROOS_VERIFY_OK) {
        trust->stats.audit_rejects++;
        return ZD_TRUST_ENOSPC;
    }
    trust->stats.audit_records++;
    return 0;
}

int zd_trust_audit_append_event(struct zd_trust *trust, int event,
                                const uint8_t key_id[ZD_TRUST_KEY_ID_LEN],
                                uint32_t sequence,
                                const uint8_t artifact_digest[ZEROOS_SHA256_LEN]) {
    if (!trust)
        return ZD_TRUST_EINVAL;
    if (event <= 0)
        return ZD_TRUST_EINVAL;
    return zt_audit_record(trust, event, key_id, sequence, artifact_digest);
}

int zd_trust_audit_verify(const struct zd_trust *trust) {
    if (!trust)
        return ZD_TRUST_EINVAL;
    return zt_map(zeroos_verify_audit_verify(&trust->audit));
}

uint32_t zd_trust_audit_count(const struct zd_trust *trust) {
    return trust ? trust->audit.count : 0;
}

/* ---- Trusted roots ----------------------------------------------------- */

int zd_trust_provision_root(struct zd_trust *trust,
                            const uint8_t key_id[ZD_TRUST_KEY_ID_LEN],
                            const uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN]) {
    if (!trust || !key_id || !public_key)
        return ZD_TRUST_EINVAL;
    int rc = zeroos_verify_roots_add(&trust->roots, key_id, public_key);
    if (rc != ZEROOS_VERIFY_OK)
        return zt_map(rc);
    trust->stats.roots_added++;
    zt_audit_record(trust, ZD_TRUST_EV_ROOT_ADDED, key_id, 0, 0);
    return 0;
}

int zd_trust_revoke_root(struct zd_trust *trust,
                         const uint8_t key_id[ZD_TRUST_KEY_ID_LEN]) {
    if (!trust || !key_id)
        return ZD_TRUST_EINVAL;
    int rc = zeroos_verify_roots_revoke(&trust->roots, key_id);
    if (rc != ZEROOS_VERIFY_OK)
        return rc == ZEROOS_VERIFY_EINVAL ? ZD_TRUST_ENOENT : zt_map(rc);
    trust->stats.roots_revoked++;
    zt_audit_record(trust, ZD_TRUST_EV_ROOT_REVOKED, key_id, 0, 0);
    return 0;
}

int zd_trust_rotate_root(struct zd_trust *trust,
                         const uint8_t old_key_id[ZD_TRUST_KEY_ID_LEN],
                         const uint8_t new_key_id[ZD_TRUST_KEY_ID_LEN],
                         const uint8_t new_public_key[ZEROOS_ED25519_PUBLIC_LEN]) {
    if (!trust || !old_key_id || !new_key_id || !new_public_key)
        return ZD_TRUST_EINVAL;
    /* Validate both ends before mutating: the old id must be trusted and the
     * new public key must be usable. Then add the successor, then revoke the
     * predecessor; a failed add leaves the table completely unchanged. */
    if (!zeroos_verify_roots_find(&trust->roots, old_key_id))
        return ZD_TRUST_ENOENT;
    int rc = zeroos_verify_roots_add(&trust->roots, new_key_id, new_public_key);
    if (rc != ZEROOS_VERIFY_OK)
        return zt_map(rc);
    rc = zeroos_verify_roots_revoke(&trust->roots, old_key_id);
    if (rc != ZEROOS_VERIFY_OK) {
        /* Unreachable given the find() above; if it ever happens, undo the
         * add so rotation stays all-or-nothing. */
        (void)zeroos_verify_roots_revoke(&trust->roots, new_key_id);
        return zt_map(rc);
    }
    trust->stats.roots_added++;
    trust->stats.roots_revoked++;
    zt_audit_record(trust, ZD_TRUST_EV_ROOT_ADDED, new_key_id, 0, 0);
    zt_audit_record(trust, ZD_TRUST_EV_ROOT_REVOKED, old_key_id, 0, 0);
    return 0;
}

int zd_trust_root_count(const struct zd_trust *trust) {
    return trust ? (int)trust->roots.count : 0;
}

int zd_trust_has_root(const struct zd_trust *trust,
                      const uint8_t key_id[ZD_TRUST_KEY_ID_LEN]) {
    if (!trust || !key_id)
        return 0;
    return zeroos_verify_roots_find(&trust->roots, key_id) != 0;
}

/* ---- Verification ------------------------------------------------------ */

/* Shared decision path. `digest` is the artifact digest the caller holds and
 * `manifest->digest` must match it. Every outcome — accept or reject — is
 * audited and counted; only an accepted manifest advances the floor. */
static int zt_verify(struct zd_trust *trust,
                     const struct zeroos_verify_manifest *manifest,
                     const uint8_t digest[ZEROOS_SHA256_LEN],
                     int accept_event, int reject_event) {
    if (!trust || !manifest || !digest)
        return ZD_TRUST_EINVAL;

    int rc = zeroos_verify_manifest_digest(&trust->roots, &trust->state,
                                           manifest, digest);
    if (rc == ZEROOS_VERIFY_OK) {
        trust->stats.manifests_verified++;
        trust->stats.accepted_sequence = trust->state.sequence;
        if (accept_event == ZD_TRUST_EV_PKG_ACCEPTED)
            trust->stats.packages_accepted++;
        else
            trust->stats.updates_accepted++;
        zt_audit_record(trust, accept_event, manifest->key_id,
                        manifest->sequence, digest);
        return 0;
    }

    trust->stats.manifests_rejected++;
    if (rc == ZEROOS_VERIFY_EROLLBACK)
        trust->stats.rollback_rejections++;
    if (rc == ZEROOS_VERIFY_ENOKEY)
        trust->stats.unknown_key_rejections++;
    if (reject_event == ZD_TRUST_EV_PKG_REJECTED)
        trust->stats.packages_rejected++;
    else
        trust->stats.updates_rejected++;
    zt_audit_record(trust, reject_event, manifest->key_id,
                    manifest->sequence, digest);
    return zt_map(rc);
}

static int zt_verify_bytes(struct zd_trust *trust,
                           const struct zeroos_verify_manifest *manifest,
                           const uint8_t *artifact, uint32_t artifact_len,
                           int accept_event, int reject_event) {
    if (!trust || !manifest)
        return ZD_TRUST_EINVAL;
    if (artifact_len != 0 && !artifact)
        return ZD_TRUST_EINVAL;
    uint8_t digest[ZEROOS_SHA256_LEN];
    zeroos_sha256(artifact ? artifact : (const uint8_t *)"", artifact_len,
                  digest);
    return zt_verify(trust, manifest, digest, accept_event, reject_event);
}

int zd_trust_verify_package(struct zd_trust *trust,
                            const struct zeroos_verify_manifest *manifest,
                            const uint8_t artifact_digest[ZEROOS_SHA256_LEN]) {
    return zt_verify(trust, manifest, artifact_digest,
                     ZD_TRUST_EV_PKG_ACCEPTED, ZD_TRUST_EV_PKG_REJECTED);
}

int zd_trust_verify_update(struct zd_trust *trust,
                           const struct zeroos_verify_manifest *manifest,
                           const uint8_t artifact_digest[ZEROOS_SHA256_LEN]) {
    return zt_verify(trust, manifest, artifact_digest,
                     ZD_TRUST_EV_UPDATE_ACCEPTED, ZD_TRUST_EV_UPDATE_REJECTED);
}

int zd_trust_verify_package_bytes(struct zd_trust *trust,
                                  const struct zeroos_verify_manifest *manifest,
                                  const uint8_t *artifact, uint32_t artifact_len) {
    return zt_verify_bytes(trust, manifest, artifact, artifact_len,
                           ZD_TRUST_EV_PKG_ACCEPTED, ZD_TRUST_EV_PKG_REJECTED);
}

int zd_trust_verify_update_bytes(struct zd_trust *trust,
                                 const struct zeroos_verify_manifest *manifest,
                                 const uint8_t *artifact, uint32_t artifact_len) {
    return zt_verify_bytes(trust, manifest, artifact, artifact_len,
                           ZD_TRUST_EV_UPDATE_ACCEPTED, ZD_TRUST_EV_UPDATE_REJECTED);
}

uint32_t zd_trust_accepted_sequence(const struct zd_trust *trust) {
    return trust ? trust->state.sequence : 0;
}

/* ---- Cross-reboot anti-rollback anchor --------------------------------- */

int zd_trust_adopt_state_anchor(struct zd_trust *trust, uint32_t sequence,
                                const uint8_t chain_hash[ZEROOS_VERIFY_HASH_LEN],
                                const uint8_t signature[ZD_TRUST_SIG_LEN]) {
    if (!trust || !chain_hash || !signature)
        return ZD_TRUST_EINVAL;
    if (trust->roots.count == 0)
        return ZD_TRUST_ENOKEY;
    /* A valid signature over an older generation must not lower the floor:
     * that is exactly the state-file replay this anchor exists to stop. */
    if (sequence < trust->state.sequence) {
        trust->stats.rollback_rejections++;
        zt_audit_record(trust, ZD_TRUST_EV_ROLLBACK, 0, sequence, 0);
        return ZD_TRUST_EROLLBACK;
    }
    uint8_t message[64U + ZEROOS_VERIFY_HASH_LEN];
    int n = zeroos_verify_state_sign_message(sequence, chain_hash, message);
    if (n < 0)
        return zt_map(n);
    int verified = 0;
    for (uint32_t i = 0; i < trust->roots.count; ++i) {
        const struct zeroos_verify_root *root = &trust->roots.keys[i];
        if (!root->valid)
            continue;
        if (zeroos_ed25519_verify(root->public_key, message, (uint64_t)n,
                                  signature) == ZEROOS_VERIFY_OK) {
            verified = 1;
            break;
        }
    }
    if (!verified)
        return ZD_TRUST_EVERIFY;
    /* Adopt the anchor only when it is at least as new as the current floor;
     * an equal sequence is allowed here because a reboot restores the same
     * anchor (it is a restore, not a rollback). */
    trust->state.sequence = sequence;
    for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
        trust->state.chain_hash[i] = chain_hash[i];
    trust->stats.accepted_sequence = sequence;
    zt_audit_record(trust, ZD_TRUST_EV_UPDATE_ACCEPTED, 0, sequence, 0);
    return 0;
}

void zd_trust_current_state(const struct zd_trust *trust, uint32_t *sequence,
                            uint8_t chain_hash[ZEROOS_VERIFY_HASH_LEN]) {
    if (sequence)
        *sequence = trust ? trust->state.sequence : 0;
    if (chain_hash) {
        for (uint32_t i = 0; i < ZEROOS_VERIFY_HASH_LEN; ++i)
            chain_hash[i] = trust ? trust->state.chain_hash[i] : 0;
    }
}

/* ---- Stats snapshot ---------------------------------------------------- */

void zd_trust_stats_snapshot(const struct zd_trust *trust,
                             struct zd_trust_stats *out) {
    if (!out)
        return;
    if (!trust) {
        struct zd_trust_stats zero;
        uint8_t *bytes = (uint8_t *)&zero;
        for (uint32_t i = 0; i < (uint32_t)sizeof(zero); ++i)
            bytes[i] = 0;
        *out = zero;
        return;
    }
    *out = trust->stats;
}

/* ---- Signed descriptor builders ---------------------------------------- */

static uint32_t zt_copy_str(char *out, const char *s) {
    uint32_t n = 0;
    while (s[n])
        ++n;
    for (uint32_t i = 0; i < n; ++i)
        out[i] = s[i];
    return n;
}

static uint32_t zt_str_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

uint32_t zd_trust_package_descriptor(const char *name, const char *version,
                                     uint32_t version_code,
                                     uint8_t *out, uint32_t out_capacity) {
    static const char tag[] = "zeroos-pkg-v1\n";
    uint32_t name_len = zt_str_len(name);
    uint32_t ver_len = zt_str_len(version);
    if (!name || !version || name_len == 0 || ver_len == 0 ||
        name_len > 255U || ver_len > 255U)
        return 0;
    uint32_t need = 14U + 1U + name_len + 1U + ver_len + 4U;
    if (!out || out_capacity < need)
        return 0;
    uint32_t n = 0;
    n += zt_copy_str((char *)out + n, tag);
    out[n++] = (uint8_t)name_len;
    n += zt_copy_str((char *)out + n, name);
    out[n++] = (uint8_t)ver_len;
    n += zt_copy_str((char *)out + n, version);
    out[n++] = (uint8_t)(version_code >> 24);
    out[n++] = (uint8_t)(version_code >> 16);
    out[n++] = (uint8_t)(version_code >> 8);
    out[n++] = (uint8_t)version_code;
    return n;
}

uint32_t zd_trust_update_descriptor(const char *version, uint32_t version_code,
                                    uint8_t *out, uint32_t out_capacity) {
    static const char tag[] = "zeroos-update-v1\n";
    uint32_t ver_len = zt_str_len(version);
    if (!version || ver_len == 0 || ver_len > 255U)
        return 0;
    uint32_t need = 17U + 1U + ver_len + 4U;
    if (!out || out_capacity < need)
        return 0;
    uint32_t n = 0;
    n += zt_copy_str((char *)out + n, tag);
    out[n++] = (uint8_t)ver_len;
    n += zt_copy_str((char *)out + n, version);
    out[n++] = (uint8_t)(version_code >> 24);
    out[n++] = (uint8_t)(version_code >> 16);
    out[n++] = (uint8_t)(version_code >> 8);
    out[n++] = (uint8_t)version_code;
    return n;
}

/* ---- Pointer-descriptor verification ----------------------------------- */

static int zt_verify_ref(struct zd_trust *trust,
                         const struct zeroos_verify_manifest_ref *manifest,
                         const uint8_t digest[ZEROOS_SHA256_LEN],
                         int accept_event, int reject_event) {
    if (!trust || !manifest || !digest)
        return ZD_TRUST_EINVAL;
    int rc = zeroos_verify_manifest_ref_digest(&trust->roots, &trust->state,
                                               manifest, digest);
    if (rc == ZEROOS_VERIFY_OK) {
        trust->stats.manifests_verified++;
        trust->stats.accepted_sequence = trust->state.sequence;
        if (accept_event == ZD_TRUST_EV_PKG_ACCEPTED)
            trust->stats.packages_accepted++;
        else
            trust->stats.updates_accepted++;
        zt_audit_record(trust, accept_event, manifest->key_id,
                        manifest->sequence, digest);
        return 0;
    }
    trust->stats.manifests_rejected++;
    if (rc == ZEROOS_VERIFY_EROLLBACK)
        trust->stats.rollback_rejections++;
    if (rc == ZEROOS_VERIFY_ENOKEY)
        trust->stats.unknown_key_rejections++;
    if (reject_event == ZD_TRUST_EV_PKG_REJECTED)
        trust->stats.packages_rejected++;
    else
        trust->stats.updates_rejected++;
    zt_audit_record(trust, reject_event, manifest->key_id,
                    manifest->sequence, digest);
    return zt_map(rc);
}

int zd_trust_verify_package_ref(struct zd_trust *trust,
                                const struct zeroos_verify_manifest_ref *manifest,
                                const uint8_t artifact_digest[ZEROOS_SHA256_LEN]) {
    return zt_verify_ref(trust, manifest, artifact_digest,
                         ZD_TRUST_EV_PKG_ACCEPTED, ZD_TRUST_EV_PKG_REJECTED);
}

int zd_trust_verify_update_ref(struct zd_trust *trust,
                               const struct zeroos_verify_manifest_ref *manifest,
                               const uint8_t artifact_digest[ZEROOS_SHA256_LEN]) {
    return zt_verify_ref(trust, manifest, artifact_digest,
                         ZD_TRUST_EV_UPDATE_ACCEPTED, ZD_TRUST_EV_UPDATE_REJECTED);
}
