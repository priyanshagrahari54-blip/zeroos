#ifndef ZEROOS_ZDRV_CTL_CORE_H
#define ZEROOS_ZDRV_CTL_CORE_H

#include "types.h"

/*
 * ZeroOS Unified G560 Driver Control Plane (Device Manager Core).
 *
 * Single zero-heap, integer-only, freestanding interface to inspect,
 * monitor health, reset, enable/disable, and tune every Lenovo G560
 * (20042 / 29CN38WW) driver from one unified control surface.
 *
 * Honesty & Safety invariants:
 *  - Drivers requiring missing external proprietary blobs (e.g. BCM4313
 *    microcode) stay ZDRV_STATE_MISSING_BLOB until fw_ready is verified.
 *  - Lawful DRM (ZCDM) stays ZDRV_STATE_UNLICENSED without a licensed CDM;
 *    never spoofed or bypassed.
 *  - Ironlake iGPU keeps display-invariant protection on reset/disable.
 */

#define ZDRV_MAX_DRIVERS 16U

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
#define ZDRV_CAP_PROTECTED    (1U << 10) /* e.g. live display invariant */

/* Generic flag indices for ZDRV_CMD_SET_FLAG. */
#define ZDRV_FLAG_MUTE          0U
#define ZDRV_FLAG_HT40          1U
#define ZDRV_FLAG_CAM_ACTIVE    2U
#define ZDRV_FLAG_NO_DOWNSCALE  3U
#define ZDRV_FLAG_TP_TAP        4U
#define ZDRV_FLAG_TP_SCROLL2F   5U
#define ZDRV_FLAG_TP_PALM       6U

struct zdrv_entry {
    uint8_t id;
    uint8_t cls;
    uint8_t state;
    uint8_t enabled;
    uint8_t power_mode;
    uint8_t fw_ready;
    uint8_t health_pct;      /* 0..100 */
    uint8_t flags;           /* bitmask of ZDRV_FLAG_* */
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t caps;
    uint32_t primary_value;  /* volume/brightness/channel/fan/route */
    uint32_t secondary_val;  /* e.g. link_mbps_x10 / route / mcs */
    uint32_t ops_count;
    uint32_t reset_count;
    uint32_t error_count;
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
    uint8_t reserved[3];
    uint32_t total_ops;
    uint32_t total_resets;
};

struct zdrv_table {
    uint32_t count;
    uint32_t cmd_ok;
    uint32_t cmd_rejected;
    struct zdrv_entry entries[ZDRV_MAX_DRIVERS];
};

/* Initialize table with verified Lenovo G560 (20042 / 29CN38WW) driver catalog. */
void zdrv_init_g560_catalog(struct zdrv_table *tbl);

/* Lookup driver entry by ID (returns NULL if missing). */
struct zdrv_entry *zdrv_find_by_id(struct zdrv_table *tbl, uint8_t id);
const struct zdrv_entry *zdrv_find_by_id_const(const struct zdrv_table *tbl, uint8_t id);

/* Execute a unified control command with strict safety & fail-closed checks. */
int zdrv_apply_cmd(struct zdrv_table *tbl, const struct zdrv_control_op *op);

/* Aggregate health/state summary across all registered drivers. */
int zdrv_get_summary(const struct zdrv_table *tbl, struct zdrv_summary *out);

/* Count drivers matching a specific class (Device Manager category view). */
uint32_t zdrv_count_by_class(const struct zdrv_table *tbl, uint8_t cls);

/* Human-readable short labels (static const, zero heap). */
const char *zdrv_state_label(uint8_t state);
const char *zdrv_class_label(uint8_t cls);

#endif
