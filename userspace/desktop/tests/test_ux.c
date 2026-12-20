/* Section Q display/input UX policy tests. Covers cursor ownership and the
 * hardware->software fallback, pointer acceleration, key-repeat timing, the
 * keyboard layout table, clipboard format limits/lifetime across app exit,
 * selection ownership, focus restoration after a crash, modal blocking,
 * touch honesty, reduced motion/high contrast, and 1366x768/1920x1080
 * scaling profiles. */
#include <zeroos/desktop/desktop.h>
#include "test_harness.h"

static void test_cursor_ownership_and_fallback(void) {
    struct zd_ux_policy ux;
    struct zd_ux_display_profile profile;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(ux.cursor.mode, ZD_UX_CURSOR_SOFTWARE);
    /* Hardware cursor present: scanout owns the cursor, compositor draws
     * nothing. */
    ZD_CHECK_EQ(zd_ux_cursor_resolve(&ux, 1), ZD_UX_CURSOR_HARDWARE);
    ZD_CHECK_EQ(ux.cursor.fallback_count, 0U);
    /* Hardware absent/withdrawn: software fallback is taken and counted, so
     * the cursor never disappears silently. */
    ZD_CHECK_EQ(zd_ux_cursor_resolve(&ux, 0), ZD_UX_CURSOR_SOFTWARE);
    ZD_CHECK_EQ(ux.cursor.fallback_count, 1U);
    /* Repeated resolves without hardware do not inflate the fallback count. */
    ZD_CHECK_EQ(zd_ux_cursor_resolve(&ux, 0), ZD_UX_CURSOR_SOFTWARE);
    ZD_CHECK_EQ(ux.cursor.fallback_count, 1U);

    /* Cursor position is bounded: out-of-bounds rejected and counted. */
    ZD_CHECK_OK(zd_ux_cursor_move(&ux, 100, 200, 1366, 768));
    ZD_CHECK_EQ(ux.cursor.x, 100);
    ZD_CHECK_EQ(ux.cursor.y, 200);
    ZD_CHECK(zd_ux_cursor_move(&ux, -1, 0, 1366, 768) == -22);
    ZD_CHECK(zd_ux_cursor_move(&ux, 1366, 0, 1366, 768) == -22);
    ZD_CHECK(zd_ux_cursor_move(&ux, 0, 768, 1366, 768) == -22);
    ZD_CHECK_EQ(ux.cursor.rejected_updates, 3U);
    ZD_CHECK_EQ(ux.cursor.x, 100); /* rejected move did not change state */
    zd_ux_cursor_set_visible(&ux, 0);
    ZD_CHECK_EQ(ux.cursor.visible, 0U);
    zd_ux_cursor_set_visible(&ux, 1);
    ZD_CHECK_EQ(ux.cursor.visible, 1U);

    zd_ux_init(&ux);
    ZD_CHECK_OK(zd_ux_display_profile(1366, 768, &profile));
    ZD_CHECK_EQ(profile.scale_percent, 100U);
}

static void test_pointer_acceleration(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    /* Small deltas (<= threshold) pass through 1:1, sign preserved. */
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 0), 0);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 1), 1);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, -6), -6);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 6), 6);
    /* Above the threshold: x1.5 integer, truncated, bounded by max_step. */
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 8), 12);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, -8), -12);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 10), 15);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 1000), ZD_UX_ACCEL_MAX_STEP);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, -1000), -ZD_UX_ACCEL_MAX_STEP);
    /* Never sign-flipped for tiny values, never zero for non-zero input. */
    ZD_CHECK(zd_ux_accel_apply_delta(&ux, 7) > 0);
    ZD_CHECK(zd_ux_accel_apply_delta(&ux, -7) < 0);
    /* Disabled: 1:1 but still bounded. */
    zd_ux_accel_set(&ux, 0);
    ZD_CHECK_EQ(ux.accel.enabled, 0U);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 8), 8);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, 999), ZD_UX_ACCEL_MAX_STEP);
    ZD_CHECK_EQ(zd_ux_accel_apply_delta(&ux, -999), -ZD_UX_ACCEL_MAX_STEP);
}

static void test_key_repeat_timing(void) {
    struct zd_ux_policy ux;
    uint16_t code = 0;
    uint32_t repeat = 1;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(ux.repeat.delay_ticks, ZD_UX_REPEAT_DELAY_TICKS);
    ZD_CHECK_EQ(ux.repeat.interval_ticks, ZD_UX_REPEAT_INTERVAL_TICKS);
    /* No key held: no repeat. */
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 1000, &code), 0);

    ZD_CHECK_OK(zd_ux_key_event(&ux, 'a', 1, 100, &repeat));
    ZD_CHECK_EQ(repeat, 0U);
    /* Before the delay: nothing. */
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 100 + ZD_UX_REPEAT_DELAY_TICKS - 1,
                                  &code), 0);
    /* At the delay deadline: first repeat. */
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 100 + ZD_UX_REPEAT_DELAY_TICKS, &code),
                1);
    ZD_CHECK_EQ(code, (uint16_t)'a');
    /* Interval gate: not before next_tick. */
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux,
                                  100 + ZD_UX_REPEAT_DELAY_TICKS + 1, &code), 0);
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux,
                                  100 + ZD_UX_REPEAT_DELAY_TICKS +
                                      ZD_UX_REPEAT_INTERVAL_TICKS, &code), 1);
    /* A hard overrun emits one repeat, not a burst. */
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 100000, &code), 1);
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 100000, &code), 0);
    ZD_CHECK(zd_ux_repeat_tick(&ux, 100000 +
                                    ZD_UX_REPEAT_INTERVAL_TICKS, &code) == 1);
    ZD_CHECK(ux.repeat.repeats_emitted >= 4U);

    /* Release stops repeat; another key's release does not. */
    zd_ux_key_event(&ux, 'b', 0, 100050, &repeat);
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 200000, &code), 1);
    ZD_CHECK_EQ(code, (uint16_t)'a');
    zd_ux_key_event(&ux, 'a', 0, 100051, &repeat);
    ZD_CHECK_EQ(ux.repeat.active, 0U);
    code = 99;
    ZD_CHECK_EQ(zd_ux_repeat_tick(&ux, 300000, &code), 0);
    ZD_CHECK_EQ(code, 0U);
}

static void test_keyboard_layout(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(ux.keyboard.layout, ZD_UX_LAYOUT_US_QWERTY);
    /* US layout is identity. */
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, '2'), (uint16_t)'2');
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, '3'), (uint16_t)'3');
    /* Switching layout is counted and reversible. */
    ZD_CHECK_OK(zd_ux_layout_set(&ux, ZD_UX_LAYOUT_UK_QWERTY));
    ZD_CHECK_EQ(ux.keyboard.layout, ZD_UX_LAYOUT_UK_QWERTY);
    ZD_CHECK_EQ(ux.keyboard.layout_switches, 1U);
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, '2'), (uint16_t)'"');
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, '3'), (uint16_t)0xA3);
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, 'a'), (uint16_t)'a');
    /* Shift-aware: with shift/caps the base remap does not apply. */
    zd_ux_keyboard_modifiers(&ux, 1, 0, 0, 0);
    ZD_CHECK_EQ(ux.keyboard.shift, 1U);
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, '2'), (uint16_t)'2');
    zd_ux_keyboard_modifiers(&ux, 0, 1, 0, 0);
    ZD_CHECK_EQ(ux.keyboard.caps_lock, 1U);
    ZD_CHECK_EQ(zd_ux_layout_map(&ux, '2'), (uint16_t)'2');
    zd_ux_keyboard_modifiers(&ux, 0, 0, 1, 1);
    ZD_CHECK_EQ(ux.keyboard.ctrl, 1U);
    ZD_CHECK_EQ(ux.keyboard.alt, 1U);
    zd_ux_keyboard_modifiers(&ux, 0, 0, 0, 0);
    /* Cycle returns to US. */
    ZD_CHECK_EQ(zd_ux_layout_next(&ux), ZD_UX_LAYOUT_US_QWERTY);
    ZD_CHECK_EQ(ux.keyboard.layout_switches, 2U);
    ZD_CHECK_EQ(zd_ux_layout_set(&ux, (enum zd_ux_keyboard_layout)99), -22);
    ZD_CHECK_EQ(zd_ux_layout_set(0, ZD_UX_LAYOUT_US_QWERTY), -22);
}

static void test_clipboard_limits_and_lifetime(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    /* Format limit: TEXT(0) and URI(1) allowed, 2+ rejected and counted. */
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 0, 5, 7, 0));
    ZD_CHECK_EQ(ux.clip.format, 0U);
    ZD_CHECK_EQ(ux.clip.text_len, 5U);
    ZD_CHECK_EQ(ux.clip.owner, ZD_UX_CLIP_APP);
    ZD_CHECK_EQ(ux.clip.owner_id, 7U);
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 1, 20, 7, 0));
    ZD_CHECK_EQ(ux.clip.format, 1U);
    ZD_CHECK_EQ(ux.clip.uri_clippings, 1U);
    ZD_CHECK(zd_ux_clipboard_copy(&ux, 2, 5, 7, 0) == -22);
    ZD_CHECK_EQ(ux.clip.rejected, 1U);
    /* Text size limit: zero and overlong rejected. */
    ZD_CHECK(zd_ux_clipboard_copy(&ux, 0, 0, 7, 0) == -22);
    ZD_CHECK(zd_ux_clipboard_copy(&ux, 0, ZD_UX_CLIP_MAX_TEXT + 1, 7, 0) == -22);
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 0, ZD_UX_CLIP_MAX_TEXT, 7, 0));
    /* An app must exist unless the shell owns the clipping. */
    ZD_CHECK(zd_ux_clipboard_copy(&ux, 0, 4, 0, 0) == -22);
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 0, 4, 0, 1));
    ZD_CHECK_EQ(ux.clip.owner, ZD_UX_CLIP_SHELL);

    /* Lifetime: app-owned clipping is revoked when the owner exits. */
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 0, 9, 42, 0));
    ZD_CHECK_EQ(zd_ux_clipboard_owner_exit(&ux, 42), 1U);
    ZD_CHECK_EQ(ux.clip.owner, ZD_UX_CLIP_NONE);
    ZD_CHECK_EQ(ux.clip.text_len, 0U);
    ZD_CHECK_EQ(ux.clip.lifetime_revocations, 1U);
    /* Another app's exit does not touch the current clipping. */
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 0, 9, 42, 0));
    ZD_CHECK_EQ(zd_ux_clipboard_owner_exit(&ux, 43), 0U);
    ZD_CHECK_EQ(ux.clip.text_len, 9U);
    /* Shell-owned clippings survive every app exit. */
    ZD_CHECK_OK(zd_ux_clipboard_copy(&ux, 0, 9, 0, 1));
    ZD_CHECK_EQ(zd_ux_clipboard_owner_exit(&ux, 42), 0U);
    ZD_CHECK_EQ(ux.clip.owner, ZD_UX_CLIP_SHELL);
    ZD_CHECK_EQ(zd_ux_clipboard_owner_exit(&ux, 0), 0U);
}

static void test_selection_ownership(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(ux.clip.has_selection, 0U);
    ZD_CHECK_OK(zd_ux_selection_acquire(&ux, 11));
    ZD_CHECK_EQ(ux.clip.has_selection, 1U);
    ZD_CHECK_EQ(ux.clip.selection_owner_id, 11U);
    /* Exclusive: a newer owner replaces the old one. */
    ZD_CHECK_OK(zd_ux_selection_acquire(&ux, 12));
    ZD_CHECK_EQ(ux.clip.selection_owner_id, 12U);
    ZD_CHECK_EQ(ux.clip.selection_changes, 2U);
    /* Old owner's exit does not clear the new owner's selection. */
    ZD_CHECK_EQ(zd_ux_selection_owner_exit(&ux, 11), 0U);
    ZD_CHECK_EQ(ux.clip.has_selection, 1U);
    /* Current owner's exit clears it. */
    ZD_CHECK_EQ(zd_ux_selection_owner_exit(&ux, 12), 1U);
    ZD_CHECK_EQ(ux.clip.has_selection, 0U);
    ZD_CHECK_EQ(ux.clip.selection_owner_id, 0U);
    ZD_CHECK(zd_ux_selection_acquire(&ux, 0) == -22);
}

static void test_focus_restoration_after_crash(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    zd_ux_focus_track(&ux, 100, 5);
    ZD_CHECK_EQ(ux.focus.last_focused_window, 100U);
    ZD_CHECK_EQ(ux.focus.last_focused_client, 5U);

    /* A different client's crash does not change focus. */
    ZD_CHECK_EQ(zd_ux_focus_on_client_crash(&ux, 9, 200, 6), 100U);
    ZD_CHECK_EQ(ux.focus.last_focused_window, 100U);
    ZD_CHECK_EQ(ux.focus.restorations, 0U);

    /* The focused client crashed: restore to the next surviving window. */
    ZD_CHECK_EQ(zd_ux_focus_on_client_crash(&ux, 5, 200, 6), 200U);
    ZD_CHECK_EQ(ux.focus.last_focused_window, 200U);
    ZD_CHECK_EQ(ux.focus.last_focused_client, 6U);
    ZD_CHECK_EQ(ux.focus.restorations, 1U);

    /* No surviving window: focus falls back to none (shell), never to the
     * crashed client's window. */
    ZD_CHECK_EQ(zd_ux_focus_on_client_crash(&ux, 6, 0, 0), 0U);
    ZD_CHECK_EQ(ux.focus.last_focused_window, 0U);
    ZD_CHECK_EQ(ux.focus.fell_back_to_none, 1U);
    /* A "next" window belonging to the crashed client is rejected. */
    zd_ux_focus_track(&ux, 300, 7);
    ZD_CHECK_EQ(zd_ux_focus_on_client_crash(&ux, 7, 301, 7), 0U);
    ZD_CHECK_EQ(ux.focus.fell_back_to_none, 2U);
}

static void test_modal_dialog_blocking(void) {
    struct zd_ux_policy ux;
    uint32_t i;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 10), 0);
    ZD_CHECK_OK(zd_ux_modal_push(&ux, 50));
    /* Only the topmost modal receives input. */
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 50), 0);
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 10), 1);
    ZD_CHECK_OK(zd_ux_modal_push(&ux, 51));
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 51), 0);
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 50), 1);
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 10), 1);
    ZD_CHECK_OK(zd_ux_modal_pop(&ux, 51));
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 50), 0);
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 10), 1);
    ZD_CHECK(zd_ux_modal_pop(&ux, 999) == -3);
    ZD_CHECK_OK(zd_ux_modal_pop(&ux, 50));
    ZD_CHECK_EQ(ux.modal.depth, 0U);
    ZD_CHECK_EQ(zd_ux_modal_blocks(&ux, 10), 0);
    /* Stack is bounded: overflow fails closed. */
    for (i = 0; i < ZD_UX_MODAL_STACK_MAX; ++i)
        ZD_CHECK_OK(zd_ux_modal_push(&ux, 100 + i));
    ZD_CHECK(zd_ux_modal_push(&ux, 200) == -28);
    ZD_CHECK_EQ(ux.modal.depth, ZD_UX_MODAL_STACK_MAX);
    ZD_CHECK(zd_ux_modal_push(&ux, 0) == -22);
}

static void test_touch_honesty(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(ux.touch.supported, 0U);
    /* No touch controller: honest refusal, nothing claimed. */
    ZD_CHECK(zd_ux_touch_detect(&ux, 0, 10) == -95);
    ZD_CHECK_EQ(ux.touch.supported, 0U);
    ZD_CHECK(zd_ux_touch_points(&ux, 1) == -22);
    ZD_CHECK_EQ(ux.touch.rejected, 1U);
    /* Controller present: bounded point count. */
    ZD_CHECK_OK(zd_ux_touch_detect(&ux, 1, 5));
    ZD_CHECK_EQ(ux.touch.supported, 1U);
    ZD_CHECK_EQ(ux.touch.max_points, 5U);
    ZD_CHECK_OK(zd_ux_touch_points(&ux, 3));
    ZD_CHECK_EQ(ux.touch.active_points, 3U);
    ZD_CHECK(zd_ux_touch_points(&ux, 6) == -22);
    ZD_CHECK(zd_ux_touch_detect(&ux, 1, 1000) == 0);
    ZD_CHECK_EQ(ux.touch.max_points, ZD_UX_TOUCH_MAX_POINTS);
}

static void test_reduced_motion_and_high_contrast(void) {
    struct zd_ux_policy ux;

    zd_ux_init(&ux);
    ZD_CHECK_EQ(zd_ux_animation_ticks(&ux, 16), 16U);
    ZD_CHECK_EQ(zd_ux_background_color(&ux), 0xFF101820U);
    ZD_CHECK_EQ(zd_ux_foreground_color(&ux), 0xFFE6EAF0U);

    zd_ux_set_accessibility(&ux, 1, 0);
    /* Reduced motion: animations are zeroed, not merely slowed. */
    ZD_CHECK_EQ(zd_ux_animation_ticks(&ux, 16), 0U);
    ZD_CHECK_EQ(zd_ux_animation_ticks(&ux, 1), 0U);
    ZD_CHECK_EQ(ux.reduced_motion, 1U);

    zd_ux_set_accessibility(&ux, 0, 1);
    /* High contrast: palette flips to black/white, animation is halved. */
    ZD_CHECK_EQ(zd_ux_background_color(&ux), 0xFF000000U);
    ZD_CHECK_EQ(zd_ux_foreground_color(&ux), 0xFFFFFFFFU);
    ZD_CHECK_EQ(zd_ux_animation_ticks(&ux, 16), 8U);
    ZD_CHECK_EQ(ux.high_contrast, 1U);

    /* Both set: reduced motion wins (no animation at all). */
    zd_ux_set_accessibility(&ux, 1, 1);
    ZD_CHECK_EQ(zd_ux_animation_ticks(&ux, 16), 0U);
    ZD_CHECK_EQ(zd_ux_background_color(&ux), 0xFF000000U);

    zd_ux_set_accessibility(&ux, 0, 0);
    ZD_CHECK_EQ(zd_ux_animation_ticks(&ux, 16), 16U);
    ZD_CHECK_EQ(zd_ux_background_color(&ux), 0xFF101820U);
}

static void test_scaling_1366_and_fhd(void) {
    struct zd_ux_display_profile profile;

    /* 1366x768 laptop panel: 100% scale, exact logical size. */
    ZD_CHECK_OK(zd_ux_display_profile(1366, 768, &profile));
    ZD_CHECK_EQ(profile.width, 1366);
    ZD_CHECK_EQ(profile.height, 768);
    ZD_CHECK_EQ(profile.scale_percent, 100U);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1366, 100), 1366);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(768, 100), 768);

    /* External 1920x1080 FHD: 100% logical, and 125/150/200 remappings are
     * well-formed (floor, never zero) for per-monitor selection. */
    ZD_CHECK_OK(zd_ux_display_profile(1920, 1080, &profile));
    ZD_CHECK_EQ(profile.width, 1920);
    ZD_CHECK_EQ(profile.height, 1080);
    ZD_CHECK_EQ(profile.scale_percent, 100U);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1920, 125), 1536);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1080, 125), 864);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1920, 150), 1280);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1080, 150), 720);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1920, 200), 960);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1080, 200), 540);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1366, 150), 910);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(768, 150), 512);
    /* Degenerate inputs are bounded, never zero or negative. */
    ZD_CHECK_EQ(zd_ux_scaled_dimension(0, 100), 0);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1, 400), 1);
    ZD_CHECK_EQ(zd_ux_scaled_dimension(1920, 0), 1920); /* 0 = default 100% */
    ZD_CHECK(zd_ux_display_profile(100, 100, &profile) == -22);
    ZD_CHECK(zd_ux_display_profile(1366, 768, 0) == -22);
}

void zd_test_ux_suite(void) {
    printf(" suite: display-input-ux\n");
    ZD_RUN(test_cursor_ownership_and_fallback);
    ZD_RUN(test_pointer_acceleration);
    ZD_RUN(test_key_repeat_timing);
    ZD_RUN(test_keyboard_layout);
    ZD_RUN(test_clipboard_limits_and_lifetime);
    ZD_RUN(test_selection_ownership);
    ZD_RUN(test_focus_restoration_after_crash);
    ZD_RUN(test_modal_dialog_blocking);
    ZD_RUN(test_touch_honesty);
    ZD_RUN(test_reduced_motion_and_high_contrast);
    ZD_RUN(test_scaling_1366_and_fhd);
}
