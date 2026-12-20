# ZEROOS — Browser / Untrusted Content Policy (Section T)

This document defines the browser and untrusted-content policy that closes
Section T of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative policy core is
`userspace/desktop/include/zeroos/desktop/browser_policy.h` /
`userspace/desktop/src/browser_policy.c`, which builds on the existing URL
parser (`userspace/desktop/include/zeroos/desktop/url.h` /
`userspace/desktop/src/url.c`), the browser engine
(`userspace/desktop/include/zeroos/desktop/browser.h` /
`userspace/desktop/src/browser.c`), the download manager
(`userspace/desktop/include/zeroos/desktop/downloads.h` /
`userspace/desktop/src/downloads.c`), the PDF reader
(`userspace/desktop/include/zeroos/desktop/pdf.h` /
`userspace/desktop/src/pdf.c`) and the sandbox profile core
(`userspace/desktop/include/zeroos/desktop/sandbox.h` /
`userspace/desktop/src/sandbox.c`). Error codes use the plain negative
syscall errno subset: -22 EINVAL, -2 ENOENT, -3 EPERM, -11 EAGAIN, -16 EBUSY,
-28 ENOSPC. Everything is freestanding, fixed capacity, no heap, and is
exercised from Ring 3 during the certified boot (`userspace/session/session.c`,
milestone `ZEROOS: browser untrusted content policy passed.`).

## 1. Origin identity

An origin (`struct zd_bp_origin`) is the tuple **scheme + lowercase host +
effective port** materialised into a canonical string
`scheme://host:port`. `zd_bp_origin_parse` uses the shared URL parser and
rejects non-navigable schemes (`javascript:`, `data:`), user-info trickery,
control bytes and malformed percent escapes with -22 and an invalid origin
(fail closed). The effective port is the explicit port or the scheme default
(80/443). `about:blank` produces a valid but **opaque** origin whose canonical
form is `about:blank`; `zd_bp_origin_valid` and `zd_bp_origin_opaque` expose
the two bits separately.

## 2. Same-origin isolation

`zd_bp_origin_same` compares the canonical strings but returns 0 unless both
origins are valid and non-opaque. An opaque origin is same-origin with
**nothing** — not even with another opaque origin. `zd_bp_origin_child`
computes a child frame's origin from its opener: `about:blank` inherits the
opener's origin exactly, and any other URL parses its own origin. An opaque
opener can only produce opaque children, so an opaque document never passes
privilege to a child.

## 3. Storage quotas

`struct zd_bp_storage` holds bounded per-origin stores (`ZD_BP_STORE_SLOTS` 8)
in three kinds (`ZD_BP_STORE_KINDS` 3 — local, cache, session). Each origin
gets a default quota of 8 MiB (`ZD_BP_STORAGE_DEFAULT_QUOTA`) against a global
budget of 64 MiB (`ZD_BP_STORAGE_TOTAL_BUDGET`). `zd_bp_storage_charge`
rejects a charge that would exceed the origin quota or the global budget with
-28 and charges nothing (`stats.quota_rejections` / `stats.total_rejections`).
`zd_bp_storage_release`, `zd_bp_storage_origin_used`,
`zd_bp_storage_origin_quota`, `zd_bp_storage_set_quota`,
`zd_bp_storage_clear_origin` and `zd_bp_storage_clear_all` manage the stores.
`zd_bp_storage_accessible` is the cross-origin isolation check: a store owned
by an origin is reachable only from a same-origin requester, so opaque or
foreign origins are denied.

## 4. Permission persistence

`struct zd_bp_permissions` stores bounded grants (`ZD_BP_PERM_SLOTS` 16) for
the permission set GEOLOCATION, CAMERA, MICROPHONE, NOTIFICATIONS,
CLIPBOARD. `zd_bp_permission_set` stores `ZD_BP_PERM_DENIED`,
`ZD_BP_PERM_SESSION` or `ZD_BP_PERM_PERSISTENT`; a denial removes any existing
grant and is counted. `zd_bp_permission_check` answers whether a permission is
granted in the current session. `zd_bp_permissions_new_session` is the
session boundary: every SESSION grant is revoked (counted in
`revoked_at_session_end`) while PERSISTENT grants survive into the new
session; `zd_bp_permission_persisted_count` reports the surviving count.

## 5. Download quarantine

Every download starts in `ZD_BP_DL_QUARANTINED` (`zd_bp_download_begin`, up to
`ZD_BP_DL_MAX` 8 concurrent items, total quarantine bytes capped at
`ZD_BP_DL_QUARANTINE_BYTES` 128 MiB — over budget is -28 and nothing is
recorded). A URL that does not parse to the claiming origin is rejected -22.
`zd_bp_download_scan` records the scan verdict: safe -> `ZD_BP_DL_CLEAN`,
unsafe -> `ZD_BP_DL_DANGEROUS`. `zd_bp_download_release` releases only a CLEAN
item into `ZD_BP_DL_RELEASED`; a QUARANTINED item returns -16, a DANGEROUS
item is blocked (`ZD_BP_DL_BLOCKED`, counted), and nothing else transitions.

## 6. Executable-download handling

`zd_bp_filename_is_executable` flags any filename whose extension is on the
dangerous list (`.exe`, `.msi`, `.bat`, `.cmd`, `.com`, `.scr`, `.ps1`,
`.sh`, `.jar`, `.app`, ...), any name containing a path separator (`/` or
`\`), and any name with a missing or empty extension (default unsafe: an
unknown extension is treated as executable). An executable download is never
released without an explicit `user_confirmed` flag; with it, it is released as
`ZD_BP_DL_RELEASED` but `zd_bp_download_may_open` still returns 0 for
executable or dangerous/blocked items. Nothing in this core opens files
itself.

## 7. Popup and background limits

`zd_bp_popup_request` enforces a user-gesture gate: without a gesture it
returns -3 and is counted (`denied_no_gesture`). With a gesture, each origin
gets `ZD_BP_POPUP_BUDGET` (3) popups per `ZD_BP_POPUP_WINDOW_TICKS` (100
ticks) sliding window; over the budget returns -11 (`denied_budget`).
`zd_bp_background_register`/`unregister` keep at most
`ZD_BP_BG_MAX_PER_ORIGIN` (2) background tabs per origin and
`ZD_BP_BG_MAX_TOTAL` (8) in total, returning -28 when full. Background timers
are throttleable: `zd_bp_timer_interval(background)` returns the base
interval (1 tick foreground) or `ZD_BP_BG_TIMER_INTERVAL` (10 ticks
background).

## 8. Renderer process memory limits

`struct zd_bp_renderers` tracks up to `ZD_BP_RENDERER_MAX` (8) renderer
processes. Each has a limit of `ZD_BP_RENDERER_MEMORY_LIMIT` (256 MiB) and the
engine as a whole is capped at `ZD_BP_RENDERER_TOTAL_LIMIT` (512 MiB).
`zd_bp_renderer_charge` exceeding the per-renderer limit OOM-kills that
renderer (`oom_killed=1`, its bytes are released, `stats.oom_events`++)
and returns -28; a killed renderer refuses further charges with -16. A charge
that would exceed the total limit returns -28 and charges nothing. A renderer
tracks the origin it serves and `zd_bp_renderer_release` frees it.

## 9. Crash-loop handling

`struct zd_bp_crashes` tracks crashes per origin inside a `ZD_BP_CRASH_WINDOW_TICKS`
(100 tick) window. `zd_bp_crash_report` returns 1 when an automatic reload is
allowed; when `ZD_BP_CRASH_LIMIT` (3) crashes occur inside the window the
origin enters a crash loop and auto-reload is suppressed (return 0, backoff
set from `ZD_BP_CRASH_BASE_BACKOFF_TICKS` 10 and doubling for each further
loop report). `zd_bp_crash_may_reload` reports whether auto-reload is
currently allowed at a tick, and `zd_bp_crash_in_loop` whether the origin is
in a loop. `zd_bp_crash_user_reload` is the explicit user reload: it returns
-16 while the backoff is still pending, and clears the loop and restarts the
window once the backoff has elapsed.

## 10. Browser update rollback

`struct zd_bp_update` holds the active browser build version, the previous
good build and the version that failed health. `zd_bp_update_activate`
promotes a new version (current becomes `previous`) and refuses a version
that previously failed its health check (-3, counted in
`stats.rejected_versions`) or equals the current version (-22).
`zd_bp_update_health` records the health check: healthy returns 0;
unhealthy rolls back to `previous`, records the failed version and returns 1
(`stats.rollback_events`). If there is no previous build to roll back to it
returns -16. A failed version can never be activated again.

## 11. Malformed content validators

Bounded, fail-closed scanners never read past their input length:

- `zd_bp_scan_html` counts `<script` blocks, `on*=` event handlers and
  `javascript:` values, caps element nesting at 128 (-22 beyond) and
  truncates inputs over `ZD_BP_SCAN_MAX_BYTES` (64 KiB, `truncated=1`).
  `zd_bp_sanitize_html` produces a hazard-free copy: it drops
  `<script>...</script>` blocks (an unterminated script block is dropped to
  the end), strips `on*` attributes and drops `javascript:` attribute values;
  it returns the sanitized length and always NUL-terminates the output.
- `zd_bp_scan_css` requires balanced braces, a depth cap of 64, rejects
  `expression(` and `javascript:` with -22 and rejects an unterminated comment.
- `zd_bp_scan_js` requires strings and comments to terminate, caps nesting
  depth at 64 and rejects a token run longer than 64 characters.
- `zd_bp_scan_media` validates RIFF/WAVE declared sizes and walks ISO-BMFF
  box lengths: any box smaller than its 8-byte header or extending past the
  buffer is rejected -22.
- `zd_bp_scan_font_glyph` accepts only the printable glyph range 0x20-0x7E.
- PDF parsing (the existing `zd_pdf_open`) is exercised in the test suite with
  malformed `%PDF` headers, bad cross-reference offsets and truncated streams,
  and the deterministic fuzz loop drives the HTML/CSS/JS sanitizers and media
  scanner with pseudo-random inputs asserting bounded work and no crash.

## 12. Renderer escape assumptions

`zd_bp_renderer_sandbox_mask` is `(1u << ZD_SB_DISPLAY)` — display output
only. `zd_bp_renderer_sandbox_provision` installs (idempotently, restoring
least privilege over `ZD_SB_ALL`) the `renderer` sandbox profile in a sandbox
core. `zd_bp_renderer_sandbox_check` wraps `zd_sandbox_check` for the
`renderer` profile: display classes return 0; filesystem read/write, network
client/server, process spawn, audio, raw devices and unknown classes all
return -1 (denied, audited through the sandbox audit ring, counted in
`sandbox.stats.denied` / `rejected`). The test suite drives
`userspace/desktop/tests/test_browser_policy.c::test_bp_renderer_sandbox`
(covering every escape class, the null sandbox, and re-provisioning after the
profile is widened) and checks the audit ring.

## 13. Evidence

- Tests: `userspace/desktop/tests/test_browser_policy.c` (suite
  `browser-untrusted-content-policy`, 12 cases: `test_bp_origin`,
  `test_bp_storage`, `test_bp_permissions`, `test_bp_downloads`,
  `test_bp_popups_background`, `test_bp_renderer_memory`,
  `test_bp_crash_loop`, `test_bp_update_rollback`, `test_bp_malformed_html`,
  `test_bp_malformed_css_js_media_font`, `test_bp_pdf_and_fuzz`,
  `test_bp_renderer_sandbox`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_browser_policy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6e; boot milestone
  `tools/boot_milestones.txt` line `ZEROOS: browser untrusted content policy
  passed.`
- Guard: `tools/test_browser_policy.py` (invariants over the core, tests,
  session exercise, boot milestone, docs and ledger), Makefile target
  `browser-policy-test`.
