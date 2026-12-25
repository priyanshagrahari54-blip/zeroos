#include "zwin_parity_core.h"

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t clamp_u8(uint32_t v)
{
    return (v > 255U) ? 255U : (uint8_t)v;
}

/* ---- 1. Night Light / Gamma Ramp ---- */

void zcolor_build_gamma_lut(uint16_t temp_k, uint8_t brightness_pct,
                            uint8_t night_strength_pct,
                            struct zcolor_lut_rgb *out)
{
    uint32_t r_q8 = 256U, g_q8 = 256U, b_q8 = 256U;
    uint32_t bright_q8, i;
    if (!out) {
        return;
    }
    if (temp_k < 2700U) temp_k = 2700U;
    if (temp_k > 9000U) temp_k = 9000U;
    if (brightness_pct < 10U) brightness_pct = 10U;
    if (brightness_pct > 100U) brightness_pct = 100U;
    if (night_strength_pct > 100U) night_strength_pct = 100U;

    /* Pure-integer piecewise linear white-point multiplier in Q8. */
    if (temp_k < 6500U) {
        uint32_t warm = 6500U - temp_k; /* 0..3800 */
        g_q8 = 256U - (warm * 64U) / 3800U;
        b_q8 = 256U - (warm * 144U) / 3800U;
    } else if (temp_k > 6500U) {
        uint32_t cool = temp_k - 6500U; /* 0..2500 */
        r_q8 = 256U - (cool * 40U) / 2500U;
        g_q8 = 256U - (cool * 16U) / 2500U;
    }

    /* Apply optional Night Light blue-reduction overlay. */
    if (night_strength_pct > 0U) {
        uint32_t ng = 256U - ((uint32_t)night_strength_pct * 38U) / 100U;
        uint32_t nb = 256U - ((uint32_t)night_strength_pct * 128U) / 100U;
        g_q8 = (g_q8 * ng) >> 8;
        b_q8 = (b_q8 * nb) >> 8;
    }

    bright_q8 = ((uint32_t)brightness_pct * 256U) / 100U;
    r_q8 = (r_q8 * bright_q8) >> 8;
    g_q8 = (g_q8 * bright_q8) >> 8;
    b_q8 = (b_q8 * bright_q8) >> 8;

    for (i = 0U; i < 256U; ++i) {
        out->r[i] = clamp_u8((i * r_q8 + 128U) >> 8);
        out->g[i] = clamp_u8((i * g_q8 + 128U) >> 8);
        out->b[i] = clamp_u8((i * b_q8 + 128U) >> 8);
    }
}

/* ---- 2. Per-App Audio Session Manager + Call Auto-Ducking ---- */

void zaud_mgr_init(struct zaud_mgr *m)
{
    uint32_t i;
    if (!m) {
        return;
    }
    for (i = 0U; i < ZAUD_MAX_SESSIONS; ++i) {
        m->sess[i].active = 0U;
        m->sess[i].role = 0U;
        m->sess[i].muted = 0U;
        m->sess[i].reserved = 0U;
        m->sess[i].app_vol_q8 = 256U;
        m->sess[i].peak_abs = 0U;
        m->sess[i].app_id = 0U;
    }
    m->master_vol_q8 = 256U;
    m->master_mute = 0U;
    m->duck_active = 0U;
    m->duck_pct = 80U;
    m->reserved[0] = 0U;
    m->reserved[1] = 0U;
    m->reserved[2] = 0U;
}

int zaud_mgr_open(struct zaud_mgr *m, uint32_t app_id, enum zaud_role role,
                  uint16_t vol_q8)
{
    uint32_t i;
    if (!m) {
        return -1;
    }
    if (vol_q8 > 256U) vol_q8 = 256U;
    for (i = 0U; i < ZAUD_MAX_SESSIONS; ++i) {
        if (!m->sess[i].active) {
            m->sess[i].active = 1U;
            m->sess[i].role = (uint8_t)role;
            m->sess[i].muted = 0U;
            m->sess[i].app_vol_q8 = vol_q8;
            m->sess[i].peak_abs = 0U;
            m->sess[i].app_id = app_id;
            return (int)i;
        }
    }
    return -1;
}

int zaud_mgr_close(struct zaud_mgr *m, int slot)
{
    if (!m || slot < 0 || (uint32_t)slot >= ZAUD_MAX_SESSIONS) {
        return -1;
    }
    m->sess[slot].active = 0U;
    m->sess[slot].peak_abs = 0U;
    return 0;
}

void zaud_mgr_set_comm_active(struct zaud_mgr *m, int active)
{
    if (!m) {
        return;
    }
    m->duck_active = active ? 1U : 0U;
}

uint16_t zaud_mgr_effective_vol_q8(const struct zaud_mgr *m, int slot)
{
    uint32_t v;
    const struct zaud_session *s;
    if (!m || slot < 0 || (uint32_t)slot >= ZAUD_MAX_SESSIONS) {
        return 0U;
    }
    s = &m->sess[slot];
    if (!s->active || s->muted || m->master_mute) {
        return 0U;
    }
    v = ((uint32_t)s->app_vol_q8 * (uint32_t)m->master_vol_q8) >> 8;
    if (m->duck_active && s->role != (uint8_t)ZAUD_ROLE_COMM_CALL) {
        uint32_t keep = (m->duck_pct <= 100U) ? (100U - m->duck_pct) : 20U;
        v = (v * keep) / 100U;
    }
    return (v > 256U) ? 256U : (uint16_t)v;
}

void zaud_mgr_update_peak(struct zaud_mgr *m, int slot, int16_t sample)
{
    int32_t mag;
    if (!m || slot < 0 || (uint32_t)slot >= ZAUD_MAX_SESSIONS) {
        return;
    }
    mag = (sample < 0) ? -(int32_t)sample : (int32_t)sample;
    if (mag > 32767) mag = 32767;
    if ((uint16_t)mag > m->sess[slot].peak_abs) {
        m->sess[slot].peak_abs = (uint16_t)mag;
    }
}

/* ---- 3. USB PnP Class Classifier (UVC / UAC / Printer) + UVC Header ---- */

enum zusb_pnp_class zusb_classify_pnp_iface(uint8_t cls, uint8_t sub, uint8_t proto)
{
    (void)proto;
    if (cls == 0x0EU && sub == 0x01U) return ZUSB_PNP_UVC_CONTROL;
    if (cls == 0x0EU && sub == 0x02U) return ZUSB_PNP_UVC_STREAM;
    if (cls == 0x01U && sub == 0x01U) return ZUSB_PNP_UAC_CONTROL;
    if (cls == 0x01U && sub == 0x02U) return ZUSB_PNP_UAC_STREAM;
    if (cls == 0x07U && sub == 0x01U) return ZUSB_PNP_PRINTER;
    return ZUSB_PNP_UNKNOWN;
}

int zuvc_parse_payload_hdr(const uint8_t *buf, uint32_t len, struct zuvc_hdr *out)
{
    uint8_t hlen, bfh;
    if (!buf || !out || len < 2U) {
        return -1;
    }
    hlen = buf[0];
    bfh = buf[1];
    if (hlen < 2U || hlen > len || hlen > 12U) {
        return -1;
    }
    out->hdr_len = hlen;
    out->fid = (uint8_t)(bfh & 0x01U);
    out->eof = (uint8_t)((bfh >> 1) & 0x01U);
    out->has_pts = (uint8_t)((bfh >> 2) & 0x01U);
    out->has_scr = (uint8_t)((bfh >> 3) & 0x01U);
    out->err = (uint8_t)((bfh >> 6) & 0x01U);
    out->reserved = 0U;
    out->pts = 0U;
    if (out->has_pts) {
        if (hlen < 6U) {
            return -1;
        }
        out->pts = rd_le32(buf + 2);
    }
    return 0;
}

/* ---- 4. Smart Battery / AC Power / Lid-Close Policy ---- */

void zpower_eval(uint32_t rem_mah, uint32_t full_mah, uint32_t draw_ma,
                 int ac_online, int lid_closed, enum zlid_policy lid_pol,
                 uint8_t conservation_cap_pct, struct zpower_status *out)
{
    uint32_t pct;
    if (!out) {
        return;
    }
    if (full_mah == 0U) {
        pct = 0U;
    } else {
        pct = (rem_mah >= full_mah) ? 100U : (rem_mah * 100U) / full_mah;
    }
    out->soc_pct = (uint8_t)pct;
    out->charge_cap_pct = (conservation_cap_pct == 60U || conservation_cap_pct == 80U)
                          ? conservation_cap_pct : 100U;
    out->eta_minutes = (!ac_online && draw_ma > 0U)
                       ? (uint32_t)(((uint64_t)rem_mah * 60ULL) / (uint64_t)draw_ma)
                       : 0U;
    out->saver_on = (!ac_online && pct <= 20U) ? 1U : 0U;

    if (lid_closed) {
        if (lid_pol == ZLID_SLEEP_S3) {
            out->action = (uint8_t)ZPWR_ACT_CRITICAL_S3;
            return;
        }
        if (lid_pol == ZLID_DISPLAY_OFF) {
            out->action = (uint8_t)ZPWR_ACT_DISPLAY_OFF;
            return;
        }
    }
    if (!ac_online && pct <= 5U) {
        out->action = (uint8_t)ZPWR_ACT_CRITICAL_S3;
    } else if (out->saver_on) {
        out->action = (uint8_t)ZPWR_ACT_BATTERY_SAVER;
    } else {
        out->action = (uint8_t)ZPWR_ACT_NORMAL;
    }
}

/* ---- 5. Win 11 Snap Layouts & Per-Monitor DPI Scaling ---- */

int zwin_compute_snap_rect(int32_t scr_w, int32_t scr_h, int32_t taskbar_h,
                           int32_t gap_px, enum zsnap_zone zone,
                           struct zrect_i32 *out)
{
    int32_t work_h = scr_h - taskbar_h;
    int32_t half_w, half_h, third_w;
    if (!out || scr_w <= 64 || work_h <= 64 || gap_px < 0) {
        return -1;
    }
    half_w = (scr_w - gap_px * 3) / 2;
    half_h = (work_h - gap_px * 3) / 2;
    third_w = (scr_w - gap_px * 4) / 3;

    switch (zone) {
    case ZSNAP_MAXIMIZE:
        out->x = 0; out->y = 0; out->w = scr_w; out->h = work_h; break;
    case ZSNAP_LEFT_HALF:
        out->x = gap_px; out->y = gap_px; out->w = half_w; out->h = work_h - 2 * gap_px; break;
    case ZSNAP_RIGHT_HALF:
        out->x = gap_px * 2 + half_w; out->y = gap_px; out->w = half_w; out->h = work_h - 2 * gap_px; break;
    case ZSNAP_TOP_LEFT:
        out->x = gap_px; out->y = gap_px; out->w = half_w; out->h = half_h; break;
    case ZSNAP_TOP_RIGHT:
        out->x = gap_px * 2 + half_w; out->y = gap_px; out->w = half_w; out->h = half_h; break;
    case ZSNAP_BOTTOM_LEFT:
        out->x = gap_px; out->y = gap_px * 2 + half_h; out->w = half_w; out->h = half_h; break;
    case ZSNAP_BOTTOM_RIGHT:
        out->x = gap_px * 2 + half_w; out->y = gap_px * 2 + half_h; out->w = half_w; out->h = half_h; break;
    case ZSNAP_LEFT_THIRD:
        out->x = gap_px; out->y = gap_px; out->w = third_w; out->h = work_h - 2 * gap_px; break;
    case ZSNAP_CENTER_THIRD:
        out->x = gap_px * 2 + third_w; out->y = gap_px; out->w = third_w; out->h = work_h - 2 * gap_px; break;
    case ZSNAP_RIGHT_THIRD:
        out->x = gap_px * 3 + third_w * 2; out->y = gap_px; out->w = third_w; out->h = work_h - 2 * gap_px; break;
    default:
        return -1;
    }
    return 0;
}

int32_t zwin_scale_dpi(int32_t px_logical, uint16_t dpi_pct)
{
    if (dpi_pct < 100U) dpi_pct = 100U;
    if (dpi_pct > 200U) dpi_pct = 200U;
    return (int32_t)(((int64_t)px_logical * (int64_t)dpi_pct + 50LL) / 100LL);
}

/* ---- 6. Driver Fault Minidump Ring & Restart Backoff ---- */

void zdrv_wd_init(struct zdrv_watchdog *wd)
{
    uint32_t i;
    if (!wd) {
        return;
    }
    for (i = 0U; i < ZDRV_DUMP_CAP; ++i) {
        wd->ring[i].drv_id = 0U;
        wd->ring[i].fault_code = 0U;
        wd->ring[i].arg0 = 0U;
        wd->ring[i].uptime_ms = 0ULL;
    }
    wd->head = 0U;
    wd->count = 0U;
    wd->restarts = 0U;
    wd->disabled = 0U;
    wd->next_backoff_ms = 250U;
}

int zdrv_wd_record_fault(struct zdrv_watchdog *wd, uint16_t drv_id,
                         uint16_t fault_code, uint32_t arg0, uint64_t uptime_ms)
{
    uint32_t delay;
    if (!wd) {
        return -1;
    }
    wd->ring[wd->head].drv_id = drv_id;
    wd->ring[wd->head].fault_code = fault_code;
    wd->ring[wd->head].arg0 = arg0;
    wd->ring[wd->head].uptime_ms = uptime_ms;
    wd->head = (uint8_t)((wd->head + 1U) % ZDRV_DUMP_CAP);
    if (wd->count < ZDRV_DUMP_CAP) {
        wd->count++;
    }
    if (wd->restarts >= ZDRV_MAX_RESTARTS) {
        wd->disabled = 1U;
        return -1; /* Fail-closed: stop reboot/restart loop */
    }
    delay = wd->next_backoff_ms;
    wd->restarts++;
    wd->next_backoff_ms = (wd->next_backoff_ms < 4000U)
                          ? (wd->next_backoff_ms * 2U) : 4000U;
    return (int)delay;
}
