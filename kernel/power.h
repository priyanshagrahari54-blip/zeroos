#ifndef ZEROOS_POWER_H
#define ZEROOS_POWER_H

#include "types.h"

/*
 * ZEROOS ACPI power management: S5 soft-off and reset.
 *
 * kernel/power_core.c owns the pure FADT/`_S5` parser and write planner;
 * this layer acquires the real firmware tables, performs the port I/O and
 * drives the ordered shutdown sequence:
 *
 *   1. quiesce storage: VFS writeback + per-filesystem clean-superblock commit
 *      (ZJFS), page-cache flush, NVMe controller shutdown;
 *   2. issue the ACPI S5 plan (SLP_TYP, then SLP_TYP|SLP_EN) or the reset
 *      plan (FADT reset register, else the 8042 pulse).
 *
 * Only task context may call power_shutdown(): the quiesce path blocks on
 * page-cache writeback completions, which requires a schedulable task.
 */

/* The ZEROOS_SYS_POWER action/capability values are defined once in
 * kernel/syscall.h (ABI copy of userspace/include/zeroos/syscall.h). */

/* Parse the ACPI FADT and DSDT `_S5` object and run the power-core
 * self-test. Called once from kernel_main after acpi_discover() and VMM
 * bring-up; safe to call before the scheduler starts (no blocking). Returns
 * 0 when the power layer initialized, -1 when the core self-test failed. */
int power_init(void);

/* Capability bits for the platform (see ZEROOS_POWER_CAP_*). */
uint32_t power_capabilities(void);

/* Request an ACPI power transition. Never runs from interrupt context.
 * POWEROFF/REBOOT quiesce storage, issue the plan and halt once the platform
 * has been asked to act; they return only when the plan could not be issued
 * (negative errno). STATUS returns the capability bits. */
int power_shutdown(uint32_t action);

/* 1 once a POWEROFF/REBOOT transition has passed validation and begun
 * its quiesce; never cleared afterwards. Boot-certification watchers
 * (kernel/session.c) use this to park rather than panic-halt when their
 * failure is a consequence of the transition's own quiesce (revoked
 * capabilities/display): a panic here would freeze the current CPU
 * mid-transition and wedge the power-off. */
int power_shutdown_in_progress(void);

#endif /* ZEROOS_POWER_H */
