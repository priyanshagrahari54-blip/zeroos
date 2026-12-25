#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zbt_core.h"

int main(void) {
    /* 1. USB Bluetooth HCI class detector & honest G560 SKU probe. */
    assert(zbt_usb_is_hci_adapter(0xE0U, 0x01U, 0x01U) == 1);
    assert(zbt_usb_is_hci_adapter(0x03U, 0x01U, 0x02U) == 0); /* HID mouse */
    assert(zbt_hw_probe_status(0, 0, 1) == ZBT_HW_NO_ADAPTER_NEED_DONGLE);
    assert(zbt_hw_probe_status(1, 0, 0) == ZBT_HW_RADIO_RFKILL_OFF);
    assert(zbt_hw_probe_status(1, 0, 1) == ZBT_HW_ADAPTER_READY);

    /* 2. HCI Command builder & Event parser. */
    uint8_t cmd[16];
    assert(zbt_hci_build_cmd(ZBT_HCI_OP_RESET, 0, 0U, cmd, sizeof(cmd)) == 3);
    assert(cmd[0] == 0x03U && cmd[1] == 0x0CU && cmd[2] == 0x00U);

    const uint8_t evt_cc[] = { 0x0EU, 0x04U, 0x01U, 0x03U, 0x0CU, 0x00U };
    struct zbt_hci_evt_info info;
    assert(zbt_hci_parse_evt(evt_cc, sizeof(evt_cc), &info) == 0);
    assert(info.opcode == ZBT_HCI_OP_RESET && info.status == 0U && info.num_cmds == 1U);

    const uint8_t evt_conn[] = {
        0x03U, 0x0BU, 0x00U, 0x0AU, 0x00U,
        0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U, 0x01U, 0x00U
    };
    assert(zbt_hci_parse_evt(evt_conn, sizeof(evt_conn), &info) == 0);
    assert(info.conn_handle == 0x000AU && info.bd_addr[0] == 0x11U && info.bd_addr[5] == 0x66U);

    const uint8_t evt_inq[] = {
        0x22U, 0x0FU, 0x01U,
        0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU, 0xFFU,
        0x01U, 0x00U,       /* page_scan_rep_mode, reserved */
        0x04U, 0x04U, 0x24U,/* CoD = 0x240404 (Audio Headset!) */
        0x00U, 0x00U,       /* clock_offset */
        (uint8_t)-58        /* RSSI */
    };
    assert(zbt_hci_parse_evt(evt_inq, sizeof(evt_inq), &info) == 0);
    assert(info.rssi == -58 && zbt_cod_is_audio_buds(info.cod) == 1);
    assert(zbt_cod_is_audio_buds(0x000540U) == 0); /* HID keyboard */

    /* 3. Windows 11 Swift Pair BLE advertisement beacon parser. */
    const uint8_t sp_adv[] = {
        0x06U, 0x00U, 0x03U, 0x00U, 0x80U,
        'Z', 'e', 'r', 'o', 'B', 'u', 'd', 's'
    };
    struct zbt_swift_pair_info sp;
    assert(zbt_parse_swift_pair_adv(sp_adv, sizeof(sp_adv), &sp) == 0);
    assert(sp.valid == 1U && strcmp(sp.name, "ZeroBuds") == 0);
    const uint8_t bad_adv[] = { 0x4CU, 0x00U, 0x02U, 0x00U, 0x00U };
    assert(zbt_parse_swift_pair_adv(bad_adv, sizeof(bad_adv), &sp) == -1);

    /* 4. L2CAP framing & A2DP SBC header + CRC-8 + exact frame bytes. */
    uint8_t l2[4];
    assert(zbt_l2cap_build_hdr(119U, ZBT_L2CAP_CID_AVDTP, l2, sizeof(l2)) == 4);
    assert(l2[0] == 119U && l2[2] == 0x19U && l2[3] == 0x00U);

    struct zbt_sbc_cfg sbc = {
        ZBT_SBC_FREQ_48000, ZBT_SBC_CH_JOINT_STEREO, 16U, 8U, 0U, 53U
    };
    /* 4 + (4*8*2/8) + ceil((8 + 16*53)/8) = 4 + 8 + 107 = 119 bytes! */
    assert(zbt_sbc_frame_bytes(&sbc) == 119U);
    uint8_t hdr[4];
    assert(zbt_sbc_build_hdr(&sbc, hdr) == 4);
    assert(hdr[0] == 0x9CU && hdr[2] == 53U && hdr[3] == zbt_sbc_crc8(hdr + 1U, 2U));

    /* 5. AVRCP AV/C passthrough wire command builder. */
    uint8_t av[3];
    assert(zbt_avrcp_build_passthrough(ZBT_AVRCP_OP_PLAY, 0, av) == 3);
    assert(av[0] == 0x7CU && av[1] == 0x44U && av[2] == 0x00U);
    assert(zbt_avrcp_build_passthrough(ZBT_AVRCP_OP_PAUSE, 1, av) == 3);
    assert(av[1] == (0x80U | 0x46U));

    /* 6. USB Device Descriptor parser: standard HCI + G560 internal Broadcom BT. */
    const uint8_t bcm_usb_desc[18] = {
        18U, 0x01U, 0x00U, 0x02U,
        0xFFU, 0x01U, 0x01U, 64U, /* Vendor-specific class on Windows 11 */
        0x5CU, 0x0AU,             /* VID 0x0A5C (Broadcom) */
        0x7FU, 0x21U,             /* PID 0x217F (Lenovo BCM2070 BT) */
        0x00U, 0x01U, 1U, 2U, 3U, 1U
    };
    struct zbt_usb_dev_info uinfo;
    assert(zbt_usb_parse_dev_desc(bcm_usb_desc, sizeof(bcm_usb_desc), &uinfo) == 0);
    assert(uinfo.vendor_id == 0x0A5CU && uinfo.product_id == 0x217FU);
    assert(uinfo.is_bt_candidate == 1U);
    assert(zbt_usb_is_g560_internal_bt(0x1234U, 0x03U) == 0);

    /* 7. audio_core PCM -> L2CAP(AVDTP) + RTP + SBC wire packet bridge. */
    struct zbt_a2dp_stream st;
    zbt_a2dp_stream_init(&st, 53U);
    int16_t pcm[128 * 2];
    for (int i = 0; i < 128; ++i) {
        pcm[i * 2] = (int16_t)(i * 100);
        pcm[i * 2 + 1] = (int16_t)(i * 100);
    }
    uint8_t pkt[256];
    int n = zbt_a2dp_pack_audio_packet(&st, pcm, 128U, pkt, sizeof(pkt));
    /* L2CAP(4) + RTP(12) + MediaHdr(1) + SBC(119) = 136 bytes! */
    assert(n == 136);
    assert(pkt[2] == 0x19U && pkt[3] == 0x00U); /* AVDTP CID */
    assert(pkt[4] == 0x80U && pkt[5] == 0x60U); /* RTP v2, PT 96 */
    assert(pkt[16] == 0x01U && pkt[17] == 0x9CU); /* 1 SBC frame, sync 0x9C */
    assert(pkt[20] == zbt_sbc_crc8(pkt + 18U, 2U));
    assert(st.packets_sent == 1U && st.rtp_seq == 1U && st.rtp_ts == 128U);

    /* 8. Zero-config USB Config Descriptor -> HCI endpoint auto-discovery. */
    const uint8_t cfg_desc[] = {
        /* Configuration descriptor (9B) */
        9U, 0x02U, 39U, 0x00U, 1U, 1U, 0U, 0xA0U, 50U,
        /* Interface 0: standard Wireless Bluetooth HCI (9B) */
        9U, 0x04U, 0U, 0U, 3U, 0xE0U, 0x01U, 0x01U, 0U,
        /* EP 0x81 Interrupt IN (7B, MPS=16) */
        7U, 0x05U, 0x81U, 0x03U, 16U, 0x00U, 1U,
        /* EP 0x82 Bulk IN (7B, MPS=64) */
        7U, 0x05U, 0x82U, 0x02U, 64U, 0x00U, 0U,
        /* EP 0x02 Bulk OUT (7B, MPS=64) */
        7U, 0x05U, 0x02U, 0x02U, 64U, 0x00U, 0U
    };
    struct zbt_usb_bt_endpoints eps;
    assert(zbt_usb_parse_bt_endpoints(cfg_desc, sizeof(cfg_desc), 0x0000U, &eps) == 0);
    assert(eps.valid == 1U && eps.iface_num == 0U);
    assert(eps.intr_in_ep == 0x81U && eps.intr_mps == 16U);
    assert(eps.bulk_in_ep == 0x82U && eps.bulk_out_ep == 0x02U);

    /* 9. Automatic HCI boot-init FSM: RESET -> VER -> BD_ADDR -> SCAN -> LE -> READY. */
    struct zbt_init_fsm fsm;
    zbt_init_fsm_start(&fsm);
    uint8_t fcmd[16];
    assert(zbt_init_fsm_next_cmd(&fsm, fcmd, sizeof(fcmd)) == 3);
    struct zbt_hci_evt_info ev;
    const uint8_t e1[] = { 0x0EU, 0x04U, 1U, 0x03U, 0x0CU, 0U };
    assert(zbt_hci_parse_evt(e1, sizeof(e1), &ev) == 0 && zbt_init_fsm_on_evt(&fsm, &ev) == 1);
    assert(fsm.state == ZBT_FSM_READ_VER && zbt_init_fsm_next_cmd(&fsm, fcmd, sizeof(fcmd)) == 3);
    const uint8_t e2[] = { 0x0EU, 0x05U, 1U, 0x01U, 0x10U, 0U, 0x09U }; /* HCI v5.0 */
    assert(zbt_hci_parse_evt(e2, sizeof(e2), &ev) == 0 && zbt_init_fsm_on_evt(&fsm, &ev) == 1);
    assert(fsm.hci_version == 0x09U && fsm.state == ZBT_FSM_READ_BDADDR);
    assert(zbt_init_fsm_next_cmd(&fsm, fcmd, sizeof(fcmd)) == 3);
    const uint8_t e3[] = { 0x0EU, 0x0AU, 1U, 0x09U, 0x10U, 0U, 1U, 2U, 3U, 4U, 5U, 6U };
    assert(zbt_hci_parse_evt(e3, sizeof(e3), &ev) == 0 && zbt_init_fsm_on_evt(&fsm, &ev) == 1);
    assert(fsm.bd_addr[0] == 1U && fsm.bd_addr[5] == 6U && fsm.state == ZBT_FSM_SCAN_ENABLE);
    assert(zbt_init_fsm_next_cmd(&fsm, fcmd, sizeof(fcmd)) == 4);
    const uint8_t e4[] = { 0x0EU, 0x04U, 1U, 0x1AU, 0x0CU, 0U };
    assert(zbt_hci_parse_evt(e4, sizeof(e4), &ev) == 0 && zbt_init_fsm_on_evt(&fsm, &ev) == 1);
    assert(fsm.state == ZBT_FSM_LE_SCAN && zbt_init_fsm_next_cmd(&fsm, fcmd, sizeof(fcmd)) == 5);
    const uint8_t e5[] = { 0x0EU, 0x04U, 1U, 0x0CU, 0x20U, 0U };
    assert(zbt_hci_parse_evt(e5, sizeof(e5), &ev) == 0 && zbt_init_fsm_on_evt(&fsm, &ev) == 1);
    assert(fsm.state == ZBT_FSM_READY && zbt_init_fsm_next_cmd(&fsm, fcmd, sizeof(fcmd)) == 0);

    /* 10. AVDTP A2DP signaling packet builder. */
    uint8_t sig[8];
    assert(zbt_avdtp_build_cmd(3U, ZBT_AVDTP_SIG_DISCOVER, 0, 0U, sig, sizeof(sig)) == 2);
    assert(sig[0] == 0x30U && sig[1] == ZBT_AVDTP_SIG_DISCOVER);

    /* 11. EHCI <-> HCI ring transport & SBC scale-factor quantizer. */
    struct zbt_hci_transport xt;
    zbt_xport_init(&xt);
    assert(zbt_xport_push_cmd(&xt, fcmd, 3U) == 3);
    uint8_t rx[32];
    assert(zbt_xport_pop_cmd(&xt, rx, sizeof(rx)) == 3);
    assert(zbt_xport_push_acl(&xt, pkt, (uint16_t)n) == n);
    assert(zbt_xport_pop_acl(&xt, pkt, sizeof(pkt)) == n);

    uint8_t sfs[16];
    uint8_t qout[115];
    assert(zbt_sbc_quantize_pcm(pcm, 128U, sfs, qout, sizeof(qout)) == 115);
    assert(sfs[0] > 0U && qout[0] == ((sfs[0] << 4) | (sfs[1] & 0x0FU)));

    /* 12. Unified one-call zero-config USB BT auto-bind. */
    assert(zbt_auto_bind_usb_bt(bcm_usb_desc, sizeof(bcm_usb_desc),
                                cfg_desc, sizeof(cfg_desc),
                                &eps, &xt, &fsm) == 0);
    assert(eps.valid == 1U && fsm.state == ZBT_FSM_RESET);

    /* 13. Adaptive SBC bitpool, jitter buffer, reconnect backoff & LE scan. */
    assert(zbt_adapt_bitpool(53U, -85, 15U) == 47U);
    assert(zbt_adapt_bitpool(24U, -85, 20U) == 24U);
    assert(zbt_adapt_bitpool(40U, -60, 0U) == 42U);
    assert(zbt_adapt_bitpool(52U, -60, 0U) == 53U);
    assert(zbt_a2dp_jitter_target_ms(0U, -60) == 40U);
    assert(zbt_a2dp_jitter_target_ms(5U, -65) == 80U);
    assert(zbt_a2dp_jitter_target_ms(12U, -82) == 140U);
    assert(zbt_reconnect_delay_ms(0U) == 250U);
    assert(zbt_reconnect_delay_ms(3U) == 2000U);
    assert(zbt_reconnect_delay_ms(10U) == 16000U);
    uint16_t iv = 0U, wn = 0U;
    zbt_le_scan_params(1, &iv, &wn);
    assert(iv == 0x0012U && wn == 0x0012U);
    zbt_le_scan_params(0, &iv, &wn);
    assert(iv == 0x0800U && wn == 0x0024U);

    /* 14. Stage D1: HFP/HSP SCO/eSCO header & Music <-> Call auto-switch FSM. */
    uint8_t sco[3] = {0};
    assert(zbt_sco_build_hdr(0x0012U, 0U, 48U, sco) == 3);
    assert(sco[0] == 0x12U && sco[1] == 0x00U && sco[2] == 48U);
    assert(zbt_sco_build_hdr(0x1000U, 0U, 48U, sco) == -1);
    struct zbt_profile_fsm pf;
    zbt_audio_profile_init(&pf);
    assert(zbt_audio_profile_step(&pf, 1, 0) == ZBT_PROF_A2DP_MUSIC);
    assert(zbt_audio_profile_step(&pf, 1, 1) == ZBT_PROF_HFP_CALL);
    assert(zbt_audio_profile_step(&pf, 0, 0) == ZBT_PROF_A2DP_MUSIC); /* auto-resume */
    assert(pf.switches == 3U);

    puts("zbt-core-test: PASS");
    return 0;
}
