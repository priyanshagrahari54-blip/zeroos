#include <zeroos/desktop/gaming_policy.h>

#define GPF_EINVAL (-22)
#define GPF_ENOENT (-2)
#define GPF_EPERM (-3)
#define GPF_EBUSY (-16)
#define GPF_ENOSPC (-28)

#define GPF_THERMAL_OK_C 70U
#define GPF_THERMAL_HOT_C 85U
#define GPF_BATTERY_LOW_PCT 20U

static uint32_t gpf_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static void gpf_zero(void *dst, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; ++i)
        ((unsigned char *)dst)[i] = 0;
}

static int gpf_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void gpf_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int gpf_key_ok(const char *key, uint32_t cap) {
    uint32_t i = 0;
    if (!key || !key[0])
        return 0;
    while (key[i]) {
        if (i + 1 >= cap)
            return 0;
        ++i;
    }
    return 1;
}

static uint32_t gpf_fnv(const void *data, uint32_t len, uint32_t seed) {
    const unsigned char *p = (const unsigned char *)data;
    uint32_t h = seed ? seed : 2166136261U;
    uint32_t i;
    for (i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 16777619U;
    }
    return h;
}

void zd_gpf_init(struct zd_gpf *g) {
    if (!g)
        return;
    gpf_zero(g, (uint32_t)sizeof(*g));
    g->mode_state.mode = ZD_GPF_MODE_BALANCED;
    g->shaders.per_frame_budget = ZD_GPF_SHADER_COMPILE_BUDGET;
    g->shaders.background_only_when_idle = 1;
    g->assets.budget = ZD_GPF_ASSET_BUDGET;
    g->thermal.clock_pct = 100;
    g->gpu.gpu_budget_pct = 100;
    g->gpu.effects_allowed = 0xFFU;
    g->gpu.shader_units_per_frame = ZD_GPF_SHADER_COMPILE_BUDGET;
    g->gpu.idle_power_gate = 1;
    g->bench.next_run = 1;
    g->bench.next_seq = 1;
    g->cpu.tier = ZD_GPF_CPU_BALANCED;
    g->cpu.min_pct = 20;
    g->cpu.max_pct = 80;
    g->cpu.step_pct = 10;
}

/* ---- mode policy ---- */

void zd_gpf_mode_policy(enum zd_gpf_mode mode,
                        struct zd_gpf_mode_policy *out) {
    if (!out)
        return;
    gpf_zero(out, (uint32_t)sizeof(*out));
    switch (mode) {
    case ZD_GPF_MODE_POWER_SAVE:
        out->mode = mode;
        out->frame_budget_ms = 33;
        out->target_fps = 30;
        out->gpu_budget_pct = 40;
        out->cpu_budget_pct = 50;
        out->background_mask = ZD_GPF_BG_MASK_POWER_SAVE;
        break;
    case ZD_GPF_MODE_PERFORMANCE:
        out->mode = mode;
        out->frame_budget_ms = 8;
        out->target_fps = 120;
        out->gpu_budget_pct = 100;
        out->cpu_budget_pct = 100;
        out->background_mask = ZD_GPF_BG_MASK_PERFORMANCE;
        break;
    case ZD_GPF_MODE_BALANCED:
    default:
        out->mode = ZD_GPF_MODE_BALANCED;
        out->frame_budget_ms = 16;
        out->target_fps = 60;
        out->gpu_budget_pct = 90;
        out->cpu_budget_pct = 90;
        out->background_mask = ZD_GPF_BG_MASK_BALANCED;
        break;
    }
}

int zd_gpf_mode_set(struct zd_gpf *g, enum zd_gpf_mode mode) {
    if (!g || mode < ZD_GPF_MODE_POWER_SAVE ||
        mode > ZD_GPF_MODE_PERFORMANCE)
        return GPF_EINVAL;
    if (g->mode_state.mode != mode) {
        g->mode_state.mode = mode;
        g->mode_state.auto_fallback = 0;
        g->mode_state.fallback_reason = ZD_GPF_FALLBACK_NONE;
        ++g->mode_state.changes;
        ++g->stats.mode_changes;
    }
    return 0;
}

enum zd_gpf_mode zd_gpf_mode_get(const struct zd_gpf *g) {
    if (!g)
        return ZD_GPF_MODE_BALANCED;
    return g->mode_state.mode;
}

int zd_gpf_mode_auto(struct zd_gpf *g, uint32_t on_battery,
                     uint32_t thermal_step, uint32_t memory_pressure_pct) {
    enum zd_gpf_fallback_reason reason = ZD_GPF_FALLBACK_NONE;
    if (!g || memory_pressure_pct > 100 || thermal_step > 3)
        return GPF_EINVAL;
    if (thermal_step >= 2)
        reason = ZD_GPF_FALLBACK_THERMAL;
    else if (memory_pressure_pct >= 80)
        reason = ZD_GPF_FALLBACK_MEMORY;
    else if (on_battery)
        reason = ZD_GPF_FALLBACK_BATTERY;
    if (reason == ZD_GPF_FALLBACK_NONE) {
        if (g->mode_state.auto_fallback) {
            /* the condition cleared: return to balanced */
            g->mode_state.auto_fallback = 0;
            g->mode_state.fallback_reason = ZD_GPF_FALLBACK_NONE;
            g->mode_state.mode = ZD_GPF_MODE_BALANCED;
            ++g->mode_state.changes;
            ++g->stats.mode_changes;
        }
        return 0;
    }
    if (g->mode_state.mode != ZD_GPF_MODE_POWER_SAVE ||
        reason != g->mode_state.fallback_reason) {
        g->mode_state.mode = ZD_GPF_MODE_POWER_SAVE;
        g->mode_state.auto_fallback = 1;
        g->mode_state.fallback_reason = (uint32_t)reason;
        ++g->mode_state.changes;
        ++g->stats.mode_changes;
        ++g->stats.fallbacks;
    }
    return 1;
}

uint32_t zd_gpf_mode_frame_budget(const struct zd_gpf *g) {
    struct zd_gpf_mode_policy p;
    if (!g)
        return 0;
    zd_gpf_mode_policy(g->mode_state.mode, &p);
    return p.frame_budget_ms;
}

/* ---- CPU frequency / governor interaction ---- */

void zd_gpf_cpu_plan(enum zd_gpf_mode mode, enum zd_gpf_cpu_tier tier,
                     struct zd_gpf_cpu_plan *out) {
    uint32_t max_pct;
    if (!out)
        return;
    gpf_zero(out, (uint32_t)sizeof(*out));
    switch (mode) {
    case ZD_GPF_MODE_POWER_SAVE:
        max_pct = 55;
        break;
    case ZD_GPF_MODE_PERFORMANCE:
        max_pct = 100;
        break;
    case ZD_GPF_MODE_BALANCED:
    default:
        max_pct = 80;
        break;
    }
    switch (tier) {
    case ZD_GPF_CPU_IDLE:
        out->min_pct = 20;
        out->max_pct = max_pct > 50 ? 50 : max_pct;
        out->step_pct = 5;
        break;
    case ZD_GPF_CPU_TURBO:
        if (mode != ZD_GPF_MODE_PERFORMANCE) {
            /* turbo only exists in performance mode; clamped to balanced. */
            out->tier = ZD_GPF_CPU_PERFORMANCE;
            out->min_pct = 50;
            out->max_pct = max_pct > 80 ? 80 : max_pct;
            out->step_pct = 10;
            return;
        }
        out->min_pct = 60;
        out->max_pct = 100;
        out->step_pct = 10;
        break;
    case ZD_GPF_CPU_PERFORMANCE:
        out->min_pct = 50;
        out->max_pct = max_pct;
        out->step_pct = 10;
        break;
    case ZD_GPF_CPU_BALANCED:
    default:
        out->min_pct = 20;
        out->max_pct = max_pct;
        out->step_pct = 10;
        break;
    }
    out->tier = tier;
    if (out->max_pct > 100)
        out->max_pct = 100;
    if (out->min_pct > out->max_pct)
        out->min_pct = out->max_pct;
}

int zd_gpf_cpu_set(struct zd_gpf *g, enum zd_gpf_cpu_tier tier) {
    struct zd_gpf_cpu_plan plan;
    if (!g || tier < ZD_GPF_CPU_IDLE || tier > ZD_GPF_CPU_TURBO)
        return GPF_EINVAL;
    zd_gpf_cpu_plan(g->mode_state.mode, tier, &plan);
    g->cpu = plan;
    return 0;
}

int zd_gpf_cpu_step(struct zd_gpf *g) {
    if (!g)
        return GPF_EINVAL;
    /* The governor walks the band by step_pct toward the max for the tier. */
    if (g->cpu.step_pct == 0)
        return GPF_EINVAL;
    if (g->cpu.max_pct < g->cpu.step_pct)
        g->cpu.max_pct = g->cpu.step_pct;
    if (g->cpu.min_pct < g->cpu.max_pct) {
        g->cpu.min_pct += g->cpu.step_pct;
        if (g->cpu.min_pct > g->cpu.max_pct)
            g->cpu.min_pct = g->cpu.max_pct;
    }
    return 0;
}

/* ---- GPU power / performance policy ---- */

int zd_gpf_gpu_configure(struct zd_gpf *g, const struct zd_gpf_gpu_policy *p) {
    if (!g || !p || p->gpu_budget_pct == 0 || p->gpu_budget_pct > 100)
        return GPF_EINVAL;
    if (p->shader_units_per_frame == 0 || p->shader_units_per_frame > 16)
        return GPF_EINVAL;
    g->gpu = *p;
    return 0;
}

const struct zd_gpf_gpu_policy *zd_gpf_gpu_policy(const struct zd_gpf *g) {
    if (!g)
        return 0;
    return &g->gpu;
}

/* ---- background suppression scope ---- */

uint32_t zd_gpf_background_mask(const struct zd_gpf *g) {
    struct zd_gpf_mode_policy p;
    if (!g)
        return 0;
    zd_gpf_mode_policy(g->mode_state.mode, &p);
    /* a class flagged NEVER_SUPPRESS stays out of every mask */
    return p.background_mask & ~ZD_GPF_BG_NEVER_SUPPRESS;
}

int zd_gpf_background_suppressed(struct zd_gpf *g,
                                 enum zd_gpf_bg_class cls) {
    uint32_t mask;
    if (!g || (int)cls < 0 || cls >= ZD_GPF_BG_COUNT)
        return 0;
    ++g->stats.background_checks;
    if (ZD_GPF_BG_NEVER_SUPPRESS & (1U << (uint32_t)cls)) {
        ++g->stats.background_kept;
        return 0; /* user-visible in-flight work is never suppressed */
    }
    mask = zd_gpf_background_mask(g);
    if (mask & (1U << (uint32_t)cls)) {
        ++g->stats.background_suppressed;
        return 1;
    }
    ++g->stats.background_kept;
    return 0;
}

/* ---- shader compilation scheduling ---- */

int zd_gpf_shader_submit(struct zd_gpf *g, const char *key, uint32_t priority,
                         uint32_t units) {
    uint32_t i;
    if (!g || !gpf_key_ok(key, ZD_GPF_ASSET_KEY_CAP) || priority > 1 ||
        units == 0 || units > 16) {
        if (g)
            ++g->stats.shader_deferrals;
        return GPF_EINVAL;
    }
    for (i = 0; i < ZD_GPF_SHADER_SLOTS; ++i) {
        if (g->shaders.slots[i].in_use &&
            gpf_eq(g->shaders.slots[i].key, key))
            return GPF_EBUSY; /* already queued */
    }
    for (i = 0; i < ZD_GPF_SHADER_SLOTS; ++i) {
        if (!g->shaders.slots[i].in_use) {
            g->shaders.slots[i].in_use = 1;
            gpf_copy(g->shaders.slots[i].key, key,
                     sizeof(g->shaders.slots[i].key));
            g->shaders.slots[i].priority = priority;
            g->shaders.slots[i].units = units;
            g->shaders.slots[i].compiled = 0;
            g->shaders.slots[i].submitted_seq = g->shaders.next_seq++;
            ++g->shaders.stats.submitted;
            return 0;
        }
    }
    g->shaders.stats.rejected++;
    return GPF_ENOSPC;
}

int zd_gpf_shader_step(struct zd_gpf *g, int frame_idle) {
    uint32_t budget, compiled = 0;
    int pass;
    if (!g)
        return GPF_EINVAL;
    budget = g->shaders.per_frame_budget;
    if (budget == 0)
        return GPF_EINVAL;
    /* foreground shaders drain first with the frame budget */
    for (;;) {
        uint32_t i, best = ZD_GPF_SHADER_SLOTS;
        for (i = 0; i < ZD_GPF_SHADER_SLOTS; ++i) {
            struct zd_gpf_shader_slot *s = &g->shaders.slots[i];
            if (!s->in_use || s->priority != 1)
                continue;
            if (best == ZD_GPF_SHADER_SLOTS ||
                s->submitted_seq < g->shaders.slots[best].submitted_seq)
                best = i;
        }
        if (best == ZD_GPF_SHADER_SLOTS)
            break;
        if (budget < g->shaders.slots[best].units) {
            ++g->stats.shader_deferrals;
            ++g->shaders.stats.deferred;
            break;
        }
        budget -= g->shaders.slots[best].units;
        compiled += g->shaders.slots[best].units;
        ++g->shaders.slots[best].compiled;
        g->shaders.slots[best].in_use = 0;
        ++g->shaders.stats.compiled_foreground;
    }
    /* background shaders only compile when this frame is idle */
    for (pass = 0; pass < 1; ++pass) {
        uint32_t i, best = ZD_GPF_SHADER_SLOTS;
        if (!frame_idle || !g->shaders.background_only_when_idle)
            break;
        for (i = 0; i < ZD_GPF_SHADER_SLOTS; ++i) {
            struct zd_gpf_shader_slot *s = &g->shaders.slots[i];
            if (!s->in_use || s->priority != 0)
                continue;
            if (best == ZD_GPF_SHADER_SLOTS ||
                s->submitted_seq < g->shaders.slots[best].submitted_seq)
                best = i;
        }
        if (best == ZD_GPF_SHADER_SLOTS)
            break;
        compiled += g->shaders.slots[best].units;
        ++g->shaders.slots[best].compiled;
        g->shaders.slots[best].in_use = 0;
        ++g->shaders.stats.compiled_background;
        /* one background compile per idle frame: keep it out of the hot path */
        break;
    }
    return (int)compiled;
}

uint32_t zd_gpf_shader_pending(const struct zd_gpf *g, uint32_t priority) {
    uint32_t i, n = 0;
    if (!g || priority > 1)
        return 0;
    for (i = 0; i < ZD_GPF_SHADER_SLOTS; ++i)
        if (g->shaders.slots[i].in_use &&
            g->shaders.slots[i].priority == priority)
            ++n;
    return n;
}

/* ---- asset cache ---- */

int zd_gpf_asset_put(struct zd_gpf *g, const char *key, uint64_t bytes) {
    uint32_t i, victim = 0, have = 0;
    if (!g || !gpf_key_ok(key, ZD_GPF_ASSET_KEY_CAP) || bytes == 0)
        return GPF_EINVAL;
    if (bytes > g->assets.budget) {
        ++g->assets.stats.rejections;
        return GPF_ENOSPC;
    }
    for (i = 0; i < ZD_GPF_ASSET_SLOTS; ++i) {
        if (g->assets.entries[i].in_use &&
            gpf_eq(g->assets.entries[i].key, key)) {
            if (g->assets.bytes >= g->assets.entries[i].bytes)
                g->assets.bytes -= g->assets.entries[i].bytes;
            g->assets.entries[i].bytes = bytes;
            g->assets.entries[i].last_use = ++g->assets.tick;
            g->assets.bytes += bytes;
            return 0;
        }
    }
    /* evict LRU until there is a free slot and room for the bytes */
    for (;;) {
        for (i = 0; i < ZD_GPF_ASSET_SLOTS; ++i) {
            if (!g->assets.entries[i].in_use) {
                victim = i;
                have = 1;
                break;
            }
        }
        if (have && g->assets.bytes + bytes <= g->assets.budget)
            break;
        if (have && g->assets.bytes == 0)
            break;  /* the cache is empty: the block fits */
        {
            uint32_t old = ZD_GPF_ASSET_SLOTS;
            for (i = 0; i < ZD_GPF_ASSET_SLOTS; ++i)
                if (g->assets.entries[i].in_use &&
                    (old == ZD_GPF_ASSET_SLOTS ||
                     g->assets.entries[i].last_use <
                         g->assets.entries[old].last_use))
                    old = i;
            if (old == ZD_GPF_ASSET_SLOTS)
                return GPF_ENOSPC;
            if (g->assets.bytes >= g->assets.entries[old].bytes)
                g->assets.bytes -= g->assets.entries[old].bytes;
            else
                g->assets.bytes = 0;
            g->assets.entries[old].in_use = 0;
            ++g->assets.stats.evictions;
            ++g->stats.asset_evictions;
            if (victim == old || !have) {
                victim = old;
                have = 1;
            }
        }
    }
    g->assets.entries[victim].in_use = 1;
    gpf_copy(g->assets.entries[victim].key, key,
             sizeof(g->assets.entries[victim].key));
    g->assets.entries[victim].bytes = bytes;
    g->assets.entries[victim].last_use = ++g->assets.tick;
    g->assets.entries[victim].uses = 1;
    g->assets.bytes += bytes;
    return 0;
}

int zd_gpf_asset_get(struct zd_gpf *g, const char *key) {
    uint32_t i;
    if (!g || !key || !key[0])
        return GPF_EINVAL;
    for (i = 0; i < ZD_GPF_ASSET_SLOTS; ++i) {
        if (g->assets.entries[i].in_use &&
            gpf_eq(g->assets.entries[i].key, key)) {
            g->assets.entries[i].last_use = ++g->assets.tick;
            ++g->assets.entries[i].uses;
            ++g->assets.stats.hits;
            return 1;
        }
    }
    ++g->assets.stats.misses;
    return 0;
}

uint64_t zd_gpf_asset_bytes(const struct zd_gpf *g) {
    if (!g)
        return 0;
    return g->assets.bytes;
}

int zd_gpf_asset_clear(struct zd_gpf *g) {
    uint32_t i;
    if (!g)
        return GPF_EINVAL;
    for (i = 0; i < ZD_GPF_ASSET_SLOTS; ++i)
        g->assets.entries[i].in_use = 0;
    g->assets.bytes = 0;
    return 0;
}

/* ---- frame-time percentiles ---- */

static int gpf_frame_report(struct zd_gpf *g) {
    uint32_t tmp[ZD_GPF_SAMPLE_CAP];
    uint32_t n, i, j, idx;
    uint64_t sum = 0;
    if (!g)
        return GPF_EINVAL;
    n = g->frames.count;
    if (n == 0)
        return GPF_ENOENT;
    for (i = 0; i < n; ++i)
        tmp[i] = g->frames.frame_us[i];
    /* insertion sort ascending: bounded, n <= 256 */
    for (i = 1; i < n; ++i) {
        uint32_t v = tmp[i];
        j = i;
        while (j > 0 && tmp[j - 1] > v) {
            tmp[j] = tmp[j - 1];
            --j;
        }
        tmp[j] = v;
    }
    idx = (n * 50U) / 100U;
    if (idx >= n)
        idx = n - 1;
    g->frames.p50_us = tmp[idx];
    idx = (n * 95U) / 100U;
    if (idx >= n)
        idx = n - 1;
    g->frames.p95_us = tmp[idx];
    idx = (n * 99U) / 100U;
    if (idx >= n)
        idx = n - 1;
    g->frames.p99_us = tmp[idx];
    g->frames.worst_us = tmp[n - 1];
    /* 1% low: the worst 1% tail's *lowest FPS* = the slowest-frame average
     * over the top 1% of frame times, expressed as milli-FPS. 0.1% is the
     * single worst frame. With small samples (n < 100) the 1% tail is the
     * worst frame; the 0.1% low is the same worst frame. */
    {
        uint32_t tail = n / 100U;
        uint64_t tail_sum = 0;
        if (tail == 0)
            tail = 1;
        if (tail > n)
            tail = n;
        for (i = n - tail; i < n; ++i)
            tail_sum += tmp[i];
        {
            uint32_t avg_tail_us = (uint32_t)(tail_sum / tail);
            if (avg_tail_us == 0)
                avg_tail_us = 1;
            g->frames.low1_fps_milli =
                (uint32_t)((1000000ULL * 1000ULL) / avg_tail_us);
        }
        {
            uint32_t worst = tmp[n - 1] ? tmp[n - 1] : 1;
            g->frames.low01_fps_milli =
                (uint32_t)((1000000ULL * 1000ULL) / worst);
        }
    }
    for (i = 0; i < n; ++i)
        sum += g->frames.frame_us[i];
    g->frames.avg_us = (uint32_t)(sum / n);
    if (g->frames.avg_us)
        g->frames.avg_fps_milli =
            (uint32_t)((1000000ULL * 1000ULL) / g->frames.avg_us);
    ++g->stats.percentile_reports;
    return 0;
}

int zd_gpf_frame_record(struct zd_gpf *g, uint32_t frame_us,
                        uint32_t sample_period_us) {
    if (!g || frame_us == 0 || sample_period_us == 0)
        return GPF_EINVAL;
    g->frames.frame_us[g->frames.head] = frame_us;
    g->frames.head = (g->frames.head + 1U) % ZD_GPF_SAMPLE_CAP;
    if (g->frames.count < ZD_GPF_SAMPLE_CAP)
        ++g->frames.count;
    ++g->frames.frames;
    return 0;
}

int zd_gpf_frame_report(struct zd_gpf *g) {
    return gpf_frame_report(g);
}

uint32_t zd_gpf_frame_p50(const struct zd_gpf *g) {
    return g ? g->frames.p50_us : 0;
}

uint32_t zd_gpf_frame_p95(const struct zd_gpf *g) {
    return g ? g->frames.p95_us : 0;
}

uint32_t zd_gpf_frame_p99(const struct zd_gpf *g) {
    return g ? g->frames.p99_us : 0;
}

uint32_t zd_gpf_frame_worst(const struct zd_gpf *g) {
    return g ? g->frames.worst_us : 0;
}

uint32_t zd_gpf_frame_low1_fps_milli(const struct zd_gpf *g) {
    return g ? g->frames.low1_fps_milli : 0;
}

uint32_t zd_gpf_frame_low01_fps_milli(const struct zd_gpf *g) {
    return g ? g->frames.low01_fps_milli : 0;
}

/* ---- CPU / GPU utilisation, recorded separately ---- */

int zd_gpf_record_cpu(struct zd_gpf *g, uint32_t pct) {
    if (!g || pct > 100)
        return GPF_EINVAL;
    g->util.cpu_pct = pct;
    ++g->util.cpu_samples;
    return 0;
}

int zd_gpf_record_gpu(struct zd_gpf *g, uint32_t pct) {
    if (!g || pct > 100)
        return GPF_EINVAL;
    g->util.gpu_pct = pct;
    ++g->util.gpu_samples;
    return 0;
}

uint32_t zd_gpf_cpu_pct(const struct zd_gpf *g) {
    return g ? g->util.cpu_pct : 0;
}

uint32_t zd_gpf_gpu_pct(const struct zd_gpf *g) {
    return g ? g->util.gpu_pct : 0;
}

/* ---- thermal clock behaviour ---- */

int zd_gpf_thermal_record(struct zd_gpf *g, uint32_t temperature_c) {
    if (!g || temperature_c > 150)
        return GPF_EINVAL;
    g->thermal.temperature_c = temperature_c;
    if (temperature_c >= GPF_THERMAL_HOT_C) {
        g->thermal.cool_samples = 0;
        if (++g->thermal.hot_samples >= ZD_GPF_THERMAL_HYSTERESIS &&
            g->thermal.throttle_step < 3) {
            ++g->thermal.throttle_step;
            g->thermal.hot_samples = 0;
            ++g->thermal.throttles;
            ++g->stats.thermal_events;
        }
    } else if (temperature_c <= GPF_THERMAL_OK_C) {
        g->thermal.hot_samples = 0;
        if (++g->thermal.cool_samples >= ZD_GPF_THERMAL_HYSTERESIS &&
            g->thermal.throttle_step > 0) {
            --g->thermal.throttle_step;
            g->thermal.cool_samples = 0;
            ++g->thermal.recoveries;
            ++g->stats.thermal_events;
        }
    } else {
        /* in the hysteresis band: hold the current step */
        g->thermal.hot_samples = 0;
        g->thermal.cool_samples = 0;
    }
    g->thermal.clock_pct = 100 - g->thermal.throttle_step * 20;
    return 0;
}

uint32_t zd_gpf_thermal_step(const struct zd_gpf *g) {
    return g ? g->thermal.throttle_step : 0;
}

uint32_t zd_gpf_thermal_clock_pct(const struct zd_gpf *g) {
    return g ? g->thermal.clock_pct : 0;
}

/* ---- memory pressure and paging ---- */

int zd_gpf_memory_record(struct zd_gpf *g, uint64_t total_bytes,
                         uint64_t used_bytes, uint64_t paged_bytes) {
    if (!g || total_bytes == 0 || used_bytes > total_bytes)
        return GPF_EINVAL;
    g->memory.total_bytes = total_bytes;
    g->memory.used_bytes = used_bytes;
    g->memory.paged_bytes = paged_bytes;
    g->memory.pressure_pct = (uint32_t)((used_bytes * 100ULL) / total_bytes);
    return 0;
}

int zd_gpf_paging_record(struct zd_gpf *g, uint32_t page_in, uint32_t page_out) {
    if (!g)
        return GPF_EINVAL;
    g->memory.page_in_ops += page_in;
    g->memory.page_out_ops += page_out;
    g->memory.paging_active = (page_in || page_out) ? 1 : 0;
    return 0;
}

uint32_t zd_gpf_memory_pressure(const struct zd_gpf *g) {
    return g ? g->memory.pressure_pct : 0;
}

uint32_t zd_gpf_paging_active(const struct zd_gpf *g) {
    return g ? g->memory.paging_active : 0;
}

/* ---- load time, separate from runtime FPS ---- */

int zd_gpf_load_record(struct zd_gpf *g, uint32_t load_us, uint32_t is_level) {
    if (!g || load_us == 0)
        return GPF_EINVAL;
    ++g->load.loads;
    if (is_level)
        ++g->load.level_loads;
    else
        ++g->load.asset_loads;
    g->load.total_load_us += load_us;
    g->load.last_load_us = load_us;
    if (load_us > g->load.worst_load_us)
        g->load.worst_load_us = load_us;
    ++g->stats.load_records;
    return 0;
}

int zd_gpf_shader_warm_record(struct zd_gpf *g, uint32_t warm_us) {
    if (!g)
        return GPF_EINVAL;
    g->load.shader_warm_us = warm_us;
    return 0;
}

/* ---- reproducible benchmark configuration ---- */

int zd_gpf_config_begin(struct zd_gpf *g, const char *name,
                        uint32_t resolution_w, uint32_t resolution_h,
                        uint32_t target_fps, enum zd_gpf_mode mode,
                        uint32_t seed, uint32_t vsync, uint32_t build_hash) {
    uint32_t name_len;
    uint32_t words[5];
    if (!g)
        return GPF_EINVAL;
    if (!name || !name[0] || resolution_w == 0 || resolution_h == 0 ||
        resolution_w > 8192U || resolution_h > 8192U ||
        target_fps == 0 || target_fps > 480U || seed == 0 || build_hash == 0 ||
        mode < ZD_GPF_MODE_POWER_SAVE || mode > ZD_GPF_MODE_PERFORMANCE ||
        gpf_len(name) >= ZD_GPF_CONFIG_CAP) {
        ++g->stats.config_rejects;
        return GPF_EINVAL;
    }
    name_len = gpf_len(name);
    g->config.active = 1;
    gpf_copy(g->config.name, name, sizeof(g->config.name));
    g->config.resolution_w = resolution_w;
    g->config.resolution_h = resolution_h;
    g->config.target_fps = target_fps;
    g->config.mode = mode;
    g->config.seed = seed;
    g->config.vsync = vsync;
    g->config.build_hash = build_hash;
    /* deterministic FNV-1a fingerprint over the named fields, in field order */
    words[0] = (resolution_w << 16) ^ resolution_h;
    words[1] = target_fps;
    words[2] = ((uint32_t)mode << 24) ^ vsync;
    words[3] = seed;
    words[4] = build_hash;
    {
        uint32_t h = 2166136261U;
        h = gpf_fnv(words, (uint32_t)sizeof(words), h);
        h = gpf_fnv(name, name_len, h);
        g->config.hash = h;
    }
    return 0;
}

uint32_t zd_gpf_config_hash(const struct zd_gpf *g) {
    if (!g || !g->config.active)
        return 0;
    return g->config.hash;
}

int zd_gpf_config_comparable(const struct zd_gpf *g,
                             const struct zd_gpf *other) {
    if (!g || !other)
        return 0;
    if (!g->config.active || !other->config.active)
        return 0;
    return g->config.hash == other->config.hash ? 1 : 0;
}

/* ---- cold vs warm benchmark repetition ---- */

int zd_gpf_bench_record(struct zd_gpf *g, enum zd_gpf_bench_phase phase) {
    uint32_t i;
    if (!g || (phase != ZD_GPF_BENCH_COLD && phase != ZD_GPF_BENCH_WARM)) {
        if (g)
            ++g->stats.benchmark_rejects;
        return GPF_EINVAL;
    }
    if (!g->config.active) {
        ++g->stats.benchmark_rejects;
        return GPF_EBUSY; /* no configuration: the run is not reproducible */
    }
    if (g->frames.count == 0) {
        ++g->stats.benchmark_rejects;
        return GPF_EINVAL;
    }
    for (i = 0; i < ZD_GPF_BENCH_RUNS; ++i) {
        if (!g->bench.runs[i].in_use) {
            struct zd_gpf_bench_run *r = &g->bench.runs[i];
            r->in_use = 1;
            r->run_id = g->bench.next_run++;
            r->phase = phase;
            r->avg_fps_milli = g->frames.avg_fps_milli;
            r->low1_fps_milli = g->frames.low1_fps_milli;
            r->p99_us = g->frames.p99_us;
            r->load_us = g->load.last_load_us;
            r->config_hash = g->config.hash;
            r->recorded_seq = g->bench.next_seq++;
            ++g->bench.count;
            if (phase == ZD_GPF_BENCH_COLD)
                ++g->bench.stats.cold_runs;
            else
                ++g->bench.stats.warm_runs;
            return 0;
        }
    }
    ++g->stats.benchmark_rejects;
    return GPF_ENOSPC;
}

uint32_t zd_gpf_bench_count(const struct zd_gpf *g) {
    return g ? g->bench.count : 0;
}

uint32_t zd_gpf_bench_phase_count(const struct zd_gpf *g,
                                  enum zd_gpf_bench_phase phase) {
    uint32_t i, n = 0;
    if (!g)
        return 0;
    for (i = 0; i < ZD_GPF_BENCH_RUNS; ++i)
        if (g->bench.runs[i].in_use &&
            g->bench.runs[i].phase == phase)
            ++n;
    return n;
}

const struct zd_gpf_bench_run *zd_gpf_bench_get(const struct zd_gpf *g,
                                                uint32_t index) {
    uint32_t i, n = 0;
    if (!g)
        return 0;
    for (i = 0; i < ZD_GPF_BENCH_RUNS; ++i) {
        if (g->bench.runs[i].in_use) {
            if (n == index)
                return &g->bench.runs[i];
            ++n;
        }
    }
    return 0;
}

int zd_gpf_bench_both_phases(const struct zd_gpf *g) {
    uint32_t cold = 0, warm = 0, i;
    if (!g || !g->config.active)
        return 0;
    for (i = 0; i < ZD_GPF_BENCH_RUNS; ++i) {
        if (!g->bench.runs[i].in_use)
            continue;
        if (g->bench.runs[i].config_hash != g->config.hash)
            continue;
        if (g->bench.runs[i].phase == ZD_GPF_BENCH_COLD)
            ++cold;
        else
            ++warm;
    }
    return (cold > 0 && warm > 0) ? 1 : 0;
}
