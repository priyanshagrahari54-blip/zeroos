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
print("PASS: desktop umbrella has no dependency on removed browser interface")
