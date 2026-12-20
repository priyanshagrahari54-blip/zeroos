# ZEROOS — Observability and Operations Policy (Section Z)

This document defines the observability and operations policy that closes
Section Z of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/observability.h` /
`userspace/desktop/src/observability.c` (`zd_ops_*`). It layers on the existing
watchdog engine
(`userspace/desktop/include/zeroos/desktop/watchdog.h`), session lifecycle
(`userspace/desktop/include/zeroos/desktop/lifecycle.h`), measured metrics
(`userspace/desktop/include/zeroos/desktop/metrics.h`) and reliability restart
policy (`userspace/desktop/include/zeroos/desktop/reliability.h`), and is
exercised from Ring 3 during the certified boot
(`userspace/session/session.c` step 6j, milestone
`ZEROOS: observability and operations policy passed.`). Freestanding, fixed
capacity, no heap. Error codes are the negative syscall errno subset: -22
EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.

## 1. Health states for long-lived services

Every registered service carries one explicit health state
(`enum zd_ops_health`): `ZD_OPS_HEALTH_UNKNOWN` (never registered or
unregistered), `STARTING` (registered / restarted), `READY`, `DEGRADED`
(watchdog trip), `FAILED` (crash-loop give-up) and `STOPPED`.
`zd_ops_register` starts a service in `STARTING`; `zd_ops_set_health` moves it
and refuses `UNKNOWN` and out-of-range states (-22); `zd_ops_health` reads it;
`zd_ops_health_name` renders the state; `zd_ops_unregister` clears the service
so the id reads `UNKNOWN`. Unknown ids never invent a health state.

## 2. Startup dependency graph

`zd_ops_dep_add(service, dependency, optional)` records an edge (duplicate
edge -16, self-edge -22, unknown node -2, bounded by `ZD_OPS_MAX_DEPS`).
`zd_ops_startup_order` returns a deterministic topological order with
dependencies before dependents (ties placed by slot order), refuses a graph
containing any cycle (-22) with no partial plan, and reports -28 when the
output buffer is too small. Optional dependencies do not gate startup
readiness.

## 3. Restart policy

Each service is registered with a restart policy: `ZD_OPS_RESTART_NEVER`
(restart requests refused -3), `ON_FAILURE` and `ALWAYS`, plus a restart
budget. `zd_ops_restart_request(id, now, &delay)` answers a positive delay in
milliseconds when a restart is scheduled, -16 `EBUSY` (with the remaining
delay in `*delay`) while one is pending, -3 once the budget within the health
window (`ZD_OPS_HEALTH_WINDOW_NS`) is exhausted (the service is marked
`FAILED` and counted in `stats.giveups`), and -2 for unknown ids.
`zd_ops_restart_complete` runs a due restart: before its deadline it refuses
-16; otherwise it clears the pending flag, increments the restart count and
`stats.restarts`, and returns the service to `STARTING`.

## 4. Crash-loop backoff

The restart delay doubles per restart from `ZD_OPS_BASE_BACKOFF_NS` (100 ms)
and is clamped at `ZD_OPS_MAX_BACKOFF_NS` (2 s); the effective delay is stored
in `current_backoff_ns`. When restarts exhaust the budget inside the health
window, the service is given up (`crash_loop_giveups`, `stats.giveups`) and
stays `FAILED` until an operator explicitly re-arms it (`set_health READY`).
After `ZD_OPS_HEALTH_WINDOW_NS` without a restart, the budget is restored so a
service that ran healthy for a long time may restart again.

## 5. Watchdog policy

`zd_ops_watchdog_set(id, interval_ns)` enables heartbeat monitoring (0
disables it). `zd_ops_note_heartbeat(id, now)` records a heartbeat and clears
a `DEGRADED` state back to `READY`. `zd_ops_watchdog_check(id, now)` trips
when `now - last_heartbeat > interval`: the service is marked `DEGRADED`,
`watchdog_trips` and `stats.watchdog_escalations` increment, and a restart is
requested under the service's restart policy (so a `NEVER` service tripped by
the watchdog is degraded but never scheduled for restart). `STOPPED` and
`FAILED` services are not watched.

## 6. Liveness and readiness diagnostics

`zd_ops_liveness(id, now)` answers 0 for unknown, `STOPPED` or `FAILED`
services and 0 when a heartbeat-monitored service has missed its interval for
any state; otherwise 1. `zd_ops_readiness(id)` answers 1 only when the
service is `READY` and all of its non-optional dependencies are `READY`,
counting `stats.ready_checks` and `stats.ready_failures`. Neither diagnostic
claims health it cannot see.

## 7. Resource leak detectors for debug builds

`zd_ops_init(&o, debug_build)` enables tracking only for debug builds.
`zd_ops_resource_add` / `zd_ops_resource_release` maintain per-kind counters
for files, sockets, handles, buffers, callbacks and timers and retain the
peak. `zd_ops_leak_check` returns 1 when any tracked resource is nonzero
(counted `leak_reports`), 0 when clean, and -3 `EPERM` for a release build
(which neither tracks nor reports). Over-release, negative counts and bad
kinds fail closed (-22).

## 8. Latency histograms

Each service owns an 8-bucket histogram with upper bounds 1, 4, 8, 16, 33,
100 and 500 ms plus an overflow bucket (reported as 5 s).
`zd_ops_latency_record(id, ns)` counts a sample; `zd_ops_latency_percentile`
returns the nearest-rank bucket upper bound for p in [0,100], or 0 for
unknown services, out-of-range percentiles or no samples. Histograms are
per service and never share counts.

## 9. Trace sampling

`zd_ops_trace_set(rate_pct)` sets the deterministic sampling rate in percent
(0 = off, the default; 100 = every event; > 100 refused -22).
`zd_ops_trace_decide` decides each event from its ordinal (`event 1, 1+step,
...`), so the same trace always produces the same sample set and the long-run
sample count equals the requested rate; `stats.trace_decisions` and
`trace_sampled` / `trace_events` record the decisions.

## 10. Persistent diagnostics size limit

`zd_ops_diag_append(line)` appends to a bounded diagnostics store
(`ZD_OPS_DIAG_CAP - 1` bytes usable). When a line would overflow, the oldest
complete lines are trimmed from the front (`stats`-adjacent `diag_trimmed`)
so the store never grows past its cap; a single line larger than the whole
store is refused -28, and empty/null lines -22. `zd_ops_diag_size` and
`zd_ops_diag_text` read the store; the newest line is always retained intact.

## 11. Support bundle format

`zd_ops_support_bundle(o, out, cap)` emits a versioned, self-describing
document: `ZEROOS-SUPPORT-BUNDLE v1`, `services=`, `diag_bytes=`,
`trace_rate_pct=`, then one line per live service with its `name`, `state`,
`restarts`, `giveups` and `trips`. It is deterministic (the same state
produces byte-identical output), counted in `stats.bundles`, fails -28 when
the buffer is too small rather than truncating silently, and -22 for bad
arguments.

## 12. Reproducible bug-report capture

`zd_ops_bug_report(o, out, cap)` emits `ZEROOS-BUG-REPORT v1` with only
deterministic state: `debug_build`, `trace_events`, `trace_sampled`,
`stats.restarts`, `stats.giveups`, `stats.watchdog_escalations`,
`stats.ready_failures` and the bounded `diag` tail. It contains no wall-clock
or address material, so replaying the same event sequence reproduces the same
report byte-for-byte (verified in the tests). Counted in `stats.bug_reports`.

## 13. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/observability.h`,
  `userspace/desktop/src/observability.c`.
- Tests: `userspace/desktop/tests/test_observability.c` (suite
  `observability-operations`, 12 cases: `test_ops_service_health_states`,
  `test_ops_startup_dependency_graph`, `test_ops_restart_policy`,
  `test_ops_crash_loop_backoff`, `test_ops_watchdog_policy`,
  `test_ops_liveness_readiness`, `test_ops_resource_leak_detector`,
  `test_ops_latency_histograms`, `test_ops_trace_sampling`,
  `test_ops_diagnostics_limits`, `test_ops_support_bundle_format`,
  `test_ops_reproducible_bug_report`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_observability_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6j; boot milestone
  `ZEROOS: observability and operations policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_observability_policy.py`, Makefile target
  `observability-policy-test`.
