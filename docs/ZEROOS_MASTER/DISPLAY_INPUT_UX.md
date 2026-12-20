# ZEROOS — Display and Input UX Policy

This document maps `docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md`
section Q to the code, tests and behaviour that define each policy. The
policy core is `userspace/desktop/src/ux.c` (`ux.h`), linked freestanding
into the Ring-3 session process and host-tested by
`userspace/desktop/tests/test_ux.c`. The session exercises it under
`ZEROOS_BOOT_CERTIFICATION` and prints
`ZEROOS: session display and input UX policy passed.`

## 1. Cursor ownership and hardware/software fallback

`zd_ux_cursor_resolve(policy, hardware_supported)` is the single owner
decision:

- `hardware_supported != 0` → `ZD_UX_CURSOR_HARDWARE`: the scanout owns the
  cursor (a hardware overlay), the compositor draws nothing.
- otherwise → `ZD_UX_CURSOR_SOFTWARE`: the compositor owns and composites
  the cursor sprite inside its damage-driven frame loop.

A fallback from hardware to software is counted in
`cursor.fallback_count` once per transition (repeated queries without
hardware do not inflate it), so a cursor can never disappear silently.
Cursor position is bounded by `zd_ux_cursor_move(policy, x, y, w, h)`: a
negative coordinate or one at/past the panel edge is rejected with `-22`,
counted in `cursor.rejected_updates`, and leaves the previous position
intact. `zd_ux_cursor_set_visible()` is the only visibility switch.

Tests: `test_cursor_ownership_and_fallback`.

## 2. Keyboard layout switching

`zd_ux_keyboard_state` holds the active layout, `shift`/`caps_lock`/`ctrl`/
`alt`, and a `layout_switches` counter. Two layouts ship:
`ZD_UX_LAYOUT_US_QWERTY` and `ZD_UX_LAYOUT_UK_QWERTY`. Switching is
explicit (`zd_ux_layout_set`, out-of-range `-22`) or cyclic
(`zd_ux_layout_next`). `zd_ux_layout_map()` applies only the documented
UK differences at the base layer (`'2'` → `"`, `'3'` → `£`/U+00A3); with
shift or caps-lock the base remap does not apply and the caller's shifted
translation stands. All other codes pass through unchanged. The layout is
per-session policy; there is no per-window layout stack.

Tests: `test_keyboard_layout`.

## 3. IME / input-method boundary

ZEROOS ships English and Hindi UI catalogs (UTF-8 strings in
`userspace/desktop/src/i18n.c`), and text entry in the session is
byte-oriented UTF-8. **No input-method engine is linked**, so there is no
composition protocol or candidate window in this build. The boundary is
explicit:

- the shell delivers key events to the focused window unchanged; it does
  not perform text composition or commit candidate text on the
  application's behalf;
- a future IME engine attaches as a userspace text service that consumes
  key events *before* the focused window and commits UTF-8 bytes through
  the same text path, exactly as the OCR/font services are capability
  gated;
- because no IME engine exists, the shell makes no claim of CJK or
  phonetic composition support and never fabricates composed text.

Multilingual *display* (English/Hindi catalogs) is covered by `i18n.c` and
its host tests; it does not imply an input method.

## 4. Touch support

Touch is capability-gated, never assumed. `zd_ux_touch_detect(policy,
controller_present, max_points)`:

- no controller → returns `-95` (not supported) and leaves
  `touch.supported = 0`; `zd_ux_touch_points()` then refuses with `-22` and
  counts `touch.rejected`, so no touch event is ever synthesized on a
  machine without touch hardware;
- controller present → `touch.supported = 1` with `max_points` clamped to
  `ZD_UX_TOUCH_MAX_POINTS` (10); `zd_ux_touch_points()` bounds the active
  contact count and rejects overflow.

When a controller is detected, touch points map to pointer
press/move/release through the existing `zd_input_router` path (one
primary pointer); multi-touch gestures are out of scope for this section.

Tests: `test_touch_honesty`.

## 5. Pointer acceleration

`struct zd_ux_accel_state` is integer-only and bounded:
`threshold = 6`, `numerator/denominator = 3/2`, `max_step = 64`.
`zd_ux_accel_apply_delta()` passes deltas with `|delta| <= threshold`
through 1:1; above the threshold it scales by `3/2` with truncation toward
zero, clamps to `±max_step`, and never flips or zeroes the sign. With
acceleration disabled (`zd_ux_accel_set(policy, 0)`) the delta is still
clamped to `±max_step` — the device can never inject an unbounded jump.
Acceleration applies to relative (PS/2) motion; absolute pointer moves
(`zd_input_pointer_move`) are not accelerated.

Tests: `test_pointer_acceleration`.

## 6. Key-repeat timing

`zd_ux_key_event(policy, code, down, now_tick, out_repeat)` records the
press and arms the repeat deadline:
`delay_ticks = ZD_UX_REPEAT_DELAY_TICKS` (30 ≈ 300 ms at 100 Hz), then
`interval_ticks = ZD_UX_REPEAT_INTERVAL_TICKS` (5 ≈ 50 ms).
`zd_ux_repeat_tick()` emits **one** repeat per call when `now_tick` reaches
`next_tick`; a hard overrun does not produce a burst. Releasing the held
code stops repeat; releasing a different key does not. `out_code` is
always cleared on a no-repeat result.

Tests: `test_key_repeat_timing`.

## 7. Clipboard format limits

Two formats are accepted (`ZD_UX_CLIP_MAX_FORMAT = 2`): `0 = TEXT`,
`1 = URI`. Any other format, zero-length text, text longer than
`ZD_UX_CLIP_MAX_TEXT` (256 bytes), or an application clipping with
`owner_id == 0` (only the shell may own with id 0) is rejected with `-22`
and counted in `clip.rejected`. At most `ZD_UX_CLIP_MAX_URIS` (1)
URI-format clipping is current at a time; copying TEXT clears the URI slot.
This mirrors the bounded history in `userspace/desktop/src/clipboard.c`
(12 slots, 256-byte text, 24-byte app id).

Tests: `test_clipboard_limits_and_lifetime`.

## 8. Clipboard lifetime across application exit

A clipping owned by an application does not outlive that application:
`zd_ux_clipboard_owner_exit(policy, owner_id)` clears the current
clipping when the owner matches, resets it to `ZD_UX_CLIP_NONE`, and counts
`clip.lifetime_revocations`. Another application's exit leaves the
clipping untouched. Shell-owned clippings (`shell_owned = 1`) persist
across every application exit and are only removed by an explicit shell
clear (`zd_clipboard_clear` in the history core).

Tests: `test_clipboard_limits_and_lifetime`.

## 9. Selection ownership

Primary selection is exclusive: `zd_ux_selection_acquire(policy, owner_id)`
replaces the previous owner and increments `clip.selection_changes`
(`owner_id == 0` → `-22`). `zd_ux_selection_owner_exit()` clears the
selection only when the exiting owner is the current owner; a stale owner's
exit is a no-op. There is no shared/partial selection.

Tests: `test_selection_ownership`.

## 10. Focus restoration after an application crash

`zd_ux_focus_track()` records the focused window/client.
`zd_ux_focus_on_client_crash(policy, crashed_client, next_window_id,
next_client_id)`:

- if the focused client is not the crashed one, focus is unchanged;
- if it is, focus moves to the next surviving window/client and
  `focus.restorations` increments;
- if no surviving window exists — or the "next" window belongs to the
  crashed client itself — focus falls back to **none** (the shell),
  `focus.fell_back_to_none` increments, and the crashed client's window is
  never restored.

This pairs with `zd_wm_client_crashed()` in `window.c`, which invalidates
the crashed client's buffers, destroys its windows and reassigns focus
from the focus stack.

Tests: `test_focus_restoration_after_crash`.

## 11. Modal-dialog accessibility

Two layers enforce modal isolation:

1. `zd_ux_modal_push/pop/blocks` (`ux.h`) is the input-side stack
   (bounded at `ZD_UX_MODAL_STACK_MAX = 8`, overflow → `-28`). Only the
   topmost modal is addressable; every other window — including lower
   modals — is blocked. Popping the topmost restores focus eligibility and
   counts `modal.focus_restores`.
2. `zd_a11y_set_modal_root(a11y, id)` (`a11y.h`) is the accessibility-tree
   side: the modal root must be a `DIALOG` or `WINDOW` node (`-22`
   otherwise). While set, Tab/Shift-Tab traversal (`zd_a11y_focus_next/prev`)
   and `zd_a11y_focus_node` are confined to the modal subtree; a focus
   target outside it returns `-ZD_ESTATE`. Destroying the modal node or
   passing 0 clears the restriction.

Screen-reader announcements (`zd_a11y_announce`) remain available to
announce dialog content; the modal restriction affects focus only.

Tests: `test_modal_dialog_blocking` (ux), `test_modal_focus_confinement`
(a11y).

## 12. Reduced-motion behavior

`zd_ux_set_accessibility(policy, reduced_motion, high_contrast)` sets the
profile; the a11y tree independently exposes `zd_a11y_reduced_motion()`.
Under reduced motion `zd_ux_animation_ticks(policy, requested)` returns
**0** — animations are removed, not merely slowed, and the value is also
propagated to the compositor's `zd_frame_policy.reduced_motion`, where
`zd_compositor_present()` never schedules extra frames for animation. A
reduced-motion shell renders the final state directly.

Tests: `test_reduced_motion_and_high_contrast`.

## 13. High-contrast behavior

The high-contrast palette is a single switch carried through to the
compositor:

- `zd_ux_background_color()` / `zd_ux_foreground_color()` resolve to
  `0xFF000000` / `0xFFFFFFFF` when high contrast is on (normal theme is
  `0xFF101820` / `0xFFE6EAF0`);
- `zd_compositor_set_contrast(compositor, contrast)` swaps
  `background_color` and `fallback_window_color` on the compositor
  (`0xFF000000` / `0xFFFFFFFF` high contrast; `0xFF101820` / `0xFF2A6FDB`
  normal). Every background fill and fallback window fill in
  `zd_compositor_present()` reads these fields, so one setting changes
  every composited pixel, including a crashed-client fallback region;
- under high contrast, animation ticks are halved (but not removed);
  reduced motion still wins and zeroes them.

Tests: `test_reduced_motion_and_high_contrast`, and
`test_high_contrast_palette` in `test_compositor.c`.

## 14. Scaling at 1366x768 and external FHD

`zd_ux_display_profile(width, height, out)` validates the panel
(`640x480 .. 8192x8192`, else `-22`) and returns a profile:
`scale_percent = 100` for 1366x768 laptop panels and for 1920x1080
external FHD panels (the 8x8 font cells stay integral and scanout is
pixel-exact at 100%). Per-monitor scaling (125/150/200) remains available
through `zd_wm_add_monitor`'s `scale_percent` (50..400) and
`zd_wm_logical_to_physical`/`scale_x/y`. `zd_ux_scaled_dimension(physical,
scale_percent)` computes the floor logical dimension and never returns 0:

| Panel | 100% | 125% | 150% | 200% |
| --- | --- | --- | --- | --- |
| 1366x768 | 1366x768 | — | 910x512 | — |
| 1920x1080 | 1920x1080 | 1536x864 | 1280x720 | 960x540 |

Tests: `test_scaling_1366_and_fhd`.

## 15. Verification

| Gate | Command |
| --- | --- |
| UX, a11y modal and compositor contrast tests | `make BUILD=build desktop-check` |
| Section Q evidence tripwire | `python3 tools/test_ux_policy.py` |
| Ring-3 session exercise (guest boot) | `make BUILD=build -j8 elf`, boot milestone `ZEROOS: session display and input UX policy passed.` |

## 16. Limitations

- No IME engine, touch controller, hardware cursor plane or pointer
  acceleration curve beyond the bounded integer policy described here.
- Clipboard primary selection is a single owner, tracked as policy state;
  the bounded history store remains `userspace/desktop/src/clipboard.c`.
- Keyboard layouts are US and UK QWERTY with a single base-layer remap
  table; other layouts require adding an entry, not a new engine.
