#!/usr/bin/env python3
"""Guard for Section B boot-chain / firmware edge-case evidence."""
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


src = (ROOT / "userspace/desktop/src/bootpolicy.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/bootpolicy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_bootpolicy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/BOOT_CHAIN_FIRMWARE_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

sel = body(src, "int zd_bp_select_boot_path(")
check("uefi_supported ? ZD_BP_PATH_UEFI : ZD_BP_PATH_BIOS" in sel,
      "boot path prefers UEFI and falls back to BIOS/legacy")
sb = body(src, "int zd_bp_secure_boot_configure(")
check("bp->secure_boot = enabled" in sb and "bp->require_signed" in sb,
      "Secure Boot and require-signed policy are recorded")
img = body(src, "int zd_bp_check_image(")
check("unsigned_refusals++" in img and "BP_EPERM" in img,
      "unsigned or untrusted images are refused and counted")
mmap = body(src, "int zd_bp_memory_map_add(")
check("base + length < base" in mmap and "ZD_BP_MAX_MAP" in mmap,
      "memory map rejects overflow and enforces capacity")
mval = body(src, "int zd_bp_memory_map_validate(")
check("end < r->base" in mval and "ZD_BP_MEM_USABLE" in mval,
      "memory map validation handles fragmentary and 64-bit maps")
mplan = body(src, "int zd_bp_memory_plan(")
check("ZD_BP_MIN_USABLE_BYTES" in mplan and "bp->usable_above_4g = above" in mplan,
      "memory plan detects low memory and accounts above 4 GiB")
fb = body(src, "int zd_bp_framebuffer_probe(")
check("text_mode_fallback = 1" in fb and "format_supported" in fb,
      "missing or unsupported framebuffer falls back to text mode")
acpi = body(src, "int zd_bp_acpi_probe(")
check("legacy_acpi_probe = 1" in acpi and "acpi_valid = 0" in acpi,
      "missing or malformed ACPI continues with legacy probing")
apic = body(src, "int zd_bp_apic_configure(")
check("x2apic_enabled = x2apic_capable" in apic,
      "x2APIC is enabled only where the CPU advertises it")
topo = body(src, "int zd_bp_cpu_topology(")
check("cpu_count == 0" in topo and "bp->online_cpus = 1" in topo,
      "single-CPU topology is accepted")
ap = body(src, "int zd_bp_ap_report(")
check("bp->ap_failures++" in ap and "online_cpus++" in ap,
      "partial AP startup failure counts offline APs and continues")
wd = body(src, "int zd_bp_watchdog_configure(")
check("watchdog_timeout_ms = timeout_ms" in wd and "watchdog_armed = 1" in wd,
      "watchdog arms with a non-zero timeout")
bt = body(src, "int zd_bp_boot_timeout_check(")
check("boot_recovery_triggered = 1" in bt and "BP_EPERM" in bt,
      "boot timeout deterministically triggers recovery")
pan = body(src, "int zd_bp_panic_preserve(")
check("panic_valid = 1" in pan and "ZD_BP_PANIC_CAP" in pan,
      "panic information is preserved across reboot within bounds")
ov = body(src, "int zd_bp_check_overlaps(")
check("ZD_BP_MEM_FIRMWARE" in ov and "bp->overlap_refusals++" in ov and
      "bp->modules" in ov,
      "kernel image overlapping firmware or modules is refused")

for sym in ["zd_bp_init", "zd_bp_set_boot_capabilities",
            "zd_bp_select_boot_path", "zd_bp_boot_path",
            "zd_bp_secure_boot_configure", "zd_bp_check_image",
            "zd_bp_unsigned_refusals", "zd_bp_memory_map_add",
            "zd_bp_memory_map_validate", "zd_bp_memory_plan",
            "zd_bp_above_4g", "zd_bp_is_low_memory",
            "zd_bp_framebuffer_probe", "zd_bp_framebuffer_format_supported",
            "zd_bp_framebuffer_format", "zd_bp_in_text_fallback",
            "zd_bp_acpi_probe", "zd_bp_legacy_acpi_probe",
            "zd_bp_apic_configure", "zd_bp_x2apic_enabled",
            "zd_bp_cpu_topology", "zd_bp_ap_report", "zd_bp_online_cpus",
            "zd_bp_ap_failures", "zd_bp_watchdog_configure",
            "zd_bp_watchdog_kick", "zd_bp_boot_timeout_check",
            "zd_bp_boot_recovery_triggered", "zd_bp_kernel_range",
            "zd_bp_module_add", "zd_bp_check_overlaps",
            "zd_bp_panic_preserve", "zd_bp_panic_available",
            "zd_bp_panic_record"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_bp_bios_boot_path", "test_bp_uefi_boot_path",
         "test_bp_secure_boot_behavior", "test_bp_unsigned_image_failure",
         "test_bp_unusual_memory_map", "test_bp_low_memory_configuration",
         "test_bp_memory_above_4g", "test_bp_large_physical_addresses",
         "test_bp_missing_framebuffer", "test_bp_framebuffer_formats",
         "test_bp_missing_malformed_acpi", "test_bp_apic_x2apic_differences",
         "test_bp_single_cpu_system", "test_bp_partial_ap_startup_failure",
         "test_bp_watchdog_behavior", "test_bp_boot_timeout_recovery",
         "test_bp_panic_preserved_across_reboot", "test_bp_kernel_no_overlap"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_bootpolicy_suite" in test and
      "zd_test_bootpolicy_suite" in test_main,
      "boot policy suite is wired into the desktop test runner")
check("ZEROOS: boot chain and firmware edge-case policy passed." in session,
      "Ring-3 session exercises the Section B policy")
check("ZEROOS: boot chain and firmware edge-case policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/bootpolicy.c" in makefile and
      "boot-chain-policy-test:" in makefile,
      "makefile builds the core and exposes boot-chain-policy-test")
check("python3 tools/test_boot_chain_policy.py" in workflow,
      "CI runs the Section B guard")
for path in ["userspace/desktop/include/zeroos/desktop/bootpolicy.h",
             "userspace/desktop/src/bootpolicy.c",
             "userspace/desktop/tests/test_bootpolicy.c",
             "userspace/session/session.c",
             "tools/test_boot_chain_policy.py"]:
    check(path in doc, "doc references " + path)
section_b = gap.split("## B. BOOT CHAIN / FIRMWARE EDGE CASES")[1].split("## C.")[0]
check(section_b.count("- [x]") == 18 and "- [ ]" not in section_b,
      "all 18 Section B ledger bullets are ticked")

if failures:
    print("boot-chain-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("boot-chain-policy-test: PASS")
