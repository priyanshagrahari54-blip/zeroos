#include <assert.h>
#include <stdio.h>
#include "g560_profile.h"
#include "pat_wc.h"

int main(void) {
    struct g560_boot_flags flags;
    const char *name = 0;

    /* 1. Null / empty cmdline defaults cleanly. */
    assert(g560_parse_cmdline(0, 0, &flags) == 0);
    assert(flags.valid == 1U && flags.mask == 0U && flags.max_cpus == 0U);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_WC) == 1);

    /* 2. Selective disable flags + numeric params. */
    assert(g560_parse_cmdline("no_i915 no_ec_fan dev_unsigned=1 maxcpus=2 thermal_mode=2 zbench=1",
                              128U, &flags) == 0);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_I915) == 0);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_EC_FAN) == 0);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_HDA) == 1);
    assert((flags.mask & G560_FLAG_DEV_UNSIGNED) != 0U);
    assert((flags.mask & G560_FLAG_ZBENCH) != 0U);
    assert(flags.max_cpus == 2U && flags.thermal_mode == 2U);

    /* 3. safe=1 disables all optional fast paths. */
    assert(g560_parse_cmdline("safe=1", 64U, &flags) == 0);
    assert((flags.mask & G560_FLAG_SAFE_MODE) != 0U);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_WC) == 0);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_NCQ) == 0);
    assert(g560_feature_enabled(&flags, G560_FLAG_NO_MSI) == 0);

    /* 4. Out-of-range numeric values rejected safely, long cmdline flags truncated. */
    assert(g560_parse_cmdline("maxcpus=99 thermal_mode=9 g560=1 g560=0",
                              G560_CMDLINE_MAX_LEN + 64U, &flags) == 0);
    assert(flags.truncated == 1U);
    assert(flags.max_cpus == 0U && flags.thermal_mode == 0U);
    assert((flags.mask & G560_FLAG_DISABLE_G560) != 0U);
    assert((flags.mask & G560_FLAG_FORCE_G560) == 0U);

    /* 5. Thermal ladder 50/65/80/92 C + hysteresis + EC watchdog revert. */
    struct g560_thermal_gov gov;
    assert(g560_thermal_init(&gov, 1000U, 1, 1) == 0);
    assert(g560_thermal_update(&gov, 45, 100ULL, 0, 1) == 0);
    assert(gov.state == G560_THERM_QUIET && gov.fan_mode == G560_FAN_QUIET);

    assert(g560_thermal_update(&gov, 66, 200ULL, 0, 1) == 0);
    assert(gov.state == G560_THERM_EARLY_RAMP && gov.fan_mode == G560_FAN_EARLY_RAMP);

    /* Stay in early ramp inside hysteresis band (63..65 C). */
    assert(g560_thermal_update(&gov, 64, 300ULL, 0, 1) == 0);
    assert(gov.state == G560_THERM_EARLY_RAMP);

    /* Drop below hysteresis (65 - 3 = 62 C) -> balanced. */
    assert(g560_thermal_update(&gov, 62, 400ULL, 0, 1) == 0);
    assert(gov.state == G560_THERM_BALANCED);

    /* Throttle & critical escalate immediately, BD PROCHOT recorded read-only. */
    assert(g560_thermal_update(&gov, 81, 500ULL, 1, 1) == 0);
    assert(gov.state == G560_THERM_THROTTLE && gov.fan_mode == G560_FAN_MAX_EMERGENCY);
    assert(gov.bd_prochot_warn == 1U);

    assert(g560_thermal_update(&gov, 93, 600ULL, 0, 1) == 0);
    assert(gov.state == G560_THERM_CRITICAL && gov.bd_prochot_warn == 0U);

    /* Watchdog timeout auto-reverts EC fan override back to BIOS auto. */
    assert(g560_thermal_watchdog_check(&gov, 1000ULL) == 0);
    assert(g560_thermal_watchdog_check(&gov, 1600ULL) == 1);
    assert(gov.fan_mode == G560_FAN_BIOS_AUTO && gov.ec_override_active == 0U);
    assert(gov.reverts_to_bios == 1U);

    /* 6. PCI reference classifier. */
    assert(g560_classify_pci(0x8086U, 0x0046U, &name) == G560_DEV_IGPU_IRONLAKE);
    assert(g560_classify_pci(0x8086U, 0x3B56U, &name) == G560_DEV_HDA_HM55);
    assert(g560_classify_pci(0x168CU, 0x002BU, &name) == G560_DEV_WIFI_ATHEROS);
    assert(g560_classify_pci(0x10ECU, 0x8168U, &name) == G560_DEV_LAN_REALTEK);
    assert(g560_classify_pci(0x10ECU, 0x8139U, &name) == G560_DEV_QEMU_RTL8139);
    assert(g560_classify_pci(0xFFFFU, 0xFFFFU, &name) == G560_DEV_UNKNOWN);

    /* 7. IA32_PAT Write-Combining helper preserves UC slot 3 and sets WC slot 4. */
    uint64_t pat = pat_build_wc_msr(0ULL);
    assert(pat_decode_entry(pat, 0U) == ZEROOS_PAT_TYPE_WB);
    assert(pat_decode_entry(pat, 3U) == ZEROOS_PAT_TYPE_UC);
    assert(pat_msr_has_wc_slot4(pat) == 1);
    uint64_t pte_wc = pat_wc_pte_flags_4k(0x018ULL | 0x003ULL);
    assert((pte_wc & ZEROOS_VMM_PTE_PAT) != 0ULL);
    assert((pte_wc & ((1ULL << 3) | (1ULL << 4))) == 0ULL);
    assert(power_ctl_bd_prochot_active(1ULL) == 1);
    assert(power_ctl_bd_prochot_active(0ULL) == 0);

    puts("g560-profile-test: PASS");
    return 0;
}
