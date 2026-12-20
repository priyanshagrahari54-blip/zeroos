/* ZEROOS User Data Portability and Backup Policy (Section Y). */
#include <zeroos/desktop/portability.h>

#define PRT_EINVAL (-22)
#define PRT_ENOENT (-2)
#define PRT_EPERM (-3)
#define PRT_EBUSY (-16)
#define PRT_ENOSPC (-28)

static uint32_t prt_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int prt_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return a == b;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void prt_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static void prt_zero(void *p, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        ((uint8_t *)p)[i] = 0;
}

/* Deterministic manifest CRC over the live entries in slot order. */
static uint32_t prt_crc32_update(uint32_t crc, const void *data, uint32_t n) {
    const uint8_t *b = (const uint8_t *)data;
    uint32_t i;
    crc = ~crc;
    for (i = 0; i < n; ++i) {
        uint32_t k;
        crc ^= b[i];
        for (k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

static uint32_t prt_manifest_crc(const struct zd_port_store *ps) {
    uint32_t crc = 0, i;
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i) {
        const struct zd_port_entry *e = &ps->entries[i];
        if (!e->in_use || e->deleted)
            continue;
        crc = prt_crc32_update(crc, e->path, prt_len(e->path) + 1);
        crc = prt_crc32_update(crc, &e->size, sizeof(e->size));
        crc = prt_crc32_update(crc, &e->crc32, sizeof(e->crc32));
    }
    return crc;
}

void zd_port_init(struct zd_port_store *ps) {
    if (!ps)
        return;
    prt_zero(ps, (uint32_t)sizeof(*ps));
    ps->next_backup_id = 1;
}

/* ---- user data ---- */
int zd_port_put(struct zd_port_store *ps, const char *path, uint32_t size,
                uint32_t crc32, uint64_t mtime, enum zd_port_entry_kind kind) {
    uint32_t i;
    if (!ps || !path || !path[0])
        return PRT_EINVAL;
    if (kind != ZD_PORT_ENTRY_FILE && kind != ZD_PORT_ENTRY_SETTING &&
        kind != ZD_PORT_ENTRY_KEYRING &&
        kind != ZD_PORT_ENTRY_APPLICATION_STATE)
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i)
        if (ps->entries[i].in_use && !ps->entries[i].deleted &&
            prt_eq(ps->entries[i].path, path))
            break;
    if (i == ZD_PORT_MAX_ENTRIES) {
        for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i)
            if (!ps->entries[i].in_use)
                break;
        if (i == ZD_PORT_MAX_ENTRIES)
            return PRT_ENOSPC;
    }
    prt_zero(&ps->entries[i], (uint32_t)sizeof(ps->entries[i]));
    prt_copy(ps->entries[i].path, path, sizeof(ps->entries[i].path));
    ps->entries[i].size = size;
    ps->entries[i].crc32 = crc32;
    ps->entries[i].mtime = mtime;
    ps->entries[i].kind = kind;
    ps->entries[i].in_use = 1;
    ++ps->generation;
    return 0;
}

static struct zd_port_entry *prt_find(struct zd_port_store *ps,
                                      const char *path) {
    uint32_t i;
    if (!ps || !path || !path[0])
        return 0;
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i)
        if (ps->entries[i].in_use && !ps->entries[i].deleted &&
            prt_eq(ps->entries[i].path, path))
            return &ps->entries[i];
    return 0;
}

int zd_port_get(const struct zd_port_store *ps, const char *path,
                struct zd_port_entry *out) {
    uint32_t i;
    if (!ps || !path || !path[0])
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i)
        if (ps->entries[i].in_use && !ps->entries[i].deleted &&
            prt_eq(ps->entries[i].path, path)) {
            if (out)
                *out = ps->entries[i];
            return 0;
        }
    return PRT_ENOENT;
}

int zd_port_remove(struct zd_port_store *ps, const char *path) {
    struct zd_port_entry *e = prt_find(ps, path);
    if (!ps || !path || !path[0])
        return PRT_EINVAL;
    if (!e)
        return PRT_ENOENT;
    e->deleted = 1;
    e->crc32 = 0;
    e->size = 0;
    ++ps->generation;
    return 0;
}

uint32_t zd_port_entry_count(const struct zd_port_store *ps) {
    uint32_t i, n = 0;
    if (!ps)
        return 0;
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i)
        if (ps->entries[i].in_use && !ps->entries[i].deleted)
            ++n;
    return n;
}

/* ---- configuration export ---- */
int zd_port_config_set(struct zd_port_store *ps, const char *key,
                       const char *value) {
    uint32_t i;
    if (!ps || !key || !key[0] || !value)
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_CONFIG; ++i)
        if (ps->config[i].in_use && prt_eq(ps->config[i].key, key))
            break;
    if (i == ZD_PORT_MAX_CONFIG) {
        for (i = 0; i < ZD_PORT_MAX_CONFIG; ++i)
            if (!ps->config[i].in_use)
                break;
        if (i == ZD_PORT_MAX_CONFIG)
            return PRT_ENOSPC;
    }
    ps->config[i].in_use = 1;
    prt_copy(ps->config[i].key, key, sizeof(ps->config[i].key));
    prt_copy(ps->config[i].value, value, sizeof(ps->config[i].value));
    return 0;
}

const char *zd_port_config_get(const struct zd_port_store *ps,
                               const char *key) {
    uint32_t i;
    if (!ps || !key || !key[0])
        return 0;
    for (i = 0; i < ZD_PORT_MAX_CONFIG; ++i)
        if (ps->config[i].in_use && prt_eq(ps->config[i].key, key))
            return ps->config[i].value;
    return 0;
}

static uint32_t prt_append(char *out, uint32_t cap, uint32_t pos,
                           const char *s) {
    uint32_t i = 0;
    while (s && s[i]) {
        if (pos + 1 < cap)
            out[pos] = s[i];
        ++pos;
        ++i;
    }
    if (cap)
        out[pos < cap ? pos : cap - 1] = 0;
    return pos;
}

int zd_port_config_export(const struct zd_port_store *ps, const char *path,
                          char *out, uint32_t out_cap) {
    uint32_t i, pos = 0;
    if (!ps || !out || out_cap == 0 || !path || !path[0])
        return PRT_EINVAL;
    if (out_cap)
        out[0] = 0;
    pos = prt_append(out, out_cap, pos, "# ZEROOS config export v");
    pos = prt_append(out, out_cap, pos,
                     ZD_PORT_FORMAT_VERSION == 1 ? "1" : "0");
    pos = prt_append(out, out_cap, pos, "\npath=");
    pos = prt_append(out, out_cap, pos, path);
    pos = prt_append(out, out_cap, pos, "\n");
    for (i = 0; i < ZD_PORT_MAX_CONFIG; ++i) {
        if (!ps->config[i].in_use)
            continue;
        pos = prt_append(out, out_cap, pos, ps->config[i].key);
        pos = prt_append(out, out_cap, pos, "=");
        pos = prt_append(out, out_cap, pos, ps->config[i].value);
        pos = prt_append(out, out_cap, pos, "\n");
    }
    if (pos + 1 > out_cap)
        return PRT_ENOSPC;
    ((struct zd_port_store *)ps)->stats.config_exports++;
    return 0;
}

int zd_port_config_import(struct zd_port_store *ps, const char *document) {
    uint32_t i = 0;
    if (!ps || !document)
        return PRT_EINVAL;
    while (document[i]) {
        char key[ZD_PORT_KEY_CAP], value[ZD_PORT_VALUE_CAP];
        uint32_t k = 0, v = 0;
        if (document[i] == '#') {
            while (document[i] && document[i] != '\n')
                ++i;
            if (document[i] == '\n')
                ++i;
            continue;
        }
        if (document[i] == '\n') {
            ++i;
            continue;
        }
        while (document[i] && document[i] != '=' && document[i] != '\n') {
            if (k + 1 < sizeof(key))
                key[k++] = document[i];
            ++i;
        }
        if (document[i] != '=') {
            if (document[i] == '\n')
                ++i;
            continue;
        }
        ++i;
        while (document[i] && document[i] != '\n') {
            if (v + 1 < sizeof(value))
                value[v++] = document[i];
            ++i;
        }
        if (document[i] == '\n')
            ++i;
        key[k] = 0;
        value[v] = 0;
        if (k > 0 && !prt_eq(key, "path"))
            (void)zd_port_config_set(ps, key, value);
    }
    return 0;
}

/* ---- encryption / key handling ---- */
int zd_port_key_register(struct zd_port_store *ps, const char *alias,
                         const char *fingerprint) {
    uint32_t i;
    if (!ps || !alias || !alias[0] || !fingerprint || !fingerprint[0])
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
        if (ps->keys[i].in_use && prt_eq(ps->keys[i].alias, alias))
            break;
    if (i == ZD_PORT_MAX_KEYS) {
        for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
            if (!ps->keys[i].in_use)
                break;
        if (i == ZD_PORT_MAX_KEYS)
            return PRT_ENOSPC;
    }
    ps->keys[i].in_use = 1;
    prt_copy(ps->keys[i].alias, alias, sizeof(ps->keys[i].alias));
    prt_copy(ps->keys[i].fingerprint, fingerprint,
             sizeof(ps->keys[i].fingerprint));
    return 0;
}

int zd_port_key_has(const struct zd_port_store *ps, const char *alias) {
    uint32_t i;
    if (!ps || !alias || !alias[0])
        return 0;
    for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
        if (ps->keys[i].in_use && prt_eq(ps->keys[i].alias, alias))
            return 1;
    return 0;
}

int zd_port_key_rotate(struct zd_port_store *ps, const char *old_alias,
                       const char *new_alias, const char *fingerprint) {
    uint32_t i;
    if (!ps || !old_alias || !new_alias || !new_alias[0] || !fingerprint)
        return PRT_EINVAL;
    if (prt_eq(old_alias, new_alias))
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
        if (ps->keys[i].in_use && prt_eq(ps->keys[i].alias, old_alias))
            break;
    if (i == ZD_PORT_MAX_KEYS)
        return PRT_ENOENT;
    if (zd_port_key_has(ps, new_alias))
        return PRT_EBUSY;
    {
        int rc = zd_port_key_register(ps, new_alias, fingerprint);
        if (rc != 0)
            return rc;
    }
    for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
        if (ps->keys[i].in_use && prt_eq(ps->keys[i].alias, old_alias)) {
            /* retired key retains no fingerprint material */
            ps->keys[i].in_use = 0;
            prt_zero(ps->keys[i].fingerprint,
                     (uint32_t)sizeof(ps->keys[i].fingerprint));
            break;
        }
    return 0;
}

uint32_t zd_port_key_count(const struct zd_port_store *ps) {
    uint32_t i, n = 0;
    if (!ps)
        return 0;
    for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
        if (ps->keys[i].in_use)
            ++n;
    return n;
}

/* ---- backups ---- */
static uint32_t prt_assign_id(struct zd_port_store *ps) {
    return ps->next_backup_id++;
}

int zd_port_backup_create(struct zd_port_store *ps, const char *name,
                          const char *location,
                          enum zd_port_backup_kind kind, int independent,
                          int encrypt, uint32_t *out_id) {
    uint32_t i;
    if (!ps || !name || !name[0] || !location || !location[0])
        return PRT_EINVAL;
    if (kind != ZD_PORT_BACKUP_INDEPENDENT && kind != ZD_PORT_BACKUP_SNAPSHOT)
        return PRT_EINVAL;
    /* A snapshot is never described as a backup. Only an independently
     * stored copy may claim the backup kind. */
    if (kind == ZD_PORT_BACKUP_INDEPENDENT && !independent) {
        ps->stats.snapshot_refusals++;
        return PRT_EPERM;
    }
    for (i = 0; i < ZD_PORT_MAX_BACKUPS; ++i)
        if (!ps->backups[i].in_use)
            break;
    if (i == ZD_PORT_MAX_BACKUPS)
        return PRT_ENOSPC;
    {
        struct zd_port_backup *b = &ps->backups[i];
        prt_zero(b, (uint32_t)sizeof(*b));
        prt_copy(b->name, name, sizeof(b->name));
        prt_copy(b->location, location, sizeof(b->location));
        b->kind = kind;
        b->format_version = ZD_PORT_FORMAT_VERSION;
        b->magic = ZD_PORT_FORMAT_MAGIC;
        b->entry_count = zd_port_entry_count(ps);
        b->created_at = prt_assign_id(ps);
        b->manifest_crc = prt_manifest_crc(ps);
        b->encrypted = (uint8_t)(encrypt ? 1 : 0);
        b->independent_copy = (uint8_t)(independent ? 1 : 0);
        b->in_use = 1;
        if (out_id)
            *out_id = b->created_at;
        if (kind == ZD_PORT_BACKUP_INDEPENDENT)
            ps->stats.backups_created++;
        else
            ps->stats.incremental_created++;
        return 0;
    }
}

int zd_port_backup_incremental(struct zd_port_store *ps, const char *name,
                               const char *location, uint32_t parent_id,
                               int encrypt, uint32_t *out_id) {
    struct zd_port_backup *parent;
    uint32_t i;
    if (!ps || !name || !name[0] || !location || !location[0])
        return PRT_EINVAL;
    parent = 0;
    for (i = 0; i < ZD_PORT_MAX_BACKUPS; ++i)
        if (ps->backups[i].in_use && ps->backups[i].created_at == parent_id)
            parent = &ps->backups[i];
    if (!parent)
        return PRT_ENOENT;
    if (!parent->independent_copy) {
        /* incremental chain must root in an independent copy */
        ps->stats.snapshot_refusals++;
        return PRT_EPERM;
    }
    for (i = 0; i < ZD_PORT_MAX_BACKUPS; ++i)
        if (!ps->backups[i].in_use)
            break;
    if (i == ZD_PORT_MAX_BACKUPS)
        return PRT_ENOSPC;
    {
        struct zd_port_backup *b = &ps->backups[i];
        prt_zero(b, (uint32_t)sizeof(*b));
        prt_copy(b->name, name, sizeof(b->name));
        prt_copy(b->location, location, sizeof(b->location));
        b->kind = ZD_PORT_BACKUP_INDEPENDENT;
        b->format_version = ZD_PORT_FORMAT_VERSION;
        b->magic = ZD_PORT_FORMAT_MAGIC;
        b->entry_count = zd_port_entry_count(ps);
        b->parent_id = parent_id;
        b->base_entry_count = parent->entry_count;
        b->created_at = prt_assign_id(ps);
        b->manifest_crc = prt_manifest_crc(ps);
        b->encrypted = (uint8_t)(encrypt ? 1 : 0);
        b->independent_copy = 1;
        b->in_use = 1;
        if (out_id)
            *out_id = b->created_at;
        ps->stats.incremental_created++;
        return 0;
    }
}

int zd_port_backup_status(const struct zd_port_store *ps, uint32_t backup_id,
                          struct zd_port_backup *out) {
    uint32_t i;
    if (!ps || backup_id == 0)
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_BACKUPS; ++i)
        if (ps->backups[i].in_use && ps->backups[i].created_at == backup_id) {
            if (out)
                *out = ps->backups[i];
            return 0;
        }
    return PRT_ENOENT;
}

int zd_port_backup_verify(struct zd_port_store *ps, uint32_t backup_id) {
    uint32_t i;
    if (!ps || backup_id == 0)
        return PRT_EINVAL;
    for (i = 0; i < ZD_PORT_MAX_BACKUPS; ++i) {
        if (!ps->backups[i].in_use || ps->backups[i].created_at != backup_id)
            continue;
        ps->stats.integrity_checks++;
        if (ps->backups[i].magic != ZD_PORT_FORMAT_MAGIC ||
            ps->backups[i].format_version != ZD_PORT_FORMAT_VERSION ||
            ps->backups[i].manifest_crc != prt_manifest_crc(ps)) {
            ps->stats.integrity_failures++;
            return 0;
        }
        return 1;
    }
    return PRT_ENOENT;
}

int zd_port_is_real_backup(const struct zd_port_store *ps, uint32_t backup_id) {
    uint32_t i;
    if (!ps || backup_id == 0)
        return 0;
    for (i = 0; i < ZD_PORT_MAX_BACKUPS; ++i)
        if (ps->backups[i].in_use && ps->backups[i].created_at == backup_id)
            return ps->backups[i].kind == ZD_PORT_BACKUP_INDEPENDENT &&
                           ps->backups[i].independent_copy != 0;
    return 0;
}

/* ---- restore ---- */
static int prt_apply_entries(struct zd_port_store *src,
                             struct zd_port_store *dst) {
    uint32_t i;
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i) {
        const struct zd_port_entry *e = &src->entries[i];
        if (!e->in_use || e->deleted)
            continue;
        if (zd_port_put(dst, e->path, e->size, e->crc32, e->mtime, e->kind) !=
            0)
            return PRT_ENOSPC;
    }
    return 0;
}

int zd_port_restore(struct zd_port_store *ps, uint32_t backup_id,
                    struct zd_port_store *target) {
    struct zd_port_backup b;
    uint32_t i;
    int rc;
    if (!ps || !target || backup_id == 0)
        return PRT_EINVAL;
    rc = zd_port_backup_status(ps, backup_id, &b);
    if (rc != 0)
        return rc;
    if (!zd_port_is_real_backup(ps, backup_id)) {
        ps->stats.restores_failed++;
        return PRT_EPERM;
    }
    if (!zd_port_backup_verify(ps, backup_id)) {
        ps->stats.restores_failed++;
        return PRT_EINVAL;
    }
    if (b.encrypted && zd_port_key_count(ps) == 0) {
        ps->stats.restores_failed++;
        return PRT_EPERM;
    }
    /* Restore onto the target installation, cleanly: entries from the backup
     * replace conflicting target entries; config and keys are imported. */
    rc = prt_apply_entries(ps, target);
    if (rc != 0) {
        ps->stats.restores_failed++;
        return rc;
    }
    for (i = 0; i < ZD_PORT_MAX_CONFIG; ++i)
        if (ps->config[i].in_use)
            (void)zd_port_config_set(target, ps->config[i].key,
                                     ps->config[i].value);
    for (i = 0; i < ZD_PORT_MAX_KEYS; ++i)
        if (ps->keys[i].in_use)
            (void)zd_port_key_register(target, ps->keys[i].alias,
                                       ps->keys[i].fingerprint);
    ps->stats.restores++;
    return 0;
}

int zd_port_restore_after_corruption(struct zd_port_store *ps,
                                     uint32_t backup_id,
                                     struct zd_port_store *target,
                                     uint32_t corrupt_mask) {
    struct zd_port_backup b;
    uint32_t i;
    int rc;
    if (!ps || !target || backup_id == 0)
        return PRT_EINVAL;
    rc = zd_port_backup_status(ps, backup_id, &b);
    if (rc != 0)
        return rc;
    if (!zd_port_is_real_backup(ps, backup_id))
        return PRT_EPERM;
    if (!zd_port_backup_verify(ps, backup_id)) {
        ps->stats.restores_failed++;
        return PRT_EINVAL;
    }
    /* Corrupt target entries (as flagged by the integrity scanner) are
     * removed and replaced from the backup; clean entries are preserved. */
    for (i = 0; i < ZD_PORT_MAX_ENTRIES; ++i) {
        struct zd_port_entry *e = &target->entries[i];
        if (!e->in_use || e->deleted)
            continue;
        if (corrupt_mask & (1U << (i & 31U))) {
            e->size = 0;
            e->crc32 = 0;
            e->deleted = 1;
            ps->stats.corruption_repairs++;
        }
    }
    rc = prt_apply_entries(ps, target);
    if (rc != 0) {
        ps->stats.restores_failed++;
        return rc;
    }
    for (i = 0; i < ZD_PORT_MAX_CONFIG; ++i)
        if (ps->config[i].in_use)
            (void)zd_port_config_set(target, ps->config[i].key,
                                     ps->config[i].value);
    ps->stats.restores++;
    return 0;
}
