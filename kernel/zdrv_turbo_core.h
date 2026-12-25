#ifndef ZEROOS_ZDRV_TURBO_CORE_H
#define ZEROOS_ZDRV_TURBO_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS 62nd Core — Open-Driver-Inspired Customized Engines & Turbo Opts
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 * Adapted strictly from open-source driver architectures & public specs
 * (NO proprietary blobs, NO copied GPL binaries, NO spoofed keys/certs):
 *
 *   1. brcmsmac-style D11 FW DMA/OBJ write planner + FIPS SHA-256 digest
 *      (reuses zsha256_hash from zopen_d5_scratch; user supplies legal blob).
 *   2. mac80211-style 802.11n A-MPDU Block-Ack reorder ring (O(1) bitmap).
 *   3. r8169-style NAPI adaptive IRQ coalescing + BQL bufferbloat limiter.
 *   4. i915/xe-style 3-lane GPU batch scheduler w/ anti-starvation aging.
 *   5. snd_hda_intel-style CORB/RIRB verb ring + CX20585 jack-sense FSM.
 *   6. Stride-detecting HDD readahead engine (ST9500325AS 5400 RPM opt).
 *   7. 64-bit word-wide fast copy & XOR parity (zero FP/SIMD).
 * ============================================================================ */

/* ---- 1. brcmsmac-style D11 Firmware Chunk Planner + SHA-256 ---- */

#define ZD11_MAX_CHUNKS 16U

struct zd11_fw_chunk {
    uint32_t target_addr;
    uint32_t src_off;
    uint32_t byte_len;
};

struct zd11_load_plan {
    uint32_t num_chunks;
    uint32_t total_bytes;
    uint8_t  sha256[32];
    uint8_t  verified_magic;
    uint8_t  pad[3];
    struct zd11_fw_chunk chunks[ZD11_MAX_CHUNKS];
};

int zd11_plan_fw_load(const uint8_t *img, uint32_t len, uint32_t chunk_sz,
                      struct zd11_load_plan *out);

/* ---- 2. mac80211-style A-MPDU Block-Ack Reorder Window (size 16) ---- */

#define ZAMPDU_WIN 16U

struct zampdu_reorder {
    uint16_t head_seq;      /* 12-bit 802.11 seq (0..4095) */
    uint16_t rx_bitmap;     /* bit i => head_seq + i received */
    uint32_t released;
    uint32_t dup_dropped;
    uint32_t ooo_dropped;
};

void     zampdu_init(struct zampdu_reorder *r, uint16_t start_seq);
uint32_t zampdu_accept(struct zampdu_reorder *r, uint16_t seq);
uint32_t zampdu_timeout_flush(struct zampdu_reorder *r);

/* ---- 3. r8169-style NAPI Adaptive Coalescing + BQL Limiter ---- */

struct zbql_napi {
    uint32_t inflight_bytes;
    uint32_t limit_bytes;
    uint32_t min_limit;
    uint32_t max_limit;
    uint32_t coalesce_us;   /* 0 = immediate low-latency, up to 64 us flood */
    uint32_t rx_pkts_window;
    uint32_t queued_ok;
    uint32_t throttled;
};

void zbql_init(struct zbql_napi *q, uint32_t min_bytes, uint32_t max_bytes);
int  zbql_can_queue(struct zbql_napi *q, uint32_t pkt_bytes);
void zbql_on_complete(struct zbql_napi *q, uint32_t done_bytes);
void zbql_napi_tick(struct zbql_napi *q, uint32_t rx_pkts);

/* ---- 4. i915/xe-style 3-Lane GPU Batch Priority Scheduler ---- */

enum zgpu_prio {
    ZGPU_PRIO_RT_DISPLAY = 0,
    ZGPU_PRIO_UI_COMP    = 1,
    ZGPU_PRIO_BG_3D      = 2,
    ZGPU_PRIO_COUNT      = 3
};

struct zgpu_sched {
    uint32_t pending[ZGPU_PRIO_COUNT];
    uint32_t age[ZGPU_PRIO_COUNT];
    uint32_t next_seqno;
    uint32_t last_done_seqno;
    uint32_t dispatches;
};

void zgpu_sched_init(struct zgpu_sched *s);
int  zgpu_sched_submit(struct zgpu_sched *s, uint8_t prio, uint32_t *out_seqno);
int  zgpu_sched_pick(struct zgpu_sched *s, uint8_t *out_prio, uint32_t *out_seqno);

/* ---- 5. snd_hda_intel-style CORB/RIRB Verb Ring + Jack-Sense FSM ---- */

#define ZHDA_RING_SZ 32U

struct zhda_verb_ring {
    uint32_t corb[ZHDA_RING_SZ];
    uint32_t rirb[ZHDA_RING_SZ];
    uint8_t  wp;
    uint8_t  rp;
    uint8_t  hp_plugged;    /* 1 = headphones plugged, speakers auto-muted */
    uint8_t  spk_muted;
};

uint32_t zhda_pack_verb(uint8_t cad, uint8_t nid, uint16_t verb, uint8_t param);
void     zhda_ring_init(struct zhda_verb_ring *r);
int      zhda_corb_push(struct zhda_verb_ring *r, uint32_t verb, uint32_t sim_resp);
int      zhda_rirb_pop(struct zhda_verb_ring *r, uint32_t *out_resp);
void     zhda_on_unsol_jack(struct zhda_verb_ring *r, uint32_t unsol_resp);

/* ---- 6. Stride-Detecting HDD Readahead Engine ---- */

struct zreadahead {
    uint64_t last_lba;
    int64_t  last_delta;
    uint32_t window_sectors; /* 0..64 */
    uint32_t hits;
    uint32_t misses;
};

void     zra_init(struct zreadahead *ra);
uint32_t zra_predict(struct zreadahead *ra, uint64_t lba, uint32_t sectors,
                     uint64_t *out_pref_lba);

/* ---- 7. 64-bit Word-Wide Fast Copy & XOR Parity (zero FP/SIMD) ---- */

void zmemcpy_fast64(void *dst, const void *src, uint32_t bytes);
void zxor_parity64(uint8_t *dst_parity, const uint8_t *src, uint32_t bytes);

#endif /* ZEROOS_ZDRV_TURBO_CORE_H */
