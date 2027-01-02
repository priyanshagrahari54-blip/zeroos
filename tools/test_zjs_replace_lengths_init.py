#!/usr/bin/env python3
"""Regression: String.replace length outputs must be initialized.

bm_str may fail to convert an argument and the builtin returns the original
value. Initialize both output lengths before conversion so optimized
-Wmaybe-uninitialized builds remain deterministic and warning-clean.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "userspace/desktop/src/zjs_vm.c").read_text(encoding="utf-8")
needle = "uint32_t an = 0, bn = 0;"
if source.count(needle) != 1:
    raise SystemExit("FAIL: String.replace argument lengths are not initialized exactly once")
print("PASS: String.replace length outputs are initialized")
