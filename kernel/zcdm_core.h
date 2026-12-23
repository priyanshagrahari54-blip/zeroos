#ifndef ZEROOS_ZCDM_CORE_H
#define ZEROOS_ZCDM_CORE_H

#include "types.h"

/*
 * ZeroOS Lawful EME / CDM Host Interface & Security Readiness Gate (zcdm_core).
 *
 * Implements the standard W3C Encrypted Media Extensions (EME) session
 * lifecycle with strict fail-closed hardware/license attestation.
 *
 * Strict Legal & Security Contract:
 *  - ZERO DRM bypass, ZERO key extraction, ZERO certificate spoofing.
 *  - Netflix / Prime / Disney+ protected playback stays cleanly refused
 *    until a properly licensed external CDM binary (Widevine L3/L1 or
 *    PlayReady) AND required HDCP/TEE hardware capabilities are present.
 *  - On Lenovo G560 (20042, Ironlake Gen5 8086:0046, Pentium P6100),
 *    default attestation honestly reports ZCDM_LEVEL_NONE.
 */

#define ZCDM_MAX_SESSIONS 4U

/* Lawful security certification level. */
#define ZCDM_LEVEL_NONE      0U /* No licensed CDM installed -> DRM denied */
#define ZCDM_LEVEL_SW_L3     1U /* Licensed SW CDM (max 720p SD/HD only) */
#define ZCDM_LEVEL_HW_L1_14  2U /* TEE + HDCP 1.4 + licensed L1 (max 1080p) */
#define ZCDM_LEVEL_HW_L1_22  3U /* TEE + HDCP 2.2 + licensed L1 (max 4K) */

/* EME session states. */
#define ZCDM_SESS_EMPTY      0U
#define ZCDM_SESS_OPEN       1U
#define ZCDM_SESS_LICENSE_OK 2U
#define ZCDM_SESS_CLOSED     3U

/* Platform attestation input (read honestly from real hardware/filesystem). */
struct zcdm_platform_caps {
    uint8_t licensed_cdm_installed; /* 1 only if verified signed vendor CDM present */
    uint8_t tee_enclave_ready;      /* 1 = HW TEE / PlayReady / SGX secure path */
    uint8_t hdcp_version;           /* 0 = none/uncertified, 14 = HDCP 1.4, 22 = HDCP 2.2 */
    uint8_t verified_boot_chain;    /* 1 = signed boot chain */
};

struct zcdm_session {
    uint32_t session_id;
    uint8_t state;
    uint8_t level;
    uint16_t max_w;
    uint16_t max_h;
    uint16_t reserved;
};

struct zcdm_host {
    uint8_t security_level;
    uint8_t reserved[3];
    uint32_t next_id;
    uint32_t refusals_unlicensed;
    uint32_t licenses_accepted;
    struct zcdm_session sessions[ZCDM_MAX_SESSIONS];
};

/* Honest hardware/license probe (never fakes L1/L3). */
uint8_t zcdm_probe_security_level(const struct zcdm_platform_caps *caps);

/* Maximum lawful resolution allowed for a given ZCDM_LEVEL_* (0x0 if NONE). */
void zcdm_max_allowed_resolution(uint8_t level, uint16_t *max_w, uint16_t *max_h);

/* Initialize host with real platform caps (fail-closed on NULL). */
void zcdm_host_init(struct zcdm_host *h, const struct zcdm_platform_caps *caps);

/* W3C EME lifecycle: create -> update_license -> can_play -> close. */
int zcdm_create_session(struct zcdm_host *h, uint32_t *session_id_out);
int zcdm_update_license(struct zcdm_host *h, uint32_t session_id,
                        const uint8_t *signed_license, uint32_t len);
int zcdm_can_play_res(const struct zcdm_host *h, uint32_t session_id,
                      uint16_t width, uint16_t height);
int zcdm_close_session(struct zcdm_host *h, uint32_t session_id);

#endif
