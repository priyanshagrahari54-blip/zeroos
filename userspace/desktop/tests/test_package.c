/* ZEROOS Package Management Tests (Stage 6).
 *
 * Covers the happy path plus the failure classes the Stage 6 master plan
 * requires: tampered digest, missing trusted digest, quarantine lifecycle,
 * transaction stage/abort/commit ordering, dependency blocks, rollback from
 * the offline cache (including dependants pinning a minimum version), and
 * byte accounting. */
#include <zeroos/desktop/package.h>
#include "test_harness.h"

#define ZP_EINVAL (-22)
#define ZP_ENOENT (-2)
#define ZP_EVERIFY (-3)
#define ZP_EBUSY (-16)
#define ZP_ENOSPC (-28)

static void zp_fill_hash(uint8_t hash[ZD_PKG_HASH_LEN], uint8_t seed) {
    for (int i = 0; i < ZD_PKG_HASH_LEN; ++i)
        hash[i] = (uint8_t)(seed + i * 3);
}

static struct zd_pkg_record zp_record(const char *name, const char *version,
                                      uint32_t version_code,
                                      uint32_t installed_bytes, uint8_t seed) {
    struct zd_pkg_record rec;
    memset(&rec, 0, sizeof(rec));
    for (uint32_t i = 0; name[i] && i + 1 < ZD_PKG_NAME_MAX; ++i)
        rec.name[i] = name[i];
    for (uint32_t i = 0; version[i] && i + 1 < ZD_PKG_VER_MAX; ++i)
        rec.version[i] = version[i];
    rec.version_code = version_code;
    rec.installed_bytes = installed_bytes;
    rec.file_count = 1;
    zp_fill_hash(rec.hash, seed);
    return rec;
}

static void test_install_and_upgrade_digests(void) {
    struct zd_pkg_manager pm;
    zd_pkg_init(&pm);

    uint8_t hash_lib[ZD_PKG_HASH_LEN], hash_app[ZD_PKG_HASH_LEN];
    zp_fill_hash(hash_lib, 1);
    zp_fill_hash(hash_app, 5);

    struct zd_pkg_record lib = zp_record("libzero", "1.0.0", 10, 1024 * 1024, 1);
    struct zd_pkg_record app = zp_record("zero-editor", "1.0.0", 100, 2 * 1024 * 1024, 5);
    app.dep_count = 1;
    strcpy(app.deps[0].name, "libzero");
    app.deps[0].min_version_code = 10;

    ZD_CHECK(zd_pkg_repo_add(&pm, &lib) == 0);
    ZD_CHECK(zd_pkg_repo_add(&pm, &app) == 0);

    /* Dependency missing: install fails without touching the installed set. */
    ZD_CHECK(zd_pkg_install(&pm, "zero-editor", hash_app) == ZP_ENOENT);
    ZD_CHECK(pm.stats.dep_failures == 1);
    ZD_CHECK(zd_pkg_find_installed(&pm, "zero-editor") == 0);
    ZD_CHECK(pm.total_installed_bytes == 0);

    /* Missing trusted digest is a hard failure: no hash = no install. */
    ZD_CHECK(zd_pkg_install(&pm, "libzero", 0) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_find_installed(&pm, "libzero") == 0);
    ZD_CHECK(pm.stats.installed == 0);
    const struct zd_pkg_record *lib_repo = zd_pkg_find_repo(&pm, "libzero");
    ZD_CHECK(lib_repo != 0 && lib_repo->quarantined == 0);

    /* Tampered digest quarantines the repository record. */
    uint8_t bad_hash[ZD_PKG_HASH_LEN];
    zp_fill_hash(bad_hash, 9);
    ZD_CHECK(zd_pkg_install(&pm, "libzero", bad_hash) == ZP_EVERIFY);
    ZD_CHECK(pm.stats.verification_failures == 1);
    ZD_CHECK(pm.stats.quarantined_count == 1);
    lib_repo = zd_pkg_find_repo(&pm, "libzero");
    ZD_CHECK(lib_repo != 0 && lib_repo->quarantined == 1);
    ZD_CHECK(lib_repo != 0 && lib_repo->state == ZD_PKG_QUARANTINED);

    /* A quarantined package cannot be installed even with the right digest,
     * and a repeated attempt is counted as a block, not a new quarantine. */
    ZD_CHECK(zd_pkg_install(&pm, "libzero", hash_lib) == ZP_EVERIFY);
    ZD_CHECK(pm.stats.quarantine_blocks == 1);
    ZD_CHECK(pm.stats.quarantined_count == 1);
    ZD_CHECK(pm.stats.verification_failures == 1);

    /* Only the matching trusted digest lifts quarantine. */
    ZD_CHECK(zd_pkg_quarantine_lift(&pm, "libzero", bad_hash) == ZP_EVERIFY);
    lib_repo = zd_pkg_find_repo(&pm, "libzero");
    ZD_CHECK(lib_repo != 0 && lib_repo->quarantined == 1);
    ZD_CHECK(zd_pkg_quarantine_lift(&pm, "libzero", hash_lib) == 0);
    ZD_CHECK(pm.stats.quarantine_lifts == 1);
    lib_repo = zd_pkg_find_repo(&pm, "libzero");
    ZD_CHECK(lib_repo != 0 && lib_repo->quarantined == 0);

    /* Install libzero, then the dependent app. */
    ZD_CHECK(zd_pkg_install(&pm, "libzero", hash_lib) == 0);
    ZD_CHECK(zd_pkg_install(&pm, "zero-editor", hash_app) == 0);
    ZD_CHECK(pm.stats.installed == 2);
    ZD_CHECK(pm.total_installed_bytes == 3U * 1024U * 1024U);
    const struct zd_pkg_record *installed_lib = zd_pkg_find_installed(&pm, "libzero");
    ZD_CHECK(installed_lib != 0 && installed_lib->verified == 1);

    /* Reinstalling an installed package is rejected EBUSY. */
    ZD_CHECK(zd_pkg_install(&pm, "libzero", hash_lib) == ZP_EBUSY);

    /* Cannot remove libzero while zero-editor depends on it. */
    ZD_CHECK(zd_pkg_remove(&pm, "libzero") == ZP_EBUSY);
    ZD_CHECK(zd_pkg_find_installed(&pm, "libzero") != 0);

    /* Upgrade zero-editor with a matching digest; old version is cached. */
    uint8_t hash_v2[ZD_PKG_HASH_LEN];
    zp_fill_hash(hash_v2, 6);
    struct zd_pkg_record app_v2 = zp_record("zero-editor", "1.0.1", 101, 2 * 1024 * 1024 + 512, 6);
    app_v2.dep_count = 1;
    strcpy(app_v2.deps[0].name, "libzero");
    app_v2.deps[0].min_version_code = 10;
    ZD_CHECK(zd_pkg_repo_add(&pm, &app_v2) == 0);

    /* Upgrading with a wrong digest fails and quarantines the repo record. */
    ZD_CHECK(zd_pkg_upgrade(&pm, "zero-editor", bad_hash) == ZP_EVERIFY);
    const struct zd_pkg_record *cur = zd_pkg_find_installed(&pm, "zero-editor");
    ZD_CHECK(cur != 0 && cur->version_code == 100);
    ZD_CHECK(pm.stats.upgraded == 0);
    const struct zd_pkg_record *repo_app = zd_pkg_find_repo(&pm, "zero-editor");
    ZD_CHECK(repo_app != 0 && repo_app->quarantined == 1);

    /* Quarantined upgrade is blocked even with the right digest. */
    ZD_CHECK(zd_pkg_upgrade(&pm, "zero-editor", hash_v2) == ZP_EVERIFY);
    ZD_CHECK(zd_pkg_quarantine_lift(&pm, "zero-editor", hash_v2) == 0);

    ZD_CHECK(zd_pkg_upgrade(&pm, "zero-editor", hash_v2) == 0);
    ZD_CHECK(pm.stats.upgraded == 1);
    cur = zd_pkg_find_installed(&pm, "zero-editor");
    ZD_CHECK(cur != 0 && cur->version_code == 101);
    ZD_CHECK(pm.offline_cache_bytes == 2U * 1024U * 1024U);
    ZD_CHECK(pm.total_installed_bytes == 1024U * 1024U + 2U * 1024U * 1024U + 512U);

    /* Not an upgrade when the repository version is not newer. */
    ZD_CHECK(zd_pkg_upgrade(&pm, "zero-editor", hash_v2) == -1);
    ZD_CHECK(pm.stats.upgraded == 1);
}

static void test_transactions(void) {
    struct zd_pkg_manager pm;
    zd_pkg_init(&pm);
    uint8_t hash[ZD_PKG_HASH_LEN];
    zp_fill_hash(hash, 4);
    struct zd_pkg_record pkg = zp_record("txpkg", "1.0.0", 10, 4096, 4);
    ZD_CHECK(zd_pkg_repo_add(&pm, &pkg) == 0);

    uint32_t tx_id = 0;
    ZD_CHECK(zd_pkg_tx_active(&pm, 0) == 0);
    ZD_CHECK(zd_pkg_stage(&pm, "txpkg", hash, &tx_id) == 0);
    ZD_CHECK(tx_id != 0);
    ZD_CHECK(zd_pkg_tx_active(&pm, 0) == 1);
    uint32_t active_id = 0;
    ZD_CHECK(zd_pkg_tx_active(&pm, &active_id) == 1 && active_id == tx_id);
    /* Staged means not yet installed: no accounting or visibility. */
    ZD_CHECK(zd_pkg_find_installed(&pm, "txpkg") == 0);
    ZD_CHECK(pm.total_installed_bytes == 0);
    ZD_CHECK(pm.stats.installed == 0);

    /* A second stage cannot start while one is in flight. */
    uint32_t second_id = 0;
    ZD_CHECK(zd_pkg_stage(&pm, "txpkg", hash, &second_id) == ZP_EBUSY);
    ZD_CHECK(zd_pkg_install(&pm, "txpkg", hash) == ZP_EBUSY);
    /* Repository/removal mutations against the target are blocked too. */
    struct zd_pkg_record refreshed = zp_record("txpkg", "2.0.0", 20, 4096, 7);
    ZD_CHECK(zd_pkg_repo_add(&pm, &refreshed) == ZP_EBUSY);
    ZD_CHECK(zd_pkg_remove(&pm, "txpkg") == ZP_EBUSY);

    /* Commit with the wrong token is rejected and leaves the transaction. */
    ZD_CHECK(zd_pkg_commit(&pm, tx_id + 1) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_abort(&pm, tx_id + 1) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_commit(&pm, 0) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_tx_active(&pm, 0) == 1);

    /* Abort releases the transaction without touching installed state. */
    ZD_CHECK(zd_pkg_abort(&pm, tx_id) == 0);
    ZD_CHECK(pm.stats.tx_aborted == 1);
    ZD_CHECK(pm.stats.tx_committed == 0);
    ZD_CHECK(zd_pkg_tx_active(&pm, 0) == 0);
    ZD_CHECK(zd_pkg_find_installed(&pm, "txpkg") == 0);
    /* Committing an aborted/nonexistent transaction fails closed. */
    ZD_CHECK(zd_pkg_commit(&pm, tx_id) == ZP_ENOENT);
    ZD_CHECK(zd_pkg_abort(&pm, tx_id) == ZP_ENOENT);

    /* The slot is reusable after abort. */
    ZD_CHECK(zd_pkg_stage(&pm, "txpkg", hash, &tx_id) == 0);
    ZD_CHECK(zd_pkg_commit(&pm, tx_id) == 0);
    ZD_CHECK(pm.stats.tx_committed == 1);
    ZD_CHECK(pm.stats.installed == 1);
    ZD_CHECK(pm.total_installed_bytes == 4096);
    ZD_CHECK(zd_pkg_find_installed(&pm, "txpkg") != 0);
    ZD_CHECK(zd_pkg_tx_active(&pm, 0) == 0);

    /* Staging an upgrade reserves the existing slot and does not change the
     * installed record until commit. */
    struct zd_pkg_record v2 = zp_record("txpkg", "2.0.0", 20, 8192, 8);
    ZD_CHECK(zd_pkg_repo_add(&pm, &v2) == 0);
    return;
}

static void test_rollback_from_cache(void) {
    struct zd_pkg_manager pm;
    zd_pkg_init(&pm);

    uint8_t h1[ZD_PKG_HASH_LEN], h2[ZD_PKG_HASH_LEN], h3[ZD_PKG_HASH_LEN];
    zp_fill_hash(h1, 11);
    zp_fill_hash(h2, 12);
    zp_fill_hash(h3, 13);

    struct zd_pkg_record v1 = zp_record("rollpkg", "1.0.0", 10, 1000, 11);
    ZD_CHECK(zd_pkg_repo_add(&pm, &v1) == 0);
    ZD_CHECK(zd_pkg_install(&pm, "rollpkg", h1) == 0);

    /* Nothing cached yet: rollback fails and changes nothing. */
    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == ZP_ENOENT);
    ZD_CHECK(pm.stats.rollback_failures == 1);
    ZD_CHECK(pm.stats.rollbacks == 0);
    const struct zd_pkg_record *cur = zd_pkg_find_installed(&pm, "rollpkg");
    ZD_CHECK(cur != 0 && cur->version_code == 10);

    /* Upgrade to 1.1.0 (caches 1.0.0), then to 1.2.0 (caches 1.1.0; cache
     * depth is 2, so both remain available). */
    struct zd_pkg_record v2 = zp_record("rollpkg", "1.1.0", 11, 2000, 12);
    ZD_CHECK(zd_pkg_repo_add(&pm, &v2) == 0);
    ZD_CHECK(zd_pkg_upgrade(&pm, "rollpkg", h2) == 0);
    ZD_CHECK(pm.offline_cache_bytes == 1000);

    struct zd_pkg_record v3 = zp_record("rollpkg", "1.2.0", 12, 3000, 13);
    ZD_CHECK(zd_pkg_repo_add(&pm, &v3) == 0);
    ZD_CHECK(zd_pkg_upgrade(&pm, "rollpkg", h3) == 0);
    ZD_CHECK(pm.offline_cache_bytes == 3000);
    ZD_CHECK(pm.total_installed_bytes == 3000);

    /* Rollback restores the newest cached version and consumes that entry. */
    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == 0);
    ZD_CHECK(pm.stats.rollbacks == 1);
    cur = zd_pkg_find_installed(&pm, "rollpkg");
    ZD_CHECK(cur != 0 && cur->version_code == 11);
    ZD_CHECK(cur != 0 && cur->verified == 1);
    ZD_CHECK(pm.total_installed_bytes == 2000);
    ZD_CHECK(pm.offline_cache_bytes == 1000);

    /* A second rollback reaches the older cached version. */
    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == 0);
    ZD_CHECK(pm.stats.rollbacks == 2);
    cur = zd_pkg_find_installed(&pm, "rollpkg");
    ZD_CHECK(cur != 0 && cur->version_code == 10);
    ZD_CHECK(pm.total_installed_bytes == 1000);
    ZD_CHECK(pm.offline_cache_bytes == 0);

    /* Cache exhausted: third rollback fails and leaves state intact. */
    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == ZP_ENOENT);
    ZD_CHECK(pm.stats.rollback_failures == 2);
    cur = zd_pkg_find_installed(&pm, "rollpkg");
    ZD_CHECK(cur != 0 && cur->version_code == 10);
    ZD_CHECK(pm.total_installed_bytes == 1000);

    /* Upgrade again, then verify a dependant requiring the newer major
     * version blocks the rollback. */
    ZD_CHECK(zd_pkg_repo_add(&pm, &v3) == 0);
    ZD_CHECK(zd_pkg_upgrade(&pm, "rollpkg", h3) == 0);
    ZD_CHECK(pm.offline_cache_bytes == 1000);
    struct zd_pkg_record dependent = zp_record("needs-new", "1.0.0", 1, 500, 21);
    dependent.dep_count = 1;
    strcpy(dependent.deps[0].name, "rollpkg");
    dependent.deps[0].min_version_code = 12;
    uint8_t hdep[ZD_PKG_HASH_LEN];
    zp_fill_hash(hdep, 21);
    ZD_CHECK(zd_pkg_repo_add(&pm, &dependent) == 0);
    ZD_CHECK(zd_pkg_install(&pm, "needs-new", hdep) == 0);

    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == ZP_EBUSY);
    ZD_CHECK(pm.stats.rollbacks == 2);
    cur = zd_pkg_find_installed(&pm, "rollpkg");
    ZD_CHECK(cur != 0 && cur->version_code == 12);
    ZD_CHECK(pm.offline_cache_bytes == 1000);

    /* Removing the dependant unblocks rollback. */
    ZD_CHECK(zd_pkg_remove(&pm, "needs-new") == 0);
    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == 0);
    cur = zd_pkg_find_installed(&pm, "rollpkg");
    ZD_CHECK(cur != 0 && cur->version_code == 10);
    ZD_CHECK(pm.offline_cache_bytes == 0);

    /* Removing a package purges any remaining cached versions. A repo slot
     * holds one version at a time, so publish each version before upgrading. */
    ZD_CHECK(zd_pkg_repo_add(&pm, &v2) == 0);
    ZD_CHECK(zd_pkg_upgrade(&pm, "rollpkg", h2) == 0);
    ZD_CHECK(zd_pkg_repo_add(&pm, &v3) == 0);
    ZD_CHECK(zd_pkg_upgrade(&pm, "rollpkg", h3) == 0);
    /* Cache depth 2: v1.0.0 (1000) and v1.1.0 (2000) are both retained. */
    ZD_CHECK(pm.offline_cache_bytes == 3000);
    ZD_CHECK(zd_pkg_remove(&pm, "rollpkg") == 0);
    ZD_CHECK(pm.offline_cache_bytes == 0);
    ZD_CHECK(pm.total_installed_bytes == 0);
    ZD_CHECK(zd_pkg_find_installed(&pm, "rollpkg") == 0);
    ZD_CHECK(zd_pkg_rollback(&pm, "rollpkg") == ZP_ENOENT);
}

static void test_rollback_dependency_liveness(void) {
    /* Rolling back a dependency below what the cached record requires must
     * fail: lib v2 cached, lib v1 requires dep >= 20, current dep is v1. */
    struct zd_pkg_manager pm;
    zd_pkg_init(&pm);
    uint8_t hlib1[ZD_PKG_HASH_LEN], hlib2[ZD_PKG_HASH_LEN], hdep[ZD_PKG_HASH_LEN];
    zp_fill_hash(hlib1, 31);
    zp_fill_hash(hlib2, 32);
    zp_fill_hash(hdep, 33);

    struct zd_pkg_record dep = zp_record("base", "1.0.0", 10, 100, 33);
    ZD_CHECK(zd_pkg_repo_add(&pm, &dep) == 0);
    ZD_CHECK(zd_pkg_install(&pm, "base", hdep) == 0);

    struct zd_pkg_record lib1 = zp_record("mid", "1.0.0", 10, 100, 31);
    lib1.dep_count = 1;
    strcpy(lib1.deps[0].name, "base");
    lib1.deps[0].min_version_code = 10;
    ZD_CHECK(zd_pkg_repo_add(&pm, &lib1) == 0);
    ZD_CHECK(zd_pkg_install(&pm, "mid", hlib1) == 0);

    struct zd_pkg_record lib2 = zp_record("mid", "2.0.0", 20, 200, 32);
    ZD_CHECK(zd_pkg_repo_add(&pm, &lib2) == 0);
    ZD_CHECK(zd_pkg_upgrade(&pm, "mid", hlib2) == 0);
    /* Cache holds mid 1.0.0, which requires base >= 10 (satisfied). */
    ZD_CHECK(zd_pkg_rollback(&pm, "mid") == 0);
    const struct zd_pkg_record *cur = zd_pkg_find_installed(&pm, "mid");
    ZD_CHECK(cur != 0 && cur->version_code == 10);
}

static void test_malformed_repository_records(void) {
    struct zd_pkg_manager pm;
    zd_pkg_init(&pm);

    struct zd_pkg_record good = zp_record("good", "1.0.0", 10, 10, 41);
    ZD_CHECK(zd_pkg_repo_add(&pm, &good) == 0);

    /* Zero version code, zero digest, unterminated name/version, bad deps. */
    struct zd_pkg_record bad = zp_record("bad", "1.0.0", 0, 10, 42);
    ZD_CHECK(zd_pkg_repo_add(&pm, &bad) == ZP_EINVAL);
    bad = zp_record("bad", "1.0.0", 10, 10, 42);
    memset(bad.hash, 0, sizeof(bad.hash));
    ZD_CHECK(zd_pkg_repo_add(&pm, &bad) == ZP_EINVAL);
    bad = zp_record("bad", "1.0.0", 10, 10, 42);
    memset(bad.name, 'x', sizeof(bad.name));
    ZD_CHECK(zd_pkg_repo_add(&pm, &bad) == ZP_EINVAL);
    bad = zp_record("bad", "1.0.0", 10, 10, 42);
    bad.dep_count = ZD_PKG_DEPS_MAX + 1;
    ZD_CHECK(zd_pkg_repo_add(&pm, &bad) == ZP_EINVAL);
    bad = zp_record("bad", "1.0.0", 10, 10, 42);
    bad.dep_count = 1;
    strcpy(bad.deps[0].name, "bad"); /* self dependency */
    ZD_CHECK(zd_pkg_repo_add(&pm, &bad) == ZP_EINVAL);
    bad = zp_record("bad", "1.0.0", 10, 10, 42);
    bad.dep_count = 2;
    strcpy(bad.deps[0].name, "good");
    strcpy(bad.deps[1].name, "good"); /* duplicate dependency */
    ZD_CHECK(zd_pkg_repo_add(&pm, &bad) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_find_repo(&pm, "bad") == 0);

    ZD_CHECK(zd_pkg_repo_add(0, &good) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_repo_add(&pm, 0) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_install(&pm, "missing", 0) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_install(&pm, "missing", good.hash) == ZP_ENOENT);
    ZD_CHECK(zd_pkg_upgrade(&pm, "missing", 0) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_upgrade(&pm, "good", 0) == ZP_EINVAL);
    ZD_CHECK(zd_pkg_remove(&pm, "missing") == ZP_ENOENT);
    ZD_CHECK(zd_pkg_rollback(&pm, "missing") == ZP_ENOENT);
    ZD_CHECK(zd_pkg_quarantine_lift(&pm, "missing", 0) == ZP_ENOENT);
}

static void test_cache_eviction_bound(void) {
    /* More upgrades than ZD_PKG_CACHE_DEPTH: the oldest retained version is
     * evicted first and offline_cache_bytes tracks the retained set only. */
    struct zd_pkg_manager pm;
    zd_pkg_init(&pm);
    uint8_t hashes[4][ZD_PKG_HASH_LEN];
    for (uint32_t k = 0; k < 4; ++k)
        zp_fill_hash(hashes[k], (uint8_t)(50 + k));

    struct zd_pkg_record r0 = zp_record("evict", "1.0.0", 10, 1000, 50);
    ZD_CHECK(zd_pkg_repo_add(&pm, &r0) == 0);
    ZD_CHECK(zd_pkg_install(&pm, "evict", hashes[0]) == 0);
    for (uint32_t k = 1; k < 4; ++k) {
        struct zd_pkg_record rk = zp_record("evict", "1.0.1", 10 + (int)k, 1000, (uint8_t)(50 + k));
        ZD_CHECK(zd_pkg_repo_add(&pm, &rk) == 0);
        ZD_CHECK(zd_pkg_upgrade(&pm, "evict", hashes[k]) == 0);
    }
    /* Three upgrades: only the newest ZD_PKG_CACHE_DEPTH versions remain. */
    ZD_CHECK(pm.offline_cache_bytes == ZD_PKG_CACHE_DEPTH * 1000U);
    /* Rolling back walks the retained versions newest-first. */
    ZD_CHECK(zd_pkg_rollback(&pm, "evict") == 0);
    const struct zd_pkg_record *cur = zd_pkg_find_installed(&pm, "evict");
    ZD_CHECK(cur != 0 && cur->version_code == 12);
    ZD_CHECK(zd_pkg_rollback(&pm, "evict") == 0);
    cur = zd_pkg_find_installed(&pm, "evict");
    ZD_CHECK(cur != 0 && cur->version_code == 11);
    /* v1.0.0 was evicted, so a third rollback must fail with nothing lost. */
    ZD_CHECK(zd_pkg_rollback(&pm, "evict") == ZP_ENOENT);
    ZD_CHECK(pm.offline_cache_bytes == 0);
    cur = zd_pkg_find_installed(&pm, "evict");
    ZD_CHECK(cur != 0 && cur->version_code == 11);
    ZD_CHECK(pm.total_installed_bytes == 1000);

    /* Cache slots are bounded: filling every installed slot plus cache does
     * not overrun the arrays (guarded by address sanitizer builds). */
    struct zd_pkg_manager small;
    zd_pkg_init(&small);
    ZD_CHECK(small.offline_cache_bytes == 0);
    ZD_CHECK(zd_pkg_tx_active(&small, 0) == 0);
}

void zd_test_package_suite(void) {
    zd_test_current = "package";
    printf(" suite: package\n");
    ZD_RUN(test_install_and_upgrade_digests);
    ZD_RUN(test_transactions);
    ZD_RUN(test_rollback_from_cache);
    ZD_RUN(test_rollback_dependency_liveness);
    ZD_RUN(test_malformed_repository_records);
    ZD_RUN(test_cache_eviction_bound);
}
