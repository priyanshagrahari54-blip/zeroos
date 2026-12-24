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

    /* Protected live display cannot be disabled or reset directly. */
    struct zdrv_control_op op = { ZDRV_IGPU_ILK, ZDRV_CMD_DISABLE, 0U, 0U, 0U };
    assert(zdrv_apply_cmd(&tbl, &op) == -1);
    op.cmd = ZDRV_CMD_RESET;
    assert(zdrv_apply_cmd(&tbl, &op) == -1);

    /* Lawful DRM stays fail-closed (never bypassed or spoofed). */
    op = (struct zdrv_control_op){ ZDRV_DRM_ZCDM, ZDRV_CMD_ENABLE, 0U, 0U, 1U };
    assert(zdrv_apply_cmd(&tbl, &op) == -2);
    op.cmd = ZDRV_CMD_MARK_FW_READY;
    assert(zdrv_apply_cmd(&tbl, &op) == -2);

    /* BCM4313 refuses active enable until verified external firmware is ready. */
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_ENABLE, 0U, 0U, 1U };
    assert(zdrv_apply_cmd(&tbl, &op) == -3);
    assert(strcmp(zdrv_state_label(zdrv_find_by_id_const(&tbl, ZDRV_WIFI_BCM4313)->state),
                  "NO_FW_BLOB") == 0);

    /* Channel validation accepts only clean non-overlapping 1/6/11. */
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_SET_VALUE, 0U, 0U, 3U };
    assert(zdrv_apply_cmd(&tbl, &op) == -1);
    op.value = 11U;
    assert(zdrv_apply_cmd(&tbl, &op) == 0);

    /* Once verified firmware blob is marked ready, BCM4313 enables cleanly. */
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_MARK_FW_READY, 0U, 0U, 1U };
    assert(zdrv_apply_cmd(&tbl, &op) == 0);
    op.cmd = ZDRV_CMD_ENABLE;
    assert(zdrv_apply_cmd(&tbl, &op) == 0);
    assert(zdrv_find_by_id_const(&tbl, ZDRV_WIFI_BCM4313)->state == ZDRV_STATE_ACTIVE);

    /* Audio volume clamps safely to 0..100; reset bumps counter. */
    op = (struct zdrv_control_op){ ZDRV_AUDIO_CX20585, ZDRV_CMD_SET_VALUE, 0U, 0U, 150U };
    assert(zdrv_apply_cmd(&tbl, &op) == 0);
    assert(zdrv_find_by_id_const(&tbl, ZDRV_AUDIO_CX20585)->primary_value == 100U);
    op.cmd = ZDRV_CMD_RESET;
    assert(zdrv_apply_cmd(&tbl, &op) == 0);
    assert(zdrv_find_by_id_const(&tbl, ZDRV_AUDIO_CX20585)->reset_count == 1U);

    struct zdrv_summary sum;
    assert(zdrv_get_summary(&tbl, &sum) == 0);
    assert(sum.total == ZDRV_ID_COUNT);
    assert(sum.unlicensed == 1U && sum.missing_blob == 0U && sum.errors == 0U);
    assert(sum.avg_health_pct >= 95U && sum.total_resets == 1U);

    puts("zdrv-ctl-core-test: PASS");
    return 0;
}
