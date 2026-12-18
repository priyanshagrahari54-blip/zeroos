#!/usr/bin/env python3
"""Source contracts for the Stage 7 browser/media engine path.

The host test suites (desktop-tests) exercise behaviour; this test pins
the *ordering and fail-closed structure* of the engine sources so a
refactor cannot silently drop a hardening property:

  html.c      - every hard budget (depth/nodes/text) fails the parse
                with -ZD_ENOSPC instead of dropping content silently.
  browser.c   - navigate fails closed (no document resident on parse
                error) and crash/discard/close/reload release the
                document slot.
  avcodec.c   - the IMA step table stays canonical (89 entries ending
                at 32767), predictor/index are clamped every step, the
                WAV gate refuses data-before-fmt and unknown codecs,
                and an audio underrun stalls the sync clock.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
failures: list[str] = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        failures.append(msg)


def main() -> int:
    html = (REPO / "userspace/desktop/src/html.c").read_text()
    browser = (REPO / "userspace/desktop/src/browser.c").read_text()
    avcodec = (REPO / "userspace/desktop/src/avcodec.c").read_text()

    # --- html.c: hard budgets fail closed ----------------------------
    check("depth >= ZD_HTML_MAX_DEPTH" in html,
          "depth budget not enforced before pushing an element")
    check("doc->stats.node_rejects++" in html,
          "node budget not counted")
    check("doc->stats.text_rejects++" in html,
          "text budget not counted")
    check(html.count("rc = -ZD_ENOSPC") >= 3,
          "hard budgets must each abort the parse with -ZD_ENOSPC")
    check("ZD_HTML_MAX_TEXT - doc->text_used" in html,
          "text arena remaining not checked before append")

    # Implied end tags are valid HTML: they must NOT be counted as
    # malformed, while skipped non-p/li elements must be.
    check("str_eq(nm, \"p\") && !str_eq(nm, \"li\")" in html,
          "implied-close classification missing for p/li")

    # --- browser.c: navigate fails closed, slots released ------------
    check("browser->doc_tab = (rc == 0) ? id : 0" in browser,
          "navigate must leave no document resident on parse failure")
    invalidations = browser.count("doc_tab = 0")
    check(invalidations >= 5,
          f"close/crash/discard/reload must release the document slot "
          f"(found {invalidations} invalidations, want >= 5)")
    check("zd_html_parse(&browser->doc, html, len)" in browser,
          "navigate must parse through the hardened HTML engine")

    # --- avcodec.c: canonical tables + clamps ------------------------
    m = re.search(r"step_table\[89\]\s*=\s*\{([^}]+)\}", avcodec)
    check(m is not None, "IMA step table must be declared with 89 entries")
    if m:
        vals = [int(x) for x in re.findall(r"-?\d+", m.group(1))]
        check(len(vals) == 89, f"step table has {len(vals)} entries, want 89")
        check(vals[0] == 7 and vals[-1] == 32767,
              "step table must start at 7 and end at 32767")
    check("index_table[16]" in avcodec,
          "IMA index table missing")
    check("st->predictor = clamp16(st->predictor)" in avcodec,
          "predictor must be clamped after every step")
    check("st->step_index > 88" in avcodec,
          "step index must be clamped to [0,88]")

    # WAV gate: data before fmt and unknown codecs fail closed.
    check("if (!have_fmt)" in avcodec,
          "WAV gate must refuse data before fmt")
    check("return -75; /* unknown codec never reaches a decoder */" in avcodec,
          "unknown codec must never reach a decoder")

    # A/V sync: underrun stalls the clock; advance is a no-op while
    # stalled so a device stall cannot manufacture drops.
    check("av->stalled = 1" in avcodec, "underrun must stall the clock")
    check("if (!av || av->stalled)" in avcodec,
          "advance must refuse while stalled")
    check("av->stats.waits++" in avcodec and
          "return ZD_AV_WAIT" in avcodec,
          "stalled schedule must wait, not drop")

    if failures:
        print("test_stage7_engine_contract: FAIL", file=sys.stderr)
        for f in failures:
            print(f"  - {f}", file=sys.stderr)
        return 1
    print("test_stage7_engine_contract: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
