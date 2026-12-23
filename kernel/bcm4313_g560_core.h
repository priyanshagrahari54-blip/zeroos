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

#endif
