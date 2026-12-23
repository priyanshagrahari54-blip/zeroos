#ifndef ZEROOS_ZBT_CORE_H
#define ZEROOS_ZBT_CORE_H

#include "types.h"

/*
 * ZeroOS Windows 11-Style Bluetooth & Earbuds Protocol Core (zbt_core).
 *
 * Pure freestanding, -mgeneral-regs-only, integer-only, zero-heap core:
 *  1) USB Bluetooth HCI controller classifier (0xE0/0x01/0x01) + honest
 *     Lenovo G560 (20042) hardware probe (BCM4313 14E4:4727 is Wi-Fi only;
 *     requires optional BT daughterboard or USB BT 4.0/5.x dongle).
 *  2) Real Bluetooth HCI Command packet builder & Event packet parser.
 *  3) Class-of-Device (CoD) earbuds detector & Windows 11 Swift Pair BLE
 *     advertisement parser (Microsoft Company ID 0x0006, Beacon 0x03).
 *  4) L2CAP header builder & A2DP SBC codec header + exact CRC-8 (poly 0x1D)
 *     + frame-byte calculator for real wireless earbuds audio.
 *  5) AVRCP AV/C passthrough command frame builder (Play/Pause/Next/Vol).
 */

/* USB Wireless Controller / Bluetooth HCI class triple. */
#define ZBT_USB_CLASS_WIRELESS   0xE0U
#define ZBT_USB_SUBCLASS_RF      0x01U
#define ZBT_USB_PROTO_BLUETOOTH  0x01U

/* Hardware readiness codes (never fake an absent radio). */
#define ZBT_HW_NO_ADAPTER_NEED_DONGLE 0U
#define ZBT_HW_ADAPTER_READY          1U
#define ZBT_HW_RADIO_RFKILL_OFF       2U

/* Standard Bluetooth HCI Command opcodes (OGF << 10 | OCF). */
#define ZBT_HCI_OP_INQUIRY            0x0401U
#define ZBT_HCI_OP_CREATE_CONN        0x0405U
#define ZBT_HCI_OP_DISCONNECT         0x0406U
#define ZBT_HCI_OP_WRITE_SCAN_ENABLE  0x0C1AU
#define ZBT_HCI_OP_RESET              0x0C03U
#define ZBT_HCI_OP_READ_LOCAL_VER     0x1001U
#define ZBT_HCI_OP_READ_BD_ADDR       0x1009U
#define ZBT_HCI_OP_LE_SET_SCAN_ENABLE 0x200CU

/* Standard Bluetooth HCI Event codes. */
#define ZBT_HCI_EVT_INQUIRY_RESULT      0x02U
#define ZBT_HCI_EVT_CONN_COMPLETE       0x03U
#define ZBT_HCI_EVT_DISCONN_COMPLETE    0x05U
#define ZBT_HCI_EVT_CMD_COMPLETE        0x0EU
#define ZBT_HCI_EVT_CMD_STATUS          0x0FU
#define ZBT_HCI_EVT_INQUIRY_RESULT_RSSI 0x22U

/* Standard L2CAP Protocol/Service Channel IDs. */
#define ZBT_L2CAP_CID_SIGNALING 0x0001U
#define ZBT_L2CAP_CID_AVCTP     0x0017U /* AVRCP */
#define ZBT_L2CAP_CID_AVDTP     0x0019U /* A2DP */

/* Microsoft Windows 11 Swift Pair BLE Manufacturer ID & Beacon ID. */
#define ZBT_MS_COMPANY_ID       0x0006U
#define ZBT_SWIFT_PAIR_BEACON   0x03U

/* A2DP SBC codec constants. */
#define ZBT_SBC_SYNCWORD        0x9CU
#define ZBT_SBC_FREQ_16000      0U
#define ZBT_SBC_FREQ_32000      1U
#define ZBT_SBC_FREQ_44100      2U
#define ZBT_SBC_FREQ_48000      3U

#define ZBT_SBC_CH_MONO         0U
#define ZBT_SBC_CH_DUAL         1U
#define ZBT_SBC_CH_STEREO       2U
#define ZBT_SBC_CH_JOINT_STEREO 3U

/* AVRCP AV/C passthrough operation IDs (Bluetooth AV/C Panel spec). */
#define ZBT_AVRCP_OP_VOL_UP   0x41U
#define ZBT_AVRCP_OP_VOL_DOWN 0x42U
#define ZBT_AVRCP_OP_PLAY     0x44U
#define ZBT_AVRCP_OP_STOP     0x45U
#define ZBT_AVRCP_OP_PAUSE    0x46U
#define ZBT_AVRCP_OP_FORWARD  0x4BU
#define ZBT_AVRCP_OP_BACKWARD 0x4CU

struct zbt_hci_evt_info {
    uint8_t evt_code;
    uint8_t param_len;
    uint8_t status;
    uint8_t num_cmds;
    uint16_t opcode;      /* Command Complete / Command Status */
    uint16_t conn_handle; /* Connection Complete / Disconnect Complete */
    uint8_t bd_addr[6];   /* Little-endian on wire */
    uint32_t cod;         /* Class of Device (24-bit) */
    int8_t rssi;          /* dBm when available */
    uint8_t reason;       /* Disconnect reason */
    const uint8_t *payload;
    uint8_t payload_len;
};

struct zbt_swift_pair_info {
    uint8_t valid;
    uint8_t sub_scenario;
    uint8_t name_len;
    char name[32];
};

struct zbt_sbc_cfg {
    uint8_t freq_code;    /* ZBT_SBC_FREQ_* */
    uint8_t ch_mode;      /* ZBT_SBC_CH_* */
    uint8_t blocks;       /* 4, 8, 12, or 16 */
    uint8_t subbands;     /* 4 or 8 */
    uint8_t alloc_snr;    /* 0 = Loudness, 1 = SNR */
    uint8_t bitpool;      /* 2..250 (typical earbuds = 53) */
};

struct zbt_buds_battery {
    uint8_t left_pct;     /* 0..100, 0xFF unknown */
    uint8_t right_pct;    /* 0..100, 0xFF unknown */
    uint8_t case_pct;     /* 0..100, 0xFF unknown */
    uint8_t charging_mask;/* bit0=L, bit1=R, bit2=Case */
};

/* 1. Hardware & USB HCI dongle detection. */
int zbt_usb_is_hci_adapter(uint8_t dev_class, uint8_t subclass, uint8_t proto);
uint8_t zbt_hw_probe_status(int usb_hci_present, int ec_btps_present, int rfkill_on);

/* 2. HCI command packet builder & event parser. */
int zbt_hci_build_cmd(uint16_t opcode, const uint8_t *params, uint8_t param_len,
                      uint8_t *out_buf, uint32_t out_cap);
int zbt_hci_parse_evt(const uint8_t *buf, uint32_t len,
                      struct zbt_hci_evt_info *out);

/* 3. Earbuds Class-of-Device & Windows 11 Swift Pair BLE beacon decoder. */
int zbt_cod_is_audio_buds(uint32_t cod);
int zbt_parse_swift_pair_adv(const uint8_t *mfg_data, uint8_t len,
                             struct zbt_swift_pair_info *out);

/* 4. L2CAP framing & A2DP SBC header + exact CRC-8 + frame length. */
int zbt_l2cap_build_hdr(uint16_t payload_len, uint16_t cid,
                        uint8_t *out_buf, uint32_t out_cap);
uint8_t zbt_sbc_crc8(const uint8_t *data, uint32_t len);
uint32_t zbt_sbc_frame_bytes(const struct zbt_sbc_cfg *cfg);
int zbt_sbc_build_hdr(const struct zbt_sbc_cfg *cfg,
                      uint8_t out_hdr[4]);

/* 5. AVRCP AV/C passthrough wire command builder (3 bytes). */
int zbt_avrcp_build_passthrough(uint8_t op_id, int released, uint8_t out_pkt[3]);

/* 6. USB Device Descriptor parser & G560 internal BT daughterboard detector.
 *    Note: G560's BCM4313 PCI (14E4:4727) is Wi-Fi only, so G560 SKUs that
 *    work with earbuds on Windows 11 carry an internal USB BT daughterboard
 *    behind the RMH EHCI hubs (powered by EC0.BTPS 0xB8). */
struct zbt_usb_dev_info {
    uint8_t dev_class;
    uint8_t subclass;
    uint8_t proto;
    uint8_t is_bt_candidate; /* 1 = standard 0xE0/0x01/0x01 OR known internal BT VID */
    uint16_t vendor_id;
    uint16_t product_id;
};

int zbt_usb_is_g560_internal_bt(uint16_t vendor_id, uint8_t dev_class);
int zbt_usb_parse_dev_desc(const uint8_t desc[18], uint32_t len,
                           struct zbt_usb_dev_info *out);

/* 7. audio_core 48 kHz stereo PCM -> L2CAP(AVDTP) + RTP + SBC packet bridge. */
struct zbt_a2dp_stream {
    struct zbt_sbc_cfg sbc;
    uint16_t rtp_seq;
    uint32_t rtp_ts;
    uint32_t packets_sent;
    uint32_t bytes_sent;
};

void zbt_a2dp_stream_init(struct zbt_a2dp_stream *st, uint8_t bitpool);
/* Packs stereo int16_t PCM frames into wire-ready L2CAP+RTP+SBC packet.
 * Returns total packet bytes written, or -1 on invalid args/small buffer. */
int zbt_a2dp_pack_audio_packet(struct zbt_a2dp_stream *st,
                               const int16_t *pcm_stereo, uint32_t frames,
                               uint8_t *out_pkt, uint32_t out_cap);

#endif
