#ifndef ZEROOS_RECOVERY_BOOT_CORE_H
#define ZEROOS_RECOVERY_BOOT_CORE_H

#include "types.h"

/*
 * ZEROOS standalone recovery boot core (Stage 6, "recovery boots
 * independently of the normal desktop").
 *
 * This is the pure, host-testable half of the recovery boot contract. The
 * recovery environment is entered from the bootloader, not from the running
 * desktop: the GRUB menu has a dedicated `ZEROOS recovery` entry that passes
 * the Multiboot2 command-line token `zeroos.recovery=1` (and optionally
 * `zeroos.recovery.poweroff=1`). The kernel reads the Multiboot2 command-line
 * tag before any service exists and skips the normal desktop, storage
 * manager, network and session bring-up entirely.
 *
 * Everything here is bounded string scanning: no allocation, no kernel
 * services, no I/O. The kernel glue (kernel/recovery_boot.c) applies the
 * decision this core computes.
 *
 * Token grammar (whitespace separated, exactly as GRUB hands it over):
 *   zeroos.recovery=1             enter the standalone recovery environment
 *   zeroos.recovery=0             explicitly disabled (normal boot)
 *   zeroos.recovery.poweroff=1    power the machine off when recovery ends
 *                                 (the QEMU gate uses this so the guest ends
 *                                 the run itself, like the S5 gate)
 *   zeroos.recovery.repair=1      run fsck with repair (opt-in write pass)
 *   zeroos.recovery.repair=0      check only (default); see the note below
 *
 * Note on writes: the default (repair=0) never runs the repair pass. The
 * underlying checker (`zjfs_check()`) still replays a pending journal and
 * records the clean check result so the on-disk state is consistent, exactly
 * as the host fsck does; it never applies repairs without `repair=1`.
 *
 * Unknown tokens and malformed values are ignored (fail closed to the normal
 * desktop boot: recovery is never entered by accident).
 */

#define ZEROOS_RECOVERY_TOKEN          "zeroos.recovery="
#define ZEROOS_RECOVERY_POWEROFF_TOKEN "zeroos.recovery.poweroff="
#define ZEROOS_RECOVERY_REPAIR_TOKEN   "zeroos.recovery.repair="

struct zeroos_recovery_request {
    uint8_t recovery;      /* 1 when `zeroos.recovery=1` was present */
    uint8_t poweroff;      /* 1 when the recovery run should end in S5 */
    uint8_t repair;        /* 1 = fsck with repair, 0 = check only */
    uint8_t reserved;
};

/* Parse the Multiboot2 command line. `cmdline` may be NULL or empty (the
 * normal GRUB default entry passes nothing), in which case the request is
 * all-zero: normal desktop boot, no repair, no poweroff. An over-long
 * command line is scanned up to `length`; a token without a trailing
 * separator at the end of the buffer is still honoured. */
void zeroos_recovery_parse(const char *cmdline, uint64_t length,
                           struct zeroos_recovery_request *request);

/* 1 when the command line requests the standalone recovery environment. */
int zeroos_recovery_requested(const char *cmdline, uint64_t length);

/* The guest-visible recovery milestones (kernel glue prints them; the host
 * test pins their wording so the boot gate and the stage-6 cert cannot
 * drift apart). Each returns a NUL-terminated literal. */
const char *zeroos_recovery_start_marker(void);
const char *zeroos_recovery_fsck_clean_marker(void);
const char *zeroos_recovery_fsck_repaired_marker(void);
const char *zeroos_recovery_fsck_unrepairable_marker(void);
const char *zeroos_recovery_no_media_marker(void);
const char *zeroos_recovery_complete_marker(void);

/* Pure outcome table for one filesystem check, so the kernel glue's label
 * choice is host-testable. `check_rc` is the return of zjfs_check(),
 * `report` (may be NULL) is the struct zj_check_report it filled in.
 * Returns one of ZEROOS_RECOVERY_FSCK_*:
 *   CLEAN         - rc 0 and no finding at all;
 *   REPAIRED      - rc 0, no fatal finding, findings existed and the repair
 *                   pass fixed them (`repaired` is non-zero);
 *   UNREPAIRABLE  - rc non-zero, a fatal finding, NULL report, or findings
 *                   that were not repaired (check-only mode, or a repair pass
 *                   that fixed nothing) - fail-closed, never labelled clean. */
#define ZEROOS_RECOVERY_FSCK_CLEAN        0
#define ZEROOS_RECOVERY_FSCK_REPAIRED     1
#define ZEROOS_RECOVERY_FSCK_UNREPAIRABLE 2

struct zeroos_recovery_check_summary {
    uint64_t inodes_used;
    uint64_t blocks_used;
    uint32_t checksum_errors;
    uint32_t structure_errors;
    uint32_t leaked_blocks;
    uint32_t leaked_inodes;
    uint32_t link_errors;
    uint32_t counter_errors;
    uint32_t repaired;
    uint32_t fatal;
};

int zeroos_recovery_check_outcome(int check_rc,
                                  const struct zeroos_recovery_check_summary *report);

/* The pure self-test: parser edge cases, the fail-closed default and the
 * outcome table. Returns 0 on success, non-zero on any mismatch. The host
 * test calls it, and the kernel boot path calls it before trusting the
 * recovery branch. */
int zeroos_recovery_core_self_test(void);

#endif
