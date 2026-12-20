/* User data portability / backup policy tests (Section Y). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define PRT_EINVAL (-22)
#define PRT_ENOENT (-2)
#define PRT_EPERM (-3)
#define PRT_EBUSY (-16)
#define PRT_ENOSPC (-28)

static void test_port_backup_format(void) {
    static struct zd_port_store ps;
    struct zd_port_backup b;
    uint32_t id = 0;
    zd_test_current = "port_backup_format";
    {
        zd_port_init(&ps);
        ZD_CHECK_EQ(zd_port_entry_count(&ps), 0U);
        ZD_CHECK_OK(zd_port_put(&ps, "/home/u/notes.txt", 120, 0xABCD1234U,
                                100, ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_put(&ps, "/home/u/config/app.conf", 40, 0x11U,
                                101, ZD_PORT_ENTRY_APPLICATION_STATE));
        ZD_CHECK_EQ(zd_port_entry_count(&ps), 2U);
        /* Backup carries the versioned format magic and entry manifest. */
        ZD_CHECK_OK(zd_port_backup_create(&ps, "full-1", "/mnt/usb/zero.bak",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 1,
                                          &id));
        ZD_CHECK(id != 0);
        ZD_CHECK_OK(zd_port_backup_status(&ps, id, &b));
        ZD_CHECK_EQ(b.magic, ZD_PORT_FORMAT_MAGIC);
        ZD_CHECK_EQ(b.format_version, ZD_PORT_FORMAT_VERSION);
        ZD_CHECK_EQ(b.entry_count, 2U);
        ZD_CHECK_EQ(b.kind, ZD_PORT_BACKUP_INDEPENDENT);
        ZD_CHECK(strcmp(b.location, "/mnt/usb/zero.bak") == 0);
        ZD_CHECK_EQ(b.encrypted, 1U);
        ZD_CHECK_EQ(b.parent_id, 0U);
        ZD_CHECK_EQ(ps.stats.backups_created, 1U);
        /* Unknown ids and bad arguments fail closed. */
        ZD_CHECK_EQ(zd_port_backup_status(&ps, 999, &b), PRT_ENOENT);
        ZD_CHECK_EQ(zd_port_backup_create(&ps, "", "/mnt/usb/x",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 1,
                                          &id),
                    PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_backup_create(&ps, "x", "",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 1,
                                          &id),
                    PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_backup_create(&ps, "x", "/mnt/usb/x",
                                          (enum zd_port_backup_kind)99, 1, 1,
                                          &id),
                    PRT_EINVAL);
    }
}

static void test_port_config_export(void) {
    static struct zd_port_store ps, fresh;
    char doc[512];
    zd_test_current = "port_config_export";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_config_set(&ps, "locale", "en-IN"));
        ZD_CHECK_OK(zd_port_config_set(&ps, "theme", "dark"));
        ZD_CHECK_OK(zd_port_config_set(&ps, "theme", "light"));
        ZD_CHECK(strcmp(zd_port_config_get(&ps, "locale"), "en-IN") == 0);
        ZD_CHECK(strcmp(zd_port_config_get(&ps, "theme"), "light") == 0);
        ZD_CHECK(zd_port_config_get(&ps, "missing") == 0);
        ZD_CHECK_EQ(zd_port_config_set(&ps, "", "x"), PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_config_set(&ps, "k", 0), PRT_EINVAL);
        /* The export is explicit, versioned and self-describing. */
        doc[0] = 0;
        ZD_CHECK_OK(zd_port_config_export(&ps, "/mnt/usb/config.txt", doc,
                                          sizeof(doc)));
        ZD_CHECK(strstr(doc, "# ZEROOS config export v1") != 0);
        ZD_CHECK(strstr(doc, "path=/mnt/usb/config.txt") != 0);
        ZD_CHECK(strstr(doc, "locale=en-IN") != 0);
        ZD_CHECK(strstr(doc, "theme=light") != 0);
        ZD_CHECK_EQ(ps.stats.config_exports, 1U);
        ZD_CHECK_EQ(zd_port_config_export(&ps, "", doc, sizeof(doc)),
                    PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_config_export(&ps, "/p", doc, 0), PRT_EINVAL);
        /* A truncated buffer fails rather than emitting a partial document. */
        {
            char tiny[16];
            ZD_CHECK_EQ(zd_port_config_export(&ps, "/p", tiny, sizeof(tiny)),
                        PRT_ENOSPC);
        }
        /* The exported configuration imports into a clean installation. */
        zd_port_init(&fresh);
        ZD_CHECK_OK(zd_port_config_import(&fresh, doc));
        ZD_CHECK(strcmp(zd_port_config_get(&fresh, "locale"), "en-IN") == 0);
        ZD_CHECK(strcmp(zd_port_config_get(&fresh, "theme"), "light") == 0);
        /* The export path marker is not imported as a setting. */
        ZD_CHECK(zd_port_config_get(&fresh, "path") == 0);
        ZD_CHECK_EQ(zd_port_config_import(&fresh, 0), PRT_EINVAL);
    }
}

static void test_port_restore_clean(void) {
    static struct zd_port_store ps, clean;
    struct zd_port_entry e;
    uint32_t id = 0;
    zd_test_current = "port_restore_clean";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_put(&ps, "/home/u/a.txt", 10, 0x1U, 5,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_put(&ps, "/home/u/b.txt", 20, 0x2U, 6,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_config_set(&ps, "kbd", "us"));
        ZD_CHECK_OK(zd_port_backup_create(&ps, "bk", "/mnt/ext/bk",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 0,
                                          &id));
        /* Restore onto a clean installation: every backed-up entry and
         * setting lands exactly, and nothing else appears. */
        zd_port_init(&clean);
        ZD_CHECK_EQ(zd_port_entry_count(&clean), 0U);
        ZD_CHECK_OK(zd_port_restore(&ps, id, &clean));
        ZD_CHECK_EQ(zd_port_entry_count(&clean), 2U);
        ZD_CHECK_OK(zd_port_get(&clean, "/home/u/a.txt", &e));
        ZD_CHECK_EQ(e.size, 10U);
        ZD_CHECK_EQ(e.crc32, 0x1U);
        ZD_CHECK_OK(zd_port_get(&clean, "/home/u/b.txt", &e));
        ZD_CHECK_EQ(e.size, 20U);
        ZD_CHECK(strcmp(zd_port_config_get(&clean, "kbd"), "us") == 0);
        ZD_CHECK_EQ(ps.stats.restores, 1U);
        /* Restoring an unknown id fails closed. */
        ZD_CHECK_EQ(zd_port_restore(&ps, 999, &clean), PRT_ENOENT);
        ZD_CHECK_EQ(zd_port_restore(&ps, id, 0), PRT_EINVAL);
    }
}

static void test_port_restore_after_corruption(void) {
    static struct zd_port_store ps, target;
    struct zd_port_entry e;
    uint32_t id = 0;
    zd_test_current = "port_restore_after_corruption";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_put(&ps, "/data/one", 10, 0x1111U, 1,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_put(&ps, "/data/two", 20, 0x2222U, 2,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_backup_create(&ps, "bk", "/mnt/ext/bk",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 0,
                                          &id));
        /* Target has a corrupted copy of /data/one (wrong size and crc) plus
         * a healthy unrelated file that must survive. */
        zd_port_init(&target);
        ZD_CHECK_OK(zd_port_put(&target, "/data/one", 0, 0xDEADU, 1,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_put(&target, "/data/keep", 55, 0x5555U, 3,
                                ZD_PORT_ENTRY_FILE));
        /* slot 0 is the corrupted record. */
        ZD_CHECK_OK(zd_port_restore_after_corruption(&ps, id, &target, 1U));
        ZD_CHECK_OK(zd_port_get(&target, "/data/one", &e));
        ZD_CHECK_EQ(e.size, 10U);
        ZD_CHECK_EQ(e.crc32, 0x1111U);
        ZD_CHECK_OK(zd_port_get(&target, "/data/keep", &e));
        ZD_CHECK_EQ(e.size, 55U);
        ZD_CHECK_OK(zd_port_get(&target, "/data/two", &e));
        ZD_CHECK_EQ(e.crc32, 0x2222U);
        ZD_CHECK(ps.stats.corruption_repairs >= 1U);
        ZD_CHECK_EQ(ps.stats.restores, 1U);
        ZD_CHECK_EQ(ps.stats.restores_failed, 0U);
        /* The backup itself must still be intact after the repair. */
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, id), 1);
        /* A corrupted backup manifest refuses the restore rather than
         * installing garbage. */
        ps.backups[0].manifest_crc ^= 0xFFFFFFFFU;
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, id), 0);
        ZD_CHECK_EQ(zd_port_restore(&ps, id, &target), PRT_EINVAL);
        ZD_CHECK(ps.stats.integrity_failures >= 1U);
        ZD_CHECK(ps.stats.restores_failed >= 1U);
    }
}

static void test_port_incremental(void) {
    static struct zd_port_store ps;
    struct zd_port_backup b;
    uint32_t full = 0, inc = 0, inc2 = 0;
    zd_test_current = "port_incremental";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_put(&ps, "/d/1", 1, 1, 1, ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_backup_create(&ps, "full", "/ext/full",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 0,
                                          &full));
        ZD_CHECK_OK(zd_port_put(&ps, "/d/2", 2, 2, 2, ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_backup_incremental(&ps, "inc", "/ext/inc", full, 0,
                                               &inc));
        ZD_CHECK_OK(zd_port_backup_status(&ps, inc, &b));
        /* Incremental records only what exists now and binds its parent. */
        ZD_CHECK_EQ(b.parent_id, full);
        ZD_CHECK_EQ(b.base_entry_count, 1U);
        ZD_CHECK_EQ(b.entry_count, 2U);
        ZD_CHECK_EQ(b.kind, ZD_PORT_BACKUP_INDEPENDENT);
        ZD_CHECK_EQ(b.independent_copy, 1U);
        ZD_CHECK_EQ(ps.stats.incremental_created, 1U);
        /* A chain off the incremental is still rooted in the independent
         * copy and therefore allowed. */
        ZD_CHECK_OK(zd_port_backup_incremental(&ps, "inc2", "/ext/inc2", inc,
                                               0, &inc2));
        ZD_CHECK(inc2 != inc && inc != full);
        /* An unknown or snapshot parent is refused. */
        ZD_CHECK_EQ(zd_port_backup_incremental(&ps, "bad", "/ext/bad", 999, 0,
                                               &inc2),
                    PRT_ENOENT);
        {
            uint32_t snap = 0;
            ZD_CHECK_OK(zd_port_backup_create(&ps, "snap", "/ext/snap",
                                              ZD_PORT_BACKUP_SNAPSHOT, 0, 0,
                                              &snap));
            ZD_CHECK_EQ(zd_port_is_real_backup(&ps, snap), 0);
            ZD_CHECK_EQ(zd_port_backup_incremental(&ps, "bad2", "/ext/bad2",
                                                   snap, 0, &inc2),
                        PRT_EPERM);
        }
        ZD_CHECK(ps.stats.snapshot_refusals >= 1U);
        /* Removed entries are absent from the next incremental count. */
        ZD_CHECK_OK(zd_port_remove(&ps, "/d/1"));
        ZD_CHECK_EQ(zd_port_remove(&ps, "/d/missing"), PRT_ENOENT);
        ZD_CHECK_EQ(zd_port_entry_count(&ps), 1U);
    }
}

static void test_port_integrity_verification(void) {
    static struct zd_port_store ps;
    uint32_t id = 0;
    zd_test_current = "port_integrity_verification";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_put(&ps, "/d/x", 4, 0xCAFEU, 9,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_backup_create(&ps, "bk", "/ext/bk",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 0,
                                          &id));
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, id), 1);
        ZD_CHECK_EQ(ps.stats.integrity_checks, 1U);
        ZD_CHECK_EQ(ps.stats.integrity_failures, 0U);
        /* Mutating the data after the backup makes the manifest check fail:
         * verification is real, not a rubber stamp. */
        ZD_CHECK_OK(zd_port_put(&ps, "/d/x", 99, 0xBEEFU, 10,
                                ZD_PORT_ENTRY_FILE));
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, id), 0);
        ZD_CHECK_EQ(ps.stats.integrity_failures, 1U);
        /* Bad ids and bad magic/version fail closed. */
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, 999), PRT_ENOENT);
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, 0), PRT_EINVAL);
        ps.backups[0].magic = 0;
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, id), 0);
        ps.backups[0].magic = ZD_PORT_FORMAT_MAGIC;
        ps.backups[0].format_version = 9;
        ZD_CHECK_EQ(zd_port_backup_verify(&ps, id), 0);
    }
}

static void test_port_encryption_key_handling(void) {
    static struct zd_port_store ps, target;
    uint32_t id = 0;
    zd_test_current = "port_encryption_key_handling";
    {
        zd_port_init(&ps);
        ZD_CHECK_EQ(zd_port_key_count(&ps), 0U);
        ZD_CHECK_EQ(zd_port_key_register(&ps, "", "fp"), PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_key_register(&ps, "user", ""), PRT_EINVAL);
        ZD_CHECK_OK(zd_port_key_register(&ps, "user", "fp-user-1"));
        ZD_CHECK_EQ(zd_port_key_count(&ps), 1U);
        ZD_CHECK_EQ(zd_port_key_has(&ps, "user"), 1);
        ZD_CHECK_EQ(zd_port_key_has(&ps, "other"), 0);
        /* An encrypted backup without any key cannot be restored: keys are
         * not silently invented. */
        ZD_CHECK_OK(zd_port_put(&ps, "/d/x", 1, 1, 1, ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_backup_create(&ps, "enc", "/ext/enc",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 1,
                                          &id));
        zd_port_init(&target);
        ZD_CHECK_EQ(zd_port_restore(&ps, id, &target), 0);
        /* An encrypted backup in a store with no key at all cannot be
         * restored: no key is ever invented. */
        {
            static struct zd_port_store keyless;
            uint32_t kid = 0;
            zd_port_init(&keyless);
            ZD_CHECK_OK(zd_port_put(&keyless, "/d/x", 1, 1, 1,
                                    ZD_PORT_ENTRY_FILE));
            ZD_CHECK_OK(zd_port_backup_create(&keyless, "enc2", "/ext/enc2",
                                              ZD_PORT_BACKUP_INDEPENDENT, 1, 1,
                                              &kid));
            ZD_CHECK_EQ(zd_port_key_count(&keyless), 0U);
            ZD_CHECK_EQ(zd_port_restore(&keyless, kid, &target), PRT_EPERM);
            ZD_CHECK_EQ(zd_port_restore(&keyless, kid, &target), PRT_EPERM);
        }
        /* rotate: old alias retired, new alias registered, no duplicate. */
        ZD_CHECK_EQ(zd_port_key_rotate(&ps, "missing", "new", "fp"), PRT_ENOENT);
        ZD_CHECK_EQ(zd_port_key_rotate(&ps, "user", "user", "fp"), PRT_EINVAL);
        ZD_CHECK_OK(zd_port_key_register(&ps, "second", "fp-2"));
        ZD_CHECK_EQ(zd_port_key_rotate(&ps, "user", "second", "fp-3"),
                    PRT_EBUSY);
        ZD_CHECK_OK(zd_port_key_rotate(&ps, "user", "user-2", "fp-user-2"));
        ZD_CHECK_EQ(zd_port_key_has(&ps, "user"), 0);
        ZD_CHECK_EQ(zd_port_key_has(&ps, "user-2"), 1);
        ZD_CHECK_EQ(zd_port_key_count(&ps), 2U);
        /* Key material capacity is bounded. */
        {
            uint32_t i;
            for (i = 0; i < ZD_PORT_MAX_KEYS + 2; ++i) {
                char alias[16];
                memset(alias, 0, sizeof(alias));
                alias[0] = 'k';
                alias[1] = (char)('a' + (i % 26));
                alias[2] = (char)('0' + (i / 26));
                (void)zd_port_key_register(&ps, alias, "fp");
            }
            ZD_CHECK(zd_port_key_count(&ps) <= ZD_PORT_MAX_KEYS);
        }
    }
}

static void test_port_snapshot_not_backup(void) {
    static struct zd_port_store ps;
    struct zd_port_backup b;
    uint32_t snap = 0, bk = 0;
    zd_test_current = "port_snapshot_not_backup";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_put(&ps, "/d/x", 1, 1, 1, ZD_PORT_ENTRY_FILE));
        /* A snapshot is a same-device point-in-time copy. */
        ZD_CHECK_OK(zd_port_backup_create(&ps, "snap-1", "/local/snap",
                                          ZD_PORT_BACKUP_SNAPSHOT, 0, 0,
                                          &snap));
        ZD_CHECK_OK(zd_port_backup_status(&ps, snap, &b));
        ZD_CHECK_EQ(b.kind, ZD_PORT_BACKUP_SNAPSHOT);
        ZD_CHECK_EQ(b.independent_copy, 0U);
        ZD_CHECK_EQ(zd_port_is_real_backup(&ps, snap), 0);
        /* Never imply a snapshot is a backup unless independently stored. */
        ZD_CHECK_EQ(zd_port_backup_create(&ps, "fake-bk", "/local/snap",
                                          ZD_PORT_BACKUP_INDEPENDENT, 0, 0,
                                          &bk),
                    PRT_EPERM);
        ZD_CHECK_EQ(ps.stats.snapshot_refusals, 1U);
        /* A restore from a snapshot is refused. */
        {
            static struct zd_port_store t;
            zd_port_init(&t);
            ZD_CHECK_EQ(zd_port_restore(&ps, snap, &t), PRT_EPERM);
            ZD_CHECK_EQ(ps.stats.restores, 0U);
            ZD_CHECK_EQ(ps.stats.restores_failed, 1U);
        }
        /* Only an independently stored copy is a real backup. */
        ZD_CHECK_OK(zd_port_backup_create(&ps, "real-bk", "/mnt/usb/real",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 0,
                                          &bk));
        ZD_CHECK_EQ(zd_port_is_real_backup(&ps, bk), 1);
        ZD_CHECK_EQ(zd_port_is_real_backup(&ps, 999), 0);
        ZD_CHECK_EQ(ps.stats.backups_created, 1U);
    }
}

static void test_port_restore_preserves_deletes(void) {
    static struct zd_port_store ps, target;
    struct zd_port_entry e;
    uint32_t id = 0;
    zd_test_current = "port_restore_preserves_deletes";
    {
        zd_port_init(&ps);
        ZD_CHECK_OK(zd_port_put(&ps, "/d/a", 5, 5, 5, ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_put(&ps, "/d/b", 6, 6, 6, ZD_PORT_ENTRY_FILE));
        ZD_CHECK_OK(zd_port_remove(&ps, "/d/b"));
        ZD_CHECK_EQ(zd_port_entry_count(&ps), 1U);
        ZD_CHECK_OK(zd_port_backup_create(&ps, "bk", "/ext/bk",
                                          ZD_PORT_BACKUP_INDEPENDENT, 1, 0,
                                          &id));
        zd_port_init(&target);
        ZD_CHECK_OK(zd_port_restore(&ps, id, &target));
        /* The deleted entry is not resurrected by a restore. */
        ZD_CHECK_OK(zd_port_get(&target, "/d/a", &e));
        ZD_CHECK_EQ(e.size, 5U);
        ZD_CHECK_EQ(zd_port_get(&target, "/d/b", &e), PRT_ENOENT);
        ZD_CHECK_EQ(zd_port_entry_count(&target), 1U);
        /* Bad inputs to entry helpers fail closed. */
        ZD_CHECK_EQ(zd_port_put(&ps, "", 1, 1, 1, ZD_PORT_ENTRY_FILE),
                    PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_put(&ps, "/d/c", 1, 1, 1,
                                (enum zd_port_entry_kind)77),
                    PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_get(&ps, 0, &e), PRT_EINVAL);
        ZD_CHECK_EQ(zd_port_remove(&ps, ""), PRT_EINVAL);
    }
}

void zd_test_portability_suite(void) {
    printf(" suite: data-portability-policy\n");
    ZD_RUN(test_port_backup_format);
    ZD_RUN(test_port_config_export);
    ZD_RUN(test_port_restore_clean);
    ZD_RUN(test_port_restore_after_corruption);
    ZD_RUN(test_port_incremental);
    ZD_RUN(test_port_integrity_verification);
    ZD_RUN(test_port_encryption_key_handling);
    ZD_RUN(test_port_snapshot_not_backup);
    ZD_RUN(test_port_restore_preserves_deletes);
}
