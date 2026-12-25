#ifndef ZEROOS_ZDRV_D3_CORE_H
#define ZEROOS_ZDRV_D3_CORE_H

#include "types.h"
#include "zamf_lz4.h"

/* ============================================================================
 * ZeroOS Stage D3 Driver Core (55th core — FS Interop, H.264 & ZRAM PF Hook)
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 *
 *   1. FAT32 & exFAT USB pen-drive boot-sector parser, overflow-safe
 *      cluster->LBA mapper, cycle-guarded FAT32 chain R/W & 8.3 dir parser.
 *   2. Open H.264 Annex-B NAL scanner + Exp-Golomb SPS header parser (with
 *      EPB 0x000003 stripping) + Ironlake MFX/VCS DPB queue planner.
 *   3. Live zram2x / zamf_lz4 page-fault swap-out & swap-in hook (zero-page
 *      fast path, LZ4 compression, raw fallback, exact byte-savings counters).
 * ============================================================================ */

/* ---- 1. FAT32 / exFAT Interop Core ---- */

enum zfs_kind {
    ZFS_KIND_UNKNOWN = 0,
    ZFS_KIND_FAT32,
    ZFS_KIND_EXFAT
};

struct zfs_volume {
    uint8_t  kind;
    uint8_t  num_fats;
    uint16_t bytes_per_sec;
    uint32_t sec_per_clus;
    uint32_t fat_start_lba;
    uint32_t fat_sec_len;
    uint32_t data_start_lba;
    uint32_t root_clus;
    uint32_t cluster_count;
};

struct zfs_dirent {
    char     name[13];      /* "NAME.EXT\0" */
    uint8_t  attr;
    uint8_t  reserved;
    uint32_t first_clus;
    uint32_t file_size;
};

#define ZFS_FAT32_MASK 0x0FFFFFFFU
#define ZFS_FAT32_EOC  0x0FFFFFF8U

int zfs_probe_boot_sector(const uint8_t sec[512], struct zfs_volume *out);
int zfs_cluster_to_lba(const struct zfs_volume *vol, uint32_t clus,
                       uint64_t *lba_out);
uint32_t zfs_fat32_read_entry(const uint8_t *fat_buf, uint32_t fat_bytes,
                              uint32_t clus);
int zfs_fat32_write_entry(uint8_t *fat_buf, uint32_t fat_bytes,
                          uint32_t clus, uint32_t val);
int zfs_fat32_is_eoc(uint32_t val);
/* Returns number of clusters written to out_chain, or -1 on error/cycle. */
int zfs_fat32_walk_chain(const uint8_t *fat_buf, uint32_t fat_bytes,
                         uint32_t start_clus, uint32_t *out_chain,
                         uint32_t max_steps);
/* Returns 1 if valid file/dir entry, 0 if skipped (free/deleted/LFN), -1 bad. */
int zfs_fat32_parse_sfn(const uint8_t ent[32], struct zfs_dirent *out);

/* ---- 2. Open H.264 Annex-B NAL / SPS Parser & MFX DPB Planner ---- */

#define ZH264_NAL_SLICE      1U
#define ZH264_NAL_IDR        5U
#define ZH264_NAL_SPS        7U
#define ZH264_NAL_PPS        8U

struct zh264_nal {
    const uint8_t *data;    /* Points to NAL header byte (after start code) */
    uint32_t       len;
    uint8_t        ref_idc;
    uint8_t        unit_type;
    uint16_t       reserved;
};

struct zh264_sps {
    uint8_t  profile_idc;
    uint8_t  constraint_flags;
    uint8_t  level_idc;
    uint8_t  sps_id;
    uint16_t width_px;
    uint16_t height_px;
    uint8_t  frame_mbs_only;
    uint8_t  dpb_frames;    /* Ironlake MFX reference frame count (1..16) */
    uint8_t  ironlake_ok;   /* 1 if <= Level 4.1 & <= 1920x1088 */
    uint8_t  reserved;
};

struct zh264_dpb_slot {
    uint8_t  valid;
    uint8_t  is_idr;
    uint16_t poc;
    uint32_t frame_num;
};

#define ZH264_DPB_MAX 16U

struct zh264_dpb {
    struct zh264_dpb_slot slots[ZH264_DPB_MAX];
    uint8_t  limit;
    uint8_t  count;
    uint16_t evictions;
    uint32_t idr_flushes;
};

/* Finds next Annex-B NAL starting at or after *cursor. Advances *cursor. */
int zh264_next_nal(const uint8_t *buf, uint32_t len, uint32_t *cursor,
                   struct zh264_nal *out);
int zh264_parse_sps(const uint8_t *nal, uint32_t nal_len,
                    struct zh264_sps *out);
void zh264_dpb_init(struct zh264_dpb *dpb, uint8_t max_frames);
int  zh264_dpb_push(struct zh264_dpb *dpb, uint32_t frame_num,
                    uint16_t poc, int is_idr);

/* ---- 3. Live zram2x / zamf_lz4 Page-Fault Swap Hook ---- */

#define ZRAM_PF_FLAG_FREE       0U
#define ZRAM_PF_FLAG_ZERO       1U
#define ZRAM_PF_FLAG_LZ4        2U
#define ZRAM_PF_FLAG_RAW        3U

struct zram_pf_slot {
    uint64_t vaddr_tag;
    uint32_t offset;
    uint16_t comp_len;
    uint8_t  flags;
    uint8_t  reserved;
};

struct zram_pf_pool {
    struct zram_pf_slot *slots;
    uint32_t slot_cap;
    uint8_t *arena;
    uint32_t arena_cap;
    uint32_t arena_used;
    uint16_t hash_tbl[ZAMF_HASH_SIZE];
    uint32_t store_ops;
    uint32_t fault_ins;
    uint32_t zero_pages;
    uint32_t lz4_pages;
    uint32_t raw_pages;
    uint64_t bytes_in;
    uint64_t bytes_stored;
};

void zram_pf_init(struct zram_pf_pool *pool, struct zram_pf_slot *slots,
                  uint32_t slot_cap, uint8_t *arena, uint32_t arena_cap);
int  zram_pf_store_page(struct zram_pf_pool *pool, uint64_t vaddr_tag,
                        const uint8_t page[ZAMF_PAGE_SIZE]);
int  zram_pf_fault_in(struct zram_pf_pool *pool, uint64_t vaddr_tag,
                      uint8_t out_page[ZAMF_PAGE_SIZE]);
uint32_t zram_pf_saved_pct(const struct zram_pf_pool *pool);

#endif /* ZEROOS_ZDRV_D3_CORE_H */
