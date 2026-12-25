#include <assert.h>
#include <stdio.h>
#include "st9500325as_core.h"

int main(void) {
    /* 1 & 6: SATA II 3.0 Gbps lock + ALPM off */
    uint32_t sctl = st9500_build_pxsctl(0x00000011U, 1, 1);
    assert((sctl & AHCI_PXSCTL_SPD_MASK) == AHCI_PXSCTL_SPD_GEN2);
    assert((sctl & AHCI_PXSCTL_IPM_MASK) == AHCI_PXSCTL_IPM_NO_PS);
    assert((sctl & AHCI_PXSCTL_DET_MASK) == 0U);
    assert(st9500_decode_link_gbps_x10(0x00000023U) == 30U);
    assert(st9500_decode_link_gbps_x10(0x00000013U) == 15U);

    /* 2 & 3: APM off (no head parking) & AAM max seek */
    struct st9500_ata_fis fis;
    assert(st9500_build_apm_fis(1, 0U, &fis) == 0);
    assert(fis.cmd == ATA_CMD_SET_FEATURES && fis.features == ATA_FEAT_APM_OFF);
    assert(st9500_build_aam_fis(1, ATA_AAM_MAX_PERF, &fis) == 0);
    assert(fis.features == ATA_FEAT_AAM_ON && fis.count == ATA_AAM_MAX_PERF);

    /* 4: Read-only HPA hidden space detection (e.g. 20 GiB factory lock) */
    struct st9500_hpa_report hpa;
    uint64_t user_lba = 935000000ULL;
    uint64_t native_lba = user_lba + (20480ULL * 2048ULL);
    assert(st9500_detect_hpa(user_lba, native_lba, &hpa) == 0);
    assert(hpa.hpa_locked == 1U && hpa.hidden_mb == 20480U);
    assert(st9500_detect_hpa(native_lba, user_lba, &hpa) == -1);

    /* 5: Backup-gated SMART pending-sector remap policy */
    struct st9500_smart_remap_plan sr;
    assert(st9500_plan_smart_remap(0U, 4U, 0U, 0, &sr) == 0);
    assert(sr.remap_allowed == 0U && sr.health_status == 1U); /* backup required */
    assert(st9500_plan_smart_remap(0U, 4U, 0U, 1, &sr) == 0);
    assert(sr.remap_allowed == 1U && sr.health_status == 1U);
    assert(st9500_plan_smart_remap(0U, 0U, 1U, 1, &sr) == 0);
    assert(sr.health_status == 2U); /* CRITICAL */

    /* 7: AHCI + NCQ queue depth (ST9500325AS supports depth 32) */
    uint8_t ncq_ok = 0U, depth = 0U;
    assert(st9500_eval_ncq(AHCI_GHC_AE, AHCI_CAP_SNCQ, 31U, (1U << 8), &ncq_ok, &depth) == 0);
    assert(ncq_ok == 1U && depth == 32U);
    assert(st9500_eval_ncq(0U, AHCI_CAP_SNCQ, 31U, (1U << 8), &ncq_ok, &depth) == 0);
    assert(ncq_ok == 0U && depth == 1U);

    /* 8: Battery-safe Write-Back Cache policy */
    int fl = 0;
    assert(st9500_build_wcache_fis(1, 0, 10U, &fis, &fl) == 0);
    assert(fis.features == ATA_FEAT_WCACHE_OFF && fl == 1); /* critical battery -> safe */
    assert(st9500_build_wcache_fis(1, 1, 10U, &fis, &fl) == 0);
    assert(fis.features == ATA_FEAT_WCACHE_ON && fl == 0);  /* AC online -> fast WB */

    struct st9500_tune_plan tp;
    assert(st9500_build_tune_plan(0U, 0x00000023U, AHCI_GHC_AE, AHCI_CAP_SNCQ,
                                  31U, (1U << 8), 1, 80U, &tp) == 0);
    assert(tp.link_spd_gbps_x10 == 30U && tp.ncq_enabled == 1U &&
           tp.ncq_depth == 32U && tp.apm_disabled == 1U &&
           tp.alpm_disabled == 1U && tp.write_cache_on == 1U);

    assert(st9500_adaptive_readahead_kb(0U, 0U) == 0U);
    assert(st9500_adaptive_readahead_kb(2U, 0U) == 64U);
    assert(st9500_adaptive_readahead_kb(5U, 0U) == 128U);
    assert(st9500_adaptive_readahead_kb(10U, 0U) == 256U);
    assert(st9500_adaptive_readahead_kb(0U, 1U) == 256U);

    printf("st9500325as-core-test: PASS\n");
    return 0;
}
