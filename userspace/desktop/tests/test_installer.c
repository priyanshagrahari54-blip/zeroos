/* Installer and first-boot policy tests (Section AE). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define INS_EINVAL (-22)
#define INS_ENOENT (-2)
#define INS_EPERM (-3)
#define INS_EBUSY (-16)
#define INS_ENOSPC (-28)

static void test_ins_partitioning_policy(void) {
    static struct zd_ins in;
    zd_test_current = "ins_partitioning_policy";
    {
        zd_ins_init(&in);
        ZD_CHECK_EQ(zd_ins_plan_parts(&in), 0U);
        /* A plan needs an ESP and a root, and never overlaps or exceeds the
         * disk. */
        ZD_CHECK_OK(zd_ins_plan_add(&in, "esp", ZD_INS_PART_ESP, 2048, 204800));
        ZD_CHECK_EQ(zd_ins_plan_validate(&in, 1000000), INS_EINVAL);
        ZD_CHECK_OK(zd_ins_plan_add(&in, "root", ZD_INS_PART_ROOT, 206848,
                                    790000));
        ZD_CHECK_EQ(zd_ins_plan_validate(&in, 1000000), 0);
        /* Overlap refused. */
        ZD_CHECK_EQ(zd_ins_plan_add(&in, "overlap", ZD_INS_PART_DATA, 300000,
                                    1000),
                    INS_EINVAL);
        /* Beyond the disk refused at validation. */
        ZD_CHECK_OK(zd_ins_plan_add(&in, "data", ZD_INS_PART_DATA, 997000,
                                    10000));
        ZD_CHECK_EQ(zd_ins_plan_validate(&in, 1000000), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_plan_validate(&in, 1007000), 0);
        ZD_CHECK_EQ(zd_ins_plan_parts(&in), 3U);
        ZD_CHECK_EQ(zd_ins_plan_add(&in, "", ZD_INS_PART_ROOT, 0, 1),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_plan_add(&in, "z", ZD_INS_PART_ROOT, 0, 0),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_plan_add(&in, "z", (enum zd_ins_part_role)9, 0, 1),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_plan_validate(&in, 0), INS_EINVAL);
    }
}

static void test_ins_destructive_confirmation(void) {
    static struct zd_ins in;
    zd_test_current = "ins_destructive_confirmation";
    {
        zd_ins_init(&in);
        ZD_CHECK_OK(zd_ins_disk_record(&in, "ZEROOS-DISK", "SN-ABC123", 1000000,
                                       512));
        /* Confirmation requires naming the exact disk serial. */
        ZD_CHECK_EQ(zd_ins_confirm_destructive(&in, "", "SN-ABC123"),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_confirm_destructive(&in, "SN-ABC123", ""),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_confirm_destructive(&in, "SN-OTHER", "SN-ABC123"),
                    INS_EPERM);
        ZD_CHECK_EQ(zd_ins_confirm_destructive(&in, "SN-ABC123", "SN-OTHER"),
                    INS_EPERM);
        ZD_CHECK(in.stats.confirmation_refusals >= 4U);
        ZD_CHECK_EQ(zd_ins_confirm_destructive(&in, "SN-ABC123", "SN-ABC123"),
                    0);
    }
}

static void test_ins_disk_identity_validation(void) {
    static struct zd_ins in;
    zd_test_current = "ins_disk_identity_validation";
    {
        zd_ins_init(&in);
        /* No identity recorded: validation fails closed. */
        ZD_CHECK_EQ(zd_ins_disk_validate(&in), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_disk_record(&in, "", "SN-1", 100, 512),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_disk_record(&in, "M", "", 100, 512), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_disk_record(&in, "M", "SN-1", 0, 512), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_disk_record(&in, "M", "SN-1", 100, 1024),
                    INS_EINVAL);
        ZD_CHECK_OK(zd_ins_disk_record(&in, "M-SSD", "SN-1", 100, 512));
        ZD_CHECK_EQ(zd_ins_disk_validate(&in), 0);
        ZD_CHECK_EQ(in.stats.identity_checks, 1U);
        /* A mismatching target identity (different serial) is refused. */
        in.target_disk.serial[0] = 'X';
        ZD_CHECK_EQ(zd_ins_disk_validate(&in), INS_EPERM);
        ZD_CHECK(in.stats.identity_refusals >= 1U);
        /* A mismatching geometry is refused too. */
        in.target_disk = in.expected_disk;
        in.target_disk.sectors = 999;
        ZD_CHECK_EQ(zd_ins_disk_validate(&in), INS_EPERM);
        in.target_disk = in.expected_disk;
        in.target_disk.sector_size = 4096;
        ZD_CHECK_EQ(zd_ins_disk_validate(&in), INS_EPERM);
        in.target_disk = in.expected_disk;
        ZD_CHECK_EQ(zd_ins_disk_validate(&in), 0);
    }
}

static void test_ins_bootloader_transaction(void) {
    static struct zd_ins in;
    zd_test_current = "ins_bootloader_transaction";
    {
        zd_ins_init(&in);
        /* A bootloader install requires the validated disk identity first. */
        ZD_CHECK_EQ(zd_ins_bootloader_prepare(&in, "/boot/limine.bin"),
                    INS_EPERM);
        ZD_CHECK_OK(zd_ins_disk_record(&in, "M", "SN-1", 1000, 512));
        ZD_CHECK_EQ(zd_ins_bootloader_prepare(&in, ""), INS_EINVAL);
        ZD_CHECK_OK(zd_ins_bootloader_prepare(&in, "/boot/limine.bin"));
        ZD_CHECK_EQ(in.bootloader.state, ZD_INS_TXN_PREPARED);
        ZD_CHECK_EQ(in.bootloader.step, 1U);
        /* A second prepare while one is in flight is refused. */
        ZD_CHECK_EQ(zd_ins_bootloader_prepare(&in, "/boot/other.bin"),
                    INS_EBUSY);
        ZD_CHECK_OK(zd_ins_bootloader_commit(&in));
        ZD_CHECK_EQ(in.bootloader.state, ZD_INS_TXN_COMMITTED);
        ZD_CHECK_EQ(in.stats.transactions_committed, 1U);
        ZD_CHECK_EQ(zd_ins_bootloader_commit(&in), INS_EBUSY);
        /* Rollback of an interrupted bootloader install is possible. */
        ZD_CHECK_OK(zd_ins_bootloader_interrupt(&in));
        ZD_CHECK_EQ(in.bootloader.state, ZD_INS_TXN_INTERRUPTED);
        ZD_CHECK_OK(zd_ins_bootloader_rollback(&in));
        ZD_CHECK_EQ(in.bootloader.state, ZD_INS_TXN_ROLLED_BACK);
        ZD_CHECK_EQ(in.stats.transactions_rolled_back, 1U);
        ZD_CHECK_EQ(zd_ins_bootloader_rollback(&in), INS_ENOENT);
    }
}

static void test_ins_filesystem_transaction(void) {
    static struct zd_ins in;
    zd_test_current = "ins_filesystem_transaction";
    {
        zd_ins_init(&in);
        /* Filesystem creation needs a validated partition plan. */
        ZD_CHECK_EQ(zd_ins_filesystem_prepare(&in), INS_EINVAL);
        ZD_CHECK_OK(zd_ins_plan_add(&in, "esp", ZD_INS_PART_ESP, 2048, 2048));
        ZD_CHECK_OK(zd_ins_plan_add(&in, "root", ZD_INS_PART_ROOT, 4096, 10000));
        ZD_CHECK_OK(zd_ins_plan_validate(&in, 20000));
        ZD_CHECK_OK(zd_ins_filesystem_prepare(&in));
        ZD_CHECK_EQ(in.filesystem.state, ZD_INS_TXN_PREPARED);
        /* Partitions are not marked formatted until the transaction commits. */
        ZD_CHECK_EQ(in.plan.parts[0].formatted, 0U);
        ZD_CHECK_OK(zd_ins_filesystem_commit(&in));
        ZD_CHECK_EQ(in.filesystem.state, ZD_INS_TXN_COMMITTED);
        ZD_CHECK_EQ(in.plan.parts[0].formatted, 1U);
        ZD_CHECK_EQ(in.plan.parts[1].formatted, 1U);
        ZD_CHECK_EQ(zd_ins_filesystem_prepare(&in), INS_EBUSY);
        ZD_CHECK_EQ(in.stats.transactions_committed, 1U);
    }
}

static void test_ins_interrupted_install_recovery(void) {
    static struct zd_ins in;
    zd_test_current = "ins_interrupted_install_recovery";
    {
        zd_ins_init(&in);
        ZD_CHECK_OK(zd_ins_disk_record(&in, "M", "SN-1", 20000, 512));
        ZD_CHECK_OK(zd_ins_plan_add(&in, "esp", ZD_INS_PART_ESP, 2048, 2048));
        ZD_CHECK_OK(zd_ins_plan_add(&in, "root", ZD_INS_PART_ROOT, 4096, 10000));
        ZD_CHECK_OK(zd_ins_plan_validate(&in, 20000));
        ZD_CHECK_OK(zd_ins_bootloader_prepare(&in, "/boot/limine.bin"));
        ZD_CHECK_OK(zd_ins_bootloader_interrupt(&in));
        ZD_CHECK_OK(zd_ins_filesystem_prepare(&in));
        ZD_CHECK_OK(zd_ins_filesystem_interrupt(&in));
        ZD_CHECK_EQ(in.bootloader.state, ZD_INS_TXN_INTERRUPTED);
        ZD_CHECK_EQ(in.filesystem.state, ZD_INS_TXN_INTERRUPTED);
        /* Recovery resumes both interrupted transactions deterministically. */
        ZD_CHECK_OK(zd_ins_recover_interrupted(&in));
        ZD_CHECK_EQ(in.bootloader.state, ZD_INS_TXN_COMMITTED);
        ZD_CHECK_EQ(in.filesystem.state, ZD_INS_TXN_COMMITTED);
        ZD_CHECK_EQ(in.plan.parts[0].formatted, 1U);
        ZD_CHECK_EQ(in.plan.parts[1].formatted, 1U);
        ZD_CHECK(in.stats.interrupted_recoveries >= 2U);
        /* Recovery is idempotent: a clean state needs no further recovery and
         * counts nothing further. */
        {
            uint32_t before = in.stats.interrupted_recoveries;
            ZD_CHECK_OK(zd_ins_recover_interrupted(&in));
            ZD_CHECK_EQ(in.stats.interrupted_recoveries, before);
        }
    }
}

static void test_ins_first_boot_initialization(void) {
    static struct zd_ins in;
    zd_test_current = "ins_first_boot_initialization";
    {
        zd_ins_init(&in);
        ZD_CHECK_EQ(zd_ins_firstboot_state(&in), ZD_INS_BOOT_NOT_STARTED);
        ZD_CHECK_EQ(zd_ins_firstboot_complete(&in), 0);
        /* Steps are ordered and cannot be skipped. */
        ZD_CHECK_EQ(zd_ins_firstboot_step(&in, ZD_INS_BOOT_USER), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_firstboot_step(&in, ZD_INS_BOOT_NOT_STARTED),
                    INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_firstboot_step(&in, 99), INS_EINVAL);
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_TIMEZONE));
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_USER));
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_SECURITY));
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_INDEX));
        ZD_CHECK_EQ(zd_ins_firstboot_complete(&in), 0);
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_COMPLETE));
        ZD_CHECK_EQ(zd_ins_firstboot_complete(&in), 1);
        ZD_CHECK_EQ(zd_ins_firstboot_state(&in), ZD_INS_BOOT_COMPLETE);
        ZD_CHECK_EQ(in.stats.firstboot_steps, 5U);
        /* The default user exists after the user step. */
        ZD_CHECK(in.default_user[0] != 0);
    }
}

static void test_ins_first_boot_resumable_idempotent(void) {
    static struct zd_ins in;
    zd_test_current = "ins_first_boot_resumable_idempotent";
    {
        zd_ins_init(&in);
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_TIMEZONE));
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_USER));
        /* Power loss mid-way: state persists and resuming continues from the
         * recorded step without redoing earlier work. */
        in.firstboot_resumes = 1;
        ZD_CHECK_EQ(zd_ins_firstboot_state(&in), ZD_INS_BOOT_USER);
        /* Re-running a completed step is idempotent (no-op, counted). */
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_TIMEZONE));
        ZD_CHECK_EQ(in.stats.firstboot_idempotent_hits, 1U);
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_USER));
        ZD_CHECK_EQ(in.stats.firstboot_idempotent_hits, 2U);
        ZD_CHECK_EQ(in.stats.firstboot_steps, 2U);
        /* Continue to completion after the interruption. */
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_SECURITY));
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_INDEX));
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_COMPLETE));
        ZD_CHECK_EQ(zd_ins_firstboot_complete(&in), 1);
        ZD_CHECK_EQ(in.firstboot_resumes, 0U);
        /* Once complete, every step is a no-op and state never regresses. */
        ZD_CHECK_OK(zd_ins_firstboot_step(&in, ZD_INS_BOOT_INDEX));
        ZD_CHECK_EQ(zd_ins_firstboot_state(&in), ZD_INS_BOOT_COMPLETE);
        ZD_CHECK_EQ(in.stats.firstboot_steps, 5U);
    }
}

static void test_ins_default_user_creation(void) {
    static struct zd_ins in;
    zd_test_current = "ins_default_user_creation";
    {
        zd_ins_init(&in);
        /* The default user has a name; root is not an implicit login user. */
        ZD_CHECK_EQ(zd_ins_default_user(&in, "", 1), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_default_user(&in, "root", 1), INS_EINVAL);
        ZD_CHECK_OK(zd_ins_default_user(&in, "priya", 1));
        ZD_CHECK(strcmp(in.default_user, "priya") == 0);
        ZD_CHECK_EQ((in.default_security & 0x8U) != 0, 1);
        ZD_CHECK_OK(zd_ins_default_user(&in, "guest", 0));
        ZD_CHECK(strcmp(in.default_user, "guest") == 0);
        ZD_CHECK_EQ((in.default_security & 0x8U) != 0, 0);
    }
}

static void test_ins_default_security_settings(void) {
    static struct zd_ins in;
    zd_test_current = "ins_default_security_settings";
    {
        zd_ins_init(&in);
        /* Defaults are already secure out of the box. */
        ZD_CHECK_EQ(zd_ins_default_security_settings(&in), 3U);
        ZD_CHECK_EQ((in.default_security & 1U) != 0, 1); /* firewall */
        ZD_CHECK_EQ((in.default_security & 2U) != 0, 1); /* lock screen */
        ZD_CHECK_EQ((in.default_security & 4U) != 0, 1); /* auto updates */
        /* The firewall cannot be turned off by default. */
        ZD_CHECK_EQ(zd_ins_default_security(&in, 0, 1, 1), INS_EPERM);
        ZD_CHECK_OK(zd_ins_default_security(&in, 1, 1, 1));
        ZD_CHECK_EQ(zd_ins_default_security_settings(&in), 3U);
        ZD_CHECK_OK(zd_ins_default_security(&in, 1, 0, 0));
        ZD_CHECK_EQ(zd_ins_default_security_settings(&in), 1U);
        ZD_CHECK_EQ(zd_ins_default_security_settings(0), 0U);
    }
}

static void test_ins_first_boot_resource_usage(void) {
    static struct zd_ins in;
    uint32_t bytes = 0;
    zd_test_current = "ins_first_boot_resource_usage";
    {
        zd_ins_init(&in);
        /* First-boot resource usage has a documented, bounded budget. */
        ZD_CHECK_OK(zd_ins_first_boot_resources(&in, &bytes));
        ZD_CHECK(bytes != 0 && bytes <= ZD_INS_FIRST_BOOT_BYTES);
        ZD_CHECK_EQ(bytes, ZD_INS_FIRST_BOOT_BYTES);
        ZD_CHECK_EQ(zd_ins_first_boot_budget(&in, 0), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_first_boot_budget(&in, ZD_INS_FIRST_BOOT_BYTES + 1),
                    INS_EINVAL);
        ZD_CHECK_OK(zd_ins_first_boot_budget(&in, 8U * 1024U * 1024U));
        ZD_CHECK_OK(zd_ins_first_boot_resources(&in, &bytes));
        ZD_CHECK_EQ(bytes, 8U * 1024U * 1024U);
        ZD_CHECK_OK(zd_ins_first_boot_resources(&in, 0));
        ZD_CHECK_EQ(zd_ins_first_boot_resources(0, &bytes), INS_EINVAL);
    }
}

static void test_ins_first_boot_bounded_indexing(void) {
    static struct zd_ins in;
    zd_test_current = "ins_first_boot_bounded_indexing";
    {
        zd_ins_init(&in);
        /* The first boot indexes in bounded batches and never runs a
         * synchronous full-disk index. */
        ZD_CHECK_EQ(zd_ins_index_sync_full(&in), INS_EPERM);
        ZD_CHECK_EQ(in.stats.sync_full_refusals, 1U);
        ZD_CHECK_EQ(zd_ins_index_complete(&in), 0);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, 0), INS_EINVAL);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, in.index_budget + 1), INS_ENOSPC);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, in.index_budget), 0);
        ZD_CHECK_EQ(in.index_batches, 1U);
        ZD_CHECK_EQ(in.index_entries, ZD_INS_INDEX_BUDGET);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, in.index_budget), 0);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, in.index_budget), 0);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, in.index_budget), 0);
        /* Total indexed work is capped at four budgeted batches; beyond that
         * first boot hands off to background indexing. */
        ZD_CHECK_EQ(in.index_entries, ZD_INS_INDEX_BUDGET * 4U);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, in.index_budget), INS_ENOSPC);
        ZD_CHECK_EQ(in.index_entries, ZD_INS_INDEX_BUDGET * 4U);
        ZD_CHECK_EQ(zd_ins_index_complete(&in), 1);
        ZD_CHECK_EQ(zd_ins_index_set_budget(&in, 0), INS_EINVAL);
        ZD_CHECK_OK(zd_ins_index_set_budget(&in, 16));
        ZD_CHECK_EQ(in.index_budget, 16U);
        ZD_CHECK_EQ(zd_ins_index_batch(&in, 17), INS_ENOSPC);
    }
}

void zd_test_installer_suite(void) {
    printf(" suite: installer-first-boot-policy\n");
    ZD_RUN(test_ins_partitioning_policy);
    ZD_RUN(test_ins_destructive_confirmation);
    ZD_RUN(test_ins_disk_identity_validation);
    ZD_RUN(test_ins_bootloader_transaction);
    ZD_RUN(test_ins_filesystem_transaction);
    ZD_RUN(test_ins_interrupted_install_recovery);
    ZD_RUN(test_ins_first_boot_initialization);
    ZD_RUN(test_ins_first_boot_resumable_idempotent);
    ZD_RUN(test_ins_default_user_creation);
    ZD_RUN(test_ins_default_security_settings);
    ZD_RUN(test_ins_first_boot_resource_usage);
    ZD_RUN(test_ins_first_boot_bounded_indexing);
}
