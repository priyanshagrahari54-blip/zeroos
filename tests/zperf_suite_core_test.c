#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include "zperf_suite_core.h"

int main(void) {
    /* #3 ZeroScale + ZeroFG */
    uint32_t src[16 * 16];
    uint32_t dst[32 * 32];
    for (uint32_t y = 0; y < 16U; ++y)
        for (uint32_t x = 0; x < 16U; ++x)
            src[y * 16U + x] = (x >= 8U) ? 0x00F0F0F0U : 0x00102030U;
    struct zfg_stats st = {0};
    assert(zfg_upscale_xrgb(src, 16U, 16U, dst, 32U, 32U, 65U, &st) == 0);
    assert(st.frames_upscaled == 1U);
    /* Static edge remains crisp without halo overshoot past 0xF0 */
    assert(((dst[16U * 32U + 18U] >> 16) & 0xFFU) <= 0xF0U);

    /* Motion-gated midpoint frame generation (static UI + moving block + scene cut) */
    uint32_t prev[16 * 16], curr[16 * 16], mid[16 * 16];
    for (uint32_t i = 0; i < 256U; ++i) { prev[i] = 0x00112233U; curr[i] = 0x00112233U; }
    assert(zfg_generate_mid_frame(prev, curr, mid, 16U, 16U, 300U, &st) == 0);
    assert(st.frames_generated == 1U && st.static_blocks == 4U && st.effective_fps_x10 == 600U);
    assert(mid[0] == 0x00112233U);

    /* Scene-cut guard */
    for (uint32_t i = 0; i < 256U; ++i) curr[i] = 0x00FFFFFFU;
    assert(zfg_generate_mid_frame(prev, curr, mid, 16U, 16U, 300U, &st) == 0);
    assert(st.scene_cut_fallbacks >= 4U);
    assert(mid[0] == 0x00FFFFFFU);

    /* #4 ZeroCompat-Shim (fail-closed honesty) */
    struct zhw_compat_shim shim;
    zhw_shim_init_g560(&shim);
    assert(shim.real.igpu_device == 0x0046U && shim.is_emulated == 0U);
    assert(zhw_shim_apply_profile(&shim, ZHW_SHIM_DXVK_D3D9_TO_GL, 0U) == 0);
    assert(shim.is_emulated == 1U && shim.dxvk_api_level == 9U && shim.real.igpu_device == 0x0046U);
    assert(zhw_shim_apply_profile(&shim, ZHW_SHIM_WIN11_SOFT_REQ, 0U) == 0);
    assert(shim.skip_soft_ram_check == 1U && shim.skip_soft_tpm_gate == 1U && shim.real.has_tpm2 == 0U);
    /* Protected DRM / TPM attestation / Dolby spoofing MUST fail closed */
    assert(zhw_shim_apply_profile(&shim, ZHW_SHIM_WIN11_SOFT_REQ, ZHW_REQ_TPM_ATTESTATION) == -2);
    assert(zhw_shim_apply_profile(&shim, ZHW_SHIM_DXVK_D3D9_TO_GL, ZHW_REQ_WIDEVINE_L1_TEE) == -2);
    assert(zhw_shim_apply_profile(&shim, ZHW_SHIM_MESA_FEATURE_EXT, ZHW_REQ_DOLBY_LICENSE) == -2);
    assert(shim.rejected_spoof_reqs == 3U);

    /* #6 ZeroShaderCache */
    struct zshc_table cache;
    zshc_init(&cache);
    assert(zshc_precompile_defaults(&cache, 0x0046U) == 5);
    assert(cache.count == 5U && cache.precompiled == 5U);
    static const uint8_t key[] = "zero_cas_5tap_sharp";
    assert(zshc_lookup_or_compile(&cache, zshc_hash64(key, sizeof(key) - 1U),
                                  0x0046U, ZSHC_STAGE_CAS_SHARP, 384U, 1850U) == 1);
    assert(cache.cache_hits == 1U && cache.compile_us_saved == 1850U);

    uint8_t blob[ZSHC_BLOB_SIZE];
    uint32_t blen = 0U;
    assert(zshc_serialize(&cache, blob, sizeof(blob), &blen) == 0 && blen == ZSHC_BLOB_SIZE);
    struct zshc_table restored;
    assert(zshc_deserialize(&restored, blob, blen) == 0 && restored.count == 5U);
    blob[20] ^= 0xFFU; /* corrupt byte must fail FNV-1a checksum */
    assert(zshc_deserialize(&restored, blob, blen) == -3);

    /* #8 ZeroHeadless */
    struct zheadless_ctx hl;
    zheadless_init(&hl, 185U);
    assert(zheadless_enter(&hl, ZHL_MODE_HEADLESS_COMPUTE, 1280U, 720U) == 0);
    assert(hl.gui_suspended == 1U && hl.target_gui_fps == 0U && hl.reclaimed_ram_mb == 133U);
    assert(zheadless_submit_vfb_frame(&hl, mid, 256U) == 0 && hl.dirty_frames == 1U && hl.last_frame_fnv != 0U);
    assert(zheadless_exit_to_gui(&hl) == 0 && hl.gui_suspended == 0U && hl.target_gui_fps == 60U && hl.reclaimed_ram_mb == 0U);

    /* ZeroRAM-2X RLE compression & 2 GB pressure ladder */
    struct zram2x_stats zst;
    zram2x_init(&zst, 2048U);
    assert(zram2x_eval_pressure(&zst, 1200U) == ZRAM_PRESS_NORMAL);
    assert(zram2x_eval_pressure(&zst, 350U) == ZRAM_PRESS_COMPRESS);
    assert(zram2x_eval_pressure(&zst, 100U) == ZRAM_PRESS_CRITICAL);
    uint32_t raw_pg[128], comp[64], back[128];
    for (uint32_t i = 0; i < 128U; ++i) raw_pg[i] = (i < 100U) ? 0U : 0xDEADBEEFU;
    uint32_t cw = zram2x_rle_compress(raw_pg, 128U, comp, 64U, &zst);
    assert(cw == 4U); /* 128 words compressed into 4 words (32x)! */
    assert(zram2x_rle_decompress(comp, cw, back, 128U) == 128U);
    assert(back[0] == 0U && back[127] == 0xDEADBEEFU);

    /* ZeroFastBoot stage timer */
    struct zfastboot_log fbl;
    zfastboot_init(&fbl, 8000U);
    assert(zfastboot_record_stage(&fbl, 2200U, 0U) == 0);
    assert(zfastboot_record_stage(&fbl, 3100U, 1U) == 0);
    assert(fbl.total_ms == 5300U && fbl.within_budget == 1U && fbl.hot_preloads == 1U);

    /* ZeroGameHUD rolling frame-time ring */
    struct zgame_hud hud;
    zgame_hud_init(&hud);
    for (int i = 0; i < 8; ++i) zgame_hud_push_frame(&hud, 16666U);
    assert(hud.avg_fps_x10 >= 599U && hud.avg_fps_x10 <= 601U);

    printf("zperf-suite-core-test: PASS\n");
    return 0;
}
