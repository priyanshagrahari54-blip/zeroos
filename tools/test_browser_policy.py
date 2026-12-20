#!/usr/bin/env python3
"""Guard for Section T browser / untrusted-content policy evidence.

Fails if the Section T invariants drift out of the browser policy core, the
tests, the Ring-3 session exercise, the boot milestone, the docs or the ledger.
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


bp = (ROOT / "userspace/desktop/src/browser_policy.c").read_text()
bp_h = (ROOT / "userspace/desktop/include/zeroos/desktop/browser_policy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_browser_policy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/BROWSER_UNTRUSTED_CONTENT.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- origin identity / same-origin isolation ---
parse = body(bp, "int zd_bp_origin_parse(")
check("zd_url_parse(url, &parsed)" in parse and
      "parsed.scheme == ZD_URL_SCHEME_ABOUT" in parse and
      "out->port = 443" in parse,
      "origin parse uses shared URL parser, opaque about: and default ports")
same = body(bp, "int zd_bp_origin_same(")
check("a->opaque || b->opaque" in same and "a->scheme != b->scheme" in same and
      "a->port != b->port" in same,
      "same-origin requires non-opaque scheme+host+port match")
child = body(bp, "int zd_bp_origin_child(")
check("parsed.scheme == ZD_URL_SCHEME_ABOUT" in child and
      "if (opener->opaque)" in child,
      "about:blank child inherits opener; opaque opener yields opaque child")

# --- storage quotas ---
charge = body(bp, "int zd_bp_storage_charge(")
check("storage->total_budget" in charge and "quota_rejections" in charge,
      "storage charge enforces origin quota and global budget")
accessible = body(bp, "int zd_bp_storage_accessible(")
check("zd_bp_origin_same(owner, requester)" in accessible,
      "storage access is same-origin only")

# --- permission persistence ---
new_session = body(bp, "int zd_bp_permissions_new_session(")
check("ZD_BP_PERM_SESSION" in new_session and "ZD_BP_PERM_PERSISTENT" in new_session and
      "revoked_at_session_end" in new_session,
      "new session revokes SESSION grants and keeps PERSISTENT grants")
set_perm = body(bp, "int zd_bp_permission_set(")
check("ZD_BP_PERM_DENIED" in set_perm and "ZD_BP_PERM_PERSISTENT" in set_perm,
      "permission set stores denial/session/persistent grants")

# --- download quarantine / executable handling ---
is_exec = body(bp, "int zd_bp_filename_is_executable(")
check("ZD_BP_DL_QUARANTINED" in body(bp, "int zd_bp_download_begin("),
      "downloads enter quarantine on begin")
release = body(bp, "int zd_bp_download_release(")
check("ZD_BP_DL_CLEAN" in release and "ZD_BP_DL_BLOCKED" in release and
      "user_confirmed" in release,
      "release requires clean scan and confirmed executable handling")
may_open = body(bp, "int zd_bp_download_may_open(")
check("executable" in may_open and "ZD_BP_DL_RELEASED" in may_open,
      "executable/dangerous downloads never auto-open")
check("exec" in bp_h.lower() and "ZD_BP_DL_QUARANTINE_BYTES" in bp_h,
      "executable and quarantine policy are part of the public contract")
check("dangerous" in is_exec and "safe" in is_exec,
      "executable detection uses a dangerous/safe extension list")

# --- popup / background limits ---
popup = body(bp, "int zd_bp_popup_request(")
check("user_gesture" in popup and "denied_no_gesture" in popup and
      "denied_budget" in popup,
      "popup request gates on gesture and per-origin budget")
bg = body(bp, "int zd_bp_background_register(")
check("max_per_origin" in bg and "max_total" in bg,
      "background tabs capped per origin and globally")
interval = body(bp, "uint32_t zd_bp_timer_interval(")
check("ZD_BP_BG_TIMER_INTERVAL" in interval,
      "background timers are throttled")

# --- renderer memory limits ---
rcharge = body(bp, "int zd_bp_renderer_charge(")
check("oom_killed" in rcharge and "oom_events" in rcharge and
      "total_limit" in rcharge and "per_limit_rejections" in rcharge,
      "renderer charge enforces per-renderer and total memory limits with OOM")

# --- crash-loop handling ---
crash = body(bp, "int zd_bp_crash_report(")
check("crash_loop" in crash and "backoff_ticks" in crash and
      "auto_reloads_suppressed" in crash,
      "crash report enters loop with backoff after limit crashes")
ureload = body(bp, "int zd_bp_crash_user_reload(")
check("backoff_until" in ureload and "crash_loop = 0" in ureload,
      "user reload waits for backoff then clears the loop")

# --- update rollback ---
activate = body(bp, "int zd_bp_update_activate(")
check("failed" in activate and "rejected_versions" in activate,
      "activation refuses a previously failed version")
health = body(bp, "int zd_bp_update_health(")
check("rollback_events" in health and "failed" in health,
      "unhealthy build rolls back and is recorded as failed")

# --- malformed content validators ---
sanitize = body(bp, "int zd_bp_sanitize_html(")
check("script" in sanitize.lower() and "javascript" in sanitize.lower(),
      "HTML sanitizer drops script blocks and javascript: values")
scan_css = body(bp, "int zd_bp_scan_css(")
check("expression(" in scan_css and "javascript:" in scan_css,
      "CSS scanner rejects expression() and javascript:")
scan_js = body(bp, "int zd_bp_scan_js(")
check("BP_EINVAL" in scan_js,
      "JS scanner fails closed on unterminated tokens")
scan_media = body(bp, "int zd_bp_scan_media(")
check("RIFF" in scan_media and "le32(data + pos)" in scan_media and
      "size < 8" in scan_media,
      "media scanner validates RIFF and ISO-BMFF box lengths")
check("zd_bp_scan_font_glyph" in bp and "0x20" in bp,
      "font glyph validator bounds the printable glyph range")

# --- renderer sandbox / escape assumptions ---
mask = body(bp, "uint32_t zd_bp_renderer_sandbox_mask(")
check("1u << ZD_SB_DISPLAY" in mask,
      "renderer sandbox mask grants display only")
check('zd_sandbox_define(sb, "renderer"' in bp and
      'zd_sandbox_check(sb, "renderer"' in bp,
      "renderer sandbox profile is provisioned and checked through sandbox core")

# --- tests ---
cases = ["test_bp_origin", "test_bp_storage", "test_bp_permissions",
         "test_bp_downloads", "test_bp_popups_background",
         "test_bp_renderer_memory", "test_bp_crash_loop",
         "test_bp_update_rollback", "test_bp_malformed_html",
         "test_bp_malformed_css_js_media_font", "test_bp_pdf_and_fuzz",
         "test_bp_renderer_sandbox"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_browser_policy_suite" in test and
      "zd_test_browser_policy_suite" in test_main,
      "browser policy suite is wired into the desktop test runner")
check("zd_pdf_open" in test and "for (" in body(test, "static void test_bp_pdf_and_fuzz"),
      "PDF corpus and deterministic fuzz loop are exercised")

# --- Ring-3 exercise, milestone, build wiring ---
check("ZEROOS: browser untrusted content policy passed." in session,
      "Ring-3 session exercises the Section T policy")
check("ZEROOS: browser untrusted content policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/browser_policy.c" in makefile and
      "browser-policy-test:" in makefile and
      "browser-policy-test" in makefile.split(".PHONY:")[1].split("\n")[0],
      "makefile builds the core and exposes browser-policy-test")
check("python3 tools/test_browser_policy.py" in workflow,
      "CI runs the Section T guard")

# --- docs and ledger ---
for path in ["userspace/desktop/include/zeroos/desktop/browser_policy.h",
             "userspace/desktop/src/browser_policy.c",
             "userspace/desktop/tests/test_browser_policy.c",
             "userspace/session/session.c",
             "tools/test_browser_policy.py"]:
    check(path in doc, "doc references " + path)
for heading in ["## 1. Origin identity", "## 2. Same-origin isolation",
                "## 3. Storage quotas", "## 4. Permission persistence",
                "## 5. Download quarantine",
                "## 6. Executable-download handling",
                "## 7. Popup and background limits",
                "## 8. Renderer process memory limits",
                "## 9. Crash-loop handling", "## 10. Browser update rollback",
                "## 11. Malformed content validators",
                "## 12. Renderer escape assumptions"]:
    check(heading in doc, "doc section present: " + heading)
section_t = gap.split("## T. BROWSER / UNTRUSTED CONTENT")[1].split("## U.")[0]
check(section_t.count("- [x]") == 12 and "- [ ]" not in section_t,
      "all 12 Section T ledger bullets are ticked")

if failures:
    print("browser-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("browser-policy-test: PASS")
