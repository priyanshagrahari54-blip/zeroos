#include "zperf_suite_core.h"

/* ============================================================================
 * Internal pure-integer helpers (zero float, zero heap, -mgeneral-regs-only)
 * ============================================================================ */

static int32_t zps_clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint32_t zps_pack_rgb(int32_t r, int32_t g, int32_t b) {
    return ((uint32_t)zps_clamp_i32(r, 0, 255) << 16) |
           ((uint32_t)zps_clamp_i32(g, 0, 255) << 8)  |
            (uint32_t)zps_clamp_i32(b, 0, 255);
}

static uint32_t zps_luma(uint32_t p) {
    uint32_t r = (p >> 16) & 0xFFU;
    uint32_t g = (p >> 8)  & 0xFFU;
    uint32_t b = p & 0xFFU;
    return (r * 77U + g * 150U + b * 29U) >> 8;
}

static uint32_t zps_abs_diff(uint32_t a, uint32_t b) {
    return (a >= b) ? (a - b) : (b - a);
}

static uint32_t zps_fnv32(const uint8_t *data, uint32_t len) {
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 16777619U;
    }
    return h;
}

static uint32_t zps_lerp_xrgb(uint32_t a, uint32_t b) {
    int32_t r = (int32_t)(((a >> 16) & 0xFFU) + ((b >> 16) & 0xFFU)) >> 1;
    int32_t g = (int32_t)(((a >> 8)  & 0xFFU) + ((b >> 8)  & 0xFFU)) >> 1;
    int32_t bl = (int32_t)((a & 0xFFU) + (b & 0xFFU)) >> 1;
    return zps_pack_rgb(r, g, bl);
}

/* ============================================================================
 * #3 ZeroScale + ZeroFG
 * ============================================================================ */

static uint32_t zfg_bilerp_chan(uint32_t c00, uint32_t c10, uint32_t c01,
                                uint32_t c11, uint32_t fx, uint32_t fy) {
    uint32_t top = c00 * (256U - fx) + c10 * fx;
    uint32_t bot = c01 * (256U - fx) + c11 * fx;
    return ((top >> 8) * (256U - fy) + (bot >> 8) * fy) >> 8;
}

int zfg_upscale_xrgb(const uint32_t *src, uint32_t sw, uint32_t sh,
                     uint32_t *dst, uint32_t dw, uint32_t dh,
                     uint8_t sharp_pct, struct zfg_stats *stats) {
    if (!src || !dst || sw < 2U || sh < 2U || dw < 2U || dh < 2U)
        return -1;
    if (sharp_pct > 100U)
        sharp_pct = 100U;

    /* Pass 1: fast 2x integer shift path when exact 2x, else Q8 bilinear. */
    if (dw == sw * 2U && dh == sh * 2U) {
        for (uint32_t y = 0; y < sh; ++y) {
            const uint32_t *r0 = src + y * sw;
            const uint32_t *r1 = (y + 1U < sh) ? (r0 + sw) : r0;
            uint32_t *d0 = dst + (y * 2U) * dw;
            uint32_t *d1 = d0 + dw;
            for (uint32_t x = 0; x < sw; ++x) {
                uint32_t x1 = (x + 1U < sw) ? (x + 1U) : x;
                uint32_t p00 = r0[x], p10 = r0[x1];
                uint32_t p01 = r1[x], p11 = r1[x1];
                d0[x * 2U]      = p00;
                d0[x * 2U + 1U] = zps_lerp_xrgb(p00, p10);
                d1[x * 2U]      = zps_lerp_xrgb(p00, p01);
                d1[x * 2U + 1U] = zps_lerp_xrgb(zps_lerp_xrgb(p00, p10),
                                                zps_lerp_xrgb(p01, p11));
            }
        }
    } else {
        uint32_t step_x = ((sw - 1U) << 8) / (dw - 1U);
        uint32_t step_y = ((sh - 1U) << 8) / (dh - 1U);
        for (uint32_t y = 0; y < dh; ++y) {
            uint32_t sy_q8 = y * step_y;
            uint32_t sy0 = sy_q8 >> 8;
            uint32_t fy = sy_q8 & 0xFFU;
            uint32_t sy1 = (sy0 + 1U < sh) ? (sy0 + 1U) : (sh - 1U);
            const uint32_t *row0 = src + sy0 * sw;
            const uint32_t *row1 = src + sy1 * sw;
            uint32_t *drow = dst + y * dw;
            for (uint32_t x = 0; x < dw; ++x) {
                uint32_t sx_q8 = x * step_x;
                uint32_t sx0 = sx_q8 >> 8;
                uint32_t fx = sx_q8 & 0xFFU;
                uint32_t sx1 = (sx0 + 1U < sw) ? (sx0 + 1U) : (sw - 1U);
                uint32_t p00 = row0[sx0], p10 = row0[sx1];
                uint32_t p01 = row1[sx0], p11 = row1[sx1];
                uint32_t r = zfg_bilerp_chan((p00 >> 16) & 0xFFU, (p10 >> 16) & 0xFFU,
                                             (p01 >> 16) & 0xFFU, (p11 >> 16) & 0xFFU, fx, fy);
                uint32_t g = zfg_bilerp_chan((p00 >> 8) & 0xFFU, (p10 >> 8) & 0xFFU,
                                             (p01 >> 8) & 0xFFU, (p11 >> 8) & 0xFFU, fx, fy);
                uint32_t b = zfg_bilerp_chan(p00 & 0xFFU, p10 & 0xFFU,
                                             p01 & 0xFFU, p11 & 0xFFU, fx, fy);
                drow[x] = (r << 16) | (g << 8) | b;
            }
        }
    }

    /* Pass 2: unrolled division-free Q8 soft-clamped CAS sharpening (zero idiv!). */
    if (sharp_pct > 0U && dw >= 3U && dh >= 3U) {
        int32_t sharp_q8 = (int32_t)(((uint32_t)sharp_pct * 256U) / 100U);
        for (uint32_t y = 1U; y + 1U < dh; ++y) {
            uint32_t *drow = dst + y * dw;
            const uint32_t *urow = dst + (y - 1U) * dw;
            const uint32_t *brow = dst + (y + 1U) * dw;
            uint32_t l = drow[0];
            uint32_t c = drow[1U];
            for (uint32_t x = 1U; x + 1U < dw; ++x) {
                uint32_t r = drow[x + 1U];
                /* Fast skip when flat solid UI/background region (zero compute!). */
                if (l == c && r == c) {
                    l = c;
                    c = r;
                    continue;
                }
                uint32_t u = urow[x];
                uint32_t d = brow[x];
                if (u == c && d == c && l == c && r == c) {
                    l = c;
                    c = r;
                    continue;
                }

                /* Red channel */
                int32_t cr = (int32_t)((c >> 16) & 0xFFU);
                int32_t lr = (int32_t)((l >> 16) & 0xFFU);
                int32_t rr = (int32_t)((r >> 16) & 0xFFU);
                int32_t ur = (int32_t)((u >> 16) & 0xFFU);
                int32_t dr = (int32_t)((d >> 16) & 0xFFU);
                int32_t lor = cr, hir = cr;
                if (lr < lor) lor = lr;
                if (lr > hir) hir = lr;
                if (rr < lor) lor = rr;
                if (rr > hir) hir = rr;
                if (ur < lor) lor = ur;
                if (ur > hir) hir = ur;
                if (dr < lor) lor = dr;
                if (dr > hir) hir = dr;
                int32_t or_ = cr + (((cr - ((lr + rr + ur + dr) >> 2)) * sharp_q8) >> 8);
                if (or_ < lor) or_ = lor;
                if (or_ > hir) or_ = hir;

                /* Green channel */
                int32_t cg = (int32_t)((c >> 8) & 0xFFU);
                int32_t lg = (int32_t)((l >> 8) & 0xFFU);
                int32_t rg = (int32_t)((r >> 8) & 0xFFU);
                int32_t ug = (int32_t)((u >> 8) & 0xFFU);
                int32_t dg = (int32_t)((d >> 8) & 0xFFU);
                int32_t log = cg, hig = cg;
                if (lg < log) log = lg;
                if (lg > hig) hig = lg;
                if (rg < log) log = rg;
                if (rg > hig) hig = rg;
                if (ug < log) log = ug;
                if (ug > hig) hig = ug;
                if (dg < log) log = dg;
                if (dg > hig) hig = dg;
                int32_t og = cg + (((cg - ((lg + rg + ug + dg) >> 2)) * sharp_q8) >> 8);
                if (og < log) og = log;
                if (og > hig) og = hig;

                /* Blue channel */
                int32_t cb = (int32_t)(c & 0xFFU);
                int32_t lb = (int32_t)(l & 0xFFU);
                int32_t rb = (int32_t)(r & 0xFFU);
                int32_t ub = (int32_t)(u & 0xFFU);
                int32_t db = (int32_t)(d & 0xFFU);
                int32_t lob = cb, hib = cb;
                if (lb < lob) lob = lb;
                if (lb > hib) hib = lb;
                if (rb < lob) lob = rb;
                if (rb > hib) hib = rb;
                if (ub < lob) lob = ub;
                if (ub > hib) hib = ub;
                if (db < lob) lob = db;
                if (db > hib) hib = db;
                int32_t ob = cb + (((cb - ((lb + rb + ub + db) >> 2)) * sharp_q8) >> 8);
                if (ob < lob) ob = lob;
                if (ob > hib) ob = hib;

                drow[x] = ((uint32_t)or_ << 16) | ((uint32_t)og << 8) | (uint32_t)ob;
                l = c;
                c = r;
            }
        }
    }

    if (stats)
        stats->frames_upscaled++;
    return 0;
}

int zfg_generate_mid_frame(const uint32_t *prev, const uint32_t *curr,
                           uint32_t *mid_out, uint32_t w, uint32_t h,
                           uint32_t base_fps_x10, struct zfg_stats *stats) {
    if (!prev || !curr || !mid_out || w < ZFG_BLOCK_SIZE || h < ZFG_BLOCK_SIZE)
        return -1;

    uint32_t stat_blk = 0U, mot_blk = 0U, cuts = 0U;
    for (uint32_t by = 0; by < h; by += ZFG_BLOCK_SIZE) {
        uint32_t bh = (by + ZFG_BLOCK_SIZE <= h) ? ZFG_BLOCK_SIZE : (h - by);
        for (uint32_t bx = 0; bx < w; bx += ZFG_BLOCK_SIZE) {
            uint32_t bw = (bx + ZFG_BLOCK_SIZE <= w) ? ZFG_BLOCK_SIZE : (w - bx);

            /* Measure zero-motion SAD with fast exact-pixel equality skip. */
            uint32_t sad0 = 0U;
            for (uint32_t j = 0; j < bh; ++j) {
                const uint32_t *pr = prev + (by + j) * w + bx;
                const uint32_t *cr = curr + (by + j) * w + bx;
                for (uint32_t i = 0; i < bw; ++i) {
                    uint32_t pa = pr[i], pb = cr[i];
                    if (pa != pb)
                        sad0 += zps_abs_diff(zps_luma(pa), zps_luma(pb));
                }
            }
            if (sad0 == 0U) {
                for (uint32_t j = 0; j < bh; ++j) {
                    const uint32_t *cr = curr + (by + j) * w + bx;
                    uint32_t *mr = mid_out + (by + j) * w + bx;
                    for (uint32_t i = 0; i < bw; ++i)
                        mr[i] = cr[i];
                }
                stat_blk++;
                continue;
            }

            /* Bounded integer block-matching search for motion vector (dx, dy). */
            int32_t best_dx = 0, best_dy = 0;
            uint32_t best_sad = sad0;
            for (int32_t dy = -ZFG_SEARCH_RADIUS; dy <= ZFG_SEARCH_RADIUS; dy += 2) {
                for (int32_t dx = -ZFG_SEARCH_RADIUS; dx <= ZFG_SEARCH_RADIUS; dx += 2) {
                    if (dx == 0 && dy == 0) continue;
                    int32_t sx = (int32_t)bx + dx;
                    int32_t sy = (int32_t)by + dy;
                    if (sx < 0 || sy < 0 || sx + (int32_t)bw > (int32_t)w ||
                        sy + (int32_t)bh > (int32_t)h)
                        continue;
                    uint32_t sad = 0U;
                    for (uint32_t j = 0; j < bh; ++j) {
                        for (uint32_t i = 0; i < bw; ++i) {
                            uint32_t pidx = (uint32_t)(sy + (int32_t)j) * w + (uint32_t)(sx + (int32_t)i);
                            uint32_t cidx = (by + j) * w + (bx + i);
                            sad += zps_abs_diff(zps_luma(prev[pidx]), zps_luma(curr[cidx]));
                        }
                    }
                    if (sad < best_sad) {
                        best_sad = sad;
                        best_dx = dx;
                        best_dy = dy;
                    }
                }
            }

            /* Scene-cut guard: avoid ugly ghosting on huge mismatches. */
            if (best_sad > ZFG_SCENE_CUT_SAD_THR) {
                for (uint32_t j = 0; j < bh; ++j) {
                    for (uint32_t i = 0; i < bw; ++i) {
                        uint32_t idx = (by + j) * w + (bx + i);
                        mid_out[idx] = curr[idx];
                    }
                }
                cuts++;
                continue;
            }

            int32_t hdx = best_dx / 2;
            int32_t hdy = best_dy / 2;
            for (uint32_t j = 0; j < bh; ++j) {
                for (uint32_t i = 0; i < bw; ++i) {
                    int32_t px = zps_clamp_i32((int32_t)(bx + i) + hdx, 0, (int32_t)w - 1);
                    int32_t py = zps_clamp_i32((int32_t)(by + j) + hdy, 0, (int32_t)h - 1);
                    int32_t cx = zps_clamp_i32((int32_t)(bx + i) - hdx, 0, (int32_t)w - 1);
                    int32_t cy = zps_clamp_i32((int32_t)(by + j) - hdy, 0, (int32_t)h - 1);
                    uint32_t pa = prev[(uint32_t)py * w + (uint32_t)px];
                    uint32_t pb = curr[(uint32_t)cy * w + (uint32_t)cx];
                    mid_out[(by + j) * w + (bx + i)] = zps_lerp_xrgb(pa, pb);
                }
            }
            mot_blk++;
        }
    }

    if (stats) {
        stats->frames_generated++;
        stats->static_blocks += stat_blk;
        stats->motion_blocks += mot_blk;
        stats->scene_cut_fallbacks += cuts;
        stats->effective_fps_x10 = (base_fps_x10 > 0U) ? (base_fps_x10 * 2U) : 600U;
    }
    return 0;
}

/* ============================================================================
 * #4 ZeroCompat-Shim (fail-closed, transparent hardware compatibility layer)
 * ============================================================================ */

void zhw_shim_init_g560(struct zhw_compat_shim *shim) {
    if (!shim) return;
    shim->real.igpu_vendor = 0x8086U;
    shim->real.igpu_device = 0x0046U; /* Ironlake Arrandale */
    shim->real.cpuid_sig   = 0x00020655U; /* Pentium P6100 */
    shim->real.ram_mb      = 2048U;
    shim->real.has_tpm2    = 0U;
    shim->real.has_sse42   = 0U;
    shim->real.has_avx     = 0U;
    shim->real.has_hdcp_hw = 0U;

    shim->profile             = ZHW_SHIM_NONE;
    shim->is_emulated         = 0U;
    shim->skip_soft_ram_check = 0U;
    shim->skip_soft_tpm_gate  = 0U;
    shim->cpu_trap_emul_hint  = 0U;
    shim->dxvk_api_level      = 0U;
    shim->reported_vram_mb    = 256U;
    shim->rejected_spoof_reqs = 0U;
}

int zhw_shim_apply_profile(struct zhw_compat_shim *shim,
                           enum zhw_shim_profile prof,
                           uint32_t requested_protected_mask) {
    if (!shim || (uint32_t)prof >= (uint32_t)ZHW_SHIM_COUNT)
        return -1;

    /* Fail closed on DRM/TEE/TPM-attestation/license spoofing requests. */
    if (requested_protected_mask != 0U) {
        shim->rejected_spoof_reqs++;
        return -2;
    }

    shim->profile             = (uint8_t)prof;
    shim->is_emulated         = (uint8_t)((prof == ZHW_SHIM_NONE) ? 0U : 1U);
    shim->skip_soft_ram_check = 0U;
    shim->skip_soft_tpm_gate  = 0U;
    shim->cpu_trap_emul_hint  = 0U;
    shim->dxvk_api_level      = 0U;
    shim->reported_vram_mb    = 256U;

    uint16_t max_safe_vram = (uint16_t)(shim->real.ram_mb / 2U);
    switch (prof) {
    case ZHW_SHIM_DXVK_D3D9_TO_GL:
        shim->dxvk_api_level   = 9U;
        shim->reported_vram_mb = (512U <= max_safe_vram) ? 512U : max_safe_vram;
        break;
    case ZHW_SHIM_WIN11_SOFT_REQ:
        shim->skip_soft_ram_check = 1U;
        shim->skip_soft_tpm_gate  = 1U; /* Local installer check flag only */
        break;
    case ZHW_SHIM_LEGACY_CPU_FALLBACK:
        shim->cpu_trap_emul_hint = 1U;
        break;
    case ZHW_SHIM_MESA_FEATURE_EXT:
        shim->dxvk_api_level   = 10U;
        shim->reported_vram_mb = (512U <= max_safe_vram) ? 512U : max_safe_vram;
        break;
    default:
        break;
    }
    return 0;
}

/* ============================================================================
 * #6 ZeroShaderCache (FNV-1a 64-bit keyed shader binary cache + persistence)
 * ============================================================================ */

uint64_t zshc_hash64(const uint8_t *data, uint32_t len) {
    uint64_t h = 14695981039346656037ULL;
    if (!data && len) return 0ULL;
    for (uint32_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void zshc_init(struct zshc_table *tbl) {
    if (!tbl) return;
    for (uint32_t i = 0; i < ZSHC_MAX_ENTRIES; ++i) {
        tbl->slots[i].hash64 = 0ULL;
        tbl->slots[i].bytecode_len = 0U;
        tbl->slots[i].compile_us = 0U;
        tbl->slots[i].hits = 0U;
        tbl->slots[i].target_isa = 0U;
        tbl->slots[i].stage = 0U;
        tbl->slots[i].valid = 0U;
    }
    tbl->count = 0U;
    tbl->cache_hits = 0U;
    tbl->cache_misses = 0U;
    tbl->precompiled = 0U;
    tbl->evictions = 0U;
    tbl->compile_us_saved = 0ULL;
}

int zshc_lookup_or_compile(struct zshc_table *tbl, uint64_t hash64,
                           uint16_t target_isa, uint8_t stage,
                           uint32_t bytecode_len, uint32_t compile_us) {
    if (!tbl || hash64 == 0ULL)
        return -1;

    /* Fast O(1) direct-mapped hash probe first, then linear fallback. */
    uint32_t home = (uint32_t)(hash64 & (ZSHC_MAX_ENTRIES - 1U));
    struct zshc_entry *he = &tbl->slots[home];
    if (he->valid && he->hash64 == hash64 && he->target_isa == target_isa && he->stage == stage) {
        he->hits++;
        tbl->cache_hits++;
        tbl->compile_us_saved += he->compile_us;
        return 1;
    }

    uint32_t free_idx = (!he->valid) ? home : ZSHC_MAX_ENTRIES;
    uint32_t lfu_idx = home;
    uint32_t min_hits = 0xFFFFFFFFU;
    for (uint32_t k = 0; k < ZSHC_MAX_ENTRIES; ++k) {
        uint32_t i = (home + k) & (ZSHC_MAX_ENTRIES - 1U);
        struct zshc_entry *e = &tbl->slots[i];
        if (e->valid) {
            if (e->hash64 == hash64 && e->target_isa == target_isa && e->stage == stage) {
                e->hits++;
                tbl->cache_hits++;
                tbl->compile_us_saved += e->compile_us;
                return 1; /* HIT: zero stutter */
            }
            if (e->hits < min_hits) {
                min_hits = e->hits;
                lfu_idx = i;
            }
        } else if (free_idx == ZSHC_MAX_ENTRIES) {
            free_idx = i;
        }
    }

    /* MISS: insert into free slot or evict least-used entry. */
    uint32_t idx = (free_idx < ZSHC_MAX_ENTRIES) ? free_idx : lfu_idx;
    if (free_idx == ZSHC_MAX_ENTRIES) {
        tbl->evictions++;
    } else {
        tbl->count++;
    }
    tbl->slots[idx].hash64 = hash64;
    tbl->slots[idx].bytecode_len = bytecode_len;
    tbl->slots[idx].compile_us = compile_us;
    tbl->slots[idx].hits = 1U;
    tbl->slots[idx].target_isa = target_isa;
    tbl->slots[idx].stage = stage;
    tbl->slots[idx].valid = 1U;
    tbl->cache_misses++;
    return 0;
}

int zshc_precompile_defaults(struct zshc_table *tbl, uint16_t target_isa) {
    if (!tbl) return -1;
    static const uint8_t s0[] = "zero_vertex_passthru";
    static const uint8_t s1[] = "zero_pixel_xrgb_lut";
    static const uint8_t s2[] = "zero_blit_alpha_q8";
    static const uint8_t s3[] = "zero_yuv420_to_xrgb";
    static const uint8_t s4[] = "zero_cas_5tap_sharp";
    static const struct { const uint8_t *p; uint32_t n; uint8_t st; uint32_t us; uint32_t blen; } defs[5] = {
        { s0, sizeof(s0) - 1U, ZSHC_STAGE_VERTEX,     1200U, 256U },
        { s1, sizeof(s1) - 1U, ZSHC_STAGE_PIXEL,      2400U, 512U },
        { s2, sizeof(s2) - 1U, ZSHC_STAGE_BLIT,        950U, 192U },
        { s3, sizeof(s3) - 1U, ZSHC_STAGE_YUV_TO_RGB, 3100U, 640U },
        { s4, sizeof(s4) - 1U, ZSHC_STAGE_CAS_SHARP,  1850U, 384U },
    };
    int added = 0;
    for (int i = 0; i < 5; ++i) {
        int rc = zshc_lookup_or_compile(tbl, zshc_hash64(defs[i].p, defs[i].n),
                                        target_isa, defs[i].st, defs[i].blen, defs[i].us);
        if (rc == 0) {
            tbl->precompiled++;
            added++;
        }
    }
    return added;
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int zshc_serialize(const struct zshc_table *tbl, uint8_t *out, uint32_t cap,
                   uint32_t *out_len) {
    if (!tbl || !out || cap < ZSHC_BLOB_SIZE)
        return -1;
    put_u32(out + 0, ZSHC_BLOB_MAGIC);
    put_u32(out + 4, ZSHC_BLOB_VERSION);
    put_u32(out + 8, tbl->count);
    put_u32(out + 12, tbl->precompiled);
    uint32_t off = 16U;
    for (uint32_t i = 0; i < ZSHC_MAX_ENTRIES; ++i) {
        const struct zshc_entry *e = &tbl->slots[i];
        put_u32(out + off + 0,  (uint32_t)(e->hash64 & 0xFFFFFFFFULL));
        put_u32(out + off + 4,  (uint32_t)(e->hash64 >> 32));
        put_u32(out + off + 8,  e->bytecode_len);
        put_u32(out + off + 12, e->compile_us);
        put_u32(out + off + 16, e->hits);
        put_u32(out + off + 20, (uint32_t)e->target_isa | ((uint32_t)e->stage << 16) | ((uint32_t)e->valid << 24));
        off += 24U;
    }
    put_u32(out + off, zps_fnv32(out, off));
    if (out_len) *out_len = off + 4U;
    return 0;
}

int zshc_deserialize(struct zshc_table *tbl, const uint8_t *buf, uint32_t len) {
    if (!tbl || !buf || len != ZSHC_BLOB_SIZE)
        return -1;
    if (get_u32(buf + 0) != ZSHC_BLOB_MAGIC || get_u32(buf + 4) != ZSHC_BLOB_VERSION)
        return -2;
    uint32_t body_len = ZSHC_BLOB_SIZE - 4U;
    if (get_u32(buf + body_len) != zps_fnv32(buf, body_len))
        return -3; /* checksum mismatch */

    zshc_init(tbl);
    tbl->precompiled = get_u32(buf + 12);
    uint32_t off = 16U;
    uint32_t cnt = 0U;
    for (uint32_t i = 0; i < ZSHC_MAX_ENTRIES; ++i) {
        uint64_t lo = get_u32(buf + off + 0);
        uint64_t hi = get_u32(buf + off + 4);
        uint32_t packed = get_u32(buf + off + 20);
        tbl->slots[i].hash64 = lo | (hi << 32);
        tbl->slots[i].bytecode_len = get_u32(buf + off + 8);
        tbl->slots[i].compile_us = get_u32(buf + off + 12);
        tbl->slots[i].hits = get_u32(buf + off + 16);
        tbl->slots[i].target_isa = (uint16_t)(packed & 0xFFFFU);
        tbl->slots[i].stage = (uint8_t)((packed >> 16) & 0xFFU);
        tbl->slots[i].valid = (uint8_t)((packed >> 24) & 0xFFU);
        if (tbl->slots[i].valid) cnt++;
        off += 24U;
    }
    tbl->count = cnt;
    return 0;
}

/* ============================================================================
 * #8 ZeroHeadless (GUI-off compute mode + virtual display descriptor)
 * ============================================================================ */

void zheadless_init(struct zheadless_ctx *ctx, uint32_t base_desktop_ram_mb) {
    if (!ctx) return;
    ctx->mode = ZHL_MODE_DESKTOP_GUI;
    ctx->prev_mode = ZHL_MODE_DESKTOP_GUI;
    ctx->gui_suspended = 0U;
    ctx->reserved = 0U;
    ctx->vfb_width = 1366U;
    ctx->vfb_height = 768U;
    ctx->vfb_stride_bytes = 1366U * 4U;
    ctx->target_gui_fps = 60U;
    ctx->reclaimed_ram_mb = 0U;
    ctx->base_desktop_ram_mb = (base_desktop_ram_mb > 0U) ? base_desktop_ram_mb : 185U;
    ctx->dirty_frames = 0U;
    ctx->last_frame_fnv = 0U;
}

int zheadless_enter(struct zheadless_ctx *ctx, enum zhl_mode mode,
                    uint16_t vfb_w, uint16_t vfb_h) {
    if (!ctx || (uint32_t)mode > (uint32_t)ZHL_MODE_HEADLESS_COMPUTE)
        return -1;
    if (vfb_w < 320U || vfb_h < 200U || vfb_w > 3840U || vfb_h > 2160U)
        return -2;

    ctx->prev_mode = ctx->mode;
    ctx->mode = (uint8_t)mode;
    ctx->vfb_width = vfb_w;
    ctx->vfb_height = vfb_h;
    ctx->vfb_stride_bytes = (uint32_t)vfb_w * 4U;

    if (mode == ZHL_MODE_HEADLESS_COMPUTE) {
        ctx->gui_suspended = 1U;
        ctx->target_gui_fps = 0U;
        ctx->reclaimed_ram_mb = (ctx->base_desktop_ram_mb > 52U)
                              ? (ctx->base_desktop_ram_mb - 52U) : 0U;
    } else if (mode == ZHL_MODE_VIRTUAL_FB_ONLY) {
        ctx->gui_suspended = 1U;
        ctx->target_gui_fps = 0U;
        ctx->reclaimed_ram_mb = (ctx->base_desktop_ram_mb > 84U)
                              ? (ctx->base_desktop_ram_mb - 84U) : 0U;
    } else {
        ctx->gui_suspended = 0U;
        ctx->target_gui_fps = 60U;
        ctx->reclaimed_ram_mb = 0U;
    }
    return 0;
}

int zheadless_exit_to_gui(struct zheadless_ctx *ctx) {
    if (!ctx) return -1;
    ctx->mode = ZHL_MODE_DESKTOP_GUI;
    ctx->gui_suspended = 0U;
    ctx->target_gui_fps = 60U;
    ctx->reclaimed_ram_mb = 0U;
    return 0;
}

int zheadless_submit_vfb_frame(struct zheadless_ctx *ctx,
                               const uint32_t *pixels, uint32_t pixel_count) {
    if (!ctx || !pixels || pixel_count == 0U)
        return -1;
    ctx->last_frame_fnv = zps_fnv32((const uint8_t *)pixels, pixel_count * 4U);
    ctx->dirty_frames++;
    return 0;
}

/* ============================================================================
 * ZeroRAM-2X (2 GB DDR3 Compression & OOM Pressure Guard)
 * ============================================================================ */

void zram2x_init(struct zram2x_stats *st, uint32_t total_ram_mb) {
    if (!st) return;
    st->total_ram_mb = (total_ram_mb > 0U) ? total_ram_mb : 2048U;
    st->free_ram_mb = st->total_ram_mb;
    st->compressed_in_bytes = 0U;
    st->compressed_out_bytes = 0U;
    st->pressure_level = ZRAM_PRESS_NORMAL;
    st->reserved[0] = st->reserved[1] = st->reserved[2] = 0U;
}

enum zram_pressure zram2x_eval_pressure(struct zram2x_stats *st, uint32_t free_ram_mb) {
    if (!st) return ZRAM_PRESS_CRITICAL;
    st->free_ram_mb = free_ram_mb;
    uint32_t pct = (free_ram_mb * 100U) / st->total_ram_mb;
    enum zram_pressure p = (pct < 8U)  ? ZRAM_PRESS_CRITICAL :
                           (pct < 20U) ? ZRAM_PRESS_COMPRESS :
                           (pct < 35U) ? ZRAM_PRESS_TRIM : ZRAM_PRESS_NORMAL;
    st->pressure_level = (uint8_t)p;
    return p;
}

uint32_t zram2x_rle_compress(const uint32_t *in_words, uint32_t word_cnt,
                             uint32_t *out_words, uint32_t out_cap_words,
                             struct zram2x_stats *st) {
    if (!in_words || !out_words || word_cnt == 0U || out_cap_words < 2U)
        return 0U;
    uint32_t oi = 0U, i = 0U;
    while (i < word_cnt) {
        if (oi + 2U > out_cap_words)
            return 0U; /* would expand -> abort cleanly */
        uint32_t val = in_words[i];
        uint32_t j = i + 1U;
        while (j < word_cnt && in_words[j] == val)
            ++j;
        uint32_t run = j - i;
        out_words[oi++] = run;
        out_words[oi++] = val;
        i = j;
    }
    if (st) {
        st->compressed_in_bytes += word_cnt * 4U;
        st->compressed_out_bytes += oi * 4U;
    }
    return oi;
}

uint32_t zram2x_rle_decompress(const uint32_t *in_words, uint32_t in_word_cnt,
                               uint32_t *out_words, uint32_t out_cap_words) {
    if (!in_words || !out_words || (in_word_cnt & 1U))
        return 0U;
    uint32_t oi = 0U;
    for (uint32_t i = 0; i < in_word_cnt; i += 2U) {
        uint32_t run = in_words[i];
        uint32_t val = in_words[i + 1U];
        if (oi + run > out_cap_words)
            return 0U;
        for (uint32_t k = 0; k < run; ++k)
            out_words[oi++] = val;
    }
    return oi;
}

/* ============================================================================
 * ZeroFastBoot (Stage Timer & Hot Preload Budget)
 * ============================================================================ */

void zfastboot_init(struct zfastboot_log *log, uint32_t target_ms) {
    if (!log) return;
    for (uint32_t i = 0; i < ZFB_MAX_STAGES; ++i)
        log->stage_ms[i] = 0U;
    log->count = 0U;
    log->total_ms = 0U;
    log->target_ms = (target_ms > 0U) ? target_ms : 8000U;
    log->within_budget = 1U;
    log->hot_preloads = 0U;
    log->reserved = 0U;
}

int zfastboot_record_stage(struct zfastboot_log *log, uint32_t duration_ms, uint8_t is_preload) {
    if (!log || log->count >= ZFB_MAX_STAGES)
        return -1;
    log->stage_ms[log->count++] = duration_ms;
    log->total_ms += duration_ms;
    if (is_preload) log->hot_preloads++;
    log->within_budget = (log->total_ms <= log->target_ms) ? 1U : 0U;
    return 0;
}

/* ============================================================================
 * ZeroGameHUD (Rolling Frame-Time Ring & Live Telemetry Snapshot)
 * ============================================================================ */

void zgame_hud_init(struct zgame_hud *hud) {
    if (!hud) return;
    for (uint32_t i = 0; i < ZGHUD_RING_LEN; ++i)
        hud->frametime_us[i] = 16667U;
    hud->ring_idx = 0U;
    hud->ring_count = 0U;
    hud->cpu_temp_c = 52U;
    hud->fan_pct = 45U;
    hud->ram_free_mb = 1520U;
    hud->charge_cap_pct = 80U;
    hud->battery_pct = 74U;
    hud->sata_gbps_x10 = 30U;
    hud->fg_active = 0U;
    hud->headless_active = 0U;
    hud->shader_hits = 0U;
    hud->avg_fps_x10 = 600U;
    hud->p99_frametime_us = 16667U;
}

void zgame_hud_push_frame(struct zgame_hud *hud, uint32_t frametime_us) {
    if (!hud || frametime_us == 0U) return;
    hud->frametime_us[hud->ring_idx] = frametime_us;
    hud->ring_idx = (uint8_t)((hud->ring_idx + 1U) & (ZGHUD_RING_LEN - 1U));
    if (hud->ring_count < ZGHUD_RING_LEN)
        hud->ring_count++;

    uint64_t sum = 0ULL;
    uint32_t max_ft = 0U;
    for (uint8_t i = 0; i < hud->ring_count; ++i) {
        uint32_t v = hud->frametime_us[i];
        sum += v;
        if (v > max_ft) max_ft = v;
    }
    uint32_t avg_ft = (uint32_t)(sum / hud->ring_count);
    hud->avg_fps_x10 = (avg_ft > 0U) ? (uint32_t)(10000000ULL / avg_ft) : 0U;
    hud->p99_frametime_us = max_ft;
}
