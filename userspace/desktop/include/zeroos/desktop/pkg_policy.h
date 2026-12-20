#ifndef ZEROOS_DESKTOP_PKG_POLICY_H
#define ZEROOS_DESKTOP_PKG_POLICY_H

/* Package / application sandbox policy (Section S of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Closes the policy questions left open by the package manager
 * (`package.h`) and the sandbox profile core (`sandbox.h`):
 *
 *   - package identity (name + publisher + version + digest);
 *   - strict semantic version parsing and comparison;
 *   - dependency constraints (ANY/EQ/GE/LE, version ranges);
 *   - optional dependencies (absent optional dependency is legal and
 *     reported, never fatal);
 *   - conflicts and replacements (installed conflicts block the install,
 *     replacements name the packages they supersede);
 *   - per-app writable data directory separate from the immutable install
 *     tree;
 *   - executable/resource/data path separation with write enforcement only
 *     in the data directory;
 *   - application permissions (requested at install, granted explicitly,
 *     default deny, revocable);
 *   - uninstall cleanup (files + permissions + cache, data only on request);
 *   - orphaned data policy (retained with a grace period, re-attached on
 *     reinstall of the same identity, swept when expired);
 *   - package cache garbage collection (age + LRU under a byte budget);
 *   - package scripts cannot gain unintended privilege (deny-by-default
 *     allow-list; elevation/system/network requests deny the whole script);
 *   - install-time resource limits (bytes, file count, script ticks, one
 *     transaction at a time, budgeted accounting that aborts on overflow).
 *
 * Error codes use the package manager errno subset: -22 EINVAL, -2 ENOENT,
 * -3 EPERM (denied privilege), -16 EBUSY, -28 ENOSPC.
 *
 * Documented in docs/ZEROOS_MASTER/PACKAGE_SANDBOX_POLICY.md. Freestanding,
 * no heap allocation, fixed capacity. */

#include <stdint.h>
#include <zeroos/desktop/common.h>
#include <zeroos/desktop/package.h>

#define ZD_PP_MAX_APPS 16U
#define ZD_PP_APP_NAME 32U
#define ZD_PP_PATH_CAP 96U
#define ZD_PP_MAX_DEPS 8U
#define ZD_PP_MAX_RELATIONS 4U
#define ZD_PP_MAX_ORPHANS 16U
#define ZD_PP_CACHE_SLOTS 16U
#define ZD_PP_PERM_COUNT 12U

#define ZD_PP_DATA_QUOTA (64ULL * 1024ULL * 1024ULL)
#define ZD_PP_ORPHAN_GRACE_NS (30ULL * 24ULL * 3600ULL * 1000000000ULL)
#define ZD_PP_MAX_INSTALL_BYTES (256ULL * 1024ULL * 1024ULL)
#define ZD_PP_MAX_INSTALL_FILES 4096U
#define ZD_PP_MAX_SCRIPT_TICKS 100U
#define ZD_PP_DEFAULT_CACHE_BUDGET (128ULL * 1024ULL * 1024ULL)
#define ZD_PP_DEFAULT_CACHE_MAX_AGE_NS (7ULL * 24ULL * 3600ULL * 1000000000ULL)

/* Application permissions (index = bit position). */
enum zd_pp_perm {
    ZD_PP_PERM_CAMERA = 0,
    ZD_PP_PERM_MICROPHONE,
    ZD_PP_PERM_LOCATION,
    ZD_PP_PERM_FILES,
    ZD_PP_PERM_NETWORK,
    ZD_PP_PERM_NOTIFICATIONS,
    ZD_PP_PERM_BLUETOOTH,
    ZD_PP_PERM_USB,
    ZD_PP_PERM_AUTOSTART,
    ZD_PP_PERM_PRINT,
    ZD_PP_PERM_CONTACTS,
    ZD_PP_PERM_CLIPBOARD
};
#define ZD_PP_PERM_BIT(p) (1u << (p))
#define ZD_PP_PERM_ALL ((1u << ZD_PP_PERM_COUNT) - 1u)

/* Script privileges (what an install/uninstall script may request). */
enum zd_pp_script_priv {
    ZD_PP_SCRIPT_WRITE_DATA = 0,
    ZD_PP_SCRIPT_READ_RESOURCES,
    ZD_PP_SCRIPT_RUN_OWN_BINARIES,
    ZD_PP_SCRIPT_NETWORK,
    ZD_PP_SCRIPT_READ_USER_FILES,
    ZD_PP_SCRIPT_ROOT,
    ZD_PP_SCRIPT_SETUID,
    ZD_PP_SCRIPT_KERNEL_MODULE,
    ZD_PP_SCRIPT_WRITE_SYSTEM,
    ZD_PP_SCRIPT_ELEVATE,
    ZD_PP_SCRIPT_PRIV_COUNT
};
#define ZD_PP_SCRIPT_BIT(p) (1u << (p))
/* The only privileges a package script can ever receive. */
#define ZD_PP_SCRIPT_ALLOWED_MASK \
    (ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_WRITE_DATA) | \
     ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_READ_RESOURCES) | \
     ZD_PP_SCRIPT_BIT(ZD_PP_SCRIPT_RUN_OWN_BINARIES))

struct zd_pp_version {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
};

struct zd_pp_identity {
    char name[ZD_PP_APP_NAME];
    char publisher[ZD_PP_APP_NAME];
    struct zd_pp_version version;
    uint32_t version_code;
    uint8_t digest[ZD_PKG_HASH_LEN];
};

enum zd_pp_constraint_op {
    ZD_PP_CONSTRAINT_ANY = 0,
    ZD_PP_CONSTRAINT_EQ,
    ZD_PP_CONSTRAINT_GE,
    ZD_PP_CONSTRAINT_LE
};

struct zd_pp_constraint {
    enum zd_pp_constraint_op op;
    struct zd_pp_version version;
};

enum zd_pp_dep_kind {
    ZD_PP_DEP_REQUIRED = 0,
    ZD_PP_DEP_OPTIONAL = 1
};

struct zd_pp_dependency {
    char name[ZD_PP_APP_NAME];
    enum zd_pp_dep_kind kind;
    struct zd_pp_constraint constraint;
};

enum zd_pp_relation_kind {
    ZD_PP_RELATION_CONFLICT = 0,
    ZD_PP_RELATION_REPLACES = 1
};

struct zd_pp_relation {
    char name[ZD_PP_APP_NAME];
    enum zd_pp_relation_kind kind;
};

struct zd_pp_installed_view {
    char name[ZD_PP_APP_NAME];
    struct zd_pp_version version;
};

struct zd_pp_dep_result {
    uint32_t required_satisfied;
    uint32_t required_missing;
    uint32_t constraint_failures;       /* required constraint failures */
    uint32_t optional_installed;
    uint32_t optional_mismatched;       /* installed but constraint failed */
    uint32_t optional_absent;
    char first_failure[ZD_PP_APP_NAME];
};

struct zd_pp_relation_result {
    uint32_t conflicts_found;
    uint32_t replacements;
    char first_conflict[ZD_PP_APP_NAME];
    char replace_names[ZD_PP_MAX_RELATIONS][ZD_PP_APP_NAME];
};

/* Path classes (executable/resource separation). */
enum zd_pp_path_class {
    ZD_PP_PATH_FORBIDDEN = 0,
    ZD_PP_PATH_EXEC,
    ZD_PP_PATH_RESOURCE,
    ZD_PP_PATH_DATA
};

struct zd_pp_app {
    uint32_t in_use;
    char name[ZD_PP_APP_NAME];
    char publisher[ZD_PP_APP_NAME];
    struct zd_pp_version version;
    uint32_t version_code;
    uint32_t requested_permissions;
    uint32_t granted_permissions;
    char data_dir[ZD_PP_PATH_CAP];
    uint32_t data_present;
    uint32_t data_bytes;
};

struct zd_pp_orphan {
    uint32_t in_use;
    char name[ZD_PP_APP_NAME];
    uint32_t data_bytes;
    uint64_t since_ns;
};

struct zd_pp_cache_item {
    uint32_t in_use;
    char owner[ZD_PP_APP_NAME];
    uint32_t key;
    uint64_t bytes;
    uint64_t stamp;
    uint64_t added_ns;
};

struct zd_pp_install_tx {
    uint32_t active;
    uint32_t id;
    uint32_t next_id;
    char name[ZD_PP_APP_NAME];
    char publisher[ZD_PP_APP_NAME];
    struct zd_pp_version version;
    uint32_t version_code;
    uint8_t digest[ZD_PKG_HASH_LEN];
    uint32_t requested_permissions;
    uint64_t accounted_bytes;
    uint32_t accounted_files;
    uint32_t script_ticks;
    uint32_t script_mask;
};

struct zd_pkg_policy {
    struct zd_pp_app apps[ZD_PP_MAX_APPS];
    struct zd_pp_orphan orphans[ZD_PP_MAX_ORPHANS];
    struct zd_pp_cache_item cache[ZD_PP_CACHE_SLOTS];
    struct zd_pp_install_tx tx;
    uint64_t cache_bytes;
    uint64_t cache_budget;
    uint64_t cache_max_age_ns;
    struct {
        uint32_t installs;
        uint32_t uninstalls;
        uint32_t data_removed;
        uint32_t data_retained;
        uint32_t orphans_swept;
        uint32_t orphans_reattached;
        uint32_t permissions_granted;
        uint32_t permissions_denied;
        uint32_t script_denied;
        uint32_t script_allowed;
        uint32_t limits_rejected;
        uint32_t cache_evictions;
        uint32_t cache_expired;
        uint32_t cache_refusals;
        uint32_t replacements_applied;
    } stats;
};

void zd_pp_init(struct zd_pkg_policy *pp);

/* ---- identity ---- */
int zd_pp_identity_valid(const struct zd_pp_identity *identity);
/* Same application (name + publisher), independent of version. */
int zd_pp_identity_same_app(const struct zd_pp_identity *a,
                            const struct zd_pp_identity *b);
/* Full identity equality: name, publisher, version, version code, digest. */
int zd_pp_identity_equal(const struct zd_pp_identity *a,
                         const struct zd_pp_identity *b);

/* ---- version comparison ---- */
/* Parse strict MAJOR.MINOR.PATCH decimal components; returns 0 or -22. */
int zd_pp_version_parse(const char *text, struct zd_pp_version *out);
/* Returns -1, 0, +1 (semver ordering); 0 on equal or NULL arguments. */
int zd_pp_version_compare(const struct zd_pp_version *a,
                          const struct zd_pp_version *b);

/* ---- dependency constraints ---- */
int zd_pp_constraint_satisfied(const struct zd_pp_constraint *constraint,
                               const struct zd_pp_version *version);
/* Verify all dependencies against the installed view. Returns 0 when every
 * required dependency is present and satisfies its constraint; optional
 * dependencies that are absent, or installed but outside their constraint,
 * are legal and reported. Returns -2 (-ENOENT) when a required dependency is
 * missing or its constraint fails, -22 on malformed input. */
int zd_pp_verify_dependencies(const struct zd_pp_dependency *deps,
                              uint32_t dep_count,
                              const struct zd_pp_installed_view *installed,
                              uint32_t installed_count,
                              struct zd_pp_dep_result *out);
/* Conflicts and replacements. Returns -16 (-EBUSY) and fills first_conflict
 * when an installed package conflicts, 0 otherwise (with replacements
 * listed in replace_names). Returns -22 on malformed input. */
int zd_pp_check_relations(const struct zd_pp_relation *relations,
                          uint32_t relation_count,
                          const struct zd_pp_installed_view *installed,
                          uint32_t installed_count,
                          struct zd_pp_relation_result *out);

/* ---- per-app writable data directory ---- */
int zd_pp_data_dir(const char *app_name, char *out, uint32_t cap);
int zd_pp_install_dir(const char *app_name, const char *version, char *out,
                      uint32_t cap);

/* ---- executable/resource separation ---- */
enum zd_pp_path_class zd_pp_classify_path(const char *app_name,
                                          const char *path);
/* 1 only for a path inside the app's own data directory. */
int zd_pp_path_writable(const char *app_name, const char *path);

/* ---- application permissions / app lifecycle ---- */
/* Register an installed application with its requested permission mask.
 * Permissions are NOT granted automatically (default deny). Returns 0, -22
 * on malformed input, -16 if already installed, -28 if the table is full. */
int zd_pp_install_app(struct zd_pkg_policy *pp,
                      const struct zd_pp_identity *identity,
                      uint32_t requested_permissions);
/* Grant or revoke one permission. A permission that was not requested can
 * never be granted (-1 EPERM, counted). Revocation always succeeds for an
 * installed app. */
int zd_pp_permission_grant(struct zd_pkg_policy *pp, const char *app_name,
                           enum zd_pp_perm perm, uint32_t allow);
/* 1 when the permission is granted, 0 otherwise (including unknown app). */
int zd_pp_permission_check(const struct zd_pkg_policy *pp,
                           const char *app_name, enum zd_pp_perm perm);
uint32_t zd_pp_granted_permissions(const struct zd_pkg_policy *pp,
                                   const char *app_name);
/* Uninstall: removes the app record, clears permissions, purges its cache
 * entries, removes the data directory only when remove_data is non-zero;
 * otherwise the data becomes an orphan subject to the grace policy. Returns
 * 0, -22 bad input, -2 not installed. */
int zd_pp_uninstall(struct zd_pkg_policy *pp, const char *app_name,
                    uint32_t remove_data, uint64_t now_ns);
/* Orphaned data policy: count, and sweep entries older than the grace
 * period. Returns 0, swept count written when non-NULL. */
uint32_t zd_pp_orphan_count(const struct zd_pkg_policy *pp);
int zd_pp_orphan_sweep(struct zd_pkg_policy *pp, uint64_t now_ns,
                       uint32_t *out_swept);

/* ---- package cache garbage collection ---- */
/* Store an entry under the byte budget. Oversized entries are refused -28;
 * LRU entries are evicted until the new entry fits. Returns 0. */
int zd_pp_cache_put(struct zd_pkg_policy *pp, const char *owner,
                    uint32_t key, uint64_t bytes, uint64_t now_ns);
/* 1 on a hit (bytes_out filled, stamp refreshed), 0 on a miss. */
int zd_pp_cache_get(struct zd_pkg_policy *pp, uint32_t key,
                    uint64_t *bytes_out);
/* Drop expired entries (age > cache_max_age_ns) and LRU entries until the
 * cache is within budget. Returns 0, bytes freed written when non-NULL. */
int zd_pp_cache_gc(struct zd_pkg_policy *pp, uint64_t now_ns,
                   uint64_t *bytes_freed);
int zd_pp_cache_purge_owner(struct zd_pkg_policy *pp, const char *owner);

/* ---- package script privilege ---- */
/* Authorize a package script's requested privilege mask against its declared
 * mask. The granted result can only contain bits in
 * ZD_PP_SCRIPT_ALLOWED_MASK that were also declared. Any request outside the
 * allowed set or outside the declared set denies the whole script (-1 EPERM,
 * counted) — a script never gains an unintended privilege. Returns 0 with
 * *granted_mask (when non-NULL). */
int zd_pp_script_authorize(struct zd_pkg_policy *pp, const char *app_name,
                           uint32_t declared_mask, uint32_t requested_mask,
                           uint32_t *granted_mask);
/* Account script execution ticks against the install-time limit. Returns 0,
 * or -16 (-EBUSY) when the tick limit would be exceeded (counted). */
int zd_pp_script_tick(struct zd_pkg_policy *pp, uint32_t ticks);

/* ---- install-time resource limits / transaction ---- */
/* Request: identity, declared payload size/count, requested permissions.
 * Checks bytes <= ZD_PP_MAX_INSTALL_BYTES, files <= ZD_PP_MAX_INSTALL_FILES,
 * valid identity. Returns 0, -22 (bad input), -28 (over limit, counted). */
int zd_pp_check_install_limits(struct zd_pkg_policy *pp,
                               const struct zd_pp_identity *identity,
                               uint64_t declared_bytes,
                               uint32_t declared_files);
/* Begin one install transaction (only one at a time: -16 if active).
 * Enforces the limits and records the requested identity and permissions. */
int zd_pp_install_begin(struct zd_pkg_policy *pp,
                        const struct zd_pp_identity *identity,
                        uint32_t requested_permissions,
                        uint32_t *out_tx_id);
/* Account consumed bytes/files against the active transaction; exceeding the
 * limit aborts the transaction and returns -28. */
int zd_pp_install_account(struct zd_pkg_policy *pp, uint32_t tx_id,
                          uint64_t bytes, uint32_t files);
/* Complete the transaction: registers the app (permissions requested, not
 * granted) and clears the transaction. Returns 0. */
int zd_pp_install_finish(struct zd_pkg_policy *pp, uint32_t tx_id);
int zd_pp_install_abort(struct zd_pkg_policy *pp, uint32_t tx_id);
int zd_pp_install_active(const struct zd_pkg_policy *pp, uint32_t *tx_id);

#endif /* ZEROOS_DESKTOP_PKG_POLICY_H */
