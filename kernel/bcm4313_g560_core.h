#ifndef ZEROOS_BCM4313_G560_CORE_H
#define ZEROOS_BCM4313_G560_CORE_H

#include "types.h"

/*
 * Broadcom BCM4313 802.11b/g/n Wi-Fi Core (Lenovo G560 Exact Installed SKU).
 *
 * Confirmed hardware ID from user laptop:
 *   PCI\VEN_14E4&DEV_4727&SUBSYS_051014E4&REV_01
 *   Architecture: BCMA / AI chip wrapper (brcmsmac family)
 *
 * Pure freestanding, integer-only, zero-heap logic core:
 *  - Exact SKU & subsystem matcher (14E4:4727, subsys 14E4:0510)
 *  - CHIPCOMMON chip-ID register decoder (0x4313, rev, package)
 *  - BCMA core-ID classifier (ChipCommon, D11 802.11 MAC, PCIe, PMU)
 *  - Hardware RF-kill / radio-enable helper
 *  - Honest firmware requirement gate (brcmsmac microcode blob needed for
 *    live 802.11n PHY/MAC association; zero silent fake wireless claims)
 */

#define BCM4313_PCI_VENDOR         0x14E4U
#define BCM4313_PCI_DEVICE         0x4727U
#define BCM4313_SUBSYS_VENDOR      0x14E4U
#define BCM4313_SUBSYS_DEVICE      0x0510U
#define BCM4313_CHIP_ID_VALUE      0x4313U

/* BCMA / ChipCommon register offsets within BAR0 (standard 0x0000 window). */
#define BCM4313_CC_CHIPID_REG      0x0000U
#define BCM4313_CC_CAPS_REG        0x0004U
#define BCM4313_CC_PMU_CTL_REG     0x0600U
#define BCM4313_CC_CHIPSTATUS_REG  0x002CU

/* Common BCMA core IDs used on BCM4313. */
#define BCMA_CORE_CHIPCOMMON       0x800U
#define BCMA_CORE_80211_D11        0x812U
#define BCMA_CORE_PCIE             0x820U
#define BCMA_CORE_PMU              0x827U

struct bcm4313_chip_info {
    uint16_t chip_id;
    uint8_t chip_rev;
    uint8_t pkg_opt;
    uint8_t chip_type; /* 1 = AI/BCMA */
    uint8_t is_bcm4313;
    uint8_t fw_loaded;
    uint8_t rf_enabled;
};

/* Match exact G560 installed Broadcom BCM4313 PCI + subsystem IDs. */
int bcm4313_matches_g560_sku(uint16_t vendor, uint16_t device,
                             uint16_t subsys_vendor, uint16_t subsys_device);

/* Decode ChipCommon CHIPID register (0x0000). */
void bcm4313_decode_chipid(uint32_t reg_val, struct bcm4313_chip_info *out);

/* Human-readable BCMA core name (or "unknown"). */
const char *bcm4313_bcma_core_name(uint16_t core_id);

/* Returns 1 only if chip is BCM4313, RF switch enabled, and microcode loaded. */
int bcm4313_ready_for_rf_init(const struct bcm4313_chip_info *info);

/* External brcmsmac microcode firmware validator (never fabricates blobs!). */
#define BCM4313_FW_MAGIC      0x42434D46U /* "BCMF" */
#define BCM4313_FW_MAX_BYTES  (512U * 1024U)

struct bcm4313_fw_header {
    uint32_t magic;
    uint32_t payload_len;
    uint32_t fnv1a_hash;
    uint32_t version;
};

uint32_t bcm4313_fw_hash_fnv1a(const uint8_t *data, uint32_t len);
int bcm4313_validate_fw_blob(const struct bcm4313_fw_header *hdr,
                             const uint8_t *payload, uint32_t len,
                             struct bcm4313_chip_info *chip_io);

/* --- Wi-Fi 802.11n Speed-Boost & Low-Latency Engine (BCM4313 1x1) --- */
#define BCM4313_PM_POWER_SAVE 0U /* beacon sleep (idle battery save) */
#define BCM4313_PM_CAM_ACTIVE 1U /* Constantly Awake Mode (zero lag!) */

#define BCM4313_WMM_AC_BK 0U /* Background */
#define BCM4313_WMM_AC_BE 1U /* Best Effort */
#define BCM4313_WMM_AC_VI 2U /* Video (YouTube/stream) */
#define BCM4313_WMM_AC_VO 3U /* Voice (earbuds/calls) */

struct bcm4313_rate_plan {
    uint8_t mcs_index;       /* 0..7 (802.11n 1x1) */
    uint8_t short_gi;        /* 1 = 400 ns Short Guard Interval */
    uint8_t ht40;            /* 1 = 40 MHz bonded channel when clean */
    uint8_t ampdu_max_mpdus; /* 1..32 aggregated TCP frames per burst */
    uint16_t phy_mbps_x10;   /* e.g. 722 = 72.2 Mbps, 1500 = 150.0 Mbps */
    uint16_t reserved;
};

/* Dynamic minstrel-style MCS0..MCS7 rate selector from RSSI & loss%. */
int bcm4313_select_mcs_rate(int8_t rssi_dbm, uint8_t loss_pct,
                            int allow_ht40, struct bcm4313_rate_plan *out);

/* A-MPDU aggregation planner (slashes CSMA/CA airtime overhead). */
uint8_t bcm4313_plan_ampdu(uint32_t queued_frames, uint8_t loss_pct);

/* Pick cleanest non-overlapping 2.4 GHz channel (1, 6, or 11). */
uint8_t bcm4313_pick_clean_channel(uint8_t score_ch1, uint8_t score_ch6,
                                   uint8_t score_ch11);

/* CAM power mode selector (disables beacon sleep during media/gaming). */
uint8_t bcm4313_power_mode(int streaming_active, int gaming_active,
                           uint32_t queued_tx);

/* WMM QoS Access Category classifier from IPv4 DSCP (0..63). */
uint8_t bcm4313_wmm_ac_for_dscp(uint8_t dscp);

/* --- Win7/10 Parity+: Roaming Hysteresis, RTS/CTS & Beacon Watchdog --- */
enum bcm4313_link_action {
    BCM4313_LINK_OK = 0,
    BCM4313_LINK_PROBE_REQ,
    BCM4313_LINK_ROAM_REASSOC
};

/* Roam only when candidate AP is significantly stronger (+8 dB) and dwell passed. */
int bcm4313_roam_decision(int8_t cur_rssi_dbm, int8_t cand_rssi_dbm,
                          uint32_t ms_since_last_roam, uint32_t min_dwell_ms);

/* Adaptive RTS/CTS threshold (bytes) protecting busy 2.4 GHz airwaves. */
uint16_t bcm4313_rts_cts_threshold(uint8_t retry_pct, uint8_t air_busy_pct);

/* Beacon-loss watchdog preventing silent Wi-Fi stalls on weak signal. */
enum bcm4313_link_action bcm4313_beacon_watchdog(uint16_t missed_beacons);

#endif
