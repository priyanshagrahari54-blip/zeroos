/*
 * ZeroOS vs Windows 7 / 10 — Live Host (-O2) Full-Stack Benchmark & Parity Runner
 *
 * Measures REAL compiled ZeroOS kernel cores (zero FP/SIMD, freestanding logic)
 * across every major subsystem from low-level scheduler to 3D rendering and
 * drivers. Clearly labels host-measured values vs reference estimates vs
 * hardware/license items that await G560 bare-metal bring-up (NO spoofing).
 *
 * Build & run:
 *   gcc -O2 -std=c11 -Wall -Wextra -Ikernel tools/zwin_parity_bench.c \
 *     kernel/zwin_edge_core.c kernel/z3d_core.c kernel/i915_ironlake_core.c \
 *     kernel/bcm4313_g560_core.c kernel/net_g560_core.c kernel/hda_core.c \
 *     kernel/ehci_core.c kernel/touchpad_g560_core.c \
 *     kernel/st9500325as_core.c kernel/ec_g560_core.c kernel/zbt_core.c \
 *     kernel/zmem_fast_core.c kernel/zperf_suite_core.c kernel/audio_core.c \
 *     kernel/zdrv_d2_core.c kernel/zdrv_d3_core.c kernel/zdrv_d5_core.c \
 *     kernel/zamf_lz4.c kernel/zwin_parity_core.c \
 *     kernel/zd5_open_stack_core.c kernel/crypto.c \
 *     kernel/zdrv_unified_selftest.c kernel/znextgen_core.c \
 *     kernel/zopen_d5_scratch.c kernel/zdrv_turbo_core.c \
 *     kernel/zdrv_mature_core.c \
 *     -o build/zwin-parity-bench && build/zwin-parity-bench
 */

#define _POSIX_C_SOURCE 199309L
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "zwin_edge_core.h"
#include "z3d_core.h"
#include "i915_ironlake_core.h"
#include "bcm4313_g560_core.h"
#include "net_g560_core.h"
#include "hda_core.h"
#include "ehci_core.h"
#include "touchpad_g560_core.h"
#include "st9500325as_core.h"
#include "ec_g560_core.h"
#include "zbt_core.h"
#include "zmem_fast_core.h"
#include "zperf_suite_core.h"
#include "audio_core.h"
#include "zdrv_d2_core.h"
#include "zdrv_d3_core.h"
#include "zdrv_d5_core.h"
#include "zamf_lz4.h"
#include "znextgen_core.h"
#include "zopen_d5_scratch.h"
#include "zdrv_turbo_core.h"
#include "zdrv_mature_core.h"
#include "zdrv_unified_selftest.h"

static double now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static uint32_t g_fb_src[1366 * 768];
static uint32_t g_fb_dst[1366 * 768];
static uint32_t g_z3d_col[640 * 360];
static uint16_t g_z3d_z[640 * 360];
static uint32_t g_tex_px[32 * 32];

int main(void)
{
    volatile uint64_t sink = 0;
    const int N = 2000000;
    double t0;

    printf("=== ZeroOS 63-Core Full-Stack Host Benchmark (-O2, NOT P6100 silicon) ===\n");

    /* 1. Scheduler (zsched) */
    struct zsched_ctx sc;
    zsched_init(&sc, 16U);
    zsched_enqueue(&sc, 2U, ZSCHED_QOS_RT_AUDIO_INPUT);
    zsched_enqueue(&sc, 9U, ZSCHED_QOS_INTERACTIVE_UI);
    zsched_enqueue(&sc, 40U, ZSCHED_QOS_BG_IDLE);
    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)zsched_pick_next(&sc);
    printf("[LOW ] zsched O(1) QoS pick         : %6.2f ns/op\n", (now_ns() - t0) / N);

    /* 2. Memory slab (zslab) */
    static uint8_t slab_mem[128 * 64];
    struct zslab_pool pool;
    zslab_init(&pool, slab_mem, 128, 64);
    t0 = now_ns();
    for (int i = 0; i < N; ++i) {
        void *p = zslab_alloc(&pool);
        sink += (uint64_t)zslab_free(&pool, p);
    }
    printf("[LOW ] zslab O(1) alloc+free        : %6.2f ns/pair\n", (now_ns() - t0) / N);

    /* 3. Storage ST9500325AS C-LOOK + Adaptive Read-Ahead */
    struct ziops_queue q;
    struct ziops_req r;
    const uint64_t lbas[28] = {
        920000, 12000, 740000, 5000, 5008, 5016, 880000, 210000,
        45000, 990000, 310000, 310008, 18000, 620000, 410000, 77000,
        850000, 150000, 530000, 2000, 960000, 280000, 690000, 90000,
        470000, 35000, 810000, 240000
    };
    ziops_init(&q, 100000);
    for (int i = 0; i < 28; ++i) ziops_submit(&q, lbas[i], 8U, 0U, (uint32_t)i);
    while (ziops_pop_next(&q, &r) == 0) sink += (uint64_t)r.tag;
    printf("[DRV ] ST9500325AS C-LOOK elevator  : %u%% seek saved (%u merges)\n",
           ziops_seek_saved_pct(&q), q.merges);

    /* 4. 3D Textured + Specular + Zero-Copy z3d_fb -> 1366x768 Scanout Bridge */
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 32; ++x)
            g_tex_px[y * 32 + x] = (((x >> 2) ^ (y >> 2)) & 1U) ? 0x0024B4A5U : 0x001A2B36U;
    struct z3d_tex tex = { g_tex_px, 32U, 32U, 31U, 31U };
    struct z3d_fb zfb = { g_z3d_col, g_z3d_z, 640U, 360U, 640U };
    struct z3d_stats st = {0};
    struct z3d_mat4 proj, tr, ry, rx, rxy, mv, mvp;
    z3d_mat4_perspective(&proj, (int32_t)(1.8 * 65536), (640 * 65536) / 360, 65536 / 2, 65536 * 20);
    z3d_mat4_translate(&tr, 0, 0, 3 * 65536);
    z3d_mat4_rotate_y(&ry, 32);
    z3d_mat4_rotate_x(&rx, 24);
    z3d_mat4_mul(&rx, &ry, &rxy);
    z3d_mat4_mul(&tr, &rxy, &mv);
    z3d_mat4_mul(&proj, &mv, &mvp);
    struct z3d_vec3 light = { -21845, 65536, 43690 };

    t0 = now_ns();
    for (int i = 0; i < 120; ++i) {
        z3d_clear(&zfb, 0x000E1820U);
        z3d_draw_mesh_textured(&zfb, z3d_unit_cube_mesh(), &tex, &mvp, light, 56U, 128U, 1U, 0x0066E5C0U, &st);
        sink += (uint64_t)zcomp_present_z3d_rect(g_fb_dst, 1366, 1366, 768, &zfb, 363, 204, 0U, 0U);
    }
    double z3d_ms = (now_ns() - t0) / 120.0 / 1e6;
    printf("[GFX ] z3d 640x360 tex+spec+blit    : %6.3f ms/frame (%.1f FPS)\n",
           z3d_ms, 1000.0 / z3d_ms);

    /* 5. Dirty-tile compositor (0 bytes written idle) */
    for (uint32_t i = 0; i < 1366U * 768U; ++i) g_fb_src[i] = 0x00112233U + i;
    struct zcomp_state cs;
    zcomp_init(&cs);
    zcomp_present_dirty(&cs, g_fb_dst, 1366, g_fb_src, 1366, 1366, 768);
    uint64_t before = cs.bytes_copied_total;
    t0 = now_ns();
    for (int i = 0; i < 100; ++i)
        sink += (uint64_t)zcomp_present_dirty(&cs, g_fb_dst, 1366, g_fb_src, 1366, 1366, 768);
    printf("[GFX ] zcomp idle 1366x768 check    : %6.3f ms (bytes_written=%llu)\n",
           (now_ns() - t0) / 100.0 / 1e6,
           (unsigned long long)(cs.bytes_copied_total - before));

    /* 6. Driver hot-paths: i915, BCM4313, RTL810xE, HDA, EHCI, Touchpad, BT, EC */
    uint32_t blt8[8];
    t0 = now_ns();
    for (int i = 0; i < N; ++i)
        sink += (uint64_t)ilk_encode_xy_src_copy_blt(0x200000U, 5504U, 0, 0, 0x100000U, 5504U, 0, 0, 64, 64, blt8);
    printf("[DRV ] i915 XY_SRC_COPY_BLT enc     : %6.2f ns/op\n", (now_ns() - t0) / N);

    t0 = now_ns();
    for (int i = 0; i < N; ++i)
        sink += (uint64_t)bcm4313_roam_decision(-70, -60, (uint32_t)i, 5000U);
    printf("[DRV ] BCM4313 roam decision        : %6.2f ns/op\n", (now_ns() - t0) / N);

    struct znet_gro_seg s0 = {1, 2, 443, 50000, 1000, 200, 1460, 0x10, 0};
    struct znet_gro_seg s1 = {1, 2, 443, 50000, 2460, 200, 1460, 0x10, 0};
    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)znet_gro_can_coalesce(&s0, &s1, 65535U);
    printf("[DRV ] RTL810xE SW GRO check        : %6.2f ns/op\n", (now_ns() - t0) / N);

    uint16_t fmt = 0;
    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)hda_encode_format_rate(96000U, 24U, 2U, &fmt);
    printf("[DRV ] HDA 96k/24b format enc       : %6.2f ns/op\n", (now_ns() - t0) / N);

    struct ehci_qtd qtds[4];
    t0 = now_ns();
    for (int i = 0; i < 500000; ++i)
        sink += (uint64_t)ehci_plan_qtd_chain(qtds, 4U, 0x200000ULL, EHCI_QTD_PID_IN, 0x300000ULL, 65536U);
    printf("[DRV ] EHCI 64KB 4-qTD chain build  : %6.2f ns/op\n", (now_ns() - t0) / 500000.0);

    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)touchpad_accel_q8((i & 15) - 7, 100U);
    printf("[DRV ] ETD0600 ballistic accel      : %6.2f ns/op\n", (now_ns() - t0) / N);

    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)zbt_adapt_bitpool(45U, -70, (uint8_t)(i & 15));
    printf("[DRV ] zbt adaptive A2DP bitpool    : %6.2f ns/op\n", (now_ns() - t0) / N);

    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)ec_g560_thermal_throttle_step((uint8_t)(60 + (i & 31)), EC_THROTTLE_NONE);
    printf("[DRV ] EC0 thermal hysteresis (RO)  : %6.2f ns/op (hw_write_allowed=%d)\n",
           (now_ns() - t0) / N, ec_g560_write_allowed());

    /* 6b. Stage D1 / D2 / D3 / D5 Driver Hot-Paths */
    printf("\n=== Stage D1 / D2 / D3 / D5 New Driver Benchmarks (-O2 host) ===\n");

    /* D1: EDID 128B parse */
    uint8_t edid[128] = {0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00};
    edid[18] = 1; edid[19] = 3;
    edid[54] = 0x9C; edid[55] = 0x1D; /* 75.8 MHz pixel clock */
    edid[56] = 0x56; edid[58] = 0x50; /* 1366 */
    edid[59] = 0x00; edid[61] = 0x30; /* 768 */
    uint8_t esum = 0;
    for (int i = 0; i < 127; ++i) esum = (uint8_t)(esum + edid[i]);
    edid[127] = (uint8_t)(0U - esum);
    struct ilk_edid_mode emode;
    t0 = now_ns();
    for (int i = 0; i < 500000; ++i) sink += (uint64_t)ilk_parse_edid_preferred(edid, &emode);
    printf("[D1  ] i915 128B EDID parse         : %6.2f ns/op\n", (now_ns() - t0) / 500000.0);

    /* D1: Multi-stream stereo mixer (2x128 frames) & Q16 44.1->48 kHz resampler */
    int16_t a_s0[256], a_s1[256], a_mix[256], a_res[512];
    for (int i = 0; i < 256; ++i) { a_s0[i] = (int16_t)(i * 64); a_s1[i] = (int16_t)(i * 32); }
    struct zaudio_stream_in astreams[2] = {
        { a_s0, 200U, 0U, 0U },
        { a_s1, 128U, 0U, 0U }
    };
    t0 = now_ns();
    for (int i = 0; i < 200000; ++i) sink += (uint64_t)zaudio_mix_streams(astreams, 2U, a_mix, 128U);
    printf("[D1  ] audio 2-ch mix (128 fr)      : %6.2f ns/op\n", (now_ns() - t0) / 200000.0);
    t0 = now_ns();
    for (int i = 0; i < 200000; ++i)
        sink += (uint64_t)zaudio_resample_stereo_q16(a_s0, 128U, 44100U, a_res, 256U, 48000U);
    printf("[D1  ] audio Q16 44.1->48k (128 fr) : %6.2f ns/op\n", (now_ns() - t0) / 200000.0);

    /* D1: Touchpad inertia scroll step */
    struct touchpad_inertia_state tin;
    touchpad_inertia_init(&tin, 220U);
    t0 = now_ns();
    for (int i = 0; i < N; ++i) {
        if (!tin.active) (void)touchpad_inertia_step(&tin, 1, -16);
        sink += (uint64_t)touchpad_inertia_step(&tin, 0, 0);
    }
    printf("[D1  ] ETD0600 inertia step         : %6.2f ns/op\n", (now_ns() - t0) / N);

    /* D2: RNDIS encode+decode, XInput parse, EIST P-state governor */
    uint8_t rpkt[44 + 64] = {0};
    uint32_t roff = 0, rlen = 0;
    t0 = now_ns();
    for (int i = 0; i < N; ++i) {
        zusb_rndis_encode_hdr(64U, rpkt);
        sink += (uint64_t)zusb_rndis_decode_hdr(rpkt, sizeof(rpkt), &roff, &rlen);
    }
    printf("[D2  ] USB RNDIS hdr enc+dec        : %6.2f ns/op\n", (now_ns() - t0) / N);

    uint8_t xrep[20] = {0x00, 0x14, 0x10, 0x00, 180, 0, 0x00, 0x40, 0x10, 0x00};
    struct zgamepad_state gp;
    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)zgamepad_parse_xinput(xrep, 4000, &gp);
    printf("[D2  ] USB XInput 20B parse+dz      : %6.2f ns/op\n", (now_ns() - t0) / N);

    struct zcpu_pstate_plan ps;
    t0 = now_ns();
    for (int i = 0; i < N; ++i) {
        zcpu_plan_pstate_p6100((uint8_t)(i & 63), 62U, 1, 0, &ps);
        sink += ps.freq_mhz;
    }
    printf("[D2  ] P6100 EIST P-state gov       : %6.2f ns/op\n", (now_ns() - t0) / N);

    /* D3: H.264 720p SPS Exp-Golomb parse + live zram2x LZ4 store/fault-in */
    const uint8_t sps720[] = { 0x67, 0x42, 0xE0, 0x1F, 0xDA, 0x01, 0x40, 0x16, 0xEC, 0x04, 0x40 };
    struct zh264_sps hsps;
    t0 = now_ns();
    for (int i = 0; i < 500000; ++i) sink += (uint64_t)zh264_parse_sps(sps720, sizeof(sps720), &hsps);
    printf("[D3  ] H.264 720p SPS Exp-Golomb    : %6.2f ns/op\n", (now_ns() - t0) / 500000.0);

    static struct zram_pf_slot zslots[4];
    static uint8_t zarena[8192];
    static uint8_t zpg_in[ZAMF_PAGE_SIZE], zpg_out[ZAMF_PAGE_SIZE];
    memset(zpg_in, 0x42, sizeof(zpg_in));
    struct zram_pf_pool zpool;
    zram_pf_init(&zpool, zslots, 4U, zarena, sizeof(zarena));
    t0 = now_ns();
    for (int i = 0; i < 20000; ++i) {
        zpool.arena_used = 0U;
        zram_pf_store_page(&zpool, 0x1000ULL, zpg_in);
        sink += (uint64_t)zram_pf_fault_in(&zpool, 0x1000ULL, zpg_out);
    }
    printf("[D3  ] zram2x 4KB LZ4 store+fault   : %6.2f us/page\n", (now_ns() - t0) / 20000.0 / 1e3);

    /* D5: Anti-spoof gate lookup */
    zd5_init();
    const char *fb = NULL;
    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += (uint64_t)(zd5_request_cap((enum zd5_cap_id)(i % ZD5_CAP_COUNT), &fb) < 0);
    printf("[D5  ] anti-spoof gate check        : %6.2f ns/op\n", (now_ns() - t0) / N);

    /* 6c. Next-Gen (60th), Open D5 (61st), Turbo (62nd), Mature (63rd) + 10/10 Gate */
    printf("\n=== Cores 60-63: Next-Gen / Open D5 / Turbo / Mature Benchmarks (-O2 host) ===\n");

    struct zring_sqe sq[16], sqo;
    struct zring_cqe cq[16], cqo;
    struct zring_ctx rctx;
    zring_init(&rctx, sq, cq, 16U);
    memset(&sqo, 0, sizeof(sqo)); sqo.op = ZRING_OP_READ; sqo.user_data = 1ULL;
    t0 = now_ns();
    for (int i = 0; i < 1000000; ++i) {
        zring_submit(&rctx, &sqo);
        zring_pop_sqe(&rctx, &sqo);
        zring_push_cqe(&rctx, 1ULL, 4096);
        sink += (uint64_t)zring_poll_cqe(&rctx, &cqo);
    }
    printf("[C60 ] io_uring SQ+CQ round-trip    : %6.2f ns/op\n", (now_ns() - t0) / 1000000.0);

    static uint8_t blk4k[4096];
    memset(blk4k, 0x5A, sizeof(blk4k));
    t0 = now_ns();
    for (int i = 0; i < 50000; ++i) sink += zcrc32c_fast(blk4k, 4096U, 0U);
    double c32_us = (now_ns() - t0) / 50000.0 / 1e3;
    printf("[C60 ] CRC32C 4KB LUT               : %6.2f us/4KB (%.0f MB/s)\n", c32_us, 4096.0 / c32_us);

    t0 = now_ns();
    for (int i = 0; i < 200; ++i) {
        zfb_fill_xrgb_fast64(g_fb_dst, 1366U * 768U, 0x00112233U);
        sink += g_fb_dst[0];
    }
    double f64_ms = (now_ns() - t0) / 200.0 / 1e6;
    printf("[C60 ] 64b fill 1366x768            : %6.3f ms/frame (%.1f GB/s)\n",
           f64_ms, (1366.0 * 768.0 * 4.0) / (f64_ms * 1e6));

    uint8_t dig[32];
    t0 = now_ns();
    for (int i = 0; i < 5000; ++i) { zsha256_hash(blk4k, 4096U, dig); sink += dig[0]; }
    double s256_us = (now_ns() - t0) / 5000.0 / 1e3;
    printf("[C61 ] FIPS SHA-256 4KB             : %6.2f us/4KB (%.1f MB/s)\n", s256_us, 4096.0 / s256_us);

    struct zampdu_reorder amp;
    zampdu_init(&amp, 0U);
    t0 = now_ns();
    for (uint32_t i = 0; i < 2000000U; ++i) sink += zampdu_accept(&amp, (uint16_t)(i & 0x0FFFU));
    printf("[C62 ] mac80211 A-MPDU BA accept    : %6.2f ns/pkt\n", (now_ns() - t0) / 2000000.0);

    struct zbql_napi bql;
    zbql_init(&bql, 4096U, 65536U);
    t0 = now_ns();
    for (int i = 0; i < 2000000; ++i) {
        sink += (uint64_t)zbql_can_queue(&bql, 1500U);
        zbql_on_complete(&bql, 1500U);
    }
    printf("[C62 ] r8169 BQL queue+complete     : %6.2f ns/pkt\n", (now_ns() - t0) / 2000000.0);

    struct zgov_state gov;
    zgov_init(&gov);
    t0 = now_ns();
    for (int i = 0; i < N; ++i) sink += zgov_step(&gov, (uint8_t)(50 + (i & 31)), (uint8_t)(i & 127), 1);
    printf("[C63 ] Thermal/Power gov step       : %6.2f ns/op\n", (now_ns() - t0) / N);

    struct zspsc_q spsc;
    zspsc_init(&spsc);
    uint64_t ev = 0ULL;
    t0 = now_ns();
    for (int i = 0; i < 2000000; ++i) {
        zspsc_push(&spsc, (uint64_t)i);
        sink += (uint64_t)(zspsc_pop(&spsc, &ev) ? ev : 0ULL);
    }
    printf("[C63 ] Lock-free SPSC push+pop      : %6.2f ns/op\n", (now_ns() - t0) / 2000000.0);

    t0 = now_ns();
    for (int i = 0; i < 100; ++i) {
        zblend_xrgb50_fast64(g_fb_dst, g_fb_src, 1366U * 768U);
        sink += g_fb_dst[0];
    }
    double bl_ms = (now_ns() - t0) / 100.0 / 1e6;
    printf("[C63 ] SWAR-64 50/50 blend 1366x768 : %6.3f ms/frame (%.1f GB/s)\n",
           bl_ms, (1366.0 * 768.0 * 4.0) / (bl_ms * 1e6));

    struct zust_report ur;
    t0 = now_ns();
    for (int i = 0; i < 10000; ++i) { (void)zdrv_unified_run_all(&ur); sink += ur.pass_mask; }
    printf("[GATE] Unified 10/10 selftest       : %6.2f us/run (mask=0x%03x)\n",
           (now_ns() - t0) / 10000.0 / 1e3, ur.pass_mask);

    /* 7. High-level RAM headroom vs published reference OS estimates */
    printf("\n=== Reference Idle RAM Headroom (Published Estimates, NOT spoofed) ===\n");
    printf("  vs Windows 7  (%u MB) : %u MB saved at ZeroOS %u MB target\n",
           ZWIN_REF_WIN7_IDLE_MB, zinstant_ram_saved_vs_mb(ZWIN_ZEROOS_IDLE_CAP_MB, ZWIN_REF_WIN7_IDLE_MB), ZWIN_ZEROOS_IDLE_CAP_MB);
    printf("  vs Windows 10 (%u MB): %u MB saved at ZeroOS %u MB target\n",
           ZWIN_REF_WIN10_IDLE_MB, zinstant_ram_saved_vs_mb(ZWIN_ZEROOS_IDLE_CAP_MB, ZWIN_REF_WIN10_IDLE_MB), ZWIN_ZEROOS_IDLE_CAP_MB);
    printf("  vs Windows 11 (%u MB): %u MB saved at ZeroOS %u MB target\n",
           ZWIN_REF_WIN11_IDLE_MB, zinstant_ram_saved_vs_mb(ZWIN_ZEROOS_IDLE_CAP_MB, ZWIN_REF_WIN11_IDLE_MB), ZWIN_ZEROOS_IDLE_CAP_MB);

    printf("\n=== Honest External / Bare-Metal Boundaries ===\n");
    printf("  - Real G560 P6100 silicon numbers require Live USB boot + serial log\n");
    printf("  - Gen5 RCS/BLT packets are spec-aligned; live GPU ring awaits bare-metal\n");
    printf("  - Proprietary blobs/licenses NOT spoofed: brcmsmac, WHQL/d3d10.dll, TPM2, HDCP, Widevine L1, Dolby, aptX\n");
    return sink == 123456789ULL ? 1 : 0;
}
