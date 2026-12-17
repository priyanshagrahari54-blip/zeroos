/* ZEROOS Package Management Core (Stage 6 / ARCHITECTURE section 19).
 *
 * Package lifecycle (install / upgrade / remove / rollback) over a fixed
 * repository table, an installed table and a bounded offline cache. Zero
 * dynamic heap allocation: the manager is a plain value type owned by the
 * caller and fully host-testable.
 *
 * Transaction contract:
 *   stage  - verifies the repository record against the caller-supplied
 *            trusted digest, resolves dependencies and reserves the target
 *            slot without activating the package;
 *   commit - activates a staged transaction atomically. Byte accounting and
 *            statistics move only here;
 *   abort  - discards a staged transaction and releases its slot.
 * `zd_pkg_install` and `zd_pkg_upgrade` are stage+commit one-shots. Only one
 * transaction may be in flight per manager; a second stage fails EBUSY.
 *
 * Verification is fail-closed:
 *   - a NULL expected_hash is rejected (EINVAL) instead of skipping checks;
 *   - a digest mismatch quarantines the repository record and the package
 *     cannot be staged again until zd_pkg_quarantine_lift() presents the
 *     trusted digest;
 *   - repository records without a non-zero digest, with an unterminated
 *     name/version, with a zero version_code, or with a self dependency are
 *     rejected on add.
 *
 * Offline cache and rollback:
 *   - committing an upgrade pushes the previously installed (verified) record
 *     into a per-package cache of ZD_PKG_CACHE_DEPTH entries, evicting the
 *     oldest entry first, accounted in offline_cache_bytes;
 *   - zd_pkg_rollback restores the newest cached version only when the cached
 *     record is verified, its dependencies are still satisfied by the
 *     currently installed set, and no installed package requires a newer
 *     version than the cached one. The restored cache entry is consumed and a
 *     failed rollback changes nothing;
 *   - removing a package purges its cached versions.
 *
 * Error codes use the syscall errno subset: -22 EINVAL, -2 ENOENT,
 * -3 EPERM (verification failed / quarantined), -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_PACKAGE_H
#define ZEROOS_DESKTOP_PACKAGE_H

#include <stdint.h>
#include <zeroos/desktop/trust.h>

#define ZD_PKG_MAX 32
#define ZD_PKG_NAME_MAX 32
#define ZD_PKG_VER_MAX 16
#define ZD_PKG_DEPS_MAX 4
#define ZD_PKG_HASH_LEN 32
#define ZD_PKG_CACHE_DEPTH 2

enum zd_pkg_state {
    ZD_PKG_EMPTY = 0,
    ZD_PKG_AVAILABLE,
    ZD_PKG_STAGED,
    ZD_PKG_INSTALLED,
    ZD_PKG_QUARANTINED
};

struct zd_pkg_dep {
    char name[ZD_PKG_NAME_MAX];
    uint32_t min_version_code;
};

struct zd_pkg_record {
    char name[ZD_PKG_NAME_MAX];
    char version[ZD_PKG_VER_MAX];
    uint32_t version_code;
    uint32_t installed_bytes;
    uint32_t file_count;
    struct zd_pkg_dep deps[ZD_PKG_DEPS_MAX];
    uint32_t dep_count;
    uint8_t hash[ZD_PKG_HASH_LEN];
    int state;               /* enum zd_pkg_state */
    uint8_t verified;
    uint8_t quarantined;
};

struct zd_pkg_cache_entry {
    struct zd_pkg_record record;
    uint32_t generation;
    uint8_t occupied;
};

enum zd_pkg_tx_kind {
    ZD_PKG_TX_NONE = 0,
    ZD_PKG_TX_INSTALL,
    ZD_PKG_TX_UPGRADE
};

struct zd_pkg_transaction {
    int kind;                 /* enum zd_pkg_tx_kind */
    uint32_t id;              /* non-zero generation token handed to the caller */
    uint32_t next_id;
    uint32_t slot;            /* target index in installed[] */
    struct zd_pkg_record candidate;
};

struct zd_pkg_manager {
    struct zd_pkg_record repo[ZD_PKG_MAX];
    struct zd_pkg_record installed[ZD_PKG_MAX];
    struct zd_pkg_cache_entry cache[ZD_PKG_MAX * ZD_PKG_CACHE_DEPTH];
    struct zd_pkg_transaction tx;
    /* When bound, every install/upgrade must carry a manifest signature that
     * verifies against this trust store (trusted root, anti-rollback
     * sequence, artifact digest). The digest-only entry points then fail
     * closed instead of bypassing signature verification. */
    struct zd_trust *trust;   /* mutated: floor and audit advance */
    uint32_t total_installed_bytes;
    uint32_t offline_cache_bytes;
    uint32_t cache_generation;
    struct {
        uint32_t installed;
        uint32_t uninstalled;
        uint32_t upgraded;
        uint32_t rollbacks;
        uint32_t rollback_failures;
        uint32_t verification_failures;
        uint32_t dep_failures;
        uint32_t quarantined_count;
        uint32_t quarantine_blocks;
        uint32_t quarantine_lifts;
        uint32_t tx_committed;
        uint32_t tx_aborted;
    } stats;
};

void zd_pkg_init(struct zd_pkg_manager *pm);

/* Repository registration. Replaces an existing record for the same name
 * (which is also how a quarantined record is refreshed from a trusted
 * source). Rejects malformed records with EINVAL and refuses to mutate the
 * record a live transaction is targeting. */
int zd_pkg_repo_add(struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg);

/* Dependency verification against the currently installed set; 0 when every
 * dependency is installed at or above min_version_code. */
int zd_pkg_resolve_deps(const struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg);

/* Bind a trust store for signed package enforcement. After this call the
 * digest-only entry points refuse to stage anything (EVERIFY) and only the
 * *_signed entry points can install or upgrade. Passing NULL unbinds and
 * returns the manager to digest-only verification. */
int zd_pkg_bind_trust(struct zd_pkg_manager *pm, struct zd_trust *trust);

/* Signed install primitives. The manifest must be signed by a trusted root
 * in the bound trust store, carry a sequence above the accepted floor and
 * bind the record's identity descriptor and the artifact digest. `tx_id` is
 * non-zero on success. */
int zd_pkg_stage_signed(struct zd_pkg_manager *pm, const char *name,
                        const struct zeroos_verify_manifest_ref *manifest,
                        uint32_t *tx_id);
int zd_pkg_install_signed(struct zd_pkg_manager *pm, const char *name,
                          const struct zeroos_verify_manifest_ref *manifest);
int zd_pkg_upgrade_signed(struct zd_pkg_manager *pm, const char *name,
                          const struct zeroos_verify_manifest_ref *manifest);

/* Transactional install primitives. stage verifies + resolves deps + reserves
 * the target slot; commit activates; abort discards. tx_id is non-zero. */
int zd_pkg_stage(struct zd_pkg_manager *pm, const char *name,
                 const uint8_t *expected_hash, uint32_t *tx_id);
int zd_pkg_commit(struct zd_pkg_manager *pm, uint32_t tx_id);
int zd_pkg_abort(struct zd_pkg_manager *pm, uint32_t tx_id);
int zd_pkg_tx_active(const struct zd_pkg_manager *pm, uint32_t *tx_id);

/* Transactional install: stage -> commit in one call. expected_hash is the
 * trusted digest and is mandatory. On mismatch the repository record is
 * quarantined and the call fails closed (-3). */
int zd_pkg_install(struct zd_pkg_manager *pm, const char *name, const uint8_t *expected_hash);

/* Upgrade: validates new version > old version, stages, then commits. The
 * replaced version is retained in the offline cache for rollback. */
int zd_pkg_upgrade(struct zd_pkg_manager *pm, const char *name, const uint8_t *expected_hash);

/* Removal: refuses if another installed package depends on it (-16), checks a
 * live transaction does not target the package, and purges cached versions. */
int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name);

/* Rollback: restores the newest verified cached version when dependencies
 * still permit it; returns -2 when nothing is cached, -16 when an installed
 * dependent requires a newer version. A failure changes nothing. */
int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name);

/* Lifts quarantine only when the caller presents the trusted digest matching
 * the repository record. Returns 0 when the record is trusted (including an
 * already-trusted record), -2 when unknown, -3 when the digest is wrong. */
int zd_pkg_quarantine_lift(struct zd_pkg_manager *pm, const char *name,
                           const uint8_t *trusted_hash);

/* Lookup */
const struct zd_pkg_record *zd_pkg_find_installed(const struct zd_pkg_manager *pm, const char *name);
const struct zd_pkg_record *zd_pkg_find_repo(const struct zd_pkg_manager *pm, const char *name);

#endif /* ZEROOS_DESKTOP_PACKAGE_H */
