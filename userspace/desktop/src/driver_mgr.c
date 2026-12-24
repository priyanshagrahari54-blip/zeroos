#include <zeroos/desktop/driver_mgr.h>

static void zdm_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    while (src && src[i] != '\0' && i + 1U < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void zd_drv_mgr_init(struct zd_driver_mgr *mgr) {
    if (!mgr)
        return;
    for (uint32_t i = 0; i < sizeof(*mgr); ++i)
        ((uint8_t *)mgr)[i] = 0U;
    zdrv_init_g560_catalog(&mgr->table);
    mgr->selected_id = ZDRV_IGPU_ILK;
    mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    mgr->wifi_link_mbps_x10 = 0U;
    mgr->wifi_mcs_index = 0U;
    mgr->wifi_ampdu_frames = 1U;
    zdm_copy(mgr->audio_route_label, "SPEAKERS", sizeof(mgr->audio_route_label));
    zdm_copy(mgr->thermal_mode_label, "BALANCED", sizeof(mgr->thermal_mode_label));
}

int zd_drv_mgr_select(struct zd_driver_mgr *mgr, uint8_t id) {
    if (!mgr || !zdrv_find_by_id_const(&mgr->table, id))
        return -22;
    mgr->selected_id = id;
    return 0;
}

int zd_drv_mgr_set_filter(struct zd_driver_mgr *mgr, int enable, uint8_t cls) {
    if (!mgr)
        return -22;
    mgr->filter_active = enable ? 1U : 0U;
    mgr->filter_class = cls;
    return 0;
}

int zd_drv_mgr_exec(struct zd_driver_mgr *mgr, const struct zdrv_control_op *op) {
    if (!mgr || !op)
        return -22;
    int rc = zdrv_apply_cmd(&mgr->table, op);
    mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return rc;
}

int zd_drv_mgr_apply_profile(struct zd_driver_mgr *mgr, enum zdrv_profile prof) {
    if (!mgr)
        return -22;
    if (zdrv_apply_profile(&mgr->table, prof) != 0)
        return -22;
    mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    if (prof == ZDRV_PROF_ECO_BATTERY)
        zdm_copy(mgr->thermal_mode_label, "QUIET", sizeof(mgr->thermal_mode_label));
    else if (prof == ZDRV_PROF_TURBO_PERF || prof == ZDRV_PROF_GAMING_LOWLAT)
        zdm_copy(mgr->thermal_mode_label, "PERF", sizeof(mgr->thermal_mode_label));
    else
        zdm_copy(mgr->thermal_mode_label, "BALANCED", sizeof(mgr->thermal_mode_label));
    return 0;
}

int zd_drv_mgr_customize(struct zd_driver_mgr *mgr, uint8_t id,
                         const struct zdrv_tuning *tuning) {
    if (!mgr || !tuning)
        return -22;
    int rc = zdrv_set_tuning(&mgr->table, id, tuning);
    if (rc == 0)
        mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return rc;
}

int zd_drv_mgr_reset_driver(struct zd_driver_mgr *mgr, uint8_t id) {
    if (!mgr)
        return -22;
    int rc = zdrv_reset_driver_defaults(&mgr->table, id);
    if (rc == 0)
        mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return rc;
}

int zd_drv_mgr_report_error(struct zd_driver_mgr *mgr, uint8_t id, int transient) {
    if (!mgr)
        return -22;
    int rc = zdrv_record_error(&mgr->table, id, transient);
    mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return rc;
}

int zd_drv_mgr_save_blob(const struct zd_driver_mgr *mgr,
                         struct zdrv_profile_blob *out) {
    if (!mgr || !out)
        return -22;
    return zdrv_export_blob(&mgr->table, out);
}

int zd_drv_mgr_load_blob(struct zd_driver_mgr *mgr,
                         const struct zdrv_profile_blob *in) {
    if (!mgr || !in)
        return -22;
    int rc = zdrv_import_blob(&mgr->table, in);
    if (rc == 0)
        mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return rc;
}

int zd_drv_mgr_set_wifi_boost(struct zd_driver_mgr *mgr, uint8_t channel,
                              int ht40, int cam_active, uint16_t link_mbps_x10,
                              uint8_t mcs_index, uint8_t ampdu_frames) {
    if (!mgr || mcs_index > 7U)
        return -22;
    struct zdrv_control_op op = { ZDRV_WIFI_BCM4313, ZDRV_CMD_SET_VALUE, 0U, 0U, channel };
    if (zdrv_apply_cmd(&mgr->table, &op) != 0)
        return -22;
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_SET_FLAG, ZDRV_FLAG_HT40, 0U, (uint32_t)(ht40 ? 1 : 0) };
    (void)zdrv_apply_cmd(&mgr->table, &op);
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_SET_FLAG, ZDRV_FLAG_CAM_ACTIVE, 0U, (uint32_t)(cam_active ? 1 : 0) };
    (void)zdrv_apply_cmd(&mgr->table, &op);
    op = (struct zdrv_control_op){ ZDRV_WIFI_BCM4313, ZDRV_CMD_SET_POWER, 0U, 0U,
                                   (uint32_t)(cam_active ? ZDRV_PWR_PERF_CAM : ZDRV_PWR_BALANCED) };
    (void)zdrv_apply_cmd(&mgr->table, &op);
    mgr->wifi_link_mbps_x10 = link_mbps_x10;
    mgr->wifi_mcs_index = mcs_index;
    mgr->wifi_ampdu_frames = ampdu_frames ? ampdu_frames : 1U;
    mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return 0;
}

int zd_drv_mgr_set_audio(struct zd_driver_mgr *mgr, uint8_t volume_pct,
                         int muted, const char *route_label) {
    if (!mgr)
        return -22;
    struct zdrv_control_op op = { ZDRV_AUDIO_CX20585, ZDRV_CMD_SET_VALUE, 0U, 0U, volume_pct };
    if (zdrv_apply_cmd(&mgr->table, &op) != 0)
        return -22;
    op = (struct zdrv_control_op){ ZDRV_AUDIO_CX20585, ZDRV_CMD_SET_FLAG, ZDRV_FLAG_MUTE, 0U, (uint32_t)(muted ? 1 : 0) };
    (void)zdrv_apply_cmd(&mgr->table, &op);
    if (route_label && route_label[0])
        zdm_copy(mgr->audio_route_label, route_label, sizeof(mgr->audio_route_label));
    return 0;
}

int zd_drv_mgr_set_thermal(struct zd_driver_mgr *mgr, enum zdrv_power_mode mode,
                           const char *label) {
    if (!mgr)
        return -22;
    struct zdrv_control_op op = { ZDRV_EC_THERMAL, ZDRV_CMD_SET_POWER, 0U, 0U, (uint32_t)mode };
    if (zdrv_apply_cmd(&mgr->table, &op) != 0)
        return -22;
    if (label && label[0])
        zdm_copy(mgr->thermal_mode_label, label, sizeof(mgr->thermal_mode_label));
    mgr->perf_score_pct = zdrv_calc_perf_score(&mgr->table);
    return 0;
}

int zd_drv_mgr_set_touchpad(struct zd_driver_mgr *mgr, int tap,
                            int scroll_2f, int palm_reject) {
    if (!mgr)
        return -22;
    struct zdrv_control_op op = { ZDRV_TOUCHPAD_ETD, ZDRV_CMD_SET_FLAG, ZDRV_FLAG_TP_TAP, 0U, (uint32_t)(tap ? 1 : 0) };
    (void)zdrv_apply_cmd(&mgr->table, &op);
    op.param_idx = ZDRV_FLAG_TP_SCROLL2F;
    op.value = (uint32_t)(scroll_2f ? 1 : 0);
    (void)zdrv_apply_cmd(&mgr->table, &op);
    op.param_idx = ZDRV_FLAG_TP_PALM;
    op.value = (uint32_t)(palm_reject ? 1 : 0);
    (void)zdrv_apply_cmd(&mgr->table, &op);
    return 0;
}

int zd_drv_mgr_set_media_no_downscale(struct zd_driver_mgr *mgr, int enable) {
    if (!mgr)
        return -22;
    struct zdrv_control_op op = { ZDRV_MEDIA_ZDECODE, ZDRV_CMD_SET_FLAG,
                                  ZDRV_FLAG_NO_DOWNSCALE, 0U, (uint32_t)(enable ? 1 : 0) };
    return zdrv_apply_cmd(&mgr->table, &op);
}

int zd_drv_mgr_sync_control_center(const struct zd_driver_mgr *mgr,
                                   struct zd_control_center *cc) {
    if (!mgr || !cc)
        return -22;
    struct zdrv_summary sum;
    if (zdrv_get_summary(&mgr->table, &sum) != 0)
        return -22;

    cc->g560.drivers_ok = (sum.errors == 0U) ? 1U : 0U;
    zdm_copy(cc->g560.thermal_mode, mgr->thermal_mode_label, sizeof(cc->g560.thermal_mode));
    zdm_copy(cc->g560.perf_mode, zdrv_profile_label(sum.active_profile), sizeof(cc->g560.perf_mode));

    const struct zdrv_entry *aud = zdrv_find_by_id_const(&mgr->table, ZDRV_AUDIO_CX20585);
    if (aud) {
        cc->g560.audio_volume_pct = (uint8_t)((aud->flags & (1U << ZDRV_FLAG_MUTE)) ? 0U : aud->primary_value);
        zdm_copy(cc->g560.audio_route_label, mgr->audio_route_label, sizeof(cc->g560.audio_route_label));
    }

    const struct zdrv_entry *wifi = zdrv_find_by_id_const(&mgr->table, ZDRV_WIFI_BCM4313);
    if (wifi) {
        (void)zd_cc_sync_wifi_speed(cc, wifi->state == ZDRV_STATE_ACTIVE,
                                    mgr->wifi_link_mbps_x10,
                                    mgr->wifi_mcs_index,
                                    mgr->wifi_ampdu_frames,
                                    (wifi->flags & (1U << ZDRV_FLAG_HT40)) != 0U,
                                    (wifi->flags & (1U << ZDRV_FLAG_CAM_ACTIVE)) != 0U);
    }
    return 0;
}
