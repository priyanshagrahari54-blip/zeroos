#!/usr/bin/env python3
"""Guard for Section Q display/input UX policy evidence.

Fails if the Section Q policy invariants drift out of the ux core, the a11y
modal confinement, the compositor contrast palette, the session exercise,
the tests, the docs or the ledger.
"""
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


ux = (ROOT / "userspace/desktop/src/ux.c").read_text()
ux_h = (ROOT / "userspace/desktop/include/zeroos/desktop/ux.h").read_text()
a11y = (ROOT / "userspace/desktop/src/a11y.c").read_text()
a11y_h = (ROOT / "userspace/desktop/include/zeroos/desktop/a11y.h").read_text()
comp = (ROOT / "userspace/desktop/src/compositor.c").read_text()
comp_h = (ROOT / "userspace/desktop/include/zeroos/desktop/compositor.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
ux_test = (ROOT / "userspace/desktop/tests/test_ux.c").read_text()
a11y_test = (ROOT / "userspace/desktop/tests/test_a11y.c").read_text()
comp_test = (ROOT / "userspace/desktop/tests/test_compositor.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/DISPLAY_INPUT_UX.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

# --- cursor ownership + fallback ---
resolve = body(ux, "zd_ux_cursor_resolve")
check("hardware_supported" in resolve and
      "++policy->cursor.fallback_count" in resolve and
      "ZD_UX_CURSOR_SOFTWARE" in resolve,
      "cursor resolve selects hardware, falls back to software and counts it")
check("ZD_UX_CURSOR_HARDWARE" in ux_h and "ZD_UX_CURSOR_SOFTWARE" in ux_h and
      "zd_ux_cursor_move" in ux_h,
      "cursor policy is part of the public contract")
move = body(ux, "zd_ux_cursor_move")
check("x < 0 || y < 0" in move and "++policy->cursor.rejected_updates" in move and
      "return -22" in move,
      "cursor move rejects out-of-bounds instead of clamping")
check("test_cursor_ownership_and_fallback" in ux_test and
      "hardware cursor" in doc.lower() or "hardware cursor present" in doc.lower(),
      "cursor test and doc coverage")

# --- keyboard layout switching ---
check("ZD_UX_LAYOUT_US_QWERTY" in ux_h and "ZD_UX_LAYOUT_UK_QWERTY" in ux_h,
      "US/UK layout enum is defined")
layout_set = body(ux, "zd_ux_layout_set")
check("++policy->keyboard.layout_switches" in layout_set and
      "return -22" in layout_set,
      "layout switching validates and counts")
check("zd_ux_layout_next" in ux and "zd_ux_layout_map" in ux and
      "shift" in ux and "caps_lock" in ux,
      "layout cycling, remap table and modifiers exist")
check("test_keyboard_layout" in ux_test, "layout host test exists")

# --- IME boundary (explicitly N/A, no engine) ---
check("IME" in doc and "No input-method engine is linked" in doc and
      "composition" in doc,
      "IME boundary is documented as not applicable with no engine")
check("zd_ux_init" in ux and "zd_ux_ime" not in ux and
      "composition" not in ux.lower(),
      "no fabricated IME engine in the ux core")
check("ZD_LOCALE_HI" in (ROOT / "userspace/desktop/include/zeroos/desktop/i18n.h").read_text(),
      "multilingual display exists through the i18n catalog")

# --- touch ---
touch_detect = body(ux, "zd_ux_touch_detect")
check("!controller_present" in touch_detect and "return -95" in touch_detect and
      "supported = 0" in touch_detect,
      "touch without controller is honestly unsupported (-95)")
check("ZD_UX_TOUCH_MAX_POINTS" in touch_detect,
      "touch point count is bounded")
check("test_touch_honesty" in ux_test, "touch host test exists")

# --- pointer acceleration ---
accel = body(ux, "zd_ux_accel_apply_delta")
check("accel.threshold" in accel and "accel.max_step" in accel and
      "accel.numerator" in accel,
      "acceleration is thresholded, scaled and bounded")
check("ZD_UX_ACCEL_MAX_STEP" in ux_h and "ZD_UX_ACCEL_THRESHOLD" in ux_h,
      "acceleration constants are defined")
check("test_pointer_acceleration" in ux_test, "acceleration host test exists")

# --- key repeat ---
repeat = body(ux, "zd_ux_repeat_tick")
check("delay_ticks" in body(ux, "zd_ux_key_event") and
      "interval_ticks" in repeat and
      "++policy->repeat.repeats_emitted" in repeat,
      "key repeat arms delay, gates interval and counts repeats")
check("ZD_UX_REPEAT_DELAY_TICKS" in ux_h and
      "ZD_UX_REPEAT_INTERVAL_TICKS" in ux_h,
      "repeat timing constants are defined")
check("test_key_repeat_timing" in ux_test, "key repeat host test exists")

# --- clipboard limits + lifetime + selection ---
copy = body(ux, "zd_ux_clipboard_copy")
check("format >= ZD_UX_CLIP_MAX_FORMAT" in copy and
      "text_len > ZD_UX_CLIP_MAX_TEXT" in copy and "++policy->clip.rejected" in copy,
      "clipboard copy enforces format and text ceilings")
owner_exit = body(ux, "zd_ux_clipboard_owner_exit")
check("ZD_UX_CLIP_APP" in owner_exit and
      "ZD_UX_CLIP_NONE" in owner_exit and
      "++policy->clip.lifetime_revocations" in owner_exit,
      "clipboard lifetime revokes app-owned clippings on exit")
check("ZD_UX_CLIP_SHELL" in ux and "shell_owned" in ux,
      "shell-owned clippings are distinct and persist")
sel = body(ux, "zd_ux_selection_acquire")
check("selection_owner_id = owner_id" in sel and
      "++policy->clip.selection_changes" in sel,
      "selection ownership is exclusive and counted")
sel_exit = body(ux, "zd_ux_selection_owner_exit")
check("selection_owner_id == owner_id" in sel_exit,
      "selection clears only for the current owner")
check("test_clipboard_limits_and_lifetime" in ux_test and
      "test_selection_ownership" in ux_test,
      "clipboard and selection host tests exist")

# --- focus restoration ---
crash = body(ux, "zd_ux_focus_on_client_crash")
check("last_focused_client != crashed_client" in crash and
      "++policy->focus.fell_back_to_none" in crash and
      "++policy->focus.restorations" in crash and
      "next_client_id == crashed_client" in crash,
      "focus restoration handles unrelated crash, survivors and fallback")
check("test_focus_restoration_after_crash" in ux_test,
      "focus restoration host test exists")

# --- modal dialog accessibility ---
check("zd_ux_modal_push" in ux and "zd_ux_modal_pop" in ux and
      "zd_ux_modal_blocks" in ux and
      "ZD_UX_MODAL_STACK_MAX" in ux_h,
      "ux modal stack is bounded and blocks background input")
check("zd_a11y_set_modal_root" in a11y and
      "zd_a11y_set_modal_root" in a11y_h and
      "modal_root" in a11y_h,
      "a11y tree exposes the modal root")
check("within_modal_scope" in a11y and "modal_scope_focusable" in a11y,
      "focus traversal and focus_node are confined to the modal subtree")
check("test_modal_dialog_blocking" in ux_test and
      "test_modal_focus_confinement" in a11y_test,
      "modal host tests exist (ux stack + a11y confinement)")

# --- reduced motion + high contrast ---
rm = body(ux, "zd_ux_animation_ticks")
check("reduced_motion" in rm and "return 0" in rm,
      "reduced motion zeroes animation ticks")
hc = body(ux, "zd_ux_set_accessibility")
check("high_contrast" in hc and "reduced_motion" in hc,
      "accessibility profile carries both flags")
check("zd_ux_background_color" in ux and "zd_ux_foreground_color" in ux and
      "0xFF000000U" in ux and "0xFFFFFFFFU" in ux,
      "high-contrast palette is resolved by the ux core")
contrast = body(comp, "zd_compositor_set_contrast")
check("background_color" in contrast and "fallback_window_color" in contrast,
      "compositor palette switch drives background and fallback fills")
check("compositor->background_color" in comp and
      "compositor->fallback_window_color" in comp,
      "compositor present uses the resolved palette")
check("background_color" in comp_h and "fallback_window_color" in comp_h and
      "zd_compositor_set_contrast" in comp_h,
      "compositor palette fields are public")
check("test_reduced_motion_and_high_contrast" in ux_test and
      "test_high_contrast_palette" in comp_test,
      "reduced-motion and high-contrast host tests exist")

# --- scaling ---
check("zd_ux_display_profile" in ux and "zd_ux_scaled_dimension" in ux and
      "1366" in doc and "1920" in doc,
      "scaling profiles cover 1366x768 and FHD")
check("test_scaling_1366_and_fhd" in ux_test, "scaling host test exists")

# --- session exercise, wiring, docs, ledger ---
check("session display and input UX policy passed" in
      milestones, "boot milestones assert the UX policy milestone")
check("session display and input UX policy passed" in session,
      "Ring-3 session exercises the UX policy")
check("zd_test_ux_suite" in test_main and "zd_test_ux_suite" in ux_test,
      "ux suite is wired into desktop-tests")
check((ROOT / "userspace/desktop/tests/test_ux.c").is_file(),
      "ux test file exists")
check("userspace/desktop/src/ux.c" in makefile and
      "session_desktop_ux.o" in makefile,
      "ux.c is in the session desktop sources")
check("test_ux_policy.py" in workflow,
      "CI workflow runs tools/test_ux_policy.py")
check("test_ux_policy.py" in makefile,
      "Makefile exposes the ux policy test")
for heading in ("## 1. Cursor ownership", "## 3. IME", "## 7. Clipboard format",
                "## 11. Modal-dialog", "## 14. Scaling", "## 16. Limitations"):
    check(heading in doc, "DISPLAY_INPUT_UX.md has section: " + heading)

bullets = [
    "Define cursor ownership and hardware/software cursor fallback.",
    "Define keyboard layout switching.",
    "Define IME/input-method boundary if multilingual text entry is supported.",
    "Define touch support if hardware provides it.",
    "Define pointer acceleration policy.",
    "Define key-repeat timing.",
    "Define clipboard format limits.",
    "Define clipboard lifetime across application exit.",
    "Define selection ownership.",
    "Define focus restoration after app crash.",
    "Define modal-dialog accessibility.",
    "Define reduced-motion behavior.",
    "Define high-contrast behavior.",
    "Define scaling behavior at 1366x768 and external FHD.",
]
section_q = gap.split("## Q. DISPLAY / INPUT UX DETAILS")[1].split("## R.")[0]
for bullet in bullets:
    check("- [x] " + bullet in section_q,
          "ledger bullet closed with evidence: " + bullet[:52])
check("DISPLAY_INPUT_UX.md" in section_q,
      "section Q ledger references DISPLAY_INPUT_UX.md")

if failures:
    print("FAILED %d check(s)" % len(failures))
    raise SystemExit(1)
print("PASS: Section Q display/input UX policy evidence")
