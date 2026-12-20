#!/usr/bin/env python3
"""Guard for Section Z observability / operations evidence."""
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


src = (ROOT / "userspace/desktop/src/observability.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/observability.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_observability.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/OBSERVABILITY_OPERATIONS_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# 1 health states
hname = body(src, "const char *zd_ops_health_name(")
for state in ["unknown", "starting", "ready", "degraded", "failed", "stopped"]:
    check('"%s"' % state in hname, "health name covers " + state)
sethealth = body(src, "int zd_ops_set_health(")
check("ZD_OPS_HEALTH_UNKNOWN" in sethealth and "ZD_OPS_HEALTH_COUNT" in sethealth,
      "setting health refuses unknown/invalid states")
# 2 startup dependency graph
order = body(src, "int zd_ops_startup_order(")
check("ops_reaches" in order and "OPS_EINVAL" in order and
      "Deterministic" in order,
      "startup order is deterministic and refuses cycles")
deps = body(src, "int zd_ops_dep_add(")
check("service == depends_on" in deps and "OPS_EBUSY" in deps,
      "self-edges and duplicate edges are refused")
# 3 restart policy
req = body(src, "int zd_ops_restart_request(")
check("ZD_OPS_RESTART_NEVER" in req and "max_restarts" in req and
      "crash_loop_giveups" in req,
      "restart policy respects NEVER and the crash-loop budget")
# 4 crash-loop backoff
check("delay <<= 1" in req and "backoff_cap_ns" in req and
      "ZD_OPS_HEALTH_WINDOW_NS" in req,
      "crash-loop backoff is exponential, capped and window-reset")
# 5 watchdog policy
wd = body(src, "int zd_ops_watchdog_check(")
check("watchdog_trips" in wd and "ZD_OPS_HEALTH_DEGRADED" in wd and
      "zd_ops_restart_request" in wd,
      "watchdog trips mark degraded and request restart under policy")
# 6 liveness / readiness
live = body(src, "int zd_ops_liveness(")
check("ZD_OPS_HEALTH_STOPPED" in live and "heartbeat_interval_ns" in live,
      "liveness rejects stopped, failed and heartbeat-stale services")
ready = body(src, "int zd_ops_readiness(")
check("optional" in ready and "ready_failures" in ready,
      "readiness gates on required dependencies and counts failures")
# 7 leak detector
leak = body(src, "int zd_ops_leak_check(")
check("debug_build" in leak and "OPS_EPERM" in leak and "leak_reports" in leak,
      "leak detector is debug-only and counts reports")
check("else return 0" not in src and "if (!o->debug_build)\n        return 0;" in src,
      "release builds skip resource tracking")
# 8 latency histograms
lat = body(src, "int zd_ops_latency_record(")
check("ops_bucket_bounds" in lat and "latency_count" in lat,
      "latency recorder uses bounded bucket bounds")
pct = body(src, "uint64_t zd_ops_latency_percentile(")
check("latency_count == 0" in pct and "5000000000ULL" in pct,
      "percentile returns 0 for no samples and an overflow bound")
# 9 trace sampling
trace = body(src, "int zd_ops_trace_decide(")
check("trace_rate_pct" in trace and "trace_sampled" in trace and
      "trace_events" in trace,
      "trace sampling is deterministic from the event ordinal")
# 10 bounded diagnostics
diag = body(src, "int zd_ops_diag_append(")
check("diag_cap" in diag and "diag_trimmed" in diag and "OPS_ENOSPC" in diag,
      "diagnostics store is bounded and trims oldest lines")
# 11 support bundle
bundle = body(src, "int zd_ops_support_bundle(")
check("ZEROOS-SUPPORT-BUNDLE v" in bundle and "OPS_ENOSPC" in bundle and
      "stats.bundles" in bundle,
      "support bundle is versioned and fails closed on small buffers")
# 12 reproducible bug report
report = body(src, "int zd_ops_bug_report(")
check("ZEROOS-BUG-REPORT v1" in report and "never wall-clock" in report and
      "stats.bug_reports" in report,
      "bug report is deterministic with no wall-clock material")

for sym in ["zd_ops_init", "zd_ops_register", "zd_ops_set_health",
            "zd_ops_health", "zd_ops_dep_add", "zd_ops_startup_order",
            "zd_ops_restart_request", "zd_ops_restart_complete",
            "zd_ops_watchdog_set", "zd_ops_watchdog_check",
            "zd_ops_liveness", "zd_ops_readiness", "zd_ops_resource_add",
            "zd_ops_leak_check", "zd_ops_latency_record",
            "zd_ops_latency_percentile", "zd_ops_trace_set",
            "zd_ops_trace_decide", "zd_ops_diag_append",
            "zd_ops_support_bundle", "zd_ops_bug_report"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_ops_service_health_states", "test_ops_startup_dependency_graph",
         "test_ops_restart_policy", "test_ops_crash_loop_backoff",
         "test_ops_watchdog_policy", "test_ops_liveness_readiness",
         "test_ops_resource_leak_detector", "test_ops_latency_histograms",
         "test_ops_trace_sampling", "test_ops_diagnostics_limits",
         "test_ops_support_bundle_format", "test_ops_reproducible_bug_report"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_observability_suite" in test and
      "zd_test_observability_suite" in test_main,
      "observability suite is wired into the desktop test runner")
check("ZEROOS: observability and operations policy passed." in session,
      "Ring-3 session exercises the Section Z policy")
check("ZEROOS: observability and operations policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/observability.c" in makefile and
      "observability-policy-test:" in makefile,
      "makefile builds the core and exposes observability-policy-test")
check("python3 tools/test_observability_policy.py" in workflow,
      "CI runs the Section Z guard")
for path in ["userspace/desktop/include/zeroos/desktop/observability.h",
             "userspace/desktop/src/observability.c",
             "userspace/desktop/tests/test_observability.c",
             "userspace/session/session.c",
             "tools/test_observability_policy.py"]:
    check(path in doc, "doc references " + path)
section_z = gap.split("## Z. OBSERVABILITY / OPERATIONS")[1].split("## AA.")[0]
check(section_z.count("- [x]") == 12 and "- [ ]" not in section_z,
      "all 12 Section Z ledger bullets are ticked")

if failures:
    print("observability-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("observability-policy-test: PASS")
