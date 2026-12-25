#ifndef ZEROOS_ZD5_OPEN_STACK_CORE_H
#define ZEROOS_ZD5_OPEN_STACK_CORE_H

#include "types.h"
#include "crypto.h"

/* ============================================================================
 * ZeroOS 58th Core — Open-Spec Equivalents for Stage D5 Boundaries
 *
 * Pure integer, zero-heap, zero-FP/SIMD (-mgeneral-regs-only, -nostdinc).
 *
 * STRICT ANTI-SPOOFING: ZERO proprietary blobs, ZERO fake WHQL/TPM2 certs,
 * ZERO DRM bypass (zcdm_core stays ZCDM_LEVEL_NONE), ZERO licensed Dolby/
 * aptX/LDAC codecs. Instead ships REAL, legal, open-spec engineering:
 *
 *   1. Open Binaural Spatial Stereo (crossfeed + ILD/ITD 3D pan) & BT
 *      Packet-Loss Concealment (PLC) fade-out/in.
 *   2. Open Driver/Firmware Package Manifest verifier backed by REAL
 *      RFC 8439 Poly1305 MAC (kernel/crypto.h).
 *   3. Honest Win32 PE32 / PE32+ (.exe) header inspector (classifies arch,
 *      subsystem, sections; NEVER fakes .exe execution).
 *   4. Standard brcmsmac bcm43xx_hdr firmware container parser (parses
 *      USER-SUPPLIED firmware safely; ZERO Broadcom code bundled).
 * ============================================================================ */

/* ---- 1. Open Binaural Spatial Stereo + BT PLC ---- */

struct zbinaural_cfg {
    int8_t   azimuth_deg;      /* -90 (full left) .. 0 (center) .. +90 (right) */
    uint8_t  crossfeed_q8;     /* 0..128 (e.g. 64 = gentle headphone crossfeed) */
    uint16_t width_q8;         /* 0..256 (256 = normal stereo, 128 = narrower) */
};

/* Applies pure-integer crossfeed + ILD pan in-place to interleaved stereo PCM. */
void zbinaural_pan_crossfeed(int16_t *pcm_lr, uint32_t frames,
                             const struct zbinaural_cfg *cfg);

/* Open BT Packet-Loss Concealment: replaces missing frame with damped decay
 * from last good stereo sample (eliminates clicks/pops on dropped packets). */
void zbt_plc_conceal(int16_t last_l, int16_t last_r,
                     int16_t *out_lr, uint32_t frames);

/* ---- 2. Open Package/Driver Manifest Verifier (RFC 8439 Poly1305) ---- */

#define ZPKG_MAGIC 0x474B505AU /* "ZPKG" little-endian */

struct zpkg_manifest {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint16_t pci_vendor;
    uint16_t pci_device;
    uint32_t payload_len;
    uint8_t  tag[ZEROOS_POLY1305_TAG_LEN];
};

/* Returns 0 ONLY when magic, length bounds, AND constant-time Poly1305 tag match. */
int zpkg_verify_manifest(const struct zpkg_manifest *m,
                         const uint8_t *payload, uint32_t payload_len,
                         const uint8_t key[ZEROOS_POLY1305_KEY_LEN]);

/* ---- 3. Honest PE32 / PE32+ (.exe) Header Inspector ---- */

#define ZPE_MACHINE_I386   0x014CU
#define ZPE_MACHINE_AMD64  0x8664U
#define ZPE_SUBSYS_GUI     2U
#define ZPE_SUBSYS_CUI     3U

#define ZPE_ERR_NOT_PE              (-1)
#define ZPE_ERR_UNSUPPORTED_RUNTIME (-2) /* Valid PE parsed, runtime intentionally absent */

struct zpe_info {
    uint16_t machine;
    uint16_t num_sections;
    uint16_t opt_magic;    /* 0x010B = PE32, 0x020B = PE32+ */
    uint16_t subsystem;
    uint32_t size_of_image;
    uint8_t  is_64bit;
    uint8_t  runtime_supported; /* Always 0 (honest: no Win32 subsystem) */
    uint16_t reserved;
};

/* Parses real MZ/PE headers. Returns ZPE_ERR_UNSUPPORTED_RUNTIME when valid
 * (populating *out) so callers can display exact honest info. */
int zpe_inspect_header(const uint8_t *buf, uint32_t len, struct zpe_info *out);

/* ---- 4. Standard brcmsmac bcm43xx_hdr Firmware Container Parser ---- */

#define ZBRCM_FW_TYPE_UCODE    0U
#define ZBRCM_FW_TYPE_PCM      1U
#define ZBRCM_FW_TYPE_IV       2U

struct zbrcm_fw_summary {
    uint32_t section_count;
    uint32_t ucode_bytes;
    uint32_t pcm_bytes;
    uint32_t iv_bytes;
    uint8_t  valid;
    uint8_t  reserved[3];
};

/* Bounds-checked parser for user-supplied brcmsmac 8-byte BE section headers. */
int zbrcm_parse_fw_container(const uint8_t *buf, uint32_t len,
                             struct zbrcm_fw_summary *out);

#endif /* ZEROOS_ZD5_OPEN_STACK_CORE_H */
