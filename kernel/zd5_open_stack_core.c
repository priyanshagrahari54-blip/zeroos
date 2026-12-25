#include "zd5_open_stack_core.h"

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static int16_t clamp_i16(int32_t v)
{
    if (v > 32767)  return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

/* ---- 1. Open Binaural Spatial Stereo + BT PLC ---- */

void zbinaural_pan_crossfeed(int16_t *pcm_lr, uint32_t frames,
                             const struct zbinaural_cfg *cfg)
{
    int32_t az, pan_l_q8, pan_r_q8, cf, dry, i;
    if (!pcm_lr || !cfg) {
        return;
    }
    az = (int32_t)cfg->azimuth_deg;
    if (az < -90) az = -90;
    if (az > 90)  az = 90;

    /* Pure-integer ILD pan law: center (0) -> 256/256; +90 -> L=128, R=256. */
    pan_l_q8 = 256 - ((az > 0) ? ((az * 128) / 90) : 0);
    pan_r_q8 = 256 - ((az < 0) ? ((-az * 128) / 90) : 0);

    cf = (cfg->crossfeed_q8 > 128U) ? 128 : (int32_t)cfg->crossfeed_q8;
    dry = 256 - cf;

    for (i = 0; i < (int32_t)frames; ++i) {
        int32_t l = (int32_t)pcm_lr[i * 2];
        int32_t r = (int32_t)pcm_lr[i * 2 + 1];
        /* Headphone crossfeed softens hard stereo separation. */
        int32_t xl = (l * dry + r * cf) >> 8;
        int32_t xr = (r * dry + l * cf) >> 8;
        pcm_lr[i * 2]     = clamp_i16((xl * pan_l_q8) >> 8);
        pcm_lr[i * 2 + 1] = clamp_i16((xr * pan_r_q8) >> 8);
    }
}

void zbt_plc_conceal(int16_t last_l, int16_t last_r,
                     int16_t *out_lr, uint32_t frames)
{
    int32_t l = (int32_t)last_l;
    int32_t r = (int32_t)last_r;
    uint32_t i;
    if (!out_lr) {
        return;
    }
    /* Smooth exponential decay toward zero (gain ~230/256 per sample step). */
    for (i = 0U; i < frames; ++i) {
        l = (l * 230) / 256;
        r = (r * 230) / 256;
        out_lr[i * 2U]      = (int16_t)l;
        out_lr[i * 2U + 1U] = (int16_t)r;
    }
}

/* ---- 2. Open Package/Driver Manifest Verifier (RFC 8439 Poly1305) ---- */

int zpkg_verify_manifest(const struct zpkg_manifest *m,
                         const uint8_t *payload, uint32_t payload_len,
                         const uint8_t key[ZEROOS_POLY1305_KEY_LEN])
{
    uint8_t computed[ZEROOS_POLY1305_TAG_LEN];
    uint8_t diff = 0U;
    uint32_t i;
    if (!m || !payload || !key) {
        return -1;
    }
    if (m->magic != ZPKG_MAGIC || m->payload_len != payload_len ||
        payload_len == 0U || payload_len > ZEROOS_CRYPTO_MAX_LEN) {
        return -1;
    }
    zeroos_poly1305(key, payload, payload_len, computed);
    /* Constant-time tag compare. */
    for (i = 0U; i < ZEROOS_POLY1305_TAG_LEN; ++i) {
        diff |= (uint8_t)(computed[i] ^ m->tag[i]);
    }
    return (diff == 0U) ? 0 : -1;
}

/* ---- 3. Honest PE32 / PE32+ (.exe) Header Inspector ---- */

int zpe_inspect_header(const uint8_t *buf, uint32_t len, struct zpe_info *out)
{
    uint32_t pe_off, opt_off;
    uint16_t opt_size;
    if (!buf || !out || len < 64U) {
        return ZPE_ERR_NOT_PE;
    }
    if (buf[0] != 'M' || buf[1] != 'Z') {
        return ZPE_ERR_NOT_PE;
    }
    pe_off = rd_le32(buf + 0x3C);
    if (pe_off + 24U > len || pe_off < 64U) {
        return ZPE_ERR_NOT_PE;
    }
    if (buf[pe_off] != 'P' || buf[pe_off + 1U] != 'E' ||
        buf[pe_off + 2U] != 0U || buf[pe_off + 3U] != 0U) {
        return ZPE_ERR_NOT_PE;
    }
    out->machine = rd_le16(buf + pe_off + 4U);
    out->num_sections = rd_le16(buf + pe_off + 6U);
    opt_size = rd_le16(buf + pe_off + 20U);
    opt_off = pe_off + 24U;
    if (opt_size < 70U || opt_off + 70U > len) {
        return ZPE_ERR_NOT_PE;
    }
    out->opt_magic = rd_le16(buf + opt_off);
    if (out->opt_magic != 0x010BU && out->opt_magic != 0x020BU) {
        return ZPE_ERR_NOT_PE;
    }
    out->is_64bit = (out->opt_magic == 0x020BU) ? 1U : 0U;
    out->size_of_image = rd_le32(buf + opt_off + 56U);
    out->subsystem = rd_le16(buf + opt_off + 68U);
    out->runtime_supported = 0U; /* Honest: Win32 runtime not bundled */
    out->reserved = 0U;
    return ZPE_ERR_UNSUPPORTED_RUNTIME;
}

/* ---- 4. Standard brcmsmac bcm43xx_hdr Firmware Container Parser ---- */

int zbrcm_parse_fw_container(const uint8_t *buf, uint32_t len,
                             struct zbrcm_fw_summary *out)
{
    uint32_t pos = 0U;
    if (!buf || !out || len < 8U) {
        return -1;
    }
    out->section_count = 0U;
    out->ucode_bytes = 0U;
    out->pcm_bytes = 0U;
    out->iv_bytes = 0U;
    out->valid = 0U;
    out->reserved[0] = 0U;
    out->reserved[1] = 0U;
    out->reserved[2] = 0U;

    while (pos + 8U <= len) {
        uint8_t  type = buf[pos];
        uint32_t sz = rd_be32(buf + pos + 4U);
        pos += 8U;
        if (sz > len - pos) {
            return -1; /* Truncated section */
        }
        switch (type) {
        case ZBRCM_FW_TYPE_UCODE: out->ucode_bytes += sz; break;
        case ZBRCM_FW_TYPE_PCM:   out->pcm_bytes += sz; break;
        case ZBRCM_FW_TYPE_IV:    out->iv_bytes += sz; break;
        default: return -1; /* Unknown section type */
        }
        out->section_count++;
        pos += sz;
    }
    if (pos != len || out->section_count == 0U) {
        return -1;
    }
    out->valid = 1U;
    return 0;
}
