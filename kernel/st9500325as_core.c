#include "st9500325as_core.h"

uint32_t st9500_build_pxsctl(uint32_t cur_pxsctl, int lock_gen2_3g, int disable_alpm) {
    uint32_t v = cur_pxsctl & ~(AHCI_PXSCTL_DET_MASK);
    if (lock_gen2_3g) {
        v = (v & ~AHCI_PXSCTL_SPD_MASK) | AHCI_PXSCTL_SPD_GEN2;
    }
    if (disable_alpm) {
        v = (v & ~AHCI_PXSCTL_IPM_MASK) | AHCI_PXSCTL_IPM_NO_PS;
    }
    return v;
}

uint8_t st9500_decode_link_gbps_x10(uint32_t pxssts) {
    uint32_t spd = (pxssts & AHCI_PXSSTS_SPD_MASK) >> 4;
    if (spd == 1U) return 15U; /* SATA I  1.5 Gbps */
    if (spd == 2U) return 30U; /* SATA II 3.0 Gbps */
    if (spd == 3U) return 60U; /* SATA III 6.0 Gbps */
    return 0U;
}

int st9500_build_apm_fis(int disable_apm, uint8_t level, struct st9500_ata_fis *out) {
    if (!out) return -1;
    out->cmd = ATA_CMD_SET_FEATURES;
    out->device = 0x40U;
    out->lba = 0ULL;
    if (disable_apm) {
        out->features = ATA_FEAT_APM_OFF;
        out->count = 0U;
    } else {
        out->features = ATA_FEAT_APM_ON;
        out->count = (level == 0U) ? ATA_APM_MAX_PERF : level;
    }
    return 0;
}

int st9500_build_aam_fis(int enable_aam, uint8_t level, struct st9500_ata_fis *out) {
    if (!out) return -1;
    out->cmd = ATA_CMD_SET_FEATURES;
    out->device = 0x40U;
    out->lba = 0ULL;
    if (!enable_aam) {
        out->features = ATA_FEAT_AAM_OFF;
        out->count = 0U;
    } else {
        out->features = ATA_FEAT_AAM_ON;
        out->count = (level < ATA_AAM_QUIET) ? ATA_AAM_QUIET : level;
    }
    return 0;
}

int st9500_detect_hpa(uint64_t user_max_lba, uint64_t native_max_lba,
                      struct st9500_hpa_report *out) {
    if (!out || native_max_lba < user_max_lba)
        return -1;
    out->user_max_lba = user_max_lba;
    out->native_max_lba = native_max_lba;
    out->hidden_sectors = native_max_lba - user_max_lba;
    /* 1 sector = 512 B => 2048 sectors = 1 MiB */
    out->hidden_mb = (uint32_t)(out->hidden_sectors / 2048ULL);
    out->hpa_locked = (out->hidden_sectors > 0ULL) ? 1U : 0U;
    return 0;
}

int st9500_plan_smart_remap(uint16_t realloc_cnt, uint16_t pending_cnt,
                            uint16_t uncorr_cnt, int backup_confirmed,
                            struct st9500_smart_remap_plan *out) {
    if (!out) return -1;
    out->reallocated_cnt = realloc_cnt;
    out->pending_cnt = pending_cnt;
    out->uncorrectable_cnt = uncorr_cnt;
    /* Safe policy: NEVER advise blind write-remap without confirmed user backup. */
    out->remap_allowed = (pending_cnt > 0U && backup_confirmed) ? 1U : 0U;
    if (uncorr_cnt > 0U || realloc_cnt >= 64U)
        out->health_status = 2U; /* CRITICAL */
    else if (pending_cnt > 0U || realloc_cnt > 0U)
        out->health_status = 1U; /* WARN */
    else
        out->health_status = 0U; /* GOOD */
    return 0;
}

int st9500_eval_ncq(uint32_t ahci_ghc, uint32_t ahci_cap,
                    uint16_t id_word75, uint16_t id_word76,
                    uint8_t *ncq_ok_out, uint8_t *depth_out) {
    if (!ncq_ok_out || !depth_out) return -1;
    int ahci_on = (ahci_ghc & AHCI_GHC_AE) != 0U;
    int hba_ncq = (ahci_cap & AHCI_CAP_SNCQ) != 0U;
    int drv_ncq = (id_word76 & (1U << 8)) != 0U; /* ACS-2 SATA NCQ bit */
    if (ahci_on && hba_ncq && drv_ncq) {
        uint8_t d = (uint8_t)((id_word75 & 0x1FU) + 1U);
        if (d > 32U) d = 32U;
        *ncq_ok_out = 1U;
        *depth_out = d;
    } else {
        *ncq_ok_out = 0U;
        *depth_out = 1U;
    }
    return 0;
}

int st9500_build_wcache_fis(int enable_wcache, int ac_online,
                            uint8_t battery_pct, struct st9500_ata_fis *out,
                            int *flush_required_out) {
    if (!out || !flush_required_out) return -1;
    /* Protect data integrity: disable write-back cache & flush on critical battery. */
    int power_safe = ac_online || (battery_pct >= 20U);
    out->device = 0x40U;
    out->count = 0U;
    out->lba = 0ULL;
    if (enable_wcache && power_safe) {
        out->cmd = ATA_CMD_SET_FEATURES;
        out->features = ATA_FEAT_WCACHE_ON;
        *flush_required_out = 0;
    } else {
        out->cmd = ATA_CMD_SET_FEATURES;
        out->features = ATA_FEAT_WCACHE_OFF;
        *flush_required_out = 1;
    }
    return 0;
}

int st9500_build_tune_plan(uint32_t cur_pxsctl, uint32_t pxssts,
                           uint32_t ahci_ghc, uint32_t ahci_cap,
                           uint16_t id_word75, uint16_t id_word76,
                           int ac_online, uint8_t battery_pct,
                           struct st9500_tune_plan *out) {
    if (!out) return -1;
    out->pxsctl_val = st9500_build_pxsctl(cur_pxsctl, 1, 1);
    out->link_spd_gbps_x10 = st9500_decode_link_gbps_x10(pxssts);
    (void)st9500_eval_ncq(ahci_ghc, ahci_cap, id_word75, id_word76,
                          &out->ncq_enabled, &out->ncq_depth);
    out->apm_disabled = 1U;
    out->aam_level = ATA_AAM_MAX_PERF;
    out->alpm_disabled = 1U;
    struct st9500_ata_fis fis;
    int fl = 0;
    (void)st9500_build_wcache_fis(1, ac_online, battery_pct, &fis, &fl);
    out->write_cache_on = (uint8_t)(fis.features == ATA_FEAT_WCACHE_ON ? 1U : 0U);
    out->flush_required = (uint8_t)(fl ? 1U : 0U);
    return 0;
}

uint16_t st9500_adaptive_readahead_kb(uint32_t seq_streak, uint8_t is_boot)
{
    if (is_boot) {
        return 256U; /* Fast sequential boot blast on 5400 RPM HDD */
    }
    if (seq_streak >= 8U) {
        return 256U;
    }
    if (seq_streak >= 4U) {
        return 128U;
    }
    if (seq_streak >= 2U) {
        return 64U;
    }
    return 0U;       /* Zero wasted platter read on random 4K access */
}
