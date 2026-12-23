#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "bcm4313_g560_core.h"

int main(void) {
    /* 1. Exact G560 installed Broadcom BCM4313 SKU matching. */
    assert(bcm4313_matches_g560_sku(0x14E4U, 0x4727U, 0x14E4U, 0x0510U) == 1);
    assert(bcm4313_matches_g560_sku(0x14E4U, 0x4727U, 0U, 0U) == 1);
    assert(bcm4313_matches_g560_sku(0x14E4U, 0x4727U, 0x1028U, 0x0010U) == 0);
    assert(bcm4313_matches_g560_sku(0x168CU, 0x002BU, 0U, 0U) == 0);

    /* 2. CHIPCOMMON CHIPID register decoding (0x4313 rev 1 AI/BCMA). */
    struct bcm4313_chip_info info;
    bcm4313_decode_chipid(0x10014313U, &info);
    assert(info.chip_id == 0x4313U);
    assert(info.chip_rev == 1U);
    assert(info.chip_type == 1U);
    assert(info.is_bcm4313 == 1U);
    assert(bcm4313_ready_for_rf_init(&info) == 0); /* no firmware yet */

    info.rf_enabled = 1U;
    info.fw_loaded = 1U;
    assert(bcm4313_ready_for_rf_init(&info) == 1);

    /* 3. BCMA core classifier. */
    assert(strcmp(bcm4313_bcma_core_name(BCMA_CORE_CHIPCOMMON), "chipcommon") == 0);
    assert(strcmp(bcm4313_bcma_core_name(BCMA_CORE_80211_D11), "d11-80211") == 0);
    assert(strcmp(bcm4313_bcma_core_name(BCMA_CORE_PMU), "pmu") == 0);
    assert(strcmp(bcm4313_bcma_core_name(0x999U), "unknown") == 0);

    puts("bcm4313-g560-core-test: PASS");
    return 0;
}
