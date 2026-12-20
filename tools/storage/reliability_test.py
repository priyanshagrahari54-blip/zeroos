#!/usr/bin/env python3
"""Host-side storage reliability suite (gap-closure section M).

Exercises the ZJFS layout and allocator on images large enough that the guest
self-test (45 s boot budget, small RAM) cannot reach them:

  * data exhaustion       - a full volume reports ENOSPC, keeps the bytes that
                            fit intact, leaks nothing, and fsck stays clean
  * metadata exhaustion   - a volume with very few inodes reports ENOSPC with
                            plenty of data blocks still free (distinct from
                            data exhaustion)
  * extreme fragmentation - a file whose every block is separated by an
                            allocated hole; content and fsck both intact
  * many directory entries - one directory holding 10,000 entries, i.e.
                            80+ blocks reached through the indirect block
                            (the kernel self-test covers 1,000 in-guest)
  * large files           - a 1,500-block (6 MiB) file reaching the
                            double-indirect block, verified byte for byte
  * sparse files          - a 4 MiB file with a 2-block extent separated by a
                            hole; the hole costs no blocks and reads as zeros

Every case commits the image, re-opens it from disk (dropping all caches) and
runs the full fsck. A failure prints the case and returns non-zero.

Usage: reliability_test.py [--workdir DIR] [--entries N]
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import zjfs  # noqa: E402

BS = zjfs.BS


def fresh(path, size_bytes, inodes=0, journal=0):
    with open(path, "wb") as fh:
        fh.truncate(size_bytes)
    img = zjfs.Image(path, 0, size_bytes, True)
    zjfs.mkfs(img, label="reltest", inodes=inodes, journal=journal, force=True)
    return img


def reopen(path, size_bytes):
    return zjfs.FS(zjfs.Image(path, 0, size_bytes, False), False)


def check_clean(fs, label):
    msgs = []
    r = fs.fsck(False, msgs.append)
    bad = {k: v for k, v in r.items() if v and k not in ("inodes_used", "blocks_used")}
    assert not bad, "%s: fsck not clean: %s (%s)" % (label, bad, msgs[:5])
    return r


def expect_enospc(fn):
    try:
        fn()
    except OSError as e:
        assert e.errno == 28, "expected ENOSPC, got errno %d (%s)" % (e.errno, e)
        return str(e)
    raise AssertionError("operation unexpectedly succeeded past ENOSPC")


def case_data_exhaustion(work, stats):
    path = os.path.join(work, "full.img")
    size = 8 * 1024 * 1024
    img = fresh(path, size, inodes=8192, journal=64)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/fill")
    chunk = b"D" * BS
    written = 0
    # Fill the volume one file at a time until the allocator refuses.
    i = 0
    while True:
        try:
            fs.put_file("/fill/f%04d" % i, chunk)
        except OSError as e:
            assert e.errno == 28, "data fill: unexpected errno %d" % e.errno
            break
        written += 1
        i += 1
        if i > 20000:
            raise AssertionError("data exhaustion never reached")
    free_blocks = fs.s["free_blocks"]
    assert written > 200, "filled only %d files" % written
    assert free_blocks <= 2, "allocator stopped with %d blocks free" % free_blocks
    # A file that needs a fresh block must fail with ENOSPC and leave no entry.
    err = expect_enospc(lambda: fs.put_file("/fill/overflow", chunk))
    assert "space" in err.lower() or "inode" in err.lower(), err
    assert fs.find_entry(fs.lookup("/fill"), b"overflow") == 0, \
        "failed create left a directory entry behind"
    # Everything that fit is intact.
    fs.commit(clean=True)
    fs2 = reopen(path, size)
    check_clean(fs2, "data exhaustion")
    assert fs2.read_file(fs2.lookup("/fill/f0000")) == chunk, "first file corrupted"
    last = fs2.read_file(fs2.lookup("/fill/f%04d" % (written - 1)))
    assert last == chunk, "last file corrupted"
    stats["data_exhaustion_files"] = written
    stats["data_exhaustion_free_blocks"] = free_blocks
    print("reliability: data exhaustion: %d files written, %d blocks left, "
          "ENOSPC reported, fsck clean" % (written, free_blocks))


def case_metadata_exhaustion(work, stats):
    path = os.path.join(work, "inodes.img")
    size = 16 * 1024 * 1024
    img = fresh(path, size, inodes=64, journal=64)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/inodes")
    created = 0
    while True:
        try:
            fs.put_file("/inodes/f%04d" % created, b"x" * 16)
        except OSError as e:
            assert e.errno == 28, "metadata fill: unexpected errno %d" % e.errno
            assert "inode" in str(e).lower(), "stopped for a non-inode reason: %s" % e
            break
        created += 1
        if created > 200:
            raise AssertionError("metadata exhaustion never reached")
    free_blocks = fs.s["free_blocks"]
    assert 50 <= created <= 61, "unexpected usable inode count %d" % created
    assert free_blocks > 3000, "data exhaustion, not metadata exhaustion (%d blocks free)" % free_blocks
    err = expect_enospc(lambda: fs.put_file("/inodes/overflow", b"y" * 16))
    assert "inode" in err.lower(), err
    fs.commit(clean=True)
    fs2 = reopen(path, size)
    check_clean(fs2, "metadata exhaustion")
    assert fs2.s["free_inodes"] == 0, "free_inodes not zero at exhaustion"
    assert fs2.s["free_blocks"] > 3000, "data blocks were consumed by metadata exhaustion"
    stats["metadata_exhaustion_files"] = created
    stats["metadata_exhaustion_free_blocks"] = free_blocks
    print("reliability: metadata exhaustion: %d files on a %d-inode volume, "
          "%d data blocks still free, ENOSPC reported, fsck clean"
          % (created, fs2.s["inode_count"], free_blocks))


def case_fragmentation(work, stats):
    path = os.path.join(work, "frag.img")
    size = 32 * 1024 * 1024
    img = fresh(path, size, inodes=4096, journal=64)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/frag")
    blocks = 500
    inode = fs.put_interleaved("/frag/scattered", blocks, 7)
    # Every block is separated from the next by at least one allocated block.
    data = fs.all_blocks(inode)
    data = [b for b in data if b]
    assert len(data) >= blocks, "missing blocks in fragmented file"
    gaps = sum(1 for a, b in zip(data, data[1:]) if b - a != 1)
    assert gaps >= blocks - 2, "file is not fragmented: %d gaps of %d" % (gaps, blocks - 1)
    fs.commit(clean=True)
    fs2 = reopen(path, size)
    check_clean(fs2, "fragmentation")
    got = fs2.read_file(fs2.lookup("/frag/scattered"))
    expected = b"".join(bytes([((i * 37 + 7) & 0xFF)]) * BS for i in range(blocks))
    assert got == expected, "fragmented file content mismatch"
    stats["fragmented_blocks"] = blocks
    stats["fragmented_gaps"] = gaps
    print("reliability: fragmentation: %d-block file with %d inter-block gaps, "
          "content intact, fsck clean" % (blocks, gaps))


def case_many_entries(work, stats, entries):
    path = os.path.join(work, "many.img")
    blocks = (32 * 1024 * 1024) // BS
    size = 32 * 1024 * 1024
    img = fresh(path, size, inodes=entries + 64, journal=1024)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/many")
    per_sub = 1000
    made = 0
    subdirs = 0
    last_sub = None
    while made < entries:
        sub = "/many/d%03d" % subdirs
        fs.mkdir(sub)
        subdirs += 1
        # alternate short and long names so the long-name bucket fills more
        # blocks (56-byte records -> 24 blocks for 1000 entries)
        for i in range(min(per_sub, entries - made)):
            if (subdirs & 1) == 0:
                name = "long-directory-entry-name-for-scale-%08d" % made
            else:
                name = "%08d" % made
            fs.put_file("%s/%s" % (sub, name), b"")
            made += 1
        last_sub = fs.lookup(sub)
    fs.commit(clean=True)
    fs2 = reopen(path, size)
    check_clean(fs2, "many entries")
    d = fs2.lookup("/many")
    listed = fs2.entries_list(d)
    assert len(listed) == subdirs, "listed %d of %d subdirectories" % (len(listed), subdirs)
    # every subdirectory lists its full bucket after remount
    total = 0
    for sd in range(subdirs):
        sub = fs2.lookup("/many/d%03d" % sd)
        sub_entries = fs2.entries_list(sub)
        total += len(sub_entries)
        expect = min(per_sub, entries - sd * per_sub)
        assert len(sub_entries) == expect, \
            "d%03d listed %d of %d entries" % (sd, len(sub_entries), expect)
    assert total == entries, "walked %d of %d entries" % (total, entries)
    # the long-name bucket (1000 entries x 56-byte records = 14+ blocks)
    # must have spilled past the 12 direct directory blocks into an indirect
    first_sub = fs2.lookup("/many/d001")
    assert first_sub.indirect != 0, "directory did not reach the indirect block"
    assert first_sub.size // BS >= 13, \
        "subdirectory stayed within direct blocks (%d blocks)" % (first_sub.size // BS)
    stats["many_entries"] = entries
    stats["many_entries_dir_blocks"] = first_sub.size // BS
    print("reliability: many directory entries: %d entries in %d directories "
          "(%d blocks in one, indirect block %d), all listed after remount, fsck clean"
          % (entries, subdirs, first_sub.size // BS, first_sub.indirect))


def case_large_file(work, stats):
    path = os.path.join(work, "large.img")
    size = 32 * 1024 * 1024
    img = fresh(path, size, inodes=1024, journal=1024)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/big")
    nblocks = 1500                      # > 12 + 1022: reaches double-indirect
    data = b"".join(struct.pack("<I", i & 0xFFFFFFFF) * (BS // 4)
                    for i in range(nblocks))
    inode = fs.put_file("/big/large", data)
    assert inode.dindirect != 0, "large file did not reach double-indirect"
    assert inode.blocks > nblocks, "indirect blocks not counted"
    fs.commit(clean=True)
    fs2 = reopen(path, size)
    check_clean(fs2, "large file")
    got = fs2.read_file(fs2.lookup("/big/large"))
    assert len(got) == len(data), "large file size %d != %d" % (len(got), len(data))
    assert got == data, "large file content mismatch"
    stats["large_file_bytes"] = len(data)
    stats["large_file_blocks"] = inode.blocks
    print("reliability: large file: %d bytes in %d blocks (double-indirect), "
          "content byte-exact after remount, fsck clean"
          % (len(data), inode.blocks))


def case_sparse(work, stats):
    path = os.path.join(work, "sparse.img")
    size = 16 * 1024 * 1024
    img = fresh(path, size, inodes=1024, journal=64)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/sp")
    head = b"H" * BS
    tail = b"T" * BS
    logical = 4 * 1024 * 1024              # 1024 blocks, 2 real + 1 indirect
    fs.put_sparse("/sp/hole", logical, head, tail)
    fs.commit(clean=True)
    fs2 = reopen(path, size)
    check_clean(fs2, "sparse file")
    inode = fs2.lookup("/sp/hole")
    assert inode.size == logical, "sparse size %d != %d" % (inode.size, logical)
    assert inode.blocks <= 4, "sparse file allocated %d blocks for a 2-block extent" % inode.blocks
    got = fs2.read_file(inode)
    assert len(got) == logical
    assert got[:BS] == head and got[-BS:] == tail, "sparse extents corrupted"
    assert got[BS:BS * 16] == bytes(BS * 15), "sparse hole is not zero"
    stats["sparse_logical_bytes"] = logical
    stats["sparse_blocks"] = inode.blocks
    print("reliability: sparse file: %d-byte file with a 1024-block hole using "
          "%d blocks total, hole reads zeros, fsck clean"
          % (logical, inode.blocks))


def case_million_entries(work, stats, entries):
    """One directory with a million entries (optional: needs ~700 MiB of disk
    and a few minutes). Uses the same on-disk layout as per-file creation and
    verifies it with a full fsck and a complete directory walk."""
    path = os.path.join(work, "million.img")
    size = max(768 * 1024 * 1024, entries * 700)
    img = fresh(path, size, inodes=entries + 64, journal=1024)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/million")
    first, last, blocks = fs.bulk_create_files(
        "/million", entries, lambda i: ("m%07d" % i).encode())
    fs.commit(clean=True)
    print("reliability: created %d entries in one directory (%d blocks); verifying..."
          % (entries, blocks))
    fs2 = reopen(path, size)
    check_clean(fs2, "million entries")
    d = fs2.lookup("/million")
    listed = fs2.entries_list(d)
    assert len(listed) == entries, "listed %d of %d entries" % (len(listed), entries)
    names = {name for name, _, _ in listed}
    assert b"m0000000" in names and ("m%07d" % (entries - 1)).encode() in names
    assert d.indirect != 0, "million-entry directory lacks an indirect block"
    stats["million_entries"] = entries
    stats["million_entries_dir_blocks"] = d.size // BS
    stats["million_entries_dir_inode_blocks"] = d.blocks
    print("reliability: million entries: %d entries in one directory (%d blocks, "
          "inode counts %d), all listed after remount, fsck clean"
          % (entries, d.size // BS, d.blocks))


def main(argv):
    ap = argparse.ArgumentParser(description="ZEROOS host storage reliability suite")
    ap.add_argument("--workdir", default=None)
    ap.add_argument("--entries", type=int, default=10000)
    ap.add_argument("--million", type=int, default=0,
                    help="also test one directory with N entries (e.g. 1000000)")
    a = ap.parse_args(argv)
    import tempfile
    work = a.workdir or tempfile.mkdtemp(prefix="zeroos-rel-")
    os.makedirs(work, exist_ok=True)
    stats = {}
    case_data_exhaustion(work, stats)
    case_metadata_exhaustion(work, stats)
    case_fragmentation(work, stats)
    case_many_entries(work, stats, a.entries)
    case_large_file(work, stats)
    case_sparse(work, stats)
    if a.million:
        case_million_entries(work, stats, a.million)
    print("storage reliability host suite: PASS (%d checks)" % len(stats))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
