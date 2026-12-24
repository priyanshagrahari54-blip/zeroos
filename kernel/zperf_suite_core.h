#ifndef ZEROOS_ZPERF_SUITE_CORE_H
#define ZEROOS_ZPERF_SUITE_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS Performance Suite Core (G560 20042, freestanding, zero-heap, integer)
 *   - #3 ZeroScale + ZeroFG : integer bilinear + CAS sharpen + SAD frame gen
 *   - #4 ZeroCompat-Shim    : honest DXVK/Win11 soft-req compat flags (no DRM/
 *                             TPM attestation/license spoofing)
 *   - #6 ZeroShaderCache    : FNV-1a 64-bit shader cache + precompile + blob
 *   - #8 ZeroHeadless       : GUI-off compute mode + virtual display descriptor
 * ============================================================================ */

/* ---- #3 Upscaling & Motion-Gated Frame Generation (ZeroScale + ZeroFG) --- */

#define ZFG_BLOCK_SIZE          8U
#define ZFG_SEARCH_RADIUS       4
#define ZFG_SCENE_CUT_SAD_THR   (8U * 8U * 48U) /* avg luma diff >= 48/255 */

struct zfg_stats {
    uint32_t frames_upscaled;
    uint32_t frames_generated;
    uint32_t scene_cut_fallbacks;
    uint32_t static_blocks;
    uint32_t motion_blocks;
    uint32_t effective_fps_x10;
};

/* Upscale src (sw x sh, XRGB8888) -> dst (dw x dh, XRGB8888) with integer
 * bilinear sampling plus optional halo-free edge sharpening (sharp_pct 0..100). */
int zfg_upscale_xrgb(const uint32_t *src, uint32_t sw, uint32_t sh,
                     uint32_t *dst, uint32_t dw, uint32_t dh,
                     uint8_t sharp_pct, struct zfg_stats *stats);

/* Generate synthetic midpoint frame between prev and curr (both w x h XRGB8888)
 * using 8x8 integer block-SAD motion vectors. Falls back cleanly on scene cuts
 * and leaves static UI blocks razor-sharp (zero ghosting/smear). */
int zfg_generate_mid_frame(const uint32_t *prev, const uint32_t *curr,
                           uint32_t *mid_out, uint32_t w, uint32_t h,
                           uint32_t base_fps_x10, struct zfg_stats *stats);

/* ---- #4 Hardware Compatibility Shim (ZeroCompat-Shim, fail-closed) ------- */

enum zhw_shim_profile {
    ZHW_SHIM_NONE = 0,
    ZHW_SHIM_DXVK_D3D9_TO_GL,     /* Translate D3D9/10 calls over GL/soft path */
    ZHW_SHIM_WIN11_SOFT_REQ,      /* Opt-in bypass of local RAM/CPU/TPM soft check */
    ZHW_SHIM_LEGACY_CPU_FALLBACK, /* Enable SSE4.2/AVX trap-emulate hints */
    ZHW_SHIM_MESA_FEATURE_EXT,    /* Declare compatible GL feature tier */
    ZHW_SHIM_COUNT
};

/* Protected flags that MUST fail closed (never spoofed by ZeroOS). */
#define ZHW_REQ_TPM_ATTESTATION  (1U << 0)
#define ZHW_REQ_HDCP_HARDWARE    (1U << 1)
#define ZHW_REQ_WIDEVINE_L1_TEE  (1U << 2)
#define ZHW_REQ_DOLBY_LICENSE    (1U << 3)

struct zhw_real_silicon {
    uint16_t igpu_vendor;
    uint16_t igpu_device;
    uint32_t cpuid_sig;
    uint32_t ram_mb;
    uint8_t  has_tpm2;
    uint8_t  has_sse42;
    uint8_t  has_avx;
    uint8_t  has_hdcp_hw;
};

struct zhw_compat_shim {
    struct zhw_real_silicon real;  /* Immutable hardware truth */
    uint8_t  profile;              /* enum zhw_shim_profile */
    uint8_t  is_emulated;          /* Always 1 when any shim profile active */
    uint8_t  skip_soft_ram_check;
    uint8_t  skip_soft_tpm_gate;
    uint8_t  cpu_trap_emul_hint;
    uint8_t  dxvk_api_level;       /* 0=none, 9=D3D9, 10=D3D10, 11=D3D11 */
    uint16_t reported_vram_mb;     /* Safe aperture hint (<= real ram_mb / 2) */
    uint32_t rejected_spoof_reqs;  /* Fail-closed counter for protected requests */
};

void zhw_shim_init_g560(struct zhw_compat_shim *shim);
int  zhw_shim_apply_profile(struct zhw_compat_shim *shim,
                            enum zhw_shim_profile prof,
                            uint32_t requested_protected_mask);

/* ---- #6 Shader Cache & Pre-Compilation Pipeline (ZeroShaderCache) -------- */

#define ZSHC_MAX_ENTRIES   32U
#define ZSHC_BLOB_MAGIC    0x5A534843U /* "ZSHC" */
#define ZSHC_BLOB_VERSION  1U
#define ZSHC_BLOB_SIZE     (16U + ZSHC_MAX_ENTRIES * 24U + 4U)

enum zshc_stage {
    ZSHC_STAGE_VERTEX = 0,
    ZSHC_STAGE_PIXEL,
    ZSHC_STAGE_BLIT,
    ZSHC_STAGE_YUV_TO_RGB,
    ZSHC_STAGE_CAS_SHARP
};

struct zshc_entry {
    uint64_t hash64;
    uint32_t bytecode_len;
    uint32_t compile_us;
    uint32_t hits;
    uint16_t target_isa;  /* 0x0046 for Ironlake */
    uint8_t  stage;
    uint8_t  valid;
};

struct zshc_table {
    struct zshc_entry slots[ZSHC_MAX_ENTRIES];
    uint32_t count;
    uint32_t cache_hits;
    uint32_t cache_misses;
    uint32_t precompiled;
    uint32_t evictions;
    uint64_t compile_us_saved;
};

uint64_t zshc_hash64(const uint8_t *data, uint32_t len);
void zshc_init(struct zshc_table *tbl);
/* Returns 1 on cache HIT (zero stutter), 0 on MISS (inserted/compiled), <0 err. */
int  zshc_lookup_or_compile(struct zshc_table *tbl, uint64_t hash64,
                            uint16_t target_isa, uint8_t stage,
                            uint32_t bytecode_len, uint32_t compile_us);
/* Pre-warm common G560 pipelines before gameplay so first frame never hitches. */
int  zshc_precompile_defaults(struct zshc_table *tbl, uint16_t target_isa);
int  zshc_serialize(const struct zshc_table *tbl, uint8_t *out, uint32_t cap,
                    uint32_t *out_len);
int  zshc_deserialize(struct zshc_table *tbl, const uint8_t *buf, uint32_t len);

/* ---- #8 Headless Mode & Virtual Display (ZeroHeadless) ------------------- */

enum zhl_mode {
    ZHL_MODE_DESKTOP_GUI = 0,
    ZHL_MODE_VIRTUAL_FB_ONLY,
    ZHL_MODE_HEADLESS_COMPUTE
};

struct zheadless_ctx {
    uint8_t  mode;
    uint8_t  prev_mode;
    uint8_t  gui_suspended;
    uint8_t  reserved;
    uint16_t vfb_width;
    uint16_t vfb_height;
    uint32_t vfb_stride_bytes;
    uint32_t target_gui_fps;
    uint32_t reclaimed_ram_mb;
    uint32_t base_desktop_ram_mb;
    uint32_t dirty_frames;
    uint32_t last_frame_fnv;
};

void zheadless_init(struct zheadless_ctx *ctx, uint32_t base_desktop_ram_mb);
int  zheadless_enter(struct zheadless_ctx *ctx, enum zhl_mode mode,
                     uint16_t vfb_w, uint16_t vfb_h);
int  zheadless_exit_to_gui(struct zheadless_ctx *ctx);
int  zheadless_submit_vfb_frame(struct zheadless_ctx *ctx,
                                const uint32_t *pixels, uint32_t pixel_count);

/* ---- ZeroRAM-2X (2 GB DDR3 Compression & OOM Pressure Guard) ------------- */

enum zram_pressure {
    ZRAM_PRESS_NORMAL = 0,
    ZRAM_PRESS_TRIM,
    ZRAM_PRESS_COMPRESS,
    ZRAM_PRESS_CRITICAL
};

struct zram2x_stats {
    uint32_t total_ram_mb;
    uint32_t free_ram_mb;
    uint32_t compressed_in_bytes;
    uint32_t compressed_out_bytes;
    uint8_t  pressure_level;
    uint8_t  reserved[3];
};

void zram2x_init(struct zram2x_stats *st, uint32_t total_ram_mb);
enum zram_pressure zram2x_eval_pressure(struct zram2x_stats *st, uint32_t free_ram_mb);
/* Pure integer word-RLE compressor for zero/sparse pages (returns bytes written, 0 on expand). */
uint32_t zram2x_rle_compress(const uint32_t *in_words, uint32_t word_cnt,
                             uint32_t *out_words, uint32_t out_cap_words,
                             struct zram2x_stats *st);
uint32_t zram2x_rle_decompress(const uint32_t *in_words, uint32_t in_word_cnt,
                               uint32_t *out_words, uint32_t out_cap_words);

/* ---- ZeroFastBoot (Stage Timer & Pre-Load Budget Planner) ---------------- */

#define ZFB_MAX_STAGES 8U

struct zfastboot_log {
    uint32_t stage_ms[ZFB_MAX_STAGES];
    uint32_t count;
    uint32_t total_ms;
    uint32_t target_ms;
    uint8_t  within_budget;
    uint8_t  hot_preloads;
    uint16_t reserved;
};

void zfastboot_init(struct zfastboot_log *log, uint32_t target_ms);
int  zfastboot_record_stage(struct zfastboot_log *log, uint32_t duration_ms, uint8_t is_preload);

/* ---- ZeroGameHUD (Live Rolling Frame-Time & Telemetry Snapshot) ---------- */

#define ZGHUD_RING_LEN 32U

struct zgame_hud {
    uint32_t frametime_us[ZGHUD_RING_LEN];
    uint8_t  ring_idx;
    uint8_t  ring_count;
    uint8_t  cpu_temp_c;
    uint8_t  fan_pct;
    uint16_t ram_free_mb;
    uint16_t charge_cap_pct;
    uint8_t  battery_pct;
    uint8_t  sata_gbps_x10;
    uint8_t  fg_active;
    uint8_t  headless_active;
    uint32_t shader_hits;
    uint32_t avg_fps_x10;
    uint32_t p99_frametime_us;
};

void zgame_hud_init(struct zgame_hud *hud);
void zgame_hud_push_frame(struct zgame_hud *hud, uint32_t frametime_us);

#endif /* ZEROOS_ZPERF_SUITE_CORE_H */
