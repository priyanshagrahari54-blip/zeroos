#include <zeroos/desktop/package.h>

/* Syscall errno subset used by the package manager. Kept local so this
 * module stays a freestanding, libc-free host/guest shared core. */
#define ZP_EINVAL (-22)
#define ZP_ENOENT (-2)
#define ZP_EVERIFY (-3)
#define ZP_EBUSY (-16)
#define ZP_ENOSPC (-28)

#define ZP_CACHE_SLOTS (ZD_PKG_MAX * ZD_PKG_CACHE_DEPTH)

/* ---- Small freestanding helpers ---------------------------------------- */

static int zp_eq(const char *a, const char *b) {
    if (!a || !b)
        return 0;
    for (uint32_t i = 0; a[i] || b[i]; ++i) {
        if (a[i] != b[i])
            return 0;
        if (i > ZD_PKG_NAME_MAX * 4U)
            return 0;
    }
    return 1;
}

/* Non-empty, NUL-terminated within cap bytes. */
static int zp_name_valid(const char *s, uint32_t cap) {
    if (!s)
        return 0;
    for (uint32_t i = 0; i < cap; ++i)
        if (s[i] == 0)
            return i > 0;
    return 0;
}

/* Constant-time comparison over the fixed digest width. */
static int zp_hash_eq(const uint8_t *a, const uint8_t *b) {
    uint8_t diff = 0;
    for (uint32_t i = 0; i < ZD_PKG_HASH_LEN; ++i)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static int zp_hash_nonzero(const uint8_t *hash) {
    uint8_t acc = 0;
    for (uint32_t i = 0; i < ZD_PKG_HASH_LEN; ++i)
        acc |= hash[i];
    return acc != 0;
}

static void zp_clear(void *memory, uint32_t length) {
    uint8_t *bytes = (uint8_t *)memory;
    for (uint32_t i = 0; i < length; ++i)
        bytes[i] = 0;
}

/* A package record is admissible only when its identity is complete: a
 * terminated non-empty name and version, a non-zero version code, a
 * non-zero digest, and a well-formed dependency list with no self or
 * duplicate entries. */
static int zp_record_valid(const struct zd_pkg_record *rec) {
    if (!rec)
        return 0;
    if (!zp_name_valid(rec->name, ZD_PKG_NAME_MAX))
        return 0;
    if (!zp_name_valid(rec->version, ZD_PKG_VER_MAX))
        return 0;
    if (rec->version_code == 0 || !zp_hash_nonzero(rec->hash))
        return 0;
    if (rec->dep_count > ZD_PKG_DEPS_MAX)
        return 0;
    for (uint32_t i = 0; i < rec->dep_count; ++i) {
        const struct zd_pkg_dep *dep = &rec->deps[i];
        if (!zp_name_valid(dep->name, ZD_PKG_NAME_MAX))
            return 0;
        if (zp_eq(dep->name, rec->name))
            return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (zp_eq(rec->deps[j].name, dep->name))
                return 0;
    }
    return 1;
}

static int zp_installed_index(const struct zd_pkg_manager *pm, const char *name) {
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->installed[i].state == ZD_PKG_INSTALLED &&
            zp_eq(pm->installed[i].name, name))
            return (int)i;
    }
    return -1;
}

static int zp_installed_empty_index(const struct zd_pkg_manager *pm) {
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i)
        if (pm->installed[i].state == ZD_PKG_EMPTY)
            return (int)i;
    return -1;
}

static int zp_repo_index(const struct zd_pkg_manager *pm, const char *name) {
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        if (pm->repo[i].state != ZD_PKG_EMPTY && zp_eq(pm->repo[i].name, name))
            return (int)i;
    }
    return -1;
}

static int zp_repo_record_quarantined(const struct zd_pkg_record *record) {
    return record->quarantined != 0 || record->state == ZD_PKG_QUARANTINED;
}

/* Record a package lifecycle decision in the bound trust audit chain. A
 * full audit table never reverses the decision (the decision already
 * happened), but the absence of a record is visible in
 * trust->stats.audit_rejects; callers that care can check the chain length.
 * When no trust store is bound this is a no-op. */
static void zp_audit(struct zd_pkg_manager *pm, int event,
                     uint32_t sequence, const struct zd_pkg_record *pkg) {
    if (!pm->trust || !pkg)
        return;
    uint8_t kid[ZD_TRUST_KEY_ID_LEN];
    for (uint32_t i = 0; i < ZD_TRUST_KEY_ID_LEN; ++i)
        kid[i] = 0;
    (void)zd_trust_audit_append_event(pm->trust, event, kid, sequence,
                                      pkg->hash);
}

/* Move a repository record into quarantine. verification_failures counts
 * every rejected verification; quarantined_count counts records transitioned
 * into quarantine so a blocked repeat attempt cannot inflate it. */
static void zp_quarantine(struct zd_pkg_manager *pm, uint32_t repo_slot) {
    struct zd_pkg_record *record = &pm->repo[repo_slot];
    if (!record->quarantined || record->state != ZD_PKG_QUARANTINED) {
        record->quarantined = 1;
        record->state = ZD_PKG_QUARANTINED;
        record->verified = 0;
        pm->stats.quarantined_count++;
        zp_audit(pm, ZD_TRUST_EV_QUARANTINE, record->version_code, record);
    }
    pm->stats.verification_failures++;
}

/* ---- Offline cache ------------------------------------------------------ */

static void zp_cache_release(struct zd_pkg_manager *pm, uint32_t index) {
    struct zd_pkg_cache_entry *entry = &pm->cache[index];
    if (pm->offline_cache_bytes >= entry->record.installed_bytes)
        pm->offline_cache_bytes -= entry->record.installed_bytes;
    else
        pm->offline_cache_bytes = 0;
    entry->occupied = 0;
    entry->generation = 0;
    entry->record.state = ZD_PKG_EMPTY;
}

/* Retain a verified installed record for rollback. Per-package depth is
 * ZD_PKG_CACHE_DEPTH; the oldest entry for that package is evicted first so
 * one package cannot starve the cache for the others. */
static int zp_cache_push(struct zd_pkg_manager *pm,
                         const struct zd_pkg_record *record) {
    uint32_t count = 0;
    int oldest = -1;

    for (uint32_t i = 0; i < ZP_CACHE_SLOTS; ++i) {
        const struct zd_pkg_cache_entry *entry = &pm->cache[i];
        if (!entry->occupied || !zp_eq(entry->record.name, record->name))
            continue;
        ++count;
        if (oldest < 0 ||
            entry->generation < pm->cache[oldest].generation)
            oldest = (int)i;
    }
    if (count >= ZD_PKG_CACHE_DEPTH && oldest >= 0)
        zp_cache_release(pm, (uint32_t)oldest);

    int slot = -1;
    for (uint32_t i = 0; i < ZP_CACHE_SLOTS; ++i) {
        if (!pm->cache[i].occupied) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0)
        return ZP_ENOSPC;

    pm->cache[slot].record = *record;
    pm->cache[slot].record.state = ZD_PKG_AVAILABLE;
    pm->cache[slot].record.quarantined = 0;
    pm->cache[slot].record.verified = 1;
    pm->cache[slot].generation = ++pm->cache_generation;
    if (pm->cache[slot].generation == 0)
        pm->cache[slot].generation = ++pm->cache_generation;
    pm->cache[slot].occupied = 1;
    pm->offline_cache_bytes += record->installed_bytes;
    return 0;
}

static void zp_cache_purge(struct zd_pkg_manager *pm, const char *name) {
    for (uint32_t i = 0; i < ZP_CACHE_SLOTS; ++i) {
        if (pm->cache[i].occupied && zp_eq(pm->cache[i].record.name, name))
            zp_cache_release(pm, i);
    }
}

static int zp_cache_newest(const struct zd_pkg_manager *pm, const char *name) {
    int newest = -1;
    for (uint32_t i = 0; i < ZP_CACHE_SLOTS; ++i) {
        const struct zd_pkg_cache_entry *entry = &pm->cache[i];
        if (!entry->occupied || !zp_eq(entry->record.name, name))
            continue;
        if (newest < 0 || entry->generation > pm->cache[newest].generation)
            newest = (int)i;
    }
    return newest;
}

/* ---- Transaction state -------------------------------------------------- */

static void zp_tx_clear(struct zd_pkg_manager *pm) {
    pm->tx.kind = ZD_PKG_TX_NONE;
    pm->tx.id = 0;
    pm->tx.slot = 0;
    zp_clear(&pm->tx.candidate, (uint32_t)sizeof(pm->tx.candidate));
}

/* A live transaction owns the target name: repository, removal and rollback
 * paths refuse to mutate that package's records / slots until it commits or
 * aborts. */
static int zp_tx_targets(const struct zd_pkg_manager *pm, const char *name) {
    return pm->tx.kind != ZD_PKG_TX_NONE && zp_eq(pm->tx.candidate.name, name);
}

/* ---- Public API --------------------------------------------------------- */

void zd_pkg_init(struct zd_pkg_manager *pm) {
    if (!pm)
        return;
    zp_clear(pm, (uint32_t)sizeof(*pm));
}

int zd_pkg_repo_add(struct zd_pkg_manager *pm, const struct zd_pkg_record *pkg) {
    if (!pm || !pkg)
        return ZP_EINVAL;
    if (!zp_record_valid(pkg))
        return ZP_EINVAL;
    if (zp_tx_targets(pm, pkg->name))
        return ZP_EBUSY;

    int slot = zp_repo_index(pm, pkg->name);
    if (slot < 0) {
        for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
            if (pm->repo[i].state == ZD_PKG_EMPTY) {
                slot = (int)i;
                break;
            }
        }
        if (slot < 0)
            return ZP_ENOSPC;
    }

    /* A trusted repository refresh replaces the record wholesale, which is
     * also how a quarantined record is republished with its digest. */
    pm->repo[slot] = *pkg;
    pm->repo[slot].state = ZD_PKG_AVAILABLE;
    pm->repo[slot].quarantined = 0;
    pm->repo[slot].verified = 0;
    return 0;
}

const struct zd_pkg_record *zd_pkg_find_installed(const struct zd_pkg_manager *pm,
                                                  const char *name) {
    if (!pm || !name)
        return 0;
    int slot = zp_installed_index(pm, name);
    return slot < 0 ? (const struct zd_pkg_record *)0 : &pm->installed[slot];
}

const struct zd_pkg_record *zd_pkg_find_repo(const struct zd_pkg_manager *pm,
                                             const char *name) {
    if (!pm || !name)
        return 0;
    int slot = zp_repo_index(pm, name);
    return slot < 0 ? (const struct zd_pkg_record *)0 : &pm->repo[slot];
}

int zd_pkg_resolve_deps(const struct zd_pkg_manager *pm,
                        const struct zd_pkg_record *pkg) {
    if (!pm || !pkg || pkg->dep_count > ZD_PKG_DEPS_MAX)
        return ZP_EINVAL;
    for (uint32_t d = 0; d < pkg->dep_count; ++d) {
        const struct zd_pkg_dep *dep = &pkg->deps[d];
        if (!zp_name_valid(dep->name, ZD_PKG_NAME_MAX))
            return ZP_EINVAL;
        const struct zd_pkg_record *inst = zd_pkg_find_installed(pm, dep->name);
        if (!inst || !inst->verified ||
            inst->version_code < dep->min_version_code)
            return ZP_ENOENT;
    }
    return 0;
}

/* Verify a signed manifest against the bound trust store for the repository
 * record `repo_pkg`. The signed descriptor must be the canonical identity
 * descriptor for this record's name/version/version_code and the manifest
 * digest must equal the record's artifact digest. Returns 0 on success, or:
 *   ZP_EINVAL  malformed manifest / descriptor mismatch (fail closed),
 *   -4         anti-rollback rejection (stale sequence),
 *   -5         unknown or revoked signing key,
 *   ZP_EVERIFY signature or digest failure (quarantines the record). */
static int zp_verify_signed(struct zd_pkg_manager *pm, uint32_t repo_slot,
                            const struct zd_pkg_record *repo_pkg,
                            const struct zeroos_verify_manifest_ref *manifest) {
    if (!manifest || !manifest->payload || manifest->payload_len == 0U)
        return ZP_EINVAL;
    uint8_t descriptor[ZEROOS_VERIFY_PAYLOAD_MAX];
    uint32_t descriptor_len = zd_trust_package_descriptor(
        repo_pkg->name, repo_pkg->version, repo_pkg->version_code,
        descriptor, (uint32_t)sizeof(descriptor));
    int descriptor_ok = descriptor_len != 0 &&
                        descriptor_len == manifest->payload_len &&
                        manifest->version_code == repo_pkg->version_code;
    for (uint32_t i = 0; descriptor_ok && i < descriptor_len; ++i)
        if (descriptor[i] != manifest->payload[i])
            descriptor_ok = 0;
    if (!descriptor_ok) {
        /* The manifest does not describe this record: record the refusal in
         * the audit trail and count it, but do not quarantine (the record
         * itself is not shown to be tampered, the caller supplied the wrong
         * manifest). */
        (void)zd_trust_audit_append_event(pm->trust, ZD_TRUST_EV_PKG_REJECTED,
                                          manifest->key_id, manifest->sequence,
                                          repo_pkg->hash);
        pm->stats.verification_failures++;
        return ZP_EINVAL;
    }

    /* A signed manifest that names a different artifact than the repository
     * record is tamper evidence against the record: quarantine, like the
     * digest-only path does. The check is done before signature verification
     * so an unsigned mismatch cannot be laundered into an install. */
    int digest_matches = 1;
    for (uint32_t i = 0; i < ZEROOS_SHA256_LEN; ++i)
        if (manifest->digest[i] != repo_pkg->hash[i])
            digest_matches = 0;
    if (!digest_matches) {
        (void)zd_trust_audit_append_event(pm->trust, ZD_TRUST_EV_QUARANTINE,
                                          manifest->key_id, manifest->sequence,
                                          repo_pkg->hash);
        zp_quarantine(pm, repo_slot);
        return ZP_EVERIFY;
    }

    int rc = zd_trust_verify_package_ref(pm->trust, manifest, repo_pkg->hash);
    if (rc == ZD_TRUST_EROLLBACK)
        return -4;
    if (rc == ZD_TRUST_ENOKEY)
        return -5;
    if (rc == 0)
        return 0;
    /* Signature failure on a record whose digest matches is not evidence
     * that the record is tampered — it is a forged or mis-signed manifest —
     * so count and reject without quarantining the honest record. */
    if (rc == ZD_TRUST_EVERIFY)
        return ZP_EVERIFY;
    return rc < 0 ? rc : ZP_EINVAL;
}

/* Shared stage path: verify the repository record against the mandatory
 * trusted digest (or a signed manifest when a trust store is bound), check
 * quarantine, resolve dependencies, reserve the target slot and compute the
 * post-commit byte totals so commit cannot fail on accounting. Nothing is
 * activated or counted here. */
static int zp_stage_common(struct zd_pkg_manager *pm, const char *name,
                           const uint8_t *expected_hash,
                           const struct zeroos_verify_manifest_ref *manifest,
                           uint32_t *tx_id_out) {
    if (!pm || !name || !name[0])
        return ZP_EINVAL;
    if (!expected_hash && !manifest)
        return ZP_EINVAL;
    /* With a trust store bound, unsigned (digest-only) staging is refused:
     * signature verification is mandatory, not optional. */
    if (pm->trust && !manifest) {
        pm->stats.verification_failures++;
        return ZP_EVERIFY;
    }
    if (pm->tx.kind != ZD_PKG_TX_NONE)
        return ZP_EBUSY;

    int repo_slot = zp_repo_index(pm, name);
    if (repo_slot < 0)
        return ZP_ENOENT;
    const struct zd_pkg_record *repo_pkg = &pm->repo[repo_slot];

    if (zp_repo_record_quarantined(repo_pkg)) {
        pm->stats.quarantine_blocks++;
        return ZP_EVERIFY;
    }
    if (!zp_hash_nonzero(repo_pkg->hash))
        return ZP_EINVAL;
    if (expected_hash && !zp_hash_eq(repo_pkg->hash, expected_hash)) {
        zp_quarantine(pm, (uint32_t)repo_slot);
        return ZP_EVERIFY;
    }
    if (manifest) {
        if (!pm->trust)
            return ZP_EINVAL;
        int vrc = zp_verify_signed(pm, (uint32_t)repo_slot, repo_pkg, manifest);
        if (vrc != 0)
            return vrc;
    }

    int installed_slot = zp_installed_index(pm, name);
    int kind;
    if (installed_slot >= 0) {
        if (repo_pkg->version_code <= pm->installed[installed_slot].version_code)
            return ZP_EBUSY;
        kind = ZD_PKG_TX_UPGRADE;
    } else {
        installed_slot = zp_installed_empty_index(pm);
        if (installed_slot < 0)
            return ZP_ENOSPC;
        kind = ZD_PKG_TX_INSTALL;
    }

    if (zd_pkg_resolve_deps(pm, repo_pkg) != 0) {
        pm->stats.dep_failures++;
        return ZP_ENOENT;
    }

    /* Projected accounting must fit both counters before anything mutates. */
    uint64_t projected = (uint64_t)pm->total_installed_bytes +
                         repo_pkg->installed_bytes;
    if (kind == ZD_PKG_TX_UPGRADE) {
        projected -= pm->installed[installed_slot].installed_bytes;
        uint64_t cache_projected = (uint64_t)pm->offline_cache_bytes +
                                   pm->installed[installed_slot].installed_bytes;
        if (cache_projected > 0xFFFFFFFFULL)
            return ZP_ENOSPC;
    }
    if (projected > 0xFFFFFFFFULL)
        return ZP_ENOSPC;

    pm->tx.kind = kind;
    pm->tx.id = ++pm->tx.next_id;
    if (pm->tx.id == 0)
        pm->tx.id = ++pm->tx.next_id; /* never hand out the sentinel 0 */
    pm->tx.slot = (uint32_t)installed_slot;
    pm->tx.candidate = *repo_pkg;
    pm->tx.candidate.state = ZD_PKG_STAGED;
    pm->tx.candidate.verified = 1;
    pm->tx.candidate.quarantined = 0;
    if (tx_id_out)
        *tx_id_out = pm->tx.id;
    return 0;
}

int zd_pkg_stage(struct zd_pkg_manager *pm, const char *name,
                 const uint8_t *expected_hash, uint32_t *tx_id) {
    if (!pm || !name || !name[0] || !tx_id)
        return ZP_EINVAL;
    uint32_t id = 0;
    int rc = zp_stage_common(pm, name, expected_hash, 0, &id);
    if (rc != 0)
        return rc;
    *tx_id = id;
    return 0;
}

int zd_pkg_bind_trust(struct zd_pkg_manager *pm, struct zd_trust *trust) {
    if (!pm)
        return ZP_EINVAL;
    pm->trust = trust;
    return 0;
}

int zd_pkg_stage_signed(struct zd_pkg_manager *pm, const char *name,
                        const struct zeroos_verify_manifest_ref *manifest,
                        uint32_t *tx_id) {
    if (!pm || !name || !name[0] || !manifest || !tx_id)
        return ZP_EINVAL;
    uint32_t id = 0;
    int rc = zp_stage_common(pm, name, 0, manifest, &id);
    if (rc != 0)
        return rc;
    *tx_id = id;
    return 0;
}

int zd_pkg_install_signed(struct zd_pkg_manager *pm, const char *name,
                          const struct zeroos_verify_manifest_ref *manifest) {
    if (!pm || !name || !name[0] || !manifest)
        return ZP_EINVAL;
    uint32_t tx_id = 0;
    int rc = zd_pkg_stage_signed(pm, name, manifest, &tx_id);
    if (rc != 0)
        return rc;
    return zd_pkg_commit(pm, tx_id);
}

int zd_pkg_upgrade_signed(struct zd_pkg_manager *pm, const char *name,
                          const struct zeroos_verify_manifest_ref *manifest) {
    if (!pm || !name || !name[0] || !manifest)
        return ZP_EINVAL;
    int installed_slot = zp_installed_index(pm, name);
    if (installed_slot < 0)
        return ZP_ENOENT;
    int repo_slot = zp_repo_index(pm, name);
    if (repo_slot < 0)
        return ZP_ENOENT;
    const struct zd_pkg_record *repo_pkg = &pm->repo[repo_slot];
    if (zp_repo_record_quarantined(repo_pkg)) {
        pm->stats.quarantine_blocks++;
        return ZP_EVERIFY;
    }
    if (repo_pkg->version_code <= pm->installed[installed_slot].version_code)
        return -1; /* not an upgrade */
    uint32_t tx_id = 0;
    int rc = zd_pkg_stage_signed(pm, name, manifest, &tx_id);
    if (rc != 0)
        return rc;
    return zd_pkg_commit(pm, tx_id);
}

int zd_pkg_tx_active(const struct zd_pkg_manager *pm, uint32_t *tx_id) {
    if (!pm)
        return ZP_EINVAL;
    if (pm->tx.kind == ZD_PKG_TX_NONE)
        return 0;
    if (tx_id)
        *tx_id = pm->tx.id;
    return 1;
}

int zd_pkg_commit(struct zd_pkg_manager *pm, uint32_t tx_id) {
    if (!pm || tx_id == 0)
        return ZP_EINVAL;
    if (pm->tx.kind == ZD_PKG_TX_NONE)
        return ZP_ENOENT;
    if (pm->tx.id != tx_id)
        return ZP_EINVAL;

    zp_audit(pm, ZD_TRUST_EV_PKG_COMMITTED, pm->tx.candidate.version_code,
             &pm->tx.candidate);
    uint32_t slot = pm->tx.slot;
    uint32_t kind = (uint32_t)pm->tx.kind;
    struct zd_pkg_record staged = pm->tx.candidate;

    if (slot >= ZD_PKG_MAX) {
        zp_tx_clear(pm);
        pm->stats.tx_aborted++;
        return ZP_EINVAL;
    }

    if (kind == ZD_PKG_TX_INSTALL) {
        if (pm->installed[slot].state != ZD_PKG_EMPTY) {
            zp_tx_clear(pm);
            pm->stats.tx_aborted++;
            return ZP_EBUSY;
        }
        pm->installed[slot] = staged;
        pm->installed[slot].state = ZD_PKG_INSTALLED;
        pm->installed[slot].verified = 1;
        pm->total_installed_bytes += staged.installed_bytes;
        pm->stats.installed++;
    } else if (kind == ZD_PKG_TX_UPGRADE) {
        if (pm->installed[slot].state != ZD_PKG_INSTALLED ||
            !zp_eq(pm->installed[slot].name, staged.name) ||
            staged.version_code <= pm->installed[slot].version_code) {
            zp_tx_clear(pm);
            pm->stats.tx_aborted++;
            return ZP_EBUSY;
        }
        if (zd_pkg_resolve_deps(pm, &staged) != 0) {
            zp_tx_clear(pm);
            pm->stats.tx_aborted++;
            pm->stats.dep_failures++;
            return ZP_ENOENT;
        }
        struct zd_pkg_record previous = pm->installed[slot];
        previous.state = ZD_PKG_AVAILABLE;
        previous.quarantined = 0;
        previous.verified = 1;
        if (zp_cache_push(pm, &previous) != 0) {
            zp_tx_clear(pm);
            pm->stats.tx_aborted++;
            return ZP_ENOSPC;
        }
        if (pm->total_installed_bytes >= previous.installed_bytes)
            pm->total_installed_bytes -= previous.installed_bytes;
        else
            pm->total_installed_bytes = 0;
        pm->installed[slot] = staged;
        pm->installed[slot].state = ZD_PKG_INSTALLED;
        pm->installed[slot].verified = 1;
        pm->total_installed_bytes += staged.installed_bytes;
        pm->stats.upgraded++;
    } else {
        zp_tx_clear(pm);
        pm->stats.tx_aborted++;
        return ZP_EINVAL;
    }

    pm->stats.tx_committed++;
    zp_tx_clear(pm);
    return 0;
}

int zd_pkg_abort(struct zd_pkg_manager *pm, uint32_t tx_id) {
    if (!pm || tx_id == 0)
        return ZP_EINVAL;
    if (pm->tx.kind == ZD_PKG_TX_NONE)
        return ZP_ENOENT;
    if (pm->tx.id != tx_id)
        return ZP_EINVAL;
    zp_audit(pm, ZD_TRUST_EV_PKG_ABORTED, pm->tx.candidate.version_code,
             &pm->tx.candidate);
    zp_tx_clear(pm);
    pm->stats.tx_aborted++;
    return 0;
}

int zd_pkg_install(struct zd_pkg_manager *pm, const char *name,
                   const uint8_t *expected_hash) {
    if (!pm || !name || !name[0])
        return ZP_EINVAL;
    uint32_t tx_id = 0;
    int rc = zd_pkg_stage(pm, name, expected_hash, &tx_id);
    if (rc != 0)
        return rc;
    return zd_pkg_commit(pm, tx_id);
}

int zd_pkg_upgrade(struct zd_pkg_manager *pm, const char *name,
                   const uint8_t *expected_hash) {
    if (!pm || !name || !name[0] || !expected_hash)
        return ZP_EINVAL;
    int installed_slot = zp_installed_index(pm, name);
    if (installed_slot < 0)
        return ZP_ENOENT;
    int repo_slot = zp_repo_index(pm, name);
    if (repo_slot < 0)
        return ZP_ENOENT;
    const struct zd_pkg_record *repo_pkg = &pm->repo[repo_slot];
    if (zp_repo_record_quarantined(repo_pkg)) {
        pm->stats.quarantine_blocks++;
        return ZP_EVERIFY;
    }
    if (repo_pkg->version_code <= pm->installed[installed_slot].version_code)
        return -1; /* not an upgrade */

    uint32_t tx_id = 0;
    int rc = zd_pkg_stage(pm, name, expected_hash, &tx_id);
    if (rc != 0)
        return rc;
    return zd_pkg_commit(pm, tx_id);
}

int zd_pkg_remove(struct zd_pkg_manager *pm, const char *name) {
    if (!pm || !name || !name[0])
        return ZP_EINVAL;
    if (zp_tx_targets(pm, name))
        return ZP_EBUSY;

    int slot = zp_installed_index(pm, name);
    if (slot < 0)
        return ZP_ENOENT;

    /* Refuse while another installed package depends on this one. */
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        const struct zd_pkg_record *other = &pm->installed[i];
        if (other->state != ZD_PKG_INSTALLED || zp_eq(other->name, name))
            continue;
        for (uint32_t d = 0; d < other->dep_count && d < ZD_PKG_DEPS_MAX; ++d) {
            if (zp_eq(other->deps[d].name, name))
                return ZP_EBUSY;
        }
    }

    if (pm->total_installed_bytes >= pm->installed[slot].installed_bytes)
        pm->total_installed_bytes -= pm->installed[slot].installed_bytes;
    else
        pm->total_installed_bytes = 0;
    pm->installed[slot].state = ZD_PKG_EMPTY;
    zp_cache_purge(pm, name);
    pm->stats.uninstalled++;
    return 0;
}

int zd_pkg_rollback(struct zd_pkg_manager *pm, const char *name) {
    if (!pm || !name || !name[0])
        return ZP_EINVAL;
    if (zp_tx_targets(pm, name))
        return ZP_EBUSY;

    int slot = zp_installed_index(pm, name);
    if (slot < 0)
        return ZP_ENOENT;

    int newest = zp_cache_newest(pm, name);
    if (newest < 0) {
        pm->stats.rollback_failures++;
        return ZP_ENOENT;
    }
    struct zd_pkg_cache_entry entry = pm->cache[newest];
    if (!entry.record.verified || entry.record.state != ZD_PKG_AVAILABLE ||
        entry.record.quarantined || entry.record.version_code == 0 ||
        !zp_name_valid(entry.record.name, ZD_PKG_NAME_MAX)) {
        pm->stats.rollback_failures++;
        return ZP_EVERIFY;
    }
    /* The cached version's own dependencies must still be satisfied. */
    if (zd_pkg_resolve_deps(pm, &entry.record) != 0) {
        pm->stats.rollback_failures++;
        return ZP_ENOENT;
    }
    /* No installed package may require a version newer than the target. */
    for (uint32_t i = 0; i < ZD_PKG_MAX; ++i) {
        const struct zd_pkg_record *other = &pm->installed[i];
        if (other->state != ZD_PKG_INSTALLED || zp_eq(other->name, name))
            continue;
        for (uint32_t d = 0; d < other->dep_count && d < ZD_PKG_DEPS_MAX; ++d) {
            const struct zd_pkg_dep *dep = &other->deps[d];
            if (zp_eq(dep->name, name) &&
                dep->min_version_code > entry.record.version_code) {
                pm->stats.rollback_failures++;
                return ZP_EBUSY;
            }
        }
    }

    uint64_t base = pm->total_installed_bytes >=
                            pm->installed[slot].installed_bytes
                        ? (uint64_t)(pm->total_installed_bytes -
                                     pm->installed[slot].installed_bytes)
                        : 0;
    uint64_t projected = base + entry.record.installed_bytes;
    if (projected > 0xFFFFFFFFULL) {
        pm->stats.rollback_failures++;
        return ZP_ENOSPC;
    }

    pm->installed[slot] = entry.record;
    pm->installed[slot].state = ZD_PKG_INSTALLED;
    pm->installed[slot].verified = 1;
    pm->installed[slot].quarantined = 0;
    pm->total_installed_bytes = (uint32_t)projected;
    zp_cache_release(pm, (uint32_t)newest);
    pm->stats.rollbacks++;
    zp_audit(pm, ZD_TRUST_EV_ROLLBACK, pm->installed[slot].version_code,
             &pm->installed[slot]);
    return 0;
}

int zd_pkg_quarantine_lift(struct zd_pkg_manager *pm, const char *name,
                           const uint8_t *trusted_hash) {
    if (!pm || !name || !name[0])
        return ZP_EINVAL;
    int repo_slot = zp_repo_index(pm, name);
    if (repo_slot < 0)
        return ZP_ENOENT;
    struct zd_pkg_record *record = &pm->repo[repo_slot];
    if (!zp_repo_record_quarantined(record))
        return 0;
    if (!trusted_hash)
        return ZP_EINVAL;
    if (!zp_hash_eq(record->hash, trusted_hash))
        return ZP_EVERIFY;
    record->quarantined = 0;
    record->state = ZD_PKG_AVAILABLE;
    record->verified = 0;
    pm->stats.quarantine_lifts++;
    zp_audit(pm, ZD_TRUST_EV_QUARANTINE_LIFT, record->version_code, record);
    return 0;
}
