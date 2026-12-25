#ifndef ZEROOS_EC_G560_CORE_H
#define ZEROOS_EC_G560_CORE_H

#include "types.h"

/*
 * Lenovo G560 (Model 20042) ACPI Embedded Controller Core
 * BIOS 29CN38WW (V2.15, 01/28/2011), Ports 0x66 / 0x62.
 *
 * EXACT DSDT-PROVEN `EC0.ERAM` REGISTER MAP (verified from AcpiTbls.rw.txt
 * against BOTH user snapshots EC6662.txt and 2-EC6662.rw.txt):
 *   0x05.0 : WINV   Windows/ACPI OS flag (0x01 in both dumps)
 *   0x9F.1 : LIDS   Lid switch status bit
 *   0xA3.2:0: OSTS  OS state (0x03)
 *   0xA3.5 : ADPT   AC adapter online (1 = plugged in; 0x23 in both dumps)
 *   0xAA   : TCNL   Thermal control
 *   0xAB   : TMPI   Thermal interval (0x08)
 *   0xAC   : TMSD   Thermal shutdown threshold (0x59 = 89 C)
 *   0xAD   : FASN[3:0] / FASU[7:4] fan speed notice / unit (0x18)
 *   0xAF   : MODE/FANS[2:1]/INIT/FAN1/FAN2/FANT/SKNM
 *   0xB0   : CTMP   CPU temp cache
 *   0xB2   : SKTA   Skin/board sensor A (0xFF = unused/masked)
 *   0xB3   : SKTB   Skin/board sensor B (0x44=68 C -> 0x42=66 C)
 *   0xB4   : SKTC   Skin/board sensor C
 *   0xB5   : CDTS   CPU Die Temp Sensor in C (TZ00._TMP = 2732 + CDTS*10; 0x46=70 C)
 *   0xB6   : EVTS   EC event status counter (0x7F -> 0xDB)
 *   0xB7   : EVTC   EC event code counter   (0x7A -> 0xD6)
 *   0xB8   : Wireless/BT/Camera flags (0x0C = CMEX | BTPS)
 *   0xB9   : BRTS   Backlight level 0..10 (10 * BRTS = %; 0x0A = 100%)
 *   0xBB   : RF bitmap (WLAT|BTAT|WLEX|BTEX|KLSW; 0x9F)
 *   0xC1   : BST0   Battery status flags (0x80)
 *   0xC2..0xD7 : Battery telemetry (BRC0, BSN0, BPV0, BDV0, BDC0, BFC0, GAU0, CYC0)
 *
 * SAFETY CONTRACT:
 *   Reads are safe & lock-free on EC 0x66/0x62 when serialized properly.
 *   `ec_g560_write_allowed()` stays STRICTLY 0 (BIOS Auto fan safety) until
 *   explicit verified fan-override policy + under-load thermal testing.
 */

#define EC_G560_PORT_SC       0x66U
#define EC_G560_PORT_DATA     0x62U
#define EC_G560_SC_OBF        (1U << 0)
#define EC_G560_SC_IBF        (1U << 1)
#define EC_G560_CMD_READ      0x80U
#define EC_G560_BIOS_VERSION  "29CN38WW"

/* DSDT-proven EC0.ERAM register offsets (100% verified). */
#define EC_G560_REG_WINV      0x05U
#define EC_G560_REG_LIDS      0x9FU /* bit 1 */
#define EC_G560_REG_ADPT      0xA3U /* bit 5 = AC online, bits 2:0 = OSTS */
#define EC_G560_REG_TMPI      0xABU
#define EC_G560_REG_TMSD      0xACU /* 89 C shutdown threshold (0x59) */
#define EC_G560_REG_FASN_FASU 0xADU
#define EC_G560_REG_FAN_FLAGS 0xAFU
#define EC_G560_REG_SKTA      0xB2U
#define EC_G560_REG_SKTB      0xB3U /* 68 C -> 66 C across user snapshots */
#define EC_G560_REG_CDTS      0xB5U /* CPU Die Temp C (TZ00._TMP = 2732+CDTS*10) */
#define EC_G560_REG_EVTS      0xB6U
#define EC_G560_REG_EVTC      0xB7U
#define EC_G560_REG_DEV_FLAGS 0xB8U
#define EC_G560_REG_BRTS      0xB9U /* Brightness 0..10 (10 * BRTS = %) */
#define EC_G560_REG_RF_KILL   0xBBU /* bit0=WLAT,1=BTAT,2=WLEX,3=BTEX,4=KLSW */
#define EC_G560_REG_BST0      0xC1U
#define EC_G560_REG_BRC0      0xC2U /* 16-bit remaining capacity */
#define EC_G560_REG_BPV0      0xC6U /* 16-bit present voltage */
#define EC_G560_REG_BDV0      0xC8U /* 16-bit design voltage */
#define EC_G560_REG_BDC0      0xCAU /* 16-bit design capacity */
#define EC_G560_REG_BFC0      0xCCU /* 16-bit full-charge capacity */
#define EC_G560_REG_GAU0      0xCEU /* 8-bit battery % gauge */
#define EC_G560_REG_CYC0      0xCFU /* 8-bit cycle count */

/* DSDT TZ00 thermal zone constants (0.1 Kelvin). */
#define EC_G560_TZ_ZERO_C_DK  2732U /* 0x0AAC */
#define EC_G560_TZ_CRT_DK     4002U /* 0x0FA2 = 127.0 C */

#define EC_G560_ADPT_AC_BIT   (1U << 5)
#define EC_G560_LIDS_BIT      (1U << 1)
#define EC_G560_RF_WLAT_BIT   (1U << 0)
#define EC_G560_RF_WLEX_BIT   (1U << 2)
#define EC_G560_RF_KLSW_BIT   (1U << 4)

/* Backward-compat aliases (legacy callers). */
#define EC_G560_REG_TEMP_A    0x0DU
#define EC_G560_REG_TEMP_B    0x0EU
#define EC_G560_REG_FLAG_C1   EC_G560_REG_BST0
#define EC_G560_REG_FLAG_F0   0xF0U

#define EC_G560_MAX_DIFFS     32U

struct ec_g560_diff_entry {
    uint8_t offset;
    uint8_t idle_val;
    uint8_t load_val;
    int16_t delta;
};

/* Always returns 0: BIOS Auto fan curve safety lock remains enforced. */
int ec_g560_write_allowed(void);

/* Sanity-check a Celsius thermal byte (0..115 C). */
int ec_g560_temp_byte_plausible(uint8_t raw);

/* Exact DSDT TZ00._TMP formula: returns temperature in 0.1 K (0 if invalid). */
uint16_t ec_g560_cpu_temp_decikelvin(uint8_t cdts);

/* Read-only bitfield decoders grounded in DSDT EC0.ERAM. */
int ec_g560_ac_online(uint8_t reg_a3);
int ec_g560_lid_bit(uint8_t reg_9f);
uint8_t ec_g560_brightness_pct(uint8_t brts);
int ec_g560_rf_wifi_enabled(uint8_t reg_bb);

/* Compare two 256-byte EC snapshots to isolate dynamic registers. */
uint32_t ec_g560_diff_regs(const uint8_t idle_dump[256],
                           const uint8_t load_dump[256],
                           struct ec_g560_diff_entry *out,
                           uint32_t max_out);

/* Lenovo Energy Management-style battery conservation policy (advisory only;
 * NEVER bypasses ec_g560_write_allowed() == 0 hardware write lock). */
enum ec_charge_mode {
    EC_CHARGE_FULL_100 = 0,
    EC_CHARGE_BALANCED_80,
    EC_CHARGE_CONSERVE_60
};

/* Returns 1 if battery should charge, 0 if conservation threshold reached
 * (3% hysteresis stops rapid trickle cycling). */
int ec_g560_battery_should_charge(uint8_t gauge_pct, enum ec_charge_mode mode,
                                  int currently_charging);

/* NBFC-style advisory fan curve planner (0..100%). Emergency 100% >= 85 C. */
enum ec_fan_profile {
    EC_FAN_QUIET = 0,
    EC_FAN_BALANCED,
    EC_FAN_TURBO
};

uint8_t ec_g560_plan_fan_pct(uint8_t cpu_temp_c, enum ec_fan_profile profile);

/* Advisory thermal throttle hysteresis guard (below DSDT TMSD=89 C; never
 * bypasses ec_g560_write_allowed() == 0 hardware lock). */
enum ec_throttle_level {
    EC_THROTTLE_NONE = 0,
    EC_THROTTLE_SOFT_PSTATE,
    EC_THROTTLE_HARD_PROTECT
};

enum ec_throttle_level ec_g560_thermal_throttle_step(uint8_t cpu_temp_c,
                                                     enum ec_throttle_level cur);

#endif
