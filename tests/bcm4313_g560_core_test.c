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

    /* 4. External brcmsmac firmware blob validator (fail-closed on bad hash/magic). */
    const uint8_t fw_data[8] = { 0x10U, 0x20U, 0x30U, 0x40U, 0x50U, 0x60U, 0x70U, 0x80U };
    struct bcm4313_fw_header hdr = {
        BCM4313_FW_MAGIC, sizeof(fw_data), bcm4313_fw_hash_fnv1a(fw_data, sizeof(fw_data)), 1U
    };
    info.fw_loaded = 0U;
    assert(bcm4313_validate_fw_blob(&hdr, fw_data, sizeof(fw_data), &info) == 0);
    assert(info.fw_loaded == 1U);
    hdr.fnv1a_hash ^= 1U;
    assert(bcm4313_validate_fw_blob(&hdr, fw_data, sizeof(fw_data), &info) == -1);

    /* 5. Wi-Fi 802.11n speed-boost: MCS rate control, A-MPDU, channel, CAM, WMM. */
    struct bcm4313_rate_plan rp;
    assert(bcm4313_select_mcs_rate(-50, 0U, 0, &rp) == 0);
    assert(rp.mcs_index == 7U && rp.short_gi == 1U && rp.phy_mbps_x10 == 722U);
    assert(rp.ampdu_max_mpdus == 32U);
    assert(bcm4313_select_mcs_rate(-50, 0U, 1, &rp) == 0);
    assert(rp.ht40 == 1U && rp.phy_mbps_x10 == 1500U); /* 150 Mbps HT40-SGI! */
    assert(bcm4313_select_mcs_rate(-70, 20U, 1, &rp) == 0);
    assert(rp.ht40 == 0U && rp.mcs_index <= 3U); /* loss protection steps down */
    assert(bcm4313_plan_ampdu(10U, 2U) == 10U);
    assert(bcm4313_plan_ampdu(32U, 40U) == 1U);
    assert(bcm4313_pick_clean_channel(80U, 25U, 60U) == 6U);
    assert(bcm4313_power_mode(1, 0, 0U) == BCM4313_PM_CAM_ACTIVE);
    assert(bcm4313_power_mode(0, 0, 0U) == BCM4313_PM_POWER_SAVE);
    assert(bcm4313_wmm_ac_for_dscp(46U) == BCM4313_WMM_AC_VO);
    assert(bcm4313_wmm_ac_for_dscp(34U) == BCM4313_WMM_AC_VI);
    assert(bcm4313_wmm_ac_for_dscp(8U) == BCM4313_WMM_AC_BK);
    assert(bcm4313_wmm_ac_for_dscp(0U) == BCM4313_WMM_AC_BE);

    /* Roaming hysteresis, adaptive RTS/CTS & beacon watchdog. */
    assert(bcm4313_roam_decision(-70, -60, 1000U, 5000U) == 0); /* dwell block */
    assert(bcm4313_roam_decision(-70, -60, 6000U, 5000U) == 1); /* +10 dB roam */
    assert(bcm4313_roam_decision(-85, -78, 100U, 5000U) == 1);  /* dying AP rescue */
    assert(bcm4313_rts_cts_threshold(30U, 20U) == 256U);
    assert(bcm4313_rts_cts_threshold(1U, 10U) == 2347U);
    assert(bcm4313_beacon_watchdog(2U) == BCM4313_LINK_OK);
    assert(bcm4313_beacon_watchdog(6U) == BCM4313_LINK_PROBE_REQ);
    assert(bcm4313_beacon_watchdog(15U) == BCM4313_LINK_ROAM_REASSOC);

    puts("bcm4313-g560-core-test: PASS");
    return 0;
}
