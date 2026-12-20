#!/usr/bin/env python3
"""Guard for Section R desktop reliability policy evidence.

Fails if the Section R policy invariants drift out of the reliability core,
the resource budget cache, the notification storm guard, the indexing guard,
the file manager media/inaccessible handling, the session exercise, the tests,
the docs or the ledger.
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


rel = (ROOT / "userspace/desktop/src/reliability.c").read_text()
rel_h = (ROOT / "userspace/desktop/include/zeroos/desktop/reliability.h").read_text()
bud = (ROOT / "userspace/desktop/src/budgets.c").read_text()
bud_h = (ROOT / "userspace/desktop/include/zeroos/desktop/budgets.h").read_text()
notify = (ROOT / "userspace/desktop/src/notify.c").read_text()
notify_h = (ROOT / "userspace/desktop/include/zeroos/desktop/notify.h").read_text()
search = (ROOT / "userspace/desktop/src/search.c").read_text()
search_h = (ROOT / "userspace/desktop/include/zeroos/desktop/search.h").read_text()
filemgr = (ROOT / "userspace/desktop/src/filemgr.c").read_text()
filemgr_h = (ROOT / "userspace/desktop/include/zeroos/desktop/filemgr.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
rel_test = (ROOT / "userspace/desktop/tests/test_reliability.c").read_text()
bud_test = (ROOT / "userspace/desktop/tests/test_budgets.c").read_text()
notify_test = (ROOT / "userspace/desktop/tests/test_notify.c").read_text()
search_test = (ROOT / "userspace/desktop/tests/test_search.c").read_text()
fm_test = (ROOT / "userspace/desktop/tests/test_filemgr.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/DESKTOP_RELIABILITY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- service restart policy ---
req = body(rel, "zd_restart_request")
check("ZD_RESTART_SHELL" in req and "ZD_RESTART_WM" in req and
      "ZD_RESTART_COMPOSITOR" in req and "ZD_RESTART_INPUT" in req,
      "restart core covers shell, WM, compositor and input services")
check("state->restarts >= state->budget" in req and "gave_up = 1" in req and
      "degraded = 1" in req,
      "restart budget exhaustion gives up and marks the session degraded")
check("ZD_RESTART_BASE_BACKOFF_NS << shift" in req and
      "ZD_RESTART_MAX_BACKOFF_NS" in req,
      "restart backoff is exponential and capped")
check("stats.shell_restarts" in req and "stats.wm_restarts" in req and
      "stats.compositor_restarts" in req and "stats.input_restarts" in req,
      "per-service restart counters are recorded")
check("zd_restart_unsaved_state" in rel_h,
      "unsaved-state policy is in the public contract")
unsaved = body(rel, "zd_restart_unsaved_state")
check("if (app_supports_checkpoint && app_opted_in)" in unsaved and
      "stats.unsaved_preserved" in unsaved and
      "stats.unsaved_discarded" in unsaved,
      "unsaved state is preserved only when explicitly supported and opted in")
check("zd_restart_note_reattach" in rel_h and "stats.reattaches" in rel,
      "client re-attachment after WM/compositor restart is counted")
check("zd_restart_ready_at" in rel_h and "zd_restart_degraded" in rel_h,
      "backoff deadline and degraded banner are queryable")

# --- bounded resource budgets (thumbnail / icon / glyph) ---
check("ZD_BUDGET_THUMBNAIL" in bud_h and "ZD_BUDGET_ICON" in bud_h and
      "ZD_BUDGET_GLYPH" in bud_h,
      "thumbnail, icon and glyph caches are distinct budgeted kinds")
commit = body(bud, "zd_budget_commit")
check("used_bytes + bytes >" in commit and "stamp < budgets->entries[victim].stamp" in commit,
      "cache evicts LRU entries when the byte budget would be exceeded")
check("ZD_BUDGET_MAX_ENTRIES" in bud_h and "entries[victim].in_use = 0" in commit,
      "bounded entry count is enforced as well as bytes")
check("return -28" in commit and "refusals" in commit,
      "an oversized resource is refused instead of evicting the whole cache")
reserve = body(bud, "zd_budget_reserve_generation")
check("generated_this_tick >= budgets->budget_per_tick" in reserve and
      "return -11" in reserve,
      "per-tick generation budget limits runaway generation (-EAGAIN)")
check("zd_budget_lookup" in bud_h and "zd_budget_invalidate" in bud_h and
      "zd_budget_clear_kind" in bud_h,
      "cache lookup/invalidate/clear are part of the public contract")
check("zd_budget_set_limits" in bud_h and "budget_bytes" in bud_h,
      "byte budgets are configurable per kind")

# --- notification storm ---
check("storm_threshold" in notify_h and "zd_notify_set_policy" in notify_h,
      "notification storm policy is configurable and public")
storm = body(notify, "zd_notify_post")
check("app_storm_active" in storm and "storms_suppressed" in storm and
      "ZD_NOTIFY_CRITICAL" in storm,
      "storm backoff suppresses non-critical floods without suppressing critical alerts")
check("note_rate_limited" in notify and "backoff_events" in notify,
      "storm threshold engages a recorded exponential backoff")

# --- runaway search indexing ---
check("index_slice_ceiling" in search_h and "index_event_limit" in search_h and
      "zd_search_index_set_guard" in search_h and
      "zd_search_index_advance_tick" in search_h,
      "search indexing guard is in the public contract")
step = body(search, "zd_search_index_step")
check("index_slice_ceiling" in step and "budget_documents = search->index_slice_ceiling" in step,
      "index step is clamped to the per-step slice ceiling")
check("zd_search_index_upsert" in search and "index_event_allowed" in search and
      "-ZD_EAGAIN" in search,
      "index mutations beyond the per-tick event limit are refused")
check("index_events_rejected" in search_h,
      "refused index mutations are counted")

# --- file manager inaccessible / removable media ---
check("ZD_ENODEV" in filemgr_h and "zd_fm_media_removed" in filemgr_h and
      "zd_fm_media_returned" in filemgr_h and "zd_fm_media_missing" in filemgr_h,
      "removable-media APIs are in the public contract")
load = body(filemgr, "f_load")
check("media_available" in load and "-ZD_ENODEV" in load and "hist_state = 4" in load,
      "listing fails closed with -ZD_ENODEV while the medium is missing")
check("inaccessible" in load and "recovered_after_error" in load,
      "inaccessible paths and recovery are counted")
removed = body(filemgr, "zd_fm_media_removed")
check("fm->count = 0" in removed and "f_clear_sel(fm)" in removed,
      "media removal clears stale entries and selection")
op = body(filemgr, "zd_fm_remove")
check("media_available" in op and "-ZD_ENODEV" in op,
      "file operations fail closed on a missing medium")

# --- Ring-3 boot exercise + tests + docs + ledger ---
check("ZEROOS: session desktop reliability policy passed." in session and
      "ZEROOS: session desktop reliability policy passed." in milestones,
      "Ring-3 boot exercise prints the Section R milestone")
check("zd_test_reliability_suite" in test_main and
      "zd_test_budgets_suite" in test_main,
      "host test suites are wired into test_main")
check("test_notification_storm_backoff" in notify_test and
      "test_index_runaway_guard" in search_test and
      "zd_fm_media_removed" in fm_test,
      "host suites cover storm, indexing guard, and media/inaccessible handling")
check("reliability.c" in makefile and "budgets.c" in makefile and
      "session_desktop_reliability.o" in makefile and
      "session_desktop_budgets.o" in makefile,
      "reliability and budget cores are in the session desktop sources")
check("test_desktop_reliability_policy.py" in workflow,
      "CI workflow runs tools/test_desktop_reliability_policy.py")
check("test_desktop_reliability_policy.py" in makefile,
      "Makefile exposes the desktop reliability policy test")
for heading in ("## 1. Shell restart", "## 2. Window manager",
                "## 3. Compositor restart", "## 4. Preserve unsaved",
                "## 6. Prevent notification storms",
                "## 7. Prevent runaway search indexing",
                "## 8. Prevent runaway thumbnail generation",
                "## 9. Bound thumbnail cache", "## 10. Bound icon cache",
                "## 11. Bound font/glyph cache",
                "## 12. Handle inaccessible files",
                "## 13. Handle removable-media disappearance",
                "## 15. Limitations"):
    check(heading in doc, "DESKTOP_RELIABILITY.md has section: " + heading)

bullets = [
    "Shell restart without reboot.",
    "Window manager restart/recovery.",
    "Compositor restart/recovery where architecture permits.",
    "Preserve unsaved user state only when explicitly supported.",
    "Prevent notification storms.",
    "Prevent runaway search indexing.",
    "Prevent runaway thumbnail generation.",
    "Bound thumbnail cache.",
    "Bound icon cache.",
    "Bound font/glyph cache.",
    "Handle inaccessible files gracefully.",
    "Handle removable-media disappearance gracefully.",
]
section_r = gap.split("## R. DESKTOP RELIABILITY")[1].split("## S.")[0]
for bullet in bullets:
    check("- [x] " + bullet in section_r,
          "ledger bullet closed with evidence: " + bullet[:48])
check("DESKTOP_RELIABILITY.md" in section_r,
      "section R ledger references DESKTOP_RELIABILITY.md")

if failures:
    print("FAILED %d check(s)" % len(failures))
    raise SystemExit(1)
print("PASS: Section R desktop reliability policy evidence")
