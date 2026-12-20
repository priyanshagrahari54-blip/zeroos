# ZEROOS — Gaming / Performance Engineering Policy (Section V)

This document defines the gaming and performance-engineering policy that
closes Section V of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative policy core is
`userspace/desktop/include/zeroos/desktop/gaming_policy.h` /
`userspace/desktop/src/gaming_policy.c`, which layers measurement and
reproducibility on top of the existing FPS monitor
(`userspace/desktop/include/zeroos/desktop/fps.h`), gaming profiles
(`userspace/desktop/include/zeroos/desktop/gaming.h`), resource governor
(`userspace/desktop/include/zeroos/desktop/governor.h`) and performance
centre (`userspace/desktop/include/zeroos/desktop/perfcenter.h`). Error codes
are the plain negative syscall errno subset: -22 EINVAL, -2 ENOENT, -16 EBUSY,
-28 ENOSPC. Everything is freestanding, fixed capacity, no heap, and is
exercised from Ring 3 during the certified boot (`userspace/session/session.c`,
milestone `ZEROOS: gaming and performance policy passed.`).

## 1. Performance vs balanced vs power-save policy

`zd_gpf_mode_policy` publishes the explicit budget table for each of the
three modes — never implicit:

| mode | frame budget | target FPS | GPU budget | CPU budget |
|------|--------------|------------|------------|------------|
| `ZD_GPF_MODE_POWER_SAVE` | 33 ms | 30 | 40% | 50% |
| `ZD_GPF_MODE_BALANCED` | 16 ms | 60 | 90% | 90% |
| `ZD_GPF_MODE_PERFORMANCE` | 8 ms | 120 | 100% | 100% |

`zd_gpf_mode_set` switches modes (a switch to the same mode is not counted as
a change), `zd_gpf_mode_get` reads the current mode and
`zd_gpf_mode_frame_budget` returns the frame budget in milliseconds.
`zd_gpf_mode_auto` is the automatic power-save fallback from measured
inputs: thermal step >= 2 (thermal), memory pressure >= 80% (memory), or on
battery (battery) downgrade the session to power-save, with the reason
recorded (`struct zd_gpf_mode_state::fallback_reason`, counted in
`stats.fallbacks`). When the condition clears the mode returns to balanced.
A fallback is never silently overridden by a performance request.

## 2. CPU frequency/governor interaction

`zd_gpf_cpu_plan` converts (mode, tier) into a bounded band: `min_pct`,
`max_pct` and `step_pct` over the hardware range, never a raw frequency
write. Turbo (`ZD_GPF_CPU_TURBO`) exists only in performance mode; any other
mode clamps it to `ZD_GPF_CPU_PERFORMANCE` with the mode's own ceiling. Every
mode/tier pair guarantees `min_pct <= max_pct <= 100` and `step_pct > 0`.
`zd_gpf_cpu_set` installs the plan for the current mode and `zd_gpf_cpu_step`
advances the governor floor one step (`step_pct`) toward the ceiling, staying
inside the band.

## 3. GPU power/performance policy

`zd_gpf_gpu_configure` installs `struct zd_gpf_gpu_policy`: GPU budget
percentage (1..100), allowed effects mask, shader units per frame (1..16) and
an idle-power gate flag. A zero or over-100 budget, zero or over-16 shader
units, or a NULL policy is refused -22 and leaves the previous policy intact
(fail closed). `zd_gpf_gpu_policy` reads it back.

## 4. Background suppression scope

`zd_gpf_background_mask` returns the suppressed class mask for the current
mode: balanced suppresses defrag and telemetry; power-save suppresses sync;
performance suppresses sync, indexing, backup, telemetry, defrag and update —
**except** any class flagged `ZD_GPF_BG_NEVER_SUPPRESS`. The update class is
marked never-suppress, so a user-visible update already in flight keeps its
progress even in performance mode. `zd_gpf_background_suppressed` answers
per class (1 suppressed / 0 kept; unknown classes return 0) and counts every
check in `stats.background_checks`, `background_suppressed`,
`background_kept`.

## 5. Shader compilation scheduling

`zd_gpf_shader_submit` queues a shader (key, priority 0 background / 1
foreground, units 1..16) into the fixed 16-slot queue; duplicate keys are -16,
bad priority/units/key are -22, a full queue is -28 and counted. Rendering
calls `zd_gpf_shader_step(g, frame_idle)` once per frame: foreground shaders
drain in submission (FIFO) order within the per-frame compile budget
(`shaders.per_frame_budget`, 2 units) — a shader larger than the remaining
budget is **deferred**, never forced through, and the deferral is counted
(`stats.shader_deferrals`, `shaders.stats.deferred`). Background shaders
compile only on an idle frame (`frame_idle`) and at most one per idle frame,
empty-queue-first — they never intrude on a busy frame.
`zd_gpf_shader_pending` reports the queue depth per priority.

## 6. Asset-cache eviction

`zd_gpf_asset_put` inserts an asset into a bounded cache (16 slots, 4 MiB
byte budget, `ZD_GPF_ASSET_BUDGET`): an existing key updates in place
(replacing bytes), a single asset above the budget is -28 and counted
(`assets.stats.rejections`), and filling past either the byte budget or the
slot bound evicts the least recently used entry (`assets.stats.evictions`,
`stats.asset_evictions`). `zd_gpf_asset_get` returns 1 hit (refreshing
recency) / 0 miss; `zd_gpf_asset_bytes` reports live bytes and
`zd_gpf_asset_clear` empties the cache. The cache never exceeds its budget.

## 7. Frame-time percentile reporting

`zd_gpf_frame_record` records per-frame durations (microseconds) into a
256-sample ring. `zd_gpf_frame_report` sorts a copy of the samples and
computes p50, p95, p99, worst, the average and the **1% / 0.1% lows** as
milli-FPS, never only an average FPS: the 0.1% low is the single worst frame
converted to FPS, and the 1% low is the average of the worst ceil(1% of
samples) frames converted to FPS. With fewer than 100 samples the tail is
the worst frame. The accessors `zd_gpf_frame_p50`, `_p95`, `_p99`, `_worst`,
`_low1_fps_milli`, `_low01_fps_milli` expose the reported numbers and the
report count is tracked in `stats.percentile_reports`. Reporting with no
samples returns -2.

## 8. CPU and GPU utilization recorded separately

`zd_gpf_record_cpu` and `zd_gpf_record_gpu` store CPU and GPU utilization
(0..100%) in independent fields with independent sample counters
(`zd_gpf_cpu_pct`, `zd_gpf_gpu_pct`). Recording one never changes the other
and the two are never summed or averaged together. Out-of-range samples
(> 100) return -22.

## 9. Thermal clock behaviour

`zd_gpf_thermal_record` takes a temperature reading (0..150 °C) and applies a
hysteresis window (`ZD_GPF_THERMAL_HYSTERESIS` 3 samples): three consecutive
readings at or above 85 °C step the clock throttle down one step (max 3
steps, 20% clock per step, floor 40%); three consecutive readings at or below
70 °C step it back up. Readings inside the 70–85 °C band hold the current
step and clear both counters. `zd_gpf_thermal_step` and
`zd_gpf_thermal_clock_pct` expose the state; throttle and recovery events are
counted in `stats.thermal_events` (`thermal.throttles`, `thermal.recoveries`).

## 10. Memory pressure and paging

`zd_gpf_memory_record(total, used, paged)` computes an explicit pressure
percentage (`used / total`, 0..100, `zd_gpf_memory_pressure`) and stores the
paged bytes; a zero total or used > total is -22. `zd_gpf_paging_record`
accumulates page-in and page-out operation counters and sets the paging-active
flag whenever the last record moved pages (`zd_gpf_paging_active`). All
counters are 64-bit.

## 11. Load times recorded separately from runtime FPS

`zd_gpf_load_record(load_us, is_level)` records a load duration into the
load-time structure (total, last, worst, loads, level vs asset counts) —
completely separate from the frame samples, so a load-time regression never
masks or inflates runtime FPS. `zd_gpf_shader_warm_record` records shader
warm-up time separately. A zero load duration is -22.

## 12. Cold-boot and warm-cache repetitions

`zd_gpf_bench_record` records a run tagged with its phase
(`ZD_GPF_BENCH_COLD` or `ZD_GPF_BENCH_WARM`), capturing the current
configuration hash, the measured average FPS, 1% low, p99 and last load time.
The two phases are counted separately (`stats.cold_runs`, `stats.warm_runs`,
`zd_gpf_bench_phase_count`) and the same phase may be repeated. A run with no
configuration is -16 and a run with no frame samples is -22, both counted in
`stats.benchmark_rejects`. `zd_gpf_bench_both_phases` reports 1 only when both
phases have at least one run **under the current configuration hash** — a
configuration change invalidates the earlier pair.

## 13. Reproducible benchmark configurations

`zd_gpf_config_begin` establishes a named configuration with resolution,
target FPS, mode, seed, vsync and build hash. Every field is required and
bounded (resolution 1..8192 per axis, target FPS 1..480, seed and build hash
non-zero, non-empty name) — a missing or out-of-range field is -22 and
counted (`stats.config_rejects`). The `hash` is a deterministic FNV-1a over
the named fields in field order, so two runs are comparable only when their
fingerprints match: `zd_gpf_config_comparable` returns 1 only for two active
configurations with identical hashes, and `zd_gpf_config_hash` exposes the
fingerprint. Two runs under different hashes are explicitly not comparable.

## 14. Evidence

- Tests: `userspace/desktop/tests/test_gaming_policy.c` (suite
  `gaming-performance-policy`, 11 cases: `test_gpf_mode_policy`,
  `test_gpf_cpu_governor`, `test_gpf_gpu_policy`,
  `test_gpf_background_suppression`, `test_gpf_shader_scheduling`,
  `test_gpf_asset_cache`, `test_gpf_frame_percentiles`,
  `test_gpf_utilization_separate`, `test_gpf_thermal_and_memory`,
  `test_gpf_load_times`, `test_gpf_reproducible_benchmarks`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_gaming_policy_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6g; boot milestone
  `tools/boot_milestones.txt` line `ZEROOS: gaming and performance policy
  passed.`
- Guard: `tools/test_gaming_policy.py` (invariants over the core, tests,
  session exercise, boot milestone, docs and ledger), Makefile target
  `gaming-policy-test`.
