# ZEROOS — Installer and First-Boot Policy (Section AE)

This document defines the installer and first-boot policy that closes Section
AE of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/installer.h` /
`userspace/desktop/src/installer.c` (`zd_ins_*`). It layers on the existing
boot specification (`docs/ZEROOS_MASTER/BOOT_SPEC.md`), the storage tooling
(`tools/release.sh`, `Makefile` ISO/storage targets) and the trust/update
policy (`userspace/desktop/include/zeroos/desktop/release_trust.h`), and is
exercised from Ring 3 during the certified boot
(`userspace/session/session.c` step 6o, milestone
`ZEROOS: installer and first-boot policy passed.`). Freestanding, fixed
capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY,
-28 ENOSPC.

## 1. Disk partitioning policy

`zd_ins_plan_add(in, name, role, start_lba, sector_count)` builds the plan
(`ESP`, `ROOT`, `SWAP`, `DATA` roles; bounded by `ZD_INS_MAX_PARTS`).
Overlapping ranges are refused -22 at add time.
`zd_ins_plan_validate(in, disk_sectors)` refuses a plan with no ESP or no
root, or with any partition extending beyond the disk or overflowing the range
(-22). `zd_ins_plan_parts` returns the planned count. The scheme defaults to
GPT.

## 2. Destructive-operation confirmation

`zd_ins_confirm_destructive(in, confirmation, disk_serial)` requires both a
non-empty confirmation token and the exact disk serial, and both must match
the validated disk identity; a confirmation for another disk or an empty token
is refused (-22/-3) and counted in `stats.confirmation_refusals`. An
accidental confirmation of the wrong disk therefore cannot proceed.

## 3. Target disk identity validation

`zd_ins_disk_record(in, model, serial, sectors, sector_size)` records the
expected target identity (sector size must be 512 or 4096; model/serial
required). `zd_ins_disk_validate` compares the target identity against the
expected one (model, serial, sectors, sector size) and refuses -3 on any
mismatch, counting `stats.identity_checks`/`identity_refusals`. A
bootloader install requires a recorded disk identity first.

## 4. Bootloader installation transaction

`zd_ins_bootloader_prepare(in, stage_path)` requires a recorded disk identity
(-3 otherwise) and starts the transaction in `PREPARED` with the stage path
recorded. `zd_ins_bootloader_commit` commits it and counts
`stats.transactions_committed`; a second prepare while one is in flight is
refused -16; `zd_ins_bootloader_interrupt` marks it interrupted; and
`zd_ins_bootloader_rollback` rolls it back (counting
`stats.transactions_rolled_back`, -2 when there is nothing to roll back).

## 5. Filesystem creation transaction

`zd_ins_filesystem_prepare(in)` requires a planned partition set and a
validated disk size; `zd_ins_filesystem_commit` commits and marks every
planned partition formatted. Partitions are never marked formatted before the
commit. `zd_ins_filesystem_interrupt` marks the transaction interrupted.

## 6. Interrupted-install recovery

`zd_ins_recover_interrupted` resumes any interrupted bootloader and/or
filesystem transaction from its recorded step and completes it
deterministically (marking partitions formatted), counting
`stats.interrupted_recoveries`. Recovery is idempotent: on a clean state it
changes nothing and counts nothing.

## 7. First-boot initialization

`zd_ins_firstboot_step(in, target_state)` advances the ordered first-boot
sequence (`TIMEZONE → USER → SECURITY → INDEX → COMPLETE`). Skipping a state,
targeting `NOT_STARTED` or an unknown state is refused -22; each successful
advance is one step counted in `stats.firstboot_steps`.
`zd_ins_firstboot_complete` and `zd_ins_firstboot_state` read the state.

## 8. Initialization is resumable and idempotent

The current first-boot state persists; after an interruption the sequence
continues from the recorded step without redoing earlier work. Re-running any
completed (or earlier) step is a no-op that returns 0 and increments
`stats.firstboot_idempotent_hits`; state never regresses, and completion
clears `firstboot_resumes`.

## 9. Default user creation

`zd_ins_default_user(in, username, admin)` creates the default user name
(empty or overlong -22; `root` refused -22 — no implicit root login user) and
records whether it is an administrator. The first-boot user step fills a
default name if none was set.

## 10. Default security settings

Defaults are secure out of the box: `zd_ins_init` sets firewall, screen lock
and automatic updates (3 settings). `zd_ins_default_security(in, firewall_on,
lock_screen, updates_auto)` refuses -3 any attempt to turn the firewall off by
default and otherwise records the chosen combination;
`zd_ins_default_security_settings` returns the count of enabled settings.

## 11. First-boot resource usage

`zd_ins_init` sets a default first-boot budget (`ZD_INS_FIRST_BOOT_BYTES`);
`zd_ins_first_boot_budget(in, bytes)` sets a bounded budget (zero or above
the cap refused -22) and `zd_ins_first_boot_resources` reports the current
budget.

## 12. No synchronous full-disk index on first boot

`zd_ins_index_sync_full(in)` is always refused -3 and counted in
`stats.sync_full_refusals`: the installer never indexes the entire disk
synchronously. `zd_ins_index_set_budget` sets the per-batch entry budget,
`zd_ins_index_batch(in, entries)` accepts only bounded batches (zero -22,
over the budget or past the four-batch budget -28) and
`zd_ins_index_complete` reports whether at least one batch was indexed.

## 13. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/installer.h`,
  `userspace/desktop/src/installer.c`.
- Tests: `userspace/desktop/tests/test_installer.c` (suite
  `installer-first-boot-policy`, 12 cases: `test_ins_partitioning_policy`,
  `test_ins_destructive_confirmation`, `test_ins_disk_identity_validation`,
  `test_ins_bootloader_transaction`, `test_ins_filesystem_transaction`,
  `test_ins_interrupted_install_recovery`, `test_ins_first_boot_initialization`,
  `test_ins_first_boot_resumable_idempotent`, `test_ins_default_user_creation`,
  `test_ins_default_security_settings`,
  `test_ins_first_boot_resource_usage`, `test_ins_first_boot_bounded_indexing`),
  wired into `userspace/desktop/tests/test_main.c` via
  `zd_test_installer_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6o; boot milestone
  `ZEROOS: installer and first-boot policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_installer_policy.py`, Makefile target
  `installer-policy-test`.
