/* Display / input UX policy core.  See ux.h. */
#include <zeroos/desktop/ux.h>

#define UX_COLOR_BG_NORMAL 0xFF101820U
#define UX_COLOR_BG_CONTRAST 0xFF000000U
#define UX_COLOR_FG_NORMAL 0xFFE6EAF0U
#define UX_COLOR_FG_CONTRAST 0xFFFFFFFFU
#define UX_HIGH_CONTRAST_ANIMATION_DIVISOR 2U

void zd_ux_init(struct zd_ux_policy *policy) {
    uint32_t i;

    if (!policy)
        return;
    policy->cursor.mode = ZD_UX_CURSOR_SOFTWARE;
    policy->cursor.x = 0;
    policy->cursor.y = 0;
    policy->cursor.visible = 1;
    policy->cursor.hardware_supported = 0;
    policy->cursor.fallback_count = 0;
    policy->cursor.rejected_updates = 0;

    policy->repeat.delay_ticks = ZD_UX_REPEAT_DELAY_TICKS;
    policy->repeat.interval_ticks = ZD_UX_REPEAT_INTERVAL_TICKS;
    policy->repeat.active = 0;
    policy->repeat.code = 0;
    policy->repeat.holding = 0;
    policy->repeat.pressed_tick = 0;
    policy->repeat.next_tick = 0;
    policy->repeat.repeats_emitted = 0;

    policy->accel.threshold = ZD_UX_ACCEL_THRESHOLD;
    policy->accel.numerator = ZD_UX_ACCEL_NUMERATOR;
    policy->accel.denominator = ZD_UX_ACCEL_DENOMINATOR;
    policy->accel.max_step = ZD_UX_ACCEL_MAX_STEP;
    policy->accel.enabled = 1;

    policy->keyboard.layout = ZD_UX_LAYOUT_US_QWERTY;
    policy->keyboard.shift = 0;
    policy->keyboard.caps_lock = 0;
    policy->keyboard.ctrl = 0;
    policy->keyboard.alt = 0;
    policy->keyboard.layout_switches = 0;

    policy->clip.format = 0;
    policy->clip.text_len = 0;
    policy->clip.owner = ZD_UX_CLIP_NONE;
    policy->clip.owner_id = 0;
    policy->clip.uri_clippings = 0;
    policy->clip.lifetime_revocations = 0;
    policy->clip.rejected = 0;
    policy->clip.has_selection = 0;
    policy->clip.selection_owner_id = 0;
    policy->clip.selection_changes = 0;

    for (i = 0; i < ZD_UX_MODAL_STACK_MAX; ++i)
        policy->modal.stack[i] = 0;
    policy->modal.depth = 0;
    policy->modal.focus_restores = 0;

    policy->touch.supported = 0;
    policy->touch.max_points = 0;
    policy->touch.active_points = 0;
    policy->touch.rejected = 0;

    policy->focus.last_focused_window = 0;
    policy->focus.last_focused_client = 0;
    policy->focus.restorations = 0;
    policy->focus.fell_back_to_none = 0;

    policy->reduced_motion = 0;
    policy->high_contrast = 0;
}

/* ---- cursor ---- */

enum zd_ux_cursor_mode zd_ux_cursor_resolve(struct zd_ux_policy *policy,
                                            uint32_t hardware_supported) {
    if (!policy)
        return ZD_UX_CURSOR_SOFTWARE;
    policy->cursor.hardware_supported = hardware_supported ? 1U : 0U;
    if (hardware_supported) {
        policy->cursor.mode = ZD_UX_CURSOR_HARDWARE;
    } else {
        if (policy->cursor.mode == ZD_UX_CURSOR_HARDWARE)
            ++policy->cursor.fallback_count;
        policy->cursor.mode = ZD_UX_CURSOR_SOFTWARE;
    }
    return policy->cursor.mode;
}

int zd_ux_cursor_move(struct zd_ux_policy *policy, int32_t x, int32_t y,
                      int32_t width, int32_t height) {
    if (!policy || width <= 0 || height <= 0) {
        if (policy)
            ++policy->cursor.rejected_updates;
        return -22;
    }
    if (x < 0 || y < 0 || x >= width || y >= height) {
        ++policy->cursor.rejected_updates;
        return -22;
    }
    policy->cursor.x = x;
    policy->cursor.y = y;
    return 0;
}

void zd_ux_cursor_set_visible(struct zd_ux_policy *policy, uint32_t visible) {
    if (policy)
        policy->cursor.visible = visible ? 1U : 0U;
}

/* ---- pointer acceleration ---- */

void zd_ux_accel_set(struct zd_ux_policy *policy, uint32_t enabled) {
    if (policy)
        policy->accel.enabled = enabled ? 1U : 0U;
}

int32_t zd_ux_accel_apply_delta(const struct zd_ux_policy *policy,
                                int32_t delta) {
    int64_t value;
    int32_t magnitude;

    if (!policy || delta == 0)
        return delta;
    if (!policy->accel.enabled)
        return delta > policy->accel.max_step ? policy->accel.max_step :
               (delta < -policy->accel.max_step ? -policy->accel.max_step :
                delta);
    magnitude = delta < 0 ? -delta : delta;
    if (magnitude <= policy->accel.threshold) {
        value = delta;
    } else {
        /* Integer scaling above the threshold: (m * num) / den, truncated,
         * clamped to max_step, sign preserved. */
        int64_t scaled = ((int64_t)magnitude * policy->accel.numerator) /
                         policy->accel.denominator;
        if (scaled > policy->accel.max_step)
            scaled = policy->accel.max_step;
        value = delta < 0 ? -scaled : scaled;
    }
    if (value > policy->accel.max_step)
        value = policy->accel.max_step;
    if (value < -policy->accel.max_step)
        value = -policy->accel.max_step;
    return (int32_t)value;
}

/* ---- key repeat ---- */

int zd_ux_key_event(struct zd_ux_policy *policy, uint16_t code, uint32_t down,
                    uint64_t now_tick, uint32_t *out_repeat) {
    if (!policy)
        return -22;
    if (down) {
        policy->repeat.active = 1;
        policy->repeat.code = code;
        policy->repeat.holding = 1;
        policy->repeat.pressed_tick = now_tick;
        policy->repeat.next_tick =
            now_tick + (uint64_t)policy->repeat.delay_ticks;
        policy->repeat.repeats_emitted = 0;
        if (out_repeat)
            *out_repeat = 0;
        return 0;
    }
    if (policy->repeat.active && policy->repeat.code == code) {
        policy->repeat.active = 0;
        policy->repeat.holding = 0;
    }
    if (out_repeat)
        *out_repeat = 0;
    return 0;
}

int zd_ux_repeat_tick(struct zd_ux_policy *policy, uint64_t now_tick,
                      uint16_t *out_code) {
    if (out_code)
        *out_code = 0;
    if (!policy || !out_code)
        return 0;
    if (!policy->repeat.active || !policy->repeat.holding)
        return 0;
    if (now_tick < policy->repeat.next_tick)
        return 0;
    *out_code = policy->repeat.code;
    /* One repeat per tick; a hard overrun does not emit a burst. */
    policy->repeat.next_tick = now_tick + (uint64_t)policy->repeat.interval_ticks;
    ++policy->repeat.repeats_emitted;
    return 1;
}

/* ---- keyboard layout ---- */

int zd_ux_layout_set(struct zd_ux_policy *policy,
                     enum zd_ux_keyboard_layout layout) {
    if (!policy || (int)layout < 0 ||
        (int)layout >= (int)ZD_UX_LAYOUT_COUNT)
        return -22;
    if (policy->keyboard.layout != layout) {
        policy->keyboard.layout = layout;
        ++policy->keyboard.layout_switches;
    }
    return 0;
}

enum zd_ux_keyboard_layout zd_ux_layout_next(struct zd_ux_policy *policy) {
    if (!policy)
        return ZD_UX_LAYOUT_US_QWERTY;
    (void)zd_ux_layout_set(policy,
                           (policy->keyboard.layout + 1U) % ZD_UX_LAYOUT_COUNT);
    return policy->keyboard.layout;
}

void zd_ux_keyboard_modifiers(struct zd_ux_policy *policy, uint32_t shift,
                              uint32_t caps_lock, uint32_t ctrl, uint32_t alt) {
    if (!policy)
        return;
    policy->keyboard.shift = shift ? 1U : 0U;
    policy->keyboard.caps_lock = caps_lock ? 1U : 0U;
    policy->keyboard.ctrl = ctrl ? 1U : 0U;
    policy->keyboard.alt = alt ? 1U : 0U;
}

uint16_t zd_ux_layout_map(const struct zd_ux_policy *policy, uint16_t code) {
    if (!policy)
        return code;
    if (policy->keyboard.layout == ZD_UX_LAYOUT_UK_QWERTY) {
        /* UK QWERTY: '2' -> '"', '3' -> GBP sign, '#' style differences are
         * left to the compositor's shift layer. Only the base digits the
         * layout changes are remapped here. */
        if (!policy->keyboard.shift && !policy->keyboard.caps_lock) {
            if (code == '2')
                return '"';
            if (code == '3')
                return 0xA3U; /* U+00A3, UTF-8 encoded by the text layer */
        }
    }
    return code;
}

/* ---- clipboard limits, lifetime, selection ownership ---- */

int zd_ux_clipboard_copy(struct zd_ux_policy *policy, uint32_t format,
                         uint32_t text_len, uint32_t owner_id,
                         int shell_owned) {
    if (!policy)
        return -22;
    if (format >= ZD_UX_CLIP_MAX_FORMAT || text_len == 0 ||
        text_len > ZD_UX_CLIP_MAX_TEXT) {
        ++policy->clip.rejected;
        return -22;
    }
    if (owner_id == 0 && !shell_owned) {
        ++policy->clip.rejected;
        return -22;
    }
    policy->clip.format = format;
    policy->clip.text_len = text_len;
    policy->clip.owner = shell_owned ? ZD_UX_CLIP_SHELL : ZD_UX_CLIP_APP;
    policy->clip.owner_id = owner_id;
    if (format == 1U)
        policy->clip.uri_clippings = ZD_UX_CLIP_MAX_URIS;
    else
        policy->clip.uri_clippings = 0;
    return 0;
}

uint32_t zd_ux_clipboard_owner_exit(struct zd_ux_policy *policy,
                                    uint32_t owner_id) {
    if (!policy || owner_id == 0)
        return 0;
    /* Clipboard lifetime: an application's clipping does not outlive the
     * application. Shell-owned clippings persist. */
    if (policy->clip.owner == ZD_UX_CLIP_APP &&
        policy->clip.owner_id == owner_id) {
        policy->clip.format = 0;
        policy->clip.text_len = 0;
        policy->clip.owner = ZD_UX_CLIP_NONE;
        policy->clip.owner_id = 0;
        policy->clip.uri_clippings = 0;
        ++policy->clip.lifetime_revocations;
        return 1;
    }
    return 0;
}

int zd_ux_selection_acquire(struct zd_ux_policy *policy, uint32_t owner_id) {
    if (!policy || owner_id == 0)
        return -22;
    /* Selection ownership is exclusive: the newest owner replaces the old
     * one; there is no shared/partial primary selection. */
    policy->clip.has_selection = 1;
    policy->clip.selection_owner_id = owner_id;
    ++policy->clip.selection_changes;
    return 0;
}

uint32_t zd_ux_selection_owner_exit(struct zd_ux_policy *policy,
                                    uint32_t owner_id) {
    if (!policy || owner_id == 0)
        return 0;
    if (policy->clip.has_selection &&
        policy->clip.selection_owner_id == owner_id) {
        policy->clip.has_selection = 0;
        policy->clip.selection_owner_id = 0;
        ++policy->clip.selection_changes;
        return 1;
    }
    return 0;
}

/* ---- focus restoration ---- */

void zd_ux_focus_track(struct zd_ux_policy *policy, uint32_t window_id,
                       uint32_t client_id) {
    if (!policy || window_id == 0)
        return;
    policy->focus.last_focused_window = window_id;
    policy->focus.last_focused_client = client_id;
}

uint32_t zd_ux_focus_on_client_crash(struct zd_ux_policy *policy,
                                     uint32_t crashed_client,
                                     uint32_t next_window_id,
                                     uint32_t next_client_id) {
    if (!policy || crashed_client == 0)
        return policy ? policy->focus.last_focused_window : 0;
    if (policy->focus.last_focused_client != crashed_client)
        return policy->focus.last_focused_window; /* focus unaffected */
    if (next_window_id == 0 ||
        next_client_id == crashed_client) {
        /* No surviving window to restore to: focus falls back to none (the
         * shell), never to the crashed client's window. */
        policy->focus.last_focused_window = 0;
        policy->focus.last_focused_client = 0;
        ++policy->focus.fell_back_to_none;
        return 0;
    }
    policy->focus.last_focused_window = next_window_id;
    policy->focus.last_focused_client = next_client_id;
    ++policy->focus.restorations;
    return next_window_id;
}

/* ---- modal dialogs ---- */

int zd_ux_modal_push(struct zd_ux_policy *policy, uint32_t window_id) {
    if (!policy || window_id == 0)
        return -22;
    if (policy->modal.depth >= ZD_UX_MODAL_STACK_MAX)
        return -28; /* -ENOSPC: bounded stack, fail closed */
    policy->modal.stack[policy->modal.depth++] = window_id;
    return 0;
}

int zd_ux_modal_pop(struct zd_ux_policy *policy, uint32_t window_id) {
    uint32_t i;
    if (!policy || window_id == 0)
        return -22;
    for (i = 0; i < policy->modal.depth; ++i) {
        if (policy->modal.stack[i] == window_id) {
            uint32_t j;
            int was_top = (i + 1U == policy->modal.depth);
            for (j = i; j + 1U < policy->modal.depth; ++j)
                policy->modal.stack[j] = policy->modal.stack[j + 1U];
            --policy->modal.depth;
            /* Closing the topmost dialog restores focus to whatever the
             * remaining stack allows (the shell when nothing is left). */
            if (was_top)
                ++policy->modal.focus_restores;
            return 0;
        }
    }
    return -3; /* -ENOENT */
}

int zd_ux_modal_blocks(const struct zd_ux_policy *policy, uint32_t window_id) {
    if (!policy || policy->modal.depth == 0)
        return 0;
    /* Only the topmost modal receives input; everything else is blocked,
     * including lower modal dialogs, so keyboard focus cannot escape. */
    return policy->modal.stack[policy->modal.depth - 1U] != window_id;
}

/* ---- touch ---- */

int zd_ux_touch_detect(struct zd_ux_policy *policy, uint32_t controller_present,
                       uint32_t max_points) {
    if (!policy)
        return -22;
    if (!controller_present) {
        /* No touch hardware: touch stays unsupported and nothing is claimed. */
        policy->touch.supported = 0;
        policy->touch.max_points = 0;
        policy->touch.active_points = 0;
        return -95; /* -ENOTSUP: honest, no fabricated touch input */
    }
    if (max_points == 0)
        max_points = ZD_UX_TOUCH_MAX_POINTS;
    if (max_points > ZD_UX_TOUCH_MAX_POINTS)
        max_points = ZD_UX_TOUCH_MAX_POINTS;
    policy->touch.supported = 1;
    policy->touch.max_points = max_points;
    return 0;
}

int zd_ux_touch_points(struct zd_ux_policy *policy, uint32_t active_points) {
    if (!policy)
        return -22;
    if (!policy->touch.supported || active_points > policy->touch.max_points) {
        if (policy)
            ++policy->touch.rejected;
        return -22;
    }
    policy->touch.active_points = active_points;
    return 0;
}

/* ---- reduced motion / high contrast ---- */

void zd_ux_set_accessibility(struct zd_ux_policy *policy, uint32_t reduced_motion,
                             uint32_t high_contrast) {
    if (!policy)
        return;
    policy->reduced_motion = reduced_motion ? 1U : 0U;
    policy->high_contrast = high_contrast ? 1U : 0U;
}

uint32_t zd_ux_animation_ticks(const struct zd_ux_policy *policy,
                               uint32_t requested_ticks) {
    if (!policy)
        return requested_ticks;
    if (policy->reduced_motion)
        return 0; /* reduced motion: no animation at all */
    if (policy->high_contrast)
        return requested_ticks / UX_HIGH_CONTRAST_ANIMATION_DIVISOR;
    return requested_ticks;
}

uint32_t zd_ux_background_color(const struct zd_ux_policy *policy) {
    if (policy && policy->high_contrast)
        return UX_COLOR_BG_CONTRAST;
    return UX_COLOR_BG_NORMAL;
}

uint32_t zd_ux_foreground_color(const struct zd_ux_policy *policy) {
    if (policy && policy->high_contrast)
        return UX_COLOR_FG_CONTRAST;
    return UX_COLOR_FG_NORMAL;
}

/* ---- scaling profiles ---- */

int32_t zd_ux_scaled_dimension(int32_t physical, uint32_t scale_percent) {
    int32_t logical;

    if (physical <= 0)
        return 0;
    if (scale_percent == 0)
        scale_percent = 100;
    if (scale_percent > 400)
        scale_percent = 400;
    logical = (int32_t)(((int64_t)physical * 100) / (int64_t)scale_percent);
    if (logical < 1)
        logical = 1;
    return logical;
}

int zd_ux_display_profile(int32_t width, int32_t height,
                          struct zd_ux_display_profile *out) {
    if (!out || width < 640 || height < 480 || width > 8192 || height > 8192)
        return -22;
    out->width = width;
    out->height = height;
    if (height <= 768)
        /* 1366x768 laptop panel: 100% keeps the 8x8 font cells integral and
         * the scanout pixel-exact. */
        out->scale_percent = 100;
    else if (width >= 1920 && height >= 1080)
        /* External FHD: 100% logical = 1920x1080; 125/150 remain selectable
         * per monitor through zd_wm_add_monitor. */
        out->scale_percent = 100;
    else
        out->scale_percent = 100;
    out->cursor_mode = ZD_UX_CURSOR_SOFTWARE;
    return 0;
}
