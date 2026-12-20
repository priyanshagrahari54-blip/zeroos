# ZEROOS Stage 3 — Virtual File System

Source: `kernel/storage/vfs.{h,c}` (core) and `kernel/storage/fsyscall.{h,c}`
(system calls and mmap). The public ABI is in
`userspace/include/zeroos/syscall.h`, with freestanding wrappers in
`userspace/include/zeroos/storage.h`. The storage stack beneath is described
in [STORAGE.md](STORAGE.md), and the filesystem in [ZJFS.md](ZJFS.md).

## 1. Objects and ownership

| Object | Bound | Owns / references | Released when |
|---|---|---|---|
| mount entry | 8 (`VFS_MAX_MOUNTS`) | 1 ref on superblock | `vfs_unmount` succeeds |
| `vfs_superblock` | one per mount | fs-private state, 1 ref on the root inode | the last mount ref drops after a successful sync |
| `vfs_inode` | 256 cached (`VFS_MAX_INODES`) | page-cache mapping, fs-private fields | last ref drops → fs `release_inode` (if links==0) or cache eviction |
| dentry | 256 (`VFS_DCACHE_SIZE`) | 1 ref on parent, 1 ref on child | LRU replacement, or invalidation by unlink/rename |
| `vfs_file` (open file description) | 256 (`VFS_MAX_FILES`) | 1 ref on inode, 1 ref on superblock, offset, flags, seen-error sequence | last descriptor / mmap ref drops |
| descriptor table | 64 tables × 32 fds | 1 ref per slot on a `vfs_file` | process exit (deferred to the storage worker) |
| mmap region | 64 system-wide, 4 per process | 1 ref on `vfs_file`, 1 ref + pin per page-cache page | `munmap` or process exit |

Reference-counting rules:
- All reference counts are changed under `vfs_lock`, a leaf spinlock that
  is never held across blocking operations.
- Lookups take a reference before dropping `vfs_lock`.
- An inode is never freed while any file, dentry, mmap region or
  in-progress operation holds it.
- An inode whose link count reaches 0 while it is still open stays usable
  through its descriptors ("unlink while open"). It is destroyed when the
  last reference drops. Until then it is on the on-disk orphan list, so a
  crash still reclaims it at the next mount.

The lock order is normative and specified in STORAGE.md §6.

## 2. Namespace

- Absolute paths only. Paths are limited to 256 bytes (`PATH_MAX`, including
  the NUL) and names to 255 bytes (`NAME_MAX`). A name may contain any byte
  except `/` and NUL.
- The walker resolves `.` and `..` using each directory's recorded
  parent. `..` at a mount root stays at that root: a walk never escapes
  its mount. `.` or `..` as the final component of create, unlink,
  rename or link → EINVAL.
- Every path component requires search (x) permission.
- There are no symbolic links (the format has no symlink type). Hard links
  are allowed only to regular files.
- Mount points: `/data` and `/diskN` for disk ZJFS partitions, and `/ram`.
  The kernel test mounts `/t` and `/c` exist only during the self-tests.
- A mount root cannot be unlinked, removed or renamed (EBUSY).
- Cross-mount `rename` and `link` return EXDEV.

### Symlink and path-race policy (section L)

ZEROOS has no symbolic-link object: the VFS inode modes are `VFS_S_IFREG`
and `VFS_S_IFDIR`, ZJFS format version 1 reserves no symlink type, and no
syscall creates one (`VFS.md` §7 has no `symlink`, `readlink`, `mknod` or
`mount` call). The symlink-race class therefore cannot arise:

- **No link following.** `vfs_resolve()` (and the create/remove/rename/link
  variants) compares path components against directory records only. A
  directory record whose inode carries any type other than REG or DIR is
  rejected at read time in ZJFS (`zj_valid_dinode` / `zjop_read_inode`
  → EUCLEAN), so even a hostile image cannot introduce a link to follow.
- **Names are snapshotted once.** `vfs_resolve()` copies each component
  into `struct vfs_path.name[256]` before any operation runs, and
  `vfs_lookup_child()` resolves the parent inode under the dcache; the
  operations (`vfs_mkdir`, `vfs_unlink`, `vfs_rmdir`, `vfs_rename`,
  `vfs_link`, `vfs_chmod`, `vfs_chown`, `vfs_open`) all act on that held
  parent inode and held name, not on a re-walkable path string. A concurrent
  rename/remove between resolve and use cannot redirect the operation to
  a different object: the inode is pinned by reference count for the
  duration.
- **User paths are copied once** by `fs_copy_path()` with the
  `ZEROOS_PATH_MAX` bound before the VFS sees them; no component is
  re-read from user memory mid-operation (no TOCTOU on the path buffer).
- **`..` cannot escape.** `..` resolution stops at the mount root and
  requires search permission on every component traversed.

The only path-shaped security-sensitive operations are therefore immune to
`rename`-based substitution because they hold inode references, and to
link-following because links do not exist.

## 3. Credentials and permissions

- Each process has a uid and gid, both inherited from the parent. Boot
  services run as uid 0.
- `vfs_permission()` applies the classic owner, group and other rwx bits.
  uid 0 bypasses them.
- Directory writes (create, unlink, rename) require w+x on the parent
  directory.
- New inodes take the caller's uid and gid and the requested mode, with
  bits beyond 0777 cleared (`vfs_mkdir` and the create path mask `& 0777`).
  `vfs_chmod` masks to `07777` and keeps the inode's existing type bits
  (`(inode->mode & VFS_S_IFMT) | (mode & 07777U)`), so a mode argument can
  never turn a regular file into a device node or a directory.
  `tests/access_core_test.c` / the access policy checks strip setuid and
  setgid for non-root callers.
- `chmod` requires the owner or root and returns EPERM otherwise.
- `chown` requires root and clears the setuid and setgid bits.
- `SETCRED` requires root. A non-root process can never regain uid 0.

### Special-file and device-node policy (section L)

ZEROOS supports exactly two filesystem object types: regular files and
directories. There are no character devices, block devices, FIFOs, sockets
or symlinks in the VFS, and format version 1 reserves no type for them.

- **Creation authority:** no syscall creates a special file. `OPEN` with
  `O_CREAT` and `MKDIR` create regular files and directories respectively;
  mode bits above 0777 (including all type bits in a mode argument) are
  ignored by the VFS and by ZJFS (`mode & 0777`). `MKNOD`, `MKFIFO` and
  `SYMLINK` do not exist in the syscall table (`VFS.md` §7), so there is
  no user authority to grant or deny: device nodes simply cannot be created,
  by root or by anyone else.
- **Device access is not through the filesystem.** Block devices are kernel
  objects (`struct block_device`, `STORAGE.md` §2) reachable only through
  kernel-internal APIs (`block_open`, `block_rw`); the filesystem namespace
  is not a device namespace. Drivers and the storage manager run in the
  kernel and access devices by their registered names (`ahci0`, `nvme0`,
  `ramfs0`, partitions `diskNpM`).
- **Hard links** are permitted only to regular files: `vfs_link` returns
  EPERM for a directory (and ZJFS `zjop_link` enforces the same invariant).
  A directory hard link cannot create a cycle or alias a parent.
- **Hostile images:** a dinode whose mode is anything other than REG or DIR
  is rejected before it reaches the VFS (`zjop_read_inode` → EUCLEAN for a
  non-free slot, ESTALE for a zero mode). A root inode that is not a
  directory refuses the mount with EUCLEAN. `storage_selftest_malicious`
  certifies all of these at boot (see `ZJFS.md` §8 and `STORAGE.md` §10).
- **Read-only mount** (`VFS_SB_RDONLY`) prevents creation of any file type
  on that superblock.

### Mount-option security (section L)

Mount is a kernel-internal operation (`vfs_mount(device, path, flags)`);
there is no user `MOUNT` syscall in the table (`VFS.md` §7). The option
surface is therefore closed by construction:

- **Accepted flags:** only `0` and `VFS_SB_RDONLY`. `vfs_mount` rejects any
  other bit with EINVAL (`flags & ~VFS_SB_RDONLY`). There are no
  `suid`, `dev`, `exec`, `noatime`, `nodiratime`, `sync` or remount
  options: ZJFS implements none of those behaviors, and unknown bits are
  refused rather than silently ignored.
- **Mount arguments:** the device must be a live block device whose root
  has an `ops` table and a non-zero sector size, else EINVAL. The mount
  point must be absolute, single-component, at most 31 bytes, with no
  embedded `/`, and unique (a second mount on the same path fails; the root
  path `/` cannot be used as a mount point). The mount table is bounded at
  `VFS_MAX_MOUNTS` (8).
- **Read-only enforcement:** a read-only mount sets `VFS_SB_RDONLY`;
  `vfs_sb_writable()` returns EROFS for every modification (create, mkdir,
  unlink, rename, link, chmod, chown, truncate, write, mmap write). A
  read-only *device* also forces read-only.
- **ERROR and read-only mounts vs the journal:** reopening a volume with a
  pending journal on a writable device replays the journal even for a
  read-only mount (so the on-disk state is consistent); a read-only
  *device* with a pending transaction is refused rather than presented
  inconsistently. An ERROR-flagged volume mounts read-only until
  `fsck --repair` clears the flag (`ZJFS.md` §6).
- **Mount policy at boot:** `storage_mount_policy` mounts partitions with
  flags `0`; user data volumes are never mounted `exec`/`suid` (no such
  flags exist). The boot order and the mount path set are covered by
  `STORAGE.md` §4 "Mount policy".

## 4. Timestamps

- Timestamps are nanoseconds since boot, from the kernel tick at 10 ms
  granularity. There is no RTC wall-clock yet.
- `mtime` and `ctime` are set on data change. `ctime` is set on metadata
  change (chmod, chown, link count, rename). `crtime` is set at creation.
- `atime` uses relatime: it is persisted only when older than mtime/ctime,
  so reads do not cause steady metadata writes.

## 5. Operation semantics

General rules:
- Operations may block on mutexes and on I/O. They never busy-wait.
- The caller's thread performs the work. Completion interrupts wake it.
- Forced unmount (`vfs_unmount(path, 1)`) still returns EBUSY while open file
  descriptions or mmap regions reference the mount. The force flag only permits
  teardown to continue after a writeback error; it never frees a live superblock.
- Errors are negative errno values. Kernel `SE_*` values equal the public
  `ZEROOS_E*` values.
- **Cancellation:** a blocked filesystem call is not interruptible (there
  are no signals yet). A block request that is still queued can be
  cancelled internally. Process exit waits for the thread's in-progress
  syscall to finish, then tears down its descriptors and mappings.
- **Concurrency:**
  - Data I/O on one inode is serialized by `inode->lock`. Different inodes
    proceed in parallel, down to the block layer.
  - Namespace changes are serialized by the namespace mutex.
  - `pread` and `pwrite` never touch the shared offset. `read` and `write`
    update it under the file lock.
  - `O_APPEND` writes are atomic with respect to other appenders on the
    same inode.
- **Crash semantics:**
  - Each namespace operation is atomic: after a crash it is either fully
    present or fully absent.
  - A file's data is durable only after `fsync` (or `msync`) returns 0.
  - Metadata of other operations is durable once any later journal commit
    completes: periodic (5 s), on `fsync`, on `sync`, or on unmount.

| Operation | Semantics and notable errors |
|---|---|
| open | Flags are RDONLY/WRONLY/RDWR plus CREAT, EXCL, TRUNC, APPEND and DIRECTORY; unknown flags → EINVAL. CREAT\|EXCL on an existing name → EEXIST. Missing parent → ENOENT. A non-directory component → ENOTDIR. Opening a directory for writing → EISDIR. TRUNC requires write access. Limits: EMFILE (process fds), ENFILE (system files). |
| close | Drops the descriptor. Never flushes: data remains in the page cache and is written back later. Writeback errors that no descriptor has observed yet remain reportable through other descriptions of the same inode. |
| read / pread | Returns a short count at EOF and 0 at or past EOF. Holes read as zeros. At most 1 MiB per call. |
| write / pwrite | Allocates blocks and extends the size. On a full filesystem it returns a short count if some bytes were written, otherwise ENOSPC. Beyond the maximum file size → EFBIG. On a read-only or aborted filesystem → EROFS. |
| seek | SET, CUR or END. A negative result → EINVAL. Overflow → EOVERFLOW. Seeking past EOF is allowed; writing there creates a hole. |
| fstat / stat | `struct zeroos_stat`: inode, size, 512-byte blocks, mode, links, uid, gid, times, device, block size. |
| readdir | Returns one entry per call (1), or 0 at the end. The cookie is kept in the file offset. Entries added or removed during iteration may or may not appear, but no entry is returned twice and none is skipped unless it was removed. |
| mkdir / rmdir | rmdir of a non-empty directory → ENOTEMPTY. rmdir of a non-directory → ENOTDIR. rmdir of a mount root → EBUSY. |
| unlink | On a directory → EISDIR. Open files stay usable (orphan list). |
| rename | Atomic. Replaces an existing target of the same kind: a file over a directory → EISDIR, a directory over a file → ENOTDIR. A non-empty target directory → ENOTEMPTY. Moving a directory into its own subtree → EINVAL. Across mounts → EXDEV. Renaming a file onto itself is a no-op. |
| link | Regular files only (directories → EPERM). An existing name → EEXIST. Across mounts → EXDEV. |
| fsync | Flags: 0, or FSYNC_DATAONLY; others → EINVAL. Writes back the inode's dirty pages, commits the journal and issues a device FLUSH. Returns a writeback error once per file description (EIO). |
| ftruncate | Needs write access. Growing creates a hole. Shrinking frees blocks in bounded journal chunks and is crash-safe (the TRUNC flag resumes the operation at mount). Shrinking below a currently mmapped page → EBUSY. |
| statfs | Block size, total and free blocks, total and free inodes, flags (RDONLY, ERROR), name_max. |
| chmod / chown | See §3. EROFS on read-only mounts. |
| dup | Lowest free descriptor that shares the same file description. |
| mmap / munmap / msync | See §6. |

**Error states:**
- A device I/O error or metadata checksum failure in the middle of an
  operation **aborts the filesystem**. The running transaction is
  discarded, and every later modification returns EROFS. Reads keep
  working from committed state.
- The superblock is marked ERROR and the mount is read-only. The kernel
  exposes `zjfs_check()` for an unmounted device and the host
  `tools/storage/zjfs.py ... fsck --repair` utility; neither is invoked by the
  userspace recovery module's current simulated `fsck` command. An integrated,
  user-accessible repair/recovery path is not established by this VFS contract.

## 6. mmap

- The mapping is shared, backed by the file, and read-only or read/write.
  `PROT_WRITE` requires the descriptor to be open RDWR, otherwise EACCES.
- Arguments:
  - `offset` must be page-aligned and `length` nonzero, at most 64 pages
    → otherwise EINVAL.
  - The range must lie within the page-rounded file size → otherwise
    ENXIO.
  - Directories and other non-regular files → ENODEV.
- A process may hold at most 4 regions (then ENOMEM), out of 64
  system-wide. Regions are placed in fixed slots at
  `USER_BASE + 0x40000000 + slot × 1 MiB`.
- **Eager and pinned:** every page is read into the page cache when the
  mapping is created and pinned, and the user PTEs point at the cache
  frames. `read()`, `write()` and the mapping therefore see the same
  bytes: *coherence is exact in both directions*. Pinned pages are never
  evicted.
- **Dirtying:**
  - Stores through the mapping are marked dirty at `msync`, `munmap` or
    process exit. There is no hardware dirty-bit scan (**PARTIAL**).
  - `msync` also performs `fsync(data)` and returns its error.
  - Data written through a mapping and never msynced reaches the disk at
    munmap/exit writeback, not at an earlier periodic flush.
- `munmap(addr)` takes the exact start address of a region; the whole
  region is unmapped (EINVAL otherwise).

## 7. System call interface

These calls are additive to syscall ABI v1 and advertised by
`ZEROOS_ABI_FEATURE_FILES` (bit 7) in `ABI_INFO`.
- Convention: `int 0x80`, `rax` = number, arguments in
  `rdi, rsi, rdx, r10, r8, r9`, negative return = `-errno`.
- Every pointer is validated by `syscall_copy_{from,to}_user`. A bad
  pointer → EFAULT, with no partial side effects for path arguments.

| Nr | Call | Arguments → result |
|---:|---|---|
| 25 | `OPEN` | path, flags, mode → fd |
| 26 | `CLOSE` | fd → 0 |
| 27 | `READ` | fd, buf, len → bytes |
| 28 | `FILE_WRITE` | fd, buf, len → bytes (distinct from the v1 diagnostic `WRITE`) |
| 29 | `PREAD` | fd, buf, len, offset (r10) → bytes |
| 30 | `PWRITE` | fd, buf, len, offset (r10) → bytes |
| 31 | `SEEK` | fd, offset, whence → new offset |
| 32 | `FSTAT` | fd, `struct zeroos_stat *` → 0 |
| 33 | `STAT` | path, `struct zeroos_stat *` → 0 |
| 34 | `READDIR` | fd, `struct zeroos_dirent *` → 1 entry / 0 end |
| 35 | `MKDIR` | path, mode → 0 |
| 36 | `UNLINK` | path → 0 |
| 37 | `RMDIR` | path → 0 |
| 38 | `RENAME` | old, new → 0 |
| 39 | `LINK` | existing, new → 0 |
| 40 | `FSYNC` | fd, flags (`FSYNC_DATAONLY`=1) → 0 |
| 41 | `FTRUNCATE` | fd, size → 0 |
| 42 | `STATFS` | path, `struct zeroos_statfs *` → 0 |
| 43 | `CHMOD` | path, mode → 0 |
| 44 | `GETCRED` | → `uid \| (gid << 32)` |
| 45 | `SETCRED` | uid, gid → 0 (root only) |
| 46 | `MMAP` | fd, offset, length, prot → address |
| 47 | `MUNMAP` | address → 0 |
| 48 | `MSYNC` | address → 0 |
| 49 | `DUP` | fd → new fd |
| 50 | `CHOWN` | path, uid, gid → 0 (root only) |

- The file calls end at `CHOWN` = 50. `DISPLAY_INFO` is 51,
  `DISPLAY_PRESENT` is 52, `INPUT_POLL`/`INPUT_WAIT` are 53/54, and
  `PCI_LIST` is 55; the `ZEROOS_SYS_MAX` sentinel is 56. Descriptors are per
  process and are not inherited by `SPAWN`.
- Limits: `ZEROOS_FILE_MAX_TRANSFER` = 1 MiB per call (larger requests
  return a short count), `ZEROOS_MAX_FDS` = 32, `ZEROOS_MMAP_MAX_PAGES` =
  64, `ZEROOS_MMAP_MAX_REGIONS` = 4.
- **New errnos:** EIO, EACCES, EEXIST, EFBIG, EISDIR, EMFILE, EMLINK,
  ENAMETOOLONG, ENFILE, ENODEV, ENOSPC, ENOTDIR, ENOTEMPTY, ENOTSUP, ENXIO,
  EROFS, ESPIPE, ESTALE, EUCLEAN, EXDEV. The v1 values (EBADF, ENOENT,
  EPERM, EBUSY, …) are reused unchanged. Values are in `syscall.h` and
  identical to the kernel `SE_*` values.
- **Structures** (`zeroos_stat`, `zeroos_statfs`, `zeroos_dirent` with
  `name[256]`) have fixed layouts. They are `_Static_assert`ed against the
  kernel structures and checked by `userspace/tests/abi_consistency.py`.

### ABI migration notes (R11)
- **Additive:** no existing v1 call, number, structure or errno changed,
  and `ZEROOS_SYSCALL_ABI_VERSION` stays 1.
- **Detection:** before using any call in 25–50, a program must check
  `ZEROOS_ABI_FEATURE_FILES` in `ABI_INFO.features`. Kernels without the
  bit return ENOSYS for those numbers.
- `SYS_MAX` now follows the current ABI enum: file calls 25–50,
  `DISPLAY_INFO`/`DISPLAY_PRESENT` 51/52, `INPUT_POLL`/`INPUT_WAIT` 53/54,
  `PCI_LIST` 55, and the sentinel `ZEROOS_SYS_MAX` 56. Display, input, and PCI
  feature bits are advertised separately in `ABI_INFO`. Code using
  `ZEROOS_SYS_MAX` as an array bound must be rebuilt against the current header.
- Future changes to these structures will add sized, versioned
  successors (new syscall numbers), never change existing layouts.

### Certification: Ring-3 storage probe
`userspace/storage/probe.c` is linked into the kernel image as a static
ELF. The storage manager launches it as uid 0 after certification. It
exits deliberately with one descriptor and one mapping still open, so
that process-exit cleanup is tested too. It covers:
- create, write, read, pread, pwrite, seek, fstat and fsync of
  `/data/user-probe.txt`, or `/ram/…` on diskless boots;
- ENOENT, EEXIST, EBADF, EFAULT and ENOTDIR;
- rename, link (link count 2), unlink and readdir;
- mmap coherence in both directions, msync, truncate-while-mapped EBUSY,
  munmap, and mmap EINVAL/ENXIO;
- statfs;
- EACCES, EPERM on chmod, creation in a 0777 directory as uid 1000 with
  correct owner, and the inability to regain root.

The kernel then requires:
- exit status 0;
- after reaping, no fd table left for the PID and zero pinned
  page-cache pages.

The host re-reads the file from the disk image after QEMU is killed.
