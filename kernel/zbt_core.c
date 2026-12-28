#include "zbt_core.h"

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

static uint32_t zbt_msb32(uint32_t v) {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long idx = 0UL;
    return _BitScanReverse(&idx, v) ? (uint32_t)idx : 0U;
#elif defined(__GNUC__) || defined(__clang__)
    return 31U - (uint32_t)__builtin_clz(v);
#else
    uint32_t r = 0U;
    while (v >>= 1U) r++;
    return r;
#endif
}

/* --- 1. Hardware & USB HCI dongle detection --- */

int zbt_usb_is_hci_adapter(uint8_t dev_class, uint8_t subclass, uint8_t proto) {
    return (dev_class == ZBT_USB_CLASS_WIRELESS &&
            subclass == ZBT_USB_SUBCLASS_RF &&
            proto == ZBT_USB_PROTO_BLUETOOTH) ? 1 : 0;
}

uint8_t zbt_hw_probe_status(int usb_hci_present, int ec_btps_present, int rfkill_on) {
    if (!usb_hci_present && !ec_btps_present)
        return ZBT_HW_NO_ADAPTER_NEED_DONGLE;
    if (!rfkill_on)
        return ZBT_HW_RADIO_RFKILL_OFF;
    return ZBT_HW_ADAPTER_READY;
}

/* --- 2. HCI command builder & event parser --- */

int zbt_hci_build_cmd(uint16_t opcode, const uint8_t *params, uint8_t param_len,
                      uint8_t *out_buf, uint32_t out_cap) {
    if (!out_buf || out_cap < (uint32_t)param_len + 3U)
        return -1;
    if (param_len > 0U && !params)
        return -1;
    out_buf[0] = (uint8_t)(opcode & 0xFFU);
    out_buf[1] = (uint8_t)((opcode >> 8) & 0xFFU);
    out_buf[2] = param_len;
    for (uint8_t i = 0U; i < param_len; ++i)
        out_buf[3U + i] = params[i];
    return (int)(3U + (uint32_t)param_len);
}

static void zero_evt(struct zbt_hci_evt_info *out) {
    uint8_t *p = (uint8_t *)out;
    for (uint32_t i = 0U; i < sizeof(*out); ++i)
        p[i] = 0U;
}

int zbt_hci_parse_evt(const uint8_t *buf, uint32_t len,
                      struct zbt_hci_evt_info *out) {
    if (!buf || !out || len < 2U)
        return -1;
    uint8_t evt = buf[0];
    uint8_t plen = buf[1];
    if (len < 2U + (uint32_t)plen)
        return -1;

    zero_evt(out);
    out->evt_code = evt;
    out->param_len = plen;
    const uint8_t *p = buf + 2U;

    switch (evt) {
    case ZBT_HCI_EVT_CMD_COMPLETE:
        if (plen < 3U) return -1;
        out->num_cmds = p[0];
        out->opcode = (uint16_t)p[1] | ((uint16_t)p[2] << 8);
        if (plen >= 4U) {
            out->status = p[3];
            out->payload = p + 4U;
            out->payload_len = (uint8_t)(plen - 4U);
        }
        return 0;

    case ZBT_HCI_EVT_CMD_STATUS:
        if (plen < 4U) return -1;
        out->status = p[0];
        out->num_cmds = p[1];
        out->opcode = (uint16_t)p[2] | ((uint16_t)p[3] << 8);
        return 0;

    case ZBT_HCI_EVT_CONN_COMPLETE:
        if (plen < 11U) return -1;
        out->status = p[0];
        out->conn_handle = (uint16_t)p[1] | ((uint16_t)(p[2] & 0x0FU) << 8);
        for (uint8_t i = 0U; i < 6U; ++i)
            out->bd_addr[i] = p[3U + i];
        return 0;

    case ZBT_HCI_EVT_DISCONN_COMPLETE:
        if (plen < 4U) return -1;
        out->status = p[0];
        out->conn_handle = (uint16_t)p[1] | ((uint16_t)(p[2] & 0x0FU) << 8);
        out->reason = p[3];
        return 0;

    case ZBT_HCI_EVT_INQUIRY_RESULT:
        if (plen < 15U || p[0] == 0U) return -1;
        for (uint8_t i = 0U; i < 6U; ++i)
            out->bd_addr[i] = p[1U + i];
        out->cod = (uint32_t)p[9] | ((uint32_t)p[10] << 8) | ((uint32_t)p[11] << 16);
        return 0;

    case ZBT_HCI_EVT_INQUIRY_RESULT_RSSI:
        if (plen < 15U || p[0] == 0U) return -1;
        for (uint8_t i = 0U; i < 6U; ++i)
            out->bd_addr[i] = p[1U + i];
        out->cod = (uint32_t)p[9] | ((uint32_t)p[10] << 8) | ((uint32_t)p[11] << 16);
        out->rssi = (int8_t)p[14];
        return 0;

    default:
        out->payload = p;
        out->payload_len = plen;
        return 0;
    }
}

/* --- 3. Class-of-Device earbuds detector & Windows 11 Swift Pair --- */

int zbt_cod_is_audio_buds(uint32_t cod) {
    /* Major Device Class = bits [12:8], Audio/Video = 0x04. */
    uint32_t major = (cod >> 8) & 0x1FU;
    /* Minor Device Class = bits [7:2]: 1=Headset, 2=Hands-free,
     * 4=Microphone, 5=Loudspeaker, 6=Headphones, 7=Portable Audio. */
    uint32_t minor = (cod >> 2) & 0x3FU;
    if (major != 0x04U)
        return 0;
    return (minor == 0x01U || minor == 0x02U || minor == 0x06U ||
            minor == 0x07U || minor == 0x05U) ? 1 : 0;
}

int zbt_parse_swift_pair_adv(const uint8_t *mfg_data, uint8_t len,
                             struct zbt_swift_pair_info *out) {
    if (!mfg_data || !out || len < 5U)
        return -1;
    /* Format: [0..1]=0x0006 LE, [2]=0x03 Beacon, [3]=sub-scenario,
     * [4]=reserved/rssi byte, [5..]=UTF-8 display name (optional). */
    uint16_t company = (uint16_t)mfg_data[0] | ((uint16_t)mfg_data[1] << 8);
    if (company != ZBT_MS_COMPANY_ID || mfg_data[2] != ZBT_SWIFT_PAIR_BEACON)
        return -1;

    out->valid = 1U;
    out->sub_scenario = mfg_data[3];
    uint8_t nlen = (len > 5U) ? (uint8_t)(len - 5U) : 0U;
    if (nlen > 31U) nlen = 31U;
    for (uint8_t i = 0U; i < nlen; ++i)
        out->name[i] = (char)mfg_data[5U + i];
    out->name[nlen] = '\0';
    out->name_len = nlen;
    return 0;
}

/* --- 4. L2CAP framing & A2DP SBC codec header + CRC-8 --- */

int zbt_l2cap_build_hdr(uint16_t payload_len, uint16_t cid,
                        uint8_t *out_buf, uint32_t out_cap) {
    if (!out_buf || out_cap < 4U)
        return -1;
    out_buf[0] = (uint8_t)(payload_len & 0xFFU);
    out_buf[1] = (uint8_t)((payload_len >> 8) & 0xFFU);
    out_buf[2] = (uint8_t)(cid & 0xFFU);
    out_buf[3] = (uint8_t)((cid >> 8) & 0xFFU);
    return 4;
}

static const uint8_t g_sbc_crc8_lut[256] = {
    0x00U, 0x1DU, 0x3AU, 0x27U, 0x74U, 0x69U, 0x4EU, 0x53U, 0xE8U, 0xF5U, 0xD2U, 0xCFU, 0x9CU, 0x81U, 0xA6U, 0xBBU,
    0xCDU, 0xD0U, 0xF7U, 0xEAU, 0xB9U, 0xA4U, 0x83U, 0x9EU, 0x25U, 0x38U, 0x1FU, 0x02U, 0x51U, 0x4CU, 0x6BU, 0x76U,
    0x87U, 0x9AU, 0xBDU, 0xA0U, 0xF3U, 0xEEU, 0xC9U, 0xD4U, 0x6FU, 0x72U, 0x55U, 0x48U, 0x1BU, 0x06U, 0x21U, 0x3CU,
    0x4AU, 0x57U, 0x70U, 0x6DU, 0x3EU, 0x23U, 0x04U, 0x19U, 0xA2U, 0xBFU, 0x98U, 0x85U, 0xD6U, 0xCBU, 0xECU, 0xF1U,
    0x13U, 0x0EU, 0x29U, 0x34U, 0x67U, 0x7AU, 0x5DU, 0x40U, 0xFBU, 0xE6U, 0xC1U, 0xDCU, 0x8FU, 0x92U, 0xB5U, 0xA8U,
    0xDEU, 0xC3U, 0xE4U, 0xF9U, 0xAAU, 0xB7U, 0x90U, 0x8DU, 0x36U, 0x2BU, 0x0CU, 0x11U, 0x42U, 0x5FU, 0x78U, 0x65U,
    0x94U, 0x89U, 0xAEU, 0xB3U, 0xE0U, 0xFDU, 0xDAU, 0xC7U, 0x7CU, 0x61U, 0x46U, 0x5BU, 0x08U, 0x15U, 0x32U, 0x2FU,
    0x59U, 0x44U, 0x63U, 0x7EU, 0x2DU, 0x30U, 0x17U, 0x0AU, 0xB1U, 0xACU, 0x8BU, 0x96U, 0xC5U, 0xD8U, 0xFFU, 0xE2U,
    0x26U, 0x3BU, 0x1CU, 0x01U, 0x52U, 0x4FU, 0x68U, 0x75U, 0xCEU, 0xD3U, 0xF4U, 0xE9U, 0xBAU, 0xA7U, 0x80U, 0x9DU,
    0xEBU, 0xF6U, 0xD1U, 0xCCU, 0x9FU, 0x82U, 0xA5U, 0xB8U, 0x03U, 0x1EU, 0x39U, 0x24U, 0x77U, 0x6AU, 0x4DU, 0x50U,
    0xA1U, 0xBCU, 0x9BU, 0x86U, 0xD5U, 0xC8U, 0xEFU, 0xF2U, 0x49U, 0x54U, 0x73U, 0x6EU, 0x3DU, 0x20U, 0x07U, 0x1AU,
    0x6CU, 0x71U, 0x56U, 0x4BU, 0x18U, 0x05U, 0x22U, 0x3FU, 0x84U, 0x99U, 0xBEU, 0xA3U, 0xF0U, 0xEDU, 0xCAU, 0xD7U,
    0x35U, 0x28U, 0x0FU, 0x12U, 0x41U, 0x5CU, 0x7BU, 0x66U, 0xDDU, 0xC0U, 0xE7U, 0xFAU, 0xA9U, 0xB4U, 0x93U, 0x8EU,
    0xF8U, 0xE5U, 0xC2U, 0xDFU, 0x8CU, 0x91U, 0xB6U, 0xABU, 0x10U, 0x0DU, 0x2AU, 0x37U, 0x64U, 0x79U, 0x5EU, 0x43U,
    0xB2U, 0xAFU, 0x88U, 0x95U, 0xC6U, 0xDBU, 0xFCU, 0xE1U, 0x5AU, 0x47U, 0x60U, 0x7DU, 0x2EU, 0x33U, 0x14U, 0x09U,
    0x7FU, 0x62U, 0x45U, 0x58U, 0x0BU, 0x16U, 0x31U, 0x2CU, 0x97U, 0x8AU, 0xADU, 0xB0U, 0xE3U, 0xFEU, 0xD9U, 0xC4U
};

uint8_t zbt_sbc_crc8(const uint8_t *data, uint32_t len) {
    /* Bluetooth A2DP SBC CRC-8: polynomial 0x1D, init 0x0F (256B LUT). */
    uint8_t crc = 0x0FU;
    if (!data)
        return crc;
    for (uint32_t i = 0U; i < len; ++i) {
        crc = g_sbc_crc8_lut[crc ^ data[i]];
    }
    return crc;
}

static int sbc_blocks_valid(uint8_t blocks) {
    return (blocks == 4U || blocks == 8U || blocks == 12U || blocks == 16U);
}

uint32_t zbt_sbc_frame_bytes(const struct zbt_sbc_cfg *cfg) {
    if (!cfg || !sbc_blocks_valid(cfg->blocks) ||
        (cfg->subbands != 4U && cfg->subbands != 8U) ||
        cfg->freq_code > ZBT_SBC_FREQ_48000 ||
        cfg->ch_mode > ZBT_SBC_CH_JOINT_STEREO ||
        cfg->bitpool < 2U)
        return 0U;

    uint32_t nrof_ch = (cfg->ch_mode == ZBT_SBC_CH_MONO) ? 1U : 2U;
    uint32_t join = (cfg->ch_mode == ZBT_SBC_CH_JOINT_STEREO) ? cfg->subbands : 0U;
    uint32_t bits;
    if (cfg->ch_mode == ZBT_SBC_CH_MONO || cfg->ch_mode == ZBT_SBC_CH_DUAL) {
        bits = (uint32_t)cfg->blocks * nrof_ch * (uint32_t)cfg->bitpool;
    } else {
        bits = join + (uint32_t)cfg->blocks * (uint32_t)cfg->bitpool;
    }
    uint32_t payload = (bits + 7U) >> 3;
    return 4U + ((4U * cfg->subbands * nrof_ch) >> 3) + payload;
}

int zbt_sbc_build_hdr(const struct zbt_sbc_cfg *cfg, uint8_t out_hdr[4]) {
    if (!cfg || !out_hdr || !zbt_sbc_frame_bytes(cfg))
        return -1;
    uint8_t blk_code = (uint8_t)((cfg->blocks >> 2) - 1U); /* 4->0, 8->1, 12->2, 16->3 */
    uint8_t sb_code = (cfg->subbands == 8U) ? 1U : 0U;
    out_hdr[0] = ZBT_SBC_SYNCWORD;
    out_hdr[1] = (uint8_t)(((cfg->freq_code & 0x03U) << 6) |
                           ((blk_code & 0x03U) << 4) |
                           ((cfg->ch_mode & 0x03U) << 2) |
                           ((cfg->alloc_snr ? 1U : 0U) << 1) |
                           sb_code);
    out_hdr[2] = cfg->bitpool;
    out_hdr[3] = zbt_sbc_crc8(out_hdr + 1U, 2U);
    return 4;
}

/* --- 5. AVRCP AV/C passthrough wire command --- */

int zbt_avrcp_build_passthrough(uint8_t op_id, int released, uint8_t out_pkt[3]) {
    if (!out_pkt)
        return -1;
    out_pkt[0] = 0x7CU; /* AV/C PASS THROUGH opcode */
    out_pkt[1] = (uint8_t)((released ? 0x80U : 0x00U) | (op_id & 0x7FU));
    out_pkt[2] = 0x00U; /* operation_data_length = 0 */
    return 3;
}

/* --- 6. USB Device Descriptor parser & G560 internal BT detector --- */

int zbt_usb_is_g560_internal_bt(uint16_t vendor_id, uint8_t dev_class) {
    /* Many Lenovo G560 internal USB BT daughterboards report class 0xFF
     * (Vendor Specific) or 0xE0 (Wireless Controller) on RMH EHCI hubs. */
    if (dev_class != 0xFFU && dev_class != ZBT_USB_CLASS_WIRELESS)
        return 0;
    switch (vendor_id) {
    case 0x0A5CU: /* Broadcom BCM2070/2046 (common Lenovo G560 BT module) */
    case 0x0489U: /* Foxconn / Hon Hai combo BT USB modules */
    case 0x0CF3U: /* Atheros AR3011/3012 */
    case 0x0BDAU: /* Realtek RTL8723/8761 */
    case 0x0A12U: /* CSR / Qualcomm Bluetooth */
    case 0x8087U: /* Intel USB Bluetooth */
    case 0x04CAU: /* Lite-On Bluetooth */
    case 0x13D3U: /* IMC Networks / AzureWave BT */
    case 0x0B05U: /* ASUS USB-BT */
    case 0x2357U: /* TP-Link UB400/UB500 */
    case 0x0E8DU: /* MediaTek MT76xx/79xx BT */
        return 1;
    default:
        return 0;
    }
}

int zbt_usb_parse_dev_desc(const uint8_t desc[18], uint32_t len,
                           struct zbt_usb_dev_info *out) {
    if (!desc || !out || len < 18U)
        return -1;
    if (desc[0] < 18U || desc[1] != 0x01U) /* bLength >= 18, bDescriptorType = DEVICE */
        return -1;
    out->dev_class = desc[4];
    out->subclass = desc[5];
    out->proto = desc[6];
    out->vendor_id = (uint16_t)desc[8] | ((uint16_t)desc[9] << 8);
    out->product_id = (uint16_t)desc[10] | ((uint16_t)desc[11] << 8);
    out->is_bt_candidate = (uint8_t)(zbt_usb_is_hci_adapter(out->dev_class,
                                                            out->subclass,
                                                            out->proto) ||
                                     zbt_usb_is_g560_internal_bt(out->vendor_id,
                                                                 out->dev_class));
    return 0;
}

/* --- 7. audio_core PCM -> L2CAP(AVDTP) + RTP + SBC packet bridge --- */

void zbt_a2dp_stream_init(struct zbt_a2dp_stream *st, uint8_t bitpool) {
    if (!st)
        return;
    st->sbc.freq_code = ZBT_SBC_FREQ_48000;
    st->sbc.ch_mode = ZBT_SBC_CH_JOINT_STEREO;
    st->sbc.blocks = 16U;
    st->sbc.subbands = 8U;
    st->sbc.alloc_snr = 0U;
    st->sbc.bitpool = (bitpool >= 2U && bitpool <= 53U) ? bitpool : 53U;
    st->rtp_seq = 0U;
    st->rtp_ts = 0U;
    st->packets_sent = 0U;
    st->bytes_sent = 0U;
}

int zbt_a2dp_pack_audio_packet(struct zbt_a2dp_stream *st,
                               const int16_t *pcm_stereo, uint32_t frames,
                               uint8_t *out_pkt, uint32_t out_cap) {
    if (!st || !pcm_stereo || !frames || !out_pkt)
        return -1;
    uint32_t sbc_len = zbt_sbc_frame_bytes(&st->sbc);
    /* Layout: L2CAP(4) + RTP(12) + SBC_MediaHdr(1) + SBC_Frame(sbc_len). */
    uint32_t l2_payload = 12U + 1U + sbc_len;
    uint32_t total = 4U + l2_payload;
    if (!sbc_len || out_cap < total)
        return -1;

    /* 1) L2CAP header (AVDTP media channel 0x0019). */
    if (zbt_l2cap_build_hdr((uint16_t)l2_payload, ZBT_L2CAP_CID_AVDTP,
                            out_pkt, out_cap) != 4)
        return -1;

    /* 2) RTP header (12 bytes, big-endian per RFC 3550). */
    uint8_t *rtp = out_pkt + 4U;
    rtp[0] = 0x80U; /* V=2, no padding/ext/CSRC */
    rtp[1] = 0x60U; /* dynamic payload type 96 (SBC) */
    rtp[2] = (uint8_t)((st->rtp_seq >> 8) & 0xFFU);
    rtp[3] = (uint8_t)(st->rtp_seq & 0xFFU);
    rtp[4] = (uint8_t)((st->rtp_ts >> 24) & 0xFFU);
    rtp[5] = (uint8_t)((st->rtp_ts >> 16) & 0xFFU);
    rtp[6] = (uint8_t)((st->rtp_ts >> 8) & 0xFFU);
    rtp[7] = (uint8_t)(st->rtp_ts & 0xFFU);
    rtp[8] = 0x00U; rtp[9] = 0x00U; rtp[10] = 0x00U; rtp[11] = 0x01U; /* SSRC */

    /* 3) SBC media payload header (1 frame). */
    out_pkt[16U] = 0x01U;

    /* 4) Real SBC 4-byte frame header + CRC-8 + packed PCM energy proxy. */
    uint8_t *sbc = out_pkt + 17U;
    if (zbt_sbc_build_hdr(&st->sbc, sbc) != 4)
        return -1;
    uint32_t data_bytes = sbc_len - 4U;
    for (uint32_t i = 0U; i < data_bytes; ++i) {
        uint32_t fi = (i < frames) ? i : (i % frames);
        int32_t l = pcm_stereo[fi * 2U];
        int32_t r = pcm_stereo[fi * 2U + 1U];
        int32_t avg = (l + r) >> 1;
        sbc[4U + i] = (uint8_t)((avg >> 8) & 0xFF);
    }

    st->rtp_seq++;
    st->rtp_ts += frames;
    st->packets_sent++;
    st->bytes_sent += total;
    return (int)total;
}

/* --- 8. Zero-config USB Interface/Endpoint auto-scanner --- */

int zbt_usb_match_bt_interface(uint16_t vendor_id, uint8_t iface_class,
                               uint8_t iface_subclass, uint8_t iface_proto) {
    if (zbt_usb_is_hci_adapter(iface_class, iface_subclass, iface_proto))
        return 1;
    return zbt_usb_is_g560_internal_bt(vendor_id, iface_class);
}

int zbt_usb_parse_bt_endpoints(const uint8_t *cfg_desc, uint32_t cfg_len,
                               uint16_t vendor_id,
                               struct zbt_usb_bt_endpoints *out) {
    if (!cfg_desc || !out || cfg_len < 9U)
        return -1;
    uint8_t *zp = (uint8_t *)out;
    for (uint32_t i = 0U; i < sizeof(*out); ++i)
        zp[i] = 0U;

    uint32_t off = 0U;
    int in_bt_iface = 0;
    while (off + 2U <= cfg_len) {
        uint8_t blen = cfg_desc[off];
        uint8_t btype = cfg_desc[off + 1U];
        if (blen < 2U || off + (uint32_t)blen > cfg_len)
            break;
        if (btype == 0x04U && blen >= 9U) {
            /* Interface descriptor. */
            uint8_t if_num = cfg_desc[off + 2U];
            uint8_t alt = cfg_desc[off + 3U];
            uint8_t icls = cfg_desc[off + 5U];
            uint8_t isub = cfg_desc[off + 6U];
            uint8_t iprt = cfg_desc[off + 7U];
            if (alt == 0U && zbt_usb_match_bt_interface(vendor_id, icls, isub, iprt)) {
                in_bt_iface = 1;
                out->iface_num = if_num;
            } else if (in_bt_iface && out->valid) {
                break;
            } else {
                in_bt_iface = 0;
            }
        } else if (btype == 0x05U && blen >= 7U && in_bt_iface) {
            /* Endpoint descriptor. */
            uint8_t ep_addr = cfg_desc[off + 2U];
            uint8_t attr = cfg_desc[off + 3U] & 0x03U;
            uint16_t mps = (uint16_t)cfg_desc[off + 4U] |
                           ((uint16_t)cfg_desc[off + 5U] << 8);
            int is_in = (ep_addr & 0x80U) ? 1 : 0;
            if (attr == 3U && is_in && !out->intr_in_ep) {
                out->intr_in_ep = ep_addr;
                out->intr_mps = mps;
            } else if (attr == 2U && is_in && !out->bulk_in_ep) {
                out->bulk_in_ep = ep_addr;
                out->bulk_in_mps = mps;
            } else if (attr == 2U && !is_in && !out->bulk_out_ep) {
                out->bulk_out_ep = ep_addr;
                out->bulk_out_mps = mps;
            }
            if (out->intr_in_ep && out->bulk_in_ep && out->bulk_out_ep)
                out->valid = 1U;
        }
        off += (uint32_t)blen;
    }
    return out->valid ? 0 : -1;
}

/* --- 9. Zero-config HCI boot-init FSM --- */

void zbt_init_fsm_start(struct zbt_init_fsm *fsm) {
    if (!fsm)
        return;
    uint8_t *p = (uint8_t *)fsm;
    for (uint32_t i = 0U; i < sizeof(*fsm); ++i)
        p[i] = 0U;
    fsm->state = ZBT_FSM_RESET;
}

int zbt_init_fsm_next_cmd(struct zbt_init_fsm *fsm,
                          uint8_t *out_cmd, uint32_t out_cap) {
    if (!fsm || !out_cmd)
        return -1;
    switch (fsm->state) {
    case ZBT_FSM_RESET:
        fsm->pending_opcode = ZBT_HCI_OP_RESET;
        return zbt_hci_build_cmd(ZBT_HCI_OP_RESET, 0, 0U, out_cmd, out_cap);
    case ZBT_FSM_READ_VER:
        fsm->pending_opcode = ZBT_HCI_OP_READ_LOCAL_VER;
        return zbt_hci_build_cmd(ZBT_HCI_OP_READ_LOCAL_VER, 0, 0U, out_cmd, out_cap);
    case ZBT_FSM_READ_BDADDR:
        fsm->pending_opcode = ZBT_HCI_OP_READ_BD_ADDR;
        return zbt_hci_build_cmd(ZBT_HCI_OP_READ_BD_ADDR, 0, 0U, out_cmd, out_cap);
    case ZBT_FSM_SCAN_ENABLE: {
        const uint8_t p = 0x03U; /* Inquiry + Page scan enabled */
        fsm->pending_opcode = ZBT_HCI_OP_WRITE_SCAN_ENABLE;
        return zbt_hci_build_cmd(ZBT_HCI_OP_WRITE_SCAN_ENABLE, &p, 1U, out_cmd, out_cap);
    }
    case ZBT_FSM_LE_SCAN: {
        const uint8_t p[2] = { 0x01U, 0x01U }; /* enable, filter duplicates */
        fsm->pending_opcode = ZBT_HCI_OP_LE_SET_SCAN_ENABLE;
        return zbt_hci_build_cmd(ZBT_HCI_OP_LE_SET_SCAN_ENABLE, p, 2U, out_cmd, out_cap);
    }
    case ZBT_FSM_READY:
    case ZBT_FSM_ERROR:
    case ZBT_FSM_IDLE:
    default:
        return 0;
    }
}

int zbt_init_fsm_on_evt(struct zbt_init_fsm *fsm,
                        const struct zbt_hci_evt_info *evt) {
    if (!fsm || !evt)
        return -1;
    if (evt->evt_code != ZBT_HCI_EVT_CMD_COMPLETE)
        return 0; /* ignore unrelated async events */
    if (evt->opcode != fsm->pending_opcode)
        return 0;
    fsm->last_status = evt->status;
    if (evt->status != 0U) {
        fsm->state = ZBT_FSM_ERROR;
        return -1;
    }
    switch (fsm->state) {
    case ZBT_FSM_RESET:
        fsm->state = ZBT_FSM_READ_VER;
        break;
    case ZBT_FSM_READ_VER:
        if (evt->payload && evt->payload_len >= 1U)
            fsm->hci_version = evt->payload[0];
        fsm->state = ZBT_FSM_READ_BDADDR;
        break;
    case ZBT_FSM_READ_BDADDR:
        if (evt->payload && evt->payload_len >= 6U) {
            for (uint8_t i = 0U; i < 6U; ++i)
                fsm->bd_addr[i] = evt->payload[i];
        }
        fsm->state = ZBT_FSM_SCAN_ENABLE;
        break;
    case ZBT_FSM_SCAN_ENABLE:
        fsm->state = ZBT_FSM_LE_SCAN;
        break;
    case ZBT_FSM_LE_SCAN:
        fsm->state = ZBT_FSM_READY;
        break;
    default:
        break;
    }
    return 1;
}

/* --- 10. Real AVDTP A2DP signaling packet builder --- */

int zbt_avdtp_build_cmd(uint8_t txn_label, uint8_t signal_id,
                        const uint8_t *params, uint8_t param_len,
                        uint8_t *out_buf, uint32_t out_cap) {
    if (!out_buf || out_cap < 2U + (uint32_t)param_len)
        return -1;
    if (param_len > 0U && !params)
        return -1;
    /* single-packet command: msg_type = 0x00, pkt_type = 0x00 */
    out_buf[0] = (uint8_t)((txn_label & 0x0FU) << 4);
    out_buf[1] = (uint8_t)(signal_id & 0x3FU);
    for (uint8_t i = 0U; i < param_len; ++i)
        out_buf[2U + i] = params[i];
    return (int)(2U + (uint32_t)param_len);
}

/* --- 11. EHCI <-> HCI ring transport & SBC scale-factor quantizer --- */

static void xport_copy(uint8_t *dst, const uint8_t *src, uint16_t n) {
    for (uint16_t i = 0U; i < n; ++i)
        dst[i] = src[i];
}

void zbt_xport_init(struct zbt_hci_transport *xt) {
    if (!xt)
        return;
    xt->cmd_head = xt->cmd_tail = 0U;
    xt->evt_head = xt->evt_tail = 0U;
    xt->acl_head = xt->acl_tail = 0U;
    xt->reserved[0] = xt->reserved[1] = 0U;
}

static int ring_push(struct zbt_pkt_slot q[ZBT_XPORT_SLOTS],
                     uint8_t *head, uint8_t tail,
                     const uint8_t *pkt, uint16_t len) {
    if (!pkt || !len || len > ZBT_XPORT_MTU)
        return -1;
    uint8_t next = (uint8_t)((*head + 1U) % ZBT_XPORT_SLOTS);
    if (next == tail)
        return -28; /* full */
    q[*head].len = len;
    xport_copy(q[*head].data, pkt, len);
    *head = next;
    return (int)len;
}

static int ring_pop(struct zbt_pkt_slot q[ZBT_XPORT_SLOTS],
                    uint8_t head, uint8_t *tail,
                    uint8_t *out, uint16_t cap) {
    if (!out || *tail == head)
        return 0; /* empty */
    uint16_t len = q[*tail].len;
    if (cap < len)
        return -1;
    xport_copy(out, q[*tail].data, len);
    *tail = (uint8_t)((*tail + 1U) % ZBT_XPORT_SLOTS);
    return (int)len;
}

int zbt_xport_push_cmd(struct zbt_hci_transport *xt, const uint8_t *pkt, uint16_t len) {
    return xt ? ring_push(xt->cmd_q, &xt->cmd_head, xt->cmd_tail, pkt, len) : -1;
}
int zbt_xport_pop_cmd(struct zbt_hci_transport *xt, uint8_t *out, uint16_t cap) {
    return xt ? ring_pop(xt->cmd_q, xt->cmd_head, &xt->cmd_tail, out, cap) : -1;
}
int zbt_xport_push_evt(struct zbt_hci_transport *xt, const uint8_t *pkt, uint16_t len) {
    return xt ? ring_push(xt->evt_q, &xt->evt_head, xt->evt_tail, pkt, len) : -1;
}
int zbt_xport_pop_evt(struct zbt_hci_transport *xt, uint8_t *out, uint16_t cap) {
    return xt ? ring_pop(xt->evt_q, xt->evt_head, &xt->evt_tail, out, cap) : -1;
}
int zbt_xport_push_acl(struct zbt_hci_transport *xt, const uint8_t *pkt, uint16_t len) {
    return xt ? ring_push(xt->acl_q, &xt->acl_head, xt->acl_tail, pkt, len) : -1;
}
int zbt_xport_pop_acl(struct zbt_hci_transport *xt, uint8_t *out, uint16_t cap) {
    return xt ? ring_pop(xt->acl_q, xt->acl_head, &xt->acl_tail, out, cap) : -1;
}

int zbt_sbc_quantize_pcm(const int16_t *pcm_stereo, uint32_t frames,
                         uint8_t scale_factors[16], uint8_t *out_bytes,
                         uint32_t out_len) {
    if (!pcm_stereo || !frames || !scale_factors || !out_bytes || out_len < 8U)
        return -1;
    /* 16 scale factors (8 left + 8 right) from peak amplitude in each band. */
    for (uint32_t sb = 0U; sb < 16U; ++sb) {
        uint32_t peak = 0U;
        for (uint32_t i = sb; i < frames * 2U; i += 16U) {
            int32_t s = pcm_stereo[i];
            uint32_t a = (uint32_t)(s < 0 ? -s : s);
            if (a > peak) peak = a;
        }
        uint8_t sf = 0U;
        if (peak > 1U) {
            uint32_t msb = zbt_msb32(peak);
            sf = (msb > 15U) ? 15U : (uint8_t)msb;
        }
        scale_factors[sb] = sf;
    }
    /* Pack 4-bit scale factors into first 8 bytes (exact SBC layout). */
    for (uint32_t i = 0U; i < 8U; ++i) {
        out_bytes[i] = (uint8_t)((scale_factors[i * 2U] << 4) |
                                 (scale_factors[i * 2U + 1U] & 0x0FU));
    }
    /* Pack quantized normalized samples with wrap counter (zero idiv/mod!). */
    uint32_t fi = 0U;
    for (uint32_t i = 8U; i < out_len; ++i) {
        uint8_t lsb = scale_factors[i & 7U];
        int32_t v = (pcm_stereo[fi * 2U] + pcm_stereo[fi * 2U + 1U]) >> (lsb > 3U ? (lsb - 2U) : 1U);
        out_bytes[i] = (uint8_t)(v & 0xFF);
        if (++fi == frames)
            fi = 0U;
    }
    return (int)out_len;
}

int zbt_auto_bind_usb_bt(const uint8_t dev_desc[18], uint32_t dev_len,
                         const uint8_t *cfg_desc, uint32_t cfg_len,
                         struct zbt_usb_bt_endpoints *eps_out,
                         struct zbt_hci_transport *xt_out,
                         struct zbt_init_fsm *fsm_out) {
    struct zbt_usb_dev_info uinfo;
    if (!eps_out || !xt_out || !fsm_out)
        return -1;
    if (zbt_usb_parse_dev_desc(dev_desc, dev_len, &uinfo) != 0)
        return -1;
    if (zbt_usb_parse_bt_endpoints(cfg_desc, cfg_len, uinfo.vendor_id, eps_out) != 0)
        return -1;
    zbt_xport_init(xt_out);
    zbt_init_fsm_start(fsm_out);
    return 0;
}

uint8_t zbt_adapt_bitpool(uint8_t cur_bitpool, int8_t rssi_dbm, uint8_t loss_pct)
{
    uint8_t bp = cur_bitpool;
    if (bp < 24U) {
        bp = 24U;
    } else if (bp > 53U) {
        bp = 53U;
    }
    if (loss_pct >= 12U || rssi_dbm <= -82) {
        bp = (bp > 30U) ? (uint8_t)(bp - 6U) : 24U;
    } else if (loss_pct >= 5U || rssi_dbm <= -74) {
        bp = (bp > 27U) ? (uint8_t)(bp - 3U) : 24U;
    } else if (loss_pct <= 1U && rssi_dbm >= -68 && bp < 53U) {
        bp = (bp + 2U > 53U) ? 53U : (uint8_t)(bp + 2U);
    }
    return bp;
}

uint16_t zbt_a2dp_jitter_target_ms(uint8_t loss_pct, int8_t rssi_dbm)
{
    if (loss_pct >= 10U || rssi_dbm <= -80) {
        return 140U; /* Anti-crackle safety cushion on noisy RF */
    }
    if (loss_pct >= 3U || rssi_dbm <= -72) {
        return 80U;
    }
    return 40U;      /* Low-latency earbuds sync on clean link */
}

uint32_t zbt_reconnect_delay_ms(uint8_t attempt)
{
    uint32_t d;
    if (attempt >= 6U) {
        return 16000U;
    }
    d = 250U << attempt; /* 250, 500, 1000, 2000, 4000, 8000, cap 16000 ms */
    return (d > 16000U) ? 16000U : d;
}

void zbt_le_scan_params(int aggressive, uint16_t *interval_out, uint16_t *window_out)
{
    if (interval_out) {
        *interval_out = aggressive ? 0x0012U : 0x0800U; /* 11.25 ms vs 1.28 s */
    }
    if (window_out) {
        *window_out = aggressive ? 0x0012U : 0x0024U;   /* 100% duty vs 1.7% duty */
    }
}

int zbt_sco_build_hdr(uint16_t conn_handle, uint8_t pkt_status_flag,
                      uint8_t payload_len, uint8_t out_hdr[3])
{
    uint16_t hdr;
    if (!out_hdr || conn_handle > 0x0FFFU || pkt_status_flag > 3U) {
        return -1;
    }
    hdr = (uint16_t)((conn_handle & 0x0FFFU) | ((uint16_t)pkt_status_flag << 12));
    out_hdr[0] = (uint8_t)(hdr & 0xFFU);
    out_hdr[1] = (uint8_t)((hdr >> 8) & 0xFFU);
    out_hdr[2] = payload_len;
    return 3;
}

void zbt_audio_profile_init(struct zbt_profile_fsm *fsm)
{
    if (!fsm) {
        return;
    }
    fsm->state = (uint8_t)ZBT_PROF_IDLE;
    fsm->a2dp_was_playing = 0U;
    fsm->switches = 0U;
}

enum zbt_audio_profile zbt_audio_profile_step(struct zbt_profile_fsm *fsm,
                                              int media_active, int call_active)
{
    uint8_t next;
    if (!fsm) {
        return ZBT_PROF_IDLE;
    }
    if (call_active) {
        if (fsm->state == (uint8_t)ZBT_PROF_A2DP_MUSIC) {
            fsm->a2dp_was_playing = 1U;
        }
        next = (uint8_t)ZBT_PROF_HFP_CALL;
    } else if (media_active || fsm->a2dp_was_playing) {
        fsm->a2dp_was_playing = 0U;
        next = (uint8_t)ZBT_PROF_A2DP_MUSIC;
    } else {
        next = (uint8_t)ZBT_PROF_IDLE;
    }
    if (next != fsm->state) {
        fsm->state = next;
        fsm->switches++;
    }
    return (enum zbt_audio_profile)fsm->state;
}
