/* Package / application sandbox policy tests (Section S). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define PP_EINVAL (-22)
#define PP_ENOENT (-2)
#define PP_EPERM (-3)
#define PP_EBUSY (-16)
#define PP_ENOSPC (-28)

static void pp_make_id(struct zd_pp_identity *id, const char *name,
                       const char *publisher, uint32_t major, uint32_t minor,
                       uint32_t patch, uint32_t code, uint8_t seed) {
    uint32_t i;
    memset(id, 0, sizeof(*id));
    for (i = 0; name[i] && i + 1 < ZD_PP_APP_NAME; ++i)
        id->name[i] = name[i];
    for (i = 0; publisher[i] && i + 1 < ZD_PP_APP_NAME; ++i)
        id->publisher[i] = publisher[i];
    id->version.major = major;
    id->version.minor = minor;
    id->version.patch = patch;
    id->version_code = code;
    for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
        id->digest[i] = (uint8_t)(seed + i * 7U);
}

static void test_package_identity(void) {
    struct zd_pp_identity a, b, bad;
    pp_make_id(&a, "zero-notes", "zeroos", 1, 2, 3, 100, 1);
    pp_make_id(&b, "zero-notes", "zeroos", 1, 2, 4, 101, 2);
    ZD_CHECK_EQ(zd_pp_identity_valid(&a), 1);
    ZD_CHECK_EQ(zd_pp_identity_same_app(&a, &b), 1); /* same app, new version */
    ZD_CHECK_EQ(zd_pp_identity_equal(&a, &b), 0);
    b = a;
    ZD_CHECK_EQ(zd_pp_identity_equal(&a, &b), 1);
    /* Publisher is part of the identity: same name, different publisher is
     * a different package. */
    pp_make_id(&b, "zero-notes", "someone-else", 1, 2, 3, 100, 1);
    ZD_CHECK_EQ(zd_pp_identity_same_app(&a, &b), 0);
    ZD_CHECK_EQ(zd_pp_identity_equal(&a, &b), 0);
    /* Malformed identities fail closed. */
    bad = a;
    bad.name[0] = 0;
    ZD_CHECK_EQ(zd_pp_identity_valid(&bad), 0);
    bad = a;
    bad.publisher[0] = 0;
    ZD_CHECK_EQ(zd_pp_identity_valid(&bad), 0);
    bad = a;
    bad.version_code = 0;
    ZD_CHECK_EQ(zd_pp_identity_valid(&bad), 0);
    bad = a;
    bad.version.major = bad.version.minor = bad.version.patch = 0;
    ZD_CHECK_EQ(zd_pp_identity_valid(&bad), 0);
    bad = a;
    memset(bad.digest, 0, sizeof(bad.digest));
    ZD_CHECK_EQ(zd_pp_identity_valid(&bad), 0);
    bad = a;
    bad.name[0] = '/';
    ZD_CHECK_EQ(zd_pp_identity_valid(&bad), 0);
    ZD_CHECK_EQ(zd_pp_identity_valid(0), 0);
    ZD_CHECK_EQ(zd_pp_identity_same_app(0, &a), 0);
    ZD_CHECK_EQ(zd_pp_identity_equal(&a, 0), 0);
}

static void test_version_parsing_and_comparison(void) {
    struct zd_pp_version v, w;
    ZD_CHECK_EQ(zd_pp_version_parse("1.2.3", &v), 0);
    ZD_CHECK_EQ(v.major, 1U);
    ZD_CHECK_EQ(v.minor, 2U);
    ZD_CHECK_EQ(v.patch, 3U);
    ZD_CHECK_EQ(zd_pp_version_parse("0.0.1", &w), 0);
    ZD_CHECK_EQ(zd_pp_version_compare(&v, &w), 1);
    ZD_CHECK_EQ(zd_pp_version_compare(&w, &v), -1);
    ZD_CHECK_EQ(zd_pp_version_compare(&v, &v), 0);
    /* 1.10.0 > 1.9.0: numeric, not lexicographic. */
    ZD_CHECK_EQ(zd_pp_version_parse("1.10.0", &v), 0);
    ZD_CHECK_EQ(zd_pp_version_parse("1.9.0", &w), 0);
    ZD_CHECK_EQ(zd_pp_version_compare(&v, &w), 1);
    ZD_CHECK_EQ(zd_pp_version_parse("2.0.0", &v), 0);
    ZD_CHECK_EQ(zd_pp_version_parse("2.0.1", &w), 0);
    ZD_CHECK_EQ(zd_pp_version_compare(&v, &w), -1);
    /* Malformed versions are rejected, not defaulted. */
    ZD_CHECK_EQ(zd_pp_version_parse("", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1.2", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1.2.3.4", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1.2.x", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1..2", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("-1.2.3", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1.2.3 ", &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse(0, &v), -22);
    ZD_CHECK_EQ(zd_pp_version_parse("1.2.3", 0), -22);
    ZD_CHECK_EQ(zd_pp_version_compare(0, &v), 0);
    ZD_CHECK_EQ(zd_pp_version_compare(&v, 0), 0);
}

static struct zd_pp_dependency pp_dep(const char *name,
                                      enum zd_pp_dep_kind kind,
                                      enum zd_pp_constraint_op op,
                                      uint32_t major, uint32_t minor,
                                      uint32_t patch) {
    struct zd_pp_dependency dep;
    memset(&dep, 0, sizeof(dep));
    for (uint32_t i = 0; name[i] && i + 1 < ZD_PP_APP_NAME; ++i)
        dep.name[i] = name[i];
    dep.kind = kind;
    dep.constraint.op = op;
    dep.constraint.version.major = major;
    dep.constraint.version.minor = minor;
    dep.constraint.version.patch = patch;
    return dep;
}

static void test_dependency_constraints_and_optional(void) {
    struct zd_pp_installed_view installed[3];
    struct zd_pp_dependency deps[3];
    struct zd_pp_dep_result result;

    memset(installed, 0, sizeof(installed));
    strcpy(installed[0].name, "libcore");
    installed[0].version.major = 2;
    installed[0].version.minor = 1;
    strcpy(installed[1].name, "libui");
    installed[1].version.major = 1;
    installed[1].version.minor = 5;
    installed[1].version.patch = 2;

    /* GE satisfied, LE satisfied, ANY satisfied. */
    deps[0] = pp_dep("libcore", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_GE, 2, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    ZD_CHECK_EQ(result.required_satisfied, 1U);
    ZD_CHECK_EQ(result.required_missing, 0U);
    ZD_CHECK_EQ(result.constraint_failures, 0U);
    deps[0] = pp_dep("libui", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_LE, 1, 5, 2);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    deps[0] = pp_dep("libui", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_EQ, 1, 5, 2);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    deps[0] = pp_dep("libui", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_ANY, 9, 9, 9);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    /* Constraint failure is a required-dependency failure. */
    deps[0] = pp_dep("libcore", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_GE, 3, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result),
                PP_ENOENT);
    ZD_CHECK_EQ(result.constraint_failures, 1U);
    ZD_CHECK(strcmp(result.first_failure, "libcore") == 0);
    /* Missing required dependency. */
    deps[0] = pp_dep("libmissing", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_ANY, 0, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result),
                PP_ENOENT);
    ZD_CHECK_EQ(result.required_missing, 1U);
    /* Optional dependency: absent is legal and reported. */
    deps[0] = pp_dep("libmissing", ZD_PP_DEP_OPTIONAL, ZD_PP_CONSTRAINT_ANY, 0, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    ZD_CHECK_EQ(result.optional_absent, 1U);
    ZD_CHECK_EQ(result.required_missing, 0U);
    /* Optional dependency present and satisfied. */
    deps[0] = pp_dep("libui", ZD_PP_DEP_OPTIONAL, ZD_PP_CONSTRAINT_GE, 1, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    ZD_CHECK_EQ(result.optional_installed, 1U);
    /* Optional dependency present but constraint fails: reported, not fatal. */
    deps[0] = pp_dep("libui", ZD_PP_DEP_OPTIONAL, ZD_PP_CONSTRAINT_GE, 2, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), 0);
    ZD_CHECK_EQ(result.optional_installed, 1U);
    ZD_CHECK_EQ(result.optional_mismatched, 1U);
    ZD_CHECK_EQ(result.constraint_failures, 0U);
    /* Mixed set: required satisfied + optional absent. */
    deps[0] = pp_dep("libcore", ZD_PP_DEP_REQUIRED, ZD_PP_CONSTRAINT_GE, 2, 0, 0);
    deps[1] = pp_dep("libmissing", ZD_PP_DEP_OPTIONAL, ZD_PP_CONSTRAINT_ANY, 0, 0, 0);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 2, installed, 2, &result), 0);
    ZD_CHECK_EQ(result.required_satisfied, 1U);
    ZD_CHECK_EQ(result.optional_absent, 1U);
    /* Malformed input. */
    deps[0].name[0] = 0;
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, 1, installed, 2, &result), -22);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(deps, ZD_PP_MAX_DEPS + 1, installed,
                                          2, &result), -22);
    ZD_CHECK_EQ(zd_pp_verify_dependencies(0, 1, installed, 2, &result), -22);
}

static void test_conflicts_and_replacements(void) {
    struct zd_pp_installed_view installed[2];
    struct zd_pp_relation rels[3];
    struct zd_pp_relation_result result;

    memset(installed, 0, sizeof(installed));
    strcpy(installed[0].name, "old-editor");
    strcpy(installed[1].name, "zero-files");

    memset(rels, 0, sizeof(rels));
    strcpy(rels[0].name, "old-editor");
    rels[0].kind = ZD_PP_RELATION_REPLACES;
    strcpy(rels[1].name, "zero-files");
    rels[1].kind = ZD_PP_RELATION_CONFLICT;
    ZD_CHECK_EQ(zd_pp_check_relations(rels, 2, installed, 2, &result),
                PP_EBUSY);
    ZD_CHECK_EQ(result.conflicts_found, 1U);
    ZD_CHECK(strcmp(result.first_conflict, "zero-files") == 0);
    ZD_CHECK_EQ(result.replacements, 1U);
    ZD_CHECK(strcmp(result.replace_names[0], "old-editor") == 0);
    /* Replacement that is not installed is still declared, not a conflict. */
    memset(rels, 0, sizeof(rels));
    strcpy(rels[0].name, "zero-terminal");
    rels[0].kind = ZD_PP_RELATION_REPLACES;
    ZD_CHECK_OK(zd_pp_check_relations(rels, 1, installed, 2, &result));
    ZD_CHECK_EQ(result.replacements, 1U);
    ZD_CHECK_EQ(result.conflicts_found, 0U);
    /* No relations: allowed. */
    ZD_CHECK_OK(zd_pp_check_relations(0, 0, installed, 2, &result));
    /* Bad relation kind is rejected. */
    rels[0].kind = (enum zd_pp_relation_kind)9;
    ZD_CHECK_EQ(zd_pp_check_relations(rels, 1, installed, 2, &result), -22);
    ZD_CHECK_EQ(zd_pp_check_relations(rels, ZD_PP_MAX_RELATIONS + 1, installed,
                                      2, &result), -22);
    ZD_CHECK_EQ(zd_pp_check_relations(0, 1, installed, 2, &result), -22);
}

static void test_paths_and_executable_separation(void) {
    char data[ZD_PP_PATH_CAP], install[ZD_PP_PATH_CAP];
    ZD_CHECK_OK(zd_pp_data_dir("zero-notes", data, sizeof(data)));
    ZD_CHECK(strcmp(data, "/home/user/.local/share/zero-notes") == 0);
    ZD_CHECK_OK(zd_pp_install_dir("zero-notes", "1.2.3", install,
                                  sizeof(install)));
    ZD_CHECK(strcmp(install, "/opt/zeroos/zero-notes/1.2.3") == 0);
    /* Separation: executables and resources in the read-only install tree,
     * writable data only under the app's data directory. */
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes",
                                    "/opt/zeroos/zero-notes/1.2.3/bin/notes"),
                ZD_PP_PATH_EXEC);
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes",
                                    "/opt/zeroos/zero-notes/1.2.3/resources/icon.png"),
                ZD_PP_PATH_RESOURCE);
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes",
                                    "/home/user/.local/share/zero-notes/db.sqlite"),
                ZD_PP_PATH_DATA);
    ZD_CHECK_EQ(zd_pp_path_writable("zero-notes",
                                    "/home/user/.local/share/zero-notes/db.sqlite"), 1);
    ZD_CHECK_EQ(zd_pp_path_writable("zero-notes",
                                    "/opt/zeroos/zero-notes/1.2.3/bin/notes"), 0);
    /* Cross-app and system paths are forbidden. */
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes",
                                    "/home/user/.local/share/other-app/x"),
                ZD_PP_PATH_FORBIDDEN);
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes", "/etc/passwd"),
                ZD_PP_PATH_FORBIDDEN);
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes",
                                    "/home/user/.local/share/zero-notes/../escape"),
                ZD_PP_PATH_FORBIDDEN);
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes", "relative/path"),
                ZD_PP_PATH_FORBIDDEN);
    /* Install-root paths are not classifiable files. */
    ZD_CHECK_EQ(zd_pp_classify_path("zero-notes", "/opt/zeroos/zero-notes"),
                ZD_PP_PATH_FORBIDDEN);
    /* Bad app names fail. */
    ZD_CHECK_EQ(zd_pp_data_dir("../evil", data, sizeof(data)), -22);
    ZD_CHECK_EQ(zd_pp_data_dir("a/b", data, sizeof(data)), -22);
    ZD_CHECK_EQ(zd_pp_data_dir("zero-notes", data, 12), -22); /* cap too small */
    ZD_CHECK_EQ(zd_pp_install_dir("zero-notes", "", install,
                                  sizeof(install)), -22);
}

static void test_permissions_and_uninstall(void) {
    struct zd_pkg_policy pp;
    struct zd_pp_identity id;
    uint64_t now = 1000ULL;

    zd_pp_init(&pp);
    pp_make_id(&id, "zero-camera", "zeroos", 1, 0, 0, 10, 3);
    /* Install requests camera + microphone; grants nothing by default. */
    ZD_CHECK_OK(zd_pp_install_app(&pp,
                                  &id,
                                  ZD_PP_PERM_BIT(ZD_PP_PERM_CAMERA) |
                                      ZD_PP_PERM_BIT(ZD_PP_PERM_MICROPHONE)));
    ZD_CHECK_EQ(zd_pp_granted_permissions(&pp, "zero-camera"), 0U);
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-camera",
                                       ZD_PP_PERM_CAMERA), 0);
    /* Granting a requested permission works; revoking works. */
    ZD_CHECK_OK(zd_pp_permission_grant(&pp, "zero-camera",
                                       ZD_PP_PERM_CAMERA, 1));
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-camera",
                                       ZD_PP_PERM_CAMERA), 1);
    ZD_CHECK_EQ(pp.stats.permissions_granted, 1U);
    ZD_CHECK_OK(zd_pp_permission_grant(&pp, "zero-camera",
                                       ZD_PP_PERM_CAMERA, 0));
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-camera",
                                       ZD_PP_PERM_CAMERA), 0);
    /* A permission that was not requested can never be granted. */
    ZD_CHECK_EQ(zd_pp_permission_grant(&pp, "zero-camera",
                                       ZD_PP_PERM_LOCATION, 1), PP_EPERM);
    ZD_CHECK_EQ(pp.stats.permissions_denied, 1U);
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-camera",
                                       ZD_PP_PERM_LOCATION), 0);
    /* Unknown app and bad perm index. */
    ZD_CHECK_EQ(zd_pp_permission_grant(&pp, "ghost", ZD_PP_PERM_CAMERA, 1),
                -2);
    ZD_CHECK_EQ(zd_pp_permission_grant(&pp, "zero-camera",
                                       (enum zd_pp_perm)99, 1), -22);
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-camera",
                                       (enum zd_pp_perm)99), 0);
    /* Duplicate install refused. */
    ZD_CHECK_EQ(zd_pp_install_app(&pp, &id, 0), PP_EBUSY);

    /* Mark data present by uninstalling with retained data and reinstalling. */
    pp.apps[0].data_present = 1;
    pp.apps[0].data_bytes = 4096;
    /* Uninstall without removing data: orphan created, permissions cleared. */
    ZD_CHECK_OK(zd_pp_uninstall(&pp, "zero-camera", 0, now));
    ZD_CHECK_EQ(zd_pp_orphan_count(&pp), 1U);
    ZD_CHECK_EQ(pp.stats.data_retained, 1U);
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-camera",
                                       ZD_PP_PERM_CAMERA), 0);
    ZD_CHECK_EQ(zd_pp_uninstall(&pp, "zero-camera", 0, now), -2);
    /* Reinstall re-attaches the orphaned data. */
    ZD_CHECK_OK(zd_pp_install_app(&pp, &id, ZD_PP_PERM_BIT(ZD_PP_PERM_CAMERA)));
    ZD_CHECK_EQ(zd_pp_orphan_count(&pp), 0U);
    ZD_CHECK_EQ(pp.stats.orphans_reattached, 1U);
    ZD_CHECK_EQ(pp.apps[0].data_present, 1U);
    ZD_CHECK_EQ(pp.apps[0].data_bytes, 4096U);
    /* Uninstall with data removal: nothing orphaned. */
    ZD_CHECK_OK(zd_pp_uninstall(&pp, "zero-camera", 1, now));
    ZD_CHECK_EQ(zd_pp_orphan_count(&pp), 0U);
    ZD_CHECK_EQ(pp.stats.data_removed, 4096U);
    ZD_CHECK_EQ(pp.stats.uninstalls, 2U);
    ZD_CHECK_EQ(zd_pp_uninstall(&pp, "../bad", 1, now), -22);
    ZD_CHECK_EQ(zd_pp_uninstall(&pp, "zero-camera", 1, now), -2);
}

static void test_orphan_grace_and_sweep(void) {
    struct zd_pkg_policy pp;
    struct zd_pp_identity id;
    uint32_t swept = 99;
    uint64_t t0 = 5000ULL;

    zd_pp_init(&pp);
    pp_make_id(&id, "zero-docs", "zeroos", 1, 0, 0, 10, 4);
    ZD_CHECK_OK(zd_pp_install_app(&pp, &id, 0));
    pp.apps[0].data_present = 1;
    pp.apps[0].data_bytes = 2048;
    ZD_CHECK_OK(zd_pp_uninstall(&pp, "zero-docs", 0, t0));
    ZD_CHECK_EQ(zd_pp_orphan_count(&pp), 1U);
    /* Inside the grace period the orphan data is retained. */
    ZD_CHECK_OK(zd_pp_orphan_sweep(&pp, t0 + ZD_PP_ORPHAN_GRACE_NS - 1ULL,
                                   &swept));
    ZD_CHECK_EQ(swept, 0U);
    ZD_CHECK_EQ(zd_pp_orphan_count(&pp), 1U);
    /* At/after the grace period it is swept. */
    swept = 0;
    ZD_CHECK_OK(zd_pp_orphan_sweep(&pp, t0 + ZD_PP_ORPHAN_GRACE_NS, &swept));
    ZD_CHECK_EQ(swept, 1U);
    ZD_CHECK_EQ(zd_pp_orphan_count(&pp), 0U);
    ZD_CHECK_EQ(pp.stats.orphans_swept, 1U);
    ZD_CHECK_OK(zd_pp_orphan_sweep(&pp, t0 + ZD_PP_ORPHAN_GRACE_NS + 100ULL,
                                   0));
    ZD_CHECK_EQ(zd_pp_orphan_sweep(0, 1, &swept), -22);
    ZD_CHECK_EQ(zd_pp_orphan_count(0), 0U);
}

static void test_cache_gc_bounds(void) {
    struct zd_pkg_policy pp;
    uint64_t bytes = 0, freed = 0;
    uint32_t i;

    zd_pp_init(&pp);
    ZD_CHECK_EQ(pp.cache_budget, ZD_PP_DEFAULT_CACHE_BUDGET);
    /* Small budget to force LRU eviction: 3 x 100 within 250. */
    pp.cache_budget = 250;
    ZD_CHECK_OK(zd_pp_cache_put(&pp, "zero-notes", 1, 100, 1000));
    ZD_CHECK_OK(zd_pp_cache_put(&pp, "zero-notes", 2, 100, 2000));
    ZD_CHECK_EQ(zd_pp_cache_get(&pp, 1, &bytes), 1);
    ZD_CHECK_EQ(bytes, 100ULL);
    ZD_CHECK_OK(zd_pp_cache_put(&pp, "zero-notes", 3, 100, 3000));
    ZD_CHECK_EQ(pp.cache_bytes, 200ULL);
    ZD_CHECK(pp.cache_bytes <= pp.cache_budget);
    /* The LRU entry (key 2) was evicted; keys 1 and 3 survive. */
    ZD_CHECK_EQ(zd_pp_cache_get(&pp, 2, &bytes), 0);
    ZD_CHECK_EQ(zd_pp_cache_get(&pp, 1, &bytes), 1);
    ZD_CHECK_EQ(zd_pp_cache_get(&pp, 3, &bytes), 1);
    ZD_CHECK(pp.stats.cache_evictions >= 1U);
    /* An entry larger than the whole budget is refused. */
    ZD_CHECK_EQ(zd_pp_cache_put(&pp, "zero-notes", 9, 1000, 4000), PP_ENOSPC);
    ZD_CHECK_EQ(pp.stats.cache_refusals, 1U);
    /* Age-based expiry: entries older than max age are collected. */
    pp.cache_max_age_ns = 5000;
    ZD_CHECK_OK(zd_pp_cache_gc(&pp, 4000 + 5001, &freed));
    ZD_CHECK(freed >= 200ULL);
    ZD_CHECK_EQ(pp.cache_bytes, 0ULL);
    ZD_CHECK(pp.stats.cache_expired >= 2U);
    /* Budget shrink below usage collects down to the budget. */
    pp.cache_max_age_ns = ZD_PP_DEFAULT_CACHE_MAX_AGE_NS;
    pp.cache_budget = 1000;
    ZD_CHECK_OK(zd_pp_cache_put(&pp, "a", 10, 600, 10000));
    ZD_CHECK_OK(zd_pp_cache_put(&pp, "b", 11, 400, 10001));
    pp.cache_budget = 500;
    ZD_CHECK_OK(zd_pp_cache_gc(&pp, 10002, &freed));
    ZD_CHECK(pp.cache_bytes <= 500ULL);
    /* Purge by owner drops only that owner's entries. */
    ZD_CHECK_OK(zd_pp_cache_put(&pp, "a", 12, 400, 11000));
    ZD_CHECK(zd_pp_cache_purge_owner(&pp, "a") >= 1);
    ZD_CHECK_EQ(zd_pp_cache_get(&pp, 10, &bytes), 0);
    ZD_CHECK_EQ(zd_pp_cache_get(&pp, 12, &bytes), 0);
    /* Bounded slot count: many puts never exceed ZD_PP_CACHE_SLOTS. */
    pp.cache_budget = 100000;
    for (i = 0; i < ZD_PP_CACHE_SLOTS + 8U; ++i)
        ZD_CHECK_OK(zd_pp_cache_put(&pp, "owner", 100 + i, 10, 20000 + i));
    {
        uint32_t used = 0;
        for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i)
            if (pp.cache[i].in_use)
                ++used;
        ZD_CHECK(used <= ZD_PP_CACHE_SLOTS);
    }
    ZD_CHECK_EQ(zd_pp_cache_put(&pp, "owner", 0, 10, 30000), -22);
    ZD_CHECK_EQ(zd_pp_cache_put(&pp, "../bad", 5, 10, 30000), -22);
    ZD_CHECK_EQ(zd_pp_cache_gc(0, 1, &freed), -22);
}

static void test_script_privilege_denial(void) {
    struct zd_pkg_policy pp;
    struct zd_pp_identity id;
    uint32_t tx = 0, granted = 0;
    uint32_t allowed_declared =
        ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_WRITE_DATA) |
        ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_READ_RESOURCES);

    zd_pp_init(&pp);
    pp_make_id(&id, "zero-installer", "zeroos", 1, 0, 0, 10, 5);
    /* Outside a package transaction a script cannot run at all. */
    ZD_CHECK_EQ(zd_pp_script_tick(&pp, 1), PP_EPERM);
    ZD_CHECK_EQ(pp.stats.script_denied, 1U);
    ZD_CHECK_OK(zd_pp_install_begin(&pp, &id, 0, &tx));
    /* Declared allowed privileges may be requested. */
    ZD_CHECK_OK(zd_pp_script_authorize(&pp, "zero-installer",
                                       allowed_declared,
                                       allowed_declared, &granted));
    ZD_CHECK_EQ(granted, allowed_declared);
    ZD_CHECK_EQ(pp.stats.script_allowed, 1U);
    /* Requesting an allowed privilege that was not declared is denied. */
    ZD_CHECK_EQ(zd_pp_script_authorize(&pp, "zero-installer",
                                       ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_WRITE_DATA),
                                       ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_READ_RESOURCES),
                                       &granted), PP_EPERM);
    ZD_CHECK_EQ(pp.stats.script_denied, 2U);
    /* Every unintended privilege class is denied even when declared. */
    {
        enum zd_pp_script_priv privs[] = {
            ZD_PP_SCRIPT_NETWORK, ZD_PP_SCRIPT_READ_USER_FILES,
            ZD_PP_SCRIPT_ROOT, ZD_PP_SCRIPT_SETUID,
            ZD_PP_SCRIPT_KERNEL_MODULE, ZD_PP_SCRIPT_WRITE_SYSTEM,
            ZD_PP_SCRIPT_ELEVATE
        };
        uint32_t i;
        for (i = 0; i < 7U; ++i) {
            uint32_t bit = ZD_PP_SCRIPT_BIT(privs[i]);
            ZD_CHECK_EQ(zd_pp_script_authorize(&pp, "zero-installer", bit,
                                               bit, &granted), PP_EPERM);
        }
    }
    /* One denied privilege denies the whole script (no partial grant). */
    ZD_CHECK_EQ(zd_pp_script_authorize(&pp, "zero-installer",
                                       allowed_declared |
                                           ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_ROOT),
                                       allowed_declared |
                                           ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_ROOT),
                                       &granted), PP_EPERM);
    /* Tick accounting enforces the script limit; overrun aborts nothing but
     * returns -16 (EBUSY). */
    ZD_CHECK_OK(zd_pp_script_tick(&pp, ZD_PP_MAX_SCRIPT_TICKS));
    ZD_CHECK_EQ(zd_pp_script_tick(&pp, 1), PP_EBUSY);
    ZD_CHECK_EQ(pp.stats.limits_rejected, 1U);
    /* Invalid masks and names. */
    ZD_CHECK_EQ(zd_pp_script_authorize(&pp, "zero-installer", 0x80000000u,
                                       0, &granted), -22);
    ZD_CHECK_EQ(zd_pp_script_authorize(&pp, "../x", 0, 0, &granted), -22);
    ZD_CHECK_OK(zd_pp_install_abort(&pp, tx));
}

static void test_install_limits_and_transaction(void) {
    struct zd_pkg_policy pp;
    struct zd_pp_identity id, other;
    uint32_t tx = 0;
    uint32_t active_id = 0;

    zd_pp_init(&pp);
    pp_make_id(&id, "zero-big", "zeroos", 1, 0, 0, 10, 6);
    /* Request-time limits: must be non-zero and within the ceilings. */
    ZD_CHECK_EQ(zd_pp_check_install_limits(&pp, &id, 0, 1), PP_ENOSPC);
    ZD_CHECK_EQ(zd_pp_check_install_limits(&pp, &id,
                                           ZD_PP_MAX_INSTALL_BYTES + 1ULL, 1),
                PP_ENOSPC);
    ZD_CHECK_EQ(zd_pp_check_install_limits(&pp, &id, 100,
                                           ZD_PP_MAX_INSTALL_FILES + 1U),
                PP_ENOSPC);
    ZD_CHECK_EQ(pp.stats.limits_rejected, 3U);
    ZD_CHECK_OK(zd_pp_check_install_limits(&pp, &id, 1024, 8));
    ZD_CHECK_EQ(zd_pp_check_install_limits(&pp, 0, 1, 1), -22);
    /* Only one install transaction at a time. */
    ZD_CHECK_OK(zd_pp_install_begin(&pp, &id, ZD_PP_PERM_BIT(ZD_PP_PERM_FILES),
                                    &tx));
    ZD_CHECK(tx != 0);
    ZD_CHECK_EQ(zd_pp_install_active(&pp, &active_id), 1);
    ZD_CHECK_EQ(active_id, tx);
    pp_make_id(&other, "zero-other", "zeroos", 1, 0, 0, 10, 7);
    ZD_CHECK_EQ(zd_pp_install_begin(&pp, &other, 0, &tx), PP_EBUSY);
    /* Accounted bytes/files accumulate and enforce the budget. */
    ZD_CHECK_OK(zd_pp_install_account(&pp, active_id, 1024, 4));
    ZD_CHECK_EQ(pp.tx.accounted_bytes, 1024ULL);
    ZD_CHECK_EQ(pp.tx.accounted_files, 4U);
    ZD_CHECK_EQ(zd_pp_install_account(&pp, active_id, 1,
                                      ZD_PP_MAX_INSTALL_FILES), PP_ENOSPC);
    ZD_CHECK_EQ(pp.tx.active, 0U); /* overflow aborts the transaction */
    ZD_CHECK_EQ(zd_pp_install_finish(&pp, active_id), -2);
    /* Fresh transaction completes: app installed with requested permissions
     * (none granted) and the re-attach/cleanup state consistent. */
    pp_make_id(&id, "zero-big", "zeroos", 1, 0, 0, 10, 6);
    ZD_CHECK_OK(zd_pp_install_begin(&pp, &id,
                                    ZD_PP_PERM_BIT(ZD_PP_PERM_FILES), &tx));
    ZD_CHECK_OK(zd_pp_install_account(&pp, tx, 2048, 2));
    ZD_CHECK_OK(zd_pp_install_finish(&pp, tx));
    ZD_CHECK_EQ(pp.stats.installs, 1U);
    ZD_CHECK_EQ(zd_pp_install_active(&pp, &active_id), 0);
    /* The installed app is visible to permission checks. */
    ZD_CHECK_EQ(zd_pp_permission_check(&pp, "zero-big", ZD_PP_PERM_FILES), 0);
    /* Abort path discards without installing. */
    pp_make_id(&other, "zero-other", "zeroos", 1, 0, 0, 10, 7);
    ZD_CHECK_OK(zd_pp_install_begin(&pp, &other, 0, &tx));
    ZD_CHECK_OK(zd_pp_install_abort(&pp, tx));
    ZD_CHECK_EQ(pp.stats.installs, 1U);
    ZD_CHECK_EQ(zd_pp_uninstall(&pp, "zero-other", 1, 0), -2);
    /* Install table capacity is bounded. */
    {
        uint32_t i;
        char name[ZD_PP_APP_NAME];
        for (i = 1; i < ZD_PP_MAX_APPS; ++i) {
            struct zd_pp_identity fill;
            name[0] = 'f';
            name[1] = (char)('a' + (char)(i % 26));
            name[2] = (char)('0' + (char)(i / 26));
            name[3] = (char)('0' + (char)(i % 10));
            name[4] = 0;
            pp_make_id(&fill, name, "zeroos", 1, 0, 0, 10, (uint8_t)i);
            ZD_CHECK_OK(zd_pp_install_app(&pp, &fill, 0));
        }
        pp_make_id(&other, "zero-overflow", "zeroos", 1, 0, 0, 10, 8);
        ZD_CHECK_EQ(zd_pp_install_app(&pp, &other, 0), PP_ENOSPC);
    }
}

void zd_test_pkg_policy_suite(void) {
    printf(" suite: package-sandbox-policy\n");
    ZD_RUN(test_package_identity);
    ZD_RUN(test_version_parsing_and_comparison);
    ZD_RUN(test_dependency_constraints_and_optional);
    ZD_RUN(test_conflicts_and_replacements);
    ZD_RUN(test_paths_and_executable_separation);
    ZD_RUN(test_permissions_and_uninstall);
    ZD_RUN(test_orphan_grace_and_sweep);
    ZD_RUN(test_cache_gc_bounds);
    ZD_RUN(test_script_privilege_denial);
    ZD_RUN(test_install_limits_and_transaction);
}
