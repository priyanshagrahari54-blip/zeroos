#!/usr/bin/env python3
"""Guard for Section S package / application sandbox policy evidence.

Fails if the Section S policy invariants drift out of the package policy core,
the package manager, the sandbox core, the session exercise, the tests, the
docs or the ledger.
"""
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


pp = (ROOT / "userspace/desktop/src/pkg_policy.c").read_text()
pp_h = (ROOT / "userspace/desktop/include/zeroos/desktop/pkg_policy.h").read_text()
pkg = (ROOT / "userspace/desktop/src/package.c").read_text()
pkg_h = (ROOT / "userspace/desktop/include/zeroos/desktop/package.h").read_text()
sb = (ROOT / "userspace/desktop/src/sandbox.c").read_text()
sb_h = (ROOT / "userspace/desktop/include/zeroos/desktop/sandbox.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_pkg_policy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/PACKAGE_SANDBOX_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- package identity ---
ident = body(pp, "zd_pp_identity_valid")
check("pp_name_ok(identity->name)" in ident and
      "pp_name_ok(identity->publisher)" in ident and
      "identity->version_code == 0" in ident and "acc == 0" in ident,
      "identity requires name, publisher, version, code and non-zero digest")
same = body(pp, "zd_pp_identity_same_app")
check("pp_eq(a->name, b->name) && pp_eq(a->publisher, b->publisher)" in same,
      "same-app identity ignores version but pins publisher")
equal = body(pp, "zd_pp_identity_equal")
check("a->version.major != b->version.major" in equal and
      "a->digest[i] ^ b->digest[i]" in equal,
      "full identity equality compares version and digest")
check("struct zd_pp_identity" in pp_h and "publisher" in pp_h and
      "digest[ZD_PKG_HASH_LEN]" in pp_h,
      "identity is part of the public contract")

# --- version comparison ---
parse = body(pp, "zd_pp_version_parse")
check("if (c != '.' || part >= 3)" in parse and "if (part != 3)" in parse and
      "if (digits >= 6)" in parse,
      "semver parser enforces MAJOR.MINOR.PATCH and bounds components")
compare = body(pp, "zd_pp_version_compare")
check("a->major != b->major" in compare and "a->minor != b->minor" in compare and
      "a->patch != b->patch" in compare,
      "version compare is numeric tuple ordering")

# --- dependency constraints + optional ---
check("ZD_PP_CONSTRAINT_ANY" in pp_h and "ZD_PP_CONSTRAINT_EQ" in pp_h and
      "ZD_PP_CONSTRAINT_GE" in pp_h and "ZD_PP_CONSTRAINT_LE" in pp_h,
      "constraint operators are in the public contract")
sat = body(pp, "zd_pp_constraint_satisfied")
check("ZD_PP_CONSTRAINT_EQ" in sat and "ZD_PP_CONSTRAINT_GE" in sat and
      "ZD_PP_CONSTRAINT_LE" in sat and "default:" in sat,
      "constraint evaluation covers all operators and fails closed")
check("ZD_PP_DEP_OPTIONAL" in pp_h and "optional_absent" in pp_h and
      "optional_mismatched" in pp_h,
      "optional dependency semantics are explicit in the contract")
verify = body(pp, "zd_pp_verify_dependencies")
check("if (optional) {" in verify and "++local.optional_absent" in verify and
      "++local.optional_mismatched" in verify and
      "if (local.required_missing || local.constraint_failures)" in verify,
      "required deps fail, optional deps are reported only")

# --- conflicts / replacements ---
check("ZD_PP_RELATION_CONFLICT" in pp_h and
      "ZD_PP_RELATION_REPLACES" in pp_h,
      "conflict and replacement relation kinds are public")
rel = body(pp, "zd_pp_check_relations")
check("find_view(installed, installed_count, rel->name)" in rel and
      "if (local.conflicts_found)" in rel and "return PP_EBUSY" in rel,
      "installed conflicts block with -EBUSY")
check("replace_names[local.replacements]" in rel,
      "replacements are listed")

# --- data dir + exec/resource separation ---
check("/home/user/.local/share/" in pp and "/opt/zeroos/" in pp,
      "data and install roots are distinct fixed prefixes")
classify = body(pp, "zd_pp_classify_path")
check("path[i] == '.' && path[i + 1] == '.'" in classify and
      "return ZD_PP_PATH_FORBIDDEN" in classify,
      "classification rejects traversal and forbidden paths")
check('pp_prefix(rest + r + 1, "bin/")' in classify and
      "ZD_PP_PATH_EXEC" in classify and "ZD_PP_PATH_RESOURCE" in classify,
      "executables are separated from resources in the install tree")
writable = body(pp, "zd_pp_path_writable")
check("== ZD_PP_PATH_DATA" in writable,
      "only the app data directory is writable")

# --- permissions ---
check("ZD_PP_PERM_CAMERA" in pp_h and "ZD_PP_PERM_CLIPBOARD" in pp_h and
      "ZD_PP_PERM_COUNT 12U" in pp_h,
      "application permission set is defined")
grant = body(pp, "zd_pp_permission_grant")
check("requested_permissions & bit" in grant and "PP_EPERM" in grant and
      "permissions_denied" in grant,
      "unrequested permission can never be granted (default deny)")
check("granted_permissions = 0" in body(pp, "add_app_record"),
      "install requests permissions but grants none")

# --- uninstall + orphans ---
uninstall = body(pp, "zd_pp_uninstall")
check("pp->apps[idx].granted_permissions = 0" in uninstall and
      "pp->cache[i].owner" in uninstall and
      "if (remove_data)" in uninstall and "orphan_insert" in uninstall,
      "uninstall clears permissions, purges cache and handles data explicitly")
sweep = body(pp, "zd_pp_orphan_sweep")
check("now_ns - pp->orphans[i].since_ns >= ZD_PP_ORPHAN_GRACE_NS" in sweep and
      "++swept" in sweep,
      "orphan data is swept only after the grace period")
check("orphans_reattached" in pp and
      "pp_eq(pp->orphans[g].name, app->name)" in body(pp, "add_app_record"),
      "reinstall re-attaches orphan data")

# --- cache GC ---
gc = body(pp, "zd_pp_cache_gc")
check("now_ns - pp->cache[i].added_ns > pp->cache_max_age_ns" in gc and
      "while (pp->cache_bytes > pp->cache_budget)" in gc and
      "cache_expired" in gc,
      "cache GC expires old entries and LRU-evicts to the byte budget")
put = body(pp, "zd_pp_cache_put")
check("bytes > pp->cache_budget" in put and "cache_refusals" in put and
      "cache_evictions" in put,
      "oversized cache entries are refused and LRU eviction is counted")
check("ZD_PP_DEFAULT_CACHE_BUDGET" in pp_h and
      "ZD_PP_CACHE_SLOTS" in pp_h,
      "cache budget and slot count are bounded constants")

# --- script privilege ---
auth = body(pp, "zd_pp_script_authorize")
check("declared_mask & ZD_PP_SCRIPT_ALLOWED_MASK" in auth and
      "requested_mask & ~allowed" in auth and "script_denied" in auth,
      "script requests outside the allow-list or declaration deny the script")
check("ZD_PP_SCRIPT_ALLOWED_MASK" in pp_h and
      "ZD_PP_SCRIPT_ROOT" in pp_h and "ZD_PP_SCRIPT_KERNEL_MODULE" in pp_h and
      "ZD_PP_SCRIPT_SETUID" in pp_h and "ZD_PP_SCRIPT_ELEVATE" in pp_h,
      "unintended privilege classes are named in the contract")
tick = body(pp, "zd_pp_script_tick")
check("if (!pp->tx.active)" in tick and "ZD_PP_MAX_SCRIPT_TICKS" in tick and
      "PP_EBUSY" in tick,
      "scripts cannot run outside a transaction and are tick-limited")

# --- install limits ---
limits = body(pp, "zd_pp_check_install_limits")
check("declared_bytes > ZD_PP_MAX_INSTALL_BYTES" in limits and
      "declared_files > ZD_PP_MAX_INSTALL_FILES" in limits and
      "limits_rejected" in limits,
      "install-time byte and file limits are enforced")
account = body(pp, "zd_pp_install_account")
check("ZD_PP_MAX_INSTALL_BYTES - pp->tx.accounted_bytes" in account and
      "pp->tx.active = 0" in account and "PP_ENOSPC" in account,
      "exceeding the install budget aborts the transaction")
begin = body(pp, "zd_pp_install_begin")
check("if (pp->tx.active)" in begin and "app_index(pp, identity->name) >= 0" in begin,
      "only one install transaction and no duplicate install")
check("zd_pp_install_finish" in pp_h and "zd_pp_install_abort" in pp_h and
      "zd_pp_install_active" in pp_h,
      "install transaction API is complete")

# --- existing package manager / sandbox integration ---
check("zd_pkg_install_signed" in pkg_h and "zd_pkg_upgrade_signed" in pkg_h and
      "zd_pkg_stage" in pkg_h,
      "the package manager keeps its verified transactional API")
check("zd_sandbox_check" in sb_h and "ZD_SB_ALL" in sb_h and
      "return sb_perm()" in sb,
      "the sandbox core still fails closed on unknown profile/class")

# --- Ring-3 exercise + tests + docs + ledger ---
check("ZEROOS: session package and sandbox policy passed." in session and
      "ZEROOS: session package and sandbox policy passed." in milestones,
      "Ring-3 boot exercise prints the Section S milestone")
check("zd_test_pkg_policy_suite" in test_main,
      "host test suite is wired into test_main")
for name in ("test_package_identity", "test_version_parsing_and_comparison",
             "test_dependency_constraints_and_optional",
             "test_conflicts_and_replacements",
             "test_paths_and_executable_separation",
             "test_permissions_and_uninstall", "test_orphan_grace_and_sweep",
             "test_cache_gc_bounds", "test_script_privilege_denial",
             "test_install_limits_and_transaction"):
    check(name in test, "host test exists: " + name)
check("pkg_policy.c" in makefile and "session_desktop_pkg_policy.o" in makefile,
      "pkg_policy core is in the session desktop sources")
check("test_package_sandbox_policy.py" in workflow,
      "CI workflow runs tools/test_package_sandbox_policy.py")
check("test_package_sandbox_policy.py" in makefile,
      "Makefile exposes the package sandbox policy test")
for heading in ("## 1. Package identity", "## 2. Version comparison",
                "## 3. Dependency constraints", "## 4. Optional dependencies",
                "## 5. Conflicts and replacements",
                "## 6. Per-app writable data directory",
                "## 7. Executable/resource separation",
                "## 8. Application permissions", "## 9. Uninstall cleanup",
                "## 10. Orphaned data policy",
                "## 11. Package cache garbage collection",
                "## 12. Package scripts cannot gain unintended privilege",
                "## 13. Install-time resource limits", "## 15. Limitations"):
    check(heading in doc, "PACKAGE_SANDBOX_POLICY.md has section: " + heading)

bullets = [
    "Define package identity.",
    "Define version comparison.",
    "Define dependency constraints.",
    "Define optional dependencies.",
    "Define conflicts/replacements.",
    "Define per-app writable data directory.",
    "Define executable/resource separation.",
    "Define application permissions.",
    "Define uninstall cleanup.",
    "Define orphaned data policy.",
    "Define package cache garbage collection.",
    "Prevent package scripts from gaining unintended privilege.",
    "Define install-time resource limits.",
]
section_s = gap.split("## S. PACKAGE / APPLICATION SANDBOX")[1].split("## T.")[0]
for bullet in bullets:
    check("- [x] " + bullet in section_s,
          "ledger bullet closed with evidence: " + bullet[:48])
check("PACKAGE_SANDBOX_POLICY.md" in section_s,
      "section S ledger references PACKAGE_SANDBOX_POLICY.md")

if failures:
    print("FAILED %d check(s)" % len(failures))
    raise SystemExit(1)
print("PASS: Section S package / application sandbox policy evidence")
