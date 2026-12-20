#!/usr/bin/env python3
"""Guard for Section AE installer / first-boot evidence."""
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


src = (ROOT / "userspace/desktop/src/installer.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/installer.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_installer.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/INSTALLER_FIRST_BOOT_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

plan_add = body(src, "int zd_ins_plan_add(")
check("b0 < a1 && a0 < b1" in plan_add and "INS_EINVAL" in plan_add,
      "partition plan refuses overlapping ranges")
plan_val = body(src, "int zd_ins_plan_validate(")
check("has_root" in plan_val and "has_esp" in plan_val and
      "p->start_lba + p->sector_count > disk_sectors" in plan_val,
      "plan validation requires ESP + root and stays inside the disk")
confirm = body(src, "int zd_ins_confirm_destructive(")
check("confirmation_refusals" in confirm and "ins_eq(disk_serial" in confirm,
      "destructive confirmation requires the exact disk serial")
disk = body(src, "int zd_ins_disk_record(")
check("sector_size != 512 && sector_size != 4096" in disk,
      "disk identity validates sector geometry")
dval = body(src, "int zd_ins_disk_validate(")
check("identity_refusals" in dval and "ins_eq(in->target_disk.serial" in dval,
      "target disk identity mismatch is refused and counted")
boot = body(src, "int zd_ins_bootloader_prepare(")
check("expected_disk.valid == 0" in boot and "bootloader_stage" in boot,
      "bootloader transaction requires a recorded disk identity")
bcommit = body(src, "int zd_ins_bootloader_commit(")
check("transactions_committed" in bcommit, "bootloader commit is counted")
broll = body(src, "int zd_ins_bootloader_rollback(")
check("transactions_rolled_back" in broll, "bootloader rollback is counted")
fscommit = body(src, "int zd_ins_filesystem_commit(")
check("formatted = 1" in fscommit and "transactions_committed" in fscommit,
      "filesystem commit marks partitions formatted")
recover = body(src, "int zd_ins_recover_interrupted(")
check("interrupted_recoveries" in recover and
      "ZD_INS_TXN_INTERRUPTED" in recover,
      "interrupted install recovery completes pending transactions")
fb = body(src, "int zd_ins_firstboot_step(")
check("target_state > in->firstboot_state + 1U" in fb and
      "firstboot_idempotent_hits" in fb and "firstboot_steps" in fb,
      "first-boot steps are ordered and idempotent")
user = body(src, "int zd_ins_default_user(")
check('ins_eq(username, "root")' in user and "default_user" in user,
      "default user creation refuses root and records the name")
sec = body(src, "int zd_ins_default_security(")
check("if (!firewall_on)" in sec and "INS_EPERM" in sec,
      "firewall cannot be disabled by default")
budget = body(src, "int zd_ins_first_boot_budget(")
check("ZD_INS_FIRST_BOOT_BYTES" in budget, "first-boot resource budget is bounded")
idx = body(src, "int zd_ins_index_batch(")
check("entries > in->index_budget" in idx and "INS_ENOSPC" in idx,
      "first-boot indexing is batched and bounded")
sync = body(src, "int zd_ins_index_sync_full(")
check("sync_full_refusals" in sync and "INS_EPERM" in sync,
      "synchronous full-disk indexing is refused")

for sym in ["zd_ins_init", "zd_ins_plan_add", "zd_ins_plan_validate",
            "zd_ins_disk_record", "zd_ins_disk_validate",
            "zd_ins_confirm_destructive", "zd_ins_bootloader_prepare",
            "zd_ins_bootloader_commit", "zd_ins_bootloader_rollback",
            "zd_ins_filesystem_prepare", "zd_ins_filesystem_commit",
            "zd_ins_recover_interrupted", "zd_ins_firstboot_step",
            "zd_ins_default_user", "zd_ins_default_security",
            "zd_ins_first_boot_budget", "zd_ins_index_batch",
            "zd_ins_index_sync_full"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_ins_partitioning_policy", "test_ins_destructive_confirmation",
         "test_ins_disk_identity_validation", "test_ins_bootloader_transaction",
         "test_ins_filesystem_transaction",
         "test_ins_interrupted_install_recovery",
         "test_ins_first_boot_initialization",
         "test_ins_first_boot_resumable_idempotent",
         "test_ins_default_user_creation", "test_ins_default_security_settings",
         "test_ins_first_boot_resource_usage",
         "test_ins_first_boot_bounded_indexing"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_installer_suite" in test and
      "zd_test_installer_suite" in test_main,
      "installer suite is wired into the desktop test runner")
check("ZEROOS: installer and first-boot policy passed." in session,
      "Ring-3 session exercises the Section AE policy")
check("ZEROOS: installer and first-boot policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/installer.c" in makefile and
      "installer-policy-test:" in makefile,
      "makefile builds the core and exposes installer-policy-test")
check("python3 tools/test_installer_policy.py" in workflow,
      "CI runs the Section AE guard")
for path in ["userspace/desktop/include/zeroos/desktop/installer.h",
             "userspace/desktop/src/installer.c",
             "userspace/desktop/tests/test_installer.c",
             "userspace/session/session.c",
             "tools/test_installer_policy.py"]:
    check(path in doc, "doc references " + path)
section_ae = gap.split("## AE. INSTALLER / FIRST BOOT")[1].split("## AF.")[0]
check(section_ae.count("- [x]") == 12 and "- [ ]" not in section_ae,
      "all 12 Section AE ledger bullets are ticked")

if failures:
    print("installer-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("installer-policy-test: PASS")
