#include <zeroos/desktop/control_center.h>

void zd_cc_init(struct zd_control_center *cc) {
    if (!cc)
        return;
    for (uint32_t i = 0; i < sizeof(*cc); ++i)
        ((uint8_t *)cc)[i] = 0;

    cc->active_section = ZD_CC_SEC_PERFORMANCE;
    cc->brightness_pct = 70;
    cc->master_volume_pct = 50;

    /* G560 fields remain zero/empty until a real, validated collector updates
     * them. In particular, do not surface invented temperatures, RAM usage,
     * device state, driver health, or decoder acceleration as live telemetry.
     * telemetry_valid stays false until such a collector is implemented. */
}

int zd_cc_select_section(struct zd_control_center *cc, enum zd_cc_section sec) {
    if (!cc || sec >= ZD_CC_SEC_COUNT)
        return -22;
    cc->active_section = (uint8_t)sec;
    cc->stats.section_switches++;
    return 0;
}

int zd_cc_set_brightness(struct zd_control_center *cc, uint8_t pct) {
    if (!cc)
        return -22;
    cc->brightness_pct = pct > 100 ? 100 : pct;
    cc->stats.settings_changed++;
    return 0;
}

int zd_cc_set_night_mode(struct zd_control_center *cc, int enable) {
    if (!cc)
        return -22;
    cc->night_mode_enabled = enable ? 1 : 0;
    cc->stats.settings_changed++;
    return 0;
}

int zd_cc_set_volume(struct zd_control_center *cc, uint8_t pct) {
    if (!cc)
        return -22;
    cc->master_volume_pct = pct > 100 ? 100 : pct;
    cc->stats.settings_changed++;
    return 0;
}

int zd_cc_refresh_g560(struct zd_control_center *cc) {
    if (!cc)
        return -22;
    /* Count the request, but do not fabricate a snapshot. No hardware
     * collector is wired here yet, so telemetry_valid stays false. */
    cc->stats.telemetry_refreshes++;
    return 0;
}
