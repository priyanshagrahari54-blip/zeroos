#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zdrv_d3_core.h"

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void test_fat32_exfat(void)
{
    uint8_t sec[512];
    struct zfs_volume vol;
    uint64_t lba = 0ULL;
    uint8_t fat[64];
    uint32_t chain[8];
    struct zfs_dirent de;

    /* Valid FAT32 BPB */
    memset(sec, 0, sizeof(sec));
    put_le16(sec + 11, 512U);
    sec[13] = 8U;                 /* 4 KiB clusters */
    put_le16(sec + 14, 32U);      /* reserved sectors */
    sec[16] = 2U;                 /* 2 FATs */
    put_le32(sec + 32, 1000000U); /* total sectors */
    put_le32(sec + 36, 1024U);    /* FAT sectors */
    put_le32(sec + 44, 2U);       /* root cluster */
    sec[510] = 0x55U; sec[511] = 0xAAU;
    assert(zfs_probe_boot_sector(sec, &vol) == 0);
    assert(vol.kind == ZFS_KIND_FAT32 && vol.data_start_lba == 2080U);
    assert(zfs_cluster_to_lba(&vol, 2U, &lba) == 0 && lba == 2080ULL);
    assert(zfs_cluster_to_lba(&vol, 3U, &lba) == 0 && lba == 2088ULL);

    /* FAT32 chain R/W preserving reserved top nibble + cycle guard */
    memset(fat, 0, sizeof(fat));
    put_le32(fat + 2 * 4, 0xA0000000U);
    assert(zfs_fat32_write_entry(fat, sizeof(fat), 2U, 5U) == 0);
    assert((fat[11] & 0xF0U) == 0xA0U);
    assert(zfs_fat32_write_entry(fat, sizeof(fat), 5U, ZFS_FAT32_EOC) == 0);
    assert(zfs_fat32_walk_chain(fat, sizeof(fat), 2U, chain, 8U) == 2);
    assert(chain[0] == 2U && chain[1] == 5U);
    /* Inject cycle 5 -> 2: must fail closed */
    assert(zfs_fat32_write_entry(fat, sizeof(fat), 5U, 2U) == 0);
    assert(zfs_fat32_walk_chain(fat, sizeof(fat), 2U, chain, 8U) == -1);

    /* 8.3 short filename */
    uint8_t ent[32];
    memset(ent, ' ', sizeof(ent));
    memcpy(ent, "ZEROOS  ", 8);
    memcpy(ent + 8, "ELF", 3);
    ent[11] = 0x20U;
    put_le16(ent + 20, 0U);
    put_le16(ent + 26, 7U);
    put_le32(ent + 28, 811664U);
    assert(zfs_fat32_parse_sfn(ent, &de) == 1);
    assert(strcmp(de.name, "ZEROOS.ELF") == 0 && de.first_clus == 7U && de.file_size == 811664U);

    /* Valid exFAT VBR */
    memset(sec, 0, sizeof(sec));
    memcpy(sec + 3, "EXFAT   ", 8);
    put_le32(sec + 80, 128U);
    put_le32(sec + 84, 512U);
    put_le32(sec + 88, 1024U);
    put_le32(sec + 92, 50000U);
    put_le32(sec + 96, 4U);
    sec[108] = 9U; sec[109] = 4U; sec[110] = 1U;
    sec[510] = 0x55U; sec[511] = 0xAAU;
    assert(zfs_probe_boot_sector(sec, &vol) == 0);
    assert(vol.kind == ZFS_KIND_EXFAT && vol.bytes_per_sec == 512U && vol.sec_per_clus == 16U);
}

static void test_h264_sps_dpb(void)
{
    /* Standard 1280x720 Baseline Profile Level 3.1 SPS Annex-B payload */
    const uint8_t stream[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xE0, 0x1F,
        0xDA, 0x01, 0x40, 0x16, 0xEC, 0x04, 0x40,
        0x00, 0x00, 0x01, 0x68, 0xCE, 0x38, 0x80
    };
    uint32_t cur = 0U;
    struct zh264_nal nal;
    struct zh264_sps sps;
    struct zh264_dpb dpb;

    assert(zh264_next_nal(stream, sizeof(stream), &cur, &nal) == 1);
    assert(nal.unit_type == ZH264_NAL_SPS && nal.ref_idc == 3U);
    assert(zh264_parse_sps(nal.data, nal.len, &sps) == 0);
    assert(sps.profile_idc == 66U && sps.level_idc == 31U);
    assert(sps.width_px == 1280U && sps.height_px == 720U);
    assert(sps.ironlake_ok == 1U && sps.dpb_frames >= 4U);

    assert(zh264_next_nal(stream, sizeof(stream), &cur, &nal) == 1);
    assert(nal.unit_type == ZH264_NAL_PPS);

    zh264_dpb_init(&dpb, 4U);
    assert(zh264_dpb_push(&dpb, 0U, 0U, 1) == 0);
    assert(zh264_dpb_push(&dpb, 1U, 2U, 0) == 1);
    assert(zh264_dpb_push(&dpb, 2U, 4U, 0) == 2);
    assert(zh264_dpb_push(&dpb, 3U, 6U, 0) == 3);
    assert(zh264_dpb_push(&dpb, 4U, 8U, 0) == 3 && dpb.evictions == 1U);
    assert(zh264_dpb_push(&dpb, 0U, 0U, 1) == 0 && dpb.idr_flushes == 2U);
}

static void test_zram_pf(void)
{
    static struct zram_pf_slot slots[8];
    static uint8_t arena[16384];
    struct zram_pf_pool pool;
    uint8_t zero_pg[ZAMF_PAGE_SIZE];
    uint8_t pat_pg[ZAMF_PAGE_SIZE];
    uint8_t out_pg[ZAMF_PAGE_SIZE];

    memset(zero_pg, 0, sizeof(zero_pg));
    memset(pat_pg, 0x42, sizeof(pat_pg));
    zram_pf_init(&pool, slots, 8U, arena, sizeof(arena));

    assert(zram_pf_store_page(&pool, 0x1000ULL, zero_pg) >= 0);
    assert(zram_pf_store_page(&pool, 0x2000ULL, pat_pg) >= 0);
    assert(pool.zero_pages == 1U && pool.lz4_pages == 1U);
    assert(zram_pf_saved_pct(&pool) >= 90U);

    assert(zram_pf_fault_in(&pool, 0x1000ULL, out_pg) == 0);
    assert(memcmp(out_pg, zero_pg, ZAMF_PAGE_SIZE) == 0);
    assert(zram_pf_fault_in(&pool, 0x2000ULL, out_pg) == 0);
    assert(memcmp(out_pg, pat_pg, ZAMF_PAGE_SIZE) == 0);
    assert(pool.fault_ins == 2U);
}

int main(void)
{
    test_fat32_exfat();
    test_h264_sps_dpb();
    test_zram_pf();
    printf("zdrv-d3-core-test: PASS (fat32/exfat+h264-sps/dpb+zram-pf)\n");
    return 0;
}
