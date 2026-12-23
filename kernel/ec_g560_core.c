#include "ec_g560_core.h"

int ec_g560_write_allowed(void) {
    /* Read-only safety lock: BIOS Auto fan control stays authoritative. */
    return 0;
}

int ec_g560_temp_byte_plausible(uint8_t raw) {
    return raw <= 115U;
}

uint16_t ec_g560_cpu_temp_decikelvin(uint8_t cdts) {
    if (cdts == 0U || cdts > 130U)
        return 0U;
    return (uint16_t)(EC_G560_TZ_ZERO_C_DK + (uint16_t)cdts * 10U);
}

int ec_g560_ac_online(uint8_t reg_a3) {
    return (reg_a3 & EC_G560_ADPT_AC_BIT) != 0U;
}

int ec_g560_lid_bit(uint8_t reg_9f) {
    return (reg_9f & EC_G560_LIDS_BIT) != 0U;
}

uint8_t ec_g560_brightness_pct(uint8_t brts) {
    uint32_t level = brts > 10U ? 10U : (uint32_t)brts;
    return (uint8_t)(level * 10U);
}

int ec_g560_rf_wifi_enabled(uint8_t reg_bb) {
    return (reg_bb & EC_G560_RF_WLEX_BIT) != 0U &&
           (reg_bb & EC_G560_RF_WLAT_BIT) != 0U;
}

uint32_t ec_g560_diff_regs(const uint8_t idle_dump[256],
                           const uint8_t load_dump[256],
                           struct ec_g560_diff_entry *out,
                           uint32_t max_out) {
    if (!idle_dump || !load_dump)
        return 0U;
    uint32_t found = 0U;
    for (uint32_t off = 0U; off < 256U; ++off) {
        if (idle_dump[off] == load_dump[off])
            continue;
        if (out && found < max_out) {
            out[found].offset = (uint8_t)off;
            out[found].idle_val = idle_dump[off];
            out[found].load_val = load_dump[off];
            out[found].delta = (int16_t)load_dump[off] - (int16_t)idle_dump[off];
        }
        found++;
    }
    return found;
}
