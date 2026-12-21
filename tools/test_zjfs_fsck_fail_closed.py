#!/usr/bin/env python3
"""Source-contract regression for D-58: fsck must fail closed on fatal findings.

Before the fix `zjfs_check()` returned 0 whenever the scan completed, even
when `report->fatal` counted unrepairable structural damage (cross-linked or
unreadable metadata), and a repair attempt cleared nothing while the next
read-write mount succeeded on top of that damage. The fix propagates fatal
findings into the return code and keeps the sticky ERROR flag, so the next
mount is read-only.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
zjfs = (ROOT / "kernel/storage/zjfs.c").read_text(encoding="utf-8")
kernel_test = (ROOT / "kernel/storage/test_fs_malicious.c").read_text(encoding="utf-8")
host = (ROOT / "tools/storage/malicious_images.py").read_text(encoding="utf-8")
mirror = (ROOT / "tools/storage/zjfs.py").read_text(encoding="utf-8")


def body(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth, i = 0, opening
    while i < len(source):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: " + signature)


check = body(zjfs, "int zjfs_check(struct block_device *device,")
# 1. fatal findings propagate into the return code
assert "if (rc==0 && report->fatal)" in check, (
    "fsck must map fatal findings onto its return code")
rc_at = check.index("if (rc==0 && report->fatal)")
assert "rc=-SE_UCLEAN" in check[rc_at:rc_at + 90], (
    "fatal fsck findings must return EUCLEAN (fail closed)")
# it must run after the scan completed (zjc_run) and after close
assert check.index("zjc_run(&c)") < rc_at
assert check.index("zj_close(fs)") < rc_at
# 2. repair must set the sticky ERROR flag on fatal findings, never clear it
assert "fs->sb.state|=ZJ_STATE_ERROR" in check, (
    "repair must keep ERROR sticky when fatal findings remain")
repair_block = check[check.index("if (rc==0 && repair)"):check.index("kmutex_unlock(&fs->lock);", check.index("if (rc==0 && repair)"))]
assert "fs->sb.state&=~ZJ_STATE_ERROR" in repair_block
assert repair_block.index("report->fatal==0") < repair_block.index("fs->sb.state&=~ZJ_STATE_ERROR")

# 3. the mount gate still refuses rw when ERROR is set (the fix relies on it)
open_body = body(zjfs, "static int zj_open(struct block_device *device,")
assert "(fs->sb.state&ZJ_STATE_ERROR) && !checking" in open_body
assert "readonly=1;" in open_body[open_body.index("ZJ_STATE_ERROR"):]

# 4. boot selftest covers the fatal-repair case, and distinguishes the two
#    outcomes: a corrupt non-root inode leaves the image mounted read-only
#    (sticky ERROR), while a corrupt root inode cannot be loaded at all and
#    the mount is refused outright.
case = body(kernel_test, "static int mg_fatal_fsck_case(struct mg_disk *d) {")
assert "repair of fatal inode damage fails closed (D-58)" in case
assert "fsck reports the damaged inode as fatal" in case
assert "fatal repair leaves ERROR sticky in the superblock" in case
assert "fatal repair leaves ERROR sticky: mount is read-only" in case
assert "read-only scan of a damaged root inode fails closed (D-58)" in case
assert "damaged root inode refuses the mount entirely" in case
assert "restored image mounts read-write" in case

# 5. host mirror keeps ERROR sticky on fatal repair and the suite runs the case
assert 'fs.s["state"] |= STATE_ERROR' in mirror
assert "fatal fsck fail-closed" in host
assert "fatal-repair image still accepts edits" in host

print("ZJFS fsck fatal fail-closed contract: PASS")
