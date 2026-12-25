#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ec_g560_core.h"

int main(void) {
    /* 1. Safety lock: blind EC fan writes MUST stay disabled. */
    assert(ec_g560_write_allowed() == 0);

    /* 2. DSDT-proven EC0.ERAM decoders against real EC6662.txt values. */
    assert(ec_g560_temp_byte_plausible(0x46U) == 1); /* CDTS = 70 C */
    assert(ec_g560_temp_byte_plausible(0x44U) == 1); /* SKTB = 68 C */
    assert(ec_g560_temp_byte_plausible(0xFFU) == 0);

    assert(ec_g560_cpu_temp_decikelvin(70U) == 3432U); /* 2732 + 700 = 70.0 C */
    assert(ec_g560_cpu_temp_decikelvin(0U) == 0U);
    assert(ec_g560_cpu_temp_decikelvin(200U) == 0U);

    assert(ec_g560_ac_online(0x23U) == 1); /* ADPT bit 5 set in both dumps */
    assert(ec_g560_ac_online(0x03U) == 0);
    assert(ec_g560_lid_bit(0x02U) == 1);
    assert(ec_g560_lid_bit(0x00U) == 0);

    assert(ec_g560_brightness_pct(0x0AU) == 100U); /* BRTS=10 in both dumps */
    assert(ec_g560_brightness_pct(0x05U) == 50U);
    assert(ec_g560_brightness_pct(0xFFU) == 100U);

    assert(ec_g560_rf_wifi_enabled(0x9FU) == 1); /* real EC6662 value */
    assert(ec_g560_rf_wifi_enabled(0x90U) == 0);

    /* 3. Verify exact real diff between EC6662.txt and 2-EC6662.rw.txt. */
    uint8_t s1[256], s2[256];
    memset(s1, 0, sizeof(s1));
    memset(s2, 0, sizeof(s2));
    s1[0x0EU] = 0x26U; s2[0x0EU] = 0x24U;
    s1[EC_G560_REG_SKTB] = 0x44U; s2[EC_G560_REG_SKTB] = 0x42U;
    s1[EC_G560_REG_EVTS] = 0x7FU; s2[EC_G560_REG_EVTS] = 0xDBU;
    s1[EC_G560_REG_EVTC] = 0x7AU; s2[EC_G560_REG_EVTC] = 0xD6U;
    s1[0xF0U] = 0x80U; s2[0xF0U] = 0x00U;

    struct ec_g560_diff_entry diffs[EC_G560_MAX_DIFFS];
    uint32_t n = ec_g560_diff_regs(s1, s2, diffs, EC_G560_MAX_DIFFS);
    assert(n == 5U);
    assert(diffs[0].offset == 0x0EU && diffs[0].delta == -2);
    assert(diffs[1].offset == 0xB3U && diffs[1].delta == -2);
    assert(diffs[2].offset == 0xB6U && diffs[2].delta == 92);
    assert(diffs[3].offset == 0xB7U && diffs[3].delta == 92);
    assert(diffs[4].offset == 0xF0U && diffs[4].delta == -128);

    /* Advisory battery conservation cap (60% / 80% / 100% + hysteresis) & NBFC fan plan. */
    assert(ec_g560_write_allowed() == 0); /* safety lock strictly enforced */
    assert(ec_g560_battery_should_charge(55U, EC_CHARGE_CONSERVE_60, 1) == 1);
    assert(ec_g560_battery_should_charge(60U, EC_CHARGE_CONSERVE_60, 1) == 0);
    assert(ec_g560_battery_should_charge(58U, EC_CHARGE_CONSERVE_60, 0) == 0); /* hysteresis */
    assert(ec_g560_battery_should_charge(79U, EC_CHARGE_BALANCED_80, 1) == 1);
    assert(ec_g560_battery_should_charge(80U, EC_CHARGE_BALANCED_80, 1) == 0);
    assert(ec_g560_plan_fan_pct(40U, EC_FAN_QUIET) == 30U);
    assert(ec_g560_plan_fan_pct(65U, EC_FAN_BALANCED) == 70U);
    assert(ec_g560_plan_fan_pct(85U, EC_FAN_QUIET) == 100U); /* emergency override */

    assert(ec_g560_thermal_throttle_step(70U, EC_THROTTLE_NONE) == EC_THROTTLE_NONE);
    assert(ec_g560_thermal_throttle_step(81U, EC_THROTTLE_NONE) == EC_THROTTLE_SOFT_PSTATE);
    assert(ec_g560_thermal_throttle_step(75U, EC_THROTTLE_SOFT_PSTATE) == EC_THROTTLE_SOFT_PSTATE);
    assert(ec_g560_thermal_throttle_step(72U, EC_THROTTLE_SOFT_PSTATE) == EC_THROTTLE_NONE);
    assert(ec_g560_thermal_throttle_step(87U, EC_THROTTLE_SOFT_PSTATE) == EC_THROTTLE_HARD_PROTECT);
    assert(ec_g560_thermal_throttle_step(80U, EC_THROTTLE_HARD_PROTECT) == EC_THROTTLE_HARD_PROTECT);
    assert(ec_g560_thermal_throttle_step(78U, EC_THROTTLE_HARD_PROTECT) == EC_THROTTLE_SOFT_PSTATE);
    assert(ec_g560_write_allowed() == 0); /* Safety lock preserved! */

    puts("ec-g560-core-test: PASS");
    return 0;
}
