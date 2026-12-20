/* ZEROOS Installer and First-Boot Policy (Section AE). */
#include <zeroos/desktop/installer.h>

#define INS_EINVAL (-22)
#define INS_ENOENT (-2)
#define INS_EPERM (-3)
#define INS_EBUSY (-16)
#define INS_ENOSPC (-28)

static uint32_t ins_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int ins_eq(const char *a, const char *b) {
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

static void ins_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_ins_init(struct zd_ins *in) {
    uint32_t i;
    if (!in)
        return;
    for (i = 0; i < (uint32_t)sizeof(*in); ++i)
        ((uint8_t *)in)[i] = 0;
    ins_copy(in->plan.scheme, "gpt", sizeof(in->plan.scheme));
    in->index_budget = ZD_INS_INDEX_BUDGET;
    in->first_boot_bytes = ZD_INS_FIRST_BOOT_BYTES;
    in->bootloader.state = ZD_INS_TXN_IDLE;
    in->filesystem.state = ZD_INS_TXN_IDLE;
    in->firstboot_state = ZD_INS_BOOT_NOT_STARTED;
    /* Secure defaults out of the box: firewall on, screen lock on, automatic
     * updates on. Never shipped insecure. */
    in->default_security = 0x7U;
}

/* ---- disk partitioning policy ---- */
int zd_ins_plan_add(struct zd_ins *in, const char *name,
                    enum zd_ins_part_role role, uint64_t start_lba,
                    uint64_t sector_count) {
    uint32_t i;
    if (!in || !name || !name[0] || sector_count == 0)
        return INS_EINVAL;
    if (role != ZD_INS_PART_ESP && role != ZD_INS_PART_ROOT &&
        role != ZD_INS_PART_SWAP && role != ZD_INS_PART_DATA)
        return INS_EINVAL;
    if (ins_len(name) + 1 > ZD_INS_NAME_CAP)
        return INS_EINVAL;
    if (in->plan.part_count >= ZD_INS_MAX_PARTS)
        return INS_ENOSPC;
    /* No two partitions may overlap on the same disk. */
    for (i = 0; i < in->plan.part_count; ++i) {
        const struct zd_ins_partition *p = &in->plan.parts[i];
        uint64_t a0 = p->start_lba, a1 = p->start_lba + p->sector_count;
        uint64_t b0 = start_lba, b1 = start_lba + sector_count;
        if (!p->in_use)
            continue;
        if (b0 < a1 && a0 < b1)
            return INS_EINVAL; /* overlap */
    }
    in->plan.parts[in->plan.part_count].role = role;
    ins_copy(in->plan.parts[in->plan.part_count].name, name,
             sizeof(in->plan.parts[in->plan.part_count].name));
    in->plan.parts[in->plan.part_count].start_lba = start_lba;
    in->plan.parts[in->plan.part_count].sector_count = sector_count;
    in->plan.parts[in->plan.part_count].formatted = 0;
    in->plan.parts[in->plan.part_count].in_use = 1;
    in->plan.part_count++;
    return 0;
}

int zd_ins_plan_validate(struct zd_ins *in, uint64_t disk_sectors) {
    uint32_t i;
    int has_root = 0, has_esp = 0;
    if (!in || disk_sectors == 0)
        return INS_EINVAL;
    if (in->plan.part_count == 0)
        return INS_EINVAL;
    in->plan.disk_sectors = disk_sectors;
    for (i = 0; i < in->plan.part_count; ++i) {
        const struct zd_ins_partition *p = &in->plan.parts[i];
        if (!p->in_use)
            continue;
        if (p->start_lba + p->sector_count > disk_sectors ||
            p->start_lba + p->sector_count < p->start_lba)
            return INS_EINVAL; /* beyond the disk or overflow */
        if (p->role == ZD_INS_PART_ROOT)
            has_root = 1;
        if (p->role == ZD_INS_PART_ESP)
            has_esp = 1;
    }
    /* An install plan needs both a root filesystem and an ESP. */
    if (!has_root || !has_esp)
        return INS_EINVAL;
    return 0;
}

uint32_t zd_ins_plan_parts(const struct zd_ins *in) {
    return in ? in->plan.part_count : 0U;
}

/* ---- target disk identity validation ---- */
int zd_ins_disk_record(struct zd_ins *in, const char *model, const char *serial,
                       uint64_t sectors, uint64_t sector_size) {
    struct zd_ins_disk_identity id;
    if (!in || !model || !model[0] || !serial || !serial[0] || sectors == 0 ||
        (sector_size != 512 && sector_size != 4096))
        return INS_EINVAL;
    if (ins_len(model) + 1 > ZD_INS_NAME_CAP ||
        ins_len(serial) + 1 > ZD_INS_ID_CAP)
        return INS_EINVAL;
    (void)id;
    ins_copy(in->expected_disk.model, model, sizeof(in->expected_disk.model));
    ins_copy(in->expected_disk.serial, serial, sizeof(in->expected_disk.serial));
    in->expected_disk.sectors = sectors;
    in->expected_disk.sector_size = sector_size;
    in->expected_disk.valid = 1;
    in->target_disk = in->expected_disk;
    return 0;
}

int zd_ins_disk_validate(struct zd_ins *in) {
    if (!in || !in->expected_disk.valid)
        return INS_EINVAL;
    in->stats.identity_checks++;
    if (!in->target_disk.valid ||
        !ins_eq(in->target_disk.model, in->expected_disk.model) ||
        !ins_eq(in->target_disk.serial, in->expected_disk.serial) ||
        in->target_disk.sectors != in->expected_disk.sectors ||
        in->target_disk.sector_size != in->expected_disk.sector_size) {
        in->stats.identity_refusals++;
        return INS_EPERM;
    }
    return 0;
}

/* ---- destructive-operation confirmation ---- */
int zd_ins_confirm_destructive(struct zd_ins *in, const char *confirmation,
                               const char *disk_serial) {
    if (!in || !confirmation || !confirmation[0] || !disk_serial ||
        !disk_serial[0]) {
        if (in)
            in->stats.confirmation_refusals++;
        return INS_EINVAL;
    }
    /* The confirmation must name the exact disk serial being erased: a
     * confirmation for a different disk is refused. */
    if (!ins_eq(disk_serial, in->expected_disk.serial) ||
        !ins_eq(confirmation, in->expected_disk.serial)) {
        in->stats.confirmation_refusals++;
        return INS_EPERM;
    }
    return 0;
}

/* ---- transaction helpers ---- */
static int ins_txn_prepare(struct zd_ins_txn *t, const char *name,
                           uint32_t total) {
    if (t->state != ZD_INS_TXN_IDLE && t->state != ZD_INS_TXN_ROLLED_BACK)
        return INS_EBUSY;
    ins_copy(t->name, name, sizeof(t->name));
    t->state = ZD_INS_TXN_PREPARED;
    t->step = 0;
    t->total_steps = total;
    t->in_use = 1;
    return 0;
}

static int ins_txn_commit(struct zd_ins_txn *t) {
    if (t->state != ZD_INS_TXN_PREPARED && t->state != ZD_INS_TXN_INTERRUPTED)
        return INS_EBUSY;
    t->step = t->total_steps;
    t->state = ZD_INS_TXN_COMMITTED;
    return 0;
}

int zd_ins_bootloader_prepare(struct zd_ins *in, const char *stage_path) {
    int rc;
    if (!in || !stage_path || !stage_path[0] ||
        ins_len(stage_path) + 1 > ZD_INS_PATH_CAP)
        return INS_EINVAL;
    /* A bootloader install requires the confirmed disk identity first. */
    if (in->expected_disk.valid == 0)
        return INS_EPERM;
    rc = ins_txn_prepare(&in->bootloader, "bootloader", 2);
    if (rc != 0)
        return rc;
    ins_copy(in->bootloader_stage, stage_path, sizeof(in->bootloader_stage));
    in->bootloader.step = 1;
    return 0;
}

int zd_ins_bootloader_commit(struct zd_ins *in) {
    int rc;
    if (!in)
        return INS_EINVAL;
    rc = ins_txn_commit(&in->bootloader);
    if (rc == 0)
        in->stats.transactions_committed++;
    return rc;
}

int zd_ins_bootloader_interrupt(struct zd_ins *in) {
    if (!in || (in->bootloader.state != ZD_INS_TXN_PREPARED &&
                in->bootloader.state != ZD_INS_TXN_COMMITTED))
        return INS_EBUSY;
    in->bootloader.state = ZD_INS_TXN_INTERRUPTED;
    return 0;
}

int zd_ins_bootloader_rollback(struct zd_ins *in) {
    if (!in)
        return INS_EINVAL;
    if (in->bootloader.state == ZD_INS_TXN_IDLE ||
        in->bootloader.state == ZD_INS_TXN_ROLLED_BACK)
        return INS_ENOENT;
    in->bootloader.state = ZD_INS_TXN_ROLLED_BACK;
    in->bootloader.step = 0;
    in->stats.transactions_rolled_back++;
    return 0;
}

/* ---- filesystem creation transaction ---- */
int zd_ins_filesystem_prepare(struct zd_ins *in) {
    int rc;
    if (!in)
        return INS_EINVAL;
    if (in->plan.part_count == 0 || in->plan.disk_sectors == 0)
        return INS_EINVAL;
    rc = ins_txn_prepare(&in->filesystem, "filesystem", 3);
    if (rc != 0)
        return rc;
    in->filesystem.step = 1;
    return 0;
}

int zd_ins_filesystem_commit(struct zd_ins *in) {
    uint32_t i;
    int rc;
    if (!in)
        return INS_EINVAL;
    rc = ins_txn_commit(&in->filesystem);
    if (rc != 0)
        return rc;
    /* Committing the filesystem creation marks every planned partition
     * formatted. */
    for (i = 0; i < in->plan.part_count; ++i)
        if (in->plan.parts[i].in_use)
            in->plan.parts[i].formatted = 1;
    in->stats.transactions_committed++;
    return 0;
}

int zd_ins_filesystem_interrupt(struct zd_ins *in) {
    if (!in || (in->filesystem.state != ZD_INS_TXN_PREPARED &&
                in->filesystem.state != ZD_INS_TXN_COMMITTED))
        return INS_EBUSY;
    in->filesystem.state = ZD_INS_TXN_INTERRUPTED;
    return 0;
}

int zd_ins_recover_interrupted(struct zd_ins *in) {
    uint32_t i;
    if (!in)
        return INS_EINVAL;
    if (in->bootloader.state == ZD_INS_TXN_INTERRUPTED) {
        if (ins_txn_commit(&in->bootloader) != 0)
            return INS_EBUSY;
        in->stats.transactions_committed++;
        in->stats.interrupted_recoveries++;
    }
    if (in->filesystem.state == ZD_INS_TXN_INTERRUPTED) {
        if (ins_txn_commit(&in->filesystem) != 0)
            return INS_EBUSY;
        for (i = 0; i < in->plan.part_count; ++i)
            if (in->plan.parts[i].in_use)
                in->plan.parts[i].formatted = 1;
        in->stats.transactions_committed++;
        in->stats.interrupted_recoveries++;
    }
    return 0;
}

/* ---- first-boot initialization ---- */
int zd_ins_firstboot_step(struct zd_ins *in, uint32_t target_state) {
    if (!in || target_state > ZD_INS_BOOT_COMPLETE)
        return INS_EINVAL;
    if (target_state == ZD_INS_BOOT_NOT_STARTED)
        return INS_EINVAL;
    /* The step order is fixed; each advance is one step and never skips. */
    if (target_state > in->firstboot_state + 1U)
        return INS_EINVAL;
    if (target_state <= in->firstboot_state) {
        /* Idempotent: re-running a completed (or earlier) step is a no-op and
         * does not redo the work. */
        in->stats.firstboot_idempotent_hits++;
        return 0;
    }
    in->firstboot_state = target_state;
    in->stats.firstboot_steps++;
    if (target_state == ZD_INS_BOOT_USER && in->default_user[0] == 0) {
        ins_copy(in->default_user, "user", sizeof(in->default_user));
    }
    if (target_state == ZD_INS_BOOT_COMPLETE)
        in->firstboot_resumes = 0;
    return 0;
}

int zd_ins_firstboot_complete(const struct zd_ins *in) {
    return in && in->firstboot_state == ZD_INS_BOOT_COMPLETE;
}

uint32_t zd_ins_firstboot_state(const struct zd_ins *in) {
    return in ? in->firstboot_state : ZD_INS_BOOT_NOT_STARTED;
}

/* ---- default user, default security, first-boot resources ---- */
int zd_ins_default_user(struct zd_ins *in, const char *username, int admin) {
    if (!in || !username || !username[0] ||
        ins_len(username) + 1 > ZD_INS_NAME_CAP)
        return INS_EINVAL;
    if (ins_eq(username, "root"))
        return INS_EINVAL; /* no implicit root login user */
    ins_copy(in->default_user, username, sizeof(in->default_user));
    in->default_security = admin ? (in->default_security | 0x8U)
                                 : (in->default_security & ~0x8U);
    return 0;
}

int zd_ins_default_security(struct zd_ins *in, int firewall_on, int lock_screen,
                            int updates_auto) {
    if (!in)
        return INS_EINVAL;
    /* Default security is always secure: firewall, lock screen and automatic
     * updates are on unless a policy explicitly turns a feature off, and the
     * firewall can never be turned off by default. */
    if (!firewall_on)
        return INS_EPERM;
    in->default_security = 1U; /* firewall */
    if (lock_screen)
        in->default_security |= 2U;
    if (updates_auto)
        in->default_security |= 4U;
    return 0;
}

uint32_t zd_ins_default_security_settings(const struct zd_ins *in) {
    /* count the set bits of default_security */
    uint32_t bits = in ? in->default_security : 0U, n = 0;
    while (bits) {
        n += bits & 1U;
        bits >>= 1;
    }
    return n;
}

int zd_ins_first_boot_budget(struct zd_ins *in, uint32_t bytes) {
    if (!in || bytes == 0 || bytes > ZD_INS_FIRST_BOOT_BYTES)
        return INS_EINVAL;
    in->first_boot_bytes = bytes;
    return 0;
}

int zd_ins_first_boot_resources(const struct zd_ins *in,
                                uint32_t *out_bytes) {
    if (!in)
        return INS_EINVAL;
    if (out_bytes)
        *out_bytes = in->first_boot_bytes;
    return 0;
}

/* ---- first-boot disk indexing ---- */
int zd_ins_index_set_budget(struct zd_ins *in, uint32_t max_entries) {
    if (!in || max_entries == 0)
        return INS_EINVAL;
    in->index_budget = max_entries;
    return 0;
}

int zd_ins_index_batch(struct zd_ins *in, uint32_t entries) {
    if (!in)
        return INS_EINVAL;
    if (entries == 0)
        return INS_EINVAL;
    /* Bounded batches: a single batch may not exceed the configured budget,
     * so first boot never indexes the whole disk in one synchronous pass. */
    if (entries > in->index_budget)
        return INS_ENOSPC;
    if (in->index_entries + entries > in->index_budget * 4U)
        return INS_ENOSPC;
    in->index_entries += entries;
    in->index_batches++;
    return 0;
}

int zd_ins_index_sync_full(struct zd_ins *in) {
    if (!in)
        return INS_EINVAL;
    /* The installer never runs a synchronous full-disk index on first boot:
     * the request is refused and counted. */
    in->stats.sync_full_refusals++;
    return INS_EPERM;
}

int zd_ins_index_complete(const struct zd_ins *in) {
    return in && in->index_batches > 0 && in->index_entries > 0;
}
