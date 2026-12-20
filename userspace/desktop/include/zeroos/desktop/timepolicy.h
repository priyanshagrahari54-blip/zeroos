/* ZEROOS Time, Calendar and Locale Policy (Section I).
 *
 * Closes the TIME / CALENDAR / LOCALE gap: RTC initialization, timezone
 * storage, daylight-saving rules, NTP synchronisation policy, keeping timers
 * safe across clock adjustment, locale fallback, Unicode normalization
 * expectations, malformed UTF-8, RTL text, mixed-script text, font fallback
 * and keyboard layouts.
 * Freestanding, fixed capacity, no heap.
 * Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_TIMEPOLICY_H
#define ZEROOS_DESKTOP_TIMEPOLICY_H

#include <stdint.h>

#define ZD_TP_NAME_CAP 32
#define ZD_TP_MAX_DST 4
#define ZD_TP_MAX_LOCALES 6
#define ZD_TP_MAX_FONTS 5
#define ZD_TP_MAX_KEYMAPS 4
#define ZD_TP_SLEW_LIMIT_S 5
#define ZD_TP_MAX_STEP_S (24ULL * 3600ULL)

enum zd_tp_text_dir {
    ZD_TP_DIR_NONE = 0,
    ZD_TP_DIR_LTR,
    ZD_TP_DIR_RTL,
    ZD_TP_DIR_MIXED
};

enum zd_tp_script_bit {
    ZD_TP_SCRIPT_LATIN = 1U << 0,
    ZD_TP_SCRIPT_CYRILLIC = 1U << 1,
    ZD_TP_SCRIPT_ARABIC = 1U << 2,
    ZD_TP_SCRIPT_HEBREW = 1U << 3,
    ZD_TP_SCRIPT_CJK = 1U << 4,
    ZD_TP_SCRIPT_DEVANAGARI = 1U << 5
};

struct zd_tp_dst_rule {
    char name[ZD_TP_NAME_CAP];
    uint32_t start_month;
    uint32_t start_day;
    uint32_t end_month;
    uint32_t end_day;
    uint32_t offset_minutes;
    uint8_t in_use;
};

struct zd_tp_font_entry {
    char name[ZD_TP_NAME_CAP];
    uint32_t first_codepoint;
    uint32_t last_codepoint;
    uint32_t fallback_order;
    uint8_t in_use;
};

struct zd_tp_keymap {
    char name[ZD_TP_NAME_CAP];
    char keys[48]; /* printable ASCII produced for scancode 0..47 unshifted */
    uint8_t in_use;
};

struct zd_tp {
    /* RTC and wall clock */
    uint64_t rtc_epoch_seconds;
    uint32_t rtc_initialized;
    uint32_t rtc_bcd_checked;
    /* Timezone storage */
    char timezone_name[ZD_TP_NAME_CAP];
    int32_t timezone_offset_minutes;
    uint8_t timezone_set;
    /* Daylight saving rules */
    struct zd_tp_dst_rule dst[ZD_TP_MAX_DST];
    uint32_t dst_count;
    /* NTP / synchronisation */
    char ntp_server[ZD_TP_NAME_CAP];
    uint8_t ntp_enabled;
    uint32_t ntp_steps;
    uint32_t ntp_slew_refusals;
    uint64_t ntp_last_step_s;
    /* Monotonic clock kept independent of wall-clock adjustment */
    uint64_t monotonic_ns;
    int64_t wall_adjust_seconds;
    /* Locale */
    char locale[ZD_TP_NAME_CAP];
    uint32_t locale_fallbacks;
    /* Fonts */
    struct zd_tp_font_entry fonts[ZD_TP_MAX_FONTS];
    uint32_t font_count;
    uint32_t font_fallback_hits;
    /* Keyboard layouts */
    struct zd_tp_keymap keymaps[ZD_TP_MAX_KEYMAPS];
    uint32_t keymap_count;
    uint32_t active_keymap;
    uint32_t non_nfc_flags;
    struct {
        uint32_t utf8_checked;
        uint32_t utf8_rejected;
        uint32_t rtl_detections;
        uint32_t mixed_script_detections;
        uint32_t key_translations;
    } stats;
};

void zd_tp_init(struct zd_tp *tm);

/* RTC */
int zd_tp_rtc_init(struct zd_tp *tm, uint64_t epoch_seconds, uint32_t bcd);
uint64_t zd_tp_wallclock(const struct zd_tp *tm);
uint64_t zd_tp_monotonic(const struct zd_tp *tm);

/* Timezone */
int zd_tp_timezone_set(struct zd_tp *tm, const char *name, int32_t offset_min);
int32_t zd_tp_timezone_offset(const struct zd_tp *tm);
const char *zd_tp_timezone_name(const struct zd_tp *tm);

/* DST */
int zd_tp_dst_add(struct zd_tp *tm, const char *name, uint32_t start_month,
                  uint32_t start_day, uint32_t end_month, uint32_t end_day,
                  uint32_t offset_minutes);
int zd_tp_dst_active(const struct zd_tp *tm, uint32_t month, uint32_t day);

/* NTP / clock adjustment */
int zd_tp_ntp_configure(struct zd_tp *tm, const char *server, int enabled);
int zd_tp_clock_adjust(struct zd_tp *tm, int64_t step_seconds, int force);
int64_t zd_tp_wall_adjustment(const struct zd_tp *tm);
uint64_t zd_tp_timer_deadline(uint64_t monotonic_now_ns, uint64_t delay_ns);

/* Locale fallback */
int zd_tp_locale_set(struct zd_tp *tm, const char *locale);
const char *zd_tp_locale(const struct zd_tp *tm);
uint32_t zd_tp_locale_fallbacks(const struct zd_tp *tm);

/* Unicode and text */
int zd_tp_utf8_validate(const struct zd_tp *tm, const char *text,
                        uint32_t len);
int zd_tp_normalize_check(struct zd_tp *tm, const char *text);
enum zd_tp_text_dir zd_tp_text_direction(struct zd_tp *tm, const char *text);
uint32_t zd_tp_script_mask(struct zd_tp *tm, const char *text);

/* Fonts and keyboard layouts */
int zd_tp_font_add(struct zd_tp *tm, const char *name, uint32_t first_cp,
                   uint32_t last_cp);
uint32_t zd_tp_font_for_codepoint(struct zd_tp *tm, uint32_t codepoint);
int zd_tp_keymap_add(struct zd_tp *tm, const char *name, const char *keys);
int zd_tp_keymap_select(struct zd_tp *tm, const char *name);
char zd_tp_key_translate(struct zd_tp *tm, uint32_t scancode, int shifted);

#endif /* ZEROOS_DESKTOP_TIMEPOLICY_H */
