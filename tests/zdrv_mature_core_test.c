#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "zdrv_mature_core.h"

int main(void)
{
    /* 1. Thermal/Power/Acoustic Governor hysteresis + slope */
    struct zgov_state gov;
    zgov_init(&gov);
    assert(zgov_step(&gov, 58U, 25U, 0) == ZGOV_QUIET);
    assert(zgov_step(&gov, 68U, 85U, 1) == ZGOV_PERF);
    assert(zgov_step(&gov, 84U, 95U, 1) == ZGOV_THROTTLE); /* steep spike */
    assert(zgov_step(&gov, 82U, 50U, 1) == ZGOV_THROTTLE); /* hysteresis hold */
    assert(zgov_step(&gov, 74U, 40U, 1) == ZGOV_BALANCED);
    assert(zgov_step(&gov, 96U, 99U, 1) == ZGOV_EMERGENCY && gov.max_mult_cap == 7U);

    /* 2. Zero-Copy SG DMA coalescer (4 contiguous + 1 disjoint = 2 segs) */
    const uint64_t pages[5] = { 0x100000ULL, 0x101000ULL, 0x102000ULL, 0x103000ULL, 0x200000ULL };
    struct zsg_entry segs[8];
    uint32_t ns = zsg_coalesce(pages, 5U, 4096U, 65536U, segs, 8U);
    assert(ns == 2U && segs[0].byte_len == 16384U && segs[1].phys_addr == 0x200000ULL && segs[1].flags == 1U);

    /* 3. Lock-free SPSC queue + batch drain */
    struct zspsc_q q;
    zspsc_init(&q);
    for (uint64_t i = 1ULL; i <= 10ULL; ++i) assert(zspsc_push(&q, i) == 0);
    uint64_t out[16];
    assert(zspsc_drain(&q, out, 16U) == 10U && out[0] == 1ULL && out[9] == 10ULL);

    /* 4. Token-bucket fair QoS shaper */
    struct zqos_bucket tb;
    zqos_init(&tb, 100U, 20U, 0ULL);
    assert(zqos_allow(&tb, 80U, 0ULL) == 1);
    assert(zqos_allow(&tb, 80U, 0ULL) == 0);
    assert(zqos_allow(&tb, 80U, 5ULL) == 1); /* refilled +100 -> capped 100 */

    /* 5. Adaptive frame pacing 60 Hz */
    struct zpace_ctx pc;
    zpace_init(&pc, 16666U);
    assert(zpace_step(&pc, 16000U) == 0 && pc.ontime_frames == 1U);
    assert(zpace_step(&pc, 25000U) == 1 && pc.late_frames == 1U);

    /* 6. SWAR-64 branchless 50/50 dual-pixel blend */
    _Alignas(8) uint32_t dst[4] = { 0x00FF0000U, 0x0000FF00U, 0x000000FFU, 0x00102030U };
    _Alignas(8) uint32_t src[4] = { 0x000000FFU, 0x00FF0000U, 0x0000FF00U, 0x00506070U };
    zblend_xrgb50_fast64(dst, src, 4U);
    assert(dst[0] == 0x007F007FU && dst[3] == 0x00304050U);

    /* 7. Driver watchdog exponential backoff + quarantine */
    struct zwdt_drv wd;
    zwdt_init(&wd);
    assert(zwdt_record_fault(&wd, 100ULL) == ZWDT_RESTART && wd.retry_after_ms == 200ULL);
    assert(zwdt_record_fault(&wd, 300ULL) == ZWDT_RESTART && wd.retry_after_ms == 500ULL);
    assert(zwdt_record_fault(&wd, 600ULL) == ZWDT_RESTART);
    assert(zwdt_record_fault(&wd, 900ULL) == ZWDT_RESTART);
    assert(zwdt_record_fault(&wd, 1200ULL) == ZWDT_QUARANTINED && wd.quarantined == 1U);

    printf("zdrv-mature-core-test: PASS (gov+sg-dma+spsc+qos+pace+blend64+wdt)\n");
    return 0;
}
