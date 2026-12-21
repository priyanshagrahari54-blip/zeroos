#!/usr/bin/env python3
"""Source-level regression for D-41: ZJFS transaction credits are a hard bound.

zj_begin() used to promise a credit reservation it never checked: a legal
16-block journal gives txn_max=13, while truncate reserves 72 credits. The
reservation overflowed, zj_bdirty() aborted the filesystem mid-operation, and
the void abort path still returned success to the caller. zj_begin must now
refuse an over-large reservation, and truncate must size its reservation and
chunk to the journal it actually has.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
zjfs = (ROOT / "kernel/storage/zjfs.c").read_text(encoding="utf-8")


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


begin = body(zjfs, "static int zj_begin(struct zj_fs *fs, uint32_t credits)")
bound = begin.index("if (credits>fs->txn_max)")
assert "return -SE_NOSPC;" in begin[bound:bound + 60], (
    "an over-size reservation must fail closed with ENOSPC")
assert bound < begin.index("fs->txn_count+credits>fs->txn_max"), (
    "the bound must be checked before the auto-commit decision")
assert begin.index("credits+=1U;") < bound, (
    "the superblock credit must be counted before the bound check")

truncate = body(zjfs, "static int zj_truncate_blocks(struct zj_fs *fs, struct vfs_inode *inode, uint64_t first)")
assert "uint32_t credits=72U;" in truncate
assert "if (credits+1U>fs->txn_max)" in truncate
assert "credits=fs->txn_max>1U ? fs->txn_max-1U : 1U;" in truncate
assert "uint32_t chunk=ZJ_TRUNC_CHUNK;" in truncate
assert "chunk=credits>10U ? credits-10U : 1U;" in truncate
assert "int rc=zj_begin(fs,credits);" in truncate
assert "uint32_t budget=chunk;" in truncate
assert "zj_begin(fs,72)" not in truncate, (
    "truncate must not reserve a fixed 72 credits")

# The clamp must keep the reservation inside the journal: credits carry +1 for
# the superblock in zj_begin, so credits must stay <= txn_max - 1.
assert "credits+1U>fs->txn_max" in truncate and "fs->txn_max-1U" in truncate

# The byte-granularity mount path derives txn_max from the journal size; the
# floor still permits a 16-block journal, which is exactly what the clamp
# covers. The in-tree self-test pins both small-journal refusal and chunking.
selftest = (ROOT / "kernel/storage/test_fs.c").read_text(encoding="utf-8")
assert "tf_credit_bounds" in selftest
assert "VFS_O_CREAT|VFS_O_TRUNC|VFS_O_WRONLY,\n                      0644,&f)==-SE_NOSPC" in selftest or \
       "options.journal_blocks=16;" in selftest
assert "options.journal_blocks=16;" in selftest
assert "options.journal_blocks=64;" in selftest
assert '"credit-bounds"' in selftest

print("ZJFS transaction-credit bound contract: PASS")
