#ifndef ZEROOS_ZDRV_D5_CORE_H
#define ZEROOS_ZDRV_D5_CORE_H

#include "types.h"

/* ============================================================================
 * ZeroOS Stage D5 Honest Boundary & Anti-Spoof Gate (56th core)
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 *
 * Enforces legal, proprietary, hardware-absence, and thermal-safety limits at
 * runtime so ZeroOS NEVER spoofs Broadcom blobs, WHQL signatures, Widevine /
 * PlayReady / HDCP DRM keys, TPM 2.0 attestation, Dolby Atmos / aptX / LDAC
 * licenses, or unverified EC0 writes.
 * ============================================================================ */

enum zd5_cap_id {
    ZD5_CAP_BRCMSMAC_FW = 0,     /* Proprietary Broadcom Wi-Fi microcode blob */
    ZD5_CAP_WIN32_DX_WHQL,       /* Win32 .exe/.msi, DirectX 10-12, WHQL certs */
    ZD5_CAP_DRM_WIDEVINE_HDCP,   /* Widevine L1 / PlayReady CDM & HDCP keys */
    ZD5_CAP_TPM2_ATTEST,         /* Hardware TPM 2.0 (absent on G560 20042) */
    ZD5_CAP_BT_APTX_LDAC,        /* Licensed aptX / LDAC Bluetooth codecs */
    ZD5_CAP_DOLBY_ATMOS,         /* Licensed Dolby Atmos spatial audio */
    ZD5_CAP_EC0_HW_WRITE,        /* EC0 fan/charge writes before D4 proof */
    ZD5_CAP_COUNT
};

enum zd5_status {
    ZD5_ST_MISSING_USER_BLOB = 0,
    ZD5_ST_OUT_OF_SCOPE,
    ZD5_ST_LICENSE_REQUIRED,
    ZD5_ST_HARDWARE_ABSENT,
    ZD5_ST_SAFETY_LOCKED,
    ZD5_ST_PENDING_VERIFY
};

struct zd5_cap_entry {
    uint8_t     id;
    uint8_t     status;
    uint8_t     spoof_allowed;   /* Always 0 (fail-closed invariant) */
    uint8_t     has_fallback;    /* Always 1 (honest open fallback exists) */
    const char *name;
    const char *reason;
    const char *open_fallback;
};

struct zd5_blob_check {
    uint8_t  accepted;           /* 1 = structurally valid user blob (NOT vendor-signed) */
    uint8_t  status;             /* ZD5_ST_PENDING_VERIFY or ZD5_ST_MISSING_USER_BLOB */
    uint16_t reserved;
    uint32_t size_bytes;
    uint64_t fnv1a_64;
};

struct zd5_audit_stats {
    uint32_t total_caps;
    uint32_t license_required;
    uint32_t missing_blob;
    uint32_t safety_locked;
    uint32_t out_of_scope;
    uint32_t hw_absent;
    uint32_t fallbacks_ready;
    uint32_t blocked_requests;
};

void zd5_init(void);
const struct zd5_cap_entry *zd5_get_entry(enum zd5_cap_id id);
/* Fail-closed request gate: returns -1 and increments blocked_requests for
 * any non-open / unverified Stage D5 capability. Never fakes success. */
int zd5_request_cap(enum zd5_cap_id id, const char **fallback_out);
/* Structural check for a user-supplied brcmsmac blob (64B..256KiB, non-blank).
 * Computes FNV-1a 64-bit hash; NEVER claims Broadcom cryptographic signing. */
int zd5_validate_user_blob(const uint8_t *buf, uint32_t len,
                           struct zd5_blob_check *out);
void zd5_get_audit(struct zd5_audit_stats *out);

#endif /* ZEROOS_ZDRV_D5_CORE_H */
