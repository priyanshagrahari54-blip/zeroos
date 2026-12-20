#ifndef ZEROOS_DESKTOP_UX_H
#define ZEROOS_DESKTOP_UX_H

/* Display / input UX policy core (Section Q of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Pure, host-testable policy for the parts of input UX that are easy to get
 * silently wrong across input sources and displays:
 *
 *   - cursor ownership and the hardware -> software cursor fallback;
 *   - key-repeat timing (delay before repeat, interval between repeats);
 *   - pointer acceleration (integer, bounded, never negative);
 *   - keyboard layout selection (Latin US/UK and a bounded remap table; the
 *     IME boundary is explicit: text entry is byte-oriented, composition
 *     belongs to the focused application, no engine is linked);
 *   - touch support probe (no touch controller is claimed until one is
 *     detected; touch maps to pointer press/move/release);
 *   - clipboard format limit, clipboard lifetime across application exit and
 *     selection (primary) ownership;
 *   - focus restoration after an application crash;
 *   - modal-dialog accessibility (a modal blocks background focus/input);
 *   - reduced-motion and high-contrast effect gating;
 *   - scaling profiles for 1366x768 and external 1920x1080 panels.
 *
 * Documented in docs/ZEROOS_MASTER/DISPLAY_INPUT_UX.md. No kernel code and no
 * libc: the session links this freestanding, the host suite tests it. */

#include <stdint.h>

#define ZD_UX_REPEAT_DELAY_TICKS 30U      /* ~300 ms at 100 Hz */
#define ZD_UX_REPEAT_INTERVAL_TICKS 5U    /* ~50 ms */
#define ZD_UX_ACCEL_THRESHOLD 6           /* small deltas stay 1:1 */
#define ZD_UX_ACCEL_NUMERATOR 3           /* above threshold: x1.5 */
#define ZD_UX_ACCEL_DENOMINATOR 2
#define ZD_UX_ACCEL_MAX_STEP 64           /* hard per-event bound */
#define ZD_UX_CLIP_MAX_FORMAT 2U          /* allowed format ids: 0 TEXT, 1 URI */
#define ZD_UX_CLIP_MAX_TEXT 256U
#define ZD_UX_CLIP_MAX_URIS 1U            /* one URI format clipping at a time */
#define ZD_UX_MODAL_STACK_MAX 8U
#define ZD_UX_TOUCH_MAX_POINTS 10U

enum zd_ux_cursor_mode {
    ZD_UX_CURSOR_HARDWARE = 0, /* scanout overlay, compositor draws nothing */
    ZD_UX_CURSOR_SOFTWARE = 1  /* compositor composites the cursor sprite */
};

enum zd_ux_keyboard_layout {
    ZD_UX_LAYOUT_US_QWERTY = 0,
    ZD_UX_LAYOUT_UK_QWERTY = 1,
    ZD_UX_LAYOUT_COUNT = 2
};

enum zd_ux_clip_owner_kind {
    ZD_UX_CLIP_NONE = 0,
    ZD_UX_CLIP_APP = 1,
    ZD_UX_CLIP_SHELL = 2
};

struct zd_ux_cursor_state {
    enum zd_ux_cursor_mode mode;
    int32_t x, y;
    uint32_t visible;
    uint32_t hardware_supported; /* resolved at attach from display caps */
    uint32_t fallback_count;     /* hardware -> software fallbacks taken */
    uint32_t rejected_updates;   /* out-of-bounds or invalid moves */
};

struct zd_ux_repeat_state {
    uint32_t delay_ticks;
    uint32_t interval_ticks;
    uint32_t active;        /* key currently held */
    uint16_t code;
    uint32_t holding;
    uint64_t pressed_tick;
    uint64_t next_tick;
    uint32_t repeats_emitted;
};

struct zd_ux_accel_state {
    int32_t threshold;
    int32_t numerator;
    int32_t denominator;
    int32_t max_step;
    uint32_t enabled;
};

struct zd_ux_keyboard_state {
    enum zd_ux_keyboard_layout layout;
    uint32_t shift;
    uint32_t caps_lock;
    uint32_t ctrl;
    uint32_t alt;
    uint32_t layout_switches;
};

struct zd_ux_clip_state {
    uint32_t format;                    /* enum zd_clip_format of current */
    uint32_t text_len;                  /* bytes of current text */
    enum zd_ux_clip_owner_kind owner;   /* current clipping owner kind */
    uint32_t owner_id;                  /* owning app id, 0 = shell/none */
    uint32_t uri_clippings;             /* active URI-format clippings */
    uint32_t lifetime_revocations;      /* clippings cleared on owner exit */
    uint32_t rejected;                  /* format/size rule violations */
    uint32_t has_selection;             /* primary selection present */
    uint32_t selection_owner_id;
    uint32_t selection_changes;
};

struct zd_ux_modal_state {
    uint32_t stack[ZD_UX_MODAL_STACK_MAX];
    uint32_t depth;
    uint32_t focus_restores;
};

struct zd_ux_touch_state {
    uint32_t supported;       /* 1 only after a touch source is detected */
    uint32_t max_points;
    uint32_t active_points;
    uint32_t rejected;
};

struct zd_ux_focus_restore {
    uint32_t last_focused_window;
    uint32_t last_focused_client;
    uint32_t restorations;
    uint32_t fell_back_to_none;
};

struct zd_ux_display_profile {
    int32_t width, height;
    uint32_t scale_percent;
    uint32_t cursor_mode; /* enum zd_ux_cursor_mode chosen for this panel */
};

struct zd_ux_policy {
    struct zd_ux_cursor_state cursor;
    struct zd_ux_repeat_state repeat;
    struct zd_ux_accel_state accel;
    struct zd_ux_keyboard_state keyboard;
    struct zd_ux_clip_state clip;
    struct zd_ux_modal_state modal;
    struct zd_ux_touch_state touch;
    struct zd_ux_focus_restore focus;
    uint32_t reduced_motion;
    uint32_t high_contrast;
};

void zd_ux_init(struct zd_ux_policy *policy);

/* ---- cursor ---- */
/* Resolve the cursor mode from the display capability: a hardware cursor
 * layer keeps ownership in the kernel/scanout; without one the compositor
 * owns the software cursor (fallback is counted and never silent). */
enum zd_ux_cursor_mode zd_ux_cursor_resolve(struct zd_ux_policy *policy,
                                            uint32_t hardware_supported);
/* Move the cursor within [0,width)x[0,height); out-of-bounds is rejected,
 * not clamped silently, and counted. Returns 0 or -22. */
int zd_ux_cursor_move(struct zd_ux_policy *policy, int32_t x, int32_t y,
                      int32_t width, int32_t height);
void zd_ux_cursor_set_visible(struct zd_ux_policy *policy, uint32_t visible);

/* ---- pointer acceleration ---- */
void zd_ux_accel_set(struct zd_ux_policy *policy, uint32_t enabled);
/* Apply the acceleration policy to one relative motion event. Small deltas
 * pass through 1:1; larger ones scale by numerator/denominator (integer,
 * truncating toward zero), bounded by max_step and never sign-flipped. */
int32_t zd_ux_accel_apply_delta(const struct zd_ux_policy *policy,
                                int32_t delta);

/* ---- key repeat ---- */
int zd_ux_key_event(struct zd_ux_policy *policy, uint16_t code, uint32_t down,
                    uint64_t now_tick, uint32_t *out_repeat);
/* Advance the held key: returns 1 and the repeated code when a repeat is
 * due (a single repeat per tick even if the interval was overrun). */
int zd_ux_repeat_tick(struct zd_ux_policy *policy, uint64_t now_tick,
                      uint16_t *out_code);

/* ---- keyboard layout ---- */
int zd_ux_layout_set(struct zd_ux_policy *policy,
                     enum zd_ux_keyboard_layout layout);
enum zd_ux_keyboard_layout zd_ux_layout_next(struct zd_ux_policy *policy);
void zd_ux_keyboard_modifiers(struct zd_ux_policy *policy, uint32_t shift,
                              uint32_t caps_lock, uint32_t ctrl, uint32_t alt);
/* Map a US-QWERTY translation of a printable code to the active layout.
 * Only the bounded, documented differences are remapped ('2','3' on UK);
 * everything else is returned unchanged. */
uint16_t zd_ux_layout_map(const struct zd_ux_policy *policy, uint16_t code);

/* ---- clipboard limits, lifetime and selection ownership ---- */
int zd_ux_clipboard_copy(struct zd_ux_policy *policy, uint32_t format,
                         uint32_t text_len, uint32_t owner_id,
                         int shell_owned);
/* An owning application exited: its clippings lose lifetime (cleared and
 * counted); the shell clipboard survives. */
uint32_t zd_ux_clipboard_owner_exit(struct zd_ux_policy *policy,
                                    uint32_t owner_id);
int zd_ux_selection_acquire(struct zd_ux_policy *policy, uint32_t owner_id);
uint32_t zd_ux_selection_owner_exit(struct zd_ux_policy *policy,
                                    uint32_t owner_id);

/* ---- focus restoration after an application crash ---- */
void zd_ux_focus_track(struct zd_ux_policy *policy, uint32_t window_id,
                       uint32_t client_id);
/* A client crashed: if it owned the tracked focus, report the next focus
 * target (0 when none remains) and count the restoration; focus held by a
 * different client is untouched. */
uint32_t zd_ux_focus_on_client_crash(struct zd_ux_policy *policy,
                                     uint32_t crashed_client,
                                     uint32_t next_window_id,
                                     uint32_t next_client_id);

/* ---- modal dialogs ---- */
int zd_ux_modal_push(struct zd_ux_policy *policy, uint32_t window_id);
int zd_ux_modal_pop(struct zd_ux_policy *policy, uint32_t window_id);
/* 1 when input to `window_id` is blocked by a modal dialog above it. */
int zd_ux_modal_blocks(const struct zd_ux_policy *policy, uint32_t window_id);

/* ---- touch ---- */
int zd_ux_touch_detect(struct zd_ux_policy *policy, uint32_t controller_present,
                       uint32_t max_points);
int zd_ux_touch_points(struct zd_ux_policy *policy, uint32_t active_points);

/* ---- reduced motion / high contrast ---- */
void zd_ux_set_accessibility(struct zd_ux_policy *policy, uint32_t reduced_motion,
                             uint32_t high_contrast);
/* Animation duration in ticks: policy animations are zeroed under reduced
 * motion and shortened (but not removed) under high contrast. */
uint32_t zd_ux_animation_ticks(const struct zd_ux_policy *policy,
                               uint32_t requested_ticks);
/* Palette resolution: normal / high-contrast background and foreground. */
uint32_t zd_ux_background_color(const struct zd_ux_policy *policy);
uint32_t zd_ux_foreground_color(const struct zd_ux_policy *policy);

/* ---- scaling profiles ---- */
/* Fill the profile for a panel (1366x768 laptop or 1920x1080 external). */
int zd_ux_display_profile(int32_t width, int32_t height,
                          struct zd_ux_display_profile *out);
/* Logical size for a panel at a permitted integer-friendly scale (100/125/
 * 150/200). Rounding is floor and never yields zero. */
int32_t zd_ux_scaled_dimension(int32_t physical, uint32_t scale_percent);

#endif
