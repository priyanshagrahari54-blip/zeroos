/* Gaming / performance engineering policy tests (Section V). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define GPF_EINVAL (-22)
#define GPF_ENOENT (-2)
#define GPF_EBUSY (-16)
#define GPF_ENOSPC (-28)

static void test_gpf_mode_policy(void) {
    static struct zd_gpf g;
    struct zd_gpf_mode_policy p;
    zd_test_current = "gpf_mode_policy";
    {
        zd_gpf_init(&g);
        ZD_CHECK_EQ(zd_gpf_mode_get(&g), ZD_GPF_MODE_BALANCED);
        ZD_CHECK_OK(zd_gpf_mode_set(&g, ZD_GPF_MODE_PERFORMANCE));
        ZD_CHECK_EQ(zd_gpf_mode_get(&g), ZD_GPF_MODE_PERFORMANCE);
        ZD_CHECK_EQ(zd_gpf_mode_frame_budget(&g), 8U);
        zd_gpf_mode_policy(ZD_GPF_MODE_PERFORMANCE, &p);
        ZD_CHECK_EQ(p.mode, ZD_GPF_MODE_PERFORMANCE);
        ZD_CHECK_EQ(p.target_fps, 120U);
        ZD_CHECK_EQ(p.cpu_budget_pct, 100U);
        ZD_CHECK_EQ(p.gpu_budget_pct, 100U);
        zd_gpf_mode_policy(ZD_GPF_MODE_BALANCED, &p);
        ZD_CHECK_EQ(p.frame_budget_ms, 16U);
        ZD_CHECK_EQ(p.target_fps, 60U);
        zd_gpf_mode_policy(ZD_GPF_MODE_POWER_SAVE, &p);
        ZD_CHECK_EQ(p.frame_budget_ms, 33U);
        ZD_CHECK_EQ(p.target_fps, 30U);
        ZD_CHECK(p.gpu_budget_pct < 100U);
        ZD_CHECK_EQ(zd_gpf_mode_set(&g, (enum zd_gpf_mode)9), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_mode_set(0, ZD_GPF_MODE_BALANCED), GPF_EINVAL);
        ZD_CHECK(g.stats.mode_changes >= 1U);
        /* Re-setting the same mode does not count as a change. */
        {
            uint32_t before = g.stats.mode_changes;
            ZD_CHECK_OK(zd_gpf_mode_set(&g, ZD_GPF_MODE_PERFORMANCE));
            ZD_CHECK_EQ(g.stats.mode_changes, before);
        }
    }
}

static void test_gpf_cpu_governor(void) {
    static struct zd_gpf g;
    struct zd_gpf_cpu_plan plan;
    zd_test_current = "gpf_cpu_governor";
    {
        zd_gpf_init(&g);
        zd_gpf_cpu_plan(ZD_GPF_MODE_PERFORMANCE, ZD_GPF_CPU_PERFORMANCE,
                        &plan);
        ZD_CHECK_EQ(plan.max_pct, 100U);
        ZD_CHECK_EQ(plan.min_pct, 50U);
        ZD_CHECK_EQ(plan.step_pct, 10U);
        /* Turbo only exists in performance mode: clamped otherwise. */
        zd_gpf_cpu_plan(ZD_GPF_MODE_POWER_SAVE, ZD_GPF_CPU_TURBO, &plan);
        ZD_CHECK_EQ(plan.tier, ZD_GPF_CPU_PERFORMANCE);
        ZD_CHECK(plan.max_pct <= 55U);
        ZD_CHECK(plan.min_pct <= plan.max_pct);
        /* Every mode/tier combination produces a sane band. */
        {
            int m, t;
            for (m = 0; m <= 2; ++m) {
                for (t = 0; t <= 3; ++t) {
                    zd_gpf_cpu_plan((enum zd_gpf_mode)m,
                                    (enum zd_gpf_cpu_tier)t, &plan);
                    ZD_CHECK(plan.min_pct <= plan.max_pct);
                    ZD_CHECK(plan.max_pct <= 100U);
                    ZD_CHECK(plan.step_pct > 0U);
                }
            }
        }
        ZD_CHECK_OK(zd_gpf_mode_set(&g, ZD_GPF_MODE_PERFORMANCE));
        ZD_CHECK_OK(zd_gpf_cpu_set(&g, ZD_GPF_CPU_PERFORMANCE));
        ZD_CHECK_EQ(g.cpu.max_pct, 100U);
        /* One governor step moves the floor up by step_pct, bounded. */
        ZD_CHECK_OK(zd_gpf_cpu_step(&g));
        ZD_CHECK_EQ(g.cpu.min_pct, 60U);
        ZD_CHECK_OK(zd_gpf_cpu_step(&g));
        ZD_CHECK_EQ(g.cpu.min_pct, 70U);
        ZD_CHECK_EQ(zd_gpf_cpu_set(&g, (enum zd_gpf_cpu_tier)9), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_cpu_step(0), GPF_EINVAL);
    }
}

static void test_gpf_gpu_policy(void) {
    static struct zd_gpf g;
    struct zd_gpf_gpu_policy p;
    zd_test_current = "gpf_gpu_policy";
    {
        zd_gpf_init(&g);
        ZD_CHECK(zd_gpf_gpu_policy(&g) != 0);
        ZD_CHECK_EQ(zd_gpf_gpu_policy(&g)->gpu_budget_pct, 100U);
        ZD_CHECK_EQ(zd_gpf_gpu_policy(&g)->idle_power_gate, 1U);
        memset(&p, 0, sizeof(p));
        p.gpu_budget_pct = 40;
        p.effects_allowed = 0x3U;
        p.shader_units_per_frame = 2;
        p.idle_power_gate = 1;
        ZD_CHECK_OK(zd_gpf_gpu_configure(&g, &p));
        ZD_CHECK_EQ(zd_gpf_gpu_policy(&g)->gpu_budget_pct, 40U);
        ZD_CHECK_EQ(zd_gpf_gpu_policy(&g)->effects_allowed, 0x3U);
        /* Zero budget, over-100 budget, zero shader units and junk units are
         * refused (fail closed, leave the old policy intact). */
        p.gpu_budget_pct = 0;
        ZD_CHECK_EQ(zd_gpf_gpu_configure(&g, &p), GPF_EINVAL);
        p.gpu_budget_pct = 101;
        ZD_CHECK_EQ(zd_gpf_gpu_configure(&g, &p), GPF_EINVAL);
        p.gpu_budget_pct = 50;
        p.shader_units_per_frame = 0;
        ZD_CHECK_EQ(zd_gpf_gpu_configure(&g, &p), GPF_EINVAL);
        p.shader_units_per_frame = 17;
        ZD_CHECK_EQ(zd_gpf_gpu_configure(&g, &p), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_gpu_configure(&g, 0), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_gpu_policy(&g)->gpu_budget_pct, 40U);
    }
}

static void test_gpf_background_suppression(void) {
    static struct zd_gpf g;
    zd_test_current = "gpf_background_suppression";
    {
        zd_gpf_init(&g);
        /* Balanced suppresses defrag and telemetry, not sync/indexing. */
        ZD_CHECK_OK(zd_gpf_mode_set(&g, ZD_GPF_MODE_BALANCED));
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_DEFRAG), 1);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_TELEMETRY), 1);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_SYNC), 0);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_INDEXING), 0);
        /* Power-save suppresses sync. */
        ZD_CHECK_OK(zd_gpf_mode_set(&g, ZD_GPF_MODE_POWER_SAVE));
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_SYNC), 1);
        /* Performance suppresses the broad set ... */
        ZD_CHECK_OK(zd_gpf_mode_set(&g, ZD_GPF_MODE_PERFORMANCE));
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_SYNC), 1);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_INDEXING), 1);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_BACKUP), 1);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_DEFRAG), 1);
        /* ... but a user-visible in-flight update is NEVER suppressed, even
         * though the performance mask names it. */
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, ZD_GPF_BG_UPDATE), 0);
        ZD_CHECK_EQ(zd_gpf_background_mask(&g) & ZD_GPF_BG_NEVER_SUPPRESS, 0U);
        ZD_CHECK_EQ(zd_gpf_background_suppressed(&g, (enum zd_gpf_bg_class)99),
                    0);
        ZD_CHECK(g.stats.background_checks >= 9U);
        ZD_CHECK(g.stats.background_suppressed >= 6U);
        ZD_CHECK(g.stats.background_kept >= 3U);
    }
}

static void test_gpf_shader_scheduling(void) {
    static struct zd_gpf g;
    zd_test_current = "gpf_shader_scheduling";
    {
        zd_gpf_init(&g);
        /* Submit a foreground and a background shader. */
        ZD_CHECK_OK(zd_gpf_shader_submit(&g, "fg:sky", 1, 2));
        ZD_CHECK_OK(zd_gpf_shader_submit(&g, "bg:probe", 0, 1));
        ZD_CHECK_EQ(zd_gpf_shader_pending(&g, 1), 1U);
        ZD_CHECK_EQ(zd_gpf_shader_pending(&g, 0), 1U);
        /* A busy frame compiles only foreground work (budget 2 units); the
         * background shader waits. */
        ZD_CHECK_EQ(zd_gpf_shader_step(&g, 0), 2);
        ZD_CHECK_EQ(zd_gpf_shader_pending(&g, 1), 0U);
        ZD_CHECK_EQ(zd_gpf_shader_pending(&g, 0), 1U);
        ZD_CHECK_EQ(g.shaders.stats.compiled_foreground, 1U);
        ZD_CHECK_EQ(g.shaders.stats.compiled_background, 0U);
        /* An idle frame compiles the background shader. */
        ZD_CHECK_EQ(zd_gpf_shader_step(&g, 1), 1);
        ZD_CHECK_EQ(g.shaders.stats.compiled_background, 1U);
        /* A foreground shader over the per-frame budget is deferred, not
         * forced through. */
        ZD_CHECK_OK(zd_gpf_shader_submit(&g, "fg:big", 1, 4));
        ZD_CHECK_EQ(zd_gpf_shader_step(&g, 0), 0);
        ZD_CHECK_EQ(g.shaders.stats.deferred, 1U);
        ZD_CHECK(g.stats.shader_deferrals >= 1U);
        ZD_CHECK_OK(zd_gpf_shader_submit(&g, "fg:small", 1, 2));
        /* FIFO: the older big shader blocks the queue (no reordering). */
        ZD_CHECK_EQ(zd_gpf_shader_step(&g, 0), 0);
        ZD_CHECK_EQ(g.shaders.stats.deferred, 2U);
        /* Bad submissions: duplicate key, bad priority, zero units, long key. */
        ZD_CHECK_EQ(zd_gpf_shader_submit(&g, "fg:small", 1, 1), GPF_EBUSY);
        ZD_CHECK_EQ(zd_gpf_shader_submit(&g, "x", 2, 1), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_shader_submit(&g, "y", 1, 0), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_shader_submit(&g, "0123456789abcdef0123456789",
                                         1, 1), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_shader_step(0, 0), GPF_EINVAL);
        /* Queue capacity: a full queue refuses, never overflows. */
        {
            uint32_t i;
            int rc = 0;
            for (i = 0; i < ZD_GPF_SHADER_SLOTS + 4 && rc == 0; ++i) {
                char key[24];
                memset(key, 0, sizeof(key));
                key[0] = 's';
                key[1] = (char)('a' + (i % 26));
                key[2] = (char)('a' + (i / 26));
                rc = zd_gpf_shader_submit(&g, key, 1, 1);
            }
            ZD_CHECK(rc == GPF_ENOSPC || rc == 0);
            ZD_CHECK(g.shaders.stats.rejected >= 1U ||
                     g.shaders.stats.submitted <= ZD_GPF_SHADER_SLOTS);
        }
    }
}

static void test_gpf_asset_cache(void) {
    static struct zd_gpf g;
    uint64_t budget;
    zd_test_current = "gpf_asset_cache";
    {
        zd_gpf_init(&g);
        budget = g.assets.budget;
        ZD_CHECK_EQ(budget, ZD_GPF_ASSET_BUDGET);
        ZD_CHECK_OK(zd_gpf_asset_put(&g, "tex:rock", 1024));
        ZD_CHECK_EQ(zd_gpf_asset_bytes(&g), 1024ULL);
        ZD_CHECK_EQ(zd_gpf_asset_get(&g, "tex:rock"), 1);
        ZD_CHECK_EQ(zd_gpf_asset_get(&g, "tex:missing"), 0);
        /* Updating a key replaces its bytes. */
        ZD_CHECK_OK(zd_gpf_asset_put(&g, "tex:rock", 2048));
        ZD_CHECK_EQ(zd_gpf_asset_bytes(&g), 2048ULL);
        /* Oversize single asset rejected, counted. */
        ZD_CHECK_EQ(zd_gpf_asset_put(&g, "tex:huge", budget + 1), GPF_ENOSPC);
        ZD_CHECK_EQ(g.assets.stats.rejections, 1U);
        /* Fill to the byte budget with LRU eviction. */
        ZD_CHECK_OK(zd_gpf_asset_clear(&g));
        ZD_CHECK_EQ(zd_gpf_asset_bytes(&g), 0ULL);
        ZD_CHECK_OK(zd_gpf_asset_put(&g, "a", 512));
        ZD_CHECK_OK(zd_gpf_asset_put(&g, "b", 512));
        ZD_CHECK_EQ(zd_gpf_asset_get(&g, "a"), 1); /* touch a: b is LRU */
        ZD_CHECK_OK(zd_gpf_asset_put(&g, "big", budget - 512));
        /* b was evicted to make room; a survived. */
        ZD_CHECK_EQ(zd_gpf_asset_get(&g, "a"), 1);
        ZD_CHECK_EQ(zd_gpf_asset_get(&g, "b"), 0);
        ZD_CHECK_EQ(zd_gpf_asset_get(&g, "big"), 1);
        ZD_CHECK(zd_gpf_asset_bytes(&g) <= budget);
        ZD_CHECK(g.assets.stats.evictions >= 1U);
        ZD_CHECK_EQ(zd_gpf_asset_put(&g, "", 1), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_asset_put(&g, "k", 0), GPF_EINVAL);
        /* Cache is bounded by slots: inserting more unique keys evicts. */
        ZD_CHECK_OK(zd_gpf_asset_clear(&g));
        {
            uint32_t i;
            for (i = 0; i < ZD_GPF_ASSET_SLOTS + 4; ++i) {
                char key[16];
                memset(key, 0, sizeof(key));
                key[0] = 'k';
                key[1] = (char)('a' + (i % 26));
                key[2] = (char)('a' + (i / 26));
                ZD_CHECK_OK(zd_gpf_asset_put(&g, key, 64));
            }
            ZD_CHECK(zd_gpf_asset_bytes(&g) <= budget);
            ZD_CHECK(g.assets.stats.evictions >= 4U);
        }
    }
}

static void test_gpf_frame_percentiles(void) {
    static struct zd_gpf g;
    uint32_t i;
    zd_test_current = "gpf_frame_percentiles";
    {
        zd_gpf_init(&g);
        /* Reporting with no samples fails closed. */
        ZD_CHECK_EQ(zd_gpf_frame_report(&g), GPF_ENOENT);
        ZD_CHECK_EQ(zd_gpf_frame_record(&g, 0, 16667), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_frame_record(&g, 16667, 0), GPF_EINVAL);
        /* 120 frames: 118 at 8 ms, 2 slow frames at 50 ms. The average FPS
         * looks great; the 1% low must NOT. */
        for (i = 0; i < 118; ++i)
            ZD_CHECK_OK(zd_gpf_frame_record(&g, 8000, 16667));
        for (i = 0; i < 2; ++i)
            ZD_CHECK_OK(zd_gpf_frame_record(&g, 50000, 16667));
        ZD_CHECK_OK(zd_gpf_frame_report(&g));
        ZD_CHECK_EQ(zd_gpf_frame_p50(&g), 8000U);
        ZD_CHECK_EQ(zd_gpf_frame_p99(&g), 50000U);
        ZD_CHECK_EQ(zd_gpf_frame_worst(&g), 50000U);
        ZD_CHECK(zd_gpf_frame_p95(&g) >= 8000U);
        ZD_CHECK(zd_gpf_frame_p95(&g) <= 50000U);
        /* 0.1% low is the single worst frame: 50 ms -> 20 fps = 20000 milli. */
        ZD_CHECK_EQ(zd_gpf_frame_low01_fps_milli(&g), 20000U);
        /* 1% low: the worst ceil(1%) = 1 frame here (120/100 = 1) -> the same
         * single worst frame. The average FPS is far higher than the lows. */
        ZD_CHECK_EQ(zd_gpf_frame_low1_fps_milli(&g), 20000U);
        ZD_CHECK(g.frames.avg_fps_milli > zd_gpf_frame_low1_fps_milli(&g));
        ZD_CHECK(g.frames.avg_fps_milli > zd_gpf_frame_low01_fps_milli(&g));
        ZD_CHECK_EQ(g.stats.percentile_reports, 1U);
        /* A 1% tail over a bigger sample averages the tail, not one frame:
         * 200 frames with 2 slow ones -> tail = 200/100 = 2 frames, both
         * 50 ms -> still 20000 milli. Add one 100 ms frame to widen it:
         * tail = 2 (the 100 ms and one 50 ms) -> avg 75 ms -> 13333 milli. */
        zd_gpf_init(&g);
        for (i = 0; i < 197; ++i)
            (void)zd_gpf_frame_record(&g, 8000, 16667);
        (void)zd_gpf_frame_record(&g, 50000, 16667);
        (void)zd_gpf_frame_record(&g, 50000, 16667);
        (void)zd_gpf_frame_record(&g, 100000, 16667);
        ZD_CHECK_OK(zd_gpf_frame_report(&g));
        ZD_CHECK_EQ(zd_gpf_frame_low1_fps_milli(&g), 13333U);
        ZD_CHECK_EQ(zd_gpf_frame_low01_fps_milli(&g), 10000U);
        ZD_CHECK(g.frames.avg_fps_milli > 60000U);
        /* Ring wraps at the sample capacity and keeps reporting. */
        for (i = 0; i < ZD_GPF_SAMPLE_CAP + 10; ++i)
            (void)zd_gpf_frame_record(&g, 16000, 16667);
        ZD_CHECK_EQ(g.frames.count, ZD_GPF_SAMPLE_CAP);
        ZD_CHECK_OK(zd_gpf_frame_report(&g));
        ZD_CHECK_EQ(zd_gpf_frame_p50(&g), 16000U);
        ZD_CHECK_EQ(zd_gpf_frame_worst(&g), 16000U);
    }
}

static void test_gpf_utilization_separate(void) {
    static struct zd_gpf g;
    zd_test_current = "gpf_utilization_separate";
    {
        zd_gpf_init(&g);
        ZD_CHECK_OK(zd_gpf_record_cpu(&g, 42));
        ZD_CHECK_OK(zd_gpf_record_gpu(&g, 87));
        /* CPU and GPU are recorded independently: one never moves the other. */
        ZD_CHECK_EQ(zd_gpf_cpu_pct(&g), 42U);
        ZD_CHECK_EQ(zd_gpf_gpu_pct(&g), 87U);
        ZD_CHECK_EQ(g.util.cpu_samples, 1U);
        ZD_CHECK_EQ(g.util.gpu_samples, 1U);
        ZD_CHECK_OK(zd_gpf_record_cpu(&g, 10));
        ZD_CHECK_EQ(zd_gpf_gpu_pct(&g), 87U);
        ZD_CHECK_EQ(zd_gpf_cpu_pct(&g), 10U);
        ZD_CHECK_EQ(zd_gpf_record_cpu(&g, 101), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_record_gpu(&g, 101), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_record_cpu(0, 10), GPF_EINVAL);
    }
}

static void test_gpf_thermal_and_memory(void) {
    static struct zd_gpf g;
    uint32_t i;
    zd_test_current = "gpf_thermal_and_memory";
    {
        zd_gpf_init(&g);
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 0U);
        ZD_CHECK_EQ(zd_gpf_thermal_clock_pct(&g), 100U);
        /* A single hot sample is inside the hysteresis: no immediate throttle. */
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 90));
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 0U);
        ZD_CHECK_EQ(g.thermal.hot_samples, 1U);
        /* Three consecutive hot samples throttle one step. */
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 90));
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 0U);
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 90));
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 1U);
        ZD_CHECK_EQ(zd_gpf_thermal_clock_pct(&g), 80U);
        /* A dip into the band holds; cooling recovers only after hysteresis. */
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 75));
        ZD_CHECK_EQ(g.thermal.hot_samples, 0U);
        ZD_CHECK_EQ(g.thermal.cool_samples, 0U);
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 1U);
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 60));
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 60));
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 1U);
        ZD_CHECK_OK(zd_gpf_thermal_record(&g, 60));
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 0U);
        ZD_CHECK_EQ(zd_gpf_thermal_clock_pct(&g), 100U);
        ZD_CHECK_EQ(g.thermal.throttles, 1U);
        ZD_CHECK_EQ(g.thermal.recoveries, 1U);
        /* Steps cap at 3 (clock floor 40%), never below. */
        for (i = 0; i < 20; ++i)
            (void)zd_gpf_thermal_record(&g, 95);
        ZD_CHECK_EQ(zd_gpf_thermal_step(&g), 3U);
        ZD_CHECK_EQ(zd_gpf_thermal_clock_pct(&g), 40U);
        ZD_CHECK_EQ(zd_gpf_thermal_record(&g, 200), GPF_EINVAL);
        /* Memory pressure and paging. */
        ZD_CHECK_OK(zd_gpf_memory_record(&g, 2048, 1536, 256));
        ZD_CHECK_EQ(zd_gpf_memory_pressure(&g), 75U);
        ZD_CHECK_OK(zd_gpf_paging_record(&g, 3, 4));
        ZD_CHECK_EQ(zd_gpf_paging_active(&g), 1U);
        ZD_CHECK_EQ(g.memory.page_in_ops, 3ULL);
        ZD_CHECK_EQ(g.memory.page_out_ops, 4ULL);
        ZD_CHECK_OK(zd_gpf_paging_record(&g, 0, 0));
        ZD_CHECK_EQ(zd_gpf_paging_active(&g), 0U);
        ZD_CHECK_EQ(zd_gpf_memory_record(&g, 2048, 4096, 0), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_memory_record(&g, 0, 0, 0), GPF_EINVAL);
        ZD_CHECK_EQ(g.memory.page_in_ops, 3ULL);
    }
}

static void test_gpf_load_times(void) {
    static struct zd_gpf g;
    zd_test_current = "gpf_load_times";
    {
        zd_gpf_init(&g);
        ZD_CHECK_OK(zd_gpf_load_record(&g, 120000, 1)); /* level load 120 ms */
        ZD_CHECK_OK(zd_gpf_load_record(&g, 30000, 0));  /* asset load 30 ms */
        ZD_CHECK_OK(zd_gpf_load_record(&g, 45000, 0));
        ZD_CHECK_OK(zd_gpf_shader_warm_record(&g, 9000));
        ZD_CHECK_EQ(g.load.loads, 3U);
        ZD_CHECK_EQ(g.load.level_loads, 1U);
        ZD_CHECK_EQ(g.load.asset_loads, 2U);
        ZD_CHECK_EQ(g.load.total_load_us, 195000ULL);
        ZD_CHECK_EQ(g.load.last_load_us, 45000U);
        ZD_CHECK_EQ(g.load.worst_load_us, 120000U);
        ZD_CHECK_EQ(g.load.shader_warm_us, 9000U);
        ZD_CHECK_EQ(g.stats.load_records, 3U);
        /* Load time is tracked independently of the frame samples. */
        ZD_CHECK_EQ(g.frames.count, 0U);
        ZD_CHECK_EQ(zd_gpf_load_record(&g, 0, 1), GPF_EINVAL);
        ZD_CHECK_EQ(g.load.loads, 3U);
    }
}

static void test_gpf_reproducible_benchmarks(void) {
    static struct zd_gpf a, b;
    const struct zd_gpf_bench_run *run;
    uint32_t i;
    zd_test_current = "gpf_reproducible_benchmarks";
    {
        zd_gpf_init(&a);
        zd_gpf_init(&b);
        /* A benchmark run without a configuration is refused: no generic
         * "it was fast" claims. */
        ZD_CHECK_EQ(zd_gpf_bench_record(&a, ZD_GPF_BENCH_COLD), GPF_EBUSY);
        ZD_CHECK_EQ(a.stats.benchmark_rejects, 1U);
        /* Configuration requires every reproducibility field. */
        ZD_CHECK_EQ(zd_gpf_config_begin(&a, "g560-render", 1920, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0, 1,
                                        0xABCD), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_config_begin(&a, "", 1920, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0xABCD), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_config_begin(&a, "g560-render", 1920, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_config_begin(&a, "g560-render", 0, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0xABCD), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_config_begin(&a, "g560-render", 1920, 1080, 0,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0xABCD), GPF_EINVAL);
        ZD_CHECK_EQ(zd_gpf_config_begin(&a, "g560-render", 1920, 1080, 60,
                                        (enum zd_gpf_mode)9, 0x1234, 1,
                                        0xABCD), GPF_EINVAL);
        ZD_CHECK_EQ(a.stats.config_rejects, 6U);
        ZD_CHECK_EQ(zd_gpf_config_hash(&a), 0U);
        ZD_CHECK_OK(zd_gpf_config_begin(&a, "g560-render", 1920, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0xABCD));
        ZD_CHECK(zd_gpf_config_hash(&a) != 0U);
        /* A configuration fingerprint is deterministic and field-sensitive. */
        ZD_CHECK_OK(zd_gpf_config_begin(&b, "g560-render", 1920, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0xABCD));
        ZD_CHECK_EQ(zd_gpf_config_comparable(&a, &b), 1);
        ZD_CHECK_EQ(zd_gpf_config_hash(&a), zd_gpf_config_hash(&b));
        ZD_CHECK_OK(zd_gpf_config_begin(&b, "g560-render", 1920, 1080, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1235, 1,
                                        0xABCD));
        ZD_CHECK_EQ(zd_gpf_config_comparable(&a, &b), 0);
        ZD_CHECK(zd_gpf_config_hash(&a) != zd_gpf_config_hash(&b));
        /* Record frame samples, then one cold and one warm repetition. */
        for (i = 0; i < 32; ++i)
            (void)zd_gpf_frame_record(&a, 8000 + (i == 0 ? 4000 : 0), 16667);
        ZD_CHECK_OK(zd_gpf_frame_report(&a));
        ZD_CHECK_OK(zd_gpf_load_record(&a, 250000, 1));
        ZD_CHECK_OK(zd_gpf_bench_record(&a, ZD_GPF_BENCH_COLD));
        ZD_CHECK_EQ(zd_gpf_bench_phase_count(&a, ZD_GPF_BENCH_COLD), 1U);
        ZD_CHECK_EQ(zd_gpf_bench_phase_count(&a, ZD_GPF_BENCH_WARM), 0U);
        ZD_CHECK_EQ(zd_gpf_bench_both_phases(&a), 0);
        ZD_CHECK_OK(zd_gpf_bench_record(&a, ZD_GPF_BENCH_WARM));
        ZD_CHECK_EQ(zd_gpf_bench_count(&a), 2U);
        ZD_CHECK_EQ(zd_gpf_bench_both_phases(&a), 1);
        /* Repetition: the same phase can run again and is counted. */
        ZD_CHECK_OK(zd_gpf_bench_record(&a, ZD_GPF_BENCH_WARM));
        ZD_CHECK_EQ(zd_gpf_bench_phase_count(&a, ZD_GPF_BENCH_WARM), 2U);
        ZD_CHECK_EQ(a.bench.stats.cold_runs, 1U);
        ZD_CHECK_EQ(a.bench.stats.warm_runs, 2U);
        /* Each run carries the config hash, measured FPS lows and p99. */
        run = zd_gpf_bench_get(&a, 0);
        ZD_CHECK(run != 0);
        ZD_CHECK_EQ(run->phase, ZD_GPF_BENCH_COLD);
        ZD_CHECK_EQ(run->config_hash, zd_gpf_config_hash(&a));
        ZD_CHECK(run->avg_fps_milli > 0U);
        ZD_CHECK(run->low1_fps_milli > 0U);
        ZD_CHECK(run->p99_us >= 8000U);
        ZD_CHECK_EQ(run->load_us, 250000U);
        ZD_CHECK(zd_gpf_bench_get(&a, 99) == 0);
        /* Bad phase rejected. */
        ZD_CHECK_EQ(zd_gpf_bench_record(&a, (enum zd_gpf_bench_phase)7),
                    GPF_EINVAL);
        /* A configuration change makes the earlier phase runs incomparable:
         * the cold/warm pair must be re-established under the new hash. */
        ZD_CHECK_OK(zd_gpf_config_begin(&a, "g560-render", 1280, 720, 60,
                                        ZD_GPF_MODE_PERFORMANCE, 0x1234, 1,
                                        0xABCD));
        ZD_CHECK_EQ(zd_gpf_bench_both_phases(&a), 0);
    }
}

void zd_test_gaming_policy_suite(void) {
    printf(" suite: gaming-performance-policy\n");
    ZD_RUN(test_gpf_mode_policy);
    ZD_RUN(test_gpf_cpu_governor);
    ZD_RUN(test_gpf_gpu_policy);
    ZD_RUN(test_gpf_background_suppression);
    ZD_RUN(test_gpf_shader_scheduling);
    ZD_RUN(test_gpf_asset_cache);
    ZD_RUN(test_gpf_frame_percentiles);
    ZD_RUN(test_gpf_utilization_separate);
    ZD_RUN(test_gpf_thermal_and_memory);
    ZD_RUN(test_gpf_load_times);
    ZD_RUN(test_gpf_reproducible_benchmarks);
}
