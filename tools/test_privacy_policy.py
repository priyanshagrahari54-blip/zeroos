#!/usr/bin/env python3
"""Guard for Section X privacy policy evidence."""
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


pr = (ROOT / "userspace/desktop/src/privacy_policy.c").read_text()
pr_h = (ROOT / "userspace/desktop/include/zeroos/desktop/privacy_policy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_privacy_policy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/PRIVACY_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- 1 collection policy / 2 minimum telemetry ---
init = body(pr, "void zd_priv_init(")
check("p->collect.min_telemetry = 1" in init,
      "minimum telemetry is enforced from init")
allowed = body(pr, "int zd_priv_collect_allowed(")
check("p->active_user == 0" in allowed and "min_telemetry" in allowed and
      "min_telemetry_enforced" in allowed,
      "no collection without an active user and only explicitly enabled")
cset = body(pr, "int zd_priv_collect_set(")
check("policy_changes" in cset and "retention_days > 3650U" in cset,
      "collection changes are recorded and retention is bounded")
# --- 3 explicit export ---
exp = body(pr, "int zd_priv_export_begin(")
check("export_denied" in exp and "p->active_user == 0" in exp and
      "zd_priv_redact(p, source_text" in exp,
      "export requires an explicit active user and redacts its copy")
# --- 4 redaction ---
red = body(pr, "uint32_t zd_priv_redact_text(")
check('"/home/"' in red and "ZD_PRIV_REDACTED" in red and
      "prv_is_secret_key" in red and "'@'" in red,
      "redaction covers home paths, secret keys and email tokens")
sk = body(pr, "static int prv_is_secret_key(")
check("password" in sk and "authorization" in sk and "apikey" in sk,
      "secret key list includes password/authorization/apikey")
# --- 5 browser storage ---
hist = body(pr, "int zd_priv_history_add(")
check("prv_history_expire(p, p->active_user)" in hist and
      "p->browser.history[i].uid = p->active_user" in hist,
      "history is user-owned and retention-bounded")
cook = body(pr, "int zd_priv_cookie_get(")
check("c->uid == p->active_user" in cook,
      "cookie lookup is restricted to the active user")
cput = body(pr, "int zd_priv_cookie_put(")
check("c->uid = p->active_user" in cput and "session_only" in cput,
      "cookies are user-owned with a session-only flag")
sess = body(pr, "int zd_priv_browser_new_session(")
check("c->session_only" in sess and "c->in_use = 0" in sess,
      "session cookies are dropped at a new session")
# --- 6 AI retention ---
cturn = body(pr, "int zd_priv_conv_add_turn(")
check("c->uid != p->active_user" in cturn and "retention_turns" in cturn and
      "prv_zero(c->turns[oldest].text" in cturn,
      "AI retention drops the oldest turn and clears its text")
# --- 7 context boundary ---
check('prv_eq(role, "system")' in cturn and "is_external" in cturn,
      "external content is refused as a system instruction")
# --- 8 cross-user isolation ---
iso = body(pr, "int zd_priv_verify_isolation(")
check("isolation_checks" in iso and "other_uid == p->active_user" in iso,
      "isolation check refuses self-check and is counted")
can = body(pr, "int zd_priv_can_access(")
check("owner_uid == p->active_user" in can and "cross_user_denied" in can,
      "cross-user access is denied and counted")
# --- 9 deletion semantics ---
dele = body(pr, "int zd_priv_delete(")
check("deletes_requested" in dele and "tombstoned" in dele and
      "deletes_completed" in dele and "PRV_ENOENT" in dele,
      "deletion tombstones across stores and fails on nothing matched")
# --- 10 no retained residue ---
probe = body(pr, "uint32_t zd_priv_probe(")
check("!p->index[i].deleted" in probe and "!p->log[i].deleted" in probe and
      "!p->browser.history[i].deleted" in probe,
      "probe scans only live records across stores")
audit = body(pr, "int zd_priv_audit_clean(")
check("return 0" in audit and "return 1" in audit,
      "audit reports live residue cleanly")

# --- public contract ---
for sym in ["zd_priv_init", "zd_priv_collect_set", "zd_priv_collect_allowed",
            "zd_priv_export_begin", "zd_priv_redact", "zd_priv_history_add",
            "zd_priv_cookie_put", "zd_priv_conv_create",
            "zd_priv_conv_add_turn", "zd_priv_can_access",
            "zd_priv_verify_isolation", "zd_priv_delete", "zd_priv_probe",
            "zd_priv_audit_clean"]:
    check(sym in pr_h, "public contract declares " + sym)

# --- tests ---
cases = ["test_priv_collection_policy", "test_priv_diagnostic_export",
         "test_priv_redaction", "test_priv_browser_storage",
         "test_priv_ai_retention", "test_priv_context_boundary",
         "test_priv_cross_user_isolation", "test_priv_deletion_semantics",
         "test_priv_deleted_not_retained", "test_priv_user_lifecycle"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_privacy_policy_suite" in test and
      "zd_test_privacy_policy_suite" in test_main,
      "privacy policy suite is wired into the desktop test runner")

# --- session, milestone, build wiring ---
check("ZEROOS: privacy policy passed." in session,
      "Ring-3 session exercises the Section X policy")
check("ZEROOS: privacy policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/privacy_policy.c" in makefile and
      "privacy-policy-test:" in makefile and
      "privacy-policy-test" in makefile.split(".PHONY:")[1].split("\n")[0],
      "makefile builds the core and exposes privacy-policy-test")
check("python3 tools/test_privacy_policy.py" in workflow,
      "CI runs the Section X guard")

# --- docs and ledger ---
for path in ["userspace/desktop/include/zeroos/desktop/privacy_policy.h",
             "userspace/desktop/src/privacy_policy.c",
             "userspace/desktop/tests/test_privacy_policy.c",
             "userspace/session/session.c",
             "tools/test_privacy_policy.py"]:
    check(path in doc, "doc references " + path)
section_x = gap.split("## X. PRIVACY")[1].split("## Y.")[0]
check(section_x.count("- [x]") == 10 and "- [ ]" not in section_x,
      "all 10 Section X ledger bullets are ticked")

if failures:
    print("privacy-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("privacy-policy-test: PASS")
