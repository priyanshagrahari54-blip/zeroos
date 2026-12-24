/* ZEROOS Native Lightweight Control Center (Section 23).
 *
 * Implements the 28 control and status sections and the dedicated
 * Lenovo G560 Dashboard with on-demand event-driven telemetry and
 * zero uncontrolled polling.
 * Zero heap allocation, fully host-testable.
 */
#ifndef ZEROOS_DESKTOP_CONTROL_CENTER_H
#define ZEROOS_DESKTOP_CONTROL_CENTER_H

#include <stdint.h>

enum zd_cc_section {
    ZD_CC_SEC_PERFORMANCE = 0,
    ZD_CC_SEC_CPU,
    ZD_CC_SEC_GPU,
    ZD_CC_SEC_RAM,
    ZD_CC_SEC_MEMORY_PRESSURE,
    ZD_CC_SEC_STORAGE,
    ZD_CC_SEC_HDD_HEALTH,
    ZD_CC_SEC_NETWORK,
    ZD_CC_SEC_WIFI,
    ZD_CC_SEC_BLUETOOTH,
    ZD_CC_SEC_AUDIO,
    ZD_CC_SEC_DISPLAY,
    ZD_CC_SEC_BRIGHTNESS,
    ZD_CC_SEC_NIGHT_MODE,
    ZD_CC_SEC_BATTERY,
    ZD_CC_SEC_CHARGING,
    ZD_CC_SEC_THERMAL,
    ZD_CC_SEC_FAN,
    ZD_CC_SEC_GAMING,
    ZD_CC_SEC_RECORDING,
    ZD_CC_SEC_SECURITY,
    ZD_CC_SEC_FIREWALL,
    ZD_CC_SEC_PERMISSIONS,
    ZD_CC_SEC_UPDATES,
    ZD_CC_SEC_RECOVERY,
    ZD_CC_SEC_DIAGNOSTICS,
    ZD_CC_SEC_DRIVERS,
    ZD_CC_SEC_ACCESSIBILITY,
    ZD_CC_SEC_THEMES,
    ZD_CC_SEC_ZERO_AI,
    ZD_CC_SEC_COUNT
};

/* G560 Dashboard Snapshot */
struct zd_g560_dashboard {
    int32_t cpu_temp_celsius;
    int32_t gpu_temp_celsius;
    char fan_state[16];           /* "QUIET", "BALANCED", "MAX" */
    uint32_t ram_used_mb;
    uint32_t ram_total_mb;
    uint32_t hdd_health_pct;      /* SMART health 0..100 */
    uint8_t battery_pct;
    uint8_t battery_charging;
    uint8_t wifi_connected;
    uint8_t bluetooth_connected;
    uint8_t audio_volume_pct;
    char display_resolution[16];  /* "1366x768" */
    char thermal_mode[16];        /* "BALANCED", "QUIET", "PERF" */
    char perf_mode[16];
    uint8_t video_accel_available;
    uint8_t drivers_ok;
    /* Win11 Quick-Settings Bluetooth Earbuds snapshot */
    char bt_device_name[32];
    uint8_t bt_left_pct;          /* 0..100, 0xFF unknown */
    uint8_t bt_right_pct;         /* 0..100, 0xFF unknown */
    uint8_t bt_case_pct;          /* 0..100, 0xFF unknown */
    uint8_t bt_swift_pair_pending;
    char audio_route_label[16];   /* "SPEAKERS", "BT_BUDS", "JACK_35MM" */
    /* ZeroDecode-HD playback telemetry */
    char zdecode_mode_label[16];  /* "HW_SMOOTH", "TILE_60", "BOX_4K", "DRM_DENY" */
    uint16_t zdecode_out_w;
    uint16_t zdecode_out_h;
    uint8_t zdecode_fps;
    /* Win11-style Wi-Fi live speed telemetry */
    uint16_t wifi_link_mbps_x10;  /* e.g. 722 = 72.2 Mbps, 1500 = 150.0 Mbps */
    uint8_t wifi_mcs_index;       /* 0..7 (802.11n) */
    uint8_t wifi_ampdu_frames;    /* 1..32 */
    uint8_t wifi_ht40_active;     /* 1 = 40 MHz bonded */
    uint8_t wifi_cam_low_latency; /* 1 = active zero-sleep mode */
};

struct zd_control_center {
    uint8_t active_section;
    uint8_t night_mode_enabled;
    uint8_t brightness_pct;
    uint8_t master_volume_pct;
    uint8_t gaming_mode_active;
    uint8_t recording_active;
    struct zd_g560_dashboard g560;
    struct {
        uint32_t section_switches;
        uint32_t telemetry_refreshes;
        uint32_t settings_changed;
    } stats;
};

void zd_cc_init(struct zd_control_center *cc);
int zd_cc_select_section(struct zd_control_center *cc, enum zd_cc_section sec);
int zd_cc_set_brightness(struct zd_control_center *cc, uint8_t pct);
int zd_cc_set_night_mode(struct zd_control_center *cc, int enable);
int zd_cc_set_volume(struct zd_control_center *cc, uint8_t pct);
int zd_cc_refresh_g560(struct zd_control_center *cc);

/* Sync Win11-style Bluetooth earbuds + audio output route into Quick-Settings. */
int zd_cc_sync_bt_earbuds(struct zd_control_center *cc, int connected,
                          const char *name, uint8_t left_pct,
                          uint8_t right_pct, uint8_t case_pct,
                          int swift_pair_pending, const char *route_label);

/* Sync ZeroDecode-HD active mode/resolution/FPS into Control Center. */
int zd_cc_sync_zdecode_hd(struct zd_control_center *cc, const char *mode_label,
                          uint16_t out_w, uint16_t out_h, uint8_t fps);

/* Sync Wi-Fi 802.11n live speed telemetry into Control Center. */
int zd_cc_sync_wifi_speed(struct zd_control_center *cc, int connected,
                          uint16_t link_mbps_x10, uint8_t mcs_index,
                          uint8_t ampdu_frames, int ht40_active,
                          int cam_low_latency);

#endif /* ZEROOS_DESKTOP_CONTROL_CENTER_H */
