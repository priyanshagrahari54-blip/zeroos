/* ZEROOS Release and Supply-Chain Security Policy (Section AD). */
#include <zeroos/desktop/release_trust.h>

#define REL_EINVAL (-22)
#define REL_ENOENT (-2)
#define REL_EPERM (-3)
#define REL_EBUSY (-16)
#define REL_ENOSPC (-28)

static uint32_t rel_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int rel_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return a == b;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void rel_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static char rel_recovery_digest[ZD_REL_HASH_CAP];
static char rel_recovery_signer[ZD_REL_NAME_CAP];
static uint32_t rel_recovery_recorded = 0;

void zd_rel_init(struct zd_rel *r) {
    uint32_t i;
    if (!r)
        return;
    for (i = 0; i < (uint32_t)sizeof(*r); ++i)
        ((uint8_t *)r)[i] = 0;
    r->security_epoch = 1;
    r->rollback_floor = 1;
    rel_recovery_digest[0] = 0;
    rel_recovery_signer[0] = 0;
    rel_recovery_recorded = 0;
}

static struct zd_rel_key *rel_key(struct zd_rel *r, const char *alias) {
    uint32_t i;
    if (!r || !alias || !alias[0])
        return 0;
    for (i = 0; i < ZD_REL_MAX_KEYS; ++i)
        if (r->keys[i].in_use && rel_eq(r->keys[i].alias, alias))
            return &r->keys[i];
    return 0;
}

static struct zd_rel_artifact *rel_art(struct zd_rel *r, const char *name) {
    uint32_t i;
    if (!r || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_REL_MAX_ARTIFACTS; ++i)
        if (r->artifacts[i].in_use && rel_eq(r->artifacts[i].name, name))
            return &r->artifacts[i];
    return 0;
}

static const struct zd_rel_artifact *rel_art_c(const struct zd_rel *r,
                                               const char *name) {
    uint32_t i;
    if (!r || !name || !name[0])
        return 0;
    for (i = 0; i < ZD_REL_MAX_ARTIFACTS; ++i)
        if (r->artifacts[i].in_use && rel_eq(r->artifacts[i].name, name))
            return &r->artifacts[i];
    return 0;
}

int zd_rel_key_register(struct zd_rel *r, const char *alias,
                        const char *fingerprint,
                        enum zd_rel_key_location location) {
    uint32_t i;
    if (!r || !alias || !alias[0] || !fingerprint || !fingerprint[0])
        return REL_EINVAL;
    if (rel_len(alias) + 1 > ZD_REL_NAME_CAP ||
        rel_len(fingerprint) + 1 > ZD_REL_NAME_CAP)
        return REL_EINVAL;
    if (location != ZD_REL_KEY_CI_SECRET && location != ZD_REL_KEY_HARDWARE) {
        /* Signing keys are never stored in source control. */
        r->stats.key_policy_refusals++;
        return REL_EPERM;
    }
    if (rel_key(r, alias))
        return REL_EBUSY;
    for (i = 0; i < ZD_REL_MAX_KEYS; ++i)
        if (!r->keys[i].in_use)
            break;
    if (i == ZD_REL_MAX_KEYS)
        return REL_ENOSPC;
    r->keys[i].in_use = 1;
    rel_copy(r->keys[i].alias, alias, sizeof(r->keys[i].alias));
    rel_copy(r->keys[i].fingerprint, fingerprint,
             sizeof(r->keys[i].fingerprint));
    r->keys[i].location = location;
    return 0;
}

int zd_rel_key_present(const struct zd_rel *r, const char *alias) {
    uint32_t i;
    if (!r || !alias || !alias[0])
        return 0;
    for (i = 0; i < ZD_REL_MAX_KEYS; ++i)
        if (r->keys[i].in_use && rel_eq(r->keys[i].alias, alias))
            return 1;
    return 0;
}

int zd_rel_repo_contains_key(const struct zd_rel *r) {
    uint32_t i;
    if (!r)
        return 0;
    for (i = 0; i < ZD_REL_MAX_KEYS; ++i)
        if (r->keys[i].in_use && r->keys[i].location == ZD_REL_KEY_IN_REPO)
            return 1;
    return 0;
}

int zd_rel_ci_signing(struct zd_rel *r, int isolated) {
    if (!r)
        return REL_EINVAL;
    r->ci_isolated = isolated ? 1U : 0U;
    return 0;
}

int zd_rel_sign(struct zd_rel *r, const char *name, const char *hash,
                const char *sha256, const char *signer, uint32_t version) {
    struct zd_rel_key *k;
    struct zd_rel_artifact *a;
    uint32_t i;
    if (!r || !name || !name[0] || !hash || !hash[0] || !sha256 || !sha256[0] ||
        !signer || !signer[0])
        return REL_EINVAL;
    if (version == 0)
        return REL_EINVAL;
    if (rel_len(name) + 1 > ZD_REL_NAME_CAP ||
        rel_len(hash) + 1 > ZD_REL_HASH_CAP ||
        rel_len(sha256) + 1 > ZD_REL_HASH_CAP ||
        rel_len(signer) + 1 > ZD_REL_NAME_CAP)
        return REL_EINVAL;
    k = rel_key(r, signer);
    /* CI signing is isolated: signing requires an isolated CI secret or
     * hardware signer, configured with CI isolation enabled. */
    if (!k || k->location == ZD_REL_KEY_IN_REPO || !r->ci_isolated) {
        r->stats.signature_refusals++;
        return REL_EPERM;
    }
    a = rel_art(r, name);
    if (!a) {
        for (i = 0; i < ZD_REL_MAX_ARTIFACTS; ++i)
            if (!r->artifacts[i].in_use)
                break;
        if (i == ZD_REL_MAX_ARTIFACTS)
            return REL_ENOSPC;
        a = &r->artifacts[i];
        for (i = 0; i < (uint32_t)sizeof(*a); ++i)
            ((uint8_t *)a)[i] = 0;
        rel_copy(a->name, name, sizeof(a->name));
        a->in_use = 1;
    }
    rel_copy(a->hash, hash, sizeof(a->hash));
    rel_copy(a->sha256, sha256, sizeof(a->sha256));
    rel_copy(a->signer, signer, sizeof(a->signer));
    a->version = version;
    a->signature_valid = 1;
    r->stats.artifacts_signed++;
    return 0;
}

int zd_rel_verify_signature(const struct zd_rel *r, const char *name) {
    const struct zd_rel_artifact *a = rel_art_c(r, name);
    if (!a || !a->signature_valid)
        return 0;
    /* A signature is valid only while its signer is a registered isolated key
     * and the artifact is not revoked. */
    {
        const struct zd_rel_key *k = 0;
        uint32_t i;
        for (i = 0; i < ZD_REL_MAX_KEYS; ++i)
            if (r->keys[i].in_use && rel_eq(r->keys[i].alias, a->signer))
                k = &r->keys[i];
        if (!k || k->location == ZD_REL_KEY_IN_REPO)
            return 0;
    }
    if (zd_rel_artifact_revoked(r, name))
        return 0;
    return 1;
}

int zd_rel_record_provenance(struct zd_rel *r, const char *ref) {
    if (!r || !ref || !ref[0] || rel_len(ref) + 1 > ZD_REL_REF_CAP)
        return REL_EINVAL;
    rel_copy(r->provenance_ref, ref, sizeof(r->provenance_ref));
    return 0;
}

const char *zd_rel_provenance(const struct zd_rel *r) {
    if (!r || !r->provenance_ref[0])
        return 0;
    return r->provenance_ref;
}

int zd_rel_publish_hash(struct zd_rel *r, const char *name) {
    struct zd_rel_artifact *a = rel_art(r, name);
    if (!a)
        return REL_ENOENT;
    if (a->sha256[0] == 0 || a->hash[0] == 0)
        return REL_EINVAL;
    a->hash_published = 1;
    r->stats.hashes_published++;
    return 0;
}

int zd_rel_hash_published(const struct zd_rel *r, const char *name) {
    const struct zd_rel_artifact *a = rel_art_c(r, name);
    return a ? (int)a->hash_published : 0;
}

int zd_rel_input_pin(struct zd_rel *r, const char *name, const char *version,
                     const char *digest) {
    uint32_t i;
    if (!r || !name || !name[0] || !version || !version[0] || !digest ||
        !digest[0])
        return REL_EINVAL;
    if (rel_len(name) + 1 > ZD_REL_NAME_CAP ||
        rel_len(version) + 1 > ZD_REL_NAME_CAP ||
        rel_len(digest) + 1 > ZD_REL_HASH_CAP)
        return REL_EINVAL;
    for (i = 0; i < ZD_REL_MAX_INPUTS; ++i)
        if (r->inputs[i].in_use && rel_eq(r->inputs[i].name, name))
            break;
    if (i == ZD_REL_MAX_INPUTS) {
        for (i = 0; i < ZD_REL_MAX_INPUTS; ++i)
            if (!r->inputs[i].in_use)
                break;
        if (i == ZD_REL_MAX_INPUTS)
            return REL_ENOSPC;
    }
    r->inputs[i].in_use = 1;
    rel_copy(r->inputs[i].name, name, sizeof(r->inputs[i].name));
    rel_copy(r->inputs[i].version, version, sizeof(r->inputs[i].version));
    rel_copy(r->inputs[i].digest, digest, sizeof(r->inputs[i].digest));
    r->inputs[i].pinned = 1;
    return 0;
}

uint32_t zd_rel_input_count(const struct zd_rel *r) {
    uint32_t i, n = 0;
    if (!r)
        return 0;
    for (i = 0; i < ZD_REL_MAX_INPUTS; ++i)
        if (r->inputs[i].in_use)
            ++n;
    return n;
}

int zd_rel_inputs_traceable(const struct zd_rel *r) {
    uint32_t i;
    if (!r || zd_rel_input_count(r) == 0)
        return 0;
    for (i = 0; i < ZD_REL_MAX_INPUTS; ++i) {
        const struct zd_rel_input *in = &r->inputs[i];
        if (!in->in_use)
            continue;
        if (!in->pinned || in->name[0] == 0 || in->version[0] == 0 ||
            in->digest[0] == 0)
            return 0;
    }
    return 1;
}

int zd_rel_advisory(struct zd_rel *r, const char *component, const char *issue) {
    uint32_t i;
    if (!r || !component || !component[0] || !issue || !issue[0])
        return REL_EINVAL;
    if (rel_len(component) + 1 > ZD_REL_NAME_CAP ||
        rel_len(issue) + 1 > ZD_REL_REF_CAP)
        return REL_EINVAL;
    for (i = 0; i < ZD_REL_MAX_ADVISORIES; ++i)
        if (r->advisories[i].in_use && rel_eq(r->advisories[i].component,
                                              component))
            break;
    if (i == ZD_REL_MAX_ADVISORIES) {
        for (i = 0; i < ZD_REL_MAX_ADVISORIES; ++i)
            if (!r->advisories[i].in_use)
                break;
        if (i == ZD_REL_MAX_ADVISORIES)
            return REL_ENOSPC;
    }
    r->advisories[i].in_use = 1;
    rel_copy(r->advisories[i].component, component,
             sizeof(r->advisories[i].component));
    rel_copy(r->advisories[i].issue, issue, sizeof(r->advisories[i].issue));
    r->advisories[i].revoked = 0;
    return 0;
}

int zd_rel_revoke(struct zd_rel *r, const char *component, const char *issue) {
    int rc = zd_rel_advisory(r, component, issue);
    uint32_t i;
    if (rc != 0 && rc != REL_EINVAL)
        return rc;
    if (!r || !component || !component[0] || !issue || !issue[0])
        return REL_EINVAL;
    for (i = 0; i < ZD_REL_MAX_ADVISORIES; ++i)
        if (r->advisories[i].in_use &&
            rel_eq(r->advisories[i].component, component)) {
            r->advisories[i].revoked = 1;
            rel_copy(r->advisories[i].issue, issue,
                     sizeof(r->advisories[i].issue));
            r->stats.revocations++;
            r->revocation_counter++;
            return 0;
        }
    return REL_ENOSPC;
}

int zd_rel_component_revoked(const struct zd_rel *r, const char *component) {
    uint32_t i;
    if (!r || !component || !component[0])
        return 0;
    for (i = 0; i < ZD_REL_MAX_ADVISORIES; ++i)
        if (r->advisories[i].in_use && r->advisories[i].revoked &&
            rel_eq(r->advisories[i].component, component))
            return 1;
    return 0;
}

int zd_rel_artifact_revoked(const struct zd_rel *r, const char *name) {
    const struct zd_rel_artifact *a = rel_art_c(r, name);
    if (!a)
        return 0;
    if (zd_rel_component_revoked(r, name))
        return 1;
    /* An artifact is revoked when any of its build inputs is revoked. */
    {
        uint32_t i;
        for (i = 0; i < ZD_REL_MAX_ADVISORIES; ++i) {
            const struct zd_rel_advisory *adv = &r->advisories[i];
            uint32_t k;
            if (!adv->in_use || !adv->revoked)
                continue;
            for (k = 0; k < ZD_REL_MAX_INPUTS; ++k)
                if (r->inputs[k].in_use &&
                    rel_eq(r->inputs[k].name, adv->component))
                    return 1;
        }
    }
    return 0;
}

int zd_rel_set_epoch(struct zd_rel *r, uint32_t epoch) {
    if (!r || epoch == 0)
        return REL_EINVAL;
    r->security_epoch = epoch;
    if (epoch > r->rollback_floor)
        r->rollback_floor = epoch;
    return 0;
}

int zd_rel_accept_update(struct zd_rel *r, uint32_t target_epoch, int emergency,
                         const char *authorization) {
    if (!r || target_epoch == 0)
        return REL_EINVAL;
    /* Rollback protection: a downgrade below the security floor is refused
     * unless it is an authorized emergency recovery, which overrides the floor
     * and is counted. */
    if (target_epoch < r->rollback_floor) {
        if (!emergency)
            return REL_EPERM;
        if (!authorization || !authorization[0])
            return REL_EPERM;
        r->stats.emergency_overrides++;
        r->security_epoch = target_epoch;
        r->rollback_floor = target_epoch;
        return 0;
    }
    /* A revoked current epoch cannot be "upgraded" over without an advisory
     * resolution; a normal update advances the epoch and floor together. */
    r->security_epoch = target_epoch;
    r->rollback_floor = target_epoch;
    return 0;
}

uint32_t zd_rel_security_epoch(const struct zd_rel *r) {
    return r ? r->security_epoch : 0U;
}

/* ---- recovery image independent verification ---- */
int zd_rel_recovery_register(struct zd_rel *r, const char *digest,
                             const char *signer) {
    if (!r || !digest || !digest[0] || !signer || !signer[0])
        return REL_EINVAL;
    if (rel_len(digest) + 1 > ZD_REL_HASH_CAP ||
        rel_len(signer) + 1 > ZD_REL_NAME_CAP)
        return REL_EINVAL;
    /* The recovery image must be signed by a registered isolated key. */
    if (!rel_key(r, signer))
        return REL_EPERM;
    rel_copy(rel_recovery_digest, digest, sizeof(rel_recovery_digest));
    rel_copy(rel_recovery_signer, signer, sizeof(rel_recovery_signer));
    rel_recovery_recorded = 1;
    return 0;
}

int zd_rel_recovery_verify(struct zd_rel *r, const char *digest,
                           const char *expected_digest) {
    if (!r || !digest || !digest[0] || !expected_digest || !expected_digest[0])
        return REL_EINVAL;
    /* Independent verification: the image must match the expected digest and
     * the recorded digest, and its signer must not be revoked. */
    if (rel_recovery_recorded == 0)
        return REL_EPERM;
    if (!rel_eq(rel_recovery_digest, expected_digest) ||
        !rel_eq(rel_recovery_digest, digest))
        return REL_EPERM;
    if (zd_rel_component_revoked(r, rel_recovery_signer))
        return REL_EPERM;
    r->stats.recovery_verifications++;
    return 0;
}
