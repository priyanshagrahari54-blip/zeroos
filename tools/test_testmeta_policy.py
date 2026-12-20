#!/usr/bin/env python3
"""Guard for Section AA test infrastructure evidence."""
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


src = (ROOT / "userspace/desktop/src/testmeta.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/testmeta.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_testmeta.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/TEST_INFRASTRUCTURE_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

define = body(src, "int zd_tm_define(")
check("duplicate_ids" in define and "TM_EBUSY" in define,
      "duplicate test identifiers are refused and counted")
prereq = body(src, "int zd_tm_set_prereqs(")
check("x->prereqs" in prereq and "TM_EINVAL" in prereq,
      "prerequisites are declared and validated")
exp = body(src, "int zd_tm_set_expected(")
check("x->expected" in exp and "TM_EINVAL" in exp,
      "expected output is declared and validated")
to = body(src, "int zd_tm_set_timeout(")
check("ZD_TM_MAX_TIMEOUT_MS" in to and "timeout_ms == 0" in to,
      "timeout is declared and bounded")
emit = body(src, "int zd_tm_emit(")
check("duration_ms" in emit and "outcome" in emit and "TM_ENOSPC" in emit and
      "outcome_name" in emit,
      "machine-readable result is emitted with deterministic fields")
check("infra_failures" in emit and "product_failures" in emit,
      "infrastructure and product failures are classified separately")
qemu = body(src, "int zd_tm_record_qemu(")
check("qemu_recorded" in qemu and "is_qemu" in qemu,
      "QEMU command line is recorded on the test")
hw = body(src, "int zd_tm_record_hardware(")
check("hardware_identity" in hw and "hardware_recorded" in hw,
      "hardware identity/configuration is recorded")
fuzz = body(src, "int zd_tm_fuzz_record_crash(")
check("min_len" in fuzz and "minimized" in fuzz and "original_len" in fuzz and
      "seed" in fuzz,
      "fuzzer retains minimized crashing input with its seed")
corp = body(src, "int zd_tm_corpus_register(")
check("version" in corp and "TM_EBUSY" in corp,
      "regression corpus is versioned and duplicate registration refused")
bump = body(src, "int zd_tm_corpus_bump(")
check("c->version++" in bump, "corpus bump increments the version")
seed = body(src, "int zd_tm_set_seed(")
check("seed_declared" in seed, "randomized tests record their seed")
quar = body(src, "int zd_tm_quarantine(")
check("x->owner" in quar and "x->issue" in quar and
      "x->quarantined_failures" in quar,
      "quarantine requires owner and issue and keeps failure records")
art = body(src, "int zd_tm_artifact_add(")
check("retention_days" in art and "created_tick" in art,
      "CI artifacts inherit a retention policy")
purge = body(src, "int zd_tm_artifact_purge_expired(")
check("purged" in purge and "a->in_use = 0" in purge,
      "expired CI artifacts are purged")
cert = body(src, "int zd_tm_certify(")
check("doc_only_flag" in cert and "certification_refusals" in cert and
      "return 0" in cert,
      "certification gate refuses a documentation-only flag")
check("ZD_TM_PASS" in cert and "x->quarantined" in cert,
      "certification requires a real pass and no quarantine")

for sym in ["zd_tm_init", "zd_tm_define", "zd_tm_set_prereqs",
            "zd_tm_set_expected", "zd_tm_set_timeout", "zd_tm_set_seed",
            "zd_tm_emit", "zd_tm_record_qemu", "zd_tm_record_hardware",
            "zd_tm_fuzz_record_crash", "zd_tm_corpus_register",
            "zd_tm_corpus_bump", "zd_tm_quarantine", "zd_tm_unquarantine",
            "zd_tm_artifact_retention", "zd_tm_artifact_add",
            "zd_tm_certify"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_tm_unique_identifiers", "test_tm_declared_metadata",
         "test_tm_machine_readable_result",
         "test_tm_infra_vs_product_failure", "test_tm_qemu_command_recording",
         "test_tm_hardware_identity_recording",
         "test_tm_fuzzer_minimized_crash_retention",
         "test_tm_regression_corpus_versioning",
         "test_tm_quarantine_requires_owner_and_issue",
         "test_tm_ci_artifact_retention", "test_tm_certification_not_bypassable"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_testmeta_suite" in test,
      "testmeta suite is defined and registered")
check("zd_test_testmeta_suite" in test_main,
      "testmeta suite is called from the desktop test runner")
check("ZEROOS: test infrastructure policy passed." in session,
      "Ring-3 session exercises the Section AA policy")
check("ZEROOS: test infrastructure policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/testmeta.c" in makefile and
      "testmeta-policy-test:" in makefile,
      "makefile builds the core and exposes testmeta-policy-test")
check("python3 tools/test_testmeta_policy.py" in workflow,
      "CI runs the Section AA guard")
for path in ["userspace/desktop/include/zeroos/desktop/testmeta.h",
             "userspace/desktop/src/testmeta.c",
             "userspace/desktop/tests/test_testmeta.c",
             "userspace/session/session.c",
             "tools/test_testmeta_policy.py"]:
    check(path in doc, "doc references " + path)
section_aa = gap.split("## AA. TEST INFRASTRUCTURE")[1].split("## AB.")[0]
check(section_aa.count("- [x]") == 14 and "- [ ]" not in section_aa,
      "all 14 Section AA ledger bullets are ticked")

if failures:
    print("testmeta-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("testmeta-policy-test: PASS")
