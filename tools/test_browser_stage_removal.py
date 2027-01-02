#!/usr/bin/env python3
"""Regression for the Stage 7 browser removal.

The browser implementation and public header were intentionally removed.
The shared desktop umbrella header must not retain a dependency on that
deleted interface, otherwise both the native kernel build and Stage 1
session probe fail before link/boot validation can run.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
umbrella = ROOT / "userspace/desktop/include/zeroos/desktop/desktop.h"
removed_header = ROOT / "userspace/desktop/include/zeroos/desktop/browser.h"

text = umbrella.read_text(encoding="utf-8")
stale_include = "#include <zeroos/desktop/browser.h>"
if stale_include in text:
    raise SystemExit("FAIL: desktop umbrella still includes removed browser.h")
if removed_header.exists():
    raise SystemExit("FAIL: browser.h unexpectedly exists; review Stage 7 removal")
runner = ROOT / "userspace/desktop/tests/test_main.c"
runner_text = runner.read_text(encoding="utf-8")
for stale in ("zd_test_browser_suite", "zd_test_zbrowser_suite"):
    if stale in runner_text:
        raise SystemExit("FAIL: removed browser suite remains in " + str(runner) + ": " + stale)

print("PASS: desktop umbrella and host test runner have no removed browser dependencies")

# The browser subsystem was removed; host stress tests must not retain its API.
stress_test = ROOT / "userspace/desktop/tests/test_stress.c"
stress_text = stress_test.read_text(encoding="utf-8")
for stale in ("zd_browser", "stress_browser_cycles", "ZD_TAB_EV_"):
    if stale in stress_text:
        raise SystemExit(f"FAIL: removed browser API remains in {stress_test}: {stale}")
