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

static uint32_t zdrv_clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint32_t zdrv_fnv1a(const void *data, uint32_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < len; ++i) {
        h ^= (uint32_t)p[i];
        h *= 16777619U;
    }
    return h;
}

static void zdrv_default_tuning(uint8_t id, struct zdrv_tuning *t) {
    zdrv_zero(t, (uint32_t)sizeof(*t));
    t->priority = ZDRV_PRIO_NORMAL;
    t->pinned_core = 0U;      /* ANY */
    t->tx_power_pct = 100U;
    t->fan_curve_pct = 55U;
    t->thermal_limit_c = 82U; /* conservative Arrandale cap */
    t->auto_recover = 1U;
    t->irq_coalesce_us = 100U;
    t->dma_ring_depth = 64U;
    t->poll_budget = 64U;
    t->accent_rgb = 0x004DA6FFU;

    switch (id) {
    case ZDRV_AUDIO_CX20585:
        t->priority = ZDRV_PRIO_HIGH;
        t->irq_coalesce_us = 0U; /* glitch-free audio */
        t->accent_rgb = 0x002ECC71U;
        break;
    case ZDRV_WIFI_BCM4313:
        t->priority = ZDRV_PRIO_HIGH;
        t->irq_coalesce_us = 50U;
        t->dma_ring_depth = 128U;
        t->accent_rgb = 0x003498DBU;
        break;
    case ZDRV_LAN_RTL810XE:
        t->priority = ZDRV_PRIO_HIGH;
        t->dma_ring_depth = 128U;
        t->poll_budget = 64U;
        t->accent_rgb = 0x001ABC9CU;
        break;
    case ZDRV_BT_USB:
        t->priority = ZDRV_PRIO_HIGH;
        t->irq_coalesce_us = 0U;
        t->accent_rgb = 0x005DADE2U;
        break;
    case ZDRV_TOUCHPAD_ETD:
        t->priority = ZDRV_PRIO_HIGH;
        t->irq_coalesce_us = 0U; /* zero-lag cursor */
        break;
    case ZDRV_MEDIA_ZDECODE:
        t->priority = ZDRV_PRIO_HIGH;
        t->dma_ring_depth = 32U;
        t->accent_rgb = 0x009B59B6U;
        break;
    case ZDRV_DRM_ZCDM:
        t->auto_recover = 0U;
        t->accent_rgb = 0x00E74C3CU;
        break;
    default:
        break;
    }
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
    zdrv_default_tuning(id, &e->tuning);
    zdrv_str_copy(e->name, name, (uint32_t)sizeof(e->name));
    zdrv_str_copy(e->status_note, note, (uint32_t)sizeof(e->status_note));
}

void zdrv_init_g560_catalog(struct zdrv_table *tbl) {
    if (!tbl)
        return;
    zdrv_zero(tbl, (uint32_t)sizeof(*tbl));
    tbl->active_profile = ZDRV_PROF_BALANCED;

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
            return -2;
        }
        if (!(e->caps & ZDRV_CAP_ENABLE)) {
            tbl->cmd_rejected++;
            return -1;
        }
        if (!e->fw_ready) {
            e->state = ZDRV_STATE_MISSING_BLOB;
            tbl->cmd_rejected++;
            return -3;
        }
        e->enabled = 1U;
        e->state = ZDRV_STATE_ACTIVE;
        e->ops_count++;
        tbl->cmd_ok++;
        return 0;

    case ZDRV_CMD_DISABLE:
        if (!(e->caps & ZDRV_CAP_ENABLE) || (e->caps & ZDRV_CAP_PROTECTED)) {
            tbl->cmd_rejected++;
            return -1;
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
        if (e->state == ZDRV_STATE_ERROR && e->fw_ready) {
            e->state = e->enabled ? ZDRV_STATE_ACTIVE : ZDRV_STATE_READY;
            e->health_pct = 95U;
        }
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

int zdrv_set_tuning(struct zdrv_table *tbl, uint8_t id, const struct zdrv_tuning *t) {
    if (!tbl || !t)
        return -1;
    struct zdrv_entry *e = zdrv_find_by_id(tbl, id);
    if (!e || e->state == ZDRV_STATE_UNLICENSED) {
        tbl->cmd_rejected++;
        return -1;
    }
    e->tuning.priority = (uint8_t)zdrv_clamp_u32(t->priority, ZDRV_PRIO_LOW, ZDRV_PRIO_REALTIME);
    e->tuning.pinned_core = (uint8_t)zdrv_clamp_u32(t->pinned_core, 0U, 2U);
    e->tuning.tx_power_pct = (uint8_t)zdrv_clamp_u32(t->tx_power_pct, 10U, 100U);
    e->tuning.fan_curve_pct = (uint8_t)zdrv_clamp_u32(t->fan_curve_pct, 20U, 100U);
    e->tuning.thermal_limit_c = (uint8_t)zdrv_clamp_u32(t->thermal_limit_c, 60U, 95U);
    e->tuning.auto_recover = t->auto_recover ? 1U : 0U;
    e->tuning.irq_coalesce_us = (uint16_t)zdrv_clamp_u32(t->irq_coalesce_us, 0U, 2000U);
    e->tuning.dma_ring_depth = (uint16_t)zdrv_clamp_u32(t->dma_ring_depth, 8U, 256U);
    e->tuning.poll_budget = (uint16_t)zdrv_clamp_u32(t->poll_budget, 16U, 128U);
    e->tuning.accent_rgb = t->accent_rgb & 0x00FFFFFFU;
    zdrv_str_copy(e->tuning.custom_label, t->custom_label,
                  (uint32_t)sizeof(e->tuning.custom_label));
    e->ops_count++;
    tbl->cmd_ok++;
    return 0;
}

int zdrv_reset_driver_defaults(struct zdrv_table *tbl, uint8_t id) {
    if (!tbl)
        return -1;
    struct zdrv_entry *e = zdrv_find_by_id(tbl, id);
    if (!e)
        return -1;
    e->power_mode = ZDRV_PWR_BALANCED;
    zdrv_default_tuning(id, &e->tuning);
    e->ops_count++;
    tbl->cmd_ok++;
    return 0;
}

int zdrv_apply_profile(struct zdrv_table *tbl, enum zdrv_profile prof) {
    if (!tbl || prof >= ZDRV_PROF_COUNT)
        return -1;
    tbl->active_profile = (uint8_t)prof;

    uint8_t pwr = ZDRV_PWR_BALANCED;
    uint8_t fan = 55U;
    uint8_t therm = 82U;
    uint16_t irq_us = 100U;
    uint16_t ring = 64U;
    uint16_t budget = 64U;
    uint8_t ht40 = 0U;
    uint8_t cam = 0U;
    uint8_t prio = ZDRV_PRIO_NORMAL;

    switch (prof) {
    case ZDRV_PROF_ECO_BATTERY:
        pwr = ZDRV_PWR_SAVE; fan = 35U; therm = 75U;
        irq_us = 400U; ring = 32U; budget = 32U;
        ht40 = 0U; cam = 0U; prio = ZDRV_PRIO_LOW;
        break;
    case ZDRV_PROF_BALANCED:
        pwr = ZDRV_PWR_BALANCED; fan = 55U; therm = 82U;
        irq_us = 100U; ring = 64U; budget = 64U;
        ht40 = 0U; cam = 0U; prio = ZDRV_PRIO_NORMAL;
        break;
    case ZDRV_PROF_TURBO_PERF:
        pwr = ZDRV_PWR_PERF_CAM; fan = 90U; therm = 88U;
        irq_us = 0U; ring = 256U; budget = 128U;
        ht40 = 1U; cam = 1U; prio = ZDRV_PRIO_HIGH;
        break;
    case ZDRV_PROF_MEDIA_STREAM:
        pwr = ZDRV_PWR_BALANCED; fan = 50U; therm = 84U;
        irq_us = 25U; ring = 128U; budget = 96U;
        ht40 = 1U; cam = 1U; prio = ZDRV_PRIO_HIGH;
        break;
    case ZDRV_PROF_GAMING_LOWLAT:
        pwr = ZDRV_PWR_PERF_CAM; fan = 95U; therm = 88U;
        irq_us = 0U; ring = 192U; budget = 128U;
        ht40 = 1U; cam = 1U; prio = ZDRV_PRIO_REALTIME;
        break;
    default:
        break;
    }

    for (uint32_t i = 0; i < tbl->count; ++i) {
        struct zdrv_entry *e = &tbl->entries[i];
        if (e->state == ZDRV_STATE_UNLICENSED)
            continue;
        if (e->caps & ZDRV_CAP_POWER_MODE)
            e->power_mode = pwr;
        e->tuning.fan_curve_pct = fan;
        e->tuning.thermal_limit_c = therm;
        if (e->cls == ZDRV_CLS_NETWORK || e->cls == ZDRV_CLS_USB) {
            e->tuning.irq_coalesce_us = irq_us;
            e->tuning.dma_ring_depth = ring;
            e->tuning.poll_budget = budget;
            e->tuning.priority = prio;
        }
        if (e->id == ZDRV_WIFI_BCM4313) {
            if (ht40) e->flags |= (uint8_t)(1U << ZDRV_FLAG_HT40);
            else      e->flags &= (uint8_t)~(1U << ZDRV_FLAG_HT40);
            if (cam)  e->flags |= (uint8_t)(1U << ZDRV_FLAG_CAM_ACTIVE);
            else      e->flags &= (uint8_t)~(1U << ZDRV_FLAG_CAM_ACTIVE);
        }
        if (e->id == ZDRV_MEDIA_ZDECODE && prof == ZDRV_PROF_MEDIA_STREAM)
            e->tuning.priority = ZDRV_PRIO_REALTIME;
        if (e->id == ZDRV_TOUCHPAD_ETD && prof == ZDRV_PROF_GAMING_LOWLAT)
            e->tuning.irq_coalesce_us = 0U;
        e->ops_count++;
    }
    tbl->cmd_ok++;
    return 0;
}

int zdrv_record_error(struct zdrv_table *tbl, uint8_t id, int transient) {
    if (!tbl)
        return -1;
    struct zdrv_entry *e = zdrv_find_by_id(tbl, id);
    if (!e || e->state == ZDRV_STATE_UNLICENSED)
        return -1;
    e->error_count++;
    if (e->health_pct > 15U)
        e->health_pct = (uint8_t)(e->health_pct - 10U);
    if (transient && e->tuning.auto_recover && (e->caps & ZDRV_CAP_RESET) &&
        !(e->caps & ZDRV_CAP_PROTECTED) && e->fw_ready) {
        e->auto_recover_count++;
        e->reset_count++;
        e->state = e->enabled ? ZDRV_STATE_ACTIVE : ZDRV_STATE_READY;
        if (e->health_pct < 90U)
            e->health_pct = 90U;
        return 1; /* auto-recovered */
    }
    e->state = ZDRV_STATE_ERROR;
    return 0;
}

int zdrv_export_blob(const struct zdrv_table *tbl, struct zdrv_profile_blob *out) {
    if (!tbl || !out)
        return -1;
    zdrv_zero(out, (uint32_t)sizeof(*out));
    out->magic = ZDRV_BLOB_MAGIC;
    out->version = ZDRV_BLOB_VERSION;
    out->active_profile = tbl->active_profile;
    out->count = (tbl->count > ZDRV_ID_COUNT) ? ZDRV_ID_COUNT : (uint8_t)tbl->count;
    for (uint32_t i = 0; i < out->count; ++i) {
        const struct zdrv_entry *e = &tbl->entries[i];
        out->slots[i].id = e->id;
        out->slots[i].power_mode = e->power_mode;
        out->slots[i].flags = e->flags;
        out->slots[i].primary_value = e->primary_value;
        out->slots[i].tuning = e->tuning;
    }
    out->fnv1a_checksum = zdrv_fnv1a(out, (uint32_t)(sizeof(*out) - sizeof(uint32_t)));
    return 0;
}

int zdrv_import_blob(struct zdrv_table *tbl, const struct zdrv_profile_blob *in) {
    if (!tbl || !in)
        return -1;
    if (in->magic != ZDRV_BLOB_MAGIC || in->version != ZDRV_BLOB_VERSION ||
        in->count > ZDRV_ID_COUNT || in->active_profile >= ZDRV_PROF_COUNT)
        return -1;
    uint32_t expected = zdrv_fnv1a(in, (uint32_t)(sizeof(*in) - sizeof(uint32_t)));
    if (expected != in->fnv1a_checksum)
        return -2; /* corrupted blob rejected */

    tbl->active_profile = in->active_profile;
    for (uint32_t i = 0; i < in->count; ++i) {
        const struct zdrv_saved_slot *s = &in->slots[i];
        struct zdrv_entry *e = zdrv_find_by_id(tbl, s->id);
        if (!e || e->state == ZDRV_STATE_UNLICENSED)
            continue;
        if ((e->caps & ZDRV_CAP_POWER_MODE) && s->power_mode <= ZDRV_PWR_PERF_CAM)
            e->power_mode = s->power_mode;
        e->flags = s->flags;
        e->primary_value = s->primary_value;
        (void)zdrv_set_tuning(tbl, s->id, &s->tuning);
    }
    return 0;
}

uint8_t zdrv_calc_perf_score(const struct zdrv_table *tbl) {
    if (!tbl || tbl->count == 0U)
        return 0U;
    uint32_t score = 0U;
    uint32_t cnt = 0U;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        const struct zdrv_entry *e = &tbl->entries[i];
        if (e->state == ZDRV_STATE_UNLICENSED)
            continue;
        uint32_t item = (e->health_pct * 60U) / 100U; /* 60% health weight */
        if (e->power_mode == ZDRV_PWR_PERF_CAM) item += 25U;
        else if (e->power_mode == ZDRV_PWR_BALANCED) item += 18U;
        else item += 10U;
        if (e->tuning.dma_ring_depth >= 128U) item += 8U;
        else if (e->tuning.dma_ring_depth >= 64U) item += 5U;
        if (e->tuning.irq_coalesce_us <= 50U) item += 7U;
        else if (e->tuning.irq_coalesce_us <= 100U) item += 4U;
        if (item > 100U) item = 100U;
        score += item;
        cnt++;
    }
    return cnt ? (uint8_t)(score / cnt) : 0U;
}

int zdrv_get_summary(const struct zdrv_table *tbl, struct zdrv_summary *out) {
    if (!tbl || !out)
        return -1;
    zdrv_zero(out, (uint32_t)sizeof(*out));
    uint32_t health_sum = 0U;
    uint32_t health_cnt = 0U;
    out->total = (uint8_t)tbl->count;
    out->active_profile = tbl->active_profile;
    for (uint32_t i = 0; i < tbl->count; ++i) {
        const struct zdrv_entry *e = &tbl->entries[i];
        out->total_ops += e->ops_count;
        out->total_resets += e->reset_count;
        out->total_auto_recovers += e->auto_recover_count;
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
    out->perf_score_pct = zdrv_calc_perf_score(tbl);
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

const char *zdrv_profile_label(uint8_t prof) {
    switch (prof) {
    case ZDRV_PROF_ECO_BATTERY:   return "ECO";
    case ZDRV_PROF_BALANCED:      return "BALANCED";
    case ZDRV_PROF_TURBO_PERF:    return "TURBO";
    case ZDRV_PROF_MEDIA_STREAM:  return "MEDIA";
    case ZDRV_PROF_GAMING_LOWLAT: return "GAMING";
    default:                      return "CUSTOM";
    }
}
