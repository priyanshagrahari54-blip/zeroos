/* Stage 6 signed package trust, bounded manifest, and rollback tests. */
#include <zeroos/desktop/package.h>
#include "test_harness.h"
#include <ed25519.h> /* test-only signer; never linked into the kernel */

static const uint8_t test_seed[32] = {
    0x9d,0x61,0xb1,0x9d,0xef,0xfd,0x5a,0x60,
    0xba,0x84,0x4a,0xf4,0x92,0xec,0x2c,0xc4,
    0x44,0x49,0xc5,0x69,0x7b,0x32,0x69,0x19,
    0x70,0x3b,0xac,0x03,0x1c,0xae,0x7f,0x60
};
static uint8_t test_public_key[32];
static uint8_t test_private_key[64];

static void sign_record(struct zd_pkg_record *pkg) {
    uint8_t manifest[ZD_PKG_MANIFEST_MAX];
    uint32_t manifest_len = 0;
    int rc = zd_pkg_manifest_encode(pkg, manifest, sizeof(manifest),
                                    &manifest_len);
    ZD_CHECK_EQ(rc, 0);
    if (rc == 0)
        ed25519_sign(pkg->signature, manifest, manifest_len,
                     test_public_key, test_private_key);
    memset(manifest, 0, sizeof(manifest));
}

void zd_test_package_suite(void) {
    zd_test_current = "package";
    printf(" suite: signed package manager\n");
    struct zd_pkg_manager pm;
    struct zd_pkg_record lib = {
        .name = "libzero",
        .version = "1.0.0",
        .version_code = 10,
        .installed_bytes = 1024 * 1024,
        .file_count = 12,
        .dep_count = 0
    };
    struct zd_pkg_record app = {
        .name = "zero-editor",
        .version = "1.0.0",
        .version_code = 100,
        .installed_bytes = 2 * 1024 * 1024,
        .file_count = 24,
        .dep_count = 1,
        .deps = { { .name = "libzero", .min_version_code = 10 } }
    };
    uint8_t hash_lib[32] = {1, 2, 3, 4};
    uint8_t hash_app[32] = {5, 6, 7, 8};
    uint8_t bad_hash[32] = {9, 9, 9, 9};
    uint8_t manifest[ZD_PKG_MANIFEST_MAX];
    uint32_t manifest_len = 0;

    ed25519_create_keypair(test_public_key, test_private_key, test_seed);
    memcpy(lib.hash, hash_lib, sizeof(hash_lib));
    memcpy(app.hash, hash_app, sizeof(hash_app));
    sign_record(&lib);
    sign_record(&app);

    /* The canonical encoding is bounded and rejects malformed metadata. */
    ZD_CHECK_OK(zd_pkg_manifest_encode(&app, manifest, sizeof(manifest),
                                       &manifest_len));
    ZD_CHECK(manifest_len > 32 && manifest_len <= ZD_PKG_MANIFEST_MAX);
    ZD_CHECK(memcmp(manifest, "ZEROOS-PKG-MANIFEST-V1", 22) == 0);
    ZD_CHECK_EQ(zd_pkg_manifest_encode(&app, manifest, manifest_len - 1,
                                       &manifest_len), -28);
    {
        struct zd_pkg_record malformed = app;
        malformed.dep_count = ZD_PKG_DEPS_MAX + 1;
        ZD_CHECK_EQ(zd_pkg_manifest_encode(&malformed, manifest,
                                           sizeof(manifest), &manifest_len),
                    -22);
        malformed = app;
        malformed.deps[1] = malformed.deps[0];
        malformed.dep_count = 2;
        ZD_CHECK_EQ(zd_pkg_manifest_encode(&malformed, manifest,
                                           sizeof(manifest), &manifest_len),
                    -22);
    }

    zd_pkg_init(&pm);
    {
        uint8_t invalid_key[32] = {0};
        ZD_CHECK_EQ(zd_pkg_trust_add_key(&pm, 0), -22);
        ZD_CHECK_EQ(zd_pkg_trust_add_key(&pm, invalid_key), -22);
    }
    ZD_CHECK_OK(zd_pkg_trust_add_key(&pm, test_public_key));
    ZD_CHECK_OK(zd_pkg_trust_add_key(&pm, test_public_key)); /* idempotent */
    ZD_CHECK_EQ(pm.trust_key_count, 1u);
    ZD_CHECK_EQ(zd_pkg_trust_add_key(0, test_public_key), -22);

    ZD_CHECK_OK(zd_pkg_repo_add(&pm, &lib));
    ZD_CHECK_OK(zd_pkg_repo_add(&pm, &app));

    /* Valid signature, missing dependency: no install mutation. */
    ZD_CHECK_EQ(zd_pkg_install(&pm, "zero-editor", hash_app), -2);
    ZD_CHECK_EQ(pm.stats.dep_failures, 1u);
    ZD_CHECK(zd_pkg_find_installed(&pm, "zero-editor") == 0);

    /* Signature tampering quarantines the candidate; re-registration of a
     * freshly signed record is the only way back to AVAILABLE. */
    {
        struct zd_pkg_record forged = lib;
        forged.signature[10] ^= 1;
        ZD_CHECK_OK(zd_pkg_repo_add(&pm, &forged));
        ZD_CHECK_EQ(zd_pkg_install(&pm, "libzero", hash_lib), -3);
        ZD_CHECK_EQ(pm.stats.verification_failures, 1u);
        ZD_CHECK_EQ(pm.stats.quarantined_count, 1u);
        ZD_CHECK(zd_pkg_find_repo(&pm, "libzero")->quarantined == 1);
    }

    /* Hash mismatch is also quarantined; the signature alone never authorizes
     * caller-provided bytes with a different measured digest. */
    ZD_CHECK_OK(zd_pkg_repo_add(&pm, &lib));
    ZD_CHECK_EQ(zd_pkg_install(&pm, "libzero", bad_hash), -3);
    ZD_CHECK_EQ(pm.stats.verification_failures, 2u);
    ZD_CHECK_OK(zd_pkg_repo_add(&pm, &lib));

    /* Unsigned install with no configured trust root fails closed. */
    {
        struct zd_pkg_manager no_trust;
        zd_pkg_init(&no_trust);
        ZD_CHECK_OK(zd_pkg_repo_add(&no_trust, &lib));
        ZD_CHECK_EQ(zd_pkg_install(&no_trust, "libzero", hash_lib), -3);
        ZD_CHECK_EQ(no_trust.stats.quarantined_count, 1u);
    }

    ZD_CHECK_OK(zd_pkg_install(&pm, "libzero", hash_lib));
    ZD_CHECK_EQ(pm.stats.installed, 1u);
    ZD_CHECK(zd_pkg_find_installed(&pm, "libzero") != 0);
    ZD_CHECK(zd_pkg_find_installed(&pm, "libzero")->verified == 1);
    ZD_CHECK_OK(zd_pkg_install(&pm, "zero-editor", hash_app));
    ZD_CHECK_EQ(pm.stats.installed, 2u);
    ZD_CHECK_EQ(pm.total_installed_bytes, 3u * 1024u * 1024u);

    /* Dependency protection and signed version upgrade. */
    ZD_CHECK_EQ(zd_pkg_remove(&pm, "libzero"), -16);
    {
        struct zd_pkg_record app_v2 = app;
        struct zd_pkg_record forged_v2;
        uint8_t hash_v2[32] = {5, 6, 7, 9};
        app_v2.version_code = 101;
        app_v2.dep_count = 0; /* v2 drops libzero; cached v1 still needs it */
        memcpy(app_v2.version, "1.0.1", 6);
        memcpy(app_v2.hash, hash_v2, sizeof(hash_v2));
        sign_record(&app_v2);

        /* Metadata tampering after signing is rejected and leaves v1 active. */
        forged_v2 = app_v2;
        forged_v2.installed_bytes++;
        ZD_CHECK_OK(zd_pkg_repo_add(&pm, &forged_v2));
        ZD_CHECK_EQ(zd_pkg_upgrade(&pm, "zero-editor", hash_v2), -3);
        ZD_CHECK_EQ(zd_pkg_find_installed(&pm, "zero-editor")->version_code,
                    100u);

        ZD_CHECK_OK(zd_pkg_repo_add(&pm, &app_v2));
        ZD_CHECK_OK(zd_pkg_upgrade(&pm, "zero-editor", hash_v2));
        ZD_CHECK_EQ(pm.stats.upgraded, 1u);
        ZD_CHECK_EQ(pm.offline_cache_bytes, 2u * 1024u * 1024u);
        ZD_CHECK_EQ(zd_pkg_find_installed(&pm, "zero-editor")->version_code,
                    101u);
        ZD_CHECK_EQ(zd_pkg_remove(&pm, "libzero"), -16);

        /* Rollback consumes the previous-version cache atomically. */
        ZD_CHECK_OK(zd_pkg_rollback(&pm, "zero-editor"));
        ZD_CHECK_EQ(pm.stats.rollbacks, 1u);
        ZD_CHECK_EQ(pm.offline_cache_bytes, 0u);
        ZD_CHECK_EQ(pm.total_installed_bytes, 3u * 1024u * 1024u);
        ZD_CHECK_EQ(zd_pkg_find_installed(&pm, "zero-editor")->version_code,
                    100u);
        ZD_CHECK_EQ(zd_pkg_rollback(&pm, "zero-editor"), -2);

        /* A subsequent upgrade can be removed; removal drops its rollback
         * cache instead of leaking quota or leaving a dangling recovery slot. */
        ZD_CHECK_OK(zd_pkg_upgrade(&pm, "zero-editor", hash_v2));
        ZD_CHECK_EQ(pm.offline_cache_bytes, 2u * 1024u * 1024u);
    }

    ZD_CHECK_OK(zd_pkg_remove(&pm, "zero-editor"));
    ZD_CHECK_EQ(pm.stats.uninstalled, 1u);
    ZD_CHECK_EQ(pm.offline_cache_bytes, 0u);
    ZD_CHECK_OK(zd_pkg_remove(&pm, "libzero"));
    ZD_CHECK_EQ(pm.stats.uninstalled, 2u);
    ZD_CHECK_EQ(pm.total_installed_bytes, 0u);
    ZD_CHECK_EQ(zd_pkg_rollback(&pm, "zero-editor"), -2);
}
