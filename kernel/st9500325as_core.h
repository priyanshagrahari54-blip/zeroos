#ifndef ZEROOS_ST9500325AS_CORE_H
#define ZEROOS_ST9500325AS_CORE_H

#include "types.h"

/* ============================================================================
 * Seagate Momentus 5400.6 ST9500325AS (500 GB SATA II, verified G560 20042)
 * Pure integer-only, zero-heap, freestanding (-mgeneral-regs-only) AHCI/ATA
 * command frame builder & safety-gated tuning policy.
 *
 * Covers:
 *  1. SATA II 3.0 Gbps (Gen2) PxSCTL.SPD negotiation + Gen1 fallback decode
 *  2. APM disable / max-perf (stop head-parking clicks & 1-2s stutter)
 *  3. AAM max seek (0xFE fastest / 0x80 quiet)
 *  4. HPA/DCO hidden space READ-ONLY detection (never auto-mutates partition)
 *  5. SMART 0xC5/0xC6 pending/reallocated monitor + backup-gated remap plan
 *  6. ALPM disable (PxSCTL.IPM = 0x3, eliminate Partial/Slumber wake lag)
 *  7. AHCI GHC.AE + NCQ queue depth check (CAP.SNCQ + IDENTIFY word 75/76)
 *  8. Write-Back Cache policy (enable on AC/safe battery, FLUSH on critical)
 * ============================================================================ */

/* AHCI register bitfields (Intel 5 Series / 3400 Series PCH, G560 20042). */
#define AHCI_GHC_AE             (1U << 31)
#define AHCI_CAP_SNCQ           (1U << 30)
#define AHCI_PXSCTL_DET_MASK    0x0000000FU
#define AHCI_PXSCTL_SPD_MASK    0x000000F0U
#define AHCI_PXSCTL_SPD_GEN2    0x00000020U /* 3.0 Gbps SATA II */
#define AHCI_PXSCTL_IPM_MASK    0x00000F00U
#define AHCI_PXSCTL_IPM_NO_PS   0x00000300U /* Disable Partial & Slumber (ALPM off) */
#define AHCI_PXSSTS_SPD_MASK    0x000000F0U

/* ATA commands & SET FEATURES subcommands (ACS-2). */
#define ATA_CMD_SET_FEATURES    0xEFU
#define ATA_CMD_FLUSH_CACHE_EXT 0xEAU
#define ATA_CMD_READ_NATIVE_MAX 0xF8U
#define ATA_CMD_SMART           0xB0U

#define ATA_FEAT_WCACHE_ON      0x02U
#define ATA_FEAT_WCACHE_OFF     0x82U
#define ATA_FEAT_APM_ON         0x05U
#define ATA_FEAT_APM_OFF        0x85U
#define ATA_FEAT_AAM_ON         0x42U
#define ATA_FEAT_AAM_OFF        0xC2U

#define ATA_APM_MAX_PERF        0xFEU /* No head parking */
#define ATA_AAM_MAX_PERF        0xFEU /* Fastest seek */
#define ATA_AAM_QUIET           0x80U /* Quiet seek */

struct st9500_ata_fis {
    uint8_t cmd;
    uint8_t features;
    uint8_t count;
    uint8_t device;
    uint64_t lba;
};

struct st9500_hpa_report {
    uint64_t user_max_lba;
    uint64_t native_max_lba;
    uint64_t hidden_sectors;
    uint32_t hidden_mb;
    uint8_t  hpa_locked;
};

struct st9500_smart_remap_plan {
    uint16_t reallocated_cnt;   /* SMART 0x05 */
    uint16_t pending_cnt;       /* SMART 0xC5 */
    uint16_t uncorrectable_cnt; /* SMART 0xC6 */
    uint8_t  remap_allowed;     /* 1 ONLY when user backup confirmed */
    uint8_t  health_status;     /* 0=GOOD, 1=WARN, 2=CRITICAL */
};

struct st9500_tune_plan {
    uint32_t pxsctl_val;
    uint8_t  link_spd_gbps_x10; /* 15=1.5G, 30=3.0G */
    uint8_t  ncq_enabled;
    uint8_t  ncq_depth;
    uint8_t  apm_disabled;
    uint8_t  aam_level;
    uint8_t  alpm_disabled;
    uint8_t  write_cache_on;
    uint8_t  flush_required;
};

/* 1 & 6: Build safe PxSCTL register value (lock Gen2 3.0 Gbps + ALPM off). */
uint32_t st9500_build_pxsctl(uint32_t cur_pxsctl, int lock_gen2_3g, int disable_alpm);

/* Decode negotiated SATA link speed in 0.1 Gbps from PxSSTS (0 if no link). */
uint8_t st9500_decode_link_gbps_x10(uint32_t pxssts);

/* 2: Build ATA command FIS to disable APM (eliminate head-park stutter). */
int st9500_build_apm_fis(int disable_apm, uint8_t level, struct st9500_ata_fis *out);

/* 3: Build ATA command FIS to configure AAM seek speed (0xFE = max perf). */
int st9500_build_aam_fis(int enable_aam, uint8_t level, struct st9500_ata_fis *out);

/* 4: Read-only HPA hidden-space calculator (never mutates partition table). */
int st9500_detect_hpa(uint64_t user_max_lba, uint64_t native_max_lba,
                      struct st9500_hpa_report *out);

/* 5: SMART health & backup-gated pending-sector remap advisory plan.
 * Note: HDD firmware owns the internal G-List; OS cannot edit G-List directly. */
int st9500_plan_smart_remap(uint16_t realloc_cnt, uint16_t pending_cnt,
                            uint16_t uncorr_cnt, int backup_confirmed,
                            struct st9500_smart_remap_plan *out);

/* 7: Check AHCI GHC + CAP + IDENTIFY words 75/76 for safe NCQ depth. */
int st9500_eval_ncq(uint32_t ahci_ghc, uint32_t ahci_cap,
                    uint16_t id_word75, uint16_t id_word76,
                    uint8_t *ncq_ok_out, uint8_t *depth_out);

/* 8: Safe write-back cache policy (off/flush on critical battery or shutdown). */
int st9500_build_wcache_fis(int enable_wcache, int ac_online,
                            uint8_t battery_pct, struct st9500_ata_fis *out,
                            int *flush_required_out);

/* Full combined ST9500325AS tune snapshot for Driver Manager Pro UI. */
int st9500_build_tune_plan(uint32_t cur_pxsctl, uint32_t pxssts,
                           uint32_t ahci_ghc, uint32_t ahci_cap,
                           uint16_t id_word75, uint16_t id_word76,
                           int ac_online, uint8_t battery_pct,
                           struct st9500_tune_plan *out);

/* Adaptive read-ahead sizer (0 KiB random, 64..256 KiB sequential stream). */
uint16_t st9500_adaptive_readahead_kb(uint32_t seq_streak, uint8_t is_boot);

#endif /* ZEROOS_ST9500325AS_CORE_H */
