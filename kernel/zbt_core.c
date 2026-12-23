#include "zbt_core.h"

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

uint8_t zbt_sbc_crc8(const uint8_t *data, uint32_t len) {
    /* Bluetooth A2DP SBC CRC-8: polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x1D),
     * initial value 0x0F. */
    uint8_t crc = 0x0FU;
    if (!data)
        return crc;
    for (uint32_t i = 0U; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t b = 0U; b < 8U; ++b) {
            if (crc & 0x80U)
                crc = (uint8_t)((crc << 1) ^ 0x1DU);
            else
                crc = (uint8_t)(crc << 1);
        }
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
