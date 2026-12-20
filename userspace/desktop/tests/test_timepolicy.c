/* ZEROOS Time, Calendar and Locale Policy tests (Section I). */
#include <zeroos/desktop/timepolicy.h>
#include "test_harness.h"

#define TP_EINVAL (-22)
#define TP_ENOENT (-2)
#define TP_EPERM (-3)
#define TP_ENOSPC (-28)

static void test_tm_rtc_init(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_EQ(tm.rtc_initialized, 0U);
    ZD_CHECK_EQ(zd_tp_rtc_init(&tm, 0, 0), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_rtc_init(&tm, 1700000000ULL, 2), TP_EINVAL);
    ZD_CHECK_OK(zd_tp_rtc_init(&tm, 1700000000ULL, 1));
    ZD_CHECK_EQ(tm.rtc_initialized, 1U);
    ZD_CHECK_EQ(tm.rtc_bcd_checked, 1U);
    ZD_CHECK_EQ(zd_tp_wallclock(&tm), 1700000000ULL);
    ZD_CHECK_EQ(zd_tp_monotonic(&tm), 1700000000ULL * 1000000000ULL);
}

static void test_tm_timezone_storage(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_EQ(zd_tp_timezone_offset(&tm), 0);
    ZD_CHECK_OK(zd_tp_timezone_set(&tm, "Asia/Kolkata", 330));
    ZD_CHECK_EQ(zd_tp_timezone_offset(&tm), 330);
    ZD_CHECK_EQ(tm.timezone_set, 1U);
    ZD_CHECK(zd_tp_timezone_name(&tm)[0] == 'A');
    ZD_CHECK_EQ(zd_tp_timezone_set(&tm, "", 0), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_timezone_set(&tm, "Bad/Zone", 15 * 60 + 1), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_timezone_set(&tm, 0, 0), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_timezone_offset(&tm), 330); /* unchanged on refusal */
}

static void test_tm_dst_rules(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_EQ(zd_tp_dst_active(&tm, 7, 1), 0);
    ZD_CHECK_EQ(zd_tp_dst_add(&tm, "US", 0, 1, 11, 1, 60), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_dst_add(&tm, "US", 3, 0, 11, 1, 60), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_dst_add(&tm, "US", 3, 10, 11, 3, 0), TP_EINVAL);
    ZD_CHECK_OK(zd_tp_dst_add(&tm, "US", 3, 10, 11, 3, 60));
    ZD_CHECK_EQ(tm.dst_count, 1U);
    ZD_CHECK_EQ(zd_tp_dst_active(&tm, 1, 15), 0);
    ZD_CHECK_EQ(zd_tp_dst_active(&tm, 7, 1), 1);
    ZD_CHECK_EQ(zd_tp_dst_active(&tm, 11, 3), 0);
    ZD_CHECK_EQ(zd_tp_dst_active(&tm, 13, 1), 0); /* invalid month */
    /* A northern-hemisphere rule (US) is also tested in June via a second
     * check, then a southern-hemisphere rule wrapping the new year is added
     * alongside: create a fresh state so the rules are evaluated alone. */
    {
        struct zd_tp au;
        zd_tp_init(&au);
        /* The US rule: March 10 to November 3. June is inside it, January
         * is outside it. */
        zd_tp_dst_add(&au, "US", 3, 10, 11, 3, 60);
        ZD_CHECK_EQ(zd_tp_dst_active(&au, 6, 15), 1);
        ZD_CHECK_EQ(zd_tp_dst_active(&au, 1, 15), 0);
        zd_tp_init(&au);
        /* Southern-hemisphere rule wraps the new year: October to April. */
        zd_tp_dst_add(&au, "AU", 10, 1, 4, 1, 60);
        ZD_CHECK_EQ(zd_tp_dst_active(&au, 1, 15), 1);
        ZD_CHECK_EQ(zd_tp_dst_active(&au, 6, 15), 0);
    }
    while (tm.dst_count < ZD_TP_MAX_DST)
        ZD_CHECK_OK(zd_tp_dst_add(&tm, "X", 3, 1, 10, 1, 30));
    ZD_CHECK_EQ(zd_tp_dst_add(&tm, "Y", 3, 1, 10, 1, 30), TP_ENOSPC);
}

static void test_tm_ntp_policy(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_OK(zd_tp_rtc_init(&tm, 1700000000ULL, 0));
    ZD_CHECK_EQ(zd_tp_ntp_configure(&tm, "", 1), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_ntp_configure(&tm, 0, 1), TP_EINVAL);
    ZD_CHECK_OK(zd_tp_ntp_configure(&tm, "time.zeroos.example", 1));
    ZD_CHECK_EQ(tm.ntp_enabled, 1U);
    /* A small step is accepted. */
    ZD_CHECK_OK(zd_tp_clock_adjust(&tm, 30, 0));
    ZD_CHECK_EQ(zd_tp_wall_adjustment(&tm), 30);
    ZD_CHECK_EQ(zd_tp_wallclock(&tm), 1700000030ULL);
    /* An unforced step beyond the limit is refused so a bad source cannot
     * jump the clock arbitrarily. */
    ZD_CHECK_EQ(zd_tp_clock_adjust(&tm, (int64_t)ZD_TP_MAX_STEP_S + 1, 0),
                TP_EPERM);
    ZD_CHECK_EQ(tm.ntp_slew_refusals, 1U);
    ZD_CHECK_EQ(zd_tp_wall_adjustment(&tm), 30);
    /* A forced large step is applied. */
    ZD_CHECK_OK(zd_tp_clock_adjust(&tm, 3600, 1));
    ZD_CHECK_EQ(zd_tp_wall_adjustment(&tm), 3630);
    ZD_CHECK_EQ(zd_tp_clock_adjust(&tm, 0, 0), TP_EINVAL);
    ZD_CHECK_EQ(tm.ntp_steps, 2U);
}

static void test_tm_clock_adjust_keeps_timers(void) {
    struct zd_tp tm;
    uint64_t mono_before, deadline;
    zd_tp_init(&tm);
    ZD_CHECK_OK(zd_tp_rtc_init(&tm, 1700000000ULL, 0));
    mono_before = zd_tp_monotonic(&tm);
    deadline = zd_tp_timer_deadline(mono_before, 5000000ULL);
    /* Adjust the wall clock drastically; the monotonic clock and timer
     * deadline are untouched. */
    ZD_CHECK_OK(zd_tp_clock_adjust(&tm, -3610, 1));
    ZD_CHECK_EQ(zd_tp_monotonic(&tm), mono_before);
    ZD_CHECK_EQ(zd_tp_timer_deadline(zd_tp_monotonic(&tm), 5000000ULL),
                deadline);
    ZD_CHECK_EQ(zd_tp_wallclock(&tm), 1700000000ULL - 3610ULL);
    ZD_CHECK_EQ(zd_tp_timer_deadline(UINT64_MAX - 10ULL, 100ULL), UINT64_MAX);
}

static void test_tm_locale_fallback(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK(zd_tp_locale(&tm)[0] == 'e'); /* neutral default en-US */
    ZD_CHECK_OK(zd_tp_locale_set(&tm, "hi-IN"));
    ZD_CHECK(zd_tp_locale(&tm)[0] == 'h');
    ZD_CHECK_EQ(zd_tp_locale_fallbacks(&tm), 0U);
    /* An unsupported locale falls back to the default and is counted. */
    ZD_CHECK_OK(zd_tp_locale_set(&tm, "xx-YY"));
    ZD_CHECK(zd_tp_locale(&tm)[0] == 'e');
    ZD_CHECK_EQ(zd_tp_locale_fallbacks(&tm), 1U);
    ZD_CHECK_EQ(zd_tp_locale_set(&tm, ""), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_locale_set(&tm, 0), TP_EINVAL);
}

static void test_tm_utf8_validation(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_OK(zd_tp_utf8_validate(&tm, "hello", 5));
    ZD_CHECK_OK(zd_tp_utf8_validate(&tm, "\xE2\x82\xAC", 3)); /* euro sign */
    ZD_CHECK_OK(zd_tp_utf8_validate(&tm, "\xF0\x9F\x98\x80", 4)); /* emoji */
    ZD_CHECK_EQ(tm.stats.utf8_checked, 3U);
    /* Overlong, surrogate, out-of-range and truncated sequences are refused. */
    ZD_CHECK_EQ(zd_tp_utf8_validate(&tm, "\xC0\xAF", 2), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_utf8_validate(&tm, "\xED\xA0\x80", 3), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_utf8_validate(&tm, "\xF4\x90\x80\x80", 4), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_utf8_validate(&tm, "\xE2\x82", 2), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_utf8_validate(&tm, "\x80", 1), TP_EINVAL);
    ZD_CHECK_EQ(tm.stats.utf8_rejected, 5U);
}

static void test_tm_rtl_text(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, "hello"), ZD_TP_DIR_LTR);
    /* Arabic "مرحبا" and Hebrew "שלום" are RTL. */
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8"
                                           "\xD8\xA7"),
                ZD_TP_DIR_RTL);
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"),
                ZD_TP_DIR_RTL);
    ZD_CHECK(tm.stats.rtl_detections >= 2U);
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, ""), ZD_TP_DIR_NONE);
}

static void test_tm_mixed_script_text(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    /* Latin + Arabic is mixed script. */
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, "hi \xD9\x85\xD8\xB1"),
                ZD_TP_DIR_MIXED);
    ZD_CHECK_EQ(tm.stats.mixed_script_detections, 1U);
    /* Latin + Cyrillic is mixed script too. */
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, "ok \xD0\xBF\xD1\x80\xD0\xB8"),
                ZD_TP_DIR_MIXED);
    ZD_CHECK_EQ(tm.stats.mixed_script_detections, 2U);
    /* A pure Devanagari word is LTR. */
    ZD_CHECK_EQ(zd_tp_text_direction(&tm, "\xE0\xA4\xA8\xE0\xA4\xAE\xE0\xA4"
                                           "\xB8\xE0\xA5\x8D\xE0\xA4\xA4"
                                           "\xE0\xA5\x87"),
                ZD_TP_DIR_LTR);
    ZD_CHECK_EQ(zd_tp_script_mask(&tm, "abc"),
                (uint32_t)ZD_TP_SCRIPT_LATIN);
}

static void test_tm_unicode_normalization(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    /* Precomposed NFC text passes. */
    ZD_CHECK_EQ(zd_tp_normalize_check(&tm, "cafe"), 0);
    ZD_CHECK_EQ(tm.non_nfc_flags, 0U);
    /* e + combining acute (U+0301) is a decomposed sequence and is flagged. */
    ZD_CHECK_EQ(zd_tp_normalize_check(&tm, "e\xCC\x81"), 1);
    ZD_CHECK(tm.non_nfc_flags >= 1U);
    ZD_CHECK_EQ(zd_tp_normalize_check(&tm, 0), TP_EINVAL);
}

static void test_tm_font_fallback(void) {
    struct zd_tp tm;
    zd_tp_init(&tm);
    ZD_CHECK_EQ(zd_tp_font_for_codepoint(&tm, 'a'), (uint32_t)ZD_TP_MAX_FONTS);
    ZD_CHECK_OK(zd_tp_font_add(&tm, "ZeroSans", 0x20, 0x7E));
    ZD_CHECK_OK(zd_tp_font_add(&tm, "ZeroCJK", 0x4E00, 0x9FFF));
    ZD_CHECK_EQ(tm.font_count, 2U);
    /* A Latin character resolves to the first font without a fallback. */
    ZD_CHECK_EQ(zd_tp_font_for_codepoint(&tm, 'a'), 0U);
    ZD_CHECK_EQ(tm.font_fallback_hits, 0U);
    /* A CJK character is not in the first font and falls back to the second. */
    ZD_CHECK_EQ(zd_tp_font_for_codepoint(&tm, 0x4E2D), 1U);
    ZD_CHECK_EQ(tm.font_fallback_hits, 1U);
    /* A code point no font covers returns "none" so a tofu box is shown. */
    ZD_CHECK_EQ(zd_tp_font_for_codepoint(&tm, 0x10FFFD),
                (uint32_t)ZD_TP_MAX_FONTS);
    ZD_CHECK_EQ(zd_tp_font_add(&tm, "Bad", 10, 5), TP_EINVAL);
    ZD_CHECK_EQ(zd_tp_font_add(&tm, "", 0, 10), TP_EINVAL);
}

static void test_tm_keyboard_layouts(void) {
    struct zd_tp tm;
    const char *us = "1234567890abcdefghijklmnopqrstuvwxyz,.;'[]"; /* 47 */
    char keys[49];
    uint32_t i;
    zd_tp_init(&tm);
    for (i = 0; i < 48U; ++i)
        keys[i] = (char)('a' + (i % 26U));
    keys[48] = 0;
    (void)us;
    ZD_CHECK_EQ(zd_tp_key_translate(&tm, 0, 0), 0); /* no layout yet */
    ZD_CHECK_EQ(zd_tp_keymap_add(&tm, "us", "short"), TP_EINVAL);
    ZD_CHECK_OK(zd_tp_keymap_add(&tm, "us", keys));
    ZD_CHECK_OK(zd_tp_keymap_add(&tm, "de", keys));
    ZD_CHECK_EQ(tm.keymap_count, 2U);
    ZD_CHECK_OK(zd_tp_keymap_select(&tm, "de"));
    ZD_CHECK_EQ(tm.active_keymap, 1U);
    ZD_CHECK_EQ(zd_tp_keymap_select(&tm, "fr"), TP_ENOENT);
    ZD_CHECK_EQ(zd_tp_key_translate(&tm, 25, 0), 'z');
    ZD_CHECK_EQ(zd_tp_key_translate(&tm, 25, 1), 'Z');
    ZD_CHECK(tm.stats.key_translations >= 2U);
    ZD_CHECK_EQ(zd_tp_key_translate(&tm, 64, 0), 0); /* out of range */
    while (tm.keymap_count < ZD_TP_MAX_KEYMAPS)
        ZD_CHECK_OK(zd_tp_keymap_add(&tm, "x", keys));
    ZD_CHECK_EQ(zd_tp_keymap_add(&tm, "y", keys), TP_ENOSPC);
}

void zd_test_timepolicy_suite(void) {
    ZD_RUN(test_tm_rtc_init);
    ZD_RUN(test_tm_timezone_storage);
    ZD_RUN(test_tm_dst_rules);
    ZD_RUN(test_tm_ntp_policy);
    ZD_RUN(test_tm_clock_adjust_keeps_timers);
    ZD_RUN(test_tm_locale_fallback);
    ZD_RUN(test_tm_utf8_validation);
    ZD_RUN(test_tm_rtl_text);
    ZD_RUN(test_tm_mixed_script_text);
    ZD_RUN(test_tm_unicode_normalization);
    ZD_RUN(test_tm_font_fallback);
    ZD_RUN(test_tm_keyboard_layouts);
}
