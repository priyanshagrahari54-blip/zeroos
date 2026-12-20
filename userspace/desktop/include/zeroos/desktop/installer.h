/* ZEROOS Installer and First-Boot Policy (Section AE).
 *
 * Closes the INSTALLER / FIRST BOOT gap: disk partitioning policy, destructive
 * operation confirmation, target disk identity validation, bootloader
 * installation transaction, filesystem creation transaction, interrupted
 * install recovery, first-boot initialization that is resumable and
 * idempotent, default user creation, default security settings, first-boot
 * resource budget and a strictly bounded first-boot indexer (the installer
 * never indexes the entire disk synchronously). Freestanding, fixed capacity,
 * no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_INSTALLER_H
#define ZEROOS_DESKTOP_INSTALLER_H

#include <stdint.h>

#define ZD_INS_MAX_PARTS 8
#define ZD_INS_NAME_CAP 32
#define ZD_INS_ID_CAP 48
#define ZD_INS_PATH_CAP 48
#define ZD_INS_INDEX_BUDGET 64
#define ZD_INS_FIRST_BOOT_BYTES (32U * 1024U * 1024U)

enum zd_ins_part_role {
    ZD_INS_PART_ESP = 0,
    ZD_INS_PART_ROOT,
    ZD_INS_PART_SWAP,
    ZD_INS_PART_DATA
};

enum zd_ins_txn_state {
    ZD_INS_TXN_IDLE = 0,
    ZD_INS_TXN_PREPARED,
    ZD_INS_TXN_COMMITTED,
    ZD_INS_TXN_ROLLED_BACK,
    ZD_INS_TXN_INTERRUPTED
};

enum zd_ins_firstboot_state {
    ZD_INS_BOOT_NOT_STARTED = 0,
    ZD_INS_BOOT_TIMEZONE,
    ZD_INS_BOOT_USER,
    ZD_INS_BOOT_SECURITY,
    ZD_INS_BOOT_INDEX,
    ZD_INS_BOOT_COMPLETE
};

struct zd_ins_partition {
    char name[ZD_INS_NAME_CAP];
    enum zd_ins_part_role role;
    uint64_t start_lba;
    uint64_t sector_count;
    uint8_t formatted;
    uint8_t in_use;
};

struct zd_ins_txn {
    char name[ZD_INS_NAME_CAP];
    enum zd_ins_txn_state state;
    uint32_t step;
    uint32_t total_steps;
    uint8_t in_use;
};

struct zd_ins_partition_plan {
    struct zd_ins_partition parts[ZD_INS_MAX_PARTS];
    uint32_t part_count;
    uint32_t preserved_count;
    uint64_t disk_sectors;
    char scheme[ZD_INS_NAME_CAP];
};

struct zd_ins_disk_identity {
    char model[ZD_INS_NAME_CAP];
    char serial[ZD_INS_ID_CAP];
    uint64_t sectors;
    uint64_t sector_size;
    uint8_t valid;
};

struct zd_ins {
    struct zd_ins_partition_plan plan;
    struct zd_ins_txn bootloader;
    struct zd_ins_txn filesystem;
    struct zd_ins_disk_identity expected_disk;
    struct zd_ins_disk_identity target_disk;
    char bootloader_stage[ZD_INS_PATH_CAP];
    uint32_t firstboot_state;
    uint32_t firstboot_resumes;
    uint32_t index_entries;
    uint32_t index_batches;
    uint32_t index_budget;
    uint32_t index_sync_full;
    uint32_t first_boot_bytes;
    char default_user[ZD_INS_NAME_CAP];
    uint32_t default_security;
    struct {
        uint32_t identity_checks;
        uint32_t identity_refusals;
        uint32_t confirmation_refusals;
        uint32_t transactions_committed;
        uint32_t transactions_rolled_back;
        uint32_t interrupted_recoveries;
        uint32_t firstboot_steps;
        uint32_t firstboot_idempotent_hits;
        uint32_t sync_full_refusals;
    } stats;
};

void zd_ins_init(struct zd_ins *in);

/* ---- disk partitioning policy ---- */
int zd_ins_plan_add(struct zd_ins *in, const char *name,
                    enum zd_ins_part_role role, uint64_t start_lba,
                    uint64_t sector_count);
int zd_ins_plan_validate(struct zd_ins *in, uint64_t disk_sectors);
/* A partition plan never contains overlapping or out-of-disk ranges. */
uint32_t zd_ins_plan_parts(const struct zd_ins *in);

/* ---- target disk identity validation ---- */
int zd_ins_disk_record(struct zd_ins *in, const char *model, const char *serial,
                       uint64_t sectors, uint64_t sector_size);
/* The target disk must match the expected identity (model, serial, geometry)
 * before any destructive step proceeds. */
int zd_ins_disk_validate(struct zd_ins *in);

/* ---- destructive-operation confirmation ---- */
/* Confirmation requires both an explicit confirmation token and the expected
 * disk serial, so an accidental click on the wrong disk is refused. */
int zd_ins_confirm_destructive(struct zd_ins *in, const char *confirmation,
                               const char *disk_serial);

/* ---- bootloader installation transaction ---- */
int zd_ins_bootloader_prepare(struct zd_ins *in, const char *stage_path);
int zd_ins_bootloader_commit(struct zd_ins *in);
int zd_ins_bootloader_interrupt(struct zd_ins *in);
int zd_ins_bootloader_rollback(struct zd_ins *in);

/* ---- filesystem creation transaction ---- */
int zd_ins_filesystem_prepare(struct zd_ins *in);
int zd_ins_filesystem_commit(struct zd_ins *in);
int zd_ins_filesystem_interrupt(struct zd_ins *in);
/* Interrupted-install recovery: resumes the interrupted transaction from its
 * recorded step and completes it deterministically. */
int zd_ins_recover_interrupted(struct zd_ins *in);

/* ---- first-boot initialization (resumable and idempotent) ---- */
int zd_ins_firstboot_step(struct zd_ins *in, uint32_t target_state);
/* Re-running a completed first-boot step is a no-op (idempotent): it returns
 * 0 and does not redo work, counted in firstboot_idempotent_hits. */
int zd_ins_firstboot_complete(const struct zd_ins *in);
uint32_t zd_ins_firstboot_state(const struct zd_ins *in);

/* ---- default user creation, default security, first-boot resources ---- */
int zd_ins_default_user(struct zd_ins *in, const char *username,
                        int admin);
int zd_ins_default_security(struct zd_ins *in, int firewall_on, int lock_screen,
                            int updates_auto);
uint32_t zd_ins_default_security_settings(const struct zd_ins *in);
int zd_ins_first_boot_budget(struct zd_ins *in, uint32_t bytes);
int zd_ins_first_boot_resources(const struct zd_ins *in, uint32_t *out_bytes);

/* ---- first-boot disk indexing ---- */
/* The first boot indexes in bounded batches; it never runs a synchronous
 * full-disk index (a request to do so is refused and counted). */
int zd_ins_index_set_budget(struct zd_ins *in, uint32_t max_entries);
int zd_ins_index_batch(struct zd_ins *in, uint32_t entries);
int zd_ins_index_sync_full(struct zd_ins *in);
int zd_ins_index_complete(const struct zd_ins *in);

#endif /* ZEROOS_DESKTOP_INSTALLER_H */
