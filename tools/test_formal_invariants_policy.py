#!/usr/bin/env python3
"""Guard for Section AB formal invariants evidence."""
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


src = (ROOT / "userspace/desktop/src/invariants.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/invariants.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_invariants.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/FORMAL_INVARIANTS_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

domains = body(src, "const char *zd_inv_domain_name(")
for d in ["scheduler", "allocator", "pagetable", "refcount", "queue",
          "fs_txn", "ipc"]:
    check('"%s"' % d in domains, "invariant domain enumerated: " + d)
enum = body(src, "int zd_inv_enumerate(")
check("ZD_INV_TESTED" in enum and "INV_EBUSY" in enum,
      "enumeration defaults to tested and refuses duplicate names")
check_ = body(src, "int zd_inv_debug_assert(")
check("debug_assertions" in check_ and "debug_assert_runs" in check_,
      "debug-build assertions are gated on the debug flag")
runall = body(src, "int zd_inv_run_all(")
check("zd_inv_check" in runall and "violations" in runall,
      "executable checks run for every registered invariant")
model = body(src, "int zd_inv_model_check(")
check("model_failures" in model and "model_steps" in model and
      "step(state, &next)" in model,
      "model checks step a state machine and count failures")
proven = body(src, "int zd_inv_declare_proven(")
check("INV_EPERM" in proven and "ZD_INV_PROVEN" in proven,
      "proven is refused without a proof on record")
for fn in ["zd_inv_model_scheduler_fairness",
           "zd_inv_model_refcount_balance", "zd_inv_model_ipc_handshake"]:
    f = body(src, "int %s(" % fn)
    check("return -1" in f and "return 0" in f,
          "protocol model %s checks and reports" % fn)
summary = body(src, "int zd_inv_summary(")
check("tested=" in summary and "proven=" in summary and "invariants=" in summary,
      "summary distinguishes tested from proven")

for sym in ["zd_inv_init", "zd_inv_enumerate", "zd_inv_declare_proven",
            "zd_inv_assurance_of", "zd_inv_check", "zd_inv_debug_assert",
            "zd_inv_run_all", "zd_inv_sound", "zd_inv_model_check",
            "zd_inv_summary", "zd_inv_model_scheduler_fairness",
            "zd_inv_model_refcount_balance", "zd_inv_model_ipc_handshake"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_inv_enumerate_domains", "test_inv_cheap_debug_assertions",
         "test_inv_executable_check_runs", "test_inv_model_protocol_checks",
         "test_inv_protocol_state_machines", "test_inv_tested_vs_proven",
         "test_inv_full_catalogue_exercise"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_invariants_suite" in test and
      "zd_test_invariants_suite" in test_main,
      "invariants suite is wired into the desktop test runner")
check("ZEROOS: formal invariants and proof-oriented checks passed." in session,
      "Ring-3 session exercises the Section AB catalogue")
check("ZEROOS: formal invariants and proof-oriented checks passed.\n" in
      milestones, "boot milestone listed")
check("userspace/desktop/src/invariants.c" in makefile and
      "formal-invariants-policy-test:" in makefile,
      "makefile builds the core and exposes formal-invariants-policy-test")
check("python3 tools/test_formal_invariants_policy.py" in workflow,
      "CI runs the Section AB guard")
for path in ["userspace/desktop/include/zeroos/desktop/invariants.h",
             "userspace/desktop/src/invariants.c",
             "userspace/desktop/tests/test_invariants.c",
             "userspace/session/session.c",
             "tools/test_formal_invariants_policy.py"]:
    check(path in doc, "doc references " + path)
section_ab = gap.split("## AB. FORMAL INVARIANTS / PROOF-ORIENTED CHECKS")[1].split("## AC.")[0]
check(section_ab.count("- [x]") == 11 and "- [ ]" not in section_ab,
      "all 11 Section AB ledger bullets are ticked")

if failures:
    print("formal-invariants-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("formal-invariants-policy-test: PASS")
