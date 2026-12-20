#!/usr/bin/env python3
"""Guard for Section Y backup / data portability evidence."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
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


src = (ROOT / "userspace/desktop/src/portability.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/portability.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_portability.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/DATA_PORTABILITY_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# 1 format
create = body(src, "int zd_port_backup_create(")
check("ZD_PORT_FORMAT_MAGIC" in create and "ZD_PORT_FORMAT_VERSION" in create
      and "prt_manifest_crc" in create,
      "backup record is versioned, self-describing and manifest-checked")
check("#define ZD_PORT_FORMAT_VERSION 1U" in hdr,
      "format version constant declared")
# 2 config export
exp = body(src, "int zd_port_config_export(")
check("# ZEROOS config export v" in exp and "config_exports" in exp and
      "PRT_ENOSPC" in exp,
      "config export is versioned, counted and fails on truncation")
imp = body(src, "int zd_port_config_import(")
check('prt_eq(key, "path")' in imp,
      "config import skips the export path marker")
# 3 restore semantics
rest = body(src, "int zd_port_restore(")
check("zd_port_is_real_backup" in rest and "zd_port_backup_verify" in rest and
      "ps->stats.restores++" in rest,
      "restore requires a verified independent backup and counts results")
# 4 integrity verification
ver = body(src, "int zd_port_backup_verify(")
check("prt_manifest_crc(ps)" in ver and "integrity_failures" in ver and
      "integrity_checks" in ver,
      "integrity verification recomputes the manifest and counts failures")
# 5 incremental
inc = body(src, "int zd_port_backup_incremental(")
check("parent_id" in inc and "base_entry_count" in inc and
      "independent_copy" in inc and "incremental_created" in inc,
      "incremental backup binds its parent and counts creation")
# 6 encryption / key handling
rot = body(src, "int zd_port_key_rotate(")
check("fingerprint" in rot and "PRT_EBUSY" in rot and
      "retired key retains no fingerprint material" in rot,
      "key rotation retires the old key and refuses duplicates")
check("if (b.encrypted && zd_port_key_count(ps) == 0)" in rest,
      "encrypted backup restore requires a registered key")
# 7/8 restore paths
cor = body(src, "int zd_port_restore_after_corruption(")
check("corruption_repairs" in cor and "e->deleted = 1" in cor and
      "prt_apply_entries" in cor,
      "corruption restore repairs flagged records from the backup")
# 9 snapshot is never a backup
check("kind == ZD_PORT_BACKUP_INDEPENDENT && !independent" in create and
      "snapshot_refusals" in create,
      "a copy cannot be labelled a backup without independent storage")
real = body(src, "int zd_port_is_real_backup(")
check("ZD_PORT_BACKUP_INDEPENDENT" in real and "independent_copy" in real,
      "only an independently stored copy is reported as a real backup")
check("enum zd_port_backup_kind" in hdr and "ZD_PORT_BACKUP_SNAPSHOT" in hdr,
      "snapshot and independent backup kinds are distinct")

for sym in ["zd_port_init", "zd_port_put", "zd_port_get", "zd_port_remove",
            "zd_port_config_export", "zd_port_config_import",
            "zd_port_backup_create", "zd_port_backup_incremental",
            "zd_port_backup_verify", "zd_port_backup_status",
            "zd_port_is_real_backup", "zd_port_restore",
            "zd_port_restore_after_corruption", "zd_port_key_register",
            "zd_port_key_rotate", "zd_port_key_count"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_port_backup_format", "test_port_config_export",
         "test_port_restore_clean", "test_port_restore_after_corruption",
         "test_port_incremental", "test_port_integrity_verification",
         "test_port_encryption_key_handling", "test_port_snapshot_not_backup",
         "test_port_restore_preserves_deletes"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_portability_suite" in test and
      "zd_test_portability_suite" in test_main,
      "portability suite is wired into the desktop test runner")
check("ZEROOS: data portability and backup policy passed." in session,
      "Ring-3 session exercises the Section Y policy")
check("ZEROOS: data portability and backup policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/portability.c" in makefile and
      "portability-policy-test:" in makefile,
      "makefile builds the core and exposes portability-policy-test")
check("python3 tools/test_portability_policy.py" in workflow,
      "CI runs the Section Y guard")
for path in ["userspace/desktop/include/zeroos/desktop/portability.h",
             "userspace/desktop/src/portability.c",
             "userspace/desktop/tests/test_portability.c",
             "userspace/session/session.c",
             "tools/test_portability_policy.py"]:
    check(path in doc, "doc references " + path)
section_y = gap.split("## Y. BACKUP / DATA PORTABILITY")[1].split("## Z.")[0]
check(section_y.count("- [x]") == 9 and "- [ ]" not in section_y,
      "all 9 Section Y ledger bullets are ticked")

if failures:
    print("portability-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("portability-policy-test: PASS")
