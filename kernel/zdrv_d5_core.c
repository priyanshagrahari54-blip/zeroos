#include "zdrv_d5_core.h"

#define ZD5_BLOB_MIN_BYTES 64U
#define ZD5_BLOB_MAX_BYTES (256U * 1024U)

static const struct zd5_cap_entry g_zd5_caps[ZD5_CAP_COUNT] = {
    {
        ZD5_CAP_BRCMSMAC_FW,
        ZD5_ST_MISSING_USER_BLOB,
        0U, 1U,
        "bcm4313-fw-blob",
        "proprietary brcmsmac microcode not redistributed",
        "RTL810xE Ethernet or USB RNDIS/CDC-ECM tethering"
    },
    {
        ZD5_CAP_WIN32_DX_WHQL,
        ZD5_ST_OUT_OF_SCOPE,
        0U, 1U,
        "win32-dx-whql",
        "Win32 PE/DX10-12 runtime and Microsoft WHQL certs not shipped",
        "native ZeroOS ELF + z3d_core software/Ironlake renderer"
    },
    {
        ZD5_CAP_DRM_WIDEVINE_HDCP,
        ZD5_ST_LICENSE_REQUIRED,
        0U, 1U,
        "drm-widevine-hdcp",
        "Widevine L1 / PlayReady CDM and HDCP hardware keys absent",
        "open unencrypted H.264/media (zh264_parse_sps + zvideo_fps_core)"
    },
    {
        ZD5_CAP_TPM2_ATTEST,
        ZD5_ST_HARDWARE_ABSENT,
        0U, 1U,
        "tpm2-attest",
        "physical TPM 2.0 chip absent on Lenovo G560 (20042)",
        "software ChaCha20-Poly1305 (kernel/crypto.h)"
    },
    {
        ZD5_CAP_BT_APTX_LDAC,
        ZD5_ST_LICENSE_REQUIRED,
        0U, 1U,
        "bt-aptx-ldac",
        "Qualcomm aptX and Sony LDAC licenses absent",
        "open Bluetooth SBC A2DP + HFP/SCO (zbt_core)"
    },
    {
        ZD5_CAP_DOLBY_ATMOS,
        ZD5_ST_LICENSE_REQUIRED,
        0U, 1U,
        "dolby-atmos",
        "Dolby Atmos spatial license absent",
        "native stereo DSP EQ/limiter/mixer/Q16 resampler (audio_core)"
    },
    {
        ZD5_CAP_EC0_HW_WRITE,
        ZD5_ST_SAFETY_LOCKED,
        0U, 1U,
        "ec0-hw-write",
        "locked until Stage D4 sustained load thermal curve is verified",
        "read-only EC0 telemetry (ec_g560_write_allowed() == 0)"
    }
};

static uint32_t g_zd5_blocked = 0U;

void zd5_init(void)
{
    g_zd5_blocked = 0U;
}

const struct zd5_cap_entry *zd5_get_entry(enum zd5_cap_id id)
{
    if ((uint32_t)id >= (uint32_t)ZD5_CAP_COUNT) {
        return (const struct zd5_cap_entry *)0;
    }
    return &g_zd5_caps[(uint32_t)id];
}

int zd5_request_cap(enum zd5_cap_id id, const char **fallback_out)
{
    const struct zd5_cap_entry *e = zd5_get_entry(id);
    if (fallback_out) {
        *fallback_out = e ? e->open_fallback : (const char *)0;
    }
    /* Fail-closed: never grant or spoof any Stage D5 boundary capability. */
    g_zd5_blocked++;
    return -1;
}

int zd5_validate_user_blob(const uint8_t *buf, uint32_t len,
                           struct zd5_blob_check *out)
{
    uint32_t i;
    uint8_t all_zero = 1U;
    uint8_t all_ff = 1U;
    uint64_t h = 14695981039346656037ULL; /* FNV-1a 64-bit offset basis */

    if (!out) {
        return -1;
    }
    out->accepted = 0U;
    out->status = (uint8_t)ZD5_ST_MISSING_USER_BLOB;
    out->reserved = 0U;
    out->size_bytes = len;
    out->fnv1a_64 = 0ULL;

    if (!buf || len < ZD5_BLOB_MIN_BYTES || len > ZD5_BLOB_MAX_BYTES) {
        return -1;
    }
    for (i = 0U; i < len; ++i) {
        uint8_t b = buf[i];
        if (b != 0x00U) all_zero = 0U;
        if (b != 0xFFU) all_ff = 0U;
        h ^= (uint64_t)b;
        h *= 1099511628211ULL;
    }
    if (all_zero || all_ff) {
        return -1; /* Reject blank/erased flash image */
    }
    out->accepted = 1U;
    out->status = (uint8_t)ZD5_ST_PENDING_VERIFY;
    out->fnv1a_64 = h;
    return 0;
}

void zd5_get_audit(struct zd5_audit_stats *out)
{
    uint32_t i;
    if (!out) {
        return;
    }
    out->total_caps = (uint32_t)ZD5_CAP_COUNT;
    out->license_required = 0U;
    out->missing_blob = 0U;
    out->safety_locked = 0U;
    out->out_of_scope = 0U;
    out->hw_absent = 0U;
    out->fallbacks_ready = 0U;
    out->blocked_requests = g_zd5_blocked;

    for (i = 0U; i < (uint32_t)ZD5_CAP_COUNT; ++i) {
        if (g_zd5_caps[i].has_fallback) {
            out->fallbacks_ready++;
        }
        switch (g_zd5_caps[i].status) {
        case ZD5_ST_LICENSE_REQUIRED:  out->license_required++; break;
        case ZD5_ST_MISSING_USER_BLOB: out->missing_blob++; break;
        case ZD5_ST_SAFETY_LOCKED:     out->safety_locked++; break;
        case ZD5_ST_OUT_OF_SCOPE:      out->out_of_scope++; break;
        case ZD5_ST_HARDWARE_ABSENT:   out->hw_absent++; break;
        default: break;
        }
    }
}
