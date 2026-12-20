# ZEROOS Audit — V17: kernel/storage/zjfs.c journal/metadata corruption fuzz

**Branch:** `arena/da9d1e88-zeroos` · **Scope:** `kernel/storage/zjfs.c` (journaling
fs: format/probe/mount/check/repair/commit), first host drive of the kernel
implementation (`tools/storage/host_selftest.sh` only exercises the *python*
reference `tools/storage/zjfs.py`).
**Harness:** `audit_v17_zjfs_fuzz.c` — 32 MB in-memory block device behind a
working async `block_request_*` backend (submit executes synchronously), ASan+UBSan
(`-fno-sanitize-recover=all`), real `kernel/crc.c` + `kernel/kstring.c`.
**Result:** **614 checks — ALL PASSED** (rc=0, 600 corruption iterations).
One finding: **D-58 (MEDIUM)**.

## D-58 (NEW, MEDIUM) — fsck fail-open: fatal findings never block a read-write mount

**Sites:**
- `zjc_run()` (`kernel/storage/zjfs.c:2711`) returns `0` on a completed scan
  **regardless of `report->fatal`** (fatal is incremented at 4 sites: cross-linked
  block, unreadable inode, unreadable/dirty indirect blocks);
- `zjfs_check()` repair block (`zjfs.c:2931-2934`) only ever
  **clears** `ZJ_STATE_ERROR` (`if (report->fatal==0) fs->sb.state &= ~ZJ_STATE_ERROR`)
  — nothing in the checker ever *sets* it;
- the rw-mount gate `zj_open()` (`zjfs.c:2452`) is
  `if ((fs->sb.state & ZJ_STATE_ERROR) && !checking) → readonly`.

**Root cause:** the fsck verdict is carried *only* in `report->fatal`; it is
never propagated to (a) the function's return code or (b) the sticky on-disk
`ZJ_STATE_ERROR` flag. The flag's own comment says *"sticky until fsck clears it"*
(`zjfs.h:50`) — i.e. fsck owns the flag's lifecycle — yet the runtime-error path
(`zj_record_error`, `zjfs.c:234`, `disk->state |= ZJ_STATE_ERROR`) is the only
writer. The checker is asymmetric: it can clear the flag it never sets.

**Dynamic proof (harness test H):**
1. format → probe → check: all clean (validation gate for the whole harness);
2. flip one byte in the root inode's checksum field (inode table);
3. `zjfs_check(repair=1)` → **`rc=0`, `fatal=1`** (unrepairable: data is gone);
4. `zjfs_mount(flags=0)` → **`rc=0`, `readonly=0`** — the gate at `zj_open:2452`
   never fires because the state is still `ZJ_STATE_CLEAN`.

**Impact:** after "successful" repair of a fatally corrupt filesystem, a
read-write mount succeeds and subsequent writes proceed on top of cross-linked /
unreadable metadata — turning contained corruption into cascading corruption.
Standard fsck contract (ext2/ufs-style) leaves the filesystem *marked* when
uncorrected fatal errors remain; ZJFS does not. Compounding: `zjfs_check` returns
`0` whenever the scan merely completed, so a caller that trusts the return code
alone sees "healthy" (14/400 random-corruption iterations hit this exact
`rc==0 && fatal>0` state; another 14 showed `repair rc=0` with the recheck still
`fatal`).

**Callers today:** none in-tree (`zjfs_check` has no callers yet) — the bug is
latent in the API that stage10-style release gates would rely on. Mount *does*
correctly degrade to ro for runtime-recorded errors; only the fsck-found class
escapes.

## Robustness evidence (what survived — no crash, no hang, fail-closed where designed)

| Probe | Result |
|---|---|
| Gate: format → probe → check on fresh fs | `rc=0`, report all-zero — stub/backend validated |
| A: primary superblock byte flipped | `probe=0` via **backup fallback**; repair → recheck clean |
| B: **both** superblocks damaged | `probe=-117`, `check(repair)=-117`, still not probeable — **fail-closed** |
| C: zeroed 32 MB image | probe and check both refuse — **fail-closed** |
| D: undersized device (16 sectors) | `format` refuses (`-SE_NOSPC/-SE_INVAL`), no crash |
| E: **400 random corruption iterations** (1-4 random byte flips each, full image) | zero ASan/UBSan findings; 385 landed in unused space, 14 repairable→clean, 1 stable-fatal; the `rc==0 && fatal>0` cases are D-58 |
| F: **200 journal-region-only corruptions** (blocks 1..256) | zero invariant violations — journal replay/check path stable under direct metadata damage |
| G: torn transaction injection (DESC magic at journal start, no COMMIT) | `journal superblock invalid; checking descriptor/commit` — replay logic handles it, no crash, recheck `rc=0` |
| H: root-inode checksum corruption | the D-58 fail-open probe above |

## Method / harness notes

- The kernel zjfs has **no host harness upstream** — `tools/storage/host_selftest.sh`
  drives `tools/storage/zjfs.py` (python reference). This is the first host build
  of `kernel/storage/zjfs.c`.
- Stub surface: `block_rw`/`block_flush` (memcpy into the image), a *working*
  `block_request_alloc/add_buffer/submit/wait` backend (zjfs's `zj_write_batch`
  sets `r->op`/`r->lba` directly and passes buffer pointers as `physical`),
  `block_root`, page allocators, no-op `kmutex`, tick clocks, and **loud
  abort-stubs** for the data-path-only APIs (`pc_*`, `vfs_inode_cached`) — format
  and check never reached them (validated at runtime).
- `klog` comes from `kernel/kstring.c` (do not stub it), `crc32c` from
  `kernel/crc.c` (real checksums — corrupting a byte must actually break them).
- LeakSanitizer noise: `zjfs_mount` without an unmount leaks the `zj_fs` scratch
  allocations — harness artifact (no umount API exercised), a format+check+repair
  only probe is leak-clean.
- stdout is fully buffered when redirected; ASan's leak-exit path uses `_exit`
  and can truncate the tail — run with `ASAN_OPTIONS=detect_leaks=0` (or line
  buffering) when the full trace matters.
- No source files were modified (audit-only rule).
