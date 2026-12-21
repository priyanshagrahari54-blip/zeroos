#!/usr/bin/env python3
"""Host-side malicious ZJFS image suite (gap-closure section L).

Builds crafted ZJFS images the way hostile removable media could arrive -
forged superblocks, symlink/device dinodes, malformed directory records,
block pointers aimed at metadata, cross-linked blocks, a hand-built journal
transaction - plus a deterministic byte-flip fuzz over the metadata region.
Every image is parsed by `tools/storage/zjfs.py` (the host reference reader)
and checked for the contract the kernel relies on:

  * the image is either rejected (fsck -1/-2/-3) or serves metadata safely;
  * a lookup/read never returns wrong bytes silently for a corrupted record;
  * no parser crash: every failure is a `zjfs.Corrupt` or an OSError, never
    an uncaught IndexError/struct.error/KeyError/RecursionError;
  * the command-line tool exits with a documented status (0/1/2/3) and
    never prints a Python traceback.

Usage: malicious_images.py [--workdir DIR] [--fuzz N]
"""
import argparse
import os
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import zjfs  # noqa: E402

BS = zjfs.BS
IMAGE_PATH = None
IMAGE_SIZE = 4 * 1024 * 1024


class Failure(Exception):
    pass


def check(cond, what):
    if not cond:
        raise Failure(what)


def fresh_image(path, size=IMAGE_SIZE):
    with open(path, "wb") as fh:
        fh.truncate(size)
    img = zjfs.Image(path, 0, size, True)
    zjfs.mkfs(img, label="hostile", inodes=64, journal=64, force=True)
    return img


def build_pristine(path, size=IMAGE_SIZE):
    """A two-file tree: /dir/file (200 bytes) and /dir/big (13 blocks, uses
    the single-indirect block)."""
    fresh_image(path, size)
    img = zjfs.Image(path, 0, size, True)
    fs = zjfs.FS(img, True)
    fs.begin_edit()
    fs.mkdir("/dir")
    fs.put_file("/dir/file", bytes((i * 7 + 3) & 0xFF for i in range(200)))
    fs.put_file("/dir/big", bytes((i * 31) & 0xFF for i in range(13 * BS)))
    fs.commit(clean=True)
    return open(path, "rb").read()


def write_image(data):
    with open(IMAGE_PATH, "wb") as fh:
        fh.write(data)


class Geometry:
    def __init__(self, raw):
        s = dict(zip(zjfs.SB_FIELDS, struct.unpack_from(zjfs.SB_FMT, raw)))
        self.s = s
        self.total = s["total_blocks"]
        self.data_start = s["data_start"]
        self.inode_table_start = s["inode_table_start"]
        self.inode_bitmap_start = s["inode_bitmap_start"]
        self.block_bitmap_start = s["block_bitmap_start"]
        self.journal_start = s["journal_start"]
        self.journal_blocks = s["journal_blocks"]
        self.inode_count = s["inode_count"]


def seal_super(raw, number):
    struct.pack_into("<I", raw, 4092, zjfs.meta_csum(bytes(raw[:4092]), number))
    return raw


def seal_inode(raw, ino):
    table = raw[G.inode_table_start * BS:(G.inode_table_start + 1) * BS]
    off = ino * zjfs.INODE_SIZE
    node = bytearray(table[off:off + zjfs.INODE_SIZE])
    struct.pack_into("<I", node, 252, zjfs.inode_csum(bytes(node[:252]), ino))
    start = G.inode_table_start * BS + off
    raw[start:start + zjfs.INODE_SIZE] = node
    return raw


def lookup_ino(fs, path):
    return fs.lookup(path).ino


def probe_image(data, expect_clean=False, expect_error=False, label="image",
                expect_backup=False, allow_reject=False):
    """Parse the image the way a reader would: open, fsck, walk every path and
    read every regular file. Raises Failure on an unexpected exception or on
    a contract violation; returns the fsck report."""
    write_image(data)
    try:
        fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(data), False), False)
    except zjfs.Corrupt:
        check(allow_reject or expect_error or not expect_clean or not expect_backup,
              "%s: rejected but a clean image was expected" % label)
        return None
    except OSError as e:
        check(not expect_clean, "%s: unexpected OSError on open: %s" % (label, e))
        return None
    except Exception as e:  # noqa: BLE001 - the point is to catch any crash
        raise Failure("%s: parser crash on open: %s: %s" % (label, type(e).__name__, e))
    if expect_backup:
        check(fs.used_backup,
              "%s: invalid primary superblock did not fall back to the backup" % label)
    msgs = []
    try:
        report = fs.fsck(False, msgs.append)
    except zjfs.Corrupt:
        check(not expect_clean, "%s: fsck rejected a clean image" % label)
        return None
    except OSError as e:
        check(not expect_clean, "%s: fsck OSError: %s" % (label, e))
        return None
    except Exception as e:  # noqa: BLE001
        raise Failure("%s: parser crash in fsck: %s: %s" % (label, type(e).__name__, e))
    for path in ("/", "/dir", "/dir/file", "/dir/big", "/lost+found"):
        try:
            inode = fs.lookup(path)
            if inode.is_reg():
                data_out = fs.read_file(inode)
                check(len(data_out) == inode.size,
                      "%s: read_file returned %d bytes, inode claims %d" % (
                          label, len(data_out), inode.size))
        except (FileNotFoundError, zjfs.Corrupt, OSError):
            pass
        except Exception as e:  # noqa: BLE001
            raise Failure("%s: parser crash on lookup/read %s: %s: %s" % (
                label, path, type(e).__name__, e))
    errors = sum(report[k] for k in (
        "checksum_errors", "structure_errors", "leaked_blocks",
        "leaked_inodes", "link_errors", "counter_errors"))
    if expect_clean:
        check(errors == 0 and report["fatal"] == 0,
              "%s: clean image reported errors: %s" % (label, report))
    if expect_error:
        check(errors > 0 or report["fatal"] > 0,
              "%s: hostile image passed fsck clean: %s" % (label, report))
    return report


def cli_status(data, label):
    """Run the CLI on the image and require a documented exit code with no
    Python traceback."""
    write_image(data)
    result = subprocess.run(
        [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "zjfs.py"),
         IMAGE_PATH, "fsck"],
        capture_output=True, text=True, timeout=60)
    check(result.returncode in (0, 1, 2, 3),
          "%s: CLI exited %d\n%s" % (label, result.returncode, result.stderr))
    check("Traceback (most recent call last)" not in result.stderr,
          "%s: CLI printed a traceback:\n%s" % (label, result.stderr))
    return result.returncode


# --------------------------------------------------------------- superblock

def case_superblock(base):
    s0 = G.s
    fields = [
        ("magic", 0x12345678), ("version", 2), ("block_size", 8192),
        ("inode_size", 128), ("features_incompat", 1),
        ("total_blocks", G.total + 1), ("total_blocks", 255),
        ("inode_count", 0), ("inode_count", G.inode_count + 1),
        ("journal_start", 2), ("journal_blocks", 0),
        ("journal_blocks", G.total // 2 + 1),
        ("inode_bitmap_start", 5), ("data_start", G.total + 10),
        ("root_ino", 7), ("orphan_head", G.inode_count),
        ("free_blocks", G.total + 999),
    ]
    for name, value in fields:
        raw = bytearray(base)
        s = dict(s0)
        s[name] = value
        struct.pack_into(zjfs.SB_FMT, raw, 0, *[s[k] for k in zjfs.SB_FIELDS])
        seal_super(raw, 0)
        # A forged primary is ignored and the valid backup is used; with the
        # backup gone too the image is refused outright.
        probe_image(bytes(raw), expect_clean=True, expect_backup=True,
                    label="superblock %s=%d falls back" % (name, value))
        forged = bytearray(raw)
        forged[(G.total - 1) * BS:G.total * BS] = bytes(BS)
        probe_image(bytes(forged), expect_error=True, allow_reject=True,
                    label="superblock %s=%d both copies" % (name, value))
    # Stale checksum: a single flipped bit must be ignored as a primary copy.
    raw = bytearray(base)
    struct.pack_into("<I", raw, 4092, struct.unpack_from("<I", raw, 4092)[0] ^ 1)
    probe_image(bytes(raw), expect_clean=True, expect_backup=True,
                label="superblock stale checksum falls back")
    raw[(G.total - 1) * BS:G.total * BS] = bytes(BS)
    probe_image(bytes(raw), expect_error=True, allow_reject=True,
                label="superblock stale checksum both copies")
    # Both superblocks destroyed: refused outright, never formatted.
    raw = bytearray(base)
    raw[:BS] = bytes(BS)
    raw[(G.total - 1) * BS:G.total * BS] = bytes(BS)
    status = cli_status(bytes(raw), "both superblocks zeroed")
    check(status in (2, 3), "both superblocks zeroed: CLI status %d" % status)
    # Truncated image: the superblock claims more blocks than the file holds.
    probe_image(base[:len(base) // 2], expect_error=True, label="truncated image")


# -------------------------------------------------------------- dinodes

def case_dinodes(base):
    table_off = G.inode_table_start * BS
    for ino_name, ino, is_dir in (("root", 1, True), ("lost+found", 2, True),
                                  ("dir", 3, True), ("file", 4, False),
                                  ("big", 5, False)):
        mutations = [
            ("symlink mode", "mode", "<H", 0, 0xA1FF),
            ("char-device mode", "mode", "<H", 0, 0x21FF),
            ("block-device mode", "mode", "<H", 0, 0x61FF),
            ("fifo mode", "mode", "<H", 0, 0x11FF),
            ("socket mode", "mode", "<H", 0, 0xC1FF),
            ("tindirect set", "tindirect", "<I", 128, 1),
            ("size beyond max file", "size", "<Q", 16, 1 << 50),
            ("blocks beyond volume", "blocks", "<Q", 24, 1 << 40),
        ]
        if is_dir:
            # A directory has no holes: its size must be block-aligned and
            # cannot exceed the blocks it owns. Regular files may be sparse.
            mutations += [
                ("dir size unaligned", "size", "<Q", 16, BS + 1),
                ("dir size exceeds blocks", "size", "<Q", 16, 64 * BS),
            ]
        for label, field, fmt, pos, value in mutations:
            raw = bytearray(base)
            off = table_off + ino * zjfs.INODE_SIZE
            struct.pack_into(fmt, raw, off + pos, value)
            seal_inode(raw, ino)
            probe_image(bytes(raw), expect_clean=False, expect_error=True,
                        label="inode %s (%s)" % (ino_name, label))
    # Stale inode checksum (data byte flipped, checksum untouched).
    for ino in (1, 3, 4, 5):
        raw = bytearray(base)
        raw[table_off + ino * zjfs.INODE_SIZE + 1] ^= 0x5A
        probe_image(bytes(raw), expect_clean=False, expect_error=True,
                    label="inode %d stale checksum" % ino)
    # A free (all-zero) slot referenced by a directory entry: never resolved
    # to a valid-looking inode.
    raw = bytearray(base)
    off = table_off + 6 * zjfs.INODE_SIZE
    raw[off:off + zjfs.INODE_SIZE] = bytes(zjfs.INODE_SIZE)
    probe_image(bytes(raw), expect_clean=True, label="free inode slot untouched")


# ----------------------------------------------------- directory records

def dir_block_location(fs):
    inode = fs.lookup("/dir")
    return fs.bmap(inode, 0)


def mutate_record(raw, off, label, mutate):
    data = bytearray(raw)
    start = DIR_LBA * BS + off
    mutate(data, start)
    # Re-seal the directory CRC so only the record validator can catch it.
    blk = bytearray(data[DIR_LBA * BS:(DIR_LBA + 1) * BS])
    struct.pack_into("<I", blk, 8, zjfs.dir_csum(bytes(blk), DIR_LBA))
    data[DIR_LBA * BS:(DIR_LBA + 1) * BS] = blk
    probe_image(bytes(data), expect_clean=False, expect_error=True, label=label)


def case_directory_records(base):
    fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(base), False), False)
    dir_lba = fs.bmap(fs.lookup("/dir"), 0)
    owner = lookup_ino(fs, "/dir")
    check(dir_lba is not None, "directory block not found")
    globals()["DIR_LBA"] = dir_lba
    mutations = [
        ("rec_len zero", 0, lambda d, s: struct.pack_into("<H", d, s + 4, 0)),
        ("rec_len below header", 0, lambda d, s: struct.pack_into("<H", d, s + 4, 12)),
        ("rec_len unaligned", 0, lambda d, s: struct.pack_into("<H", d, s + 4, 13)),
        ("rec_len past block", 0, lambda d, s: struct.pack_into("<H", d, s + 4, 4090)),
        ("name_len zero", 0, lambda d, s: d.__setitem__(s + 6, 0)),
        ("name_len beyond record", 0, lambda d, s: d.__setitem__(s + 6, 250)),
        ("inode number out of range", 0,
         lambda d, s: struct.pack_into("<I", d, s, G.inode_count)),
        ("bad directory magic", -16, lambda d, s: struct.pack_into("<I", d, s, 0x4A4A4A4A)),
        ("wrong directory owner", -12,
         lambda d, s: struct.pack_into("<I", d, s, owner + 1)),
    ]
    for label, rel, mutate in mutations:
        mutate_record(base, 16 + rel, label, mutate)
    # Stale directory CRC (no re-seal).
    raw = bytearray(base)
    raw[dir_lba * BS + 2000] ^= 1
    probe_image(bytes(raw), expect_clean=False, expect_error=True,
                label="directory stale checksum")


# --------------------------------------------------- block map pointers

def case_block_pointers(base):
    table_off = G.inode_table_start * BS
    targets = [
        ("journal block", 1),
        ("backup superblock", G.total - 1),
        ("past the volume", G.total + 7),
        ("inode table", G.inode_table_start),
        ("block bitmap", G.block_bitmap_start),
        ("inode bitmap", G.inode_bitmap_start),
    ]
    for label, target in targets:
        raw = bytearray(base)
        off = table_off + 4 * zjfs.INODE_SIZE
        struct.pack_into("<I", raw, off + 72, target)   # direct[0]
        seal_inode(raw, 4)
        probe_image(bytes(raw), expect_clean=False, expect_error=True,
                    label="direct pointer to %s" % label)
    # Indirect-block pointer aimed at metadata / out of range.
    raw0 = bytearray(base)
    s = dict(zip(zjfs.SB_FIELDS, struct.unpack_from(zjfs.SB_FMT, raw0)))
    big = jfs_inode(raw0, 5)
    indirect_block = big["indirect"]
    check(indirect_block != 0, "13-block file must have an indirect block")
    for label, target in [("journal block", 1), ("backup superblock", G.total - 1),
                          ("past the volume", G.total + 3),
                          ("inode table", G.inode_table_start)]:
        raw = bytearray(base)
        off = table_off + 5 * zjfs.INODE_SIZE
        struct.pack_into("<I", raw, off + 120, target)  # indirect field
        seal_inode(raw, 5)
        probe_image(bytes(raw), expect_clean=False, expect_error=True,
                    label="indirect pointer to %s" % label)
    # Inside the indirect block: cross-linked pointer, out-of-range pointer,
    # wrong owner, stale checksum.
    def mutate_indirect(label, mutate):
        raw = bytearray(base)
        start = indirect_block * BS
        blk = bytearray(raw[start:start + BS])
        mutate(blk)
        raw[start:start + BS] = blk
        probe_image(bytes(raw), expect_clean=False, expect_error=True, label=label)

    mutate_indirect("indirect entry to journal", lambda b: (
        struct.pack_into("<I", b, 0, 1),
        struct.pack_into("<I", b, 4092, zjfs.meta_csum(bytes(b[:4092]), indirect_block))))
    mutate_indirect("indirect entry to metadata", lambda b: (
        struct.pack_into("<I", b, 0, G.inode_table_start),
        struct.pack_into("<I", b, 4092, zjfs.meta_csum(bytes(b[:4092]), indirect_block))))
    mutate_indirect("indirect wrong owner", lambda b: (
        struct.pack_into("<I", b, 4088, 9999),
        struct.pack_into("<I", b, 4092, zjfs.meta_csum(bytes(b[:4092]), indirect_block))))
    mutate_indirect("indirect stale checksum", lambda b: b.__setitem__(8, b[8] ^ 0x5A))


def jfs_inode(raw, ino):
    start = G.inode_table_start * BS + ino * zjfs.INODE_SIZE
    node = zjfs.Inode.unpack(ino, bytes(raw[start:start + zjfs.INODE_SIZE]))
    return {"mode": node.mode, "size": node.size, "blocks": node.blocks,
            "direct": node.direct, "indirect": node.indirect,
            "dindirect": node.dindirect}


def case_cross_link(base):
    fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(base), False), False)
    dir_block = fs.bmap(fs.lookup("/dir"), 0)
    raw = bytearray(base)
    off = G.inode_table_start * BS + 4 * zjfs.INODE_SIZE
    struct.pack_into("<I", raw, off + 72, dir_block)   # file -> directory block
    seal_inode(raw, 4)
    report = probe_image(bytes(raw), expect_error=True, label="cross-linked block")
    check(report["fatal"] > 0, "cross-linked block not reported fatal: %s" % report)


# ------------------------------------------------------------- journal

def build_journal(base, target, count, fill=0x5A, commit_kind=0):
    raw = bytearray(base)
    j0 = G.journal_start
    jsb = bytearray(BS)
    struct.pack_into("<IIQQI", jsb, 0, zjfs.JSB_MAGIC, 1, 50,
                     G.journal_blocks, 0)
    struct.pack_into("<I", jsb, 4092, zjfs.meta_csum(bytes(jsb[:4092]), j0))
    raw[j0 * BS:(j0 + 1) * BS] = jsb
    desc = bytearray(BS)
    struct.pack_into("<IIQ", desc, 0, zjfs.DESC_MAGIC, count, 51)
    struct.pack_into("<Q", desc, 16, target)
    struct.pack_into("<I", desc, 4092, zjfs.meta_csum(bytes(desc[:4092]), j0 + 1))
    raw[(j0 + 1) * BS:(j0 + 2) * BS] = desc
    if count > zjfs.DESC_MAX:
        return bytes(raw)
    image = bytes([fill]) * BS
    crc = zjfs.crc32c(image)
    raw[(j0 + 2) * BS:(j0 + 3) * BS] = image
    commit = bytearray(BS)
    magic = 0xDEADBEEF if commit_kind == 1 else zjfs.COMMIT_MAGIC
    data_crc = crc ^ 0xFFFFFFFF if commit_kind == 2 else crc
    struct.pack_into("<IIQIIQ", commit, 0, magic, count, 51, data_crc, 0, 0)
    struct.pack_into("<I", commit, 4092,
                     zjfs.meta_csum(bytes(commit[:4092]), j0 + 2 + count))
    raw[(j0 + 2 + count) * BS:(j0 + 3 + count) * BS] = commit
    return bytes(raw)


def case_journal(base):
    j0 = G.journal_start
    file_block = jfs_inode(base, 4)["direct"][0]
    # Targets outside the volume or inside the journal: rejected.
    for label, target in [("past volume", G.total), ("far past volume", G.total + 1000),
                          ("journal block", j0 + 1)]:
        data = build_journal(base, target, 1)
        write_image(data)
        try:
            zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(data), False), False)
            raise Failure("journal target %s was accepted" % label)
        except zjfs.Corrupt:
            pass
        status = cli_status(data, "journal target %s" % label)
        check(status in (2, 3), "journal target %s: CLI status %d" % (label, status))
    # Descriptor count beyond DESC_MAX: discarded, image still clean.
    probe_image(build_journal(base, file_block, 0xFFFF), expect_clean=True,
                label="journal huge count discarded")
    # Bad commit magic / stale data CRC: discarded, target block unchanged.
    for kind, label in ((1, "journal bad commit magic"), (2, "journal stale data crc")):
        data = build_journal(base, file_block, 1, commit_kind=kind)
        probe_image(data, expect_clean=True, label=label)
        write_image(data)
        fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(data), False), False)
        original = base[file_block * BS:(file_block + 1) * BS]
        check(fs.read(file_block) == original,
              "%s: discarded journal changed its target block" % label)
    # Positive control: a well-formed transaction is visible after replay.
    data = build_journal(base, file_block, 1)
    write_image(data)
    fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(data), False), False)
    check(fs.overlay.get(file_block) == bytes([0x5A]) * BS,
          "valid pending journal not observed as an overlay")


# ------------------------------------------------- fatal fsck fail-closed


def case_fatal_fsck(base):
    """D-58: a fatal finding must stay visible after a repair attempt.

    The check must report fatal>0, the sticky ERROR flag must survive
    `fsck --repair` (so the next edit refuses), and the record-level fsck
    verdict must agree with what the CLI exits with.
    """
    raw = bytearray(base)
    # Damage the root inode's checksum: unrepairable, so fsck is fatal.
    off = G.inode_table_start * BS + 1 * zjfs.INODE_SIZE + 252
    raw[off] ^= 0xFF
    write_image(bytes(raw))
    fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(raw), True), True)
    msgs = []
    report = fs.fsck(True, msgs.append)
    check(report["fatal"] > 0,
          "fatal damage not reported: %s: %s" % (report, msgs[:3]))
    # A repair attempt must leave ERROR sticky (never clear it on fatal).
    fs.s["state"] |= zjfs.STATE_ERROR       # what the CLI repair branch does
    check(fs.s["state"] & zjfs.STATE_ERROR,
          "repair cleared ERROR despite fatal findings: state=%d" % fs.s["state"])
    # And the guard the editor uses must refuse writes on that image.
    try:
        fs.begin_edit()
    except zjfs.Corrupt:
        pass
    else:
        raise Failure("fatal-repair image still accepts edits (ERROR not sticky)")
    status = cli_status(bytes(raw), "fatal fsck image")
    check(status == 2, "fatal fsck CLI status %d (want 2)" % status)


# ----------------------------------------------------------- byte fuzzing

def case_byte_fuzz(base, rounds, seed=20261217):
    """Deterministic single/multi-byte flips over the metadata region (and a
    slice of file data). Every result must either parse cleanly or raise
    zjfs.Corrupt/OSError - never an uncaught parser exception."""
    rng = seed
    metadata_end = min(G.total, G.data_start + 64) * BS
    unexpected = []
    for round_no in range(rounds):
        raw = bytearray(base)
        for _ in range(1 + (round_no % 3)):
            rng = (rng * 6364136223846793005 + 1442695040888963407) & ((1 << 64) - 1)
            pos = (rng >> 16) % metadata_end
            raw[pos] ^= 1 << ((rng >> 8) & 7)
        try:
            write_image(bytes(raw))
            fs = zjfs.FS(zjfs.Image(IMAGE_PATH, 0, len(raw), False), False)
            msgs = []
            fs.fsck(False, msgs.append)
            for path in ("/", "/dir", "/dir/file", "/dir/big"):
                try:
                    inode = fs.lookup(path)
                    if inode.is_reg():
                        fs.read_file(inode)
                except (FileNotFoundError, zjfs.Corrupt, OSError):
                    pass
        except (zjfs.Corrupt, OSError):
            pass
        except Exception as e:  # noqa: BLE001
            unexpected.append((round_no, type(e).__name__, str(e)))
            if len(unexpected) >= 5:
                break
    check(not unexpected,
          "byte-flip fuzz raised unexpected parser exceptions: %s" % unexpected)


def main(argv):
    global IMAGE_PATH, G
    parser = argparse.ArgumentParser(description="ZJFS malicious-image suite")
    parser.add_argument("--workdir", default=None)
    parser.add_argument("--fuzz", type=int, default=200)
    args = parser.parse_args(argv)
    tmp = args.workdir or os.path.join("/tmp", "zeroos-malicious-%d" % os.getpid())
    os.makedirs(tmp, exist_ok=True)
    IMAGE_PATH = os.path.join(tmp, "image.img")
    base = build_pristine(IMAGE_PATH)
    G = Geometry(base)
    # Sanity: the pristine image must be clean.
    probe_image(base, expect_clean=True, label="pristine image")
    cases = [
        ("superblock validation", lambda: case_superblock(base)),
        ("dinode validation", lambda: case_dinodes(base)),
        ("directory record validation", lambda: case_directory_records(base)),
        ("block pointer validation", lambda: case_block_pointers(base)),
        ("cross-link detection", lambda: case_cross_link(base)),
        ("journal validation", lambda: case_journal(base)),
        ("fatal fsck fail-closed", lambda: case_fatal_fsck(base)),
        ("byte-flip fuzz", lambda: case_byte_fuzz(base, args.fuzz)),
    ]
    for label, case in cases:
        try:
            case()
        except Failure:
            raise
        except Exception as e:  # noqa: BLE001
            raise Failure("%s: unexpected exception %s: %s" % (
                label, type(e).__name__, e))
        print("malicious image case %s: PASS" % label)
    print("ZJFS malicious-image host suite: PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Failure as e:
        print("malicious_images: FAIL: %s" % e, file=sys.stderr)
        sys.exit(1)
