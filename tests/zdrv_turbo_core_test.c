#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zdrv_turbo_core.h"

int main(void)
{
    /* 1. brcmsmac-style D11 FW planner + real SHA-256 digest */
    uint8_t fw[300];
    for (uint32_t i = 0; i < sizeof(fw); ++i) fw[i] = (uint8_t)(i + 1U);
    struct zd11_load_plan plan;
    assert(zd11_plan_fw_load(fw, sizeof(fw), 128U, &plan) == 0);
    assert(plan.verified_magic == 1U && plan.num_chunks == 3U && plan.total_bytes == 300U);
    /* Reject all-zero or all-FF bogus blob */
    uint8_t bad[16]; memset(bad, 0xFF, sizeof(bad));
    assert(zd11_plan_fw_load(bad, sizeof(bad), 64U, &plan) == -2);

    /* 2. mac80211-style A-MPDU Block-Ack reorder window */
    struct zampdu_reorder amp;
    zampdu_init(&amp, 100U);
    assert(zampdu_accept(&amp, 102U) == 0U); /* OOO buffered */
    assert(zampdu_accept(&amp, 101U) == 0U); /* OOO buffered */
    assert(zampdu_accept(&amp, 102U) == 0U && amp.dup_dropped == 1U); /* dup */
    assert(zampdu_accept(&amp, 100U) == 3U); /* releases 100,101,102! */
    assert(zampdu_accept(&amp, 105U) == 0U);
    assert(zampdu_timeout_flush(&amp) == 1U && amp.ooo_dropped == 2U);

    /* 3. r8169-style NAPI adaptive coalescing + BQL */
    struct zbql_napi bql;
    zbql_init(&bql, 4096U, 65536U);
    assert(zbql_can_queue(&bql, 1500U) == 1);
    zbql_on_complete(&bql, 1500U);
    zbql_napi_tick(&bql, 2U);   assert(bql.coalesce_us == 0U);
    zbql_napi_tick(&bql, 128U); assert(bql.coalesce_us == 64U);

    /* 4. i915/xe-style 3-lane GPU batch scheduler anti-starvation */
    struct zgpu_sched gs;
    zgpu_sched_init(&gs);
    uint32_t seq = 0U;
    uint8_t prio = 9U;
    assert(zgpu_sched_submit(&gs, ZGPU_PRIO_BG_3D, &seq) == 0);
    for (int i = 0; i < 6; ++i) assert(zgpu_sched_submit(&gs, ZGPU_PRIO_RT_DISPLAY, &seq) == 0);
    int bg_seen = 0;
    for (int i = 0; i < 7; ++i) {
        assert(zgpu_sched_pick(&gs, &prio, &seq) == 1);
        if (prio == ZGPU_PRIO_BG_3D) bg_seen = 1;
    }
    assert(bg_seen == 1 && gs.dispatches == 7U);

    /* 5. snd_hda_intel CORB/RIRB verb ring + jack-sense FSM */
    struct zhda_verb_ring hr;
    zhda_ring_init(&hr);
    uint32_t v = zhda_pack_verb(0U, 0x16U, 0xF09U, 0U);
    assert(zhda_corb_push(&hr, v, 0x80000000U) == 0);
    uint32_t resp = 0U;
    assert(zhda_rirb_pop(&hr, &resp) == 1 && resp == 0x80000000U);
    zhda_on_unsol_jack(&hr, resp);
    assert(hr.hp_plugged == 1U && hr.spk_muted == 1U);
    zhda_on_unsol_jack(&hr, 0U);
    assert(hr.hp_plugged == 0U && hr.spk_muted == 0U);

    /* 6. Stride-detecting HDD readahead */
    struct zreadahead ra;
    zra_init(&ra);
    uint64_t pref = 0ULL;
    assert(zra_predict(&ra, 100ULL, 8U, &pref) == 0U);
    assert(zra_predict(&ra, 108ULL, 8U, &pref) == 8U && pref == 116ULL);
    assert(zra_predict(&ra, 116ULL, 8U, &pref) == 16U);
    assert(zra_predict(&ra, 124ULL, 8U, &pref) == 32U);
    assert(zra_predict(&ra, 9999ULL, 8U, &pref) == 0U); /* random resets */

    /* 7. 64-bit word-wide fast copy & XOR parity */
    _Alignas(8) uint8_t a[64], b[64], p[64];
    for (uint32_t i = 0; i < 64; ++i) { a[i] = (uint8_t)i; p[i] = 0xAAU; }
    zmemcpy_fast64(b, a, 64U);
    assert(memcmp(a, b, 64U) == 0);
    zxor_parity64(p, a, 64U);
    zxor_parity64(p, a, 64U); /* A ^ A cancels back to 0xAA */
    for (uint32_t i = 0; i < 64; ++i) assert(p[i] == 0xAAU);

    printf("zdrv-turbo-core-test: PASS (d11-sha256+ampdu+bql-napi+gpu-prio+hda-jack+ra-stride+xor64)\n");
    return 0;
}
