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

static uint64_t ec_read_le64(const uint8_t *p) {
    return (uint64_t)p[0] |
           ((uint64_t)p[1] << 8) |
           ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) |
           ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) |
           ((uint64_t)p[7] << 56);
}

uint32_t ec_g560_diff_regs(const uint8_t idle_dump[256],
                           const uint8_t load_dump[256],
                           struct ec_g560_diff_entry *out,
                           uint32_t max_out) {
    if (!idle_dump || !load_dump)
        return 0U;
    uint32_t found = 0U;
    /* 64-bit word scan skips 8 unchanged EC registers per iteration. */
    for (uint32_t off = 0U; off < 256U; off += 8U) {
        uint64_t a = ec_read_le64(idle_dump + off);
        uint64_t b = ec_read_le64(load_dump + off);
        uint64_t x = a ^ b;
        if (x == 0ULL)
            continue;
        for (uint32_t k = 0U; k < 8U; ++k) {
            if (((x >> (k * 8U)) & 0xFFULL) == 0ULL)
                continue;
            uint32_t idx = off + k;
            if (out && found < max_out) {
                out[found].offset = (uint8_t)idx;
                out[found].idle_val = idle_dump[idx];
                out[found].load_val = load_dump[idx];
                out[found].delta = (int16_t)load_dump[idx] - (int16_t)idle_dump[idx];
            }
            found++;
        }
    }
    return found;
}

int ec_g560_battery_should_charge(uint8_t gauge_pct, enum ec_charge_mode mode,
                                  int currently_charging) {
    uint8_t cap = 100U;
    if (mode == EC_CHARGE_BALANCED_80)
        cap = 80U;
    else if (mode == EC_CHARGE_CONSERVE_60)
        cap = 60U;
    if (gauge_pct >= cap)
        return 0;
    if (!currently_charging && cap < 100U && gauge_pct + 3U > cap)
        return 0; /* 3% hysteresis prevents micro-cycling */
    return 1;
}

uint8_t ec_g560_plan_fan_pct(uint8_t cpu_temp_c, enum ec_fan_profile profile) {
    /* Hardware thermal safety: emergency full fan at >= 85 C (TMSD = 89 C). */
    if (cpu_temp_c >= 85U)
        return 100U;
    uint8_t base = (profile == EC_FAN_TURBO) ? 60U :
                   ((profile == EC_FAN_BALANCED) ? 40U : 30U);
    if (cpu_temp_c <= 45U)
        return base;
    uint32_t span = (uint32_t)(cpu_temp_c - 45U);
    uint32_t ramp = (uint32_t)base + (span * (uint32_t)(100U - base)) / 40U;
    return (uint8_t)(ramp > 100U ? 100U : ramp);
}

enum ec_throttle_level ec_g560_thermal_throttle_step(uint8_t cpu_temp_c,
                                                     enum ec_throttle_level cur)
{
    /* Hysteresis band prevents P-state oscillation near TMSD = 89 C. */
    if (cpu_temp_c >= 86U) {
        return EC_THROTTLE_HARD_PROTECT;
    }
    if (cur == EC_THROTTLE_HARD_PROTECT) {
        return (cpu_temp_c <= 78U) ? EC_THROTTLE_SOFT_PSTATE
                                   : EC_THROTTLE_HARD_PROTECT;
    }
    if (cpu_temp_c >= 80U) {
        return EC_THROTTLE_SOFT_PSTATE;
    }
    if (cur == EC_THROTTLE_SOFT_PSTATE && cpu_temp_c <= 72U) {
        return EC_THROTTLE_NONE;
    }
    return cur;
}
