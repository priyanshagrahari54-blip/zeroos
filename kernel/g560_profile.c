#include "g560_profile.h"

/* Known Lenovo G560 + HM55 + QEMU reference silicon table. Never assumed
 * present: used strictly for runtime capability classification after PCI scan. */
static const struct g560_pci_match g560_pci_table[] = {
    { 0x8086U, 0x0046U, G560_DEV_IGPU_IRONLAKE, "Intel HD Ironlake (Arrandale)" },
    { 0x8086U, 0x0042U, G560_DEV_IGPU_IRONLAKE, "Intel HD Ironlake (Desktop)" },
    { 0x10DEU, 0x0A70U, G560_DEV_DGPU_NVIDIA,   "NVIDIA GeForce 310M" },
    { 0x10DEU, 0x0A75U, G560_DEV_DGPU_NVIDIA,   "NVIDIA GeForce 310M (alt)" },
    { 0x10DEU, 0x0A74U, G560_DEV_DGPU_NVIDIA,   "NVIDIA GeForce G210M" },
    { 0x8086U, 0x3B29U, G560_DEV_AHCI_HM55,     "Intel HM55 SATA AHCI" },
    { 0x8086U, 0x3B2FU, G560_DEV_AHCI_HM55,     "Intel HM55 SATA AHCI (alt)" },
    { 0x8086U, 0x3B34U, G560_DEV_EHCI_HM55,     "Intel HM55 USB2 EHCI #1" },
    { 0x8086U, 0x3B3CU, G560_DEV_EHCI_HM55,     "Intel HM55 USB2 EHCI #2" },
    { 0x8086U, 0x3B56U, G560_DEV_HDA_HM55,      "Intel HM55 HD Audio" },
    { 0x10ECU, 0x8136U, G560_DEV_LAN_REALTEK,   "Realtek RTL810xE Fast Ethernet" },
    { 0x10ECU, 0x8168U, G560_DEV_LAN_REALTEK,   "Realtek RTL8168/8111 Gigabit" },
    { 0x1969U, 0x1062U, G560_DEV_LAN_ATHEROS,   "Atheros AR8132 Fast Ethernet" },
    { 0x1969U, 0x2060U, G560_DEV_LAN_ATHEROS,   "Atheros AR8152 v1.1" },
    { 0x1969U, 0x2062U, G560_DEV_LAN_ATHEROS,   "Atheros AR8152 v2.0" },
    { 0x1969U, 0x1083U, G560_DEV_LAN_ATHEROS,   "Atheros AR8151 Gigabit" },
    { 0x168CU, 0x002BU, G560_DEV_WIFI_ATHEROS,  "Atheros AR9285 802.11b/g/n" },
    { 0x14E4U, 0x4727U, G560_DEV_WIFI_BROADCOM, "Broadcom BCM4313 802.11b/g/n" },
    { 0x8086U, 0x0083U, G560_DEV_WIFI_INTEL,    "Intel Centrino Wireless-N 1000" },
    { 0x8086U, 0x0084U, G560_DEV_WIFI_INTEL,    "Intel Centrino Wireless-N 1000 (alt)" },
    { 0x10ECU, 0x8139U, G560_DEV_QEMU_RTL8139,  "Realtek RTL8139 (QEMU/Legacy)" }
};

static int tok_eq(const char *s, uint32_t len, const char *lit) {
    uint32_t i = 0;
    while (i < len && lit[i] != '\0') {
        if (s[i] != lit[i])
            return 0;
        i++;
    }
    return i == len && lit[i] == '\0';
}

static int tok_starts_u8(const char *s, uint32_t len, const char *prefix,
                         uint8_t *val_out) {
    uint32_t i = 0;
    while (prefix[i] != '\0') {
        if (i >= len || s[i] != prefix[i])
            return 0;
        i++;
    }
    if (i >= len)
        return 0;
    uint32_t v = 0;
    while (i < len) {
        char c = s[i++];
        if (c < '0' || c > '9')
            return 0;
        v = v * 10U + (uint32_t)(c - '0');
        if (v > 255U)
            return 0;
    }
    *val_out = (uint8_t)v;
    return 1;
}

static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int g560_parse_cmdline(const char *cmdline, uint32_t max_len,
                       struct g560_boot_flags *out) {
    if (!out)
        return -1;
    out->mask = 0U;
    out->max_cpus = 0U;
    out->thermal_mode = 0U;
    out->truncated = 0U;
    out->valid = 1U;

    if (!cmdline || max_len == 0U)
        return 0;

    uint32_t limit = max_len;
    if (limit > G560_CMDLINE_MAX_LEN) {
        limit = G560_CMDLINE_MAX_LEN;
        out->truncated = 1U;
    }

    uint32_t pos = 0;
    while (pos < limit && cmdline[pos] != '\0') {
        while (pos < limit && cmdline[pos] != '\0' && is_space(cmdline[pos]))
            pos++;
        uint32_t start = pos;
        while (pos < limit && cmdline[pos] != '\0' && !is_space(cmdline[pos]))
            pos++;
        uint32_t len = pos - start;
        if (len == 0U)
            continue;
        const char *tok = cmdline + start;
        uint8_t num = 0;

        if (tok_eq(tok, len, "safe=1") || tok_eq(tok, len, "safe")) {
            out->mask |= G560_FLAG_SAFE_MODE | G560_FLAG_NO_I915 |
                         G560_FLAG_NO_HDA | G560_FLAG_NO_EHCI |
                         G560_FLAG_NO_NCQ | G560_FLAG_NO_MSI |
                         G560_FLAG_NO_WC | G560_FLAG_NO_EC_FAN |
                         G560_FLAG_NO_ZCACHE | G560_FLAG_NO_ZAMF;
        } else if (tok_eq(tok, len, "no_i915")) {
            out->mask |= G560_FLAG_NO_I915;
        } else if (tok_eq(tok, len, "no_hda")) {
            out->mask |= G560_FLAG_NO_HDA;
        } else if (tok_eq(tok, len, "no_ehci")) {
            out->mask |= G560_FLAG_NO_EHCI;
        } else if (tok_eq(tok, len, "no_ncq")) {
            out->mask |= G560_FLAG_NO_NCQ;
        } else if (tok_eq(tok, len, "no_msi")) {
            out->mask |= G560_FLAG_NO_MSI;
        } else if (tok_eq(tok, len, "no_wc")) {
            out->mask |= G560_FLAG_NO_WC;
        } else if (tok_eq(tok, len, "no_ec_fan")) {
            out->mask |= G560_FLAG_NO_EC_FAN;
        } else if (tok_eq(tok, len, "no_zcache")) {
            out->mask |= G560_FLAG_NO_ZCACHE;
        } else if (tok_eq(tok, len, "no_zamf")) {
            out->mask |= G560_FLAG_NO_ZAMF;
        } else if (tok_eq(tok, len, "dev_unsigned=1")) {
            out->mask |= G560_FLAG_DEV_UNSIGNED;
        } else if (tok_eq(tok, len, "zbench=1")) {
            out->mask |= G560_FLAG_ZBENCH;
        } else if (tok_eq(tok, len, "g560=1")) {
            out->mask |= G560_FLAG_FORCE_G560;
            out->mask &= ~G560_FLAG_DISABLE_G560;
        } else if (tok_eq(tok, len, "g560=0")) {
            out->mask |= G560_FLAG_DISABLE_G560;
            out->mask &= ~G560_FLAG_FORCE_G560;
        } else if (tok_starts_u8(tok, len, "maxcpus=", &num)) {
            if (num >= 1U && num <= 64U)
                out->max_cpus = num;
        } else if (tok_starts_u8(tok, len, "thermal_mode=", &num)) {
            if (num <= 2U)
                out->thermal_mode = num;
        }
    }
    return 0;
}

int g560_feature_enabled(const struct g560_boot_flags *flags, uint32_t disable_flag) {
    if (!flags || !flags->valid)
        return 0;
    if ((flags->mask & G560_FLAG_SAFE_MODE) != 0U)
        return 0;
    return (flags->mask & disable_flag) == 0U;
}

int g560_thermal_init(struct g560_thermal_gov *gov, uint32_t watchdog_timeout_ms,
                      int ec_override_allowed, int on_ac_power) {
    if (!gov || watchdog_timeout_ms == 0U)
        return -1;
    gov->state = G560_THERM_QUIET;
    gov->fan_mode = G560_FAN_BIOS_AUTO;
    gov->last_temp_c = 0;
    gov->last_heartbeat_ms = 0ULL;
    gov->watchdog_timeout_ms = watchdog_timeout_ms;
    gov->transitions = 0U;
    gov->reverts_to_bios = 0U;
    gov->ec_override_allowed = ec_override_allowed ? 1U : 0U;
    gov->ec_override_active = 0U;
    gov->bd_prochot_warn = 0U;
    gov->on_ac_power = on_ac_power ? 1U : 0U;
    return 0;
}

static enum g560_thermal_state next_state_with_hysteresis(
    enum g560_thermal_state cur, int32_t t) {
    /* Immediate upward transitions (never delay cooling!). */
    if (t >= G560_THERMAL_CRITICAL_C)
        return G560_THERM_CRITICAL;
    if (t >= G560_THERMAL_THROTTLE_C)
        return G560_THERM_THROTTLE;
    if (t >= G560_THERMAL_BALANCED_MAX_C && cur < G560_THERM_EARLY_RAMP)
        return G560_THERM_EARLY_RAMP;
    if (t >= G560_THERMAL_QUIET_MAX_C && cur < G560_THERM_BALANCED)
        return G560_THERM_BALANCED;

    /* Hysteresis downward transitions (prevent fan oscillation). */
    if (cur == G560_THERM_CRITICAL && t <= G560_THERMAL_CRITICAL_C - G560_THERMAL_HYSTERESIS_C)
        return G560_THERM_THROTTLE;
    if (cur == G560_THERM_THROTTLE && t <= G560_THERMAL_THROTTLE_C - G560_THERMAL_HYSTERESIS_C)
        return G560_THERM_EARLY_RAMP;
    if (cur == G560_THERM_EARLY_RAMP && t <= G560_THERMAL_BALANCED_MAX_C - G560_THERMAL_HYSTERESIS_C)
        return G560_THERM_BALANCED;
    if (cur == G560_THERM_BALANCED && t <= G560_THERMAL_QUIET_MAX_C - G560_THERMAL_HYSTERESIS_C)
        return G560_THERM_QUIET;

    return cur;
}

static enum g560_fan_mode fan_for_state(enum g560_thermal_state s, int override_ok) {
    if (!override_ok)
        return G560_FAN_BIOS_AUTO;
    switch (s) {
    case G560_THERM_QUIET:      return G560_FAN_QUIET;
    case G560_THERM_BALANCED:   return G560_FAN_BALANCED;
    case G560_THERM_EARLY_RAMP: return G560_FAN_EARLY_RAMP;
    case G560_THERM_THROTTLE:   return G560_FAN_MAX_EMERGENCY;
    case G560_THERM_CRITICAL:   return G560_FAN_MAX_EMERGENCY;
    default:                    return G560_FAN_BIOS_AUTO;
    }
}

int g560_thermal_update(struct g560_thermal_gov *gov, int32_t temp_c,
                        uint64_t now_ms, int bd_prochot_seen, int on_ac_power) {
    if (!gov || temp_c < -20 || temp_c > 125)
        return -1;
    enum g560_thermal_state next = next_state_with_hysteresis(gov->state, temp_c);
    if (next != gov->state) {
        gov->state = next;
        gov->transitions++;
    }
    gov->last_temp_c = temp_c;
    gov->last_heartbeat_ms = now_ms;
    gov->on_ac_power = on_ac_power ? 1U : 0U;
    /* Read-only warning: never silently clear hardware BD PROCHOT. */
    gov->bd_prochot_warn = bd_prochot_seen ? 1U : 0U;

    if (gov->ec_override_allowed) {
        gov->fan_mode = fan_for_state(gov->state, 1);
        gov->ec_override_active = 1U;
    } else {
        gov->fan_mode = G560_FAN_BIOS_AUTO;
        gov->ec_override_active = 0U;
    }
    return 0;
}

void g560_thermal_revert_bios(struct g560_thermal_gov *gov) {
    if (!gov)
        return;
    gov->fan_mode = G560_FAN_BIOS_AUTO;
    if (gov->ec_override_active) {
        gov->ec_override_active = 0U;
        gov->reverts_to_bios++;
    }
}

int g560_thermal_watchdog_check(struct g560_thermal_gov *gov, uint64_t now_ms) {
    if (!gov)
        return -1;
    if (!gov->ec_override_active)
        return 0;
    if (now_ms >= gov->last_heartbeat_ms &&
        (now_ms - gov->last_heartbeat_ms) >= (uint64_t)gov->watchdog_timeout_ms) {
        g560_thermal_revert_bios(gov);
        return 1; /* reverted */
    }
    return 0;
}

enum g560_device_role g560_classify_pci(uint16_t vendor, uint16_t device,
                                        const char **name_out) {
    uint32_t count = (uint32_t)(sizeof(g560_pci_table) / sizeof(g560_pci_table[0]));
    for (uint32_t i = 0; i < count; ++i) {
        if (g560_pci_table[i].vendor == vendor &&
            g560_pci_table[i].device == device) {
            if (name_out)
                *name_out = g560_pci_table[i].name;
            return g560_pci_table[i].role;
        }
    }
    if (name_out)
        *name_out = "Unknown PCI device";
    return G560_DEV_UNKNOWN;
}
