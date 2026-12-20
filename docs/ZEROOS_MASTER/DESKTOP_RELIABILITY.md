# ZEROOS — Desktop Reliability (Section R)

This document defines the desktop reliability policy that closes Section R of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative policy core is
`userspace/desktop/include/zeroos/desktop/reliability.h` /
`userspace/desktop/src/reliability.c`,
`userspace/desktop/include/zeroos/desktop/budgets.h` /
`userspace/desktop/src/budgets.c`, and the strengthening applied to
`userspace/desktop/include/zeroos/desktop/notify.h` /
`userspace/desktop/src/notify.c`, `userspace/desktop/include/zeroos/desktop/search.h` /
`userspace/desktop/src/search.c`, and `userspace/desktop/include/zeroos/desktop/filemgr.h` /
`userspace/desktop/src/filemgr.c`. All of it is freestanding and exercised from Ring 3 during the
certified boot (`userspace/session/session.c`, milestone
`ZEROOS: session desktop reliability policy passed.`).

## 1. Shell restart without reboot

The desktop shell is the Ring-3 session process. The kernel, the storage and
network services, and every running client process are independent of it.
Restarting the shell re-launches the session process without rebooting the
machine; the shell re-creates its window manager and compositor view from the
surviving client list. `zd_restart_request(&restart, ZD_RESTART_SHELL, now,
&delay)` sanctions a restart when the budget remains, returns the backoff
delay, and counts `stats.shell_restarts`. When the budget is exhausted it
returns 0, sets `gave_up`, and marks the session degraded — no restart loop.

## 2. Window manager restart/recovery

The WM keeps the live window list outside the shell's transient state. On a
WM failure `zd_restart_request(..., ZD_RESTART_WM, ...)` sanctions a bounded,
backoff-gated restart (`stats.wm_restarts`); the re-created WM re-adopts the
compositor's surviving window list and clients re-register. Clients are
counted in `stats.reattaches` via `zd_restart_note_reattach` — no client is
killed.

## 3. Compositor restart/recovery where architecture permits

The software compositor is restartable where the scanout and pixel sources
survive the shell process: `ZD_RESTART_COMPOSITOR` restarts it, client pixel
sources re-attach and the screen re-presents. Where a client pixel source
cannot re-attach, only that window falls back to the documented
`fallback_window_color` fill (see `GRAPHICS.md`); the rest of the desktop is
unaffected. `zd_restart_complete` clears the failure, resets the backoff deadline
and leaves the restart counts as evidence.

## 4. Preserve unsaved user state only when explicitly supported

Unsaved state is **never** preserved implicitly. `zd_restart_unsaved_state
(restart, app_supports_checkpoint, app_opted_in)` preserves state (returns 1,
`stats.unsaved_preserved++`) only when the application both supports
checkpointing and explicitly opted in; every other combination discards it
(returns 0, `stats.unsaved_discarded++`). The shell never fabricates recovery
of state it was not handed.

## 5. Restart budget and backoff

Every restartable service (`ZD_RESTART_SHELL`, `WM`, `COMPOSITOR`, `INPUT`)
has an independent budget (`ZD_RESTART_DEFAULT_BUDGET = 3`). The backoff
doubles from `ZD_RESTART_BASE_BACKOFF_NS` (100 ms) per restart, capped at
`ZD_RESTART_MAX_BACKOFF_NS` (2 s). `zd_restart_ready_at` reports whether the
backoff has elapsed; `zd_restart_degraded` reports the degraded banner state.

## 6. Prevent notification storms

`notify.c` combines four defences: per-app and global token buckets
(`zd_notify_set_policy`), dedupe coalescing, grouping, and — new in Section R —
a storm detector. Consecutive rate-limited posts from one source accrue
`storm_run`; on reaching `storm_threshold` (default 8) a per-source
exponential backoff engages (`storm_backoff_until_ns`, doubling in rate
windows) and subsequent non-critical posts are suppressed immediately
(`stats.storms_suppressed`, `stats.backoff_events`) rather than queued.
Critical alerts are never suppressed. `zd_notify_storm_backoff_active`
reports whether any backoff is active at `now_ns`. A clean post resets the
run.

## 7. Prevent runaway search indexing

`search.c` already indexes incrementally in bounded slices with pause and
cancellation and never full-scans (`index_stats.full_scans` stays 0). Section
R adds `zd_search_index_set_guard(search, max_documents_per_step,
max_events_per_tick)` and `zd_search_index_advance_tick`: every
`zd_search_index_step` is clamped to the per-step ceiling regardless of the
caller's budget, and index mutations (`upsert`, `remove`, `touch`) beyond the
per-tick event limit are refused with `-ZD_EAGAIN` and counted in
`index_events_rejected`. Zero disables a guard (default behaviour unchanged).

## 8. Prevent runaway thumbnail generation

The cache core (`budgets.c`) budgets generation: `zd_budget_reserve_generation`
allows at most `budget_per_tick` resources (default 4) across all kinds per
`zd_budgets_advance_tick`; excess requests return `-11` (EAGAIN) so the shell
can defer them to a later frame rather than stall. Every generation consumes a
slot and gets a monotonically increasing generation id; `zd_budget_commit`
publishes it.

## 9. Bound thumbnail cache

`struct zd_budgets` keeps one LRU cache per kind (`THUMBNAIL`, `ICON`,
`GLYPH`). The thumbnail kind defaults to a 4 MiB byte budget and 16 entries;
`zd_budget_set_limits` configures either and shrinks immediately by evicting
LRU entries if the new limits are lower. A thumbnail larger than the kind's
whole budget is refused with `-28` (`refusals++`) instead of evicting the whole
cache. `zd_budget_lookup` returns 1 on a hit and refreshes the LRU stamp;
`zd_budget_invalidate` and `zd_budget_clear_kind` drop entries. Used bytes
never exceed the budget.

## 10. Bound icon cache

The icon kind defaults to 1 MiB / 16 entries; the same LRU, entry-cap and
oversize-refusal rules apply (`zd_budget_used(&budgets, ZD_BUDGET_ICON) <=
budget`).

## 11. Bound font/glyph cache

The glyph kind defaults to 256 KiB / 16 entries under the same rules. The
per-tick generation budget applies across all three kinds so a glyph atlas
rebuild cannot disable the thumbnail budget.

## 12. Handle inaccessible files gracefully

`filemgr.c` reports a failed directory load via `hist_state = 3`,
`last_error` (negative errno) and `stats.source_errors`. A repeated failure on
the same inaccessible path is counted separately as `stats.inaccessible` so
the shell can distinguish a one-off error from a persistent permission/IO
problem; the listing is cleared and the selection dropped rather than left
stale. A subsequent successful load clears `last_error` and increments
`stats.recovered_after_error`. `zd_fm_retry` re-attempts the current directory
without corrupting history.

## 13. Handle removable-media disappearance gracefully

`zd_fm_media_removed` marks the medium gone: the listing, truncation flag and
selection are cleared, `hist_state = 4`, `last_error = -ZD_ENODEV`,
`media_available = 0`, and `stats.media_removed++` (idempotent). While
`zd_fm_media_missing` is true, `open`, `refresh`, `retry`, `remove` and
`mkdir` fail closed with `-ZD_ENODEV` without touching any operation hook, so
no action can be applied to a different medium or stale entry. The medium's
return (`zd_fm_media_returned`, idempotent) restores `media_available`,
counts `stats.media_returned` and re-lists the current path.

## 14. Verification

Host tests (`make desktop-check`):

| Area | Test |
| --- | --- |
| restart budget/backoff/degrade | `test_reliability.c::test_restart_budget_and_backoff` |
| WM/compositor/input recovery | `test_reliability.c::test_restart_wm_compositor_input` |
| unsaved state policy | `test_reliability.c::test_restart_unsaved_state_policy` |
| LRU/limits/generation budget | `test_budgets.c` (7 tests) |
| storm backoff | `test_notify.c::test_notification_storm_backoff` |
| runaway indexing guard | `test_search.c::test_index_runaway_guard` |
| inaccessible + removable media | `test_filemgr.c` (Section R block) |

Ring-3 boot exercise: step 6c in `userspace/session/session.c` prints
`ZEROOS: session desktop reliability policy passed.` (milestone 140 in
`tools/boot_milestones.txt`). Guard:
`python3 tools/test_desktop_reliability_policy.py` (`make
desktop-reliability-policy-test`, run in CI).

## 15. Limitations

- The on-target kernel launcher (`kernel/session.c`) could not be re-run
  in the local sandbox without QEMU; its single-shot certification launcher is
  unchanged, while the policy that decides whether a restart is sanctioned is
  the same core exercised from Ring 3 and the host suite. Production restart
  wiring is the Ring-3 shell's responsibility through the same `reliability.h`
  API.
- Font/glyph caching in the render path is a byte-bounded LRU here; the
  rasteriser that fills it is the existing 8x8 font table, which is a fixed
  read-only table.
- The starvation-free scheduler is outside this section; a restarted service
  is scheduled through the existing kernel task API.
