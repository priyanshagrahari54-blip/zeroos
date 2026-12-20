/* ZEROOS Release and Supply-Chain Security Policy (Section AD).
 *
 * Closes the RELEASE / SUPPLY-CHAIN SECURITY gap: signed release artifacts,
 * signing keys never stored in source control, isolated CI signing, recorded
 * release provenance, published artifact hashes, traceable build inputs,
 * compromised-dependency response, an emergency update/revocation path,
 * rollback protection that does not block emergency recovery, and recovery
 * images that are independently verified. Freestanding, fixed capacity, no
 * heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_RELEASE_TRUST_H
#define ZEROOS_DESKTOP_RELEASE_TRUST_H

#include <stdint.h>

#define ZD_REL_MAX_ARTIFACTS 8
#define ZD_REL_MAX_KEYS 8
#define ZD_REL_MAX_INPUTS 12
#define ZD_REL_MAX_ADVISORIES 8
#define ZD_REL_NAME_CAP 48
#define ZD_REL_HASH_CAP 64
#define ZD_REL_REF_CAP 48
#define ZD_REL_TEXT_CAP 64

enum zd_rel_key_location {
    ZD_REL_KEY_IN_REPO = 0,   /* forbidden by policy */
    ZD_REL_KEY_CI_SECRET = 1, /* isolated CI secret store */
    ZD_REL_KEY_HARDWARE = 2   /* hardware-backed signer */
};

struct zd_rel_key {
    char alias[ZD_REL_NAME_CAP];
    char fingerprint[ZD_REL_NAME_CAP];
    enum zd_rel_key_location location;
    uint8_t in_use;
};

struct zd_rel_artifact {
    char name[ZD_REL_NAME_CAP];
    char hash[ZD_REL_HASH_CAP];
    char sha256[ZD_REL_HASH_CAP];
    char signer[ZD_REL_NAME_CAP];
    uint32_t version;
    uint8_t signature_valid;
    uint8_t hash_published;
    uint8_t in_use;
};

struct zd_rel_input {
    char name[ZD_REL_NAME_CAP];
    char version[ZD_REL_NAME_CAP];
    char digest[ZD_REL_HASH_CAP];
    uint8_t pinned;
    uint8_t in_use;
};

struct zd_rel_advisory {
    char component[ZD_REL_NAME_CAP];
    char issue[ZD_REL_REF_CAP];
    uint8_t revoked;
    uint8_t in_use;
};

struct zd_rel {
    struct zd_rel_key keys[ZD_REL_MAX_KEYS];
    struct zd_rel_artifact artifacts[ZD_REL_MAX_ARTIFACTS];
    struct zd_rel_input inputs[ZD_REL_MAX_INPUTS];
    struct zd_rel_advisory advisories[ZD_REL_MAX_ADVISORIES];
    char provenance_ref[ZD_REL_REF_CAP];
    uint32_t ci_isolated;
    uint32_t revocation_counter;
    uint32_t security_epoch;
    uint32_t rollback_floor;
    struct {
        uint32_t artifacts_signed;
        uint32_t signature_refusals;
        uint32_t key_policy_refusals;
        uint32_t hashes_published;
        uint32_t revocations;
        uint32_t emergency_overrides;
        uint32_t recovery_verifications;
    } stats;
};

void zd_rel_init(struct zd_rel *r);

/* ---- signing keys ---- */
/* Keys are never stored in source control: a key declared IN_REPO is refused
 * and counted as a policy refusal. */
int zd_rel_key_register(struct zd_rel *r, const char *alias,
                        const char *fingerprint,
                        enum zd_rel_key_location location);
int zd_rel_key_present(const struct zd_rel *r, const char *alias);
int zd_rel_repo_contains_key(const struct zd_rel *r);

/* ---- isolated CI signing ---- */
int zd_rel_ci_signing(struct zd_rel *r, int isolated);
/* Signs an artifact through a registered isolated key. Signing without a
 * secret/hardware key, or outside isolated CI, is refused -3. */
int zd_rel_sign(struct zd_rel *r, const char *name, const char *hash,
                const char *sha256, const char *signer, uint32_t version);
int zd_rel_verify_signature(const struct zd_rel *r, const char *name);

/* ---- provenance, hashes, build inputs ---- */
int zd_rel_record_provenance(struct zd_rel *r, const char *ref);
const char *zd_rel_provenance(const struct zd_rel *r);
int zd_rel_publish_hash(struct zd_rel *r, const char *name);
int zd_rel_hash_published(const struct zd_rel *r, const char *name);
int zd_rel_input_pin(struct zd_rel *r, const char *name, const char *version,
                     const char *digest);
uint32_t zd_rel_input_count(const struct zd_rel *r);
int zd_rel_inputs_traceable(const struct zd_rel *r);

/* ---- compromised dependency response and revocation ---- */
int zd_rel_advisory(struct zd_rel *r, const char *component, const char *issue);
int zd_rel_revoke(struct zd_rel *r, const char *component, const char *issue);
int zd_rel_component_revoked(const struct zd_rel *r, const char *component);
int zd_rel_artifact_revoked(const struct zd_rel *r, const char *name);

/* ---- emergency update / revocation and rollback protection ---- */
/* Rollback protection refuses downgrades below the security floor, but never
 * blocks an emergency recovery: the emergency path overrides the floor with
 * an explicit authorization and is counted. */
int zd_rel_set_epoch(struct zd_rel *r, uint32_t epoch);
int zd_rel_accept_update(struct zd_rel *r, uint32_t target_epoch,
                         int emergency, const char *authorization);
uint32_t zd_rel_security_epoch(const struct zd_rel *r);

/* ---- recovery image independent verification ---- */
/* A recovery image is verified independently of the running system: the
 * recorded digest must match the expected digest and the image must be
 * signed by a key that is not the revoked one. */
int zd_rel_recovery_register(struct zd_rel *r, const char *digest,
                             const char *signer);
int zd_rel_recovery_verify(struct zd_rel *r, const char *digest,
                           const char *expected_digest);

#endif /* ZEROOS_DESKTOP_RELEASE_TRUST_H */
