#ifndef ZEROOS_DESKTOP_GAMING_POLICY_H
#define ZEROOS_DESKTOP_GAMING_POLICY_H

/* Gaming / performance engineering policy (Section V of
 * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md).
 *
 * Closes the performance-engineering questions on top of the existing FPS
 * monitor (`userspace/desktop/include/zeroos/desktop/fps.h`), gaming
 * profiles (`userspace/desktop/include/zeroos/desktop/gaming.h`), resource
 * governor (`userspace/desktop/include/zeroos/desktop/governor.h`) and
 * performance centre (`userspace/desktop/include/zeroos/desktop/perfcenter.h`):
 *
 *   - performance / balanced / power-save policy with explicit budgets and
 *     the automatic power-save fallback when running on battery/thermal;
 *   - CPU frequency/governor interaction (desired tier and step plan, never a
 *     raw frequency write);
 *   - GPU power/performance policy (shader/lighting/effects budget);
 *   - background suppression scope (which background classes pause under a
 *     performance mode, and which never pause);
 *   - shader compilation scheduling (foreground frame-credit queue, compile
 *     budget per frame, background compile only when idle);
 *   - asset-cache eviction (bounded byte budget, LRU by last use);
 *   - frame-time percentile reporting — p50/p95/p99/worst and **1%/0.1%
 *     lows**, not only an average FPS;
 *   - CPU and GPU utilization recorded separately (never summed);
 *   - thermal clock behaviour (throttle steps with a hysteresis window);
 *   - memory pressure and paging counters;
 *   - load times recorded separately from runtime FPS;
 *   - cold-boot and warm-cache benchmark repetitions kept apart;
 *   - reproducible benchmark configurations (a named, seeded configuration
 *     fingerprint so two runs are comparable or explicitly not).
 *
 * Documented in docs/ZEROOS_MASTER/GAMING_PERFORMANCE_POLICY.md. Freestanding,
 * fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM,
 * -16 EBUSY, -28 ENOSPC. */

#include <stdint.h>
#include <zeroos/desktop/gaming.h>

#define ZD_GPF_SAMPLE_CAP 256U
#define ZD_GPF_BG_CLASSES 6U
#define ZD_GPF_SHADER_SLOTS 16U
#define ZD_GPF_ASSET_SLOTS 16U
#define ZD_GPF_ASSET_KEY_CAP 24U
#define ZD_GPF_ASSET_BUDGET (4ULL * 1024ULL * 1024ULL)
#define ZD_GPF_SHADER_COMPILE_BUDGET 2U
#define ZD_GPF_THERMAL_HYSTERESIS 3U
#define ZD_GPF_CONFIG_CAP 32U

/* performance modes (mirrors the gaming modes, explicit budgets) */
enum zd_gpf_mode {
    ZD_GPF_MODE_POWER_SAVE = 0,
    ZD_GPF_MODE_BALANCED = 1,
    ZD_GPF_MODE_PERFORMANCE = 2
};

/* background work classes that a performance mode may suppress */
enum zd_gpf_bg_class {
    ZD_GPF_BG_SYNC = 0,
    ZD_GPF_BG_INDEXING,
    ZD_GPF_BG_BACKUP,
    ZD_GPF_BG_TELEMETRY,
    ZD_GPF_BG_DEFRAG,
    ZD_GPF_BG_UPDATE,
    ZD_GPF_BG_COUNT
};

/* background suppression scope: which classes a mode pauses */
#define ZD_GPF_BG_MASK_NONE 0U
#define ZD_GPF_BG_MASK_POWER_SAVE (1U << ZD_GPF_BG_SYNC)
#define ZD_GPF_BG_MASK_BALANCED \
    ((1U << ZD_GPF_BG_DEFRAG) | (1U << ZD_GPF_BG_TELEMETRY))
#define ZD_GPF_BG_MASK_PERFORMANCE \
    ((1U << ZD_GPF_BG_SYNC) | (1U << ZD_GPF_BG_INDEXING) | \
     (1U << ZD_GPF_BG_BACKUP) | (1U << ZD_GPF_BG_TELEMETRY) | \
     (1U << ZD_GPF_BG_DEFRAG) | (1U << ZD_GPF_BG_UPDATE))
/* A background class that must never be suppressed: a user-visible operation
 * already in flight keeps its progress even in performance mode. */
#define ZD_GPF_BG_NEVER_SUPPRESS (1U << ZD_GPF_BG_UPDATE)

struct zd_gpf_mode_policy {
    enum zd_gpf_mode mode;
    uint32_t frame_budget_ms;      /* 8 / 16 / 33 */
    uint32_t target_fps;
    uint32_t gpu_budget_pct;       /* 0..100 of the GPU budget */
    uint32_t cpu_budget_pct;
    uint32_t background_mask;      /* suppressed classes */
};

struct zd_gpf_mode_state {
    enum zd_gpf_mode mode;
    uint32_t auto_fallback;        /* 1 when downgraded to power-save */
    uint32_t fallback_reason;      /* enum zd_gpf_fallback_reason */
    uint32_t changes;
};

enum zd_gpf_fallback_reason {
    ZD_GPF_FALLBACK_NONE = 0,
    ZD_GPF_FALLBACK_BATTERY,
    ZD_GPF_FALLBACK_THERMAL,
    ZD_GPF_FALLBACK_MEMORY
};

/* CPU frequency / governor interaction: a desired tier and a step plan, never
 * a raw frequency write. */
enum zd_gpf_cpu_tier {
    ZD_GPF_CPU_IDLE = 0,
    ZD_GPF_CPU_BALANCED,
    ZD_GPF_CPU_PERFORMANCE,
    ZD_GPF_CPU_TURBO
};

struct zd_gpf_cpu_plan {
    enum zd_gpf_cpu_tier tier;
    uint32_t min_pct;              /* 0..100 of the hardware range */
    uint32_t max_pct;
    uint32_t step_pct;             /* governor step size */
};

/* GPU power / performance policy */
struct zd_gpf_gpu_policy {
    uint32_t gpu_budget_pct;       /* 0..100 */
    uint32_t effects_allowed;      /* ZD_EFFECT_* mask (governor.h) */
    uint32_t shader_units_per_frame;
    uint32_t idle_power_gate;      /* 1 = gate idle GPU work */
};

/* shader compilation scheduling */
struct zd_gpf_shader_slot {
    uint32_t in_use;
    char key[ZD_GPF_ASSET_KEY_CAP];
    uint32_t priority;             /* 0 = background, 1 = foreground */
    uint32_t units;
    uint32_t compiled;
    uint32_t submitted_seq;
};

struct zd_gpf_shader_queue {
    struct zd_gpf_shader_slot slots[ZD_GPF_SHADER_SLOTS];
    uint32_t next_seq;
    uint32_t per_frame_budget;     /* foreground units per frame */
    uint32_t background_only_when_idle;
    struct {
        uint32_t submitted;
        uint32_t compiled_foreground;
        uint32_t compiled_background;
        uint32_t deferred;
        uint32_t rejected;
    } stats;
};

/* asset cache with bounded bytes and LRU eviction */
struct zd_gpf_asset {
    uint32_t in_use;
    char key[ZD_GPF_ASSET_KEY_CAP];
    uint64_t bytes;
    uint32_t last_use;
    uint32_t uses;
};

struct zd_gpf_asset_cache {
    struct zd_gpf_asset entries[ZD_GPF_ASSET_SLOTS];
    uint64_t bytes;
    uint64_t budget;
    uint32_t tick;
    struct { uint32_t hits, misses, evictions, rejections; } stats;
};

/* frame samples with percentiles and 1%/0.1% lows */
struct zd_gpf_frame_stats {
    uint32_t frame_us[ZD_GPF_SAMPLE_CAP];
    uint32_t count;
    uint32_t head;
    uint64_t frames;
    uint32_t p50_us;
    uint32_t p95_us;
    uint32_t p99_us;
    uint32_t worst_us;
    uint32_t avg_us;
    uint32_t low1_fps_milli;       /* the 1% low, milli-FPS */
    uint32_t low01_fps_milli;      /* the 0.1% low, milli-FPS */
    uint32_t avg_fps_milli;
};

/* utilisation recorded separately */
struct zd_gpf_utilization {
    uint32_t cpu_pct;
    uint32_t gpu_pct;
    uint32_t cpu_samples;
    uint32_t gpu_samples;
};

/* thermal clock behaviour */
struct zd_gpf_thermal {
    uint32_t temperature_c;
    uint32_t throttle_step;        /* 0 none, 1..3 clock steps */
    uint32_t hot_samples;
    uint32_t cool_samples;
    uint32_t clock_pct;            /* 100 = full clock */
    uint32_t throttles;
    uint32_t recoveries;
};

/* memory pressure and paging */
struct zd_gpf_memory {
    uint64_t total_bytes;
    uint64_t used_bytes;
    uint64_t paged_bytes;
    uint64_t page_in_ops;
    uint64_t page_out_ops;
    uint32_t pressure_pct;         /* 0..100 */
    uint32_t paging_active;
};

/* load times kept apart from runtime FPS */
struct zd_gpf_load_time {
    uint32_t loads;
    uint32_t level_loads;
    uint32_t asset_loads;
    uint64_t total_load_us;
    uint32_t last_load_us;
    uint32_t worst_load_us;
    uint32_t shader_warm_us;
};

/* cold-boot vs warm-cache benchmark repetition */
enum zd_gpf_bench_phase {
    ZD_GPF_BENCH_COLD = 0,
    ZD_GPF_BENCH_WARM
};

struct zd_gpf_bench_run {
    uint32_t in_use;
    uint32_t run_id;
    enum zd_gpf_bench_phase phase;
    uint32_t avg_fps_milli;
    uint32_t low1_fps_milli;
    uint32_t p99_us;
    uint32_t load_us;
    uint32_t config_hash;
    uint64_t recorded_seq;
};

#define ZD_GPF_BENCH_RUNS 8U

struct zd_gpf_bench {
    struct zd_gpf_bench_run runs[ZD_GPF_BENCH_RUNS];
    uint32_t count;
    uint32_t next_run;
    uint64_t next_seq;
    struct {
        uint32_t cold_runs;
        uint32_t warm_runs;
        uint32_t rejected;
    } stats;
};

/* reproducible benchmark configuration */
struct zd_gpf_config {
    uint32_t active;
    uint32_t hash;
    char name[ZD_GPF_CONFIG_CAP];
    uint32_t resolution_w;
    uint32_t resolution_h;
    uint32_t target_fps;
    enum zd_gpf_mode mode;
    uint32_t seed;
    uint32_t vsync;
    uint32_t build_hash;
};

struct zd_gpf {
    struct zd_gpf_mode_state mode_state;
    struct zd_gpf_cpu_plan cpu;
    struct zd_gpf_gpu_policy gpu;
    struct zd_gpf_shader_queue shaders;
    struct zd_gpf_asset_cache assets;
    struct zd_gpf_frame_stats frames;
    struct zd_gpf_utilization util;
    struct zd_gpf_thermal thermal;
    struct zd_gpf_memory memory;
    struct zd_gpf_load_time load;
    struct zd_gpf_bench bench;
    struct zd_gpf_config config;
    struct {
        uint32_t mode_changes;
        uint32_t fallbacks;
        uint32_t background_checks;
        uint32_t background_suppressed;
        uint32_t background_kept;
        uint32_t shader_deferrals;
        uint32_t asset_evictions;
        uint32_t percentile_reports;
        uint32_t thermal_events;
        uint32_t load_records;
        uint32_t config_rejects;
        uint32_t benchmark_rejects;
    } stats;
};

void zd_gpf_init(struct zd_gpf *g);

/* ---- mode policy (performance vs balanced vs power-save) ---- */
void zd_gpf_mode_policy(enum zd_gpf_mode mode,
                        struct zd_gpf_mode_policy *out);
int zd_gpf_mode_set(struct zd_gpf *g, enum zd_gpf_mode mode);
enum zd_gpf_mode zd_gpf_mode_get(const struct zd_gpf *g);
/* Automatic power-save fallback from measured inputs: battery + thermal +
 * memory pressure. A power mode never overrides an explicit fallback. */
int zd_gpf_mode_auto(struct zd_gpf *g, uint32_t on_battery,
                     uint32_t thermal_step, uint32_t memory_pressure_pct);
uint32_t zd_gpf_mode_frame_budget(const struct zd_gpf *g);

/* ---- CPU frequency / governor interaction ---- */
void zd_gpf_cpu_plan(enum zd_gpf_mode mode, enum zd_gpf_cpu_tier tier,
                     struct zd_gpf_cpu_plan *out);
int zd_gpf_cpu_set(struct zd_gpf *g, enum zd_gpf_cpu_tier tier);
int zd_gpf_cpu_step(struct zd_gpf *g); /* one governor step toward the tier */

/* ---- GPU power / performance policy ---- */
int zd_gpf_gpu_configure(struct zd_gpf *g, const struct zd_gpf_gpu_policy *p);
const struct zd_gpf_gpu_policy *zd_gpf_gpu_policy(const struct zd_gpf *g);

/* ---- background suppression scope ---- */
/* 1 when the class is suppressed in the current mode; 0 otherwise. A class
 * flagged ZD_GPF_BG_NEVER_SUPPRESS is never suppressed. */
int zd_gpf_background_suppressed(struct zd_gpf *g,
                                 enum zd_gpf_bg_class cls);
uint32_t zd_gpf_background_mask(const struct zd_gpf *g);

/* ---- shader compilation scheduling ---- */
int zd_gpf_shader_submit(struct zd_gpf *g, const char *key, uint32_t priority,
                         uint32_t units);
/* Advance one frame: compile up to the per-frame budget of foreground units.
 * Background shaders compile only when the queue is otherwise idle (and
 * only when background compilation is allowed). Returns compiled units. */
int zd_gpf_shader_step(struct zd_gpf *g, int frame_idle);
uint32_t zd_gpf_shader_pending(const struct zd_gpf *g, uint32_t priority);

/* ---- asset cache ---- */
int zd_gpf_asset_put(struct zd_gpf *g, const char *key, uint64_t bytes);
int zd_gpf_asset_get(struct zd_gpf *g, const char *key);
uint64_t zd_gpf_asset_bytes(const struct zd_gpf *g);
int zd_gpf_asset_clear(struct zd_gpf *g);

/* ---- frame-time percentile reporting ---- */
int zd_gpf_frame_record(struct zd_gpf *g, uint32_t frame_us,
                        uint32_t sample_period_us);
/* Recompute percentiles and the 1% / 0.1% lows from the recorded samples.
 * Returns 0 or -2 when no samples exist. */
int zd_gpf_frame_report(struct zd_gpf *g);
uint32_t zd_gpf_frame_p50(const struct zd_gpf *g);
uint32_t zd_gpf_frame_p95(const struct zd_gpf *g);
uint32_t zd_gpf_frame_p99(const struct zd_gpf *g);
uint32_t zd_gpf_frame_worst(const struct zd_gpf *g);
uint32_t zd_gpf_frame_low1_fps_milli(const struct zd_gpf *g);
uint32_t zd_gpf_frame_low01_fps_milli(const struct zd_gpf *g);

/* ---- CPU / GPU utilisation, recorded separately ---- */
int zd_gpf_record_cpu(struct zd_gpf *g, uint32_t pct);
int zd_gpf_record_gpu(struct zd_gpf *g, uint32_t pct);
uint32_t zd_gpf_cpu_pct(const struct zd_gpf *g);
uint32_t zd_gpf_gpu_pct(const struct zd_gpf *g);

/* ---- thermal clock behaviour ---- */
int zd_gpf_thermal_record(struct zd_gpf *g, uint32_t temperature_c);
uint32_t zd_gpf_thermal_step(const struct zd_gpf *g);
uint32_t zd_gpf_thermal_clock_pct(const struct zd_gpf *g);

/* ---- memory pressure and paging ---- */
int zd_gpf_memory_record(struct zd_gpf *g, uint64_t total_bytes,
                         uint64_t used_bytes, uint64_t paged_bytes);
int zd_gpf_paging_record(struct zd_gpf *g, uint32_t page_in, uint32_t page_out);
uint32_t zd_gpf_memory_pressure(const struct zd_gpf *g);
uint32_t zd_gpf_paging_active(const struct zd_gpf *g);

/* ---- load time, separate from runtime FPS ---- */
int zd_gpf_load_record(struct zd_gpf *g, uint32_t load_us, uint32_t is_level);
int zd_gpf_shader_warm_record(struct zd_gpf *g, uint32_t warm_us);

/* ---- reproducible benchmark configuration ---- */
/* Establish the configuration: resolution, target, mode, seed, vsync and
 * build hash are all required (any missing/zero field -> -22 + counted). The
 * hash is a deterministic FNV-1a over the named fields, so two runs are
 * comparable only when the fingerprints match. Bounds: resolution 1..8192
 * per axis, target FPS 1..480. */
int zd_gpf_config_begin(struct zd_gpf *g, const char *name,
                        uint32_t resolution_w, uint32_t resolution_h,
                        uint32_t target_fps, enum zd_gpf_mode mode,
                        uint32_t seed, uint32_t vsync, uint32_t build_hash);
uint32_t zd_gpf_config_hash(const struct zd_gpf *g);
/* 1 when both configurations are active and hash identically. */
int zd_gpf_config_comparable(const struct zd_gpf *g,
                             const struct zd_gpf *other);

/* ---- cold-boot vs warm-cache benchmark repetition ---- */
/* Record one run of the given phase against the current configuration. A
 * run without a configuration -> -16; the same phase can be repeated, the
 * two phases are counted separately. */
int zd_gpf_bench_record(struct zd_gpf *g, enum zd_gpf_bench_phase phase);
uint32_t zd_gpf_bench_count(const struct zd_gpf *g);
uint32_t zd_gpf_bench_phase_count(const struct zd_gpf *g,
                                  enum zd_gpf_bench_phase phase);
const struct zd_gpf_bench_run *zd_gpf_bench_get(const struct zd_gpf *g,
                                                uint32_t index);
/* 1 when both phases have at least one run under the current configuration
 * hash (a repeat after cold boot and a repeat after warm cache). */
int zd_gpf_bench_both_phases(const struct zd_gpf *g);

#endif /* ZEROOS_DESKTOP_GAMING_POLICY_H */
