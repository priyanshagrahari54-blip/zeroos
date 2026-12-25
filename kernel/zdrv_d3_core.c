#include "zdrv_d3_core.h"

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static int is_pow2_u32(uint32_t x)
{
    return (x != 0U && (x & (x - 1U)) == 0U) ? 1 : 0;
}

/* ---- 1. FAT32 / exFAT Interop Core ---- */

int zfs_probe_boot_sector(const uint8_t sec[512], struct zfs_volume *out)
{
    if (!sec || !out) {
        return -1;
    }
    if (sec[510] != 0x55U || sec[511] != 0xAAU) {
        return -1;
    }

    /* Check exFAT signature "EXFAT   " at offset 3. */
    if (sec[3] == 'E' && sec[4] == 'X' && sec[5] == 'F' && sec[6] == 'A' &&
        sec[7] == 'T' && sec[8] == ' ' && sec[9] == ' ' && sec[10] == ' ') {
        uint8_t bps_shift = sec[108];
        uint8_t spc_shift = sec[109];
        uint8_t nfats = sec[110];
        if (bps_shift < 9U || bps_shift > 12U || spc_shift > 25U ||
            (bps_shift + spc_shift) > 25U || nfats == 0U) {
            return -1;
        }
        out->kind = (uint8_t)ZFS_KIND_EXFAT;
        out->num_fats = nfats;
        out->bytes_per_sec = (uint16_t)(1U << bps_shift);
        out->sec_per_clus = (1U << spc_shift);
        out->fat_start_lba = rd_le32(sec + 80);
        out->fat_sec_len = rd_le32(sec + 84);
        out->data_start_lba = rd_le32(sec + 88);
        out->cluster_count = rd_le32(sec + 92);
        out->root_clus = rd_le32(sec + 96);
        if (out->cluster_count == 0U || out->root_clus < 2U) {
            return -1;
        }
        return 0;
    }

    /* Otherwise validate FAT32 BPB. */
    {
        uint16_t bps = rd_le16(sec + 11);
        uint32_t spc = (uint32_t)sec[13];
        uint16_t rsvd = rd_le16(sec + 14);
        uint8_t  nfats = sec[16];
        uint16_t root_ents = rd_le16(sec + 17);
        uint16_t fat16 = rd_le16(sec + 22);
        uint32_t tot32 = rd_le32(sec + 32);
        uint32_t fat32 = rd_le32(sec + 36);
        uint32_t root_clus = rd_le32(sec + 44);
        uint32_t data_start, data_secs;

        if (!is_pow2_u32(bps) || bps < 512U || bps > 4096U ||
            !is_pow2_u32(spc) || rsvd == 0U || nfats == 0U ||
            root_ents != 0U || fat16 != 0U || fat32 == 0U ||
            tot32 == 0U || root_clus < 2U) {
            return -1;
        }
        data_start = (uint32_t)rsvd + (uint32_t)nfats * fat32;
        if (data_start >= tot32) {
            return -1;
        }
        data_secs = tot32 - data_start;
        out->kind = (uint8_t)ZFS_KIND_FAT32;
        out->num_fats = nfats;
        out->bytes_per_sec = bps;
        out->sec_per_clus = spc;
        out->fat_start_lba = rsvd;
        out->fat_sec_len = fat32;
        out->data_start_lba = data_start;
        out->root_clus = root_clus;
        out->cluster_count = data_secs / spc;
        if (out->cluster_count < 65525U) {
            return -1; /* Not FAT32 by Microsoft cluster-count rule */
        }
        return 0;
    }
}

int zfs_cluster_to_lba(const struct zfs_volume *vol, uint32_t clus,
                       uint64_t *lba_out)
{
    if (!vol || !lba_out || clus < 2U) {
        return -1;
    }
    if ((clus - 2U) >= vol->cluster_count) {
        return -1;
    }
    *lba_out = (uint64_t)vol->data_start_lba +
               (uint64_t)(clus - 2U) * (uint64_t)vol->sec_per_clus;
    return 0;
}

uint32_t zfs_fat32_read_entry(const uint8_t *fat_buf, uint32_t fat_bytes,
                              uint32_t clus)
{
    uint32_t off = clus * 4U;
    if (!fat_buf || off + 4U > fat_bytes || off < clus) {
        return ZFS_FAT32_EOC;
    }
    return rd_le32(fat_buf + off) & ZFS_FAT32_MASK;
}

int zfs_fat32_write_entry(uint8_t *fat_buf, uint32_t fat_bytes,
                          uint32_t clus, uint32_t val)
{
    uint32_t off = clus * 4U;
    uint32_t cur;
    if (!fat_buf || clus < 2U || off + 4U > fat_bytes || off < clus) {
        return -1;
    }
    cur = rd_le32(fat_buf + off);
    /* Preserve top 4 reserved bits per FAT32 spec. */
    wr_le32(fat_buf + off, (cur & 0xF0000000U) | (val & ZFS_FAT32_MASK));
    return 0;
}

int zfs_fat32_is_eoc(uint32_t val)
{
    return ((val & ZFS_FAT32_MASK) >= ZFS_FAT32_EOC) ? 1 : 0;
}

int zfs_fat32_walk_chain(const uint8_t *fat_buf, uint32_t fat_bytes,
                         uint32_t start_clus, uint32_t *out_chain,
                         uint32_t max_steps)
{
    uint32_t cur = start_clus;
    uint32_t n = 0U;
    if (!fat_buf || !out_chain || start_clus < 2U || max_steps == 0U) {
        return -1;
    }
    while (n < max_steps) {
        uint32_t nxt;
        /* Cycle guard against corrupted FAT loops. */
        for (uint32_t j = 0U; j < n; ++j) {
            if (out_chain[j] == cur) {
                return -1;
            }
        }
        out_chain[n++] = cur;
        nxt = zfs_fat32_read_entry(fat_buf, fat_bytes, cur);
        if (zfs_fat32_is_eoc(nxt)) {
            return (int)n;
        }
        if (nxt < 2U) {
            return -1;
        }
        cur = nxt;
    }
    return -1; /* Exceeded bounded step limit (likely loop/too long) */
}

int zfs_fat32_parse_sfn(const uint8_t ent[32], struct zfs_dirent *out)
{
    uint32_t p = 0U, i;
    int end_base = 8, end_ext = 11;
    if (!ent || !out) {
        return -1;
    }
    if (ent[0] == 0x00U || ent[0] == 0xE5U) {
        return 0; /* Free or deleted entry */
    }
    if (ent[11] == 0x0FU) {
        return 0; /* LFN entry */
    }
    while (end_base > 0 && ent[end_base - 1] == ' ') {
        end_base--;
    }
    while (end_ext > 8 && ent[end_ext - 1] == ' ') {
        end_ext--;
    }
    for (i = 0U; i < (uint32_t)end_base; ++i) {
        out->name[p++] = (char)ent[i];
    }
    if (end_ext > 8) {
        out->name[p++] = '.';
        for (i = 8U; i < (uint32_t)end_ext; ++i) {
            out->name[p++] = (char)ent[i];
        }
    }
    out->name[p] = '\0';
    out->attr = ent[11];
    out->reserved = 0U;
    out->first_clus = ((uint32_t)rd_le16(ent + 20) << 16) | (uint32_t)rd_le16(ent + 26);
    out->file_size = rd_le32(ent + 28);
    return 1;
}

/* ---- 2. Open H.264 Annex-B NAL / SPS Parser & MFX DPB Planner ---- */

static int find_start_code(const uint8_t *buf, uint32_t len, uint32_t from,
                           uint32_t *sc_pos, uint32_t *sc_len)
{
    uint32_t i;
    for (i = from; i + 3U <= len; ++i) {
        if (buf[i] == 0x00U && buf[i + 1U] == 0x00U) {
            if (buf[i + 2U] == 0x01U) {
                *sc_pos = i;
                *sc_len = 3U;
                return 1;
            }
            if (i + 4U <= len && buf[i + 2U] == 0x00U && buf[i + 3U] == 0x01U) {
                *sc_pos = i;
                *sc_len = 4U;
                return 1;
            }
        }
    }
    return 0;
}

int zh264_next_nal(const uint8_t *buf, uint32_t len, uint32_t *cursor,
                   struct zh264_nal *out)
{
    uint32_t s0, sl0, s1, sl1, payload_start, payload_end;
    if (!buf || !cursor || !out || *cursor >= len) {
        return 0;
    }
    if (!find_start_code(buf, len, *cursor, &s0, &sl0)) {
        *cursor = len;
        return 0;
    }
    payload_start = s0 + sl0;
    if (payload_start >= len) {
        *cursor = len;
        return 0;
    }
    if (find_start_code(buf, len, payload_start, &s1, &sl1)) {
        payload_end = s1;
        *cursor = s1;
    } else {
        payload_end = len;
        *cursor = len;
    }
    if (payload_end <= payload_start) {
        return 0;
    }
    out->data = buf + payload_start;
    out->len = payload_end - payload_start;
    out->ref_idc = (uint8_t)((out->data[0] >> 5) & 0x03U);
    out->unit_type = (uint8_t)(out->data[0] & 0x1FU);
    out->reserved = 0U;
    return 1;
}

struct zbits {
    const uint8_t *buf;
    uint32_t len;
    uint32_t bitpos;
};

static uint32_t zb_read_bits(struct zbits *b, uint32_t n)
{
    uint32_t v = 0U;
    for (uint32_t i = 0U; i < n; ++i) {
        uint32_t byte_idx = b->bitpos >> 3;
        uint32_t bit_idx = 7U - (b->bitpos & 7U);
        if (byte_idx >= b->len) {
            return 0U;
        }
        v = (v << 1) | ((b->buf[byte_idx] >> bit_idx) & 1U);
        b->bitpos++;
    }
    return v;
}

static uint32_t zb_read_ue(struct zbits *b)
{
    uint32_t zeros = 0U;
    while (zeros < 31U && zb_read_bits(b, 1U) == 0U) {
        zeros++;
    }
    if (zeros == 0U) {
        return 0U;
    }
    return ((1U << zeros) - 1U) + zb_read_bits(b, zeros);
}

static uint32_t level_max_dpb_mbs(uint8_t level_idc)
{
    if (level_idc <= 30U) return 8100U;
    if (level_idc <= 31U) return 18000U;
    if (level_idc <= 32U) return 20480U;
    if (level_idc <= 41U) return 32768U;
    return 32768U;
}

int zh264_parse_sps(const uint8_t *nal, uint32_t nal_len,
                    struct zh264_sps *out)
{
    uint8_t rbsp[128];
    uint32_t rlen = 0U, i, zeros = 0U;
    struct zbits b;
    uint32_t sps_id, log2_mfn, pic_order_cnt, num_ref, gap, w_mbs, h_mbs, fmo;
    uint32_t frame_mbs, max_dpb_mbs, dpb_calc;

    if (!nal || !out || nal_len < 5U || (nal[0] & 0x1FU) != ZH264_NAL_SPS) {
        return -1;
    }
    /* Strip H.264 emulation prevention bytes (0x00 0x00 0x03). */
    for (i = 1U; i < nal_len && rlen < sizeof(rbsp); ++i) {
        if (zeros >= 2U && nal[i] == 0x03U) {
            zeros = 0U;
            continue;
        }
        rbsp[rlen++] = nal[i];
        zeros = (nal[i] == 0x00U) ? (zeros + 1U) : 0U;
    }
    if (rlen < 4U) {
        return -1;
    }
    out->profile_idc = rbsp[0];
    out->constraint_flags = rbsp[1];
    out->level_idc = rbsp[2];

    b.buf = rbsp + 3;
    b.len = rlen - 3U;
    b.bitpos = 0U;
    sps_id = zb_read_ue(&b);
    out->sps_id = (uint8_t)(sps_id & 0x1FU);

    /* High profile extensions (skip defaults cleanly). */
    if (out->profile_idc == 100U || out->profile_idc == 110U ||
        out->profile_idc == 122U || out->profile_idc == 244U) {
        uint32_t chroma = zb_read_ue(&b);
        if (chroma == 3U) {
            (void)zb_read_bits(&b, 1U);
        }
        (void)zb_read_ue(&b); /* bit_depth_luma_minus8 */
        (void)zb_read_ue(&b); /* bit_depth_chroma_minus8 */
        (void)zb_read_bits(&b, 1U); /* qpprime_y_zero_transform_bypass_flag */
        if (zb_read_bits(&b, 1U)) {
            return -1; /* Custom scaling matrix not required for dims */
        }
    }

    log2_mfn = zb_read_ue(&b);
    (void)log2_mfn;
    pic_order_cnt = zb_read_ue(&b);
    if (pic_order_cnt == 0U) {
        (void)zb_read_ue(&b);
    } else if (pic_order_cnt == 1U) {
        uint32_t ncyc;
        (void)zb_read_bits(&b, 1U);
        (void)zb_read_ue(&b);
        (void)zb_read_ue(&b);
        ncyc = zb_read_ue(&b);
        for (i = 0U; i < ncyc && i < 64U; ++i) {
            (void)zb_read_ue(&b);
        }
    }
    num_ref = zb_read_ue(&b);
    (void)num_ref;
    gap = zb_read_bits(&b, 1U);
    (void)gap;
    w_mbs = zb_read_ue(&b) + 1U;
    h_mbs = zb_read_ue(&b) + 1U;
    fmo = zb_read_bits(&b, 1U);
    if (w_mbs == 0U || h_mbs == 0U || w_mbs > 256U || h_mbs > 256U) {
        return -1;
    }
    out->frame_mbs_only = (uint8_t)fmo;
    out->width_px = (uint16_t)(w_mbs * 16U);
    out->height_px = (uint16_t)((2U - fmo) * h_mbs * 16U);
    frame_mbs = w_mbs * ((2U - fmo) * h_mbs);
    max_dpb_mbs = level_max_dpb_mbs(out->level_idc);
    dpb_calc = max_dpb_mbs / frame_mbs;
    if (dpb_calc > 16U) dpb_calc = 16U;
    if (dpb_calc < 1U)  dpb_calc = 1U;
    out->dpb_frames = (uint8_t)dpb_calc;
    out->ironlake_ok = (out->level_idc <= 41U && out->width_px <= 1920U &&
                        out->height_px <= 1088U) ? 1U : 0U;
    out->reserved = 0U;
    return 0;
}

void zh264_dpb_init(struct zh264_dpb *dpb, uint8_t max_frames)
{
    uint32_t i;
    if (!dpb) {
        return;
    }
    if (max_frames == 0U || max_frames > ZH264_DPB_MAX) {
        max_frames = ZH264_DPB_MAX;
    }
    for (i = 0U; i < ZH264_DPB_MAX; ++i) {
        dpb->slots[i].valid = 0U;
        dpb->slots[i].is_idr = 0U;
        dpb->slots[i].poc = 0U;
        dpb->slots[i].frame_num = 0U;
    }
    dpb->limit = max_frames;
    dpb->count = 0U;
    dpb->evictions = 0U;
    dpb->idr_flushes = 0U;
}

int zh264_dpb_push(struct zh264_dpb *dpb, uint32_t frame_num,
                   uint16_t poc, int is_idr)
{
    uint32_t i, dst;
    if (!dpb) {
        return -1;
    }
    if (is_idr) {
        for (i = 0U; i < ZH264_DPB_MAX; ++i) {
            dpb->slots[i].valid = 0U;
        }
        dpb->count = 0U;
        dpb->idr_flushes++;
    }
    if (dpb->count < dpb->limit) {
        dst = dpb->count++;
    } else {
        /* Sliding-window eviction: drop oldest (slot 0), shift left. */
        for (i = 1U; i < dpb->limit; ++i) {
            dpb->slots[i - 1U] = dpb->slots[i];
        }
        dst = dpb->limit - 1U;
        dpb->evictions++;
    }
    dpb->slots[dst].valid = 1U;
    dpb->slots[dst].is_idr = is_idr ? 1U : 0U;
    dpb->slots[dst].poc = poc;
    dpb->slots[dst].frame_num = frame_num;
    return (int)dst;
}

/* ---- 3. Live zram2x / zamf_lz4 Page-Fault Swap Hook ---- */

void zram_pf_init(struct zram_pf_pool *pool, struct zram_pf_slot *slots,
                  uint32_t slot_cap, uint8_t *arena, uint32_t arena_cap)
{
    uint32_t i;
    if (!pool) {
        return;
    }
    pool->slots = slots;
    pool->slot_cap = slot_cap;
    pool->arena = arena;
    pool->arena_cap = arena_cap;
    pool->arena_used = 0U;
    for (i = 0U; i < slot_cap; ++i) {
        slots[i].flags = ZRAM_PF_FLAG_FREE;
        slots[i].vaddr_tag = 0ULL;
        slots[i].offset = 0U;
        slots[i].comp_len = 0U;
        slots[i].reserved = 0U;
    }
    pool->store_ops = 0U;
    pool->fault_ins = 0U;
    pool->zero_pages = 0U;
    pool->lz4_pages = 0U;
    pool->raw_pages = 0U;
    pool->bytes_in = 0ULL;
    pool->bytes_stored = 0ULL;
}

int zram_pf_store_page(struct zram_pf_pool *pool, uint64_t vaddr_tag,
                       const uint8_t page[ZAMF_PAGE_SIZE])
{
    uint32_t i, free_idx = 0xFFFFFFFFU;
    int comp_len;
    if (!pool || !pool->slots || !pool->arena || !page) {
        return -1;
    }
    for (i = 0U; i < pool->slot_cap; ++i) {
        if (pool->slots[i].flags == ZRAM_PF_FLAG_FREE && free_idx == 0xFFFFFFFFU) {
            free_idx = i;
        }
    }
    if (free_idx == 0xFFFFFFFFU) {
        return -1;
    }
    pool->store_ops++;
    pool->bytes_in += ZAMF_PAGE_SIZE;

    if (zamf_is_zero_page(page, ZAMF_PAGE_SIZE)) {
        pool->slots[free_idx].vaddr_tag = vaddr_tag;
        pool->slots[free_idx].offset = 0U;
        pool->slots[free_idx].comp_len = 0U;
        pool->slots[free_idx].flags = ZRAM_PF_FLAG_ZERO;
        pool->zero_pages++;
        return (int)free_idx;
    }

    if (pool->arena_used + ZAMF_PAGE_SIZE <= pool->arena_cap) {
        comp_len = zamf_compress_block(page, ZAMF_PAGE_SIZE,
                                       pool->arena + pool->arena_used,
                                       ZAMF_PAGE_SIZE - 1U,
                                       pool->hash_tbl);
        if (comp_len > 0 && (uint32_t)comp_len < ZAMF_PAGE_SIZE) {
            pool->slots[free_idx].vaddr_tag = vaddr_tag;
            pool->slots[free_idx].offset = pool->arena_used;
            pool->slots[free_idx].comp_len = (uint16_t)comp_len;
            pool->slots[free_idx].flags = ZRAM_PF_FLAG_LZ4;
            pool->arena_used += (uint32_t)comp_len;
            pool->bytes_stored += (uint32_t)comp_len;
            pool->lz4_pages++;
            return (int)free_idx;
        }
        /* Incompressible fallback: store verbatim without data loss. */
        for (i = 0U; i < ZAMF_PAGE_SIZE; ++i) {
            pool->arena[pool->arena_used + i] = page[i];
        }
        pool->slots[free_idx].vaddr_tag = vaddr_tag;
        pool->slots[free_idx].offset = pool->arena_used;
        pool->slots[free_idx].comp_len = ZAMF_PAGE_SIZE;
        pool->slots[free_idx].flags = ZRAM_PF_FLAG_RAW;
        pool->arena_used += ZAMF_PAGE_SIZE;
        pool->bytes_stored += ZAMF_PAGE_SIZE;
        pool->raw_pages++;
        return (int)free_idx;
    }
    return -1;
}

int zram_pf_fault_in(struct zram_pf_pool *pool, uint64_t vaddr_tag,
                     uint8_t out_page[ZAMF_PAGE_SIZE])
{
    uint32_t i;
    if (!pool || !pool->slots || !pool->arena || !out_page) {
        return -1;
    }
    for (i = 0U; i < pool->slot_cap; ++i) {
        struct zram_pf_slot *s = &pool->slots[i];
        if (s->flags == ZRAM_PF_FLAG_FREE || s->vaddr_tag != vaddr_tag) {
            continue;
        }
        if (s->flags == ZRAM_PF_FLAG_ZERO) {
            for (uint32_t k = 0U; k < ZAMF_PAGE_SIZE; ++k) {
                out_page[k] = 0U;
            }
        } else if (s->flags == ZRAM_PF_FLAG_LZ4) {
            int dec = zamf_decompress_block(pool->arena + s->offset, s->comp_len,
                                            out_page, ZAMF_PAGE_SIZE);
            if (dec != (int)ZAMF_PAGE_SIZE) {
                return -1;
            }
        } else if (s->flags == ZRAM_PF_FLAG_RAW) {
            for (uint32_t k = 0U; k < ZAMF_PAGE_SIZE; ++k) {
                out_page[k] = pool->arena[s->offset + k];
            }
        }
        s->flags = ZRAM_PF_FLAG_FREE;
        pool->fault_ins++;
        return 0;
    }
    return -1;
}

uint32_t zram_pf_saved_pct(const struct zram_pf_pool *pool)
{
    if (!pool || pool->bytes_in == 0ULL || pool->bytes_stored >= pool->bytes_in) {
        return 0U;
    }
    return (uint32_t)(((pool->bytes_in - pool->bytes_stored) * 100ULL) /
                      pool->bytes_in);
}
