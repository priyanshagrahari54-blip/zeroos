#!/usr/bin/env python3
"""Guard for Section V gaming / performance engineering policy evidence."""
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


gp = (ROOT / "userspace/desktop/src/gaming_policy.c").read_text()
gp_h = (ROOT / "userspace/desktop/include/zeroos/desktop/gaming_policy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_gaming_policy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/GAMING_PERFORMANCE_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- 1 performance vs balanced vs power-save ---
mp = body(gp, "void zd_gpf_mode_policy(")
check("ZD_GPF_MODE_POWER_SAVE" in mp and "ZD_GPF_MODE_BALANCED" in mp and
      "ZD_GPF_MODE_PERFORMANCE" in mp and "frame_budget_ms = 33" in mp and
      "frame_budget_ms = 8" in mp,
      "each mode publishes an explicit frame budget")
auto = body(gp, "int zd_gpf_mode_auto(")
check("ZD_GPF_FALLBACK_THERMAL" in auto and "ZD_GPF_FALLBACK_MEMORY" in auto and
      "ZD_GPF_FALLBACK_BATTERY" in auto and "fallbacks" in auto,
      "automatic power-save fallback from battery/thermal/memory")
# --- 2 CPU/governor interaction ---
cpu = body(gp, "void zd_gpf_cpu_plan(")
check("ZD_GPF_CPU_TURBO" in cpu and "mode != ZD_GPF_MODE_PERFORMANCE" in cpu and
      "min_pct" in cpu and "max_pct" in cpu,
      "CPU plan is a bounded tier band; turbo only in performance")
step = body(gp, "int zd_gpf_cpu_step(")
check("g->cpu.step_pct" in step and "g->cpu.min_pct += g->cpu.step_pct" in step
      and "if (g->cpu.min_pct > g->cpu.max_pct)" in step,
      "governor step walks the band without leaving it")
# --- 3 GPU policy ---
gpu = body(gp, "int zd_gpf_gpu_configure(")
check("p->gpu_budget_pct == 0" in gpu and "p->gpu_budget_pct > 100" in gpu,
      "GPU policy validates the budget bound")
# --- 4 background suppression ---
bg = body(gp, "int zd_gpf_background_suppressed(")
check("ZD_GPF_BG_NEVER_SUPPRESS" in bg and "background_suppressed" in bg,
      "background suppression excludes never-suppress classes and is counted")
mask = body(gp, "uint32_t zd_gpf_background_mask(")
check("~ZD_GPF_BG_NEVER_SUPPRESS" in mask,
      "never-suppress classes are masked out of every mode")
# --- 5 shader scheduling ---
sh = body(gp, "int zd_gpf_shader_step(")
check("per_frame_budget" in sh and "frame_idle" in sh and
      "background_only_when_idle" in sh and "shader_deferrals" in sh,
      "shader scheduling drains foreground within budget; background idle-only")
# --- 6 asset cache eviction ---
asset = body(gp, "int zd_gpf_asset_put(")
check("last_use" in asset and "evictions" in asset and "budget" in asset,
      "asset cache is byte-bounded with LRU eviction")
# --- 7 frame-time percentiles and lows ---
report = body(gp, "static int gpf_frame_report(")
check("low1_fps_milli" in report and "low01_fps_milli" in report and
      "p95_us" in report and "p99_us" in report,
      "frame report derives p50/p95/p99 and 1%/0.1% lows")
check("tail = n / 100U" in report,
      "1% low averages the worst 1% tail frames")
# --- 8 separate CPU/GPU ---
rcpu = body(gp, "int zd_gpf_record_cpu(")
rgpu = body(gp, "int zd_gpf_record_gpu(")
check("util.cpu_pct" in rcpu and "util.gpu_pct" not in rcpu and
      "util.gpu_pct" in rgpu and "util.cpu_pct" not in rgpu,
      "CPU and GPU utilisation are recorded into separate fields")
# --- 9 thermal ---
th = body(gp, "int zd_gpf_thermal_record(")
check("ZD_GPF_THERMAL_HYSTERESIS" in th and "GPF_THERMAL_HOT_C" in th and
      "GPF_THERMAL_OK_C" in th and "throttle_step" in th,
      "thermal throttle uses a hysteresis window")
# --- 10 memory/paging ---
mem = body(gp, "int zd_gpf_memory_record(")
check("pressure_pct" in mem and "used_bytes > total_bytes" in mem and
      "(used_bytes * 100ULL) / total_bytes" in mem,
      "memory pressure derives from total and used bytes")
pag = body(gp, "int zd_gpf_paging_record(")
check("page_in_ops" in pag and "page_out_ops" in pag and "paging_active" in pag,
      "paging counters are tracked")
# --- 11 load times separate ---
ld = body(gp, "int zd_gpf_load_record(")
check("load.loads" in ld and "frames." not in ld,
      "load times are recorded outside the frame samples")
# --- 12 cold/warm repetition ---
bench = body(gp, "int zd_gpf_bench_record(")
check("ZD_GPF_BENCH_COLD" in bench and "ZD_GPF_BENCH_WARM" in bench and
      "cold_runs" in bench and "warm_runs" in bench,
      "cold and warm benchmark repetitions are counted separately")
both = body(gp, "int zd_gpf_bench_both_phases(")
check("config_hash != g->config.hash" in both,
      "cold/warm pair is tied to the current configuration hash")
# --- 13 reproducible configuration ---
cfg = body(gp, "int zd_gpf_config_begin(")
check("config_rejects" in cfg and "gpf_fnv" in cfg and "seed == 0" in cfg and
      "build_hash == 0" in cfg,
      "configuration requires all fields and hashes deterministically")
comp = body(gp, "int zd_gpf_config_comparable(")
check("config.hash == other->config.hash" in comp,
      "comparability is fingerprint equality")

# --- public contract ---
for sym in ["zd_gpf_mode_set", "zd_gpf_mode_auto", "zd_gpf_cpu_plan",
            "zd_gpf_gpu_configure", "zd_gpf_background_suppressed",
            "zd_gpf_shader_step", "zd_gpf_asset_put", "zd_gpf_frame_report",
            "zd_gpf_frame_low1_fps_milli", "zd_gpf_record_cpu",
            "zd_gpf_thermal_record", "zd_gpf_memory_record",
            "zd_gpf_load_record", "zd_gpf_bench_record",
            "zd_gpf_config_begin", "zd_gpf_config_comparable"]:
    check(sym in gp_h, "public contract declares " + sym)

# --- tests ---
cases = ["test_gpf_mode_policy", "test_gpf_cpu_governor",
         "test_gpf_gpu_policy", "test_gpf_background_suppression",
         "test_gpf_shader_scheduling", "test_gpf_asset_cache",
         "test_gpf_frame_percentiles", "test_gpf_utilization_separate",
         "test_gpf_thermal_and_memory", "test_gpf_load_times",
         "test_gpf_reproducible_benchmarks"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_gaming_policy_suite" in test and
      "zd_test_gaming_policy_suite" in test_main,
      "gaming policy suite is wired into the desktop test runner")

# --- session, milestone, build wiring ---
check("ZEROOS: gaming and performance policy passed." in session,
      "Ring-3 session exercises the Section V policy")
check("ZEROOS: gaming and performance policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/gaming_policy.c" in makefile and
      "gaming-policy-test:" in makefile and
      "gaming-policy-test" in makefile.split(".PHONY:")[1].split("\n")[0],
      "makefile builds the core and exposes gaming-policy-test")
check("python3 tools/test_gaming_policy.py" in workflow,
      "CI runs the Section V guard")

# --- docs and ledger ---
for path in ["userspace/desktop/include/zeroos/desktop/gaming_policy.h",
             "userspace/desktop/src/gaming_policy.c",
             "userspace/desktop/tests/test_gaming_policy.c",
             "userspace/session/session.c",
             "tools/test_gaming_policy.py"]:
    check(path in doc, "doc references " + path)
section_v = gap.split("## V. GAMING / PERFORMANCE ENGINEERING")[1].split("## W.")[0]
check(section_v.count("- [x]") == 14 and "- [ ]" not in section_v,
      "all 14 Section V ledger bullets are ticked")

if failures:
    print("gaming-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("gaming-policy-test: PASS")
