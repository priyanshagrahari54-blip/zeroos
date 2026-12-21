#!/usr/bin/env python3
"""Guard Section L filesystem-security hardening: hostile image handling,
mount policy and path/directory-record validation.

Locks the kernel-side invariants (superblock geometry checks, dinode type and
directory-size validation, directory record validation, journal target range
checks, VFS mount-flag policy, create/chmod type masking), the boot selftest
that exercises hostile images, and the CI wiring that runs both the kernel
selftest (boot milestone) and the host suite.
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def function_body(source, signature):
    start = source.find(signature)
    if start < 0:
        raise AssertionError("function not found: %s" % signature)
    opening = source.find("{", start)
    if opening < 0:
        raise AssertionError("function body not found: %s" % signature)
    depth = 0
    i = opening
    while i < len(source):
        ch = source[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: %s" % signature)


def main():
    zjfs = (ROOT / "kernel/storage/zjfs.c").read_text()
    vfs = (ROOT / "kernel/storage/vfs.c").read_text()
    storage = (ROOT / "kernel/storage/storage.c").read_text()
    storage_h = (ROOT / "kernel/storage/storage.h").read_text()
    malicious = (ROOT / "kernel/storage/test_fs_malicious.c").read_text()
    host = (ROOT / "tools/storage/malicious_images.py").read_text()
    milestones = (ROOT / "tools/boot_milestones.txt").read_text()
    workflow = (ROOT / ".github/workflows/build.yml").read_text()
    makefile = (ROOT / "Makefile").read_text()

    # --- superblock / geometry validation ---------------------------------
    super_valid = function_body(zjfs, "static int zj_super_valid(")
    for required in (
        "ZJ_MAGIC", "ZJ_VERSION", "ZJ_BLOCK_SIZE", "ZJ_INODE_SIZE",
        "features_incompat", "total_blocks", "device_blocks", "inode_count",
        "ZJ_INODES_PER_BLOCK", "journal_start", "journal_blocks",
        "inode_bitmap_start", "inode_bitmap_blocks", "block_bitmap_start",
        "block_bitmap_blocks", "inode_table_start", "inode_table_blocks",
        "data_start", "root_ino", "ZJ_ROOT_INO", "free_blocks",
        "free_inodes", "orphan_head",
    ):
        if required not in super_valid:
            raise AssertionError("superblock validation no longer checks %s" % required)
    read_super = function_body(zjfs, "static int zj_read_super(")
    if "total_blocks==fs->device_blocks" not in read_super:
        raise AssertionError("backup superblock is no longer tied to device geometry")

    # --- dinode validation: type, size, and directory invariants ----------
    dinode = function_body(zjfs, "static int zj_valid_dinode(")
    for required in (
        "VFS_S_ISREG(d->mode)", "VFS_S_ISDIR(d->mode)", "d->tindirect",
        "d->size>ZJ_MAX_FILE_BLOCKS*ZJ_BLOCK_SIZE",
        "d->blocks>fs->sb.total_blocks",
        "d->size%ZJ_BLOCK_SIZE", "d->size/ZJ_BLOCK_SIZE>d->blocks",
    ):
        if required not in dinode:
            raise AssertionError("dinode validation lost check: %s" % required)

    # --- directory record validation --------------------------------------
    rec = function_body(zjfs, "static uint32_t zj_rec_valid(")
    for required in (
        "ZJ_DIRENT_HEADER", "ZJ_BLOCK_SIZE", "offset+rec_len", "(rec_len&7U)",
        "name_len", "ino>=fs->sb.inode_count", "return rec_len",
    ):
        if required not in rec:
            raise AssertionError("directory record validation lost check: %s" % required)

    # --- journal target range validation ----------------------------------
    replay = function_body(zjfs, "static int zj_replay(")
    for required in (
        "ZJ_JSB_MAGIC", "ZJ_DESC_MAGIC", "ZJ_DESC_MAX", "ZJ_COMMIT_MAGIC",
        "data_crc", "t>=fs->sb.total_blocks", "t>=j0 && t<j0+jn",
        "-SE_UCLEAN",
    ):
        if required not in replay:
            raise AssertionError("journal validation lost check: %s" % required)

    # --- VFS mount policy: closed flag set, validated device ---------------
    mount = function_body(vfs, "int vfs_mount(struct block_device *device,")
    for required in (
        "block_root(device)->ops", "flags&~VFS_SB_RDONLY", "-SE_INVAL",
        "path[0]!='/'", "-SE_NAMETOOLONG", "name[i]=='/'",
    ):
        if required not in mount:
            raise AssertionError("vfs_mount lost policy check: %s" % required)

    # --- special-file policy: create/chmod never produce a device node -----
    mkdir = function_body(vfs, "int vfs_mkdir(const struct vfs_cred *cred, const char *path,")
    if "&0777" not in mkdir:
        raise AssertionError("vfs_mkdir no longer masks the mode to 0777")
    chmod = function_body(vfs, "int vfs_chmod(const struct vfs_cred *cred, const char *path,")
    if "(mode&07777U)" not in chmod or "(inode->mode&VFS_S_IFMT)" not in chmod:
        raise AssertionError("vfs_chmod no longer masks the mode to 07777")
    link = function_body(vfs, "int vfs_link(const struct vfs_cred *cred, const char *old_path,")
    if "VFS_S_ISDIR" not in link:
        raise AssertionError("vfs_link no longer refuses directory hard links")

    # --- boot selftest wiring ---------------------------------------------
    if "int storage_selftest_malicious(void);" not in storage_h:
        raise AssertionError("storage.h lost storage_selftest_malicious")
    if "storage_selftest_malicious()" not in storage or \
            "storage malicious filesystem image self-test passed." not in storage:
        raise AssertionError("storage boot sequence no longer runs the malicious selftest")
    for required in (
        "ZEROOS: storage malicious-image metadata self-test passed.",
        "mg_policy_cases", "mg_superblock_cases", "mg_dinode_cases",
        "mg_pointer_cases", "mg_cross_link_case", "mg_directory_cases",
        "mg_journal_cases", "mg_path_cases", "mg_fatal_fsck_case",
    ):
        if required not in malicious:
            raise AssertionError("malicious selftest lost case: %s" % required)
    marker = "ZEROOS: storage malicious-image metadata self-test passed."
    if marker not in milestones:
        raise AssertionError("malicious-image selftest is not a required boot milestone")

    # --- host suite + CI wiring -------------------------------------------
    for required in ("case_superblock", "case_dinodes", "case_directory_records",
                     "case_block_pointers", "case_cross_link", "case_journal",
                     "case_fatal_fsck", "case_byte_fuzz"):
        if required not in host:
            raise AssertionError("host malicious-image suite lost case: %s" % required)
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools/storage/malicious_images.py"),
         "--fuzz", "25"],
        cwd=ROOT, capture_output=True, text=True, timeout=300)
    if result.returncode != 0:
        raise AssertionError("host malicious-image suite failed:\n%s\n%s"
                             % (result.stdout, result.stderr))
    if workflow.count("python3 tools/test_zjfs_malicious_images.py") != 1:
        raise AssertionError("CI must run tools/test_zjfs_malicious_images.py exactly once")
    if "tools/test_zjfs_malicious_images.py" not in makefile:
        raise AssertionError("Makefile check target does not run test_zjfs_malicious_images.py")

    print("ZJFS malicious-image / filesystem security regression: PASS")


if __name__ == "__main__":
    try:
        main()
    except AssertionError as e:
        print("test_zjfs_malicious_images: FAIL: %s" % e, file=sys.stderr)
        sys.exit(1)
