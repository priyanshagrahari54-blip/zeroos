/* Package / application sandbox policy core.  See pkg_policy.h. */
#include <zeroos/desktop/pkg_policy.h>

/* Syscall errno subset, matching package.c so the package policy core and the
 * package manager report the same codes: -22 EINVAL, -2 ENOENT, -3 EPERM
 * (privilege denied), -16 EBUSY, -28 ENOSPC. */
#define PP_EINVAL (-22)
#define PP_ENOENT (-2)
#define PP_EPERM (-3)
#define PP_EBUSY (-16)
#define PP_ENOSPC (-28)

/* ---- freestanding helpers ---- */

static uint32_t pp_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static int pp_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    if (a[0] == 0 && b[0] == 0)
        return 1;
    while (a[i] && a[i] == b[i] && i < ZD_PP_PATH_CAP)
        ++i;
    return a[i] == 0 && b[i] == 0;
}

static void pp_copy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int pp_name_ok(const char *s) {
    uint32_t i = 0;
    if (!s || !s[0])
        return 0;
    while (s[i]) {
        if (i + 1 >= ZD_PP_APP_NAME)
            return 0;
        if (s[i] == '/' || s[i] == '\\' || (unsigned char)s[i] < 0x20)
            return 0;
        ++i;
    }
    return 1;
}

static int pp_prefix(const char *s, const char *prefix) {
    uint32_t i = 0;
    while (prefix[i]) {
        if (s[i] != prefix[i])
            return 0;
        ++i;
    }
    return 1;
}

static void pp_append(char *dst, uint32_t cap, const char *src) {
    uint32_t n = pp_len(dst);
    uint32_t i = 0;
    if (!dst || !cap || n + 1 >= cap)
        return;
    while (src[i] && n + 1 < cap) {
        dst[n++] = src[i++];
    }
    dst[n] = 0;
}

/* ---- lifecycle ---- */

void zd_pp_init(struct zd_pkg_policy *pp) {
    uint32_t i, k;
    if (!pp)
        return;
    for (i = 0; i < ZD_PP_MAX_APPS; ++i) {
        pp->apps[i].in_use = 0;
        pp->apps[i].name[0] = 0;
        pp->apps[i].publisher[0] = 0;
        pp->apps[i].version.major = 0;
        pp->apps[i].version.minor = 0;
        pp->apps[i].version.patch = 0;
        pp->apps[i].version_code = 0;
        pp->apps[i].requested_permissions = 0;
        pp->apps[i].granted_permissions = 0;
        pp->apps[i].data_dir[0] = 0;
        pp->apps[i].data_present = 0;
        pp->apps[i].data_bytes = 0;
    }
    for (i = 0; i < ZD_PP_MAX_ORPHANS; ++i) {
        pp->orphans[i].in_use = 0;
        pp->orphans[i].name[0] = 0;
        pp->orphans[i].data_bytes = 0;
        pp->orphans[i].since_ns = 0;
    }
    for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
        pp->cache[i].in_use = 0;
        pp->cache[i].owner[0] = 0;
        pp->cache[i].key = 0;
        pp->cache[i].bytes = 0;
        pp->cache[i].stamp = 0;
        pp->cache[i].added_ns = 0;
    }
    pp->tx.active = 0;
    pp->tx.id = 0;
    pp->tx.next_id = 0;
    pp->tx.name[0] = 0;
    pp->tx.publisher[0] = 0;
    pp->tx.version.major = 0;
    pp->tx.version.minor = 0;
    pp->tx.version.patch = 0;
    pp->tx.version_code = 0;
    {
        uint32_t i;
        for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
            pp->tx.digest[i] = 0;
    }
    pp->tx.requested_permissions = 0;
    pp->tx.accounted_bytes = 0;
    pp->tx.accounted_files = 0;
    pp->tx.script_ticks = 0;
    pp->tx.script_mask = 0;
    pp->cache_bytes = 0;
    pp->cache_budget = ZD_PP_DEFAULT_CACHE_BUDGET;
    pp->cache_max_age_ns = ZD_PP_DEFAULT_CACHE_MAX_AGE_NS;
    for (k = 0; k < (uint32_t)sizeof(pp->stats); ++k)
        ((uint8_t *)&pp->stats)[k] = 0;
}

/* ---- identity ---- */

int zd_pp_identity_valid(const struct zd_pp_identity *identity) {
    uint8_t acc = 0;
    uint32_t i;
    if (!identity)
        return 0;
    if (!pp_name_ok(identity->name) || !pp_name_ok(identity->publisher))
        return 0;
    /* MAJOR.MINOR.PATCH with a non-zero numeric code is the identity's
     * version anchor; 0.0.0 with code 0 is not an identity. */
    if (identity->version_code == 0)
        return 0;
    if (identity->version.major == 0 && identity->version.minor == 0 &&
        identity->version.patch == 0)
        return 0;
    for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
        acc |= identity->digest[i];
    if (acc == 0)
        return 0;
    return 1;
}

int zd_pp_identity_same_app(const struct zd_pp_identity *a,
                            const struct zd_pp_identity *b) {
    if (!a || !b)
        return 0;
    return pp_eq(a->name, b->name) && pp_eq(a->publisher, b->publisher);
}

int zd_pp_identity_equal(const struct zd_pp_identity *a,
                         const struct zd_pp_identity *b) {
    uint32_t i;
    uint8_t diff = 0;
    if (!a || !b)
        return 0;
    if (!pp_eq(a->name, b->name) || !pp_eq(a->publisher, b->publisher))
        return 0;
    if (a->version.major != b->version.major ||
        a->version.minor != b->version.minor ||
        a->version.patch != b->version.patch ||
        a->version_code != b->version_code)
        return 0;
    for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
        diff |= (uint8_t)(a->digest[i] ^ b->digest[i]);
    return diff == 0;
}

/* ---- version parsing and comparison ---- */

int zd_pp_version_parse(const char *text, struct zd_pp_version *out) {
    uint32_t part = 0, digits = 0, value = 0, i = 0;
    if (!text || !out)
        return PP_EINVAL;
    while (1) {
        char c = text[i];
        if (c >= '0' && c <= '9') {
            if (digits >= 6)
                return PP_EINVAL; /* component overflow */
            value = value * 10U + (uint32_t)(c - '0');
            ++digits;
            ++i;
            continue;
        }
        if (digits == 0)
            return PP_EINVAL;
        if (part == 0)
            out->major = value;
        else if (part == 1)
            out->minor = value;
        else
            out->patch = value;
        ++part;
        value = 0;
        digits = 0;
        if (c == 0)
            break;
        if (c != '.' || part >= 3)
            return PP_EINVAL; /* must be exactly MAJOR.MINOR.PATCH */
        ++i;
    }
    if (part != 3)
        return PP_EINVAL;
    return 0;
}

int zd_pp_version_compare(const struct zd_pp_version *a,
                          const struct zd_pp_version *b) {
    if (!a || !b)
        return 0;
    if (a->major != b->major)
        return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor)
        return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch)
        return a->patch < b->patch ? -1 : 1;
    return 0;
}

/* ---- dependency constraints ---- */

int zd_pp_constraint_satisfied(const struct zd_pp_constraint *constraint,
                               const struct zd_pp_version *version) {
    int cmp;
    if (!constraint || !version)
        return 0;
    cmp = zd_pp_version_compare(version, &constraint->version);
    switch (constraint->op) {
    case ZD_PP_CONSTRAINT_ANY:
        return 1;
    case ZD_PP_CONSTRAINT_EQ:
        return cmp == 0;
    case ZD_PP_CONSTRAINT_GE:
        return cmp >= 0;
    case ZD_PP_CONSTRAINT_LE:
        return cmp <= 0;
    default:
        return 0;
    }
}

static const struct zd_pp_installed_view *find_view(
    const struct zd_pp_installed_view *installed, uint32_t count,
    const char *name) {
    uint32_t i;
    for (i = 0; i < count; ++i)
        if (pp_eq(installed[i].name, name))
            return &installed[i];
    return 0;
}

int zd_pp_verify_dependencies(const struct zd_pp_dependency *deps,
                              uint32_t dep_count,
                              const struct zd_pp_installed_view *installed,
                              uint32_t installed_count,
                              struct zd_pp_dep_result *out) {
    struct zd_pp_dep_result local;
    uint32_t i;
    if ((!deps && dep_count) || (!installed && installed_count))
        return PP_EINVAL;
    if (dep_count > ZD_PP_MAX_DEPS || installed_count > ZD_PP_MAX_APPS)
        return PP_EINVAL;
    local.required_satisfied = 0;
    local.required_missing = 0;
    local.constraint_failures = 0;
    local.optional_installed = 0;
    local.optional_mismatched = 0;
    local.optional_absent = 0;
    local.first_failure[0] = 0;
    for (i = 0; i < dep_count; ++i) {
        const struct zd_pp_dependency *dep = &deps[i];
        const struct zd_pp_installed_view *found;
        int optional = dep->kind == ZD_PP_DEP_OPTIONAL;
        if (!pp_name_ok(dep->name))
            return PP_EINVAL;
        found = find_view(installed, installed_count, dep->name);
        if (!found) {
            if (optional) {
                ++local.optional_absent;
                continue;
            }
            ++local.required_missing;
            if (!local.first_failure[0])
                pp_copy(local.first_failure, ZD_PP_APP_NAME, dep->name);
            continue;
        }
        if (!zd_pp_constraint_satisfied(&dep->constraint,
                                        &found->version)) {
            if (optional) {
                /* An optional dependency that is installed but does not
                 * satisfy the constraint is reported, not fatal. */
                ++local.optional_installed;
                ++local.optional_mismatched;
                continue;
            }
            ++local.constraint_failures;
            if (!local.first_failure[0])
                pp_copy(local.first_failure, ZD_PP_APP_NAME, dep->name);
            continue;
        }
        if (optional)
            ++local.optional_installed;
        else
            ++local.required_satisfied;
    }
    if (out)
        *out = local;
    if (local.required_missing || local.constraint_failures)
        return PP_ENOENT;
    return 0;
}

int zd_pp_check_relations(const struct zd_pp_relation *relations,
                          uint32_t relation_count,
                          const struct zd_pp_installed_view *installed,
                          uint32_t installed_count,
                          struct zd_pp_relation_result *out) {
    struct zd_pp_relation_result local;
    uint32_t i;
    if ((!relations && relation_count) || (!installed && installed_count))
        return PP_EINVAL;
    if (relation_count > ZD_PP_MAX_RELATIONS ||
        installed_count > ZD_PP_MAX_APPS)
        return PP_EINVAL;
    local.conflicts_found = 0;
    local.replacements = 0;
    local.first_conflict[0] = 0;
    for (i = 0; i < ZD_PP_MAX_RELATIONS; ++i)
        local.replace_names[i][0] = 0;
    for (i = 0; i < relation_count; ++i) {
        const struct zd_pp_relation *rel = &relations[i];
        if (!pp_name_ok(rel->name))
            return PP_EINVAL;
        if (rel->kind == ZD_PP_RELATION_REPLACES) {
            if (local.replacements < ZD_PP_MAX_RELATIONS)
                pp_copy(local.replace_names[local.replacements],
                        ZD_PP_APP_NAME, rel->name);
            ++local.replacements;
        } else if (rel->kind == ZD_PP_RELATION_CONFLICT) {
            if (find_view(installed, installed_count, rel->name)) {
                ++local.conflicts_found;
                if (!local.first_conflict[0])
                    pp_copy(local.first_conflict, ZD_PP_APP_NAME, rel->name);
            }
        } else {
            return PP_EINVAL;
        }
    }
    if (out)
        *out = local;
    if (local.conflicts_found)
        return PP_EBUSY;
    return 0;
}

/* ---- paths ---- */

int zd_pp_data_dir(const char *app_name, char *out, uint32_t cap) {
    char buffer[ZD_PP_PATH_CAP];
    if (!pp_name_ok(app_name) || !out || cap == 0)
        return PP_EINVAL;
    buffer[0] = 0;
    pp_append(buffer, sizeof(buffer), "/home/user/.local/share/");
    pp_append(buffer, sizeof(buffer), app_name);
    if (pp_len(buffer) + 1 > cap)
        return PP_EINVAL;
    pp_copy(out, cap, buffer);
    return 0;
}

int zd_pp_install_dir(const char *app_name, const char *version, char *out,
                      uint32_t cap) {
    char buffer[ZD_PP_PATH_CAP];
    if (!pp_name_ok(app_name) || !version || !version[0] || !out || cap == 0)
        return PP_EINVAL;
    buffer[0] = 0;
    pp_append(buffer, sizeof(buffer), "/opt/zeroos/");
    pp_append(buffer, sizeof(buffer), app_name);
    pp_append(buffer, sizeof(buffer), "/");
    pp_append(buffer, sizeof(buffer), version);
    if (pp_len(buffer) + 1 > cap)
        return PP_EINVAL;
    pp_copy(out, cap, buffer);
    return 0;
}

enum zd_pp_path_class zd_pp_classify_path(const char *app_name,
                                          const char *path) {
    char prefix[ZD_PP_PATH_CAP];
    if (!pp_name_ok(app_name) || !path || path[0] != '/')
        return ZD_PP_PATH_FORBIDDEN;
    /* Reject traversal anywhere in the path. */
    {
        uint32_t i = 0;
        while (path[i]) {
            if (path[i] == '.' && path[i + 1] == '.')
                return ZD_PP_PATH_FORBIDDEN;
            ++i;
        }
    }
    /* Install tree: /opt/zeroos/<app>/... — executable and resource files
     * live here and are read-only at runtime. */
    prefix[0] = 0;
    pp_append(prefix, sizeof(prefix), "/opt/zeroos/");
    pp_append(prefix, sizeof(prefix), app_name);
    {
        uint32_t n = pp_len(prefix);
        char exact[ZD_PP_PATH_CAP];
        pp_copy(exact, sizeof(exact), prefix);
        pp_append(exact, sizeof(exact), "/");
        if (pp_prefix(path, exact)) {
            const char *rest = path + pp_len(exact);
            uint32_t r = 0;
            /* /opt/zeroos/<app>/<version>/bin/<exe> is executable; any other
             * file in the install tree is an immutable resource. */
            while (rest[r]) {
                if (rest[r] == '/' &&
                    pp_prefix(rest + r + 1, "bin/"))
                    return ZD_PP_PATH_EXEC;
                ++r;
            }
            return ZD_PP_PATH_RESOURCE;
        }
        /* The install root itself (no trailing path) is not a file. */
        if (((uint32_t)pp_len(path) == n) && pp_prefix(path, prefix))
            return ZD_PP_PATH_FORBIDDEN;
    }
    /* Writable data: /home/user/.local/share/<app>/... */
    prefix[0] = 0;
    pp_append(prefix, sizeof(prefix), "/home/user/.local/share/");
    pp_append(prefix, sizeof(prefix), app_name);
    {
        char exact[ZD_PP_PATH_CAP];
        pp_copy(exact, sizeof(exact), prefix);
        pp_append(exact, sizeof(exact), "/");
        if (pp_prefix(path, exact))
            return ZD_PP_PATH_DATA;
    }
    return ZD_PP_PATH_FORBIDDEN;
}

int zd_pp_path_writable(const char *app_name, const char *path) {
    return zd_pp_classify_path(app_name, path) == ZD_PP_PATH_DATA;
}

/* ---- installed app table ---- */

static int app_index(const struct zd_pkg_policy *pp, const char *name) {
    uint32_t i;
    for (i = 0; i < ZD_PP_MAX_APPS; ++i)
        if (pp->apps[i].in_use && pp_eq(pp->apps[i].name, name))
            return (int)i;
    return PP_EPERM;
}

static int add_app_record(struct zd_pkg_policy *pp,
                          const struct zd_pp_identity *identity,
                          uint32_t requested_permissions,
                          uint64_t now_ns, int reattach) {
    uint32_t i;
    int free_slot = -1;
    (void)now_ns;
    if (!pp || !identity || !zd_pp_identity_valid(identity))
        return PP_EINVAL;
    if (app_index(pp, identity->name) >= 0)
        return PP_EBUSY;
    for (i = 0; i < ZD_PP_MAX_APPS; ++i) {
        if (!pp->apps[i].in_use) {
            free_slot = (int)i;
            break;
        }
    }
    if (free_slot < 0)
        return PP_ENOSPC;
    {
        struct zd_pp_app *app = &pp->apps[free_slot];
        uint32_t g = 0;
        app->in_use = 1;
        pp_copy(app->name, ZD_PP_APP_NAME, identity->name);
        pp_copy(app->publisher, ZD_PP_APP_NAME, identity->publisher);
        app->version = identity->version;
        app->version_code = identity->version_code;
        app->requested_permissions = requested_permissions &
                                     ZD_PP_PERM_ALL;
        app->granted_permissions = 0;
        app->data_present = 0;
        app->data_bytes = 0;
        if (zd_pp_data_dir(app->name, app->data_dir, ZD_PP_PATH_CAP) != 0) {
            app->in_use = 0;
            return PP_EINVAL;
        }
        /* Re-install re-attaches orphaned data for the same app identity. */
        for (g = 0; g < ZD_PP_MAX_ORPHANS; ++g) {
            if (pp->orphans[g].in_use &&
                pp_eq(pp->orphans[g].name, app->name)) {
                app->data_present = 1;
                app->data_bytes = pp->orphans[g].data_bytes;
                pp->orphans[g].in_use = 0;
                if (reattach)
                    ++pp->stats.orphans_reattached;
            }
        }
    }
    return 0;
}

int zd_pp_install_app(struct zd_pkg_policy *pp,
                      const struct zd_pp_identity *identity,
                      uint32_t requested_permissions) {
    return add_app_record(pp, identity, requested_permissions, 0, 1);
}

int zd_pp_permission_grant(struct zd_pkg_policy *pp, const char *app_name,
                           enum zd_pp_perm perm, uint32_t allow) {
    int idx;
    uint32_t bit;
    if (!pp || !pp_name_ok(app_name) || (int)perm < 0 ||
        (int)perm >= (int)ZD_PP_PERM_COUNT)
        return PP_EINVAL;
    idx = app_index(pp, app_name);
    if (idx < 0)
        return PP_ENOENT;
    bit = ZD_PP_PERM_BIT(perm);
    if (allow) {
        /* A permission the app did not request can never be granted:
         * default deny, no privilege widening after install. */
        if (!(pp->apps[idx].requested_permissions & bit)) {
            ++pp->stats.permissions_denied;
            return PP_EPERM;
        }
        pp->apps[idx].granted_permissions |= bit;
        ++pp->stats.permissions_granted;
    } else {
        pp->apps[idx].granted_permissions &= ~bit;
    }
    return 0;
}

int zd_pp_permission_check(const struct zd_pkg_policy *pp,
                           const char *app_name, enum zd_pp_perm perm) {
    int idx;
    if (!pp || !pp_name_ok(app_name) || (int)perm < 0 ||
        (int)perm >= (int)ZD_PP_PERM_COUNT)
        return 0;
    idx = app_index(pp, app_name);
    if (idx < 0)
        return 0;
    return (pp->apps[idx].granted_permissions & ZD_PP_PERM_BIT(perm)) ? 1 : 0;
}

uint32_t zd_pp_granted_permissions(const struct zd_pkg_policy *pp,
                                   const char *app_name) {
    int idx;
    if (!pp || !pp_name_ok(app_name))
        return 0;
    idx = app_index(pp, app_name);
    return idx < 0 ? 0U : pp->apps[idx].granted_permissions;
}

/* ---- orphaned data ---- */

static void orphan_insert(struct zd_pkg_policy *pp, const char *name,
                          uint32_t data_bytes, uint64_t now_ns) {
    uint32_t i;
    for (i = 0; i < ZD_PP_MAX_ORPHANS; ++i) {
        if (!pp->orphans[i].in_use) {
            pp->orphans[i].in_use = 1;
            pp_copy(pp->orphans[i].name, ZD_PP_APP_NAME, name);
            pp->orphans[i].data_bytes = data_bytes;
            pp->orphans[i].since_ns = now_ns;
            return;
        }
    }
    /* Table full: the oldest orphan is replaced so the policy stays
     * bounded (its data is treated as expired). */
    {
        uint32_t oldest = 0;
        for (i = 1; i < ZD_PP_MAX_ORPHANS; ++i)
            if (pp->orphans[i].since_ns < pp->orphans[oldest].since_ns)
                oldest = i;
        pp_copy(pp->orphans[oldest].name, ZD_PP_APP_NAME, name);
        pp->orphans[oldest].data_bytes = data_bytes;
        pp->orphans[oldest].since_ns = now_ns;
        ++pp->stats.orphans_swept;
    }
}

int zd_pp_uninstall(struct zd_pkg_policy *pp, const char *app_name,
                    uint32_t remove_data, uint64_t now_ns) {
    int idx;
    uint32_t i;
    if (!pp || !pp_name_ok(app_name))
        return PP_EINVAL;
    idx = app_index(pp, app_name);
    if (idx < 0)
        return PP_ENOENT;
    /* Purge cached artifacts owned by the app (reclaim cache bytes). */
    for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
        if (pp->cache[i].in_use && pp_eq(pp->cache[i].owner, app_name)) {
            if (pp->cache_bytes >= pp->cache[i].bytes)
                pp->cache_bytes -= pp->cache[i].bytes;
            else
                pp->cache_bytes = 0;
            pp->cache[i].in_use = 0;
        }
    }
    /* Permissions and the app record are always cleared. */
    pp->apps[idx].granted_permissions = 0;
    pp->apps[idx].requested_permissions = 0;
    if (remove_data) {
        pp->stats.data_removed +=
            pp->apps[idx].data_present ? pp->apps[idx].data_bytes : 0U;
        pp->apps[idx].data_present = 0;
        pp->apps[idx].data_bytes = 0;
    } else if (pp->apps[idx].data_present) {
        orphan_insert(pp, app_name, pp->apps[idx].data_bytes, now_ns);
        ++pp->stats.data_retained;
    }
    pp->apps[idx].in_use = 0;
    pp->apps[idx].name[0] = 0;
    ++pp->stats.uninstalls;
    return 0;
}

uint32_t zd_pp_orphan_count(const struct zd_pkg_policy *pp) {
    uint32_t i, count = 0;
    if (!pp)
        return 0;
    for (i = 0; i < ZD_PP_MAX_ORPHANS; ++i)
        if (pp->orphans[i].in_use)
            ++count;
    return count;
}

int zd_pp_orphan_sweep(struct zd_pkg_policy *pp, uint64_t now_ns,
                       uint32_t *out_swept) {
    uint32_t i, swept = 0;
    if (!pp)
        return PP_EINVAL;
    for (i = 0; i < ZD_PP_MAX_ORPHANS; ++i) {
        if (!pp->orphans[i].in_use)
            continue;
        if (now_ns >= pp->orphans[i].since_ns &&
            now_ns - pp->orphans[i].since_ns >= ZD_PP_ORPHAN_GRACE_NS) {
            pp->orphans[i].in_use = 0;
            pp->orphans[i].name[0] = 0;
            ++swept;
        }
    }
    pp->stats.orphans_swept += swept;
    if (out_swept)
        *out_swept = swept;
    return 0;
}

/* ---- package cache GC ---- */

static void cache_release(struct zd_pkg_policy *pp, uint32_t index) {
    if (pp->cache_bytes >= pp->cache[index].bytes)
        pp->cache_bytes -= pp->cache[index].bytes;
    else
        pp->cache_bytes = 0;
    pp->cache[index].in_use = 0;
}

int zd_pp_cache_put(struct zd_pkg_policy *pp, const char *owner,
                    uint32_t key, uint64_t bytes, uint64_t now_ns) {
    uint32_t i;
    if (!pp || !pp_name_ok(owner) || key == 0 || bytes == 0)
        return PP_EINVAL;
    if (bytes > pp->cache_budget) {
        ++pp->stats.cache_refusals;
        return PP_ENOSPC;
    }
    /* Replace an existing entry for the same key in place. */
    for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
        if (pp->cache[i].in_use && pp->cache[i].key == key) {
            if (pp->cache_bytes >= pp->cache[i].bytes)
                pp->cache_bytes -= pp->cache[i].bytes;
            else
                pp->cache_bytes = 0;
            pp->cache[i].bytes = bytes;
            pp->cache[i].added_ns = now_ns;
            pp->cache[i].stamp = now_ns;
            pp->cache[i].in_use = 1;
            pp_copy(pp->cache[i].owner, ZD_PP_APP_NAME, owner);
            pp->cache_bytes += bytes;
            return 0;
        }
    }
    /* Evict LRU entries until the entry fits and a slot is free. */
    while (1) {
        uint32_t free_slot = ZD_PP_CACHE_SLOTS, victim = ZD_PP_CACHE_SLOTS;
        for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
            if (!pp->cache[i].in_use) {
                if (free_slot == ZD_PP_CACHE_SLOTS)
                    free_slot = i;
                continue;
            }
            if (victim == ZD_PP_CACHE_SLOTS ||
                pp->cache[i].stamp < pp->cache[victim].stamp)
                victim = i;
        }
        if (pp->cache_bytes + bytes <= pp->cache_budget &&
            free_slot != ZD_PP_CACHE_SLOTS) {
            struct zd_pp_cache_item *item = &pp->cache[free_slot];
            item->in_use = 1;
            pp_copy(item->owner, ZD_PP_APP_NAME, owner);
            item->key = key;
            item->bytes = bytes;
            item->added_ns = now_ns;
            item->stamp = now_ns;
            pp->cache_bytes += bytes;
            return 0;
        }
        if (victim == ZD_PP_CACHE_SLOTS)
            return PP_ENOSPC;
        cache_release(pp, victim);
        ++pp->stats.cache_evictions;
    }
}

int zd_pp_cache_get(struct zd_pkg_policy *pp, uint32_t key,
                    uint64_t *bytes_out) {
    uint32_t i;
    if (!pp || key == 0)
        return 0;
    for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
        if (pp->cache[i].in_use && pp->cache[i].key == key) {
            /* Refresh the LRU stamp monotonically. */
            uint32_t j;
            uint64_t max_stamp = pp->cache[i].stamp;
            for (j = 0; j < ZD_PP_CACHE_SLOTS; ++j)
                if (pp->cache[j].in_use && pp->cache[j].stamp > max_stamp)
                    max_stamp = pp->cache[j].stamp;
            pp->cache[i].stamp = max_stamp + 1ULL;
            if (bytes_out)
                *bytes_out = pp->cache[i].bytes;
            return 1;
        }
    }
    return 0;
}

int zd_pp_cache_gc(struct zd_pkg_policy *pp, uint64_t now_ns,
                   uint64_t *bytes_freed) {
    uint32_t i;
    uint64_t freed = 0;
    if (!pp)
        return PP_EINVAL;
    /* Expire entries older than the maximum age first. */
    for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
        if (!pp->cache[i].in_use)
            continue;
        if (now_ns >= pp->cache[i].added_ns &&
            now_ns - pp->cache[i].added_ns > pp->cache_max_age_ns) {
            freed += pp->cache[i].bytes;
            cache_release(pp, i);
            ++pp->stats.cache_expired;
        }
    }
    /* Then LRU-evict while over the byte budget. */
    while (pp->cache_bytes > pp->cache_budget) {
        uint32_t victim = ZD_PP_CACHE_SLOTS;
        for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
            if (!pp->cache[i].in_use)
                continue;
            if (victim == ZD_PP_CACHE_SLOTS ||
                pp->cache[i].stamp < pp->cache[victim].stamp)
                victim = i;
        }
        if (victim == ZD_PP_CACHE_SLOTS)
            break;
        freed += pp->cache[victim].bytes;
        cache_release(pp, victim);
        ++pp->stats.cache_evictions;
    }
    if (bytes_freed)
        *bytes_freed = freed;
    return 0;
}

int zd_pp_cache_purge_owner(struct zd_pkg_policy *pp, const char *owner) {
    uint32_t i, removed = 0;
    if (!pp || !pp_name_ok(owner))
        return PP_EINVAL;
    for (i = 0; i < ZD_PP_CACHE_SLOTS; ++i) {
        if (pp->cache[i].in_use && pp_eq(pp->cache[i].owner, owner)) {
            cache_release(pp, i);
            ++removed;
        }
    }
    return (int)removed;
}

/* ---- script privilege ---- */

int zd_pp_script_authorize(struct zd_pkg_policy *pp, const char *app_name,
                           uint32_t declared_mask, uint32_t requested_mask,
                           uint32_t *granted_mask) {
    uint32_t allowed;
    if (!pp || !pp_name_ok(app_name))
        return PP_EINVAL;
    if (declared_mask & ~((1u << ZD_PP_SCRIPT_PRIV_COUNT) - 1u))
        return PP_EINVAL;
    if (requested_mask & ~((1u << ZD_PP_SCRIPT_PRIV_COUNT) - 1u))
        return PP_EINVAL;
    allowed = declared_mask & ZD_PP_SCRIPT_ALLOWED_MASK;
    /* Any request the package cannot be granted (unprivileged allow-list or
     * undeclared) denies the entire script: no partial escalation, and a
     * script can never acquire a privilege it did not declare. */
    if (requested_mask & ~allowed) {
        ++pp->stats.script_denied;
        return PP_EPERM;
    }
    if (pp->tx.active)
        pp->tx.script_mask |= requested_mask;
    ++pp->stats.script_allowed;
    if (granted_mask)
        *granted_mask = requested_mask;
    return 0;
}

int zd_pp_script_tick(struct zd_pkg_policy *pp, uint32_t ticks) {
    if (!pp)
        return PP_EINVAL;
    if (!pp->tx.active) {
        /* Outside a package transaction scripts have no install budget:
         * they are not run at all. */
        ++pp->stats.script_denied;
        return PP_EPERM;
    }
    if (ticks > ZD_PP_MAX_SCRIPT_TICKS -
                    (pp->tx.script_ticks > ZD_PP_MAX_SCRIPT_TICKS
                         ? ZD_PP_MAX_SCRIPT_TICKS
                         : pp->tx.script_ticks)) {
        ++pp->stats.limits_rejected;
        return PP_EBUSY;
    }
    pp->tx.script_ticks += ticks;
    return 0;
}

/* ---- install limits and transaction ---- */

int zd_pp_check_install_limits(struct zd_pkg_policy *pp,
                               const struct zd_pp_identity *identity,
                               uint64_t declared_bytes,
                               uint32_t declared_files) {
    if (!pp)
        return PP_EINVAL;
    if (!zd_pp_identity_valid(identity))
        return PP_EINVAL;
    if (declared_bytes == 0 ||
        declared_bytes > ZD_PP_MAX_INSTALL_BYTES ||
        declared_files == 0 ||
        declared_files > ZD_PP_MAX_INSTALL_FILES) {
        ++pp->stats.limits_rejected;
        return PP_ENOSPC;
    }
    return 0;
}

int zd_pp_install_begin(struct zd_pkg_policy *pp,
                        const struct zd_pp_identity *identity,
                        uint32_t requested_permissions,
                        uint32_t *out_tx_id) {
    int rc;
    if (!pp || !identity)
        return PP_EINVAL;
    if (pp->tx.active)
        return PP_EBUSY;
    if (requested_permissions & ~ZD_PP_PERM_ALL) {
        ++pp->stats.limits_rejected;
        return PP_EINVAL;
    }
    rc = zd_pp_check_install_limits(pp, identity, 1, 1);
    if (rc != 0)
        return rc;
    if (app_index(pp, identity->name) >= 0)
        return PP_EBUSY;
    pp->tx.active = 1;
    pp->tx.id = ++pp->tx.next_id;
    if (pp->tx.id == 0)
        pp->tx.id = ++pp->tx.next_id;
    pp_copy(pp->tx.name, ZD_PP_APP_NAME, identity->name);
    pp_copy(pp->tx.publisher, ZD_PP_APP_NAME, identity->publisher);
    pp->tx.version = identity->version;
    pp->tx.version_code = identity->version_code;
    {
        uint32_t i;
        for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
            pp->tx.digest[i] = identity->digest[i];
    }
    pp->tx.requested_permissions = requested_permissions;
    pp->tx.accounted_bytes = 0;
    pp->tx.accounted_files = 0;
    pp->tx.script_ticks = 0;
    pp->tx.script_mask = 0;
    if (out_tx_id)
        *out_tx_id = pp->tx.id;
    return 0;
}

int zd_pp_install_account(struct zd_pkg_policy *pp, uint32_t tx_id,
                          uint64_t bytes, uint32_t files) {
    if (!pp || tx_id == 0)
        return PP_EINVAL;
    if (!pp->tx.active || pp->tx.id != tx_id)
        return PP_ENOENT;
    if (bytes > ZD_PP_MAX_INSTALL_BYTES - pp->tx.accounted_bytes ||
        files > ZD_PP_MAX_INSTALL_FILES - pp->tx.accounted_files) {
        /* Exceeding the install-time limits aborts the transaction. */
        ++pp->stats.limits_rejected;
        pp->tx.active = 0;
        pp->tx.id = 0;
        return PP_ENOSPC;
    }
    pp->tx.accounted_bytes += bytes;
    pp->tx.accounted_files += files;
    return 0;
}

int zd_pp_install_finish(struct zd_pkg_policy *pp, uint32_t tx_id) {
    struct zd_pp_identity identity;
    int rc;
    if (!pp || tx_id == 0)
        return PP_EINVAL;
    if (!pp->tx.active || pp->tx.id != tx_id)
        return PP_ENOENT;
    pp->tx.active = 0;
    pp->tx.id = 0;
    identity.name[0] = 0;
    pp_copy(identity.name, ZD_PP_APP_NAME, pp->tx.name);
    identity.publisher[0] = 0;
    pp_copy(identity.publisher, ZD_PP_APP_NAME, pp->tx.publisher);
    identity.version = pp->tx.version;
    identity.version_code = pp->tx.version_code;
    {
        uint32_t i;
        for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
            identity.digest[i] = pp->tx.digest[i];
    }
    rc = add_app_record(pp, &identity, pp->tx.requested_permissions, 0, 1);
    if (rc != 0)
        return rc;
    ++pp->stats.installs;
    return 0;
}

int zd_pp_install_abort(struct zd_pkg_policy *pp, uint32_t tx_id) {
    if (!pp || tx_id == 0)
        return PP_EINVAL;
    if (!pp->tx.active || pp->tx.id != tx_id)
        return PP_ENOENT;
    pp->tx.active = 0;
    pp->tx.id = 0;
    return 0;
}

int zd_pp_install_active(const struct zd_pkg_policy *pp, uint32_t *tx_id) {
    if (!pp)
        return 0;
    if (!pp->tx.active)
        return 0;
    if (tx_id)
        *tx_id = pp->tx.id;
    return 1;
}
