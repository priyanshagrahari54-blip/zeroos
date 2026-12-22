#ifndef ZEROOS_RECOVERY_BOOT_H
#define ZEROOS_RECOVERY_BOOT_H

#include "types.h"

/*
 * ZEROOS standalone recovery boot (Stage 6, "recovery boots independently of
 * the normal desktop").
 *
 * The GRUB menu entry `ZEROOS recovery` passes `zeroos.recovery=1` (plus
 * `zeroos.recovery.repair=1` and `zeroos.recovery.poweroff=1`) on the
 * Multiboot2 command line. `recovery_boot_request()` reads that command line
 * before any service exists and records the decision; the kernel then skips
 * the normal bring-up (userspace init, storage manager, network, desktop
 * session) and runs one kernel task that probes the storage controllers,
 * discovers ZJFS partitions through the GPT type GUID, runs the standalone
 * filesystem check and prints the recovery milestones.
 *
 * Fail-closed: an absent, malformed or unrecognised command line leaves the
 * request all-zero, which is the ordinary desktop boot.
 */

/* Read the Multiboot2 command line once at boot (before vmm_init replaces the
 * boot identity map) and run the recovery-core self-test. Returns 0 on
 * success; a non-zero result means the parser self-test failed and the boot
 * must panic rather than let an unverified parser choose the boot mode. */
int recovery_boot_request(uint64_t multiboot_info);

/* 1 when the bootloader command line requested the recovery environment. */
int recovery_boot_active(void);

/* Queue the recovery task (called before the scheduler start gate is
 * published). The recovery task owns the whole recovery run, including the
 * optional guest-initiated power-off. */
void recovery_boot_start(void);

#endif /* ZEROOS_RECOVERY_BOOT_H */
