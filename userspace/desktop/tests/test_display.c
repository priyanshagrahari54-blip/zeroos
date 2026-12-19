#include <zeroos/desktop/display.h>
#include "test_harness.h"

/* Full G560 display-driver tests: init/validation, probe + connectors/deep-color,
 * hotplug, mode, reset, BO free-list + contexts + command coalescing, damage
 * merge, the exact present-call contract (rect-local source pointer, stride and
 * byte accounting), pacing, failure suspension/recovery, metrics, render-ahead
 * (stable 60Hz, 0 missed vsync), mailbox low-latency, urgent fast-path, idle
 * no-op skip, and the G560-LOCKED honest model. */

struct fake_display {
    struct zeroos_display_info info;
    int query_result;
    int present_result;
    uint32_t query_calls;
    uint32_t present_calls;
    uint32_t last_x, last_y, last_w, last_h, last_stride;
    const uint8_t *last_pixels;
};

static int fake_query(void *context, struct zeroos_display_info *info) {
    struct fake_display *fake = context;
    fake->query_calls++;
    if (fake->query_result != 0)
        return fake->query_result;
    *info = fake->info;
    return 0;
}

static int fake_present(void *context, uint32_t x, uint32_t y, uint32_t w,
                        uint32_t h, uint32_t stride, const void *pixels) {
    struct fake_display *fake = context;
    fake->present_calls++;
    fake->last_x = x; fake->last_y = y; fake->last_w = w; fake->last_h = h;
    fake->last_stride = stride; fake->last_pixels = pixels;
    return fake->present_result;
}

static uint32_t ticks_value;
static uint64_t counting_ticks(void *context) {
    (void)context;
    return ticks_value;
}

static void fill_valid_info(struct fake_display *fake) {
    memset(fake, 0, sizeof(*fake));
    fake->info.width = 1024;
    fake->info.height = 768;
    fake->info.pitch = 4096;
    fake->info.bpp = 32;
    fake->info.byte_size = 4096ULL * 768ULL;
    fake->info.flags = ZEROOS_DISPLAY_FLAG_PRESENT;
    fake->query_result = 0;
    fake->present_result = 0;
}

static struct zd_display_ops make_ops(struct fake_display *fake) {
    struct zd_display_ops ops;
    ops.query_info = fake_query;
    ops.present = fake_present;
    ops.ticks = counting_ticks;
    ops.now = 0;
    ops.context = fake;
    return ops;
}

/* ops is not an lvalue once returned from make_ops(); stash it and return a
 * pointer so callers can write zd_display_service_init(&s, make_ops_p(&f), 0). */
static struct zd_display_ops ops_storage;
static struct zd_display_ops *make_ops_p(struct fake_display *fake) {
    ops_storage = make_ops(fake);
    return &ops_storage;
}

/* ---------------- lifecycle / probe ---------------- */

static void test_init_validation(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_display_ops ops = make_ops(&fake);
    struct zd_display_ops incomplete = ops;

    memset(&fake, 0, sizeof(fake));
    ZD_CHECK_EQ(zd_display_service_init(0, &ops, 0), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_display_service_init(&service, 0, 0), -ZD_EINVAL);
    incomplete.query_info = 0;
    ZD_CHECK_EQ(zd_display_service_init(&service, &incomplete, 0), -ZD_EINVAL);
    incomplete = ops; incomplete.present = 0;
    ZD_CHECK_EQ(zd_display_service_init(&service, &incomplete, 0), -ZD_EINVAL);
    incomplete = ops; incomplete.ticks = 0;
    ZD_CHECK_EQ(zd_display_service_init(&service, &incomplete, 0), -ZD_EINVAL);
    incomplete = ops;
    ZD_CHECK_OK(zd_display_service_init(&service, &incomplete, 0));
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_ATTACHING);
    ZD_CHECK_EQ(service.power_mode, 1u);           /* always full power */
    ZD_CHECK_EQ(service.target_w, ZD_DISPLAY_G560_W);
    ZD_CHECK_EQ(service.target_hz, ZD_DISPLAY_PRESENT_HZ);
    ZD_CHECK_EQ(service.backend, ZD_DISPLAY_BACKEND_SOFTWARE);
}

static void test_probe_live_and_degraded(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_OK(zd_display_service_probe(&service));
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_LIVE);
    ZD_CHECK_EQ(service.width, 1024u);
    ZD_CHECK_EQ(service.height, 768u);
    ZD_CHECK_EQ(service.conn[0].connected, 1u);
    ZD_CHECK_EQ(service.conn[1].connected, 0u);

    /* degraded: query error */
    fake.query_result = -ZD_ENODEV;
    ZD_CHECK_EQ(zd_display_service_probe(&service), -ZD_ENODEV);
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_DEGRADED);

    /* degraded: no PRESENT flag */
    fill_valid_info(&fake);
    fake.info.flags = 0;
    ZD_CHECK_EQ(zd_display_service_probe(&service), -ZD_ENOENT);
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_DEGRADED);
}

static void test_connectors_and_deep_color(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    /* Built-in supports deep-color; HDMI does not. */
    ZD_CHECK_EQ(zd_display_service_supports_deep_color(&service, 0), 1u);
    ZD_CHECK_EQ(zd_display_service_supports_deep_color(&service, 1), 0u);
}

static void test_hotplug_scan(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    ZD_CHECK_EQ(zd_display_service_hotplug_scan(&service), 0);  /* no change */
    ZD_CHECK_EQ(service.conn[0].connected, 1u);
    ZD_CHECK_EQ(service.conn[1].connected, 0u);
}

static void test_set_mode_validation(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_OK(zd_display_service_set_mode(&service, 1366, 768, 32));
    ZD_CHECK_OK(zd_display_service_set_mode(&service, 1366, 768, 30)); /* deep-color bpp */
    ZD_CHECK_ERR(zd_display_service_set_mode(&service, 0, 768, 32), ZD_EINVAL);
    ZD_CHECK_ERR(zd_display_service_set_mode(&service, 1366, 768, 9), ZD_EINVAL);
    /* G560 cannot present beyond 1080p */
    ZD_CHECK_ERR(zd_display_service_set_mode(&service, 3840, 2160, 32), ZD_EINVAL);
}

static void test_reset_recovers(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_mode(&service, 1024, 768, 32);
    /* Force a failure circuit, then reset recovers it. */
    service.state = ZD_DISPLAY_SUSPENDED;
    ZD_CHECK_OK(zd_display_service_reset(&service));
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_LIVE);
    ZD_CHECK_EQ(service.mode_w, 1024u);
}

/* ---------------- resources: BO free-list + contexts ---------------- */

static void test_ctx_and_bo_freelist(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint32_t ctx = 0, bo = 0, bo2 = 0;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);

    ZD_CHECK_OK(zd_display_service_ctx_create(&service, &ctx));
    ZD_CHECK_EQ(ctx, 1u);
    ZD_CHECK_OK(zd_display_service_ctx_create(&service, &ctx));
    ZD_CHECK_EQ(ctx, 2u);

    ZD_CHECK_OK(zd_display_service_bo_alloc(&service, 1, 4096, &bo));
    ZD_CHECK_EQ(bo, 1u);
    ZD_CHECK_EQ(service.bo_count, 1u);
    ZD_CHECK_EQ(service.stats.bo_bytes_used, 4096u);
    ZD_CHECK_EQ(service.stats.bo_bytes_used, 4096u);
    ZD_CHECK_OK(zd_display_service_bo_alloc(&service, 1, 2048, &bo2));
    ZD_CHECK_EQ(bo2, 2u);
    ZD_CHECK_EQ(service.stats.bo_bytes_used, 6144u);

    ZD_CHECK_OK(zd_display_service_bo_free(&service, bo));
    ZD_CHECK_EQ(service.bo_count, 1u);
    ZD_CHECK_EQ(service.stats.bo_bytes_used, 2048u);
    ZD_CHECK_ERR(zd_display_service_bo_free(&service, bo), ZD_EINVAL); /* double free */
    /* Freed slot is reused (O(1) free-list). */
    ZD_CHECK_OK(zd_display_service_bo_alloc(&service, 1, 8192, &bo));
    ZD_CHECK_EQ(bo, 1u);
}

static void test_cmd_coalesce(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint32_t ctx = 1;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_set_opts(&service, ZD_DISPLAY_OPT_COALESCE);
    zd_display_service_cmd_fill(&service, ctx, 0, 0, 8, 8, 0xFF00FF00u, 0);
    ZD_CHECK_EQ(service.stats.commands_executed, 1u);
    /* identical in-flight cmd is dropped */
    zd_display_service_cmd_fill(&service, ctx, 0, 0, 8, 8, 0xFF00FF00u, 0);
    ZD_CHECK_EQ(service.stats.commands_executed, 1u);
    ZD_CHECK_EQ(service.stats.commands_coalesced, 1u);
    /* different cmd executes */
    zd_display_service_cmd_fill(&service, ctx, 1, 1, 8, 8, 0xFF00FF00u, 0);
    ZD_CHECK_EQ(service.stats.commands_executed, 2u);
}

static void test_damage_merge_and_clip(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_opts(&service, ZD_DISPLAY_OPT_DAMAGE_MERGE);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_EQ(service.pending_valid, 1u);
    ZD_CHECK_EQ(service.pending_damage.w, 8);
    ZD_CHECK_EQ(service.stats.damage_rects_raw, 1u);
    /* second mark unions into one rect */
    zd_display_service_mark_dirty(&service, (struct zd_rect){16, 0, 8, 8});
    ZD_CHECK_EQ(service.pending_damage.x, 0);
    ZD_CHECK_EQ(service.pending_damage.w, 24);
    ZD_CHECK_EQ(service.stats.damage_merged, 1u);
    /* out-of-bounds rect returns early and leaves existing damage intact */
    zd_display_service_mark_dirty(&service, (struct zd_rect){2000, 0, 8, 8});
    ZD_CHECK_EQ(service.pending_valid, 1u);
    ZD_CHECK_EQ(service.pending_damage.w, 24);
}

/* ---------------- presentation contract ---------------- */

static void test_present_contract(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_mode(&service, 1024, 768, 32);
    zd_display_service_set_opts(&service, ZD_DISPLAY_OPT_PAGE_FLIP);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 0));
    ZD_CHECK_EQ(fake.present_calls, 1u);
    ZD_CHECK_EQ(fake.last_x, 0u);
    ZD_CHECK_EQ(fake.last_y, 0u);
    ZD_CHECK_EQ(fake.last_w, 8u);
    ZD_CHECK_EQ(fake.last_h, 8u);
    ZD_CHECK_EQ(fake.last_stride, 1024u * 4u);
    /* page-flip: a full frame of re-upload is saved, 0 bytes moved */
    ZD_CHECK_EQ(service.stats.bytes_saved_pageflip, 1024u * 768u * 4u);
    ZD_CHECK_EQ(service.stats.bytes_moved, 0u);
    ZD_CHECK_EQ(service.stats.frames_presented, 1u);
    ZD_CHECK_EQ(service.pending_valid, 0u);
}

static void test_pacing(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    /* 1000 ticks/sec, 60Hz target => ~16 tick interval */
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 0));
    /* within budget => coalesced, no redundant present */
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_EQ(zd_display_service_present(&service, fb, 1024 * 4, 5), -ZD_EAGAIN);
    ZD_CHECK_EQ(service.stats.frames_coalesced, 1u);
    /* a frame budget later => shows again */
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 20));
    ZD_CHECK_EQ(service.stats.frames_presented, 2u);
}

static void test_failure_suspension_and_recovery(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    fake.present_result = -ZD_ENODEV;
    zd_display_service_init(&service, make_ops_p(&fake), 2); /* limit 2 */
    zd_display_service_probe(&service);
    for (i = 0; i < 3; ++i) {
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
        zd_display_service_present(&service, fb, 1024 * 4, (uint64_t)i * 100);
    }
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_SUSPENDED);
    /* recovery: reset re-opens the circuit */
    fake.present_result = 0;
    ZD_CHECK_OK(zd_display_service_reset(&service));
    ZD_CHECK_EQ(service.state, ZD_DISPLAY_LIVE);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 500));
    ZD_CHECK_EQ(service.stats.frames_presented, 1u);
}

static void test_metrics_integration(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_metrics m;
    struct zd_display_stats st;
    uint8_t fb[1024 * 768 * 4];
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_metrics(&service, &m);
    zd_metrics_init(&m);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    zd_display_service_present(&service, fb, 1024 * 4, 0);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    zd_display_service_present(&service, fb, 1024 * 4, 100);
    ZD_CHECK(zd_metrics_get(&m, ZD_METRIC_FRAMES_PRESENTED) >= 2);
    ZD_CHECK_OK(zd_display_service_metrics(&service, &st));
    ZD_CHECK_EQ(st.frames_presented, 2u);
}

/* ---------------- render-ahead / mailbox / urgent / idle ---------------- */

static void test_render_ahead_stable_60(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    zd_display_service_set_render_ahead(&service, 2);
    ticks_value = 0;
    for (i = 0; i < 240; ++i) {
        ticks_value = i * 8;  /* ~120fps app into a 60Hz display */
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        zd_display_service_present(&service, fb, 1024 * 4, ticks_value);
    }
    /* every app frame is absorbed; vsync grid stays stable, 0 missed */
    ZD_CHECK(service.stats.frames_buffered > 0);
    ZD_CHECK_EQ(service.stats.frames_missed, 0u);
    ZD_CHECK(service.stats.frames_delivered > 0);
}

static void test_mailbox_lowest_latency(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_opts(&service, ZD_DISPLAY_OPT_MAILBOX);
    /* two rapid presents within one vsync => both shown, newest wins, stale dropped */
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
    ZD_CHECK_OK(zd_display_service_present_mailbox(&service, fb, 1024 * 4, 10));
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
    ZD_CHECK_OK(zd_display_service_present_mailbox(&service, fb, 1024 * 4, 10));
    ZD_CHECK_EQ(service.stats.frames_mailbox_presented, 2u);
    ZD_CHECK_EQ(service.stats.frames_stale_dropped, 1u);
}

static void test_urgent_fast_path(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    /* establish a last-present tick, then within budget a normal present coalesces */
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
    ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 0));
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
    ZD_CHECK_EQ(zd_display_service_present(&service, fb, 1024 * 4, 5), -ZD_EAGAIN);
    /* ...but urgent bypasses the budget and shows immediately */
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
    ZD_CHECK_OK(zd_display_service_present_urgent(&service, fb, 1024 * 4, 5));
    ZD_CHECK_EQ(service.stats.frames_urgent, 1u);
}

static void test_idle_present_skip(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    /* nothing queued => idle no-op, no present call, no bytes moved */
    ZD_CHECK_EQ(zd_display_service_present(&service, fb, 1024 * 4, 0), -ZD_EAGAIN);
    ZD_CHECK_EQ(service.stats.frames_idle_skipped, 1u);
    ZD_CHECK_EQ(fake.present_calls, 0u);
}

/* ---------------- G560-LOCKED honest model ---------------- */

static void test_g560_default_target(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_EQ(service.target_w, ZD_DISPLAY_G560_W);
    ZD_CHECK_EQ(service.target_h, ZD_DISPLAY_G560_H);
    ZD_CHECK_EQ(service.target_hz, ZD_DISPLAY_PRESENT_HZ);
    ZD_CHECK_EQ(service.max_hz, ZD_DISPLAY_MAX_HZ);
    ZD_CHECK_EQ(service.backend, ZD_DISPLAY_BACKEND_SOFTWARE);
    ZD_CHECK_EQ(service.power_mode, 1u);
    ZD_CHECK_EQ(service.hw_decode, 0u);
    ZD_CHECK_EQ(service.hdr_capable, 0u);
    ZD_CHECK_EQ(service.deep_color, 0u);
}

static void test_g560_refresh_capped_at_60hz(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_OK(zd_display_service_set_target(&service, 1920, 1080, 60)); /* HDMI 1080p */
    ZD_CHECK_EQ(service.target_hz, 60u);
    /* 144Hz clamped to the G560 hardware 60Hz (no high-refresh) */
    ZD_CHECK_OK(zd_display_service_set_target(&service, 1920, 1080, 144));
    ZD_CHECK_EQ(service.target_hz, 60u);
    ZD_CHECK_OK(zd_display_service_set_target(&service, 1920, 1080, 500));
    ZD_CHECK_EQ(service.target_hz, 60u);
    /* no 4K */
    ZD_CHECK_ERR(zd_display_service_set_target(&service, 3840, 2160, 60), ZD_EINVAL);
}

static void test_g560_always_full_power_and_eco(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_EQ(service.power_mode, 1u);
    ZD_CHECK_ERR(zd_display_service_set_eco(&service, 1), ZD_EPERM);  /* locked */
    ZD_CHECK_EQ(service.eco, 0u);
    ZD_CHECK_OK(zd_display_service_set_power_mode(&service, 0));
    ZD_CHECK_OK(zd_display_service_set_eco(&service, 1));
    ZD_CHECK_EQ(service.target_w, ZD_DISPLAY_ECO_W);
    ZD_CHECK_EQ(service.target_hz, ZD_DISPLAY_ECO_HZ);
    ZD_CHECK_OK(zd_display_service_set_power_mode(&service, 1));
    ZD_CHECK_EQ(service.target_w, ZD_DISPLAY_G560_W);
    ZD_CHECK_EQ(service.target_hz, ZD_DISPLAY_PRESENT_HZ);
}

static void test_g560_clock_governor(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_set_clock_hz(&service, 500000000ull);
    ZD_CHECK_EQ(service.clock_tier, 0u);
    ZD_CHECK_EQ(service.render_ahead_max, 1u);
    zd_display_service_set_clock_hz(&service, 3500000000ull);
    ZD_CHECK_EQ(service.clock_tier, 3u);
    ZD_CHECK_EQ(service.render_ahead_max, 8u);
    ZD_CHECK_EQ(service.target_hz, ZD_DISPLAY_MAX_HZ);  /* still 60 */
    zd_display_service_set_target(&service, 1920, 1080, 240);
    zd_display_service_set_clock_hz(&service, 3500000000ull);
    ZD_CHECK_EQ(service.target_hz, 60u);                 /* clamped */
}

static void test_g560_deep_color_software_only(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_OK(zd_display_service_set_deep_color(&service, 1));
    ZD_CHECK_EQ(service.deep_color, 1u);
    ZD_CHECK_EQ(service.hdr_capable, 0u);   /* SDR panel: no HDR claim */
    ZD_CHECK_OK(zd_display_service_set_deep_color(&service, 0));
    ZD_CHECK_EQ(service.deep_color, 0u);
}

static void test_g560_hw_decode_unsupported(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_EQ(zd_display_service_hw_decode_supported(&service, 1), 0u);
    ZD_CHECK_EQ(zd_display_service_hw_decode_supported(&service, 99), 0u);
}

static void test_g560_pressure_adaptive_res(void) {
    struct zd_display_service service;
    struct fake_display fake;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_set_pressure(&service, 1);
    ZD_CHECK_EQ(service.target_w, ZD_DISPLAY_ECO_W);  /* drop res under pressure */
    zd_display_service_set_pressure(&service, 0);
    ZD_CHECK_EQ(service.target_w, ZD_DISPLAY_G560_W); /* restore native */
}

/* ---------------- maturity / stability ---------------- */

static void test_render_ahead_overload_misses(void) {
    /* A burst beyond render-ahead depth is a genuine missed-vsync (backpressure),
     * not a silent coalesce. With depth 1, only the first frame in a vsync
     * window is shown; the rest are counted as missed. */
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    zd_display_service_set_render_ahead(&service, 1);  /* depth 1 */
    for (i = 0; i < 3; ++i) {  /* all within vsync slot 0 */
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        zd_display_service_present(&service, fb, 1024 * 4, (uint64_t)i);
    }
    ZD_CHECK_EQ(service.stats.frames_presented, 1u);
    ZD_CHECK_EQ(service.stats.frames_missed, 2u);
    ZD_CHECK_EQ(service.stats.frames_coalesced, 0u);
}

static void test_soak_60hz_exact(void) {
    /* A steady 60fps producer hitting the vsync grid exactly: every frame is
     * delivered, none coalesced, none missed — the stable-60Hz guarantee. */
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    for (i = 0; i < 1000; ++i) {
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, (uint64_t)i * 16));
    }
    ZD_CHECK_EQ(service.stats.frames_presented, 1000u);
    ZD_CHECK_EQ(service.stats.frames_missed, 0u);
    ZD_CHECK_EQ(service.stats.frames_coalesced, 0u);
}

static void test_soak_120hz_render_ahead(void) {
    /* A 120fps producer into a 60Hz display: render-ahead depth 2 absorbs the
     * burst (2 frames per vsync window) so nothing is ever missed. */
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    zd_display_service_set_render_ahead(&service, 2);
    for (i = 0; i < 2000; ++i) {
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, (uint64_t)i * 8));
    }
    ZD_CHECK_EQ(service.stats.frames_presented, 2000u);
    ZD_CHECK_EQ(service.stats.frames_missed, 0u);
    ZD_CHECK(service.stats.frames_buffered > 0);
    ZD_CHECK(service.stats.frames_delivered > 0);
}

static void test_latency_sampler(void) {
    /* The rolling-window latency sampler must actually populate p50/p95 once the
     * window is warm, and convert to microseconds when a tick rate is known. */
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_tick_rate(&service, 1000);
    zd_display_service_set_target(&service, 1024, 768, 60);
    for (i = 0; i < 20; ++i) {  /* one new vsync every 16 ticks */
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        zd_display_service_present(&service, fb, 1024 * 4, (uint64_t)i * 16);
    }
    ZD_CHECK(service.latency_p50 > 0);
    ZD_CHECK_EQ(service.latency_p50, 16u);     /* 16 ticks between vsyncs */
    ZD_CHECK_EQ(service.latency_p95, 16u);
    ZD_CHECK_EQ(service.latency_p50_us, 16000u);  /* 16 ticks * 1000 us/tick */
}

static void test_malformed_inputs_and_bounds(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_display_ops bad;
    uint8_t fb[16];
    fill_valid_info(&fake);
    ZD_CHECK_EQ(zd_display_service_init(0, make_ops_p(&fake), 0), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_display_service_init(&service, 0, 0), -ZD_EINVAL);
    bad = make_ops(&fake);
    bad.present = 0;
    ZD_CHECK_EQ(zd_display_service_init(&service, &bad, 0), -ZD_EINVAL);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_EQ(zd_display_service_present(0, fb, 4, 0), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_display_service_present(&service, 0, 4, 0), -ZD_EINVAL);
    ZD_CHECK_ERR(zd_display_service_set_mode(&service, 0, 0, 32), ZD_EINVAL);
    ZD_CHECK_ERR(zd_display_service_set_mode(&service, 100, 100, 9), ZD_EINVAL);
    ZD_CHECK_ERR(zd_display_service_set_mode(&service, 3840, 2160, 32), ZD_EINVAL);
    ZD_CHECK_ERR(zd_display_service_set_target(&service, 0, 768, 60), ZD_EINVAL);
    ZD_CHECK_OK(zd_display_service_set_target(&service, 1920, 1080, 500));
    ZD_CHECK_EQ(service.target_hz, 60u);  /* 500Hz clamped to G560 60Hz */
    ZD_CHECK_ERR(zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4}),
                 ZD_EINVAL);  /* before probe: no geometry */
    zd_display_service_probe(&service);
    zd_display_service_set_cursor(&service, 999999, 999999, 1);
    ZD_CHECK_EQ(service.cursor_x, (int32_t)(service.width - 1));
    ZD_CHECK_EQ(service.cursor_y, (int32_t)(service.height - 1));
}

static void test_reset_recovery_stress(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t fb[1024 * 768 * 4];
    uint32_t cycle;
    fill_valid_info(&fake);
    fake.present_result = -ZD_ENODEV;
    zd_display_service_init(&service, make_ops_p(&fake), 2);
    zd_display_service_probe(&service);
    for (cycle = 0; cycle < 5; ++cycle) {
        uint32_t i;
        for (i = 0; i < 3; ++i) {
            zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
            zd_display_service_present(&service, fb, 1024 * 4, (uint64_t)i * 100);
        }
        ZD_CHECK_EQ(service.state, ZD_DISPLAY_SUSPENDED);
        fake.present_result = 0;
        ZD_CHECK_OK(zd_display_service_reset(&service));
        ZD_CHECK_EQ(service.state, ZD_DISPLAY_LIVE);
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
        ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 500));
        ZD_CHECK_EQ(service.stats.frames_presented, (uint64_t)(cycle + 1));
        fake.present_result = -ZD_ENODEV;  /* re-arm for next cycle */
    }
}

/* ---------------- suite ---------------- */

void zd_test_display_suite(void) {
    zd_test_current = "display";
    test_init_validation();
    test_probe_live_and_degraded();
    test_connectors_and_deep_color();
    test_hotplug_scan();
    test_set_mode_validation();
    test_reset_recovers();
    test_ctx_and_bo_freelist();
    test_cmd_coalesce();
    test_damage_merge_and_clip();
    test_present_contract();
    test_pacing();
    test_failure_suspension_and_recovery();
    test_metrics_integration();
    test_render_ahead_stable_60();
    test_mailbox_lowest_latency();
    test_urgent_fast_path();
    test_idle_present_skip();
    test_g560_default_target();
    test_g560_refresh_capped_at_60hz();
    test_g560_always_full_power_and_eco();
    test_g560_clock_governor();
    test_g560_deep_color_software_only();
    test_g560_hw_decode_unsupported();
    test_g560_pressure_adaptive_res();
    test_render_ahead_overload_misses();
    test_soak_60hz_exact();
    test_soak_120hz_render_ahead();
    test_latency_sampler();
    test_malformed_inputs_and_bounds();
    test_reset_recovery_stress();
    zd_test_current = "main";
}
