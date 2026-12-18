/* ZEROOS Package Management Core (Stage 6 / ARCHITECTURE section 19).
 *
 * Implements package lifecycle, dependency resolution, signature/digest
 * verification, transactional staging, rollback on install failure,
 * quarantine of unverified packages, offline cache, and resource accounting.
 * Zero dynamic heap allocation, fully host-testable.
 */
#ifndef ZEROOS_DESKTOP_PACKAGE_H
#define ZEROOS_DESKTOP_PACKAGE_H

#include <stdint.h>

#define ZD_PKG_MAX 32
#define ZD_PKG_NAME_MAX 32
#define ZD_PKG_VER_MAX 16
#define ZD_PKG_DEPS_MAX 4
#define ZD_PKG_HASH_LEN 32
#define ZD_PKG_SIGNATURE_LEN 64
#define ZD_PKG_TRUST_KEYS_MAX 4
#define ZD_PKG_MANIFEST_MAX 320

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
    uint8_t signature[ZD_PKG_SIGNATURE_LEN]; /* Ed25519 over canonical manifest */
    int state;               /* enum zd_pkg_state */
    uint8_t verified;
    uint8_t quarantined;
};

struct zd_pkg_manager {
    struct zd_pkg_record repo[ZD_PKG_MAX];
    struct zd_pkg_record installed[ZD_PKG_MAX];
    struct zd_pkg_record rollback[ZD_PKG_MAX];
    uint8_t rollback_valid[ZD_PKG_MAX];
    uint8_t trust_keys[ZD_PKG_TRUST_KEYS_MAX][32];
    uint32_t trust_key_count;
    uint32_t total_installed_bytes;
    uint32_t offline_cache_bytes;
    struct {
        uint32_t installed;
        uint32_t uninstalled;
        uint32_t upgraded;
        uint32_t rollbacks;
        uint32_t verification_failures;
        uint32_t dep_failures;
        uint32_t quarantined_count;
    } stats;
};

void zd_pkg_init(struct zd_pkg_manager *pm);

/* Trust and signed-manifest boundary. Trust keys are provisioned by the
 * privileged boot/update policy; this host-testable manager does not itself
 * protect that provisioning source. Duplicate keys are idempotent. */
int zd_pkg_trust_add_key(struct zd_pkg_manager *pm, const uint8_t public_key[32]);

/* Canonical byte encoding signed by repository keys. The format is
 * domain-separated, length-prefixed and little-endian; it binds name,
 * version, version_code, size, file count, dependencies and payload hash,
 * but excludes the signature and mutable lifecycle flags. */
int zd_pkg_manifest_encode(const struct zd_pkg_record *pkg, uint8_t *out,
                           uint32_t out_cap, uint32_t *out_len);

/* Repository registration. Records are copied as AVAILABLE and are not
 * trusted until their manifest signature and caller-computed payload hash
 * both verify at install/upgrade time. */
int zd_pkg_repo_add(struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg);

/* Dependency verification & resolution (checks installed + candidate) */
int zd_pkg_resolve_deps(const struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg);

/* Transactional install: requires a configured trusted key, a valid Ed25519
 * signature over the canonical manifest, and a non-NULL caller-computed
 * payload digest matching the signed hash. Any trust/hash failure quarantines
 * the candidate and returns -3; missing dependencies return -2. The current
 * record model does not own payload bytes, so the caller remains responsible
 * for hashing the exact staged bytes before calling this API. */
int zd_pkg_install(struct zd_pkg_manager *pm, const char *name, const uint8_t *expected_hash);

/* Upgrade: validates new version > old version and replaces atomically */
int zd_pkg_upgrade(struct zd_pkg_manager *pm, const char *name, const uint8_t *expected_hash);

/* Removal: refuses if another installed package depends on it */
int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name);

/* Rollback: atomically restores the previous installed version retained in
 * the bounded offline-cache slot. Missing cache entry returns -2. */
int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name);

/* Lookup */
const struct zd_pkg_record *zd_pkg_find_installed(const struct zd_pkg_manager *pm, const char *name);
const struct zd_pkg_record *zd_pkg_find_repo(const struct zd_pkg_manager *pm, const char *name);

#endif /* ZEROOS_DESKTOP_PACKAGE_H */
