# ZEROOS — User Data Portability and Backup Policy (Section Y)

This document defines the user-data backup and portability policy that closes
Section Y of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/portability.h` /
`userspace/desktop/src/portability.c` (`zd_port_*`). It layers on the existing
resumable encrypted backup engine
(`userspace/desktop/include/zeroos/desktop/backup.h` /
`userspace/desktop/src/backup.c`) and the snapshot surface
(`userspace/desktop/include/zeroos/desktop/snapshot.h`), and is exercised from
Ring 3 during the certified boot (`userspace/session/session.c` step 6i,
milestone `ZEROOS: data portability and backup policy passed.`). Freestanding,
fixed capacity, no heap. Error codes are the negative syscall errno subset:
-22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.

## 1. User-data backup format

A backup is a versioned, self-describing record produced by
`zd_port_backup_create` / `zd_port_backup_incremental`: it carries
`ZD_PORT_FORMAT_MAGIC` (`"ZPBT"`), `format_version` (`ZD_PORT_FORMAT_VERSION`
= 1), the entry count at capture time, a manifest CRC over the live entries
(path, size, crc32), the creation identity, the destination `location` and the
encryption and independence flags. User data itself is a bounded table of
entries (`zd_port_put` / `zd_port_get` / `zd_port_remove`), each with a path,
size, crc32, mtime and kind (file, setting, keyring, application state);
removed entries are tombstoned and never restored. `zd_port_backup_status`
reads a backup record; unknown ids return -2 and malformed arguments -22.

## 2. Configuration export

`zd_port_config_export` writes a self-describing, versioned document:
`# ZEROOS config export v1`, then `path=<destination>`, then one `key=value`
line per live setting in slot order. The export is explicit (a destination is
required; a truncated buffer fails -28 rather than emitting a partial
document) and is counted (`stats.config_exports`).
`zd_port_config_import` parses such a document into a store, ignoring
comments and the `path` marker, so exported configuration lands in a clean
installation. `zd_port_config_set` / `zd_port_config_get` maintain settings
last-writer-wins.

## 3. Restore semantics

`zd_port_restore(backup_id, target)` restores onto a clean installation:
every live entry in the backup store is copied into `target` (path, size,
crc32, mtime, kind), settings and keys are imported, and deleted entries are
never resurrected. The restore is refused (-3) for anything that is not an
independently stored backup, refused until the backup verifies, and refused
(-3) for an encrypted backup when the store has no registered key. Counters:
`stats.restores` on success, `stats.restores_failed` on every refusal.

## 4. Backup integrity verification

`zd_port_backup_verify` recomputes the manifest CRC over the store's live
entries and checks the format magic and version. It returns 1 only if the
backup still matches the data it captured; mutating any entry after capture
makes verification fail (counted `stats.integrity_failures`). The check is
real, not a rubber stamp, and a restore or restore-after-corruption refuses a
backup that fails it. Every call increments `stats.integrity_checks`.

## 5. Incremental backup behavior

`zd_port_backup_incremental` records the current state with an explicit
`parent_id` and `base_entry_count` taken from the parent backup. The parent
must exist (-2 otherwise) and must root in an independently stored copy
(snapshot parents are refused -3 and counted `stats.snapshot_refusals`).
Incremental backups are recorded in `stats.incremental_created`; chaining off
an incremental is allowed and remains rooted in the independent copy.

## 6. Encryption and key handling

Keys are explicit aliases with fingerprints (`zd_port_key_register`,
`zd_port_key_has`, `zd_port_key_count`, bounded by `ZD_PORT_MAX_KEYS`).
`zd_port_key_rotate(old, new, fingerprint)` registers the new alias, refuses
a duplicate alias (-16) and a self-rotation (-22), and retires the old key
clearing its fingerprint material. Encryption is a per-backup flag; an
encrypted backup is restorable only when at least one key is registered
(-3 otherwise) — the store never invents a key.

## 7. Restore onto a clean installation

`test_port_restore_clean` backs up a store with entries and settings, restores
it onto a freshly initialised target, and checks that every backed-up entry
(size, crc32) and setting lands exactly and that nothing else appears. The
Ring-3 boot exercise performs the same restore path.

## 8. Restore after filesystem corruption

`zd_port_restore_after_corruption(backup_id, target, corrupt_mask)` marks the
flagged corrupt records in the target as deleted (clearing their size and
crc), counts each repair (`stats.corruption_repairs`), then reapplies the
backup entries and settings so the corrupted data is replaced while healthy
records the backup does not mention survive. The backup itself is verified
first and is left intact after the repair. `test_port_restore_after_corruption`
corrupts one record, keeps an unrelated healthy file, and verifies the repaired
value, the preserved file, and that a tampered backup manifest refuses the
restore.

## 9. A snapshot is never a backup unless independently stored

The store models two kinds: `ZD_PORT_BACKUP_SNAPSHOT` (same-device
point-in-time copy) and `ZD_PORT_BACKUP_INDEPENDENT` (independently stored
copy). `zd_port_backup_create` refuses (-3, counted `stats.snapshot_refusals`)
any attempt to label a copy as a backup without the independent flag;
`zd_port_is_real_backup` returns 1 only for an independent copy; and
`zd_port_restore` refuses to restore from a snapshot. The system therefore
never implies a snapshot is a backup.

## 10. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/portability.h`,
  `userspace/desktop/src/portability.c`.
- Tests: `userspace/desktop/tests/test_portability.c` (suite
  `data-portability-policy`, 9 cases: `test_port_backup_format`,
  `test_port_config_export`, `test_port_restore_clean`,
  `test_port_restore_after_corruption`, `test_port_incremental`,
  `test_port_integrity_verification`, `test_port_encryption_key_handling`,
  `test_port_snapshot_not_backup`, `test_port_restore_preserves_deletes`),
  wired into `userspace/desktop/tests/test_main.c` via
  `zd_test_portability_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6i; boot milestone
  `ZEROOS: data portability and backup policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_portability_policy.py`, Makefile target
  `portability-policy-test`.
