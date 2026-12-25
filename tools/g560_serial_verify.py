#!/usr/bin/env python3
"""
Verify a real Lenovo G560 (20042 / 29CN38WW V2.15) bare-metal boot log.

Checks captured serial or transcribed VGA boot output against ZeroOS's
actual G560 kernel log lines (g560_hw_bind.c + core milestones) and emits
an honest PASS / MISSING / FAIL report. Never claims pass without evidence.

Usage:
  python3 tools/g560_serial_verify.py <boot.log> [--json]
  python3 tools/g560_serial_verify.py --self-test
"""

import argparse
import json
import re
import sys

REQUIRED_CHECKS = [
    ("foundation",     r"ZEROOS:\s*foundation milestone reached\."),
    ("cpu_caps",       r"ZEROOS:\s*CPU capabilities detected"),
    ("pmm",            r"ZEROOS:\s*physical page allocator initialized\."),
    ("acpi",           r"ZEROOS:\s*ACPI routing discovery:"),
    ("smp",            r"ZEROOS:\s*SMP startup self-test passed\."),
    ("igpu_bind",      r"ZEROOS:\s*G560 bind iGPU .*1366x768=1"),
    ("ahci_bind",      r"ZEROOS:\s*G560 AHCI .*BAR5="),
    ("hda_bind",       r"ZEROOS:\s*G560 bind HDA "),
    ("ehci_bind",      r"ZEROOS:\s*G560 bind EHCI "),
    ("lan_bind",       r"ZEROOS:\s*G560 bind LAN\((realtek|atheros)\)"),
    ("hw_complete",    r"ZEROOS:\s*G560 live HW bind complete"),
]

OPTIONAL_CHECKS = [
    ("wifi_bcm4313",   r"ZEROOS:\s*G560 Wi-Fi BCM4313 .*subsys=14e4:0510 exact=1"),
    ("sata2_gen2",     r"ZEROOS:\s*G560 AHCI .*sncq=1"),
    ("hda_dma",        r"ZEROOS:\s*G560 HDA DMA ready"),
    ("lan_dma",        r"ZEROOS:\s*G560 LAN DMA ready"),
    ("ehci_dma",       r"ZEROOS:\s*G560 EHCI RMH qTD DMA ready"),
    ("r8169_active",   r"ZEROOS:\s*r8169-lite engine ACTIVE "),
    ("hda_active",     r"ZEROOS:\s*HDA engine ACTIVE "),
    ("hda_codec",      r"ZEROOS:\s*HDA codec\d+ vendor_id=0x14f15069"),
    ("hda_hdmi",       r"ZEROOS:\s*HDA codec\d+ vendor_id=0x80862804"),
    ("ehci_active",    r"ZEROOS:\s*HM55 EHCI total active=[1-9]"),
    ("storage_disc",   r"ZEROOS:\s*storage discovery: sata_disks=[1-9]"),
    ("display_splash", r"ZEROOS:\s*framebuffer splash painted"),
    ("ps2_kbd",        r"ZEROOS:\s*PS/2 keyboard input stack ready\."),
    ("ps2_mouse",      r"ZEROOS:\s*PS/2 mouse pointer ready\."),
    ("session_desk",   r"ZEROOS:\s*session desktop painted across the full panel"),
    ("drv_selftest10", r"ZEROOS:\s*G560 drv selftest PASS 10/10 mask=1023"),
]

FATAL_PATTERNS = [
    ("kernel_panic",   r"ZEROOS:\s*PANIC|KERNEL PANIC|triple fault"),
    ("page_fault",     r"unhandled page fault|general protection fault"),
    ("hw_timeout",     r"ZEROOS:\s*(r8169-lite|HDA|EHCI|UHCI).*(timeout|all-ones)"),
    ("dma_fail",       r"ZEROOS:\s*G560 .*DMA (alloc|map/BDL build|setup|map) failed"),
]


def verify_log(text):
    req_results = []
    opt_results = []
    fatals = []

    for name, pat in REQUIRED_CHECKS:
        m = re.search(pat, text, re.IGNORECASE)
        req_results.append({
            "check": name,
            "status": "PASS" if m else "MISSING",
            "match": m.group(0) if m else "",
        })

    for name, pat in OPTIONAL_CHECKS:
        m = re.search(pat, text, re.IGNORECASE)
        opt_results.append({
            "check": name,
            "status": "PASS" if m else "NOT_SEEN",
            "match": m.group(0) if m else "",
        })

    for name, pat in FATAL_PATTERNS:
        m = re.search(pat, text, re.IGNORECASE)
        if m:
            fatals.append({"check": name, "match": m.group(0)})

    req_pass = sum(1 for r in req_results if r["status"] == "PASS")
    opt_pass = sum(1 for r in opt_results if r["status"] == "PASS")
    overall = "PASS" if (req_pass == len(REQUIRED_CHECKS) and not fatals) else "INCOMPLETE_OR_FAIL"
    return {
        "platform": "Lenovo G560 (20042 / 29CN38WW V2.15)",
        "overall": overall,
        "required_passed": req_pass,
        "required_total": len(REQUIRED_CHECKS),
        "optional_passed": opt_pass,
        "optional_total": len(OPTIONAL_CHECKS),
        "fatal_hits": fatals,
        "required": req_results,
        "optional": opt_results,
    }


def self_test():
    sample_ok = "\n".join([
        "ZEROOS: foundation milestone reached.",
        "ZEROOS: CPU capabilities detected",
        "ZEROOS: physical page allocator initialized.",
        "ZEROOS: ACPI routing discovery: PM1a_CNT=0x404",
        "ZEROOS: SMP startup self-test passed.",
        "ZEROOS: G560 bind iGPU 00:02.0 BAR0=0x90000000 (display-invariant read-only, 1366x768=1).",
        "ZEROOS: G560 AHCI 00:1f.2 BAR5=0x92412000 cap=0xf720ff45 ghc=0x80000000 sncq=1 ports=0x11 (read-only ST9500325AS probe).",
        "ZEROOS: G560 bind HDA 00:1b.0 GCAP=0x4401 GCTL=0x1 STATESTS=0x5 codecs=2 d3_ms=5000.",
        "ZEROOS: G560 bind EHCI 00:1a.0 ports=2 hs=2 uhci=0 legsup_os=1.",
        "ZEROOS: G560 bind LAN(realtek) 04:00.0 BAR2 cmd=0x0 rev=0x0 znapi_budget=64.",
        "ZEROOS: G560 Wi-Fi BCM4313 02:00.0 subsys=14e4:0510 exact=1 chip=0x4313 rev=1 (fw-blob pending).",
        "ZEROOS: G560 live HW bind complete (bound=4 igpu=1 hda=1 ehci=1 uhci=0 lan=1 ahci=1 wifi=1).",
    ])
    res = verify_log(sample_ok)
    assert res["overall"] == "PASS", res
    assert res["required_passed"] == res["required_total"], res

    res_bad = verify_log(sample_ok + "\nZEROOS: PANIC: test fault")
    assert res_bad["overall"] == "INCOMPLETE_OR_FAIL", res_bad
    assert len(res_bad["fatal_hits"]) == 1, res_bad

    res_empty = verify_log("")
    assert res_empty["overall"] == "INCOMPLETE_OR_FAIL", res_empty
    assert res_empty["required_passed"] == 0, res_empty

    res_to = verify_log(sample_ok + "\nZEROOS: EHCI[0] HCRESET timeout.")
    assert res_to["overall"] == "INCOMPLETE_OR_FAIL" and len(res_to["fatal_hits"]) == 1, res_to

    res_dma = verify_log(sample_ok + "\nZEROOS: G560 HDA DMA alloc failed (32-bit safe check).")
    assert res_dma["overall"] == "INCOMPLETE_OR_FAIL" and len(res_dma["fatal_hits"]) == 1, res_dma
    print("g560-serial-verify self-test: PASS")
    return 0


def main():
    ap = argparse.ArgumentParser(description="Verify real Lenovo G560 boot log")
    ap.add_argument("log", nargs="?", help="Path to captured serial/VGA boot log")
    ap.add_argument("--json", action="store_true", help="Emit JSON report")
    ap.add_argument("--self-test", action="store_true", help="Run built-in unit check")
    args = ap.parse_args()

    if args.self_test:
        return self_test()
    if not args.log:
        ap.error("provide a boot log path or --self-test")

    with open(args.log, "r", encoding="utf-8", errors="replace") as f:
        report = verify_log(f.read())

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(f"Platform: {report['platform']}")
        print(f"Overall:  {report['overall']}  "
              f"(required {report['required_passed']}/{report['required_total']}, "
              f"optional {report['optional_passed']}/{report['optional_total']})")
        for r in report["required"]:
            print(f"  [{r['status']:7}] {r['check']}: {r['match']}")
        for r in report["optional"]:
            print(f"  [{r['status']:8}] {r['check']}: {r['match']}")
        for ft in report["fatal_hits"]:
            print(f"  [FATAL  ] {ft['check']}: {ft['match']}")

    return 0 if report["overall"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
