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
