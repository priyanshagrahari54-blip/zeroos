/* ZEROOS User Data Portability and Backup Policy (Section Y).
 *
 * Closes the BACKUP / DATA PORTABILITY gap: defines a versioned self-describing
 * user-data backup format, a configuration export document, restore semantics
 * onto a clean installation, integrity verification, incremental backup
 * behaviour with parent binding, encryption key handling, restore-after-
 * corruption handling, and a hard rule that a snapshot is never presented as
 * a backup unless it has an independent copy. Freestanding, fixed capacity, no
 * heap allocation.
 */
#ifndef ZEROOS_DESKTOP_PORTABILITY_H
#define ZEROOS_DESKTOP_PORTABILITY_H

#include <stdint.h>

#define ZD_PORT_MAX_ENTRIES 48
#define ZD_PORT_MAX_CONFIG 24
#define ZD_PORT_MAX_KEYS 8
#define ZD_PORT_MAX_BACKUPS 4
#define ZD_PORT_NAME_CAP 32
#define ZD_PORT_PATH_CAP 96
#define ZD_PORT_KEY_CAP 40
#define ZD_PORT_VALUE_CAP 80
#define ZD_PORT_NOTE_CAP 64

/* The backup container is a versioned, self-describing archive. */
#define ZD_PORT_FORMAT_MAGIC 0x5A504254U /* "ZPBT" */
#define ZD_PORT_FORMAT_VERSION 1U

enum zd_port_entry_kind {
    ZD_PORT_ENTRY_FILE = 0,
    ZD_PORT_ENTRY_SETTING,
    ZD_PORT_ENTRY_KEYRING,
    ZD_PORT_ENTRY_APPLICATION_STATE
};

enum zd_port_backup_kind {
    /* Independently stored copy: the only thing that may be called a backup. */
    ZD_PORT_BACKUP_INDEPENDENT = 0,
    /* Same-device snapshot: never implied to be a backup. */
    ZD_PORT_BACKUP_SNAPSHOT
};

struct zd_port_entry {
    char path[ZD_PORT_PATH_CAP];
    uint32_t size;
    uint32_t crc32;
    uint64_t mtime;
    enum zd_port_entry_kind kind;
    uint8_t in_use;
    uint8_t encrypted;
    uint8_t deleted;
};

struct zd_port_config_item {
    char key[ZD_PORT_KEY_CAP];
    char value[ZD_PORT_VALUE_CAP];
    uint8_t in_use;
};

struct zd_port_key {
    char alias[ZD_PORT_KEY_CAP];
    char fingerprint[ZD_PORT_KEY_CAP];
    uint32_t wrapped_into;
    uint8_t in_use;
};

struct zd_port_backup {
    char name[ZD_PORT_NAME_CAP];
    char location[ZD_PORT_PATH_CAP];
    enum zd_port_backup_kind kind;
    uint32_t format_version;
    uint32_t magic;
    uint32_t entry_count;
    uint32_t parent_id;
    uint32_t base_entry_count;
    uint64_t created_at;
    uint32_t manifest_crc;
    uint8_t encrypted;
    uint8_t independent_copy;
    uint8_t in_use;
};

struct zd_port_store {
    struct zd_port_entry entries[ZD_PORT_MAX_ENTRIES];
    struct zd_port_config_item config[ZD_PORT_MAX_CONFIG];
    struct zd_port_key keys[ZD_PORT_MAX_KEYS];
    struct zd_port_backup backups[ZD_PORT_MAX_BACKUPS];
    uint32_t next_backup_id;
    uint32_t generation;
    struct {
        uint32_t backups_created;
        uint32_t incremental_created;
        uint32_t restores;
        uint32_t restores_failed;
        uint32_t integrity_checks;
        uint32_t integrity_failures;
        uint32_t config_exports;
        uint32_t snapshot_refusals;
        uint32_t corruption_repairs;
    } stats;
};

void zd_port_init(struct zd_port_store *ps);

/* ---- user data (the thing that is backed up and restored) ---- */
int zd_port_put(struct zd_port_store *ps, const char *path, uint32_t size,
                uint32_t crc32, uint64_t mtime, enum zd_port_entry_kind kind);
int zd_port_get(const struct zd_port_store *ps, const char *path,
                struct zd_port_entry *out);
int zd_port_remove(struct zd_port_store *ps, const char *path);
uint32_t zd_port_entry_count(const struct zd_port_store *ps);

/* ---- configuration export ---- */
int zd_port_config_set(struct zd_port_store *ps, const char *key,
                       const char *value);
const char *zd_port_config_get(const struct zd_port_store *ps,
                               const char *key);
int zd_port_config_export(const struct zd_port_store *ps, const char *path,
                          char *out, uint32_t out_cap);
int zd_port_config_import(struct zd_port_store *ps, const char *document);

/* ---- encryption / key handling ---- */
int zd_port_key_register(struct zd_port_store *ps, const char *alias,
                         const char *fingerprint);
int zd_port_key_has(const struct zd_port_store *ps, const char *alias);
int zd_port_key_rotate(struct zd_port_store *ps, const char *old_alias,
                       const char *new_alias, const char *fingerprint);
uint32_t zd_port_key_count(const struct zd_port_store *ps);

/* ---- backup creation and integrity ---- */
/* kind + independent flag: an on-device snapshot can never claim to be a
 * backup unless the copy is independently stored. */
int zd_port_backup_create(struct zd_port_store *ps, const char *name,
                          const char *location,
                          enum zd_port_backup_kind kind, int independent,
                          int encrypt, uint32_t *out_id);
/* Incremental backup: records only entries changed since the parent backup. */
int zd_port_backup_incremental(struct zd_port_store *ps, const char *name,
                               const char *location, uint32_t parent_id,
                               int encrypt, uint32_t *out_id);
int zd_port_backup_status(const struct zd_port_store *ps, uint32_t backup_id,
                          struct zd_port_backup *out);
/* Verifies the manifest/entry CRC chain of a recorded backup. */
int zd_port_backup_verify(struct zd_port_store *ps, uint32_t backup_id);
/* Explicit refusal helper: returns 1 only if this backup is independently
 * stored and therefore may be described as a backup. */
int zd_port_is_real_backup(const struct zd_port_store *ps, uint32_t backup_id);

/* ---- restore ---- */
int zd_port_restore(struct zd_port_store *ps, uint32_t backup_id,
                    struct zd_port_store *target);
/* Restore over a store that suffered corruption: every corrupt entry is
 * replaced from the backup and counted; clean entries are kept. */
int zd_port_restore_after_corruption(struct zd_port_store *ps,
                                     uint32_t backup_id,
                                     struct zd_port_store *target,
                                     uint32_t corrupt_mask);

#endif /* ZEROOS_DESKTOP_PORTABILITY_H */
