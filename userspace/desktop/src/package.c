#include <zeroos/desktop/package.h>
#include "crypto.h"

static const uint8_t manifest_domain[] = "ZEROOS-PKG-MANIFEST-V1";

enum { ZP_DOMAIN_LEN = sizeof(manifest_domain) - 1u };

static void zp_zero(void *p, uint32_t n) {
    uint8_t *b = p;
    uint32_t i;
    for (i = 0; i < n; ++i)
        b[i] = 0;
}

static int zp_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return a == b;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == 0 && b[i] == 0;
}

/* Hash comparisons are over public package metadata, but remain constant
 * time so callers cannot accidentally use this helper as a prefix test. */
static int zp_memeq(const uint8_t *a, const uint8_t *b, uint32_t len) {
    uint8_t diff = 0;
    uint32_t i;
    if (!a || !b)
        return 0;
    for (i = 0; i < len; ++i)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static int zp_bounded_len(const char *s, uint32_t cap, uint32_t *len_out) {
    uint32_t i;
    if (!s || !len_out)
        return -22;
    for (i = 0; i < cap; ++i) {
        if (s[i] == 0) {
            *len_out = i;
            return 0;
        }
    }
    return -22;
}

static int zp_name_valid(const char *name, uint32_t cap, uint32_t *len_out) {
    uint32_t i, len;
    if (zp_bounded_len(name, cap, &len) < 0 || len == 0)
        return -22;
    for (i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '+' || c == '-'))
            return -22;
    }
    *len_out = len;
    return 0;
}

static int zp_version_valid(const char *version, uint32_t cap,
                            uint32_t *len_out) {
    uint32_t len;
    if (zp_bounded_len(version, cap, &len) < 0 || len == 0)
        return -22;
    *len_out = len;
    return 0;
}

static int zp_manifest_shape(const struct zd_pkg_record *pkg,
                             uint32_t *name_len, uint32_t *version_len,
                             uint32_t dep_lens[ZD_PKG_DEPS_MAX],
                             uint32_t *needed_out) {
    uint32_t i, needed;

    if (!pkg || !name_len || !version_len || !dep_lens || !needed_out ||
        pkg->dep_count > ZD_PKG_DEPS_MAX || pkg->version_code == 0 ||
        pkg->installed_bytes == 0 || pkg->file_count == 0)
        return -22;
    if (zp_name_valid(pkg->name, sizeof(pkg->name), name_len) < 0 ||
        zp_version_valid(pkg->version, sizeof(pkg->version), version_len) < 0)
        return -22;

    needed = ZP_DOMAIN_LEN + 1u + *name_len + 1u + *version_len +
             4u + 4u + 4u + 1u + ZD_PKG_HASH_LEN;
    for (i = 0; i < pkg->dep_count; ++i) {
        uint32_t j;
        if (zp_name_valid(pkg->deps[i].name, sizeof(pkg->deps[i].name),
                          &dep_lens[i]) < 0 ||
            zp_eq(pkg->deps[i].name, pkg->name))
            return -22;
        needed += 1u + dep_lens[i] + 4u;
        for (j = 0; j < i; ++j)
            if (zp_eq(pkg->deps[i].name, pkg->deps[j].name))
                return -22; /* duplicate dependencies are ambiguous policy */
    }
    for (; i < ZD_PKG_DEPS_MAX; ++i)
        dep_lens[i] = 0;
    if (needed > ZD_PKG_MANIFEST_MAX)
        return -28;
    *needed_out = needed;
    return 0;
}

static void zp_put_u32le(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}

int zd_pkg_manifest_encode(const struct zd_pkg_record *pkg, uint8_t *out,
                           uint32_t out_cap, uint32_t *out_len) {
    uint32_t name_len, version_len, dep_lens[ZD_PKG_DEPS_MAX];
    uint32_t needed, pos = 0, i;
    int rc;

    if (out_len)
        *out_len = 0;
    if (!pkg || !out || !out_len)
        return -22;
    rc = zp_manifest_shape(pkg, &name_len, &version_len, dep_lens, &needed);
    if (rc < 0)
        return rc;
    if (out_cap < needed)
        return -28;

    for (i = 0; i < ZP_DOMAIN_LEN; ++i)
        out[pos++] = manifest_domain[i];
    out[pos++] = (uint8_t)name_len;
    for (i = 0; i < name_len; ++i)
        out[pos++] = (uint8_t)pkg->name[i];
    out[pos++] = (uint8_t)version_len;
    for (i = 0; i < version_len; ++i)
        out[pos++] = (uint8_t)pkg->version[i];
    zp_put_u32le(out + pos, pkg->version_code); pos += 4;
    zp_put_u32le(out + pos, pkg->installed_bytes); pos += 4;
    zp_put_u32le(out + pos, pkg->file_count); pos += 4;
    out[pos++] = (uint8_t)pkg->dep_count;
    for (i = 0; i < pkg->dep_count; ++i) {
        uint32_t j;
        out[pos++] = (uint8_t)dep_lens[i];
        for (j = 0; j < dep_lens[i]; ++j)
            out[pos++] = (uint8_t)pkg->deps[i].name[j];
        zp_put_u32le(out + pos, pkg->deps[i].min_version_code); pos += 4;
    }
    for (i = 0; i < ZD_PKG_HASH_LEN; ++i)
        out[pos++] = pkg->hash[i];

    if (pos != needed)
        return -22; /* internal layout drift: do not sign partial data */
    *out_len = pos;
    return 0;
}

int zd_pkg_trust_add_key(struct zd_pkg_manager *pm, const uint8_t public_key[32]) {
    uint32_t i;
    if (!pm || !public_key)
        return -22;
    if (!zeroos_ed25519_public_key_valid(public_key))
        return -22;
    for (i = 0; i < pm->trust_key_count && i < ZD_PKG_TRUST_KEYS_MAX; ++i)
        if (zp_memeq(pm->trust_keys[i], public_key, 32))
            return 0;
    if (pm->trust_key_count >= ZD_PKG_TRUST_KEYS_MAX)
        return -28;
    for (i = 0; i < 32; ++i)
        pm->trust_keys[pm->trust_key_count][i] = public_key[i];
    pm->trust_key_count++;
    return 0;
}

void zd_pkg_init(struct zd_pkg_manager *pm) {
    if (pm)
        zp_zero(pm, (uint32_t)sizeof(*pm));
}

int zd_pkg_repo_add(struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg) {
    uint8_t manifest[ZD_PKG_MANIFEST_MAX];
    uint32_t manifest_len;
    int rc;
    if (!pm || !pkg)
        return -22;
    rc = zd_pkg_manifest_encode(pkg, manifest, sizeof(manifest), &manifest_len);
    zp_zero(manifest, sizeof(manifest));
    if (rc < 0)
        return rc;

    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->repo[i].state != ZD_PKG_EMPTY &&
            zp_eq(pm->repo[i].name, pkg->name)) {
            pm->repo[i] = *pkg;
            pm->repo[i].state = ZD_PKG_AVAILABLE;
            pm->repo[i].verified = 0;
            pm->repo[i].quarantined = 0;
            return 0;
        }
    }
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->repo[i].state == ZD_PKG_EMPTY) {
            pm->repo[i] = *pkg;
            pm->repo[i].state = ZD_PKG_AVAILABLE;
            pm->repo[i].verified = 0;
            pm->repo[i].quarantined = 0;
            return 0;
        }
    }
    return -28;
}

const struct zd_pkg_record *zd_pkg_find_installed(const struct zd_pkg_manager *pm,
                                                   const char *name) {
    if (!pm || !name)
        return 0;
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i)
        if (pm->installed[i].state == ZD_PKG_INSTALLED &&
            zp_eq(pm->installed[i].name, name))
            return &pm->installed[i];
    return 0;
}

const struct zd_pkg_record *zd_pkg_find_repo(const struct zd_pkg_manager *pm,
                                              const char *name) {
    if (!pm || !name)
        return 0;
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i)
        if (pm->repo[i].state != ZD_PKG_EMPTY &&
            zp_eq(pm->repo[i].name, name))
            return &pm->repo[i];
    return 0;
}

int zd_pkg_resolve_deps(const struct zd_pkg_manager *pm,
                        const struct zd_pkg_record *pkg) {
    uint32_t name_len, version_len, dep_lens[ZD_PKG_DEPS_MAX], needed;
    if (!pm || !pkg ||
        zp_manifest_shape(pkg, &name_len, &version_len, dep_lens,
                          &needed) < 0)
        return -22;
    for (uint32_t d = 0; d < pkg->dep_count; ++d) {
        const struct zd_pkg_dep *dep = &pkg->deps[d];
        const struct zd_pkg_record *inst = zd_pkg_find_installed(pm, dep->name);
        if (!inst || inst->version_code < dep->min_version_code)
            return -2;
    }
    return 0;
}

static int zp_signature_valid(const struct zd_pkg_manager *pm,
                              const struct zd_pkg_record *pkg) {
    uint8_t manifest[ZD_PKG_MANIFEST_MAX];
    uint32_t manifest_len = 0, i;
    int valid = 0;

    if (!pm || !pkg || pm->trust_key_count == 0 ||
        pm->trust_key_count > ZD_PKG_TRUST_KEYS_MAX)
        return 0;
    if (zd_pkg_manifest_encode(pkg, manifest, sizeof(manifest),
                               &manifest_len) < 0)
        return 0;
    for (i = 0; i < pm->trust_key_count; ++i) {
        if (zeroos_ed25519_verify(pkg->signature, manifest, manifest_len,
                                  pm->trust_keys[i]) == ZCRYPTO_OK) {
            valid = 1;
            break;
        }
    }
    zp_zero(manifest, sizeof(manifest));
    return valid;
}

static void zp_quarantine(struct zd_pkg_manager *pm, const char *name) {
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->repo[i].state == ZD_PKG_AVAILABLE &&
            zp_eq(pm->repo[i].name, name)) {
            pm->repo[i].quarantined = 1;
            pm->repo[i].verified = 0;
            pm->repo[i].state = ZD_PKG_QUARANTINED;
            pm->stats.quarantined_count++;
            return;
        }
    }
}

static int zp_auth_candidate(struct zd_pkg_manager *pm,
                             const struct zd_pkg_record *pkg,
                             const uint8_t *expected_hash) {
    if (!expected_hash || !zp_memeq(pkg->hash, expected_hash,
                                    ZD_PKG_HASH_LEN) ||
        !zp_signature_valid(pm, pkg)) {
        pm->stats.verification_failures++;
        zp_quarantine(pm, pkg->name);
        return -3;
    }
    return 0;
}

int zd_pkg_install(struct zd_pkg_manager *pm, const char *name,
                   const uint8_t *expected_hash) {
    const struct zd_pkg_record *repo_pkg;
    int rc;
    if (!pm || !name)
        return -22;
    repo_pkg = zd_pkg_find_repo(pm, name);
    if (!repo_pkg)
        return -2;
    if (repo_pkg->state != ZD_PKG_AVAILABLE || repo_pkg->quarantined)
        return -3;
    if (zd_pkg_find_installed(pm, name))
        return -16;

    rc = zp_auth_candidate(pm, repo_pkg, expected_hash);
    if (rc < 0)
        return rc;
    if (zd_pkg_resolve_deps(pm, repo_pkg) != 0) {
        pm->stats.dep_failures++;
        return -2;
    }
    if (repo_pkg->installed_bytes > 0xffffffffu - pm->total_installed_bytes)
        return -28;

    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->installed[i].state == ZD_PKG_EMPTY) {
            pm->installed[i] = *repo_pkg;
            pm->installed[i].state = ZD_PKG_INSTALLED;
            pm->installed[i].verified = 1;
            pm->installed[i].quarantined = 0;
            pm->total_installed_bytes += repo_pkg->installed_bytes;
            pm->stats.installed++;
            return 0;
        }
    }
    return -28;
}

int zd_pkg_upgrade(struct zd_pkg_manager *pm, const char *name,
                   const uint8_t *expected_hash) {
    struct zd_pkg_record *inst = 0;
    const struct zd_pkg_record *repo_pkg;
    uint32_t index, total_base, cache_base;
    int rc;
    if (!pm || !name)
        return -22;
    for (index = 0; index < ZD_PKG_MAX; ++index) {
        if (pm->installed[index].state == ZD_PKG_INSTALLED &&
            zp_eq(pm->installed[index].name, name)) {
            inst = &pm->installed[index];
            break;
        }
    }
    if (!inst)
        return -2;
    repo_pkg = zd_pkg_find_repo(pm, name);
    if (!repo_pkg || repo_pkg->state != ZD_PKG_AVAILABLE ||
        repo_pkg->quarantined)
        return -2;
    if (repo_pkg->version_code <= inst->version_code)
        return -1;

    rc = zp_auth_candidate(pm, repo_pkg, expected_hash);
    if (rc < 0)
        return rc;
    if (zd_pkg_resolve_deps(pm, repo_pkg) != 0) {
        pm->stats.dep_failures++;
        return -2;
    }
    if (pm->total_installed_bytes < inst->installed_bytes)
        return -22; /* corrupted accounting: refuse any partial mutation */
    total_base = pm->total_installed_bytes - inst->installed_bytes;
    if (repo_pkg->installed_bytes > 0xffffffffu - total_base)
        return -28;

    cache_base = pm->offline_cache_bytes;
    if (pm->rollback_valid[index]) {
        if (cache_base < pm->rollback[index].installed_bytes)
            return -22;
        cache_base -= pm->rollback[index].installed_bytes;
    }
    if (inst->installed_bytes > 0xffffffffu - cache_base)
        return -28;

    /* Preserve exactly one previous version per installed package. All
     * accounting checks finish before the active record is replaced. */
    pm->rollback[index] = *inst;
    pm->rollback[index].state = ZD_PKG_INSTALLED;
    pm->rollback[index].verified = 1;
    pm->rollback[index].quarantined = 0;
    pm->rollback_valid[index] = 1;
    pm->offline_cache_bytes = cache_base + inst->installed_bytes;
    pm->total_installed_bytes = total_base + repo_pkg->installed_bytes;
    *inst = *repo_pkg;
    inst->state = ZD_PKG_INSTALLED;
    inst->verified = 1;
    inst->quarantined = 0;
    pm->stats.upgraded++;
    return 0;
}

int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name) {
    uint32_t i;
    if (!pm || !name)
        return -22;

    for (i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->installed[i].state == ZD_PKG_INSTALLED &&
            !zp_eq(pm->installed[i].name, name)) {
            for (uint32_t d = 0; d < pm->installed[i].dep_count; ++d)
                if (zp_eq(pm->installed[i].deps[d].name, name))
                    return -16;
        }
        if (pm->rollback_valid[i] &&
            pm->rollback[i].state == ZD_PKG_INSTALLED &&
            !zp_eq(pm->rollback[i].name, name)) {
            for (uint32_t d = 0; d < pm->rollback[i].dep_count; ++d)
                if (zp_eq(pm->rollback[i].deps[d].name, name))
                    return -16;
        }
    }
    for (i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->installed[i].state == ZD_PKG_INSTALLED &&
            zp_eq(pm->installed[i].name, name)) {
            uint32_t cache_bytes = pm->rollback_valid[i]
                                       ? pm->rollback[i].installed_bytes : 0;
            if (pm->total_installed_bytes < pm->installed[i].installed_bytes ||
                pm->offline_cache_bytes < cache_bytes)
                return -22;
            pm->total_installed_bytes -= pm->installed[i].installed_bytes;
            pm->offline_cache_bytes -= cache_bytes;
            zp_zero(&pm->rollback[i], (uint32_t)sizeof(pm->rollback[i]));
            pm->rollback_valid[i] = 0;
            zp_zero(&pm->installed[i], (uint32_t)sizeof(pm->installed[i]));
            pm->stats.uninstalled++;
            return 0;
        }
    }
    return -2;
}

int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name) {
    uint32_t i;
    if (!pm || !name)
        return -22;
    for (i = 0; i < ZD_PKG_MAX; ++i) {
        struct zd_pkg_record *inst = &pm->installed[i];
        uint32_t cached_bytes, total_base;
        if (inst->state != ZD_PKG_INSTALLED || !zp_eq(inst->name, name))
            continue;
        if (!pm->rollback_valid[i])
            return -2;
        if (zd_pkg_resolve_deps(pm, &pm->rollback[i]) != 0) {
            pm->stats.dep_failures++;
            return -2;
        }
        cached_bytes = pm->rollback[i].installed_bytes;
        if (pm->total_installed_bytes < inst->installed_bytes ||
            pm->offline_cache_bytes < cached_bytes)
            return -22;
        total_base = pm->total_installed_bytes - inst->installed_bytes;
        if (cached_bytes > 0xffffffffu - total_base)
            return -28;

        pm->total_installed_bytes = total_base + cached_bytes;
        pm->offline_cache_bytes -= cached_bytes;
        *inst = pm->rollback[i];
        inst->state = ZD_PKG_INSTALLED;
        inst->verified = 1;
        inst->quarantined = 0;
        zp_zero(&pm->rollback[i], (uint32_t)sizeof(pm->rollback[i]));
        pm->rollback_valid[i] = 0;
        pm->stats.rollbacks++;
        return 0;
    }
    return -2;
}
