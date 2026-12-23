#ifndef ZEROOS_G560_PROFILE_H
#define ZEROOS_G560_PROFILE_H

#include "types.h"

/*
 * Lenovo G560 Custom Driver Profile, Boot Safe-Mode Flags, Known-Device
 * Classifier & Thermal/EC Fan Watchdog Policy (freestanding, integer-only).
 *
 * Implements the locked G560 specification:
 *  - Runtime-dispatch single ISO (never hard-assumes a device exists).
 *  - Safe-mode cmdline flags for unbrickable bring-up & debugging.
 *  - Cool & Safe Early-Ramp thermal ladder: 50 / 65 / 80 / 92 C with
 *    hysteresis and mandatory EC watchdog auto-revert to BIOS Auto fan mode.
 *  - Read-only BD PROCHOT diagnostic warning (no blind hardware override).
 *  - Dev local guarded policy (unsigned local drivers allowed only when
 *    explicitly configured while memory guards stay unconditionally enabled).
 */

#define G560_CMDLINE_MAX_LEN 512U

/* Safe-mode / feature override bitflags parsed from Multiboot2 cmdline. */
#define G560_FLAG_SAFE_MODE      (1U << 0)  /* safe=1 */
#define G560_FLAG_NO_I915        (1U << 1)  /* no_i915 */
#define G560_FLAG_NO_HDA         (1U << 2)  /* no_hda */
#define G560_FLAG_NO_EHCI        (1U << 3)  /* no_ehci */
#define G560_FLAG_NO_NCQ         (1U << 4)  /* no_ncq */
#define G560_FLAG_NO_MSI         (1U << 5)  /* no_msi */
#define G560_FLAG_NO_WC          (1U << 6)  /* no_wc */
#define G560_FLAG_NO_EC_FAN      (1U << 7)  /* no_ec_fan */
#define G560_FLAG_NO_ZCACHE      (1U << 8)  /* no_zcache */
#define G560_FLAG_NO_ZAMF        (1U << 9)  /* no_zamf */
#define G560_FLAG_DEV_UNSIGNED   (1U << 10) /* dev_unsigned=1 */
#define G560_FLAG_ZBENCH         (1U << 11) /* zbench=1 */
#define G560_FLAG_FORCE_G560     (1U << 12) /* g560=1 */
#define G560_FLAG_DISABLE_G560   (1U << 13) /* g560=0 */

/* Default thermal policy ladder thresholds (degrees Celsius). */
#define G560_THERMAL_QUIET_MAX_C     50
#define G560_THERMAL_BALANCED_MAX_C  65
#define G560_THERMAL_RAMP_MAX_C      78
#define G560_THERMAL_THROTTLE_C      80
#define G560_THERMAL_CRITICAL_C      92
#define G560_THERMAL_HYSTERESIS_C     3

/* Locked memory/cache/audio policy constants (documented single source). */
#define G560_HDD_WRITEBACK_MIN_MS    250U
#define G560_HDD_WRITEBACK_MAX_MS    500U
#define G560_HDA_SAFE_BUFFER_MS       25U
#define G560_BOOT_TARGET_HDD_MIN_MS 6000U

/*
 * Verified physical Lenovo G560 (Model 20042) silicon snapshot
 * Source: RWEverything + msinfo32 (BIOS 29CN38WW V2.15, 2011-01-28).
 */
#define G560_VERIFIED_CPU_CPUID        0x00020655U /* Pentium P6100 2C/2T (no HT) */
#define G560_VERIFIED_RAM_MB           2048U       /* 1.87 GB OS-usable */
#define G560_VERIFIED_IGPU_BAR0_PHYS   0x90000000U /* Intel HD Ironlake MMIO */
#define G560_VERIFIED_IGPU_BAR2_PHYS   0x80000000U /* PF64 WC-safe aperture */
#define G560_VERIFIED_HDA_BAR0_PHYS    0x98400000U /* 8086:3B56 (IRQ22) */
#define G560_VERIFIED_LAN_BAR2_PHYS    0x92410000U /* 10EC:8136 REV_02 (BAR2!) */
#define G560_VERIFIED_AHCI_BAR5_PHYS   0x98405000U /* 8086:3B29 (ST9500325AS) */
#define G560_VERIFIED_ACPI_PM1A_CNT    0x0404U     /* DSDT _S5_ = 0x07 -> 0x3C00 */
#define G560_VERIFIED_ACPI_S5_TYPA     0x07U
#define G560_VERIFIED_ACPI_SCI_IRQ     9U
#define G560_VERIFIED_HPET_PHYS        0xFED00000U /* USE_PLATFORM_CLOCK=1 */
#define G560_VERIFIED_MCFG_ECAM_PHYS   0xE0000000U
#define G560_VERIFIED_PANEL_W          1366U
#define G560_VERIFIED_PANEL_H          768U
#define G560_VERIFIED_PANEL_HZ         59U
#define G560_VERIFIED_HDD_MODEL        "ST9500325AS"
#define G560_VERIFIED_TOUCHPAD_HID     "ETD0600"   /* Elantech PS/2 (NOT Synaptics) */
#define G560_BOOT_TARGET_HDD_MAX_MS 9000U
#define G560_ZCACHEX_IDLE_BUDGET_MB   24U
#define G560_IRQ_WAKE_TARGET_US       15U

struct g560_boot_flags {
    uint32_t mask;
    uint8_t max_cpus;      /* 0 = unspecified/all discovered */
    uint8_t thermal_mode;  /* 0 = cool_safe_early_ramp, 1 = quiet, 2 = turbo */
    uint8_t truncated;     /* 1 if cmdline exceeded G560_CMDLINE_MAX_LEN */
    uint8_t valid;
};

enum g560_thermal_state {
    G560_THERM_QUIET = 0,
    G560_THERM_BALANCED = 1,
    G560_THERM_EARLY_RAMP = 2,
    G560_THERM_THROTTLE = 3,
    G560_THERM_CRITICAL = 4
};

enum g560_fan_mode {
    G560_FAN_BIOS_AUTO = 0,
    G560_FAN_QUIET = 1,
    G560_FAN_BALANCED = 2,
    G560_FAN_EARLY_RAMP = 3,
    G560_FAN_MAX_EMERGENCY = 4
};

struct g560_thermal_gov {
    enum g560_thermal_state state;
    enum g560_fan_mode fan_mode;
    int32_t last_temp_c;
    uint64_t last_heartbeat_ms;
    uint32_t watchdog_timeout_ms;
    uint32_t transitions;
    uint32_t reverts_to_bios;
    uint8_t ec_override_allowed;
    uint8_t ec_override_active;
    uint8_t bd_prochot_warn;
    uint8_t on_ac_power;
};

enum g560_device_role {
    G560_DEV_UNKNOWN = 0,
    G560_DEV_IGPU_IRONLAKE,
    G560_DEV_DGPU_NVIDIA,
    G560_DEV_AHCI_HM55,
    G560_DEV_EHCI_HM55,
    G560_DEV_HDA_HM55,
    G560_DEV_LAN_REALTEK,
    G560_DEV_LAN_ATHEROS,
    G560_DEV_WIFI_ATHEROS,
    G560_DEV_WIFI_BROADCOM,
    G560_DEV_WIFI_INTEL,
    G560_DEV_QEMU_RTL8139
};

struct g560_pci_match {
    uint16_t vendor;
    uint16_t device;
    enum g560_device_role role;
    const char *name;
};

/* Parse bounded boot command line into structured flags. Safe on NULL/empty. */
int g560_parse_cmdline(const char *cmdline, uint32_t max_len,
                       struct g560_boot_flags *out);

/* Returns non-zero if a given feature flag is permitted under active boot flags. */
int g560_feature_enabled(const struct g560_boot_flags *flags, uint32_t disable_flag);

/* Thermal governor + EC custom fan curve watchdog (panic/timeout -> BIOS auto). */
int g560_thermal_init(struct g560_thermal_gov *gov, uint32_t watchdog_timeout_ms,
                      int ec_override_allowed, int on_ac_power);
int g560_thermal_update(struct g560_thermal_gov *gov, int32_t temp_c,
                        uint64_t now_ms, int bd_prochot_seen, int on_ac_power);
int g560_thermal_watchdog_check(struct g560_thermal_gov *gov, uint64_t now_ms);
void g560_thermal_revert_bios(struct g560_thermal_gov *gov);

/* Classify a discovered PCI vendor:device ID against known G560/QEMU silicon. */
enum g560_device_role g560_classify_pci(uint16_t vendor, uint16_t device,
                                        const char **name_out);

#endif
