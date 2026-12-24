#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zdrv_ctl_core.h"

int main(void) {
    struct zdrv_table tbl;
    zdrv_init_g560_catalog(&tbl);
    assert(tbl.count == ZDRV_ID_COUNT);
    assert(zdrv_count_by_class(&tbl, ZDRV_CLS_NETWORK) == 2U);
    assert(zdrv_count_by_class(&tbl, ZDRV_CLS_AUDIO) == 2U);
    assert(zdrv_count_by_class(&tbl, ZDRV_CLS_USB) == 2U);

    /* 1. Safety: protected live display cannot be disabled/reset. */
    struct zdrv_control_op op = { ZDRV_IGPU_ILK, ZDRV_CMD_DISABLE, 0U, 0U, 0U };
    assert(zdrv_apply_cmd(&tbl, &op) == -1);
    op.cmd = ZDRV_CMD_RESET;
    assert(zdrv_apply_cmd(&tbl, &op) == -1);

    /* 2. Fail-closed lawful DRM (never spoofed or bypassed). */
    op = (struct zdrv_control_op){ ZDRV_DRM_ZCDM, ZDRV_CMD_ENABLE, 0U, 0U, 1U };
    assert(zdrv_apply_cmd(&tbl, &op) == -2);
    op.cmd = ZDRV_CMD_MARK_FW_READY;
    assert(zdrv_apply_cmd(&tbl, &op) == -2);

    /* 3. BCM4313 honesty until verified external fw blob arrives. */
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_ENABLE, 0U, 0U, 1U };
    assert(zdrv_apply_cmd(&tbl, &op) == -3);
    assert(strcmp(zdrv_state_label(zdrv_find_by_id_const(&tbl, ZDRV_WIFI_BCM4313)->state),
                  "NO_FW_BLOB") == 0);
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_SET_VALUE, 0U, 0U, 11U };
    assert(zdrv_apply_cmd(&tbl, &op) == 0);
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_MARK_FW_READY, 0U, 0U, 1U };
    assert(zdrv_apply_cmd(&tbl, &op) == 0);
    op.cmd = ZDRV_CMD_ENABLE;
    assert(zdrv_apply_cmd(&tbl, &op) == 0);

    /* 4. One-click optimization profiles beat ECO perf score strictly. */
    assert(zdrv_apply_profile(&tbl, ZDRV_PROF_ECO_BATTERY) == 0);
    uint8_t eco_score = zdrv_calc_perf_score(&tbl);
    assert(zdrv_apply_profile(&tbl, ZDRV_PROF_TURBO_PERF) == 0);
    uint8_t turbo_score = zdrv_calc_perf_score(&tbl);
    assert(turbo_score > eco_score);
    assert(strcmp(zdrv_profile_label(tbl.active_profile), "TURBO") == 0);
    assert((zdrv_find_by_id_const(&tbl, ZDRV_WIFI_BCM4313)->flags &
            (1U << ZDRV_FLAG_HT40)) != 0U);

    /* 5. Custom per-driver tuning with safety clamping (Arrandale <= 95 C). */
    struct zdrv_tuning custom = {
        .priority = ZDRV_PRIO_REALTIME,
        .pinned_core = 2U,
        .tx_power_pct = 100U,
        .fan_curve_pct = 100U,
        .thermal_limit_c = 120U, /* must clamp to 95 */
        .auto_recover = 1U,
        .irq_coalesce_us = 0U,
        .dma_ring_depth = 512U,  /* must clamp to 256 */
        .poll_budget = 128U,
        .accent_rgb = 0x00FF5500U,
        .custom_label = "My Fast Wi-Fi"
    };
    assert(zdrv_set_tuning(&tbl, ZDRV_WIFI_BCM4313, &custom) == 0);
    const struct zdrv_entry *wifi = zdrv_find_by_id_const(&tbl, ZDRV_WIFI_BCM4313);
    assert(wifi->tuning.thermal_limit_c == 95U);
    assert(wifi->tuning.dma_ring_depth == 256U);
    assert(strcmp(wifi->tuning.custom_label, "My Fast Wi-Fi") == 0);

    /* 6. Transient error watchdog auto-recovery. */
    assert(zdrv_record_error(&tbl, ZDRV_LAN_RTL810XE, 1) == 1);
    assert(zdrv_find_by_id_const(&tbl, ZDRV_LAN_RTL810XE)->auto_recover_count == 1U);

    /* 7. Checksummed export/import persistence + corruption rejection. */
    struct zdrv_profile_blob blob;
    assert(zdrv_export_blob(&tbl, &blob) == 0);
    struct zdrv_table restored;
    zdrv_init_g560_catalog(&restored);
    assert(zdrv_import_blob(&restored, &blob) == 0);
    assert(strcmp(zdrv_find_by_id_const(&restored, ZDRV_WIFI_BCM4313)->tuning.custom_label,
                  "My Fast Wi-Fi") == 0);
    blob.fnv1a_checksum ^= 1U;
    assert(zdrv_import_blob(&restored, &blob) == -2);

    struct zdrv_summary sum;
    assert(zdrv_get_summary(&tbl, &sum) == 0);
    assert(sum.total == ZDRV_ID_COUNT && sum.total_auto_recovers == 1U);
    assert(sum.perf_score_pct == turbo_score);

    puts("zdrv-ctl-core-test: PASS");
    return 0;
}
