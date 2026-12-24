#ifndef ZEROOS_ZDRV_CTL_CORE_H
#define ZEROOS_ZDRV_CTL_CORE_H

#include "types.h"

/*
 * ZeroOS Unified G560 Driver Control Plane (Pro Edition).
 *
 * Single zero-heap, integer-only, freestanding interface to inspect,
 * customize, profile-tune, monitor health, auto-recover, persist, and
 * optimize every Lenovo G560 (20042 / 29CN38WW) driver from one surface.
 *
 * Honesty & Safety invariants:
 *  - Drivers requiring missing external proprietary blobs (e.g. BCM4313
 *    microcode) stay ZDRV_STATE_MISSING_BLOB until fw_ready is verified.
 *  - Lawful DRM (ZCDM) stays ZDRV_STATE_UNLICENSED without a licensed CDM;
 *    never spoofed or bypassed.
 *  - Ironlake iGPU, AHCI, and EC0 keep live-system protection.
 *  - Thermal limit is strictly clamped to 60..95 C (safe Arrandale limit).
 */

#define ZDRV_MAX_DRIVERS      16U
#define ZDRV_BLOB_MAGIC       0x5A445256U /* "ZDRV" */
#define ZDRV_BLOB_VERSION     1U

enum zdrv_id {
    ZDRV_IGPU_ILK      = 0,
    ZDRV_AUDIO_CX20585 = 1,
    ZDRV_AUDIO_HDMI    = 2,
    ZDRV_WIFI_BCM4313  = 3,
    ZDRV_LAN_RTL810XE  = 4,
    ZDRV_BT_USB        = 5,
    ZDRV_USB_EHCI      = 6,
    ZDRV_USB_UHCI      = 7,
    ZDRV_TOUCHPAD_ETD  = 8,
    ZDRV_STORAGE_AHCI  = 9,
    ZDRV_EC_THERMAL    = 10,
    ZDRV_MEDIA_ZDECODE = 11,
    ZDRV_DRM_ZCDM      = 12,
    ZDRV_ID_COUNT      = 13
};

enum zdrv_class {
    ZDRV_CLS_DISPLAY   = 0,
    ZDRV_CLS_AUDIO     = 1,
    ZDRV_CLS_NETWORK   = 2,
    ZDRV_CLS_BLUETOOTH = 3,
    ZDRV_CLS_USB       = 4,
    ZDRV_CLS_INPUT     = 5,
    ZDRV_CLS_STORAGE   = 6,
    ZDRV_CLS_THERMAL   = 7,
    ZDRV_CLS_MEDIA     = 8,
    ZDRV_CLS_DRM       = 9
};

enum zdrv_state {
    ZDRV_STATE_OFF          = 0,
    ZDRV_STATE_STANDBY      = 1,
    ZDRV_STATE_READY        = 2,
    ZDRV_STATE_ACTIVE       = 3,
    ZDRV_STATE_ERROR        = 4,
    ZDRV_STATE_MISSING_BLOB = 5,
    ZDRV_STATE_UNLICENSED   = 6
};

enum zdrv_power_mode {
    ZDRV_PWR_SAVE     = 0,
    ZDRV_PWR_BALANCED = 1,
    ZDRV_PWR_PERF_CAM = 2
};

enum zdrv_profile {
    ZDRV_PROF_ECO_BATTERY   = 0,
    ZDRV_PROF_BALANCED      = 1,
    ZDRV_PROF_TURBO_PERF    = 2,
    ZDRV_PROF_MEDIA_STREAM  = 3,
    ZDRV_PROF_GAMING_LOWLAT = 4,
    ZDRV_PROF_COUNT         = 5
};

enum zdrv_priority {
    ZDRV_PRIO_LOW      = 0,
    ZDRV_PRIO_NORMAL   = 1,
    ZDRV_PRIO_HIGH     = 2,
    ZDRV_PRIO_REALTIME = 3
};

enum zdrv_cmd {
    ZDRV_CMD_ENABLE        = 1,
    ZDRV_CMD_DISABLE       = 2,
    ZDRV_CMD_RESET         = 3,
    ZDRV_CMD_SET_POWER     = 4,
    ZDRV_CMD_SET_VALUE     = 5, /* generic primary param (vol/bright/ch/fan) */
    ZDRV_CMD_SET_FLAG      = 6, /* param_idx + bool value */
    ZDRV_CMD_MARK_FW_READY = 7  /* marks verified external blob loaded */
};

/* Per-driver capability bitmask. */
#define ZDRV_CAP_ENABLE       (1U << 0)
#define ZDRV_CAP_RESET        (1U << 1)
#define ZDRV_CAP_POWER_MODE   (1U << 2)
#define ZDRV_CAP_SPEED_BOOST  (1U << 3)
#define ZDRV_CAP_VOLUME       (1U << 4)
#define ZDRV_CAP_AUDIO_ROUTE  (1U << 5)
#define ZDRV_CAP_BRIGHTNESS   (1U << 6)
#define ZDRV_CAP_TOUCHPAD     (1U << 7)
#define ZDRV_CAP_THERMAL_FAN  (1U << 8)
#define ZDRV_CAP_NO_DOWNSCALE (1U << 9)
#define ZDRV_CAP_PROTECTED    (1U << 10)

/* Generic flag indices for ZDRV_CMD_SET_FLAG. */
#define ZDRV_FLAG_MUTE          0U
#define ZDRV_FLAG_HT40          1U
#define ZDRV_FLAG_CAM_ACTIVE    2U
#define ZDRV_FLAG_NO_DOWNSCALE  3U
#define ZDRV_FLAG_TP_TAP        4U
#define ZDRV_FLAG_TP_SCROLL2F   5U
#define ZDRV_FLAG_TP_PALM       6U

/* Detailed per-driver custom tuning parameters (clamped safely). */
struct zdrv_tuning {
    uint8_t priority;         /* enum zdrv_priority: 0..3 */
    uint8_t pinned_core;      /* 0=ANY, 1=CPU0, 2=CPU1 (P6100 2C/2T) */
    uint8_t tx_power_pct;     /* 10..100 (Wi-Fi/audio amp target) */
    uint8_t fan_curve_pct;    /* 20..100 (thermal EC aggressiveness) */
    uint8_t thermal_limit_c;  /* 60..95 C (Arrandale safety cap) */
    uint8_t auto_recover;     /* 1 = watchdog auto-reset transient errors */
    uint16_t irq_coalesce_us; /* 0..2000 us (0 = instant low-latency IRQ) */
    uint16_t dma_ring_depth;  /* 8..256 descriptors */
    uint16_t poll_budget;     /* 16..128 packets per NAPI burst */
    uint32_t accent_rgb;      /* 0x00RRGGBB UI card accent hint */
    char custom_label[24];    /* optional user nickname */
};

struct zdrv_entry {
    uint8_t id;
    uint8_t cls;
    uint8_t state;
    uint8_t enabled;
    uint8_t power_mode;
    uint8_t fw_ready;
    uint8_t health_pct;          /* 0..100 */
    uint8_t flags;               /* bitmask of ZDRV_FLAG_* */
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t caps;
    uint32_t primary_value;      /* volume/brightness/channel/fan/route */
    uint32_t secondary_val;      /* link_mbps_x10 / route / mcs */
    uint32_t ops_count;
    uint32_t reset_count;
    uint32_t error_count;
    uint32_t auto_recover_count;
    struct zdrv_tuning tuning;
    char name[24];
    char status_note[32];
};

struct zdrv_control_op {
    uint8_t id;
    uint8_t cmd;
    uint8_t param_idx;
    uint8_t reserved;
    uint32_t value;
};

struct zdrv_summary {
    uint8_t total;
    uint8_t active;
    uint8_t ready;
    uint8_t standby;
    uint8_t off;
    uint8_t missing_blob;
    uint8_t unlicensed;
    uint8_t errors;
    uint8_t avg_health_pct;
    uint8_t perf_score_pct;      /* 0..100 weighted tuning/health score */
    uint8_t active_profile;
    uint8_t reserved;
    uint32_t total_ops;
    uint32_t total_resets;
    uint32_t total_auto_recovers;
};

/* Compact checksummed persistence snapshot for reboot-safe customization. */
struct zdrv_saved_slot {
    uint8_t id;
    uint8_t power_mode;
    uint8_t flags;
    uint8_t reserved;
    uint32_t primary_value;
    struct zdrv_tuning tuning;
};

struct zdrv_profile_blob {
    uint32_t magic;
    uint16_t version;
    uint8_t active_profile;
    uint8_t count;
    struct zdrv_saved_slot slots[ZDRV_ID_COUNT];
    uint32_t fnv1a_checksum;
};

struct zdrv_table {
    uint32_t count;
    uint32_t cmd_ok;
    uint32_t cmd_rejected;
    uint8_t active_profile;
    uint8_t reserved[3];
    struct zdrv_entry entries[ZDRV_MAX_DRIVERS];
};

/* Core catalog & lookup. */
void zdrv_init_g560_catalog(struct zdrv_table *tbl);
struct zdrv_entry *zdrv_find_by_id(struct zdrv_table *tbl, uint8_t id);
const struct zdrv_entry *zdrv_find_by_id_const(const struct zdrv_table *tbl, uint8_t id);

/* Command dispatcher with strict safety & fail-closed checks. */
int zdrv_apply_cmd(struct zdrv_table *tbl, const struct zdrv_control_op *op);

/* One-click system optimization profiles (ECO/BALANCED/TURBO/MEDIA/GAMING). */
int zdrv_apply_profile(struct zdrv_table *tbl, enum zdrv_profile prof);

/* Detailed custom per-driver tuning with safety clamping. */
int zdrv_set_tuning(struct zdrv_table *tbl, uint8_t id, const struct zdrv_tuning *t);
int zdrv_reset_driver_defaults(struct zdrv_table *tbl, uint8_t id);

/* Error reporting & watchdog auto-recovery. */
int zdrv_record_error(struct zdrv_table *tbl, uint8_t id, int transient);

/* Reboot-safe checksummed export/import of user customizations. */
int zdrv_export_blob(const struct zdrv_table *tbl, struct zdrv_profile_blob *out);
int zdrv_import_blob(struct zdrv_table *tbl, const struct zdrv_profile_blob *in);

/* Diagnostics, filtering, and weighted 0..100 optimization score. */
int zdrv_get_summary(const struct zdrv_table *tbl, struct zdrv_summary *out);
uint8_t zdrv_calc_perf_score(const struct zdrv_table *tbl);
uint32_t zdrv_count_by_class(const struct zdrv_table *tbl, uint8_t cls);

/* Human-readable short labels (static const, zero heap). */
const char *zdrv_state_label(uint8_t state);
const char *zdrv_class_label(uint8_t cls);
const char *zdrv_profile_label(uint8_t prof);

#endif
