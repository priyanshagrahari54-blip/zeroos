/* ZEROOS Stage 6 signed package/update trust layer.
 *
 * The verification core (kernel/verify_core.h) is a per-call primitive:
 * roots, state and audit are plain value types with no global lifetime.
 * This module is the desktop-side *policy* around it:
 *
 *   - one trusted-root table provisioned at boot (add / revoke / rotate),
 *     keyed by 16-byte key ids, with a fixed maximum root count;
 *   - the persistent anti-rollback floor: every accepted manifest advances
 *     the in-memory generation and the newest accepted generation is what a
 *     presented manifest must strictly exceed;
 *   - an append-only audit hash chain recording every verify, accept,
 *     reject, rollback and quarantine decision;
 *   - a single verification entry point that packages (`zd_pkg_*`) and
 *     updates (`zd_update_*`) call before staging anything.
 *
 * Fail-closed rules:
 *   - an unprovisioned trust store rejects every manifest (ENOKEY);
 *   - a manifest must be signed by a currently trusted root and carry a
 *     sequence strictly greater than the accepted floor (EROLLBACK);
 *   - the digest in the manifest must equal the presented artifact digest;
 *   - every rejection is recorded in the audit chain and counted, and
 *     never advances the floor.
 *
 * Error codes use the syscall errno subset: -22 EINVAL, -2 ENOENT,
 * -3 EPERM (verification failed), -4 (rollback), -5 (no trusted key),
 * -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_TRUST_H
#define ZEROOS_DESKTOP_TRUST_H

#include <stdint.h>
#include "verify_core.h"

#define ZD_TRUST_EINVAL (-22)
#define ZD_TRUST_ENOENT (-2)
#define ZD_TRUST_EVERIFY (-3)
#define ZD_TRUST_EROLLBACK (-4)
#define ZD_TRUST_ENOKEY (-5)
#define ZD_TRUST_ENOSPC (-28)

#define ZD_TRUST_MAX_ROOTS ZEROOS_VERIFY_MAX_ROOTS
#define ZD_TRUST_AUDIT_MAX ZEROOS_VERIFY_MAX_AUDIT
#define ZD_TRUST_KEY_ID_LEN 16U
#define ZD_TRUST_SIG_LEN ZEROOS_ED25519_SIGNATURE_LEN

enum zd_trust_event {
    ZD_TRUST_EV_ROOT_ADDED = 1,
    ZD_TRUST_EV_ROOT_REVOKED,
    ZD_TRUST_EV_SIGNATURE_MINTED,   /* packaged in a release, recorded only */
    ZD_TRUST_EV_PKG_ACCEPTED,
    ZD_TRUST_EV_PKG_REJECTED,
    ZD_TRUST_EV_UPDATE_ACCEPTED,
    ZD_TRUST_EV_UPDATE_REJECTED,
    ZD_TRUST_EV_ROLLBACK,
    ZD_TRUST_EV_QUARANTINE,
    ZD_TRUST_EV_QUARANTINE_LIFT,
    ZD_TRUST_EV_PKG_COMMITTED,
    ZD_TRUST_EV_PKG_ABORTED
};

struct zd_trust_stats {
    uint32_t roots_added;
    uint32_t roots_revoked;
    uint32_t manifests_verified;
    uint32_t manifests_rejected;
    uint32_t rollback_rejections;
    uint32_t unknown_key_rejections;
    uint32_t audit_records;
    uint32_t audit_rejects;
    uint32_t packages_accepted;
    uint32_t packages_rejected;
    uint32_t updates_accepted;
    uint32_t updates_rejected;
    uint32_t accepted_sequence;
};

struct zd_trust {
    struct zeroos_verify_roots roots;
    struct zeroos_verify_state state;
    struct zeroos_verify_audit audit;
    struct zd_trust_stats stats;
};

/* Initialise a trust store: empty root table, genesis anti-rollback state,
 * genesis audit chain. Idempotent; cannot fail. */
void zd_trust_init(struct zd_trust *trust);

/* Trusted roots.
 *
 * zd_trust_provision_root adds a root. A zero public key, a duplicate key id
 * or an oversized id is rejected (EINVAL); a full table fails ENOSPC.
 * zd_trust_revoke_root removes a root by key id; a revoked key can no longer
 * verify manifests (their key id resolves to ENOKEY). Returns 0 on removal,
 * ENOENT when the id is not trusted.
 * zd_trust_rotate_root adds the new root and then revokes the old id, leaving
 * the table unchanged if either step fails. */
int zd_trust_provision_root(struct zd_trust *trust,
                            const uint8_t key_id[ZD_TRUST_KEY_ID_LEN],
                            const uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN]);
int zd_trust_revoke_root(struct zd_trust *trust,
                         const uint8_t key_id[ZD_TRUST_KEY_ID_LEN]);
int zd_trust_rotate_root(struct zd_trust *trust,
                         const uint8_t old_key_id[ZD_TRUST_KEY_ID_LEN],
                         const uint8_t new_key_id[ZD_TRUST_KEY_ID_LEN],
                         const uint8_t new_public_key[ZEROOS_ED25519_PUBLIC_LEN]);
int zd_trust_root_count(const struct zd_trust *trust);
int zd_trust_has_root(const struct zd_trust *trust,
                      const uint8_t key_id[ZD_TRUST_KEY_ID_LEN]);

/* Verification.
 *
 * zd_trust_verify_package authenticates a package record against the trust
 * store and the artifact digest the caller has (the package manager stores
 * its per-record digest). `manifest` must be signed by a trusted root, bind
 * the package identity and version (the manager binds name/version via the
 * descriptor payload), and carry a sequence above the accepted floor.
 *
 * zd_trust_verify_update does the same for an update payload, whose digest
 * is supplied by the caller (the update pipeline verifies the AEAD body
 * separately and hands the plaintext digest here).
 *
 * On acceptance the anti-rollback floor advances and an audit record is
 * appended; on rejection nothing advances and the rejection is audited and
 * counted with its specific error (-5 unknown key, -4 rollback, -3 digest or
 * signature mismatch). */
int zd_trust_verify_package(struct zd_trust *trust,
                            const struct zeroos_verify_manifest *manifest,
                            const uint8_t artifact_digest[ZEROOS_SHA256_LEN]);
int zd_trust_verify_update(struct zd_trust *trust,
                           const struct zeroos_verify_manifest *manifest,
                           const uint8_t artifact_digest[ZEROOS_SHA256_LEN]);

/* Convenience wrappers for callers that hold the artifact bytes rather than
 * a digest (the core hashes the body itself and compares to manifest->digest). */
int zd_trust_verify_package_bytes(struct zd_trust *trust,
                                  const struct zeroos_verify_manifest *manifest,
                                  const uint8_t *artifact, uint32_t artifact_len);
int zd_trust_verify_update_bytes(struct zd_trust *trust,
                                 const struct zeroos_verify_manifest *manifest,
                                 const uint8_t *artifact, uint32_t artifact_len);

/* Pointer-descriptor variants: the signed descriptor lives at `manifest->payload`
 * with arbitrary length up to ZEROOS_VERIFY_PAYLOAD_MAX, so package records
 * can bind name/version without a fixed inline copy. Same decision rules,
 * same audit and floor behaviour as the inline variants. */
int zd_trust_verify_package_ref(struct zd_trust *trust,
                                const struct zeroos_verify_manifest_ref *manifest,
                                const uint8_t artifact_digest[ZEROOS_SHA256_LEN]);
int zd_trust_verify_update_ref(struct zd_trust *trust,
                               const struct zeroos_verify_manifest_ref *manifest,
                               const uint8_t artifact_digest[ZEROOS_SHA256_LEN]);

/* Build the signed descriptor for a package identity:
 *   "zeroos-pkg-v1\n" || name_len(1) || name || version_len(1) || version ||
 *   BE32(version_code).
 * Returns the descriptor length (>= 12) or 0 when the inputs are malformed
 * or `out_capacity` is too small. Used by both the repository record builder
 * and tests so the signed bytes are always the same for the same identity. */
uint32_t zd_trust_package_descriptor(const char *name, const char *version,
                                     uint32_t version_code,
                                     uint8_t *out, uint32_t out_capacity);

/* Build the signed descriptor for an update target. */
uint32_t zd_trust_update_descriptor(const char *version, uint32_t version_code,
                                    uint8_t *out, uint32_t out_capacity);

/* Anti-rollback floor: the highest accepted sequence. A manifest must carry
 * a strictly greater sequence. */
uint32_t zd_trust_accepted_sequence(const struct zd_trust *trust);

/* Audit trail.
 *
 * Every trust decision appends a record whose payload digest binds the event
 * kind, the key id, the manifest sequence and the artifact digest, so the
 * chain is an audit trail of *what* was verified, not just a counter.
 * zd_trust_audit_append_event records an externally-relevant event (package
 * commit, rollback, quarantine) into the same chain.
 * zd_trust_audit_verify validates the whole chain from genesis; a tampered,
 * reordered or truncated chain returns -3 (EPERM). */
int zd_trust_audit_append_event(struct zd_trust *trust, int event,
                                const uint8_t key_id[ZD_TRUST_KEY_ID_LEN],
                                uint32_t sequence,
                                const uint8_t artifact_digest[ZEROOS_SHA256_LEN]);
int zd_trust_audit_verify(const struct zd_trust *trust);
uint32_t zd_trust_audit_count(const struct zd_trust *trust);

/* Cross-reboot anti-rollback anchor.
 *
 * The in-memory floor protects a running system; across reboots the floor is
 * restored from a signed state anchor (sequence + chain hash + Ed25519
 * signature) carried in release metadata, because the OS holds no signing
 * key. zd_trust_adopt_state_anchor accepts an anchor only when a trusted root
 * signed its canonical message AND its sequence is at least the current
 * floor (an older anchor is a downgrade and returns -4). A valid signature
 * over an older generation is therefore not enough to roll the floor back. */
int zd_trust_adopt_state_anchor(struct zd_trust *trust, uint32_t sequence,
                                const uint8_t chain_hash[ZEROOS_VERIFY_HASH_LEN],
                                const uint8_t signature[ZD_TRUST_SIG_LEN]);
void zd_trust_current_state(const struct zd_trust *trust, uint32_t *sequence,
                            uint8_t chain_hash[ZEROOS_VERIFY_HASH_LEN]);

/* Snapshot of counters for the UI and tests. */
void zd_trust_stats_snapshot(const struct zd_trust *trust,
                             struct zd_trust_stats *out);

#endif /* ZEROOS_DESKTOP_TRUST_H */
