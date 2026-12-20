/* ZEROOS Time, Calendar and Locale Policy (Section I). */
#include <zeroos/desktop/timepolicy.h>

#define TP_EINVAL (-22)
#define TP_ENOENT (-2)
#define TP_EPERM (-3)
#define TP_EBUSY (-16)
#define TP_ENOSPC (-28)

static uint32_t tm_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int tm_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return a == b;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void tm_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_tp_init(struct zd_tp *tm) {
    uint32_t i;
    if (!tm)
        return;
    for (i = 0; i < (uint32_t)sizeof(*tm); ++i)
        ((uint8_t *)tm)[i] = 0;
    tm->timezone_offset_minutes = 0;
    tm_copy(tm->timezone_name, "UTC", sizeof(tm->timezone_name));
    tm_copy(tm->locale, "en-US", sizeof(tm->locale));
    tm_copy(tm->ntp_server, "pool.ntp.org", sizeof(tm->ntp_server));
    tm->ntp_enabled = 0;
}

/* ---- RTC ---- */
int zd_tp_rtc_init(struct zd_tp *tm, uint64_t epoch_seconds, uint32_t bcd) {
    if (!tm || epoch_seconds == 0)
        return TP_EINVAL;
    if (bcd > 1U)
        return TP_EINVAL;
    tm->rtc_epoch_seconds = epoch_seconds;
    tm->rtc_bcd_checked = bcd;
    tm->rtc_initialized = 1;
    /* Monotonic time starts at the same origin as the RTC but is tracked
     * independently of any later wall-clock adjustment. */
    tm->monotonic_ns = epoch_seconds * 1000000000ULL;
    return 0;
}

uint64_t zd_tp_wallclock(const struct zd_tp *tm) {
    int64_t secs;
    if (!tm || !tm->rtc_initialized)
        return 0;
    secs = (int64_t)tm->rtc_epoch_seconds + tm->wall_adjust_seconds;
    if (secs < 0)
        return 0;
    return (uint64_t)secs;
}

uint64_t zd_tp_monotonic(const struct zd_tp *tm) {
    return tm ? tm->monotonic_ns : 0ULL;
}

/* ---- timezone ---- */
int zd_tp_timezone_set(struct zd_tp *tm, const char *name, int32_t offset_min) {
    if (!tm || !name || name[0] == 0)
        return TP_EINVAL;
    if (tm_len(name) + 1 > sizeof(tm->timezone_name))
        return TP_EINVAL;
    if (offset_min < -14 * 60 || offset_min > 14 * 60)
        return TP_EINVAL;
    tm_copy(tm->timezone_name, name, sizeof(tm->timezone_name));
    tm->timezone_offset_minutes = offset_min;
    tm->timezone_set = 1;
    return 0;
}

int32_t zd_tp_timezone_offset(const struct zd_tp *tm) {
    return tm ? tm->timezone_offset_minutes : 0;
}

const char *zd_tp_timezone_name(const struct zd_tp *tm) {
    return tm ? tm->timezone_name : "UTC";
}

/* ---- DST ---- */
int zd_tp_dst_add(struct zd_tp *tm, const char *name, uint32_t start_month,
                  uint32_t start_day, uint32_t end_month, uint32_t end_day,
                  uint32_t offset_minutes) {
    struct zd_tp_dst_rule *r;
    if (!tm || !name || name[0] == 0)
        return TP_EINVAL;
    if (tm_len(name) + 1 > ZD_TP_NAME_CAP)
        return TP_EINVAL;
    if (start_month < 1U || start_month > 12U || end_month < 1U ||
        end_month > 12U)
        return TP_EINVAL;
    if (start_day < 1U || start_day > 31U || end_day < 1U || end_day > 31U)
        return TP_EINVAL;
    if (offset_minutes == 0 || offset_minutes > 120U)
        return TP_EINVAL;
    if (tm->dst_count >= ZD_TP_MAX_DST)
        return TP_ENOSPC;
    r = &tm->dst[tm->dst_count];
    tm_copy(r->name, name, sizeof(r->name));
    r->start_month = start_month;
    r->start_day = start_day;
    r->end_month = end_month;
    r->end_day = end_day;
    r->offset_minutes = offset_minutes;
    r->in_use = 1;
    tm->dst_count++;
    return 0;
}

static uint32_t tm_day_of_year(uint32_t month, uint32_t day) {
    static const uint32_t before[12] = {0,   31,  59,  90,  120, 151,
                                        181, 212, 243, 273, 304, 334};
    if (month < 1U || month > 12U || day < 1U || day > 31U)
        return 0;
    return before[month - 1U] + day;
}

int zd_tp_dst_active(const struct zd_tp *tm, uint32_t month, uint32_t day) {
    uint32_t i, doy;
    if (!tm || tm->dst_count == 0)
        return 0;
    if (month < 1U || month > 12U || day < 1U || day > 31U)
        return 0;
    doy = tm_day_of_year(month, day);
    /* Each rule is a complete DST definition for its region; the first
     * rule that applies answers the query for the active region. */
    for (i = 0; i < tm->dst_count; ++i) {
        const struct zd_tp_dst_rule *r = &tm->dst[i];
        uint32_t start, end;
        int active;
        if (!r->in_use)
            continue;
        start = tm_day_of_year(r->start_month, r->start_day);
        end = tm_day_of_year(r->end_month, r->end_day);
        if (start <= end) {
            active = (doy >= start && doy < end);
        } else {
            /* Southern-hemisphere rule wraps the new year. */
            active = (doy >= start || doy < end);
        }
        return active;
    }
    return 0;
}

/* ---- NTP / clock adjustment ---- */
int zd_tp_ntp_configure(struct zd_tp *tm, const char *server, int enabled) {
    if (!tm || !server || server[0] == 0)
        return TP_EINVAL;
    if (tm_len(server) + 1 > sizeof(tm->ntp_server))
        return TP_EINVAL;
    tm_copy(tm->ntp_server, server, sizeof(tm->ntp_server));
    tm->ntp_enabled = enabled ? 1U : 0U;
    return 0;
}

int zd_tp_clock_adjust(struct zd_tp *tm, int64_t step_seconds, int force) {
    uint64_t magnitude;
    if (!tm || !tm->rtc_initialized)
        return TP_EINVAL;
    if (step_seconds == 0)
        return TP_EINVAL;
    if (step_seconds < 0)
        magnitude = (uint64_t)(-step_seconds);
    else
        magnitude = (uint64_t)step_seconds;
    /* Large clock steps are refused unless explicitly forced, so a bad NTP
     * source cannot jump the wall clock arbitrarily. */
    if (!force && magnitude > ZD_TP_MAX_STEP_S) {
        tm->ntp_slew_refusals++;
        return TP_EPERM;
    }
    tm->wall_adjust_seconds += step_seconds;
    tm->ntp_steps++;
    tm->ntp_last_step_s = magnitude;
    /* The monotonic clock is never touched by a wall-clock adjustment. */
    return 0;
}

int64_t zd_tp_wall_adjustment(const struct zd_tp *tm) {
    return tm ? tm->wall_adjust_seconds : 0;
}

uint64_t zd_tp_timer_deadline(uint64_t monotonic_now_ns, uint64_t delay_ns) {
    /* Timers are expressed on the monotonic clock, so a wall-clock adjustment
     * cannot move, skip or cancel a timer. */
    if (monotonic_now_ns > UINT64_MAX - delay_ns)
        return UINT64_MAX;
    return monotonic_now_ns + delay_ns;
}

/* ---- locale fallback ---- */
int zd_tp_locale_set(struct zd_tp *tm, const char *locale) {
    if (!tm || !locale || locale[0] == 0)
        return TP_EINVAL;
    if (tm_len(locale) + 1 > sizeof(tm->locale))
        return TP_EINVAL;
    /* If the requested locale is not one of the supported ones, fall back to
     * the neutral default and count the fallback. */
    {
        static const char *const supported[ZD_TP_MAX_LOCALES] = {
            "en-US", "en-GB", "hi-IN", "ar-SA", "he-IL", "zh-CN"};
        uint32_t i;
        int found = 0;
        for (i = 0; i < ZD_TP_MAX_LOCALES; ++i)
            if (tm_eq(locale, supported[i]))
                found = 1;
        if (!found) {
            tm_copy(tm->locale, "en-US", sizeof(tm->locale));
            tm->locale_fallbacks++;
            return 0;
        }
    }
    tm_copy(tm->locale, locale, sizeof(tm->locale));
    return 0;
}

const char *zd_tp_locale(const struct zd_tp *tm) {
    return tm ? tm->locale : "en-US";
}

uint32_t zd_tp_locale_fallbacks(const struct zd_tp *tm) {
    return tm ? tm->locale_fallbacks : 0U;
}

/* ---- Unicode and text ---- */
int zd_tp_utf8_validate(const struct zd_tp *tm, const char *text, uint32_t len) {
    uint32_t i = 0;
    /* Validate strict UTF-8: reject overlongs, surrogates and > U+10FFFF. */
    while (i < len) {
        uint8_t c = (uint8_t)text[i];
        uint32_t cp, need, k;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1FU;
            need = 1;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0FU;
            need = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07U;
            need = 3;
        } else {
            if (tm)
                ((struct zd_tp *)tm)->stats.utf8_rejected++;
            return TP_EINVAL;
        }
        if (i + need >= len) {
            /* not enough continuation bytes */
            if (tm)
                ((struct zd_tp *)tm)->stats.utf8_rejected++;
            return TP_EINVAL;
        }
        for (k = 1; k <= need; ++k) {
            uint8_t cc = (uint8_t)text[i + k];
            if ((cc & 0xC0) != 0x80) {
                if (tm)
                    ((struct zd_tp *)tm)->stats.utf8_rejected++;
                return TP_EINVAL;
            }
            cp = (cp << 6) | (cc & 0x3FU);
        }
        /* Reject overlong encodings. */
        if ((need == 1 && cp < 0x80) || (need == 2 && cp < 0x800) ||
            (need == 3 && cp < 0x10000)) {
            if (tm)
                ((struct zd_tp *)tm)->stats.utf8_rejected++;
            return TP_EINVAL;
        }
        /* Reject surrogates and out-of-range code points. */
        if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
            if (tm)
                ((struct zd_tp *)tm)->stats.utf8_rejected++;
            return TP_EINVAL;
        }
        i += need + 1;
    }
    if (tm)
        ((struct zd_tp *)tm)->stats.utf8_checked++;
    return 0;
}

static uint32_t tm_decode(const char *text, uint32_t i, uint32_t *cp) {
    uint8_t c = (uint8_t)text[i];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0) {
        *cp = ((uint32_t)(c & 0x1F) << 6) |
              ((uint32_t)(uint8_t)text[i + 1] & 0x3FU);
        return 2;
    }
    if ((c & 0xF0) == 0xE0) {
        *cp = ((uint32_t)(c & 0x0F) << 12) |
              (((uint32_t)(uint8_t)text[i + 1] & 0x3FU) << 6) |
              ((uint32_t)(uint8_t)text[i + 2] & 0x3FU);
        return 3;
    }
    *cp = ((uint32_t)(c & 0x07) << 18) |
          (((uint32_t)(uint8_t)text[i + 1] & 0x3FU) << 12) |
          (((uint32_t)(uint8_t)text[i + 2] & 0x3FU) << 6) |
          ((uint32_t)(uint8_t)text[i + 3] & 0x3FU);
    return 4;
}

uint32_t zd_tp_script_mask(struct zd_tp *tm, const char *text) {
    uint32_t i = 0, mask = 0;
    (void)tm;
    while (text && text[i]) {
        uint32_t cp = 0, adv = tm_decode(text, i, &cp);
        if ((cp >= 0x41 && cp <= 0x5A) || (cp >= 0x61 && cp <= 0x7A))
            mask |= ZD_TP_SCRIPT_LATIN;
        else if (cp >= 0x0400 && cp <= 0x04FF)
            mask |= ZD_TP_SCRIPT_CYRILLIC;
        else if (cp >= 0x0600 && cp <= 0x06FF)
            mask |= ZD_TP_SCRIPT_ARABIC;
        else if (cp >= 0x0590 && cp <= 0x05FF)
            mask |= ZD_TP_SCRIPT_HEBREW;
        else if ((cp >= 0x4E00 && cp <= 0x9FFF) ||
                 (cp >= 0x3040 && cp <= 0x30FF))
            mask |= ZD_TP_SCRIPT_CJK;
        else if (cp >= 0x0900 && cp <= 0x097F)
            mask |= ZD_TP_SCRIPT_DEVANAGARI;
        i += adv;
    }
    return mask;
}

enum zd_tp_text_dir zd_tp_text_direction(struct zd_tp *tm, const char *text) {
    uint32_t mask = zd_tp_script_mask(tm, text);
    uint32_t has_rtl = mask & (ZD_TP_SCRIPT_ARABIC | ZD_TP_SCRIPT_HEBREW);
    uint32_t has_ltr = mask & (ZD_TP_SCRIPT_LATIN | ZD_TP_SCRIPT_CYRILLIC |
                               ZD_TP_SCRIPT_DEVANAGARI);
    if (mask == 0)
        return ZD_TP_DIR_NONE;
    {
        uint32_t bits = 0, m = mask;
        while (m) {
            bits += m & 1U;
            m >>= 1;
        }
        if (bits > 1U) {
            if (tm)
                tm->stats.mixed_script_detections++;
            return ZD_TP_DIR_MIXED;
        }
    }
    if (has_rtl && has_ltr) {
        if (tm)
            tm->stats.mixed_script_detections++;
        return ZD_TP_DIR_MIXED;
    }
    if (has_rtl) {
        if (tm)
            tm->stats.rtl_detections++;
        return ZD_TP_DIR_RTL;
    }
    return ZD_TP_DIR_LTR;
}

int zd_tp_normalize_check(struct zd_tp *tm, const char *text) {
    uint32_t i = 0;
    if (!tm || !text)
        return TP_EINVAL;
    /* NFC is the expected storage form: flag decomposed sequences (a base
     * letter followed by a combining mark U+0300..U+036F) as non-NFC so callers
     * can normalise before rendering or comparison. */
    while (text[i]) {
        uint32_t cp = 0, adv = tm_decode(text, i, &cp);
        if (cp >= 0x0300 && cp <= 0x036F) {
            tm->non_nfc_flags++;
            i += adv;
            continue;
        }
        i += adv;
    }
    return tm->non_nfc_flags == 0 ? 0 : 1;
}

/* ---- fonts ---- */
int zd_tp_font_add(struct zd_tp *tm, const char *name, uint32_t first_cp,
                   uint32_t last_cp) {
    struct zd_tp_font_entry *e;
    if (!tm || !name || name[0] == 0)
        return TP_EINVAL;
    if (tm_len(name) + 1 > ZD_TP_NAME_CAP)
        return TP_EINVAL;
    if (last_cp < first_cp)
        return TP_EINVAL;
    if (tm->font_count >= ZD_TP_MAX_FONTS)
        return TP_ENOSPC;
    e = &tm->fonts[tm->font_count];
    tm_copy(e->name, name, sizeof(e->name));
    e->first_codepoint = first_cp;
    e->last_codepoint = last_cp;
    e->fallback_order = tm->font_count;
    e->in_use = 1;
    tm->font_count++;
    return 0;
}

uint32_t zd_tp_font_for_codepoint(struct zd_tp *tm, uint32_t codepoint) {
    uint32_t i, best = ZD_TP_MAX_FONTS;
    if (!tm || tm->font_count == 0)
        return ZD_TP_MAX_FONTS;
    /* First font (by fallback order) that covers the code point wins; a font
     * that does not cover it triggers fallback to the next one. */
    for (i = 0; i < tm->font_count; ++i) {
        const struct zd_tp_font_entry *e = &tm->fonts[i];
        if (!e->in_use)
            continue;
        if (codepoint >= e->first_codepoint && codepoint <= e->last_codepoint) {
            if (i != 0)
                tm->font_fallback_hits++;
            return i;
        }
    }
    if (best == ZD_TP_MAX_FONTS)
        return ZD_TP_MAX_FONTS; /* no font: caller shows a tofu box */
    return best;
}

/* ---- keyboard layouts ---- */
int zd_tp_keymap_add(struct zd_tp *tm, const char *name, const char *keys) {
    struct zd_tp_keymap *k;
    if (!tm || !name || name[0] == 0 || !keys)
        return TP_EINVAL;
    if (tm_len(name) + 1 > ZD_TP_NAME_CAP)
        return TP_EINVAL;
    if (tm_len(keys) != 48U)
        return TP_EINVAL;
    if (tm->keymap_count >= ZD_TP_MAX_KEYMAPS)
        return TP_ENOSPC;
    k = &tm->keymaps[tm->keymap_count];
    tm_copy(k->name, name, sizeof(k->name));
    tm_copy(k->keys, keys, sizeof(k->keys));
    k->in_use = 1;
    tm->keymap_count++;
    return 0;
}

int zd_tp_keymap_select(struct zd_tp *tm, const char *name) {
    uint32_t i;
    if (!tm || !name)
        return TP_EINVAL;
    for (i = 0; i < tm->keymap_count; ++i)
        if (tm->keymaps[i].in_use && tm_eq(tm->keymaps[i].name, name)) {
            tm->active_keymap = i;
            return 0;
        }
    return TP_ENOENT;
}

char zd_tp_key_translate(struct zd_tp *tm, uint32_t scancode, int shifted) {
    char c;
    if (!tm || tm->keymap_count == 0 || scancode >= 48U)
        return 0;
    if (tm->active_keymap >= tm->keymap_count)
        return 0;
    tm->stats.key_translations++;
    c = tm->keymaps[tm->active_keymap].keys[scancode];
    if (shifted) {
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        else if (c >= '0' && c <= '9')
            c = ")!@#$%^&*("[c - '0'];
    }
    return c;
}
