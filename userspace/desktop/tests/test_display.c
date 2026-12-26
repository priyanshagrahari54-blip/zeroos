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
    uint64_t vblank_count_value;
    int64_t vblank_wait_result;
    uint64_t vblank_wait_after;
    uint64_t vblank_wait_timeout;
    uint32_t vblank_wait_calls;
    struct zeroos_display_hw_state hw_state;
    int64_t hw_state_result;
    uint32_t hw_state_calls;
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

static uint64_t fake_vblank_count(void *context) {
    struct fake_display *fake=context;
    return fake->vblank_count_value;
}

static int64_t fake_wait_vblank(void *context, uint64_t after,
                                uint64_t timeout_ticks) {
    struct fake_display *fake=context;
    fake->vblank_wait_calls++;
    fake->vblank_wait_after=after;
    fake->vblank_wait_timeout=timeout_ticks;
    return fake->vblank_wait_result;
}

static int64_t fake_hardware_state(void *context,
                                   struct zeroos_display_hw_state *out) {
    struct fake_display *fake=context;
    fake->hw_state_calls++;
    if (fake->hw_state_result!=0)
        return fake->hw_state_result;
    *out=fake->hw_state;
    return 0;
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
    ops.edid = 0;
    ops.set_dpms = 0;
    ops.set_gamma = 0;
    ops.flip_count = 0;
    ops.vblank_count = fake_vblank_count;
    ops.wait_vblank = fake_wait_vblank;
    ops.hardware_state = fake_hardware_state;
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
    fake.vblank_count_value=10;
    fake.vblank_wait_result=11;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_mode(&service, 1024, 768, 32);
    zd_display_service_set_tick_rate(&service, 600);
    zd_display_service_set_opts(&service, ZD_DISPLAY_OPT_PAGE_FLIP|
                                          ZD_DISPLAY_OPT_VBLANK_ALIGN);
    zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 8, 8});
    ZD_CHECK_OK(zd_display_service_present(&service, fb, 1024 * 4, 0));
    ZD_CHECK_EQ(fake.present_calls, 1u);
    ZD_CHECK_EQ(fake.last_x, 0u);
    ZD_CHECK_EQ(fake.last_y, 0u);
    ZD_CHECK_EQ(fake.last_w, 8u);
    ZD_CHECK_EQ(fake.last_h, 8u);
    ZD_CHECK_EQ(fake.last_stride, 1024u * 4u);
    /* Legacy PAGE_FLIP is intentionally not faked: this path copies damage. */
    ZD_CHECK_EQ(service.stats.bytes_moved, 8u * 8u * 4u);
    ZD_CHECK_EQ(service.stats.vblank_aligned_presents, 1u);
    ZD_CHECK_EQ(service.stats.vblank_wait_fallbacks, 0u);
    ZD_CHECK_EQ(fake.vblank_wait_calls, 1u);
    ZD_CHECK_EQ(fake.vblank_wait_after, 10u);
    ZD_CHECK_EQ(fake.vblank_wait_timeout, 20u);
    ZD_CHECK_EQ(service.stats.frames_presented, 1u);
    ZD_CHECK_EQ(service.pending_valid, 0u);

    /* Timed-out alignment falls back to the bounded software copy. */
    fake.vblank_wait_result=-110;
    zd_display_service_mark_dirty(&service,(struct zd_rect){0,0,8,8});
    ZD_CHECK_OK(zd_display_service_present_urgent(&service,fb,1024*4,1));
    ZD_CHECK_EQ(fake.present_calls,2u);
    ZD_CHECK_EQ(service.stats.vblank_wait_fallbacks,1u);
    ZD_CHECK_EQ(service.stats.bytes_moved,2u*8u*8u*4u);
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

/* ---------------- broad driver: EDID / connectors / planes / color / DPMS ---------------- */

/* Replicated G560 EDID builder so the parser can be exercised on a known,
 * independently-constructed blob (not just the driver's own synthesis path). */
static void test_make_edid(uint8_t *b) {
    uint32_t i, sum = 0;
    static const uint8_t hdr[8] = {0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00};
    for (i = 0; i < 128; ++i) b[i] = 0;
    for (i = 0; i < 8; ++i) b[i] = hdr[i];
    b[8]=0x30; b[9]=0xAE; b[10]=0x26; b[11]=0x40;
    b[12]=0; b[13]=0; b[14]=0; b[15]=0;
    b[16]=1; b[17]=20; b[18]=1; b[19]=4;
    b[20]=0x80; b[21]=34; b[22]=19; b[23]=0x78; b[24]=0x02;
    b[25]=0xEE; b[26]=0x91; b[27]=0xA3; b[28]=0x54; b[29]=0x4C;
    b[30]=0x99; b[31]=0x26; b[32]=0x0F; b[33]=0x50; b[34]=0x54;
    b[35]=0x21; b[36]=0x08; b[37]=0x00;
    for (i = 38; i < 54; ++i) b[i] = 0x01;
    b[54]=0x00; b[55]=0x1B; b[56]=0x56; b[57]=0x4A; b[58]=0x50; b[59]=0x00;
    b[60]=0x20; b[61]=0x30; b[62]=0x10; b[63]=0x10; b[64]=0x11; b[65]=0x00;
    b[66]=0x58; b[67]=0x01; b[68]=0xC2; b[69]=0x00; b[70]=0x00; b[71]=0x00;
    b[72]=0x00; b[73]=0x00; b[74]=0x00; b[75]=0xFC;
    b[76]=0x00; b[77]='G'; b[78]='5'; b[79]='6'; b[80]='0';
    b[81]=0x00; b[82]=0x00; b[83]=0x00; b[84]=0x00; b[85]=0x00;
    b[86]=0x00; b[87]=0x00; b[88]=0x00; b[89]=0x0A;
    for (i = 90; i < 126; ++i) b[i] = 0x00;
    b[126] = 0x00;
    for (i = 0; i < 127; ++i) sum += b[i];
    b[127] = (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);
}

static void test_edid_parse(void) {
    uint8_t blob[128];
    struct zd_display_edid e;
    uint32_t i;
    test_make_edid(blob);
    ZD_CHECK_OK(zd_display_edid_parse(blob, sizeof(blob), &e));
    ZD_CHECK(e.valid == 1u);
    ZD_CHECK_EQ(e.vendor[0], 'L');
    ZD_CHECK_EQ(e.vendor[1], 'E');
    ZD_CHECK_EQ(e.vendor[2], 'N');
    ZD_CHECK_EQ(e.year, 2010u);
    ZD_CHECK_EQ(e.native_w, 1366u);
    ZD_CHECK_EQ(e.native_h, 768u);
    ZD_CHECK(e.timing_count >= 1u);
    /* a 1366x768@60 timing must be present and 60Hz-capped */
    for (i = 0; i < e.timing_count; ++i) {
        ZD_CHECK(e.timings[i].hz <= 60u);
        ZD_CHECK(e.timings[i].width <= 1366u);
    }
    /* bad header must be rejected */
    blob[0] = 0xFF;
    ZD_CHECK_EQ(zd_display_edid_parse(blob, sizeof(blob), &e), -ZD_EINVAL);
    ZD_CHECK_EQ(zd_display_edid_parse(blob, 16, &e), -ZD_EINVAL);
}

static void test_connector_enumeration(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_display_connector_info c;
    uint32_t i, found_pref = 0;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    ZD_CHECK_EQ(zd_display_service_scan_connectors(&service), 1);  /* built-in only */
    ZD_CHECK_EQ(zd_display_service_connector_count(&service), 1);
    ZD_CHECK_OK(zd_display_service_connector_info(&service, 0, &c));
    ZD_CHECK_EQ(c.connected, 1u);
    ZD_CHECK(c.mode_count > 0u);
    for (i = 0; i < c.mode_count; ++i) {
        ZD_CHECK(c.modes[i].width <= 1366u);
        ZD_CHECK(c.modes[i].height <= 768u);
        ZD_CHECK(c.modes[i].hz <= 60u);
        if (c.modes[i].preferred) {
            ZD_CHECK_EQ(c.modes[i].width, 1366u);
            ZD_CHECK_EQ(c.modes[i].height, 768u);
            found_pref = 1u;
        }
    }
    ZD_CHECK(found_pref == 1u);
    /* HDMI stays disconnected without a backend EDID */
    ZD_CHECK_EQ(service.connectors[1].connected, 0u);
}

static int fake_edid_present(void *context, uint8_t connector, uint8_t *buf,
                             uint32_t cap, uint32_t *len) {
    (void)context; (void)connector;
    if (cap < 128u || !buf || !len) return -ZD_EINVAL;
    test_make_edid(buf);
    *len = 128u;
    return 0;
}

static void test_ops_edid_ingestion(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_display_ops ops = make_ops(&fake);
    ops.edid = fake_edid_present;
    fill_valid_info(&fake);
    zd_display_service_init(&service, &ops, 0);
    zd_display_service_probe(&service);
    /* both connectors report the (same) real EDID now */
    ZD_CHECK_EQ(zd_display_service_scan_connectors(&service), 2);
    ZD_CHECK_EQ(service.connectors[0].connected, 1u);
    ZD_CHECK_EQ(service.connectors[1].connected, 1u);
    /* HDMI is clipped to its 1080p cap (blob is 1366x768, so unchanged) */
    ZD_CHECK_EQ(service.connectors[1].max_w, 1920u);
    ZD_CHECK_EQ(service.connectors[0].max_w, 1366u);
}

static void test_plane_compositor(void) {
    struct zd_display_plane planes[4];
    uint32_t out[4 * 4];
    uint32_t src[4 * 4];
    uint32_t i;
    for (i = 0; i < 16; ++i) src[i] = 0x00FFFFFFu;   /* white */
    memset(planes, 0, sizeof(planes));
    planes[0].type = ZD_PLANE_PRIMARY;
    planes[0].enabled = 1;
    planes[0].dst_x = 0; planes[0].dst_y = 0; planes[0].dst_w = 4; planes[0].dst_h = 4;
    planes[0].src_w = 4; planes[0].src_h = 4; planes[0].stride_bytes = 16;
    planes[0].pixels = src; planes[0].alpha = 255; planes[0].transform = ZD_TRANSFORM_NONE;
    ZD_CHECK_OK(zd_display_compose(planes, 1, 4, 4, 0, 0, out));
    for (i = 0; i < 16; ++i) ZD_CHECK_EQ(out[i], 0xFFFFFFFFu);

    /* rotation 180: single white pixel at (0,0) -> appears at (3,3) */
    for (i = 0; i < 16; ++i) src[i] = 0x00000000u;
    src[0] = 0x00FFFFFFu;
    planes[0].transform = ZD_TRANSFORM_ROT_180;
    ZD_CHECK_OK(zd_display_compose(planes, 1, 4, 4, 0, 0, out));
    ZD_CHECK_EQ(out[0], 0xFF000000u);
    ZD_CHECK_EQ(out[3 * 4 + 3], 0xFFFFFFFFu);

    /* scale 2x: a 2x2 source mapped into a 4x4 plane */
    {
        uint32_t small[4] = {0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0x00FFFFFFu};
        planes[0].transform = ZD_TRANSFORM_NONE;
        planes[0].scale = 2; planes[0].src_w = 2; planes[0].src_h = 2;
        planes[0].dst_w = 4; planes[0].dst_h = 4; planes[0].stride_bytes = 8;
        planes[0].pixels = small;
        ZD_CHECK_OK(zd_display_compose(planes, 1, 4, 4, 0, 0, out));
        ZD_CHECK_EQ(out[0], 0xFFFF0000u);            /* src (0,0) */
        ZD_CHECK_EQ(out[2 * 4 + 2], 0xFFFFFFFFu);     /* src (1,1) */
    }

    /* Full-screen opaque primary seeds output directly; overlay still blends
     * over it in z-order and leaves unaffected primary pixels intact. */
    {
        uint32_t background[16], overlay_src[4];
        for (i = 0; i < 16; ++i) background[i] = 0xFF204060u;
        for (i = 0; i < 4; ++i) overlay_src[i] = 0xFFFF0000u;
        memset(planes, 0, sizeof(planes));
        planes[0].type = ZD_PLANE_PRIMARY; planes[0].enabled = 1;
        planes[0].dst_w = 4; planes[0].dst_h = 4;
        planes[0].src_w = 4; planes[0].src_h = 4;
        planes[0].stride_bytes = 16; planes[0].pixels = background;
        planes[0].alpha = 255; planes[0].scale = 1;
        planes[1].type = ZD_PLANE_OVERLAY; planes[1].enabled = 1;
        planes[1].dst_x = 1; planes[1].dst_y = 1;
        planes[1].dst_w = 2; planes[1].dst_h = 2;
        planes[1].src_w = 2; planes[1].src_h = 2;
        planes[1].stride_bytes = 8; planes[1].pixels = overlay_src;
        planes[1].alpha = 128; planes[1].scale = 1;
        ZD_CHECK_OK(zd_display_compose(planes, 2, 4, 4, 0, 0, out));
        ZD_CHECK_EQ(out[0], 0xFF204060u);
        ZD_CHECK_EQ(out[1 * 4 + 1], 0xFF8F1F2Fu);
        ZD_CHECK_EQ(out[3 * 4 + 3], 0xFF204060u);
    }
}

static void test_plane_present_path(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_display_plane plane;
    uint32_t src[4 * 4];
    static uint32_t frame[1024 * 768];   /* caller-owned scanout buffer */
    uint32_t i;
    for (i = 0; i < 16; ++i) src[i] = 0x0000FF00u;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    memset(&plane, 0, sizeof(plane));
    plane.type = ZD_PLANE_PRIMARY; plane.enabled = 1;
    plane.dst_x = 0; plane.dst_y = 0; plane.dst_w = 4; plane.dst_h = 4;
    plane.src_w = 4; plane.src_h = 4; plane.stride_bytes = 16;
    plane.pixels = src; plane.alpha = 255; plane.transform = ZD_TRANSFORM_NONE;
    ZD_CHECK_OK(zd_display_service_plane_set(&service, &plane));
    ZD_CHECK_OK(zd_display_service_present_planes(&service, frame, 1024u * 4u, 0));
    ZD_CHECK_EQ(fake.present_calls, 1u);
    ZD_CHECK_EQ(fake.last_x, 0u);
    ZD_CHECK_EQ(fake.last_y, 0u);
    ZD_CHECK_EQ(fake.last_w, 1024u);   /* full scanout submitted */
    ZD_CHECK_EQ(fake.last_h, 768u);
    ZD_CHECK_EQ(service.stats.frames_composited, 1u);
}

static void test_alpha_blend_div255_exhaustive(void) {
    static uint32_t base[256u * 256u];
    static uint32_t over[256u * 256u];
    static uint32_t out[256u * 256u];
    struct zd_display_plane planes[2];
    const uint32_t n = 256u * 256u;
    uint32_t i, alpha;
    for (i = 0; i < n; ++i) {
        uint32_t dst = i >> 8;
        uint32_t src = i & 255u;
        base[i] = 0xFF000000u | (dst << 16) | (dst << 8) | dst;
        over[i] = 0xFF000000u | (src << 16) | (src << 8) | src;
    }
    memset(planes, 0, sizeof(planes));
    planes[0].type = ZD_PLANE_PRIMARY; planes[0].enabled = 1;
    planes[0].dst_w = (int32_t)n; planes[0].dst_h = 1;
    planes[0].src_w = n; planes[0].src_h = 1;
    planes[0].stride_bytes = n * 4u; planes[0].pixels = base;
    planes[0].alpha = 255; planes[0].scale = 1;
    planes[1].type = ZD_PLANE_OVERLAY; planes[1].enabled = 1;
    planes[1].dst_w = (int32_t)n; planes[1].dst_h = 1;
    planes[1].src_w = n; planes[1].src_h = 1;
    planes[1].stride_bytes = n * 4u; planes[1].pixels = over;
    planes[1].scale = 1;
    /* Exhaust every 8-bit source/destination pair at every global alpha. */
    for (alpha = 0; alpha < 256u; ++alpha) {
        uint32_t bad = 0;
        planes[1].alpha = (uint8_t)alpha;
        ZD_CHECK_OK(zd_display_compose(planes, 2, n, 1, 0, 0, out));
        for (i = 0; i < n; ++i) {
            uint32_t dst = i >> 8, src = i & 255u;
            uint32_t expected = (src * alpha + dst * (255u - alpha)) / 255u;
            if ((out[i] & 255u) != expected ||
                ((out[i] >> 8) & 255u) != expected ||
                ((out[i] >> 16) & 255u) != expected ||
                (out[i] >> 24) != 255u)
                ++bad;
        }
        ZD_CHECK_EQ(bad, 0u);
    }
}

static int fake_gamma_hardware(void *context, const uint16_t *lut,
                               uint32_t entries) {
    (void)context; (void)lut;
    return entries == ZD_DISPLAY_GAMMA_ENTRIES ? 1 : 0;
}

static void test_hardware_gamma_bypasses_software_lut(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zd_display_ops ops;
    struct zd_display_plane plane;
    static uint32_t frame[1024u * 768u];
    uint32_t source[4] = {0xFF123456u,0xFF123456u,0xFF123456u,0xFF123456u};
    uint16_t lut[ZD_DISPLAY_GAMMA_ENTRIES];
    uint32_t i;
    fill_valid_info(&fake);
    ops=make_ops(&fake); ops.set_gamma=fake_gamma_hardware;
    zd_display_service_init(&service,&ops,0);
    zd_display_service_probe(&service);
    for (i=0; i<ZD_DISPLAY_GAMMA_ENTRIES; ++i) lut[i]=0;
    ZD_CHECK_OK(zd_display_service_set_gamma(&service,lut,
                                             ZD_DISPLAY_GAMMA_ENTRIES));
    ZD_CHECK_EQ(service.gamma_hardware,1u);
    memset(&plane,0,sizeof(plane));
    plane.type=ZD_PLANE_PRIMARY; plane.enabled=1;
    plane.dst_w=2; plane.dst_h=2; plane.src_w=2; plane.src_h=2;
    plane.stride_bytes=8; plane.pixels=source;
    plane.alpha=255; plane.scale=1;
    ZD_CHECK_OK(zd_display_service_plane_set(&service,&plane));
    ZD_CHECK_OK(zd_display_service_present_planes(&service,frame,1024u*4u,0));
    /* Hardware callback owns gamma; software output remains the unmodified XRGB
     * frame so the same LUT is not applied twice. */
    ZD_CHECK_EQ(frame[0],source[0]);
}

static void test_gamma_application(void) {
    struct zd_display_plane plane;
    uint32_t out[4 * 4];
    uint32_t src[4 * 4];
    uint16_t lut[256];
    uint32_t i;
    for (i = 0; i < 16; ++i) src[i] = 0x00FFFFFFu;   /* white */
    for (i = 0; i < 256; ++i) lut[i] = (uint16_t)(i / 2u);  /* darken to ~half */
    memset(&plane, 0, sizeof(plane));
    plane.type = ZD_PLANE_PRIMARY; plane.enabled = 1;
    plane.dst_x = 0; plane.dst_y = 0; plane.dst_w = 4; plane.dst_h = 4;
    plane.src_w = 4; plane.src_h = 4; plane.stride_bytes = 16;
    plane.pixels = src; plane.alpha = 255; plane.transform = ZD_TRANSFORM_NONE;
    ZD_CHECK_OK(zd_display_compose(&plane, 1, 4, 4, lut, 256, out));
    /* white (255) -> gamma[255] = 127 */
    ZD_CHECK_EQ(out[0], 0xFF7F7F7Fu);
}

static void test_dpms_states(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    ZD_CHECK_EQ(zd_display_service_scan_connectors(&service), 1);
    ZD_CHECK_OK(zd_display_service_set_dpms(&service, ZD_DISPLAY_CONN_BUILTIN, ZD_DPMS_STANDBY));
    ZD_CHECK_EQ(service.connectors[0].dpms, ZD_DPMS_STANDBY);
    ZD_CHECK_OK(zd_display_service_set_dpms(&service, ZD_DISPLAY_CONN_BUILTIN, ZD_DPMS_OFF));
    ZD_CHECK_EQ(service.connectors[0].dpms, ZD_DPMS_OFF);
    /* HDMI is disconnected: powering it is rejected */
    ZD_CHECK_EQ(zd_display_service_set_dpms(&service, ZD_DISPLAY_CONN_HDMI, ZD_DPMS_OFF),
                -ZD_EINVAL);
    ZD_CHECK_EQ(zd_display_service_set_dpms(&service, ZD_DISPLAY_CONN_BUILTIN, 9), -ZD_EINVAL);
}

static void test_vsync_flip_count(void) {
    struct zd_display_service service;
    struct fake_display fake;
    struct zeroos_display_hw_state hw_state;
    uint8_t frame[4 * 4 * 4];
    uint32_t i;
    for (i = 0; i < sizeof(frame); ++i) frame[i] = 0x10;
    fill_valid_info(&fake);
    fake.vblank_count_value=123;
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    for (i = 0; i < 5; ++i) {
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        zd_display_service_present(&service, frame, 16, (uint64_t)i);
    }
    ZD_CHECK(service.flip_count >= 1u);
    ZD_CHECK_EQ(zd_display_service_flip_count(&service), service.flip_count);
    ZD_CHECK_EQ(service.stats.flips, service.flip_count);
    ZD_CHECK_EQ(zd_display_service_vblank_count(&service), 123u);
    fake.vblank_wait_result=124;
    ZD_CHECK_EQ(zd_display_service_wait_vblank(&service,123,20),124);
    ZD_CHECK_EQ(fake.vblank_wait_calls,1u);
    ZD_CHECK_EQ(fake.vblank_wait_after,123u);
    ZD_CHECK_EQ(fake.vblank_wait_timeout,20u);
    fake.vblank_wait_result=-110;
    ZD_CHECK_EQ(zd_display_service_wait_vblank(&service,124,4),-110);
    service.ops.wait_vblank=0;
    ZD_CHECK_EQ(zd_display_service_wait_vblank(&service,124,0),-ZD_ENODEV);
    fake.hw_state.version=ZEROOS_DISPLAY_HW_STATE_VERSION;
    fake.hw_state.size=sizeof(fake.hw_state);
    fake.hw_state.flags=ZEROOS_DISPLAY_HW_FLAG_MATCHED|
                        ZEROOS_DISPLAY_HW_FLAG_TARGET_VARIANT|
                        ZEROOS_DISPLAY_HW_FLAG_GGTT_MAPPED|
                        ZEROOS_DISPLAY_HW_FLAG_SURFACE_A_VALID;
    fake.hw_state.ggtt_bytes=512U*1024U;
    fake.hw_state.plane_a_gtt_pages=1025U;
    fake.hw_state.plane_a_gtt_valid_pages=1025U;
    fake.hw_state.plane_a_surface_phys=0x12345000ULL;
    fake.hw_state.pipe_a_width=1024;
    fake.hw_state.pipe_a_height=768;
    ZD_CHECK_EQ(zd_display_service_hardware_state(&service,&hw_state),0);
    ZD_CHECK_EQ(fake.hw_state_calls,1u);
    ZD_CHECK_EQ(hw_state.pipe_a_width,1024u);
    ZD_CHECK_EQ(hw_state.pipe_a_height,768u);
    ZD_CHECK_EQ(hw_state.flags,fake.hw_state.flags);
    ZD_CHECK_EQ(hw_state.ggtt_bytes,512U*1024U);
    ZD_CHECK_EQ(hw_state.plane_a_gtt_pages,1025U);
    ZD_CHECK_EQ(hw_state.plane_a_gtt_valid_pages,1025U);
    ZD_CHECK_EQ(hw_state.plane_a_surface_phys,0x12345000ULL);
    fake.hw_state_result=-19;
    ZD_CHECK_EQ(zd_display_service_hardware_state(&service,&hw_state),-19);
    ZD_CHECK_EQ(zd_display_service_hardware_state(&service,0),-ZD_EINVAL);
    service.ops.hardware_state=0;
    ZD_CHECK_EQ(zd_display_service_hardware_state(&service,&hw_state),-ZD_ENODEV);
}

static void test_hotplug_detection(void) {
    struct zd_display_service s1, s2;
    struct fake_display f1, f2;
    struct zd_display_ops ops2 = make_ops(&f2);
    ops2.edid = fake_edid_present;
    fill_valid_info(&f1); fill_valid_info(&f2);
    zd_display_service_init(&s1, make_ops_p(&f1), 0);
    zd_display_service_init(&s2, &ops2, 0);
    zd_display_service_probe(&s1); zd_display_service_probe(&s2);
    ZD_CHECK_EQ(zd_display_service_scan_connectors(&s1), 1);  /* no HDMI */
    ZD_CHECK_EQ(zd_display_service_scan_connectors(&s2), 2);  /* HDMI present */
    ZD_CHECK_EQ(zd_display_service_hotplug_scan(&s1), 0);     /* stable */
    /* s2 loses HDMI -> 1 change detected */
    ops2.edid = 0;
    zd_display_service_init(&s2, &ops2, 0);
    zd_display_service_probe(&s2);
    zd_display_service_scan_connectors(&s2);  /* baseline with HDMI */
    ops2.edid = fake_edid_present;
    zd_display_service_init(&s2, &ops2, 0);
    zd_display_service_probe(&s2);
    /* now rescan with no edid -> HDMI drops */
    ops2.edid = 0;
    ZD_CHECK(zd_display_service_hotplug_scan(&s2) >= 1);
}

static void test_compositor_fast_path(void) {
    struct zd_display_plane plane;
    uint32_t out[4 * 4];
    uint32_t src[4 * 4];
    uint32_t i;
    for (i = 0; i < 16; ++i) src[i] = (i * 0x01010101u) | 0xFF000000u;
    memset(&plane, 0, sizeof(plane));
    plane.type = ZD_PLANE_PRIMARY; plane.enabled = 1;
    plane.dst_x = 0; plane.dst_y = 0; plane.dst_w = 4; plane.dst_h = 4;
    plane.src_w = 4; plane.src_h = 4; plane.stride_bytes = 16;
    plane.pixels = src; plane.alpha = 255; plane.transform = ZD_TRANSFORM_NONE;
    plane.scale = 1;
    /* Single opaque full-frame primary: fast path must copy the source verbatim. */
    ZD_CHECK_OK(zd_display_compose(&plane, 1, 4, 4, 0, 0, out));
    for (i = 0; i < 16; ++i) ZD_CHECK_EQ(out[i], src[i]);

    /* Opaque row-copy path: padded source stride + negative x clipping. */
    {
        struct zd_display_plane clipped;
        uint32_t padded[4][6]; /* four pixels plus two padding words per row */
        uint32_t y, x;
        for (y = 0; y < 4; ++y)
            for (x = 0; x < 6; ++x)
                padded[y][x] = 0xFF000000u | (y << 8) | x;
        memset(&clipped, 0, sizeof(clipped));
        clipped.type = ZD_PLANE_PRIMARY; clipped.enabled = 1;
        clipped.dst_x = -1; clipped.dst_y = 1;
        clipped.dst_w = 4; clipped.dst_h = 3;
        clipped.src_w = 4; clipped.src_h = 3;
        clipped.stride_bytes = sizeof(padded[0]);
        clipped.pixels = padded; clipped.alpha = 255;
        clipped.transform = ZD_TRANSFORM_NONE; clipped.scale = 1;
        ZD_CHECK_OK(zd_display_compose(&clipped, 1, 4, 4, 0, 0, out));
        for (x = 0; x < 4; ++x) ZD_CHECK_EQ(out[x], 0xFF000000u);
        for (y = 0; y < 3; ++y) {
            for (x = 0; x < 3; ++x)
                ZD_CHECK_EQ(out[(y + 1) * 4 + x], padded[y][x + 1]);
            ZD_CHECK_EQ(out[(y + 1) * 4 + 3], 0xFF000000u);
        }
        /* Full-frame padded stride still qualifies for the direct row-copy. */
        clipped.dst_x = 0; clipped.dst_y = 0;
        clipped.dst_w = 4; clipped.dst_h = 4;
        clipped.src_h = 4;
        ZD_CHECK_OK(zd_display_compose(&clipped, 1, 4, 4, 0, 0, out));
        for (y = 0; y < 4; ++y)
            for (x = 0; x < 4; ++x)
                ZD_CHECK_EQ(out[y * 4 + x], padded[y][x] | 0xFF000000u);
    }
}

static void test_performance_profile_max(void) {
    struct zd_display_service service;
    struct fake_display fake;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    ZD_CHECK_EQ(service.low_latency, 0u);
    ZD_CHECK_OK(zd_display_service_set_performance_profile(&service,
                                                          ZD_DISPLAY_PERF_MAX));
    ZD_CHECK_EQ(service.low_latency, 1u);
    ZD_CHECK_EQ(service.power_mode, 1u);          /* full power, no eco */
    ZD_CHECK_EQ(service.clock_tier, 0u);          /* no false CPU clock claim */
    ZD_CHECK_EQ(service.render_ahead_max, 1u);     /* bound queued latency */
    ZD_CHECK((service.opt_flags & ZD_DISPLAY_OPT_LOW_LATENCY) != 0);
    /* G560-LOCKED still holds: 60Hz cap, no 4K. */
    ZD_CHECK(service.target_hz <= ZD_DISPLAY_MAX_HZ);
    ZD_CHECK_EQ(zd_display_service_set_performance_profile(&service, 9),
                -ZD_EINVAL);
    /* BALANCED clears the low-latency path. */
    ZD_CHECK_OK(zd_display_service_set_performance_profile(&service,
                                                          ZD_DISPLAY_PERF_BALANCED));
    ZD_CHECK_EQ(service.low_latency, 0u);
    ZD_CHECK_EQ(service.render_ahead_max, 1u);
    ZD_CHECK((service.opt_flags & ZD_DISPLAY_OPT_RENDER_AHEAD) == 0);
}

static void test_low_latency_present(void) {
    struct zd_display_service service;
    struct fake_display fake;
    uint8_t frame[4 * 4 * 4];
    uint32_t i;
    fill_valid_info(&fake);
    zd_display_service_init(&service, make_ops_p(&fake), 0);
    zd_display_service_probe(&service);
    zd_display_service_set_low_latency(&service, 1);
    /* 60000 ticks/s, 60Hz target => 1000 ticks/vsync; three submits in one
     * slot coalesce to one newest-frame mailbox submit, avoiding redundant
     * framebuffer work while staying paced to the actual refresh ceiling. */
    zd_display_service_set_tick_rate(&service, 60000);
    for (i = 0; i < 3; ++i) {
        zd_display_service_mark_dirty(&service, (struct zd_rect){0, 0, 4, 4});
        zd_display_service_present(&service, frame, 16, (uint64_t)i);
    }
    ZD_CHECK_EQ(fake.present_calls, 1u);
    ZD_CHECK_EQ(service.stats.frames_mailbox_presented, 1u);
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
    test_edid_parse();
    test_connector_enumeration();
    test_ops_edid_ingestion();
    test_plane_compositor();
    test_plane_present_path();
    test_alpha_blend_div255_exhaustive();
    test_gamma_application();
    test_hardware_gamma_bypasses_software_lut();
    test_dpms_states();
    test_vsync_flip_count();
    test_hotplug_detection();
    test_compositor_fast_path();
    test_performance_profile_max();
    test_low_latency_present();
    zd_test_current = "main";
}
