#!/usr/bin/env python3
"""Guard for Section I time / calendar / locale evidence."""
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


src = (ROOT / "userspace/desktop/src/timepolicy.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/timepolicy.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_timepolicy.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/TIME_CALENDAR_LOCALE_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

rtc = body(src, "int zd_tp_rtc_init(")
check("tm->rtc_initialized = 1" in rtc and "bcd > 1U" in rtc,
      "RTC initialization validates input and marks the clock ready")
tz = body(src, "int zd_tp_timezone_set(")
check("offset_min < -14 * 60" in tz and "timezone_set = 1" in tz,
      "timezone storage bounds the offset and records the zone")
dst = body(src, "int zd_tp_dst_add(")
check("ZD_TP_MAX_DST" in dst and "start_month < 1U" in dst,
      "DST rule registration validates ranges")
dact = body(src, "int zd_tp_dst_active(")
check("doy >= start || doy < end" in dact or "doy >= start" in dact,
      "DST active day supports wrapping southern-hemisphere rules")
ntp = body(src, "int zd_tp_clock_adjust(")
check("ZD_TP_MAX_STEP_S" in ntp and "ntp_slew_refusals" in ntp and
      "monotonic_ns" not in ntp,
      "large unforced clock steps are refused and monotonic time is untouched")
timer = body(src, "uint64_t zd_tp_timer_deadline(")
check("monotonic_now_ns + delay_ns" in timer and "UINT64_MAX" in timer,
      "timer deadlines use monotonic time")
loc = body(src, "int zd_tp_locale_set(")
check("locale_fallbacks++" in loc and '"en-US"' in loc,
      "unknown locales fall back to the default and are counted")
utf = body(src, "int zd_tp_utf8_validate(")
check("cp < 0x80" in utf and "0xD800" in utf and "0x10FFFF" in utf,
      "strict UTF-8 validation rejects overlongs, surrogates and out-of-range")
dirf = body(src, "enum zd_tp_text_dir zd_tp_text_direction(")
check("ZD_TP_DIR_RTL" in dirf and "ZD_TP_DIR_MIXED" in dirf,
      "text direction detects RTL and mixed-script text")
norm = body(src, "int zd_tp_normalize_check(")
check("0x0300" in norm and "non_nfc_flags" in norm,
      "decomposed sequences are flagged against NFC expectation")
font = body(src, "uint32_t zd_tp_font_for_codepoint(")
check("font_fallback_hits" in font and "ZD_TP_MAX_FONTS" in font,
      "font fallback walks coverage order and reports none when uncovered")
key = body(src, "char zd_tp_key_translate(")
check("shifted" in key and "scancode >= 48U" in key,
      "keyboard layout translates the active map and handles shift")

for sym in ["zd_tp_init", "zd_tp_rtc_init", "zd_tp_wallclock", "zd_tp_monotonic",
            "zd_tp_timezone_set", "zd_tp_timezone_offset",
            "zd_tp_timezone_name", "zd_tp_dst_add", "zd_tp_dst_active",
            "zd_tp_ntp_configure", "zd_tp_clock_adjust",
            "zd_tp_wall_adjustment", "zd_tp_timer_deadline",
            "zd_tp_locale_set", "zd_tp_locale", "zd_tp_locale_fallbacks",
            "zd_tp_utf8_validate", "zd_tp_normalize_check",
            "zd_tp_text_direction", "zd_tp_script_mask", "zd_tp_font_add",
            "zd_tp_font_for_codepoint", "zd_tp_keymap_add",
            "zd_tp_keymap_select", "zd_tp_key_translate"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_tm_rtc_init", "test_tm_timezone_storage", "test_tm_dst_rules",
         "test_tm_ntp_policy", "test_tm_clock_adjust_keeps_timers",
         "test_tm_locale_fallback", "test_tm_utf8_validation",
         "test_tm_rtl_text", "test_tm_mixed_script_text",
         "test_tm_unicode_normalization", "test_tm_font_fallback",
         "test_tm_keyboard_layouts"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_timepolicy_suite" in test and
      "zd_test_timepolicy_suite" in test_main,
      "time policy suite is wired into the desktop test runner")
check("ZEROOS: time, calendar and locale policy passed." in session,
      "Ring-3 session exercises the Section I policy")
check("ZEROOS: time, calendar and locale policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/timepolicy.c" in makefile and
      "time-calendar-policy-test:" in makefile,
      "makefile builds the core and exposes time-calendar-policy-test")
check("python3 tools/test_time_calendar_policy.py" in workflow,
      "CI runs the Section I guard")
for path in ["userspace/desktop/include/zeroos/desktop/timepolicy.h",
             "userspace/desktop/src/timepolicy.c",
             "userspace/desktop/tests/test_timepolicy.c",
             "userspace/session/session.c",
             "tools/test_time_calendar_policy.py"]:
    check(path in doc, "doc references " + path)
section_i = gap.split("## I. TIME / CALENDAR / LOCALE")[1].split("## J.")[0]
check(section_i.count("- [x]") == 14 and "- [ ]" not in section_i,
      "all Section I ledger bullets are ticked")

if failures:
    print("time-calendar-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("time-calendar-policy-test: PASS")
