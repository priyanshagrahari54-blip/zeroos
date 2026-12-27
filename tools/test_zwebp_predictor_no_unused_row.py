#!/usr/bin/env python3
"""Regression: the VP8L inverse predictor must compile warning-clean.

A stale local that is never read is rejected by the project's -Werror
build. Keep the function free of that unused declaration without changing
its pixel reconstruction logic.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "userspace/desktop/src/zwebp.c").read_text(encoding="utf-8")
start = source.index("static void zw_inverse_predictor(")
end = source.index("\nstatic int zw_ct_delta", start)
body = source[start:end]
if "uint32_t *row;" in body:
    raise SystemExit("FAIL: zw_inverse_predictor still declares unused row")
if "cur[k] = zw_add_pix(cur[k], zw_predict(mode, L, T, TL, TR));" not in body:
    raise SystemExit("FAIL: inverse predictor reconstruction path unexpectedly changed")
print("PASS: inverse predictor has no unused row local and retains reconstruction")
