#include "zdrv_turbo_core.h"
#include "zopen_d5_scratch.h"

/* ---- 1. brcmsmac-style D11 Firmware Chunk Planner + SHA-256 ---- */

int zd11_plan_fw_load(const uint8_t *img, uint32_t len, uint32_t chunk_sz,
                      struct zd11_load_plan *out)
{
    uint32_t off = 0U, n = 0U, eff_chunk;
    if (!img || !out || len < 8U) return -1;
    out->num_chunks = 0U;
    out->total_bytes = 0U;
    out->verified_magic = 0U;
    out->pad[0] = 0U; out->pad[1] = 0U; out->pad[2] = 0U;

    /* Real Broadcom open fw header starts with type/ver bytes; reject all-FF/00. */
    uint32_t m = ((uint32_t)img[0] << 24) | ((uint32_t)img[1] << 16) |
                 ((uint32_t)img[2] << 8) | (uint32_t)img[3];
    if (m == 0U || m == 0xFFFFFFFFU) return -2;

    eff_chunk = (chunk_sz < 64U) ? 64U : chunk_sz;
    eff_chunk &= ~3U; /* 32-bit D11 OBJ-DATA register alignment */
    if (eff_chunk == 0U) eff_chunk = 64U;

    while (off < len && n < ZD11_MAX_CHUNKS) {
        uint32_t take = len - off;
        if (take > eff_chunk) take = eff_chunk;
        out->chunks[n].target_addr = 0x1000U + off;
        out->chunks[n].src_off = off;
        out->chunks[n].byte_len = take;
        off += take;
        n++;
    }
    if (off != len) return -3; /* Exceeded chunk table; refuse partial load */

    zsha256_hash(img, len, out->sha256);
    out->num_chunks = n;
    out->total_bytes = len;
    out->verified_magic = 1U;
    return 0;
}

/* ---- 2. mac80211-style A-MPDU Block-Ack Reorder Window ---- */

static uint16_t seq_diff(uint16_t a, uint16_t b)
{
    return (uint16_t)((a - b) & 0x0FFFU);
}

void zampdu_init(struct zampdu_reorder *r, uint16_t start_seq)
{
    if (!r) return;
    r->head_seq = (uint16_t)(start_seq & 0x0FFFU);
    r->rx_bitmap = 0U;
    r->released = 0U;
    r->dup_dropped = 0U;
    r->ooo_dropped = 0U;
}

uint32_t zampdu_accept(struct zampdu_reorder *r, uint16_t seq)
{
    uint32_t rel = 0U;
    uint16_t d;
    if (!r) return 0U;
    d = seq_diff((uint16_t)(seq & 0x0FFFU), r->head_seq);
    if (d >= 2048U) {
        /* Behind window -> duplicate or stale */
        r->dup_dropped++;
        return 0U;
    }
    if (d >= ZAMPDU_WIN) {
        /* Ahead of window -> flush old head slots cleanly */
        uint16_t adv = (uint16_t)(d - (ZAMPDU_WIN - 1U));
        if (adv >= ZAMPDU_WIN) {
            r->rx_bitmap = 0U;
            r->head_seq = (uint16_t)((r->head_seq + adv) & 0x0FFFU);
            r->ooo_dropped++;
        } else {
            r->rx_bitmap = (uint16_t)(r->rx_bitmap >> adv);
            r->head_seq = (uint16_t)((r->head_seq + adv) & 0x0FFFU);
        }
        d = (uint16_t)(ZAMPDU_WIN - 1U);
    }
    if (r->rx_bitmap & (uint16_t)(1U << d)) {
        r->dup_dropped++;
        return 0U;
    }
    r->rx_bitmap |= (uint16_t)(1U << d);
    while (r->rx_bitmap & 1U) {
        r->rx_bitmap = (uint16_t)(r->rx_bitmap >> 1);
        r->head_seq = (uint16_t)((r->head_seq + 1U) & 0x0FFFU);
        r->released++;
        rel++;
    }
    return rel;
}

uint32_t zampdu_timeout_flush(struct zampdu_reorder *r)
{
    uint32_t rel = 0U;
    if (!r || r->rx_bitmap == 0U) return 0U;
    /* Advance to first occupied slot, then drain contiguous run. */
    while ((r->rx_bitmap & 1U) == 0U && r->rx_bitmap != 0U) {
        r->rx_bitmap = (uint16_t)(r->rx_bitmap >> 1);
        r->head_seq = (uint16_t)((r->head_seq + 1U) & 0x0FFFU);
        r->ooo_dropped++;
    }
    while (r->rx_bitmap & 1U) {
        r->rx_bitmap = (uint16_t)(r->rx_bitmap >> 1);
        r->head_seq = (uint16_t)((r->head_seq + 1U) & 0x0FFFU);
        r->released++;
        rel++;
    }
    return rel;
}

/* ---- 3. r8169-style NAPI Adaptive Coalescing + BQL Limiter ---- */

void zbql_init(struct zbql_napi *q, uint32_t min_bytes, uint32_t max_bytes)
{
    if (!q) return;
    q->inflight_bytes = 0U;
    q->min_limit = (min_bytes < 1536U) ? 1536U : min_bytes;
    q->max_limit = (max_bytes < q->min_limit) ? q->min_limit : max_bytes;
    q->limit_bytes = q->min_limit * 2U;
    if (q->limit_bytes > q->max_limit) q->limit_bytes = q->max_limit;
    q->coalesce_us = 0U;
    q->rx_pkts_window = 0U;
    q->queued_ok = 0U;
    q->throttled = 0U;
}

int zbql_can_queue(struct zbql_napi *q, uint32_t pkt_bytes)
{
    if (!q || pkt_bytes == 0U) return 0;
    if (q->inflight_bytes > 0U &&
        (pkt_bytes > q->limit_bytes || q->inflight_bytes > q->limit_bytes - pkt_bytes)) {
        q->throttled++;
        return 0;
    }
    q->inflight_bytes += pkt_bytes;
    q->queued_ok++;
    return 1;
}

void zbql_on_complete(struct zbql_napi *q, uint32_t done_bytes)
{
    if (!q) return;
    if (done_bytes >= q->inflight_bytes) {
        /* Queue drained completely -> grow limit slightly to keep pipe full */
        q->inflight_bytes = 0U;
        uint32_t next = q->limit_bytes + (q->limit_bytes >> 3);
        q->limit_bytes = (next > q->max_limit) ? q->max_limit : next;
    } else {
        /* Residual bytes still in flight -> tighten limit to cut bufferbloat */
        q->inflight_bytes -= done_bytes;
        uint32_t next = q->limit_bytes - (q->limit_bytes >> 4);
        q->limit_bytes = (next < q->min_limit) ? q->min_limit : next;
    }
}

void zbql_napi_tick(struct zbql_napi *q, uint32_t rx_pkts)
{
    if (!q) return;
    q->rx_pkts_window = rx_pkts;
    if (rx_pkts <= 4U)       q->coalesce_us = 0U;   /* Instant low-latency */
    else if (rx_pkts <= 32U) q->coalesce_us = 16U;
    else if (rx_pkts <= 96U) q->coalesce_us = 32U;
    else                     q->coalesce_us = 64U;  /* Flood batching */
}

/* ---- 4. i915/xe-style 3-Lane GPU Batch Priority Scheduler ---- */

void zgpu_sched_init(struct zgpu_sched *s)
{
    if (!s) return;
    for (uint32_t i = 0U; i < ZGPU_PRIO_COUNT; ++i) {
        s->pending[i] = 0U;
        s->age[i] = 0U;
    }
    s->next_seqno = 1U;
    s->last_done_seqno = 0U;
    s->dispatches = 0U;
}

int zgpu_sched_submit(struct zgpu_sched *s, uint8_t prio, uint32_t *out_seqno)
{
    if (!s || prio >= ZGPU_PRIO_COUNT) return -1;
    s->pending[prio]++;
    if (out_seqno) *out_seqno = s->next_seqno;
    s->next_seqno++;
    return 0;
}

int zgpu_sched_pick(struct zgpu_sched *s, uint8_t *out_prio, uint32_t *out_seqno)
{
    uint32_t pick = ZGPU_PRIO_COUNT;
    if (!s || !out_prio) return -1;

    /* Anti-starvation: promote BG/UI if waited >= 4 dispatches */
    if (s->pending[ZGPU_PRIO_BG_3D] && s->age[ZGPU_PRIO_BG_3D] >= 4U) {
        pick = ZGPU_PRIO_BG_3D;
    } else if (s->pending[ZGPU_PRIO_UI_COMP] && s->age[ZGPU_PRIO_UI_COMP] >= 4U) {
        pick = ZGPU_PRIO_UI_COMP;
    } else {
        for (uint32_t i = 0U; i < ZGPU_PRIO_COUNT; ++i) {
            if (s->pending[i]) { pick = i; break; }
        }
    }
    if (pick == ZGPU_PRIO_COUNT) return 0;

    s->pending[pick]--;
    s->age[pick] = 0U;
    for (uint32_t i = 0U; i < ZGPU_PRIO_COUNT; ++i) {
        if (i != pick && s->pending[i]) s->age[i]++;
    }
    s->last_done_seqno++;
    s->dispatches++;
    *out_prio = (uint8_t)pick;
    if (out_seqno) *out_seqno = s->last_done_seqno;
    return 1;
}

/* ---- 5. snd_hda_intel-style CORB/RIRB Verb Ring + Jack-Sense FSM ---- */

uint32_t zhda_pack_verb(uint8_t cad, uint8_t nid, uint16_t verb, uint8_t param)
{
    return ((uint32_t)(cad & 0x0FU) << 28) |
           ((uint32_t)(nid & 0x7FU) << 20) |
           ((uint32_t)(verb & 0x0FFFU) << 8) |
           (uint32_t)param;
}

void zhda_ring_init(struct zhda_verb_ring *r)
{
    if (!r) return;
    for (uint32_t i = 0U; i < ZHDA_RING_SZ; ++i) { r->corb[i] = 0U; r->rirb[i] = 0U; }
    r->wp = 0U; r->rp = 0U; r->hp_plugged = 0U; r->spk_muted = 0U;
}

int zhda_corb_push(struct zhda_verb_ring *r, uint32_t verb, uint32_t sim_resp)
{
    uint8_t next;
    if (!r) return -1;
    next = (uint8_t)((r->wp + 1U) & (ZHDA_RING_SZ - 1U));
    if (next == r->rp) return -1;
    r->corb[r->wp] = verb;
    r->rirb[r->wp] = sim_resp;
    r->wp = next;
    return 0;
}

int zhda_rirb_pop(struct zhda_verb_ring *r, uint32_t *out_resp)
{
    if (!r || !out_resp || r->rp == r->wp) return 0;
    *out_resp = r->rirb[r->rp];
    r->rp = (uint8_t)((r->rp + 1U) & (ZHDA_RING_SZ - 1U));
    return 1;
}

void zhda_on_unsol_jack(struct zhda_verb_ring *r, uint32_t unsol_resp)
{
    if (!r) return;
    /* Bit 31 of HDA Pin Sense response = Presence Detect (1 = plugged) */
    if (unsol_resp & 0x80000000U) {
        r->hp_plugged = 1U;
        r->spk_muted  = 1U;
    } else {
        r->hp_plugged = 0U;
        r->spk_muted  = 0U;
    }
}

/* ---- 6. Stride-Detecting HDD Readahead Engine ---- */

void zra_init(struct zreadahead *ra)
{
    if (!ra) return;
    ra->last_lba = 0ULL;
    ra->last_delta = 0;
    ra->window_sectors = 0U;
    ra->hits = 0U;
    ra->misses = 0U;
}

uint32_t zra_predict(struct zreadahead *ra, uint64_t lba, uint32_t sectors,
                     uint64_t *out_pref_lba)
{
    int64_t delta;
    if (!ra || sectors == 0U) return 0U;
    delta = (int64_t)lba - (int64_t)ra->last_lba;
    if ((ra->hits > 0U || ra->misses > 0U) &&
        (delta == (int64_t)sectors || (delta > 0 && delta == ra->last_delta))) {
        ra->hits++;
        ra->window_sectors = (ra->window_sectors == 0U) ? 8U :
                             (ra->window_sectors * 2U > 64U ? 64U : ra->window_sectors * 2U);
        if (out_pref_lba) *out_pref_lba = lba + (uint64_t)delta;
    } else {
        ra->misses++;
        ra->window_sectors = 0U;
        if (out_pref_lba) *out_pref_lba = 0ULL;
    }
    ra->last_lba = lba;
    ra->last_delta = delta;
    return ra->window_sectors;
}

/* ---- 7. 64-bit Word-Wide Fast Copy & XOR Parity (zero FP/SIMD) ---- */

void zmemcpy_fast64(void *dst, const void *src, uint32_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (!d || !s || bytes == 0U) return;
    while (bytes >= 8U && (((uintptr_t)d | (uintptr_t)s) & 7U) == 0U) {
        *(uint64_t *)d = *(const uint64_t *)s;
        d += 8U; s += 8U; bytes -= 8U;
    }
    while (bytes--) *d++ = *s++;
}

void zxor_parity64(uint8_t *dst_parity, const uint8_t *src, uint32_t bytes)
{
    if (!dst_parity || !src || bytes == 0U) return;
    while (bytes >= 8U && (((uintptr_t)dst_parity | (uintptr_t)src) & 7U) == 0U) {
        *(uint64_t *)dst_parity ^= *(const uint64_t *)src;
        dst_parity += 8U; src += 8U; bytes -= 8U;
    }
    while (bytes--) *dst_parity++ ^= *src++;
}
