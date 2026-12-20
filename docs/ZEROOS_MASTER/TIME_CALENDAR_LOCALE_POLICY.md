# ZEROOS — Time, Calendar and Locale Policy (Section I)

This document defines the time, calendar and locale policy that closes
Section I of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/timepolicy.h` /
`userspace/desktop/src/timepolicy.c` (`zd_tp_*`). It layers on the time
specification (`docs/ZEROOS_MASTER/ENTROPY_AND_TIME.md`), the existing i18n
core (`userspace/desktop/include/zeroos/desktop/i18n.h`), the installer
first-boot timezone step
(`docs/ZEROOS_MASTER/INSTALLER_FIRST_BOOT_POLICY.md`) and the certified boot
exercise (`userspace/session/session.c` step 6q, milestone
`ZEROOS: time, calendar and locale policy passed.`). Freestanding, fixed
capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM,
-16 EBUSY, -28 ENOSPC.

## 1. RTC initialization

`zd_tp_init` zeroes state with neutral defaults (UTC, en-US,
`pool.ntp.org`, NTP off). `zd_tp_rtc_init(in, epoch_seconds, bcd)` reads the
RTC epoch (zero refused -22), records whether the RTC was in BCD mode
(anything but 0/1 refused -22), initializes the monotonic origin from the
same reading and marks the RTC initialized. `zd_tp_wallclock` returns zero
until the RTC is initialized; `zd_tp_monotonic` reads the monotonic clock.

## 2. Timezone storage

`zd_tp_timezone_set(in, name, offset_min)` stores the IANA-style zone name
and its UTC offset in minutes; empty/overlong names and offsets outside
-14:00..+14:00 are refused -22 without changing stored state. The default is
UTC (offset 0). `zd_tp_timezone_offset` and `zd_tp_timezone_name` read it.
The installer first-boot timezone step is the source of this value.

## 3. Daylight-saving rules

`zd_tp_dst_add(in, name, start_month, start_day, end_month, end_day,
offset_minutes)` registers a named DST rule (month 1..12, day 1..31, a
positive offset ≤ 120 minutes; invalid input -22, table full -28). A rule
whose start precedes its end applies in that range; a rule that wraps the
new year (southern hemisphere) applies outside it.
`zd_tp_dst_active(in, month, day)` evaluates the active rule for a calendar
day.

## 4. NTP / time synchronisation policy

`zd_tp_ntp_configure(in, server, enabled)` records the NTP server and whether
synchronisation is enabled. `zd_tp_clock_adjust(in, step_seconds, force)`
applies a wall-clock correction in seconds; a correction larger than
`ZD_TP_MAX_STEP_S` (24 h) is refused -3 unless explicitly forced, and counted
in `ntp_slew_refusals`, so a misbehaving source cannot jump the wall clock.
Zero steps are refused -22. `zd_tp_wall_adjustment` reports the accumulated
adjustment.

## 5. Clock adjustment never breaks timers

Timers are expressed on the monotonic clock: `zd_tp_clock_adjust` never
modifies `monotonic_ns` and `zd_tp_timer_deadline(monotonic_now_ns,
delay_ns)` (with saturation at `UINT64_MAX`) is therefore unaffected by any
wall-clock step. The monotonic and wall clocks are kept separate, as required
by the existing timekeeping section.

## 6. Locale fallback

`zd_tp_locale_set(in, locale)` selects one of the supported locales
(`en-US`, `en-GB`, `hi-IN`, `ar-SA`, `he-IL`, `zh-CN`); any unknown locale
falls back to the neutral default `en-US` and counts a fallback
(`zd_tp_locale_fallbacks`) rather than failing the shell. Empty/null locales
are refused -22. `zd_tp_locale` reports the effective locale.

## 7. Unicode normalization expectations

NFC is the expected storage form. `zd_tp_normalize_check(in, text)` scans the
UTF-8 text for combining marks (U+0300..U+036F) and flags decomposed
sequences in `non_nfc_flags` (returning 1) so callers normalize before
comparison or rendering; precomposed NFC text returns 0.

## 8. Malformed UTF-8

`zd_tp_utf8_validate(in, text, len)` validates strict UTF-8: it rejects
truncated sequences, stray continuation bytes, overlong encodings,
UTF-16 surrogates and code points above U+10FFFF with -22 and counts
`stats.utf8_checked`/`stats.utf8_rejected`. Valid ASCII and multi-byte
(Euro sign, emoji) text passes.

## 9. RTL text

`zd_tp_text_direction` classifies text as LTR, RTL, mixed or none.
`zd_tp_script_mask` detects Latin, Cyrillic, Arabic, Hebrew, CJK and
Devanagari code points; pure Arabic or Hebrew text is reported RTL and
counted in `stats.rtl_detections`.

## 10. Mixed-script text

More than one script in the same string is reported as `ZD_TP_DIR_MIXED`
(Latin+Arabic, Latin+Cyrillic, etc.) and counted in
`stats.mixed_script_detections`, so the UI can apply bidi handling and
appropriate font fallback.

## 11. Font fallback

`zd_tp_font_add(in, name, first_cp, last_cp)` registers a font's code-point
coverage in fallback order. `zd_tp_font_for_codepoint(in, codepoint)` returns
the first font covering the code point; when the primary font does not cover
it, fallback to a later font is recorded in `font_fallback_hits`; when no
font covers it the caller is told "none" so a tofu box is shown rather than
garbage.

## 12. Keyboard layouts

`zd_tp_keymap_add(in, name, keys)` registers a layout's 48-entry scancode to
character map; `zd_tp_keymap_select(in, name)` activates one (-2 for an
unknown layout) and `zd_tp_key_translate(in, scancode, shifted)` maps a
scancode to its character (upper-casing letters and shifting digits when
shifted), counting translations.

## 13. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/timepolicy.h`,
  `userspace/desktop/src/timepolicy.c`.
- Tests: `userspace/desktop/tests/test_timepolicy.c` (12 cases, suite
  `time-calendar-locale-policy`: `test_tm_rtc_init`,
  `test_tm_timezone_storage`, `test_tm_dst_rules`, `test_tm_ntp_policy`,
  `test_tm_clock_adjust_keeps_timers`, `test_tm_locale_fallback`,
  `test_tm_utf8_validation`, `test_tm_rtl_text`,
  `test_tm_mixed_script_text`, `test_tm_unicode_normalization`,
  `test_tm_font_fallback`, `test_tm_keyboard_layouts`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_timepolicy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6q; boot milestone
  `ZEROOS: time, calendar and locale policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_time_calendar_policy.py`, Makefile target
  `time-calendar-policy-test`.
