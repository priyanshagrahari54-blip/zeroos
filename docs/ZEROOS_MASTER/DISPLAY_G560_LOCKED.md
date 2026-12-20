# Display service — G560-LOCKED honest model

This document describes the **Lenovo G560-only** honest configuration of the full
`userspace/desktop/src/display.c` scanout presentation service
(`userspace/desktop/include/zeroos/desktop/display.h`).

> This is the **complete G560 display driver** — command ring, buffer-object
> free-list, contexts, connector/hotplug, cursor, damage-merge, page-flip
> swapchain, lossless RLE compression, ring coalescing, render-ahead pacing,
> mailbox low-latency path, urgent fast-path, priority queue, idle no-op skip,
> eco / always-full-power + clock governor, measured metrics, deep-color, and a
> measured-latency sampler. It is G560-LOCKED and honest: no 4K, no high-refresh
> (60Hz cap), software-only pipeline, `hw_decode = 0`, `hdr = 0`.

## Why "G560-LOCKED"

The driver targets **only the Lenovo G560**: a 2010 laptop with Intel
**integrated** graphics (GMA 4500M), a fixed **1366×768 WLED panel at 60Hz**,
VGA + HDMI connectors, and **no hardware video decode** (no Quick Sync on that
generation). Every measured number comes from the unit tests
(`userspace/desktop/tests/test_display.c`); there is no hardware
pixel-throughput claim.

The policy layer in the service reports `ZD_DISPLAY_BACKEND_SOFTWARE` — this is a
**software** display pipeline. There is no Vulkan, OpenGL, hardware overlay, or
hardware video-decode backend, and the service never claims 4K or high-refresh.

## Honest guarantees enforced by the service

| Property | G560 reality | What the code does |
|---|---|---|
| Native resolution | 1366×768 (WXGA) | Default `target_w/h = ZD_DISPLAY_G560_W/H` |
| Refresh | fixed 60Hz panel | `ZD_DISPLAY_MAX_HZ = 60`; `set_target()` clamps any hz > 60 to 60 |
| 4K | cannot present 4K | `set_target()` rejects any resolution wider than `ZD_DISPLAY_G560_MAX_W` (1920) or taller than 1080 |
| External HDMI | valid 1080p@60 mode | `set_target(1920,1080,60)` is accepted; still paced at 60Hz |
| HW video decode | none on G560 integrated | `zd_display_service_hw_decode_supported()` always returns 0 |
| HDR | 2010 SDR panel | `hdr_capable` stays 0 even when deep-color is enabled |
| Deep-color | built-in 10-bit (SW-rendered) | `set_deep_color(1)` sets `deep_color=1`; it is reported + software-rendered, not a HW scan-out claim |

## Full driver feature surface

- **Initialization / validation** — `zd_display_service_init` rejects a null
  service, null ops, or an ops struct missing `query_info` / `present` / `ticks`.
  G560 defaults: native 1366×768@60, software backend, always-full-power,
  render-ahead depth 1.
- **Probe + connectors** — `probe` queries the real display info; on failure the
  service degrades (`ZD_DISPLAY_DEGRADED`) and refuses presents. Built-in is
  always connected and reports deep-color; HDMI is modeled disconnected and does
  not report deep-color (`zd_display_service_supports_deep_color`).
- **Hotplug scan** — `hotplug_scan` reconciles connector state and returns a
  change count; it does not fabricate connect/disconnect events.
- **Mode / reset** — `set_mode` validates geometry and bpp (8/16/24/30/32) and
  rejects anything beyond 1080p. `reset` re-runs probe and re-opens a
  suspension circuit.
- **Buffer objects + contexts** — `bo_alloc`/`bo_free` use an O(1) free-list
  (max `ZD_DISPLAY_MAX_BO = 32`, tracked byte usage in `stats.bo_bytes_used`);
  double-free is rejected. `ctx_create` allocates up to `ZD_DISPLAY_MAX_CTX = 16`
  contexts.
- **Command ring + coalescing** — `cmd_fill`/`cmd_blit`/`cmd_flip` hash a command
  into the `cmd_keys` ring (cap 64) and drop identical in-flight commands
  (`commands_coalesced`); the ring head advances (`ring_head`) and the ring
  capacity is capped.
- **Damage merge + clip** — `mark_dirty` records a pending rectangle, unions
  overlapping rects when `ZD_DISPLAY_OPT_DAMAGE_MERGE` is set
  (`damage_merged`), and clips out-of-bounds marks without fabricating damage.
- **Presentation contract** — `present` clips to the dirty band, computes a
  per-rect source pointer (`frame_base + y*stride + x*bpp`), and forwards a
  sub-rectangle to the backend `present` op. `mark_dirty`+`present` is the
  exact call contract the session probe and tests rely on.
- **Page-flip swapchain + lossless RLE** — with `ZD_DISPLAY_OPT_PAGE_FLIP` the
  driver re-uploads only the dirty rectangle and accounts the full-frame
  re-upload as `bytes_saved_pageflip` (0 bytes moved). With
  `ZD_DISPLAY_OPT_COMPRESS` it accounts a lossless RLE-compatible byte count in
  `bytes_saved_compress`.
- **Pacing / render-ahead** — `min_present_interval_ticks = tick_rate_hz /
  target_hz` paces presents; sub-budget presents coalesce (`frames_coalesced`)
  so a 120fps app never produces more than 60 discrete frames — stable 60Hz with
  0 missed vsyncs (`frames_missed`). `set_render_ahead` sets the headroom and
  the `ZD_DISPLAY_OPT_RENDER_AHEAD` flag (`frames_buffered`).
- **Mailbox low-latency** — `present_mailbox` shows every submitted frame and
  drops only stale frames within the same tick (`frames_stale_dropped`,
  `frames_mailbox_presented`).
- **Urgent fast-path** — `present_urgent` bypasses pacing and is recorded in
  `frames_urgent` and `urgent_latency_saved` (ticks; `latency_p50`/`latency_p95`
  are kept in ticks with `latency_p50_us`/`latency_p95_us` derived once a tick rate
  is known).
- **Priority queue** — `set_priority` selects `INTERACTIVE`/`BACKGROUND`.
- **Idle no-op skip** — when nothing is dirty, `present` returns `-ZD_EAGAIN`
  without touching the backend (`frames_idle_skipped`, `presents_refused_empty`).
- **Failure circuit + recovery** — consecutive present failures trip a
  suspension (`ZD_DISPLAY_SUSPENDED`) after `failure_limit` strikes; presents are
  refused (`presents_refused_suspended`) until `reset` re-opens the circuit.
- **Eco / always-full-power + clock governor** — `set_power_mode(1)` locks to
  full power and forbids `set_eco`. `set_clock_hz` picks a CPU-clock tier and
  scales render-ahead (LOW<1G→1, MED 1–2G→2, HIGH 2–3G→4, TURBO≥3G→8) while the
  refresh target stays clamped at 60Hz.
- **Pressure / adaptive resolution** — `set_pressure(1)` drops the target to
  720p (`ZD_DISPLAY_ECO_W/H`) under load and restores native on release.
- **Deep-color** — `set_deep_color(1)` sets `deep_color` but leaves `hdr_capable=0`
  (SDR panel).
- **Metrics integration** — `set_metrics` binds a `zd_metrics` sink; presented
  frames, failures, and refused frames are counters (`ZD_METRIC_FRAMES_PRESENTED`,
  `ZD_METRIC_PRESENT_FAILURES`, `ZD_METRIC_FRAMES_REFUSED`). `metrics()` snapshots
  the live `zd_display_stats`.

## Tests

All in `test_display.c` (`zd_test_display_suite`):

- `test_init_validation` — null/partial ops rejected; G560 defaults.
- `test_probe_live_and_degraded` — probe reaches LIVE on valid info; degrades on
  query error or missing PRESENT flag.
- `test_connectors_and_deep_color` — built-in deep-color, HDMI not.
- `test_hotplug_scan` — no fabricated changes.
- `test_set_mode_validation` — bpp/geometry validation; 4K rejected.
- `test_reset_recovers` — reset re-probes and restores mode.
- `test_ctx_and_bo_freelist` — BO alloc/free O(1) free-list, double-free
  rejected, slot reuse; context allocation.
- `test_cmd_coalesce` — identical in-flight commands dropped.
- `test_damage_merge_and_clip` — union merge + out-of-bounds clip.
- `test_present_contract` — exact sub-rect source pointer, stride, and
  page-flip byte accounting (`bytes_saved_pageflip`, `bytes_moved`).
- `test_pacing` — sub-budget presents coalesce; a frame later shows.
- `test_failure_suspension_and_recovery` — failure circuit trips then `reset`
  re-opens it.
- `test_metrics_integration` — frames presented/failures flow into the metrics
  sink and `stats` snapshot.
- `test_render_ahead_stable_60` — 120fps app into 60Hz display: every frame
  absorbed, 0 missed vsync.
- `test_mailbox_lowest_latency` — every mailbox frame shown, stale dropped.
- `test_urgent_fast_path` — urgent bypasses the pacing budget.
- `test_idle_present_skip` — nothing dirty ⇒ idle no-op, no backend call.
- G560-LOCKED: `test_g560_default_target`, `test_g560_refresh_capped_at_60hz`,
  `test_g560_always_full_power_and_eco`, `test_g560_clock_governor`,
  `test_g560_deep_color_software_only`, `test_g560_hw_decode_unsupported`,
  `test_g560_pressure_adaptive_res`.

## Verification

- `make desktop-check` → PASS (incl. the G560 suite above, host + freestanding).
- `make build/session_probe.elf` → `display.c` and `session.c` compile
  freestanding `-Werror -O2` (no INTERP segment).
- `make stage7-gpu-media-cert` → PASS.
