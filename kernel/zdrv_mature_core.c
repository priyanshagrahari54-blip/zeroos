#include "zdrv_mature_core.h"

/* ---- 1. Thermal / Power / Acoustic Governor ---- */

void zgov_init(struct zgov_state *g)
{
    if (!g) return;
    g->last_temp_c = 45U;
    g->level = ZGOV_BALANCED;
    g->fan_target_pct = 35U;
    g->max_mult_cap = 15U;
    g->throttle_events = 0U;
}

uint8_t zgov_step(struct zgov_state *g, uint8_t temp_c, uint8_t load_pct,
                  int on_ac)
{
    int32_t slope;
    if (!g) return ZGOV_BALANCED;
    slope = (int32_t)temp_c - (int32_t)g->last_temp_c;
    g->last_temp_c = temp_c;

    /* Emergency thermal cutoff advisory (EC0 writes stay blocked) */
    if (temp_c >= 95U) {
        g->level = ZGOV_EMERGENCY;
        g->fan_target_pct = 100U;
        g->max_mult_cap = 7U;
        g->throttle_events++;
        return g->level;
    }
    /* Hard throttle or steep spike heading into 88C */
    if (temp_c >= 88U || (temp_c >= 83U && slope >= 4)) {
        g->level = ZGOV_THROTTLE;
        g->fan_target_pct = 90U;
        g->max_mult_cap = 9U;
        g->throttle_events++;
        return g->level;
    }
    /* Hysteresis exit from throttle only after cooling below 80C */
    if (g->level >= ZGOV_THROTTLE && temp_c > 80U) {
        return g->level;
    }
    if (!on_ac && load_pct < 55U && temp_c < 72U) {
        g->level = ZGOV_QUIET;
        g->fan_target_pct = 30U;
        g->max_mult_cap = 11U;
    } else if (load_pct >= 70U && temp_c < 80U && on_ac) {
        g->level = ZGOV_PERF;
        g->fan_target_pct = (temp_c >= 70U) ? 75U : 55U;
        g->max_mult_cap = 15U;
    } else {
        g->level = ZGOV_BALANCED;
        g->fan_target_pct = (temp_c >= 70U) ? 65U : 40U;
        g->max_mult_cap = on_ac ? 15U : 13U;
    }
    return g->level;
}

/* ---- 2. Zero-Copy Scatter-Gather DMA Coalescer ---- */

uint32_t zsg_coalesce(const uint64_t *phys_pages, uint32_t page_count,
                      uint32_t page_bytes, uint32_t max_seg_bytes,
                      struct zsg_entry *out_segs, uint32_t max_segs)
{
    uint32_t n = 0U, i;
    if (!phys_pages || !out_segs || page_count == 0U ||
        page_bytes == 0U || max_seg_bytes < page_bytes || max_segs == 0U) {
        return 0U;
    }
    for (i = 0U; i < page_count; ++i) {
        uint64_t pa = phys_pages[i];
        if (n > 0U &&
            out_segs[n - 1U].phys_addr + out_segs[n - 1U].byte_len == pa &&
            page_bytes <= max_seg_bytes - out_segs[n - 1U].byte_len) {
            out_segs[n - 1U].byte_len += page_bytes;
        } else {
            if (n >= max_segs) break;
            out_segs[n].phys_addr = pa;
            out_segs[n].byte_len = page_bytes;
            out_segs[n].flags = 0U;
            n++;
        }
    }
    if (n > 0U) out_segs[n - 1U].flags = 1U; /* End-of-chain marker */
    return n;
}

/* ---- 3. Lock-Free SPSC Event/IRQ Queue ---- */

void zspsc_init(struct zspsc_q *q)
{
    if (!q) return;
    q->head = 0U;
    q->tail = 0U;
    q->dropped = 0U;
}

int zspsc_push(struct zspsc_q *q, uint64_t ev)
{
    uint32_t next;
    if (!q) return -1;
    next = (q->head + 1U) & (ZSPSC_CAP - 1U);
    if (next == q->tail) {
        q->dropped++;
        return -1;
    }
    q->ring[q->head] = ev;
    q->head = next;
    return 0;
}

int zspsc_pop(struct zspsc_q *q, uint64_t *out_ev)
{
    if (!q || !out_ev || q->tail == q->head) return 0;
    *out_ev = q->ring[q->tail];
    q->tail = (q->tail + 1U) & (ZSPSC_CAP - 1U);
    return 1;
}

uint32_t zspsc_drain(struct zspsc_q *q, uint64_t *out_evs, uint32_t max_n)
{
    uint32_t cnt = 0U;
    if (!q || !out_evs) return 0U;
    while (cnt < max_n && q->tail != q->head) {
        out_evs[cnt++] = q->ring[q->tail];
        q->tail = (q->tail + 1U) & (ZSPSC_CAP - 1U);
    }
    return cnt;
}

/* ---- 4. Token-Bucket Fair QoS Shaper ---- */

void zqos_init(struct zqos_bucket *b, uint32_t burst_max, uint32_t refill_per_ms,
               uint64_t now_ms)
{
    if (!b) return;
    b->tokens = burst_max;
    b->burst_max = burst_max;
    b->refill_per_ms = refill_per_ms;
    b->last_ms = now_ms;
    b->passed = 0U;
    b->shaped = 0U;
}

int zqos_allow(struct zqos_bucket *b, uint32_t cost, uint64_t now_ms)
{
    if (!b) return 0;
    if (now_ms > b->last_ms) {
        uint64_t dt = now_ms - b->last_ms;
        uint64_t add;
        if (b->refill_per_ms > 0U && dt > (uint64_t)b->burst_max / (uint64_t)b->refill_per_ms) {
            add = (uint64_t)b->burst_max;
        } else {
            add = dt * (uint64_t)b->refill_per_ms;
        }
        uint64_t total = (uint64_t)b->tokens + add;
        b->tokens = (total > (uint64_t)b->burst_max) ? b->burst_max : (uint32_t)total;
        b->last_ms = now_ms;
    }
    if (b->tokens >= cost) {
        b->tokens -= cost;
        b->passed++;
        return 1;
    }
    b->shaped++;
    return 0;
}

/* ---- 5. Adaptive Frame-Pacing / Jitter Smoother ---- */

void zpace_init(struct zpace_ctx *p, uint32_t target_us)
{
    if (!p) return;
    p->target_us = (target_us == 0U) ? 16666U : target_us;
    p->ema_frame_us = p->target_us;
    p->late_frames = 0U;
    p->ontime_frames = 0U;
    p->suggest_drop = 0U;
    p->pad[0] = 0U; p->pad[1] = 0U; p->pad[2] = 0U;
}

int zpace_step(struct zpace_ctx *p, uint32_t actual_us)
{
    if (!p) return 0;
    /* 7/8 old + 1/8 new integer EMA (64-bit intermediate avoids stall overflow) */
    p->ema_frame_us = (uint32_t)((((uint64_t)p->ema_frame_us * 7ULL) + (uint64_t)actual_us) >> 3);
    if (actual_us > p->target_us + (p->target_us >> 3)) {
        p->late_frames++;
        p->suggest_drop = (p->ema_frame_us > p->target_us) ? 1U : 0U;
        return 1; /* Frame ran late */
    }
    p->ontime_frames++;
    p->suggest_drop = (p->ema_frame_us > p->target_us + (p->target_us >> 4)) ? 1U : 0U;
    return 0;
}

/* ---- 6. SWAR-64 Branchless 50/50 Dual-Pixel XRGB Blend ---- */

void zblend_xrgb50_fast64(uint32_t *dst, const uint32_t *src, uint32_t pixels)
{
    uint32_t i = 0U;
    if (!dst || !src || pixels == 0U) return;
    /* Mask clears lowest bit of each byte so >>1 never bleeds across RGB channels. */
    const uint64_t mask64 = 0x00FEFEFE00FEFEFEULL;
    const uint32_t mask32 = 0x00FEFEFEU;

    if ((((uintptr_t)dst | (uintptr_t)src) & 7U) == 0U) {
        while (i + 2U <= pixels) {
            uint64_t d = *(const uint64_t *)(dst + i);
            uint64_t s = *(const uint64_t *)(src + i);
            *(uint64_t *)(dst + i) = ((d & mask64) >> 1) + ((s & mask64) >> 1);
            i += 2U;
        }
    }
    while (i < pixels) {
        dst[i] = ((dst[i] & mask32) >> 1) + ((src[i] & mask32) >> 1);
        i++;
    }
}

/* ---- 7. Driver Watchdog + Exponential Backoff Quarantine FSM ---- */

void zwdt_init(struct zwdt_drv *w)
{
    if (!w) return;
    w->crashes = 0U;
    w->backoff_ms = 100U;
    w->retry_after_ms = 0ULL;
    w->quarantined = 0U;
    w->pad[0] = 0U; w->pad[1] = 0U; w->pad[2] = 0U;
}

uint8_t zwdt_record_fault(struct zwdt_drv *w, uint64_t now_ms)
{
    if (!w || w->quarantined) return ZWDT_QUARANTINED;
    w->crashes++;
    if (w->crashes >= ZWDT_MAX_CRASHES) {
        w->quarantined = 1U;
        return ZWDT_QUARANTINED;
    }
    w->retry_after_ms = now_ms + (uint64_t)w->backoff_ms;
    w->backoff_ms = (w->backoff_ms * 2U > 5000U) ? 5000U : (w->backoff_ms * 2U);
    return ZWDT_RESTART;
}

void zwdt_mark_healthy(struct zwdt_drv *w)
{
    if (!w) return;
    w->crashes = 0U;
    w->backoff_ms = 100U;
    w->retry_after_ms = 0ULL;
}
