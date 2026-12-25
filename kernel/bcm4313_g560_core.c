#include "bcm4313_g560_core.h"

int bcm4313_matches_g560_sku(uint16_t vendor, uint16_t device,
                             uint16_t subsys_vendor, uint16_t subsys_device) {
    if (vendor != BCM4313_PCI_VENDOR || device != BCM4313_PCI_DEVICE)
        return 0;
    if (subsys_vendor != 0U && subsys_vendor != BCM4313_SUBSYS_VENDOR)
        return 0;
    if (subsys_device != 0U && subsys_device != BCM4313_SUBSYS_DEVICE)
        return 0;
    return 1;
}

void bcm4313_decode_chipid(uint32_t reg_val, struct bcm4313_chip_info *out) {
    if (!out)
        return;
    out->chip_id = (uint16_t)(reg_val & 0xFFFFU);
    out->chip_rev = (uint8_t)((reg_val >> 16) & 0x0FU);
    out->pkg_opt = (uint8_t)((reg_val >> 20) & 0x0FU);
    out->chip_type = (uint8_t)((reg_val >> 28) & 0x0FU);
    out->is_bcm4313 = (uint8_t)(out->chip_id == BCM4313_CHIP_ID_VALUE ? 1U : 0U);
    out->fw_loaded = 0U;
    out->rf_enabled = 0U;
}

const char *bcm4313_bcma_core_name(uint16_t core_id) {
    switch (core_id) {
    case BCMA_CORE_CHIPCOMMON: return "chipcommon";
    case BCMA_CORE_80211_D11:  return "d11-80211";
    case BCMA_CORE_PCIE:       return "pcie";
    case BCMA_CORE_PMU:        return "pmu";
    default:                   return "unknown";
    }
}

int bcm4313_ready_for_rf_init(const struct bcm4313_chip_info *info) {
    if (!info)
        return 0;
    return info->is_bcm4313 && info->rf_enabled && info->fw_loaded;
}

uint32_t bcm4313_fw_hash_fnv1a(const uint8_t *data, uint32_t len) {
    uint32_t h = 2166136261U;
    if (!data)
        return h;
    for (uint32_t i = 0U; i < len; ++i) {
        h ^= (uint32_t)data[i];
        h *= 16777619U;
    }
    return h;
}

int bcm4313_validate_fw_blob(const struct bcm4313_fw_header *hdr,
                             const uint8_t *payload, uint32_t len,
                             struct bcm4313_chip_info *chip_io) {
    if (!hdr || !payload || !len || len > BCM4313_FW_MAX_BYTES)
        return -1;
    if (hdr->magic != BCM4313_FW_MAGIC || hdr->payload_len != len)
        return -1;
    if (bcm4313_fw_hash_fnv1a(payload, len) != hdr->fnv1a_hash)
        return -1;
    if (chip_io)
        chip_io->fw_loaded = 1U;
    return 0;
}

/* --- 802.11n Speed-Boost & Low-Latency Engine --- */

/* Exact IEEE 802.11n 1-stream MCS0..MCS7 PHY rates in Mbps x 10. */
static const uint16_t g_ht20_lgi_x10[8] = { 65, 130, 195, 260, 390, 520, 585, 650 };
static const uint16_t g_ht20_sgi_x10[8] = { 72, 144, 217, 289, 433, 578, 650, 722 };
static const uint16_t g_ht40_sgi_x10[8] = { 150, 300, 450, 600, 900, 1200, 1350, 1500 };

uint8_t bcm4313_plan_ampdu(uint32_t queued_frames, uint8_t loss_pct) {
    if (queued_frames <= 1U || loss_pct >= 35U)
        return 1U;
    uint8_t cap = (loss_pct >= 15U) ? 8U : ((loss_pct >= 5U) ? 16U : 32U);
    return (queued_frames < cap) ? (uint8_t)queued_frames : cap;
}

int bcm4313_select_mcs_rate(int8_t rssi_dbm, uint8_t loss_pct,
                            int allow_ht40, struct bcm4313_rate_plan *out) {
    if (!out)
        return -1;
    uint8_t mcs;
    if (rssi_dbm >= -55)      mcs = 7U;
    else if (rssi_dbm >= -62) mcs = 6U;
    else if (rssi_dbm >= -68) mcs = 5U;
    else if (rssi_dbm >= -73) mcs = 4U;
    else if (rssi_dbm >= -78) mcs = 3U;
    else if (rssi_dbm >= -83) mcs = 2U;
    else if (rssi_dbm >= -88) mcs = 1U;
    else                      mcs = 0U;

    /* Step down on elevated loss to avoid retry storms. */
    if (loss_pct >= 30U && mcs >= 3U)      mcs = (uint8_t)(mcs - 3U);
    else if (loss_pct >= 15U && mcs >= 2U) mcs = (uint8_t)(mcs - 2U);
    else if (loss_pct >= 8U && mcs >= 1U)  mcs = (uint8_t)(mcs - 1U);

    uint8_t sgi = (loss_pct < 10U && rssi_dbm >= -75) ? 1U : 0U;
    uint8_t ht40 = (allow_ht40 && sgi && rssi_dbm >= -65 && loss_pct < 5U) ? 1U : 0U;

    out->mcs_index = mcs;
    out->short_gi = sgi;
    out->ht40 = ht40;
    out->ampdu_max_mpdus = bcm4313_plan_ampdu(32U, loss_pct);
    out->phy_mbps_x10 = ht40 ? g_ht40_sgi_x10[mcs]
                             : (sgi ? g_ht20_sgi_x10[mcs] : g_ht20_lgi_x10[mcs]);
    out->reserved = 0U;
    return 0;
}

uint8_t bcm4313_pick_clean_channel(uint8_t score_ch1, uint8_t score_ch6,
                                   uint8_t score_ch11) {
    /* Lower interference score wins; ties prefer 1 -> 6 -> 11. */
    uint8_t best_ch = 1U;
    uint8_t best_sc = score_ch1;
    if (score_ch6 < best_sc) {
        best_ch = 6U;
        best_sc = score_ch6;
    }
    if (score_ch11 < best_sc)
        best_ch = 11U;
    return best_ch;
}

uint8_t bcm4313_power_mode(int streaming_active, int gaming_active,
                           uint32_t queued_tx) {
    if (streaming_active || gaming_active || queued_tx > 0U)
        return BCM4313_PM_CAM_ACTIVE;
    return BCM4313_PM_POWER_SAVE;
}

uint8_t bcm4313_wmm_ac_for_dscp(uint8_t dscp) {
    if (dscp >= 46U || dscp == 40U) /* EF / CS5 voice & real-time audio */
        return BCM4313_WMM_AC_VO;
    if (dscp >= 32U || dscp == 26U || dscp == 28U) /* AF3x/AF4x video */
        return BCM4313_WMM_AC_VI;
    if (dscp == 8U) /* CS1 background bulk */
        return BCM4313_WMM_AC_BK;
    return BCM4313_WMM_AC_BE;
}

int bcm4313_roam_decision(int8_t cur_rssi_dbm, int8_t cand_rssi_dbm,
                          uint32_t ms_since_last_roam, uint32_t min_dwell_ms)
{
    int32_t delta = (int32_t)cand_rssi_dbm - (int32_t)cur_rssi_dbm;
    if (cur_rssi_dbm <= -82 && delta >= 4) {
        return 1; /* Emergency roam off dying AP */
    }
    if (ms_since_last_roam < min_dwell_ms) {
        return 0; /* Anti-ping-pong dwell hysteresis */
    }
    return (delta >= 8 && cand_rssi_dbm >= -75) ? 1 : 0;
}

uint16_t bcm4313_rts_cts_threshold(uint8_t retry_pct, uint8_t air_busy_pct)
{
    if (retry_pct >= 25U || air_busy_pct >= 75U) {
        return 256U;  /* Aggressive hidden-node protection */
    }
    if (retry_pct >= 12U || air_busy_pct >= 50U) {
        return 512U;  /* Moderate RTS/CTS protection */
    }
    if (retry_pct >= 5U) {
        return 1024U;
    }
    return 2347U;     /* Off on clean channel (max throughput) */
}

enum bcm4313_link_action bcm4313_beacon_watchdog(uint16_t missed_beacons)
{
    if (missed_beacons >= 12U) {
        return BCM4313_LINK_ROAM_REASSOC;
    }
    if (missed_beacons >= 5U) {
        return BCM4313_LINK_PROBE_REQ;
    }
    return BCM4313_LINK_OK;
}
