# ZEROOS Audit Report — V21: VFS Core Deep Drive (`kernel/storage/vfs.c`, 1505 lines)

- **Repo:** `priyanshagrahari54-blip/zeroos` · branch `arena/da9d1e88-zeroos` (base `668b82b`)
- **Scope:** full source read of the VFS layer + host harness with the **real page cache**
  and an in-memory fake filesystem behind `vfs_fs_ops`. Storage stack now covered end-to-end:
  block (V17) → pagecache (V20) → vfs (V21), with zjfs already exercised in V16/V18.
- **Findings this round: +2 (D-65 Medium, D-66 INFO) → ledger 65.** Source untouched.

## 1. Harness — `audit_v21_vfs_test.c` (121 checks, ALL PASSED, ASan-clean)

Build: `gcc -std=c11 -O0 -g -Ikernel -Ikernel/storage -o vfstest audit_v21_vfs_test.c
kernel/storage/vfs.c kernel/storage/pagecache.c kernel/kstring.c`

Architecture: real `vfs.c` + real `pagecache.c` over a working block backend
(image + synchronous `request->done` + per-block fault injection); `zjfs_mount` is a
stub that installs an in-memory fake fs (`vfs_fs_ops`: tree, hardlink aliases, block
map, orphan-freeing `release_inode`, injectable `fsync/sync` failures). Kernel stubs
(spinlock/waitqueue/kmutex/completion/task/timer) as in V20.

### Verified invariants (dynamic)

| Area | Checks |
|---|---|
| init/mount | `vfs_init` idempotent; root mount; double-mount same device → `-SE_BUSY`; stat root is dir |
| POSIX IO | create/write/read-back, seek SET/END, pwrite/pread, append-at-end, fstat sizes, ftruncate grow (sparse zero tail) + shrink, short-read-to-EOF |
| open flags | O_EXCL→EEXIST, ENOENT, O_DIRECTORY→NOTDIR, write-to-dir→ISDIR, TRUNC, read-on-WRONLY→BADF, write-on-RDONLY→BADF |
| namespace | mkdir/EXIST, readdir (cookie walk, sees entries), rmdir non-empty→NOTEMPTY, unlink+rmdir |
| rename | move-up, old-name-gone, **rename into own descendant → EINVAL** (fs_parent walk), same-inode POSIX no-op, file-onto-dir→ISDIR |
| links | hardlink same-ino, unlink alias → primary survives with `links==1` + data intact, dir-link→EPERM |
| unlink-while-open | name gone, file still readable, last close destroys (release path) |
| permissions | root bypass, other-bits (0644 readable / 0600 denied), non-owner chmod→EPERM, non-root chown→EPERM, denials metric |
| fdtables | create/re-lookup, **generation isolation**, install/get(+1 ref)/dup/close, bad-fd, `process_exit`→state2→`vfs_deferred_work` closes without blocking, count→0 |
| errseq-once | background `pc_writeback` failure → first `vfs_fsync` observes the unseen error, second returns 0 (exactly-once contract) |
| unmount | live file → `-SE_BUSY` (refusal logged); **force unmount proceeds past a writeback error but returns it** (`-SE_IO`) while clearing the mount; post-unmount stat → ENOENT; remount works; clean unmount → 0 |
| churn | 300 creates (>256 inodes, >256 dentries): cache stays bounded (`inodes_cached ≤ 256`), eviction path exercised, mass unlink releases slots (`<64`), dcache/inode hit counters move |
| metrics | opens==closes (618/618), lookups/dcache/inode hit+miss all populated |

## 2. Findings

### D-65 (MEDIUM) — `vfs_unmount` does not exclude an in-flight `vfs_resolve`

**Sites:** `vfs_unmount` (vfs.c ~L1239) vs `vfs_resolve`/`vfs_lookup_child` (~L399/L373).

**Mechanism:** `vfs_find_mount` skips `VFS_SB_DYING` mounts, so **new** lookups fail —
but a resolution that already captured `sb` continues its walk (component `lookup`,
`vfs_iget`, `dcache_insert`) while unmount tears the superblock down. The unmount busy
pre-check only tests `sb->refcount` (open files) and `mmap_count`; transient inode refs
held by an in-flight resolve are invisible to it. The teardown loop then logs
`inodes still referenced (forced)` and proceeds: `ops->unmount`, `block_close`,
`mounts[]` cleared, `sb->in_use=0`.

**Consequences:** (a) the in-flight operation completes with a **stale success** against
an unmounted fs; (b) the surviving inode slots stay pinned to the dead superblock
(leak — nothing ever scans them again except the global evictor, which would then
write-back/invalidate against the **closed** block device); (c) no lock ordering
prevents `inode_evict_one` (called from `vfs_iget`, no `vfs_mount_lock`) from touching
an sb mid-unmount.

**Dynamic proof (deterministic serialization of the preempt):** the harness arms a
hook in the fake fs `lookup` op; `vfs_stat("/vicfile")` resolves the name, and inside
`lookup` the hook runs a full `vfs_unmount("/")` — exactly the interleaving a
concurrent `umount` thread would produce:

```
D-65 probe: hook_runs=1 unmount_rc=0 stale_stat_rc=0 leaked_inodes=2
```

i.e. unmount **succeeded (0) while the resolve held a root-inode reference**, the
stat still returned **0** (stale success), and after the mount was gone two inode
slots remained cached on the dead superblock; a subsequent stat correctly returns
ENOENT (DYING/new-lookup path works — only the in-flight window is open).

**Fix direction (spec only):** take a per-sb "active resolutions" counter incremented
by `vfs_find_mount` and released by `vfs_path_release`, and have `vfs_unmount` wait
for it to drain (or refuse `-SE_BUSY`) between the DYING flag and teardown; alternatively
re-validate `sb->in_use && !(flags&DYING)` after each `vfs_iget` in `vfs_resolve` and
abort with `-SE_IO`.

### D-66 (INFO) — superblock `device` initialization is an implicit fs contract

`vfs_mount` memsets the superblock, sets `dev_id/flags`, then calls `zjfs_mount` and
immediately uses `sb->device` (`vfs_iget` → `pc_mapping_init(&slot->mapping,
sb->device, …)`, pagecache.c:52 dereferences `device->sector_size`). The `device`
field is only ever assigned **inside the fs mount op** (`zjfs.c:2529 vsb->device=device`);
`vfs_mount` never sets it itself and nothing enforces the contract. Observed
dynamically: a mount op that omits the assignment NULL-derefs at `pc_mapping_init`.
Cheap hardening: `sb->device=device;` in `vfs_mount` before calling the fs op.

## 3. Code-read notes (no finding)

- Lock discipline is consistent: `vfs_lock` (irqsave) never held across fs ops or disk
  I/O; `inode->lock`/`file->pos_lock` are mutexes held across I/O (sleeping, correct);
  `vfs_ns_lock`/`vfs_mount_lock` acquisition order has no inversion with `vfs_lock`.
- `vfs_wait_locked` = prepare→unlock→`wait_queue_commit`(=`task_block_irqsave`)→relock
  (wait.c:59) — same sound pattern audited in V20.
- `vfs_inode_put` underflow guarded (klog), last-ref release claims `VFS_I_BUSY` around
  `release_inode` and re-checks refcount before freeing; `zjop_release_inode` invalidates
  the page-cache mapping (no slot-reuse aliasing).
- `vfs_rename` cycle guard walks `fs_parent` to the root with bounded depth (4096) and
  correct refcount pairing on every `vfs_iget/vfs_inode_put`.
- Force-unmount returning the writeback error while still tearing down is deliberate
  ("Force may bypass a writeback error, never a live file or mapping") — encoded as a
  contract check in the harness, not a finding.
- `metrics.reads` only counts reads that reach the tail of `vfs_do_read` (early EOF
  returns skip it) — cosmetic counter skew, below finding threshold.

## 4. Findings ledger — 65

**3 High** (D-01, D-02, D-63) · **8 Medium** (+D-65) · **25 Low** · **1 Probe** · **28 Info** (+D-66) = **65**.
Mass TSV (separate axis): 17,466 rows.

## 5. Environment

No QEMU/grub (no stage/boot runs; `build/` may be wiped — env, not regression).
Fixes forbidden; reports + harnesses only.
