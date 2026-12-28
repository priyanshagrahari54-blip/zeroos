#include "zwin_edge_core.h"

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

static uint32_t zedge_ctz64(uint64_t v)
{
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long idx = 0UL;
#if defined(_M_X64) || defined(_M_ARM64)
    return _BitScanForward64(&idx, v) ? (uint32_t)idx : 64U;
#else
    if ((uint32_t)v != 0U) {
        return _BitScanForward(&idx, (uint32_t)v) ? (uint32_t)idx : 64U;
    }
    return _BitScanForward(&idx, (uint32_t)(v >> 32)) ? ((uint32_t)idx + 32U) : 64U;
#endif
#elif defined(__GNUC__) || defined(__clang__)
    return (uint32_t)__builtin_ctzll(v);
#else
    uint32_t n = 0U;
    if (v == 0ULL) return 64U;
    while ((v & 1ULL) == 0ULL) { v >>= 1U; n++; }
    return n;
#endif
}

/* ============================================================================
 * ZeroOS Win-Edge Unified Core — Implementation (freestanding, zero-FP/SIMD)
 * ============================================================================ */

static uint64_t abs_diff_u64(uint64_t a, uint64_t b)
{
    return (a >= b) ? (a - b) : (b - a);
}

static uint32_t hash_tile_row_fast64(uint32_t h, const uint32_t *row, uint32_t w)
{
    uint32_t i = 0U;
    uint64_t a = (uint64_t)h;
    uint64_t b = 0x9E3779B97F4A7C15ULL;

    /* 4-pixel (16-byte) parallel 64-bit mix breaks FNV-1a's serial mul chain. */
    if (((uintptr_t)row & 7U) == 0U) {
        const uint64_t *r64 = (const uint64_t *)row;
        uint32_t q = w >> 1;
        while (i + 3U < q) {
            a ^= r64[i] + r64[i + 2U];
            b ^= r64[i + 1U] + r64[i + 3U];
            a = (a << 13) | (a >> 51);
            b = (b << 17) | (b >> 47);
            i += 4U;
        }
        while (i < q) {
            a ^= r64[i];
            a = (a << 13) | (a >> 51);
            ++i;
        }
        i = q << 1;
    }
    for (; i < w; ++i) {
        b ^= (uint64_t)row[i];
        b = (b << 7) | (b >> 57);
    }
    a ^= b * 0xBF58476D1CE4E5B9ULL;
    return (uint32_t)(a ^ (a >> 32));
}

static void copy_row_u32_fast(uint32_t *dst, const uint32_t *src, uint32_t w)
{
    uint32_t i = 0U;
    /* 64-bit dual-pixel copy when aligned, matching P6100 store throughput. */
    if (((((uintptr_t)dst | (uintptr_t)src) & 7U) == 0U)) {
        uint64_t *d64 = (uint64_t *)dst;
        const uint64_t *s64 = (const uint64_t *)src;
        uint32_t pairs = w >> 1;
        for (uint32_t p = 0U; p < pairs; ++p) {
            d64[p] = s64[p];
        }
        i = pairs << 1;
    }
    for (; i < w; ++i) {
        dst[i] = src[i];
    }
}

/* ---- 1. zsched ---- */

void zsched_init(struct zsched_ctx *sc, uint8_t age_threshold_ticks)
{
    uint32_t i;
    if (!sc) {
        return;
    }
    for (i = 0U; i < ZSCHED_NUM_CLASSES; ++i) {
        sc->ready_mask[i] = 0ULL;
    }
    for (i = 0U; i < ZSCHED_MAX_THREADS; ++i) {
        sc->wait_ticks[i] = 0U;
        sc->base_class[i] = (uint8_t)ZSCHED_QOS_NORMAL;
    }
    sc->ui_deadline_active = 0U;
    sc->age_threshold_ticks = (age_threshold_ticks == 0U) ? 8U : age_threshold_ticks;
    sc->reserved = 0U;
    sc->picks_rt = 0U;
    sc->picks_ui = 0U;
    sc->picks_normal = 0U;
    sc->picks_bg = 0U;
    sc->bg_deferred = 0U;
}

int zsched_enqueue(struct zsched_ctx *sc, uint8_t tid, enum zsched_qos qos)
{
    uint32_t c;
    uint64_t bit;
    if (!sc || tid >= ZSCHED_MAX_THREADS || (uint32_t)qos >= ZSCHED_NUM_CLASSES) {
        return -1;
    }
    bit = 1ULL << tid;
    for (c = 0U; c < ZSCHED_NUM_CLASSES; ++c) {
        sc->ready_mask[c] &= ~bit;
    }
    sc->base_class[tid] = (uint8_t)qos;
    sc->wait_ticks[tid] = 0U;
    sc->ready_mask[(uint32_t)qos] |= bit;
    return 0;
}

int zsched_dequeue(struct zsched_ctx *sc, uint8_t tid)
{
    uint32_t c;
    uint64_t bit;
    if (!sc || tid >= ZSCHED_MAX_THREADS) {
        return -1;
    }
    bit = 1ULL << tid;
    for (c = 0U; c < ZSCHED_NUM_CLASSES; ++c) {
        sc->ready_mask[c] &= ~bit;
    }
    sc->wait_ticks[tid] = 0U;
    return 0;
}

void zsched_set_ui_deadline(struct zsched_ctx *sc, uint8_t active)
{
    if (!sc) {
        return;
    }
    sc->ui_deadline_active = active ? 1U : 0U;
}

void zsched_tick_age(struct zsched_ctx *sc)
{
    uint32_t c;
    if (!sc) {
        return;
    }
    /* Promote starving threads one QoS tier up when wait_ticks reaches threshold. */
    for (c = 1U; c < ZSCHED_NUM_CLASSES; ++c) {
        uint64_t mask = sc->ready_mask[c];
        while (mask != 0ULL) {
            uint8_t tid = (uint8_t)zedge_ctz64(mask);
            uint64_t bit = 1ULL << tid;
            mask &= ~bit;
            if (sc->wait_ticks[tid] < 65535U) {
                sc->wait_ticks[tid]++;
            }
            if (sc->wait_ticks[tid] >= sc->age_threshold_ticks) {
                sc->ready_mask[c] &= ~bit;
                sc->ready_mask[c - 1U] |= bit;
                sc->wait_ticks[tid] = 0U;
            }
        }
    }
}

int zsched_pick_next(struct zsched_ctx *sc)
{
    uint32_t c;
    if (!sc) {
        return -1;
    }
    for (c = 0U; c < ZSCHED_NUM_CLASSES; ++c) {
        uint64_t mask = sc->ready_mask[c];
        if (mask == 0ULL) {
            continue;
        }
        /* Interactive deadline shield: never let idle background preempt UI/audio. */
        if (c == (uint32_t)ZSCHED_QOS_BG_IDLE && sc->ui_deadline_active) {
            sc->bg_deferred++;
            return -1;
        }
        {
            uint8_t tid = (uint8_t)zedge_ctz64(mask);
            sc->wait_ticks[tid] = 0U;
            switch (c) {
            case ZSCHED_QOS_RT_AUDIO_INPUT: sc->picks_rt++; break;
            case ZSCHED_QOS_INTERACTIVE_UI: sc->picks_ui++; break;
            case ZSCHED_QOS_NORMAL:         sc->picks_normal++; break;
            default:                        sc->picks_bg++; break;
            }
            return (int)tid;
        }
    }
    return -1;
}

/* ---- 2. ziops ---- */

void ziops_init(struct ziops_queue *q, uint64_t start_lba)
{
    uint32_t i;
    if (!q) {
        return;
    }
    for (i = 0U; i < ZIOPS_MAX_REQS; ++i) {
        q->slots[i].lba = 0ULL;
        q->slots[i].sectors = 0U;
        q->slots[i].tag = 0U;
        q->slots[i].is_write = 0U;
        q->slots[i].valid = 0U;
        q->slots[i].reserved = 0U;
    }
    q->head_lba = start_lba;
    q->fifo_last_lba = start_lba;
    q->raw_seek_sectors = 0ULL;
    q->sched_seek_sectors = 0ULL;
    q->count = 0U;
    q->merges = 0U;
    q->served = 0U;
}

int ziops_submit(struct ziops_queue *q, uint64_t lba, uint32_t sectors,
                 uint8_t is_write, uint32_t tag)
{
    uint32_t i;
    int free_idx = -1;
    uint8_t w = is_write ? 1U : 0U;
    if (!q || sectors == 0U || sectors > ZIOPS_MAX_MERGE_SEC) {
        return -1;
    }
    /* Account naive FIFO seek baseline on arrival order. */
    q->raw_seek_sectors += abs_diff_u64(lba, q->fifo_last_lba);
    q->fifo_last_lba = lba + (uint64_t)sectors;

    /* Pass 1: coalesce with an adjacent same-direction request if possible. */
    for (i = 0U; i < ZIOPS_MAX_REQS; ++i) {
        struct ziops_req *r = &q->slots[i];
        if (!r->valid) {
            if (free_idx < 0) {
                free_idx = (int)i;
            }
            continue;
        }
        if (r->is_write != w) {
            continue;
        }
        if (r->lba + (uint64_t)r->sectors == lba &&
            r->sectors + sectors <= ZIOPS_MAX_MERGE_SEC) {
            r->sectors += sectors;
            q->merges++;
            return 1;
        }
        if (lba + (uint64_t)sectors == r->lba &&
            r->sectors + sectors <= ZIOPS_MAX_MERGE_SEC) {
            r->lba = lba;
            r->sectors += sectors;
            r->tag = tag;
            q->merges++;
            return 1;
        }
    }

    if (free_idx < 0) {
        return -1;
    }
    q->slots[free_idx].lba = lba;
    q->slots[free_idx].sectors = sectors;
    q->slots[free_idx].tag = tag;
    q->slots[free_idx].is_write = w;
    q->slots[free_idx].valid = 1U;
    q->count++;
    return 0;
}

int ziops_pop_next(struct ziops_queue *q, struct ziops_req *out)
{
    uint32_t i;
    int best_up = -1;
    uint64_t best_up_lba = 0ULL;
    int best_low = -1;
    uint64_t best_low_lba = 0ULL;
    int pick;

    if (!q || !out || q->count == 0U) {
        return -1;
    }
    /* C-LOOK: prefer lowest LBA >= head_lba; otherwise wrap to global lowest. */
    for (i = 0U; i < ZIOPS_MAX_REQS; ++i) {
        const struct ziops_req *r = &q->slots[i];
        if (!r->valid) {
            continue;
        }
        if (r->lba >= q->head_lba) {
            if (best_up < 0 || r->lba < best_up_lba) {
                best_up = (int)i;
                best_up_lba = r->lba;
            }
        }
        if (best_low < 0 || r->lba < best_low_lba) {
            best_low = (int)i;
            best_low_lba = r->lba;
        }
    }
    pick = (best_up >= 0) ? best_up : best_low;
    if (pick < 0) {
        return -1;
    }
    *out = q->slots[pick];
    q->sched_seek_sectors += abs_diff_u64(out->lba, q->head_lba);
    q->head_lba = out->lba + (uint64_t)out->sectors;
    q->slots[pick].valid = 0U;
    q->count--;
    q->served++;
    return 0;
}

uint32_t ziops_seek_saved_pct(const struct ziops_queue *q)
{
    if (!q || q->raw_seek_sectors == 0ULL) {
        return 0U;
    }
    if (q->sched_seek_sectors >= q->raw_seek_sectors) {
        return 0U;
    }
    return (uint32_t)(((q->raw_seek_sectors - q->sched_seek_sectors) * 100ULL) /
                      q->raw_seek_sectors);
}

/* ---- 3. zcomp ---- */

void zcomp_init(struct zcomp_state *cs)
{
    uint32_t i;
    if (!cs) {
        return;
    }
    for (i = 0U; i < ZCOMP_MAX_TILES; ++i) {
        cs->tile_hashes[i] = 0U;
    }
    cs->primed = 0U;
    cs->reserved[0] = 0U;
    cs->reserved[1] = 0U;
    cs->reserved[2] = 0U;
    cs->tiles_dirty_last = 0U;
    cs->tiles_skipped_last = 0U;
    cs->bytes_copied_total = 0ULL;
    cs->bytes_saved_total = 0ULL;
}

int zcomp_present_dirty(struct zcomp_state *cs,
                        uint32_t *dst_fb, uint32_t dst_stride_px,
                        const uint32_t *src_fb, uint32_t src_stride_px,
                        uint32_t width, uint32_t height)
{
    uint32_t ty, tx;
    uint32_t dirty = 0U;
    uint32_t skipped = 0U;

    if (!cs || !dst_fb || !src_fb || width == 0U || height == 0U ||
        dst_stride_px < width || src_stride_px < width) {
        return -1;
    }

    for (ty = 0U; ty < ZCOMP_GRID_H; ++ty) {
        uint32_t y0 = (ty * height) / ZCOMP_GRID_H;
        uint32_t y1 = ((ty + 1U) * height) / ZCOMP_GRID_H;
        if (y1 <= y0) {
            continue;
        }
        for (tx = 0U; tx < ZCOMP_GRID_W; ++tx) {
            uint32_t x0 = (tx * width) / ZCOMP_GRID_W;
            uint32_t x1 = ((tx + 1U) * width) / ZCOMP_GRID_W;
            uint32_t tw, th, h = 2166136261U, y;
            uint32_t idx = ty * ZCOMP_GRID_W + tx;
            uint64_t tile_bytes;
            if (x1 <= x0) {
                continue;
            }
            tw = x1 - x0;
            th = y1 - y0;
            tile_bytes = (uint64_t)tw * (uint64_t)th * 4ULL;

            for (y = y0; y < y1; ++y) {
                const uint32_t *srow = src_fb + (uint64_t)y * src_stride_px + x0;
                h = hash_tile_row_fast64(h, srow, tw);
            }

            if (cs->primed && cs->tile_hashes[idx] == h) {
                skipped++;
                cs->bytes_saved_total += tile_bytes;
                continue;
            }

            cs->tile_hashes[idx] = h;
            for (y = y0; y < y1; ++y) {
                uint32_t *drow = dst_fb + (uint64_t)y * dst_stride_px + x0;
                const uint32_t *srow = src_fb + (uint64_t)y * src_stride_px + x0;
                copy_row_u32_fast(drow, srow, tw);
            }
            dirty++;
            cs->bytes_copied_total += tile_bytes;
        }
    }

    cs->primed = 1U;
    cs->tiles_dirty_last = dirty;
    cs->tiles_skipped_last = skipped;
    return (int)dirty;
}

int zcomp_present_z3d_rect(uint32_t *scanout, uint32_t scan_stride_px,
                           uint32_t scan_w, uint32_t scan_h,
                           const struct z3d_fb *zfb,
                           int32_t dst_x, int32_t dst_y,
                           uint8_t use_colorkey, uint32_t colorkey_xrgb)
{
    int32_t sx0 = 0, sy0 = 0;
    int32_t dx0 = dst_x, dy0 = dst_y;
    int32_t copy_w, copy_h, y;
    uint32_t pixels_written = 0U;

    if (!scanout || !zfb || !zfb->color || scan_stride_px < scan_w ||
        zfb->stride_px < zfb->width || zfb->width == 0U || zfb->height == 0U) {
        return -1;
    }

    copy_w = (int32_t)zfb->width;
    copy_h = (int32_t)zfb->height;
    if (dx0 < 0) { sx0 = -dx0; copy_w += dx0; dx0 = 0; }
    if (dy0 < 0) { sy0 = -dy0; copy_h += dy0; dy0 = 0; }
    if (dx0 + copy_w > (int32_t)scan_w) { copy_w = (int32_t)scan_w - dx0; }
    if (dy0 + copy_h > (int32_t)scan_h) { copy_h = (int32_t)scan_h - dy0; }
    if (copy_w <= 0 || copy_h <= 0) {
        return 0;
    }

    for (y = 0; y < copy_h; ++y) {
        uint32_t *drow = scanout + (uint64_t)(dy0 + y) * scan_stride_px + (uint32_t)dx0;
        const uint32_t *srow = zfb->color + (uint64_t)(sy0 + y) * zfb->stride_px + (uint32_t)sx0;
        if (!use_colorkey) {
            copy_row_u32_fast(drow, srow, (uint32_t)copy_w);
            pixels_written += (uint32_t)copy_w;
        } else {
            int32_t x;
            for (x = 0; x < copy_w; ++x) {
                uint32_t px = srow[x];
                if (px != colorkey_xrgb) {
                    drow[x] = px;
                    pixels_written++;
                }
            }
        }
    }
    return (int)pixels_written;
}

/* ---- 4. zslab ---- */

int zslab_init(struct zslab_pool *pool, void *backing_mem,
               uint32_t block_size, uint32_t capacity)
{
    if (!pool || !backing_mem || block_size == 0U ||
        capacity == 0U || capacity > ZSLAB_MAX_SLOTS) {
        return -1;
    }
    pool->base = (uint8_t *)backing_mem;
    pool->block_size = block_size;
    pool->capacity = capacity;
    pool->used_mask = 0ULL;
    pool->live_count = 0U;
    pool->peak_count = 0U;
    pool->alloc_ops = 0U;
    pool->free_ops = 0U;
    pool->bad_free_rejected = 0U;
    return 0;
}

void *zslab_alloc(struct zslab_pool *pool)
{
    uint64_t avail_mask, free_bits;
    uint32_t idx;
    if (!pool || !pool->base) {
        return (void *)0;
    }
    avail_mask = (pool->capacity == 64U)
                     ? ~0ULL
                     : ((1ULL << pool->capacity) - 1ULL);
    free_bits = (~pool->used_mask) & avail_mask;
    if (free_bits == 0ULL) {
        return (void *)0;
    }
    idx = zedge_ctz64(free_bits);
    pool->used_mask |= (1ULL << idx);
    pool->live_count++;
    if (pool->live_count > pool->peak_count) {
        pool->peak_count = pool->live_count;
    }
    pool->alloc_ops++;
    return pool->base + (uint64_t)idx * pool->block_size;
}

int zslab_free(struct zslab_pool *pool, void *ptr)
{
    uintptr_t p, base, off, span;
    uint32_t idx;
    uint64_t bit;
    if (!pool || !pool->base || !ptr) {
        if (pool) {
            pool->bad_free_rejected++;
        }
        return -1;
    }
    p = (uintptr_t)ptr;
    base = (uintptr_t)pool->base;
    span = (uintptr_t)pool->block_size * (uintptr_t)pool->capacity;
    if (p < base || p >= base + span) {
        pool->bad_free_rejected++;
        return -1;
    }
    off = p - base;
    if ((off % pool->block_size) != 0U) {
        pool->bad_free_rejected++;
        return -1;
    }
    idx = (uint32_t)(off / pool->block_size);
    bit = 1ULL << idx;
    if ((pool->used_mask & bit) == 0ULL) {
        pool->bad_free_rejected++;
        return -1;
    }
    pool->used_mask &= ~bit;
    pool->live_count--;
    pool->free_ops++;
    return 0;
}

/* ---- 5. zinstant ---- */

void zinstant_init(struct zinstant_ctx *ctx, uint32_t total_ram_mb)
{
    if (!ctx) {
        return;
    }
    ctx->total_ram_mb = total_ram_mb;
    ctx->idle_cap_mb = ZWIN_ZEROOS_IDLE_CAP_MB;
    ctx->bg_tasks_blocked = 0U;
    ctx->bg_tasks_allowed = 0U;
    ctx->trim_passes = 0U;
    ctx->kb_reclaimed_total = 0U;
    ctx->mode = (uint8_t)ZINSTANT_MODE_BALANCED;
    ctx->active_3d = 0U;
    ctx->reserved = 0U;
}

void zinstant_set_mode(struct zinstant_ctx *ctx, enum zinstant_mode mode,
                       uint8_t active_3d)
{
    if (!ctx || (uint32_t)mode > (uint32_t)ZINSTANT_MODE_LOW_MEM) {
        return;
    }
    ctx->mode = (uint8_t)mode;
    ctx->active_3d = active_3d ? 1U : 0U;
}

int zinstant_bg_allowed(struct zinstant_ctx *ctx, uint32_t free_ram_mb,
                        uint8_t is_essential)
{
    if (!ctx) {
        return 0;
    }
    if (is_essential) {
        ctx->bg_tasks_allowed++;
        return 1;
    }
    if (ctx->active_3d ||
        ctx->mode == (uint8_t)ZINSTANT_MODE_GAMING ||
        ctx->mode == (uint8_t)ZINSTANT_MODE_BATTERY_SAVER ||
        ctx->mode == (uint8_t)ZINSTANT_MODE_LOW_MEM ||
        free_ram_mb < 384U) {
        ctx->bg_tasks_blocked++;
        return 0;
    }
    ctx->bg_tasks_allowed++;
    return 1;
}

void zinstant_trim_cascade(struct zinstant_ctx *ctx,
                           uint32_t current_used_kb, uint32_t target_used_kb,
                           uint32_t bg_reclaimable_kb,
                           uint32_t cold_compressible_kb,
                           uint32_t cache_discardable_kb,
                           struct zinstant_trim_result *out)
{
    uint32_t need_kb;
    uint32_t take;
    if (!out) {
        return;
    }
    out->kb_bg_trimmed = 0U;
    out->kb_compressed = 0U;
    out->kb_cache_dropped = 0U;
    out->total_reclaimed_kb = 0U;
    out->reached_target = 1U;

    if (current_used_kb <= target_used_kb) {
        return;
    }
    need_kb = current_used_kb - target_used_kb;

    /* Tier 1: trim non-essential background services first. */
    take = (bg_reclaimable_kb < need_kb) ? bg_reclaimable_kb : need_kb;
    out->kb_bg_trimmed = take;
    need_kb -= take;

    /* Tier 2: compress cold anonymous pages in-RAM (ZeroRAM-2X, ~2:1 assumed cap). */
    if (need_kb > 0U) {
        uint32_t comp_gain = cold_compressible_kb >> 1;
        take = (comp_gain < need_kb) ? comp_gain : need_kb;
        out->kb_compressed = take;
        need_kb -= take;
    }

    /* Tier 3: drop discardable warm cache blocks cleanly. */
    if (need_kb > 0U) {
        take = (cache_discardable_kb < need_kb) ? cache_discardable_kb : need_kb;
        out->kb_cache_dropped = take;
        need_kb -= take;
    }

    out->total_reclaimed_kb = out->kb_bg_trimmed + out->kb_compressed +
                              out->kb_cache_dropped;
    out->reached_target = (need_kb == 0U) ? 1U : 0U;

    if (ctx) {
        ctx->trim_passes++;
        ctx->kb_reclaimed_total += out->total_reclaimed_kb;
    }
}

uint32_t zinstant_ram_saved_vs_mb(uint32_t zeroos_idle_mb, uint32_t ref_os_mb)
{
    return (ref_os_mb > zeroos_idle_mb) ? (ref_os_mb - zeroos_idle_mb) : 0U;
}
