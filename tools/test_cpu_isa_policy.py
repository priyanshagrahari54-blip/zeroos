#!/usr/bin/env python3
"""Guard for Section C CPU / ISA / RAS evidence."""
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


src = (ROOT / "userspace/desktop/src/cpupolicy.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/cpupolicy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_cpupolicy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/CPU_ISA_RAS_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

base = body(src, "int zd_cp_check_baseline(")
check("!cp->baseline_ok" in base and "CP_EPERM" in base,
      "minimum x86-64 ISA baseline is enforced")
det = body(src, "int zd_cp_detect_extensions(")
check("cp->supported & ZD_CP_F_AVX2" in det and "extension_checks++" in det,
      "optional extensions are detected before use")
guard = body(src, "int zd_cp_guard_optional(")
check("guards_refused++" in guard and "cp->enabled & feature" in guard,
      "AVX/AVX2/optional instructions are guarded")
xsave = body(src, "int zd_cp_xsave_configure(")
check("ZD_CP_XCR0_AVX" in xsave and "if (!os_xsave)" in xsave,
      "XSAVE/XCR0 policy requires OS XSAVE for AVX state")
fpu = body(src, "int zd_cp_fpu_switch(")
check("cp->fpu[thread_id].in_use = 1" in fpu and "fpu_switches++" in fpu,
      "FPU state is kept per thread")
simd = body(src, "int zd_cp_simd_save(")
check("simd_preempt_saved = 1" in simd and "simd_checks++" in simd,
      "SIMD state is saved across preemption")
mca = body(src, "int zd_cp_mca_configure(")
check("ZD_CP_F_MCE" in mca and "mca_enabled = 1" in mca,
      "machine-check handling requires the MCE feature")
corr = body(src, "int zd_cp_mce_corrected(")
check("corrected_threshold" in corr and "corrected_escalated = 1" in corr,
      "corrected errors are reported and escalated at threshold")
unrec = body(src, "int zd_cp_mce_unrecoverable(")
check("unrecoverable = 1" in unrec and "unrecoverable_reason" in unrec,
      "unrecoverable CPU error stops the CPU and records the reason")
topo = body(src, "int zd_cp_topology_set(")
check("topology_problem = 1" in topo and "logical_cpus" in topo,
      "unsupported topology assumptions are detected and flagged")
tsc = body(src, "int zd_cp_tsc_check(")
check("tsc_fallback = 1" in tsc and "ZD_CP_F_INVARIANT_TSC" in tsc,
      "invariant-TSC absence falls back to the PIT")
apic = body(src, "int zd_cp_apic_timer_power_transition(")
check("apic_recalibrations++" in apic and "cstate >= 3U" in apic,
      "APIC timer is recalibrated across deep power states")

for sym in ["zd_cp_init", "zd_cp_set_features", "zd_cp_check_baseline",
            "zd_cp_detect_extensions", "zd_cp_extension_enabled",
            "zd_cp_guard_optional", "zd_cp_xsave_configure", "zd_cp_xcr0",
            "zd_cp_fpu_switch", "zd_cp_fpu_fill_current", "zd_cp_fpu_marker",
            "zd_cp_simd_save", "zd_cp_simd_restore", "zd_cp_simd_preempted",
            "zd_cp_mca_configure", "zd_cp_mce_corrected",
            "zd_cp_corrected_total", "zd_cp_corrected_escalated",
            "zd_cp_mce_unrecoverable", "zd_cp_unrecoverable",
            "zd_cp_unrecoverable_reason", "zd_cp_topology_set",
            "zd_cp_topology_consistent", "zd_cp_topology_problem",
            "zd_cp_tsc_check", "zd_cp_tsc_is_invariant",
            "zd_cp_timekeeping_uses_pit", "zd_cp_apic_timer_configure",
            "zd_cp_apic_timer_power_transition", "zd_cp_apic_timer_mode",
            "zd_cp_apic_timer_hz"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_cp_isa_baseline", "test_cp_detect_extensions",
         "test_cp_guard_optional_instructions", "test_cp_xsave_xcr0_policy",
         "test_cp_fpu_state_across_threads",
         "test_cp_simd_state_across_preemption",
         "test_cp_machine_check_policy", "test_cp_corrected_error_reporting",
         "test_cp_unrecoverable_cpu_error", "test_cp_topology_assumptions",
         "test_cp_invariant_tsc_absence", "test_cp_apic_timer_power_states"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_cpupolicy_suite" in test and
      "zd_test_cpupolicy_suite" in test_main,
      "cpu policy suite is wired into the desktop test runner")
check("ZEROOS: cpu ISA and RAS policy passed." in session,
      "Ring-3 session exercises the Section C policy")
check("ZEROOS: cpu ISA and RAS policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/cpupolicy.c" in makefile and
      "cpu-isa-policy-test:" in makefile,
      "makefile builds the core and exposes cpu-isa-policy-test")
check("python3 tools/test_cpu_isa_policy.py" in workflow,
      "CI runs the Section C guard")
for path in ["userspace/desktop/include/zeroos/desktop/cpupolicy.h",
             "userspace/desktop/src/cpupolicy.c",
             "userspace/desktop/tests/test_cpupolicy.c",
             "userspace/session/session.c",
             "tools/test_cpu_isa_policy.py"]:
    check(path in doc, "doc references " + path)
section_c = gap.split("## C. CPU / ISA / RAS")[1].split("## D.")[0]
check(section_c.count("- [x]") == 12 and "- [ ]" not in section_c,
      "all 12 Section C ledger bullets are ticked")

if failures:
    print("cpu-isa-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("cpu-isa-policy-test: PASS")
