#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zwin_edge_core.h"

static void test_zsched(void)
{
    struct zsched_ctx sc;
    uint32_t i;

    zsched_init(&sc, 4U);
    assert(zsched_pick_next(&sc) == -1);

    assert(zsched_enqueue(&sc, 10U, ZSCHED_QOS_BG_IDLE) == 0);
    assert(zsched_enqueue(&sc, 5U, ZSCHED_QOS_NORMAL) == 0);
    assert(zsched_enqueue(&sc, 3U, ZSCHED_QOS_INTERACTIVE_UI) == 0);
    assert(zsched_enqueue(&sc, 1U, ZSCHED_QOS_RT_AUDIO_INPUT) == 0);

    /* Strict QoS ordering: RT > UI > NORMAL > BG. */
    assert(zsched_pick_next(&sc) == 1);
    assert(zsched_dequeue(&sc, 1U) == 0);
    assert(zsched_pick_next(&sc) == 3);
    assert(zsched_dequeue(&sc, 3U) == 0);
    assert(zsched_pick_next(&sc) == 5);
    assert(zsched_dequeue(&sc, 5U) == 0);

    /* Interactive deadline shield blocks background idle task. */
    zsched_set_ui_deadline(&sc, 1U);
    assert(zsched_pick_next(&sc) == -1);
    assert(sc.bg_deferred == 1U);

    /* Aging promotes starved thread 10 out of BG_IDLE so it never starves. */
    for (i = 0U; i < 4U; ++i) {
        zsched_tick_age(&sc);
    }
    assert(zsched_pick_next(&sc) == 10);
    assert(zsched_enqueue(&sc, 64U, ZSCHED_QOS_NORMAL) == -1);
}

static void test_ziops(void)
{
    struct ziops_queue q;
    struct ziops_req r;

    ziops_init(&q, 1000ULL);
    /* Adjacent reads merge into one contiguous burst. */
    assert(ziops_submit(&q, 5000ULL, 8U, 0U, 1U) == 0);
    assert(ziops_submit(&q, 5008ULL, 16U, 0U, 2U) == 1);
    assert(ziops_submit(&q, 4992ULL, 8U, 0U, 3U) == 1);
    assert(q.merges == 2U);
    assert(q.count == 1U);

    /* Ping-pong LBAs get reordered into smooth C-LOOK sweep. */
    assert(ziops_submit(&q, 9000ULL, 8U, 0U, 4U) == 0);
    assert(ziops_submit(&q, 200ULL, 8U, 0U, 5U) == 0);
    assert(ziops_submit(&q, 1200ULL, 8U, 0U, 6U) == 0);
    assert(ziops_submit(&q, 7000ULL, 8U, 0U, 7U) == 0);

    /* Sweep up from head=1000: 1200 -> 4992(32) -> 7000 -> 9000 -> wrap 200. */
    assert(ziops_pop_next(&q, &r) == 0 && r.lba == 1200ULL);
    assert(ziops_pop_next(&q, &r) == 0 && r.lba == 4992ULL && r.sectors == 32U);
    assert(ziops_pop_next(&q, &r) == 0 && r.lba == 7000ULL);
    assert(ziops_pop_next(&q, &r) == 0 && r.lba == 9000ULL);
    assert(ziops_pop_next(&q, &r) == 0 && r.lba == 200ULL);
    assert(ziops_pop_next(&q, &r) == -1);
    assert(q.sched_seek_sectors < q.raw_seek_sectors);
    assert(ziops_seek_saved_pct(&q) >= 29U);
    printf("  ziops: fifo=%llu sched=%llu saved=%u%% merges=%u\n",
           (unsigned long long)q.raw_seek_sectors,
           (unsigned long long)q.sched_seek_sectors,
           ziops_seek_saved_pct(&q), q.merges);
}

static void test_zcomp(void)
{
    enum { W = 64, H = 64 };
    static uint32_t src[W * H];
    static uint32_t dst[W * H];
    static uint32_t zsrc[16 * 16];
    static uint16_t zdepth[16 * 16];
    struct zcomp_state cs;
    struct z3d_fb zfb;
    uint32_t i;
    int dirty, written;

    for (i = 0U; i < W * H; ++i) {
        src[i] = 0x00102030U + i;
        dst[i] = 0U;
    }
    zcomp_init(&cs);

    /* First frame primes all 64 tiles. */
    dirty = zcomp_present_dirty(&cs, dst, W, src, W, W, H);
    assert(dirty == 64);
    assert(memcmp(dst, src, sizeof(src)) == 0);

    /* Static idle frame: 0 tiles dirty, 0 bytes written! */
    dirty = zcomp_present_dirty(&cs, dst, W, src, W, W, H);
    assert(dirty == 0);
    assert(cs.tiles_skipped_last == 64U);
    assert(cs.bytes_saved_total == (uint64_t)W * H * 4ULL);

    /* Single pixel change dirties ONLY 1 tile (1/64 of screen!). */
    src[0] = 0x00FF00AAU;
    dirty = zcomp_present_dirty(&cs, dst, W, src, W, W, H);
    assert(dirty == 1);
    assert(dst[0] == 0x00FF00AAU);

    /* Zero-copy z3d_fb bridge with clip & colorkey. */
    for (i = 0U; i < 16U * 16U; ++i) {
        zsrc[i] = (i % 2U == 0U) ? 0x00000000U : 0x0033FF99U;
        zdepth[i] = 65535U;
    }
    zfb.color = zsrc;
    zfb.zbuf = zdepth;
    zfb.width = 16U;
    zfb.height = 16U;
    zfb.stride_px = 16U;
    written = zcomp_present_z3d_rect(dst, W, W, H, &zfb, -4, 4, 1U, 0x00000000U);
    assert(written == (12 * 16) / 2);
}

static void test_zslab(void)
{
    uint8_t backing[64 * 16];
    struct zslab_pool pool;
    void *p0, *p1, *p2;

    assert(zslab_init(&pool, backing, 64U, 16U) == 0);
    p0 = zslab_alloc(&pool);
    p1 = zslab_alloc(&pool);
    assert(p0 != NULL && p1 != NULL && p0 != p1);
    assert(pool.live_count == 2U);

    /* Valid free + reject double-free + reject misaligned + reject out-of-range. */
    assert(zslab_free(&pool, p0) == 0);
    assert(zslab_free(&pool, p0) == -1);
    assert(zslab_free(&pool, (uint8_t *)p1 + 4) == -1);
    assert(zslab_free(&pool, backing + sizeof(backing)) == -1);
    assert(pool.bad_free_rejected == 3U);

    /* Reuses freed slot 0 immediately (O(1) bitmap). */
    p2 = zslab_alloc(&pool);
    assert(p2 == p0);
    assert(zslab_free(&pool, p1) == 0);
    assert(zslab_free(&pool, p2) == 0);
    assert(pool.live_count == 0U);
}

static void test_zinstant(void)
{
    struct zinstant_ctx ctx;
    struct zinstant_trim_result res;

    zinstant_init(&ctx, 2048U);
    assert(zinstant_bg_allowed(&ctx, 1200U, 0U) == 1);

    /* Gaming / active 3D blocks non-essential bg jobs, allows essential. */
    zinstant_set_mode(&ctx, ZINSTANT_MODE_GAMING, 1U);
    assert(zinstant_bg_allowed(&ctx, 1200U, 0U) == 0);
    assert(zinstant_bg_allowed(&ctx, 1200U, 1U) == 1);
    assert(ctx.bg_tasks_blocked == 1U);

    /* Low RAM also blocks non-essential background work even in balanced mode. */
    zinstant_set_mode(&ctx, ZINSTANT_MODE_BALANCED, 0U);
    assert(zinstant_bg_allowed(&ctx, 256U, 0U) == 0);

    /* 3-tier trim cascade: bg -> compress cold -> drop cache. */
    zinstant_trim_cascade(&ctx, 500000U, 200000U, 100000U, 240000U, 120000U, &res);
    assert(res.kb_bg_trimmed == 100000U);
    assert(res.kb_compressed == 120000U);
    assert(res.kb_cache_dropped == 80000U);
    assert(res.total_reclaimed_kb == 300000U);
    assert(res.reached_target == 1U);

    /* Honest reference baseline headroom calculation. */
    assert(zinstant_ram_saved_vs_mb(185U, ZWIN_REF_WIN11_IDLE_MB) == 1465U);
    assert(zinstant_ram_saved_vs_mb(185U, ZWIN_REF_WIN10_IDLE_MB) == 965U);
    assert(zinstant_ram_saved_vs_mb(185U, ZWIN_REF_WIN7_IDLE_MB) == 295U);
}

int main(void)
{
    test_zsched();
    test_ziops();
    test_zcomp();
    test_zslab();
    test_zinstant();
    printf("zwin-edge-core-test: PASS (zsched+ziops+zcomp+zslab+zinstant)\n");
    return 0;
}
