/*
 * ZEROOS standalone recovery boot (Stage 6).
 *
 * Kernel glue for the recovery environment selected from the bootloader: the
 * GRUB `ZEROOS recovery` menu entry passes `zeroos.recovery=1` on the
 * Multiboot2 command line. The kernel reads that command line before any
 * service exists, records the request and, when recovery was requested, runs
 * one kernel task that probes the storage controllers, maps GPT partitions,
 * checks every ZEROOS-ZJFS partition with the real filesystem checker and
 * reports the result as guest-visible milestones.
 *
 * Nothing here starts the desktop, the storage manager, the network stack or
 * any Ring-3 userspace: a recovery boot is independent of the normal desktop
 * bring-up. Fail-closed: a missing, malformed or unknown command line leaves
 * the request all-zero and the kernel takes the ordinary desktop boot path.
 */
#include "recovery_boot.h"
#include "recovery_boot_core.h"
#include "kstring.h"
#include "pci.h"
#include "power.h"
#include "syscall.h"
#include "task.h"
#include "timer.h"
#include "storage/ahci.h"
#include "storage/block.h"
#include "storage/gpt.h"
#include "storage/nvme.h"
#include "storage/pagecache.h"
#include "storage/vfs.h"
#include "storage/zjfs.h"

/* Multiboot2 information-stream tags (the bootloader's info block, not the
 * kernel header). Type 1 is the command line: `uint32_t type; uint32_t size;
 * char string[]`, NUL-terminated inside the tag's payload. */
#define RECOVERY_MB2_TAG_END 0U
#define RECOVERY_MB2_TAG_CMDLINE 1U
#define RECOVERY_MB2_INFO_MIN 16U
#define RECOVERY_MB2_INFO_MAX (16ULL * 1024ULL * 1024ULL)
#define RECOVERY_MB2_TAG_MIN 8U
#define RECOVERY_MB2_CMDLINE_MAX 4096U

struct recovery_mb2_tag {
    uint32_t type;
    uint32_t size;
};

static struct zeroos_recovery_request recovery_request;
static uint64_t recovery_task_id;

static void recovery_fail(const char *what) {
    klog("ZEROOS PANIC: recovery boot failed: %s.", what);
    for (;;)
        __asm__ volatile ("cli; hlt");
}

int recovery_boot_request(uint64_t multiboot_info) {
    uint32_t total_size;
    const uint8_t *cursor;
    const uint8_t *end;

    memset(&recovery_request, 0, sizeof(recovery_request));
    /* The command-line parser is the only thing that decides whether the
     * desktop is skipped, so its self-test is fatal before the decision. */
    if (zeroos_recovery_core_self_test() != 0)
        return -1;
    if (!multiboot_info)
        return 0;

    total_size = *(const uint32_t *)(uint64_t)multiboot_info;
    if (total_size < RECOVERY_MB2_INFO_MIN ||
        (uint64_t)total_size > RECOVERY_MB2_INFO_MAX)
        return 0;

    cursor = (const uint8_t *)(uint64_t)(multiboot_info + 8ULL);
    end = (const uint8_t *)(uint64_t)(multiboot_info + (uint64_t)total_size);
    while ((uint64_t)(end - cursor) >= sizeof(struct recovery_mb2_tag)) {
        const struct recovery_mb2_tag *tag =
            (const struct recovery_mb2_tag *)cursor;
        uint64_t step;

        if (tag->type == RECOVERY_MB2_TAG_END)
            break;
        if (tag->size < RECOVERY_MB2_TAG_MIN ||
            (uint64_t)tag->size > (uint64_t)(end - cursor))
            break;
        if (tag->type == RECOVERY_MB2_TAG_CMDLINE) {
            const char *text = (const char *)(cursor + sizeof(*tag));
            uint64_t payload = (uint64_t)tag->size - sizeof(*tag);
            uint64_t length;
            if (payload > RECOVERY_MB2_CMDLINE_MAX)
                payload = RECOVERY_MB2_CMDLINE_MAX;
            length = kstrnlen(text, payload);
            zeroos_recovery_parse(text, length, &recovery_request);
            break;
        }
        step = ((uint64_t)tag->size + 7ULL) & ~7ULL;
        if (step < RECOVERY_MB2_TAG_MIN)
            break;
        cursor += step;
    }

    if (recovery_request.recovery) {
        klog("ZEROOS: recovery boot requested by the bootloader command line "
             "(repair=%u poweroff=%u).",
             (unsigned)recovery_request.repair,
             (unsigned)recovery_request.poweroff);
    }
    return 0;
}

int recovery_boot_active(void) {
    return recovery_request.recovery != 0;
}

/* Run the standalone filesystem check on one ZEROOS-ZJFS partition and print
 * the guest-visible outcome milestone the gates assert on. */
static void recovery_check_partition(struct block_device *part) {
    struct zj_check_report report;
    struct zeroos_recovery_check_summary summary;
    const char *marker;
    int rc;
    int outcome;

    rc = zjfs_check(part, recovery_request.repair ? 1 : 0, &report);
    memset(&summary, 0, sizeof(summary));
    summary.inodes_used = report.inodes_used;
    summary.blocks_used = report.blocks_used;
    summary.checksum_errors = report.checksum_errors;
    summary.structure_errors = report.structure_errors;
    summary.leaked_blocks = report.leaked_blocks;
    summary.leaked_inodes = report.leaked_inodes;
    summary.link_errors = report.link_errors;
    summary.counter_errors = report.counter_errors;
    summary.repaired = report.repaired;
    summary.fatal = report.fatal;
    outcome = zeroos_recovery_check_outcome(rc, &summary);
    if (outcome == ZEROOS_RECOVERY_FSCK_CLEAN)
        marker = zeroos_recovery_fsck_clean_marker();
    else if (outcome == ZEROOS_RECOVERY_FSCK_REPAIRED)
        marker = zeroos_recovery_fsck_repaired_marker();
    else
        marker = zeroos_recovery_fsck_unrepairable_marker();
    klog("%s %s (rc=%d inodes=%llu blocks=%llu repaired=%u fatal=%u).",
         marker, part->name, rc, report.inodes_used, report.blocks_used,
         report.repaired, report.fatal);
}

static void recovery_main(void *argument) {
    const char *marker;
    uint32_t devices;
    uint32_t checked = 0;
    int sata_disks;
    int nvme_namespaces;

    (void)argument;
    marker = zeroos_recovery_start_marker();
    klog("%s", marker);
    if (task_set_affinity(task_current(), 1ULL) != 0)
        klog("ZEROOS: recovery: BSP pinning unavailable; continuing on the current CPU.");

    /* Only the block drivers, the page cache and the VFS core are needed to
     * run the checker; nothing here starts a service, a session or a shell.
     * The kernel recovery branch has already initialized the access/shmem
     * cores and the deferred-reclaim queue the shutdown phases rely on. */
    (void)block_init();
    block_watchdog_start();
    (void)pci_init();
    (void)pc_init();
    (void)vfs_init();
    sata_disks = ahci_probe_all();
    nvme_namespaces = nvme_probe_all();
    klog("ZEROOS: recovery storage discovery: sata_disks=%d nvme_namespaces=%d.",
         sata_disks, nvme_namespaces);

    devices = block_device_count();
    for (uint32_t i = 0; i < devices; ++i) {
        struct block_device *disk = block_device_at(i);
        static struct gpt_result table;
        if (!disk || disk->parent ||
            (!ahci_is_ahci_device(disk) && !nvme_is_nvme_device(disk)))
            continue;
        if (gpt_scan(disk, &table) == 0)
            (void)gpt_register(disk, &table);
    }

    /* gpt_register() added the partitions to the block table. */
    devices = block_device_count();
    for (uint32_t i = 0; i < devices; ++i) {
        struct block_device *part = block_device_at(i);
        if (!part || !part->parent)
            continue;
        if (!ahci_is_ahci_device(part->parent) &&
            !nvme_is_nvme_device(part->parent))
            continue;
        if (!gpt_guid_equal(part->type_guid, gpt_type_zeroos_zjfs))
            continue;
        recovery_check_partition(part);
        ++checked;
    }
    if (checked == 0) {
        marker = zeroos_recovery_no_media_marker();
        klog("%s", marker);
    }
    klog("ZEROOS: recovery: checked %u ZJFS partition(s).", checked);
    marker = zeroos_recovery_complete_marker();
    klog("%s", marker);

    if (recovery_request.poweroff) {
        int rc = power_shutdown(ZEROOS_POWER_ACTION_POWEROFF);
        klog("ZEROOS: recovery: ACPI S5 power-off was refused (%d).", rc);
    }
    /* Without a power-off request the machine stays up with nothing but the
     * idle task runnable; the recovery run is complete. */
    task_exit();
}

void recovery_boot_start(void) {
    if (recovery_task_id)
        return;
    if (task_create(recovery_main, 0, &recovery_task_id) != 0)
        recovery_fail("recovery task creation");
}
