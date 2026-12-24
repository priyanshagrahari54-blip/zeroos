#include "zdrv_ctl_core.h"

static void zdrv_str_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    while (src && src[i] != '\0' && i + 1U < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static void zdrv_zero(void *ptr, uint32_t bytes) {
    uint8_t *p = (uint8_t *)ptr;
    for (uint32_t i = 0; i < bytes; ++i)
        p[i] = 0U;
}

static void zdrv_add_entry(struct zdrv_table *tbl, uint8_t id, uint8_t cls,
                           uint16_t vid, uint16_t did, uint8_t state,
                           uint8_t enabled, uint8_t fw_ready, uint8_t health,
                           uint32_t caps, uint32_t primary_val,
                           const char *name, const char *note) {
    if (!tbl || tbl->count >= ZDRV_MAX_DRIVERS)
        return;
    struct zdrv_entry *e = &tbl->entries[tbl->count++];
    zdrv_zero(e, (uint32_t)sizeof(*e));
    e->id = id;
    e->cls = cls;
    e->vendor_id = vid;
    e->device_id = did;
    e->state = state;
    e->enabled = enabled;
    e->power_mode = ZDRV_PWR_BALANCED;
    e->fw_ready = fw_ready;
    e->health_pct = health;
    e->caps = caps;
    e->primary_value = primary_val;
    zdrv_str_copy(e->name, name, (uint32_t)sizeof(e->name));
    zdrv_str_copy(e->status_note, note, (uint32_t)sizeof(e->status_note));
}

void zdrv_init_g560_catalog(struct zdrv_table *tbl) {
    if (!tbl)
        return;
    zdrv_zero(tbl, (uint32_t)sizeof(*tbl));

    zdrv_add_entry(tbl, ZDRV_IGPU_ILK, ZDRV_CLS_DISPLAY, 0x8086U, 0x0046U,
                   ZDRV_STATE_ACTIVE, 1U, 1U, 100U,
                   ZDRV_CAP_BRIGHTNESS | ZDRV_CAP_POWER_MODE | ZDRV_CAP_PROTECTED,
                   70U, "Intel Ironlake iGPU", "1366x768 flip ready");

    zdrv_add_entry(tbl, ZDRV_AUDIO_CX20585, ZDRV_CLS_AUDIO, 0x14F1U, 0x5069U,
                   ZDRV_STATE_ACTIVE, 1U, 1U, 100U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_VOLUME | ZDRV_CAP_AUDIO_ROUTE | ZDRV_CAP_POWER_MODE,
                   60U, "Conexant CX20585 HDA", "BDL+jack+EAPD ready");

    zdrv_add_entry(tbl, ZDRV_AUDIO_HDMI, ZDRV_CLS_AUDIO, 0x8086U, 0x2804U,
                   ZDRV_STATE_STANDBY, 1U, 1U, 95U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_VOLUME,
                   50U, "Intel HDMI Audio", "def_dev 0x05 ready");

    zdrv_add_entry(tbl, ZDRV_WIFI_BCM4313, ZDRV_CLS_NETWORK, 0x14E4U, 0x4727U,
                   ZDRV_STATE_MISSING_BLOB, 0U, 0U, 70U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_POWER_MODE | ZDRV_CAP_SPEED_BOOST,
                   6U, "Broadcom BCM4313 Wi-Fi", "802.11n engine; fw blob");

    zdrv_add_entry(tbl, ZDRV_LAN_RTL810XE, ZDRV_CLS_NETWORK, 0x10ECU, 0x8136U,
                   ZDRV_STATE_READY, 1U, 1U, 100U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_SPEED_BOOST | ZDRV_CAP_POWER_MODE,
                   1000U, "Realtek RTL810xE LAN", "100M Z-NAPI+BDP ready");

    zdrv_add_entry(tbl, ZDRV_BT_USB, ZDRV_CLS_BLUETOOTH, 0x0000U, 0x0000U,
                   ZDRV_STATE_READY, 1U, 1U, 95U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_AUDIO_ROUTE | ZDRV_CAP_POWER_MODE,
                   0U, "USB BT Earbuds Stack", "auto-scan HCI+A2DP");

    zdrv_add_entry(tbl, ZDRV_USB_EHCI, ZDRV_CLS_USB, 0x8086U, 0x3B3CU,
                   ZDRV_STATE_ACTIVE, 1U, 1U, 100U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_POWER_MODE,
                   2U, "Intel RMH EHCI (x2)", "LEGSUP+GET_DESC ready");

    zdrv_add_entry(tbl, ZDRV_USB_UHCI, ZDRV_CLS_USB, 0x8086U, 0x0000U,
                   ZDRV_STATE_READY, 1U, 1U, 100U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET,
                   4U, "USB UHCI Companion", "HID/BOT ready");

    zdrv_add_entry(tbl, ZDRV_TOUCHPAD_ETD, ZDRV_CLS_INPUT, 0x0000U, 0x0600U,
                   ZDRV_STATE_ACTIVE, 1U, 1U, 100U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_TOUCHPAD,
                   1U, "Elantech ETD0600 v3", "tap+2F scroll+palm");
    tbl->entries[ZDRV_TOUCHPAD_ETD].flags =
        (uint8_t)((1U << ZDRV_FLAG_TP_TAP) |
                  (1U << ZDRV_FLAG_TP_SCROLL2F) |
                  (1U << ZDRV_FLAG_TP_PALM));

    zdrv_add_entry(tbl, ZDRV_STORAGE_AHCI, ZDRV_CLS_STORAGE, 0x8086U, 0x3B29U,
                   ZDRV_STATE_ACTIVE, 1U, 1U, 98U,
                   ZDRV_CAP_POWER_MODE | ZDRV_CAP_PROTECTED,
                   98U, "HM55 AHCI / HDD", "ST9500325AS SMART 98%");

    zdrv_add_entry(tbl, ZDRV_EC_THERMAL, ZDRV_CLS_THERMAL, 0x0000U, 0x0C09U,
                   ZDRV_STATE_ACTIVE, 1U, 1U, 100U,
                   ZDRV_CAP_THERMAL_FAN | ZDRV_CAP_POWER_MODE | ZDRV_CAP_PROTECTED,
                   44U, "Lenovo EC0 Thermal", "0x66/0x62 BALANCED");

    zdrv_add_entry(tbl, ZDRV_MEDIA_ZDECODE, ZDRV_CLS_MEDIA, 0x0000U, 0x0001U,
                   ZDRV_STATE_READY, 1U, 1U, 100U,
                   ZDRV_CAP_ENABLE | ZDRV_CAP_RESET | ZDRV_CAP_NO_DOWNSCALE | ZDRV_CAP_POWER_MODE,
                   60U, "ZeroDecode-HD Engine", "hybrid 720p/1080p/4K");

    zdrv_add_entry(tbl, ZDRV_DRM_ZCDM, ZDRV_CLS_DRM, 0x0000U, 0x0000U,
                   ZDRV_STATE_UNLICENSED, 0U, 0U, 0U,
                   0U, 0U, "ZeroOS EME/CDM Gate", "fail-closed; no bypass");
}

struct zdrv_entry *zdrv_find_by_id(struct zdrv_table *tbl, uint8_t id) {
    if (!tbl)
        return 0;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        if (tbl->entries[i].id == id)
            return &tbl->entries[i];
    }
    return 0;
}

const struct zdrv_entry *zdrv_find_by_id_const(const struct zdrv_table *tbl, uint8_t id) {
    if (!tbl)
        return 0;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        if (tbl->entries[i].id == id)
            return &tbl->entries[i];
    }
    return 0;
}

int zdrv_apply_cmd(struct zdrv_table *tbl, const struct zdrv_control_op *op) {
    if (!tbl || !op)
        return -1;
    struct zdrv_entry *e = zdrv_find_by_id(tbl, op->id);
    if (!e) {
        tbl->cmd_rejected++;
        return -1;
    }

    switch (op->cmd) {
    case ZDRV_CMD_ENABLE:
        if (e->state == ZDRV_STATE_UNLICENSED) {
            tbl->cmd_rejected++;
            return -2; /* fail-closed: cannot enable unlicensed DRM */
        }
        if (!(e->caps & ZDRV_CAP_ENABLE)) {
            tbl->cmd_rejected++;
            return -1;
        }
        if (!e->fw_ready) {
            e->state = ZDRV_STATE_MISSING_BLOB;
            tbl->cmd_rejected++;
            return -3; /* honest: cannot pretend driver is active without fw */
        }
        e->enabled = 1U;
        e->state = ZDRV_STATE_ACTIVE;
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_DISABLE:
        if (!(e->caps & ZDRV_CAP_ENABLE) || (e->caps & ZDRV_CAP_PROTECTED)) {
            tbl->cmd_rejected++;
            return -1; /* keep live display/storage/EC protected */
        }
        e->enabled = 0U;
        e->state = ZDRV_STATE_OFF;
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_RESET:
        if (!(e->caps & ZDRV_CAP_RESET) || (e->caps & ZDRV_CAP_PROTECTED)) {
            tbl->cmd_rejected++;
            return -1;
        }
        e->reset_count++;
        e->error_count = 0U;
        e->ops_count++;
        if (e->state == ZDRV_STATE_ERROR && e->fw_ready)
            e->state = e->enabled ? ZDRV_STATE_ACTIVE : ZDRV_STATE_READY;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_SET_POWER:
        if (!(e->caps & ZDRV_CAP_POWER_MODE) || op->value > ZDRV_PWR_PERF_CAM) {
            tbl->cmd_rejected++;
            return -1;
        }
        e->power_mode = (uint8_t)op->value;
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_SET_VALUE:
        if (e->id == ZDRV_IGPU_ILK || e->id == ZDRV_AUDIO_CX20585 || e->id == ZDRV_AUDIO_HDMI) {
            e->primary_value = (op->value > 100U) ? 100U : op->value;
        } else if (e->id == ZDRV_WIFI_BCM4313) {
            if (op->value != 1U && op->value != 6U && op->value != 11U) {
                tbl->cmd_rejected++;
                return -1;
            }
            e->primary_value = op->value;
        } else {
            e->primary_value = op->value;
        }
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_SET_FLAG:
        if (op->param_idx > 7U) {
            tbl->cmd_rejected++;
            return -1;
        }
        if (op->value)
            e->flags = (uint8_t)(e->flags | (1U << op->param_idx));
        else
            e->flags = (uint8_t)(e->flags & ~(1U << op->param_idx));
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_MARK_FW_READY:
        if (e->state == ZDRV_STATE_UNLICENSED) {
            tbl->cmd_rejected++;
            return -2;
        }
        e->fw_ready = op->value ? 1U : 0U;
        if (e->fw_ready && e->state == ZDRV_STATE_MISSING_BLOB) {
            e->state = ZDRV_STATE_READY;
            e->health_pct = 100U;
            zdrv_str_copy(e->status_note, "fw verified; ready", (uint32_t)sizeof(e->status_note));
        } else if (!e->fw_ready && e->id == ZDRV_WIFI_BCM4313) {
            e->enabled = 0U;
            e->state = ZDRV_STATE_MISSING_BLOB;
            e->health_pct = 70U;
        }
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    default:
        tbl->cmd_rejected++;
        return -1;
    }
}

int zdrv_get_summary(const struct zdrv_table *tbl, struct zdrv_summary *out) {
    if (!tbl || !out)
        return -1;
    zdrv_zero(out, (uint32_t)sizeof(*out));
    uint32_t health_sum = 0U;
    uint32_t health_cnt = 0U;
    out->total = (uint8_t)tbl->count;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        const struct zdrv_entry *e = &tbl->entries[i];
        out->total_ops += e->ops_count;
        out->total_resets += e->reset_count;
        if (e->state != ZDRV_STATE_UNLICENSED) {
            health_sum += e->health_pct;
            health_cnt++;
        }
        switch (e->state) {
        case ZDRV_STATE_ACTIVE:       out->active++; break;
        case ZDRV_STATE_READY:        out->ready++; break;
        case ZDRV_STATE_STANDBY:      out->standby++; break;
        case ZDRV_STATE_OFF:          out->off++; break;
        case ZDRV_STATE_MISSING_BLOB: out->missing_blob++; break;
        case ZDRV_STATE_UNLICENSED:   out->unlicensed++; break;
        case ZDRV_STATE_ERROR:        out->errors++; break;
        default: break;
        }
    }
    out->avg_health_pct = health_cnt ? (uint8_t)(health_sum / health_cnt) : 0U;
    return 0;
}

uint32_t zdrv_count_by_class(const struct zdrv_table *tbl, uint8_t cls) {
    if (!tbl)
        return 0U;
    uint32_t n = 0U;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        if (tbl->entries[i].cls == cls)
            n++;
    }
    return n;
}

const char *zdrv_state_label(uint8_t state) {
    switch (state) {
    case ZDRV_STATE_OFF:          return "OFF";
    case ZDRV_STATE_STANDBY:      return "STANDBY";
    case ZDRV_STATE_READY:        return "READY";
    case ZDRV_STATE_ACTIVE:       return "ACTIVE";
    case ZDRV_STATE_ERROR:        return "ERROR";
    case ZDRV_STATE_MISSING_BLOB: return "NO_FW_BLOB";
    case ZDRV_STATE_UNLICENSED:   return "UNLICENSED";
    default:                      return "UNKNOWN";
    }
}

const char *zdrv_class_label(uint8_t cls) {
    switch (cls) {
    case ZDRV_CLS_DISPLAY:   return "Display";
    case ZDRV_CLS_AUDIO:     return "Audio";
    case ZDRV_CLS_NETWORK:   return "Network";
    case ZDRV_CLS_BLUETOOTH: return "Bluetooth";
    case ZDRV_CLS_USB:       return "USB";
    case ZDRV_CLS_INPUT:     return "Input";
    case ZDRV_CLS_STORAGE:   return "Storage";
    case ZDRV_CLS_THERMAL:   return "Thermal/EC";
    case ZDRV_CLS_MEDIA:     return "Media";
    case ZDRV_CLS_DRM:       return "DRM/CDM";
    default:                 return "Other";
    }
}
