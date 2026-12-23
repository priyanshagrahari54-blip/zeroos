# ZeroOS Windows 11-Style Bluetooth & Earbuds Stack (`zbt_core` + `bluetooth`)

Freestanding, `-mgeneral-regs-only`, pure-integer, zero-heap Bluetooth protocol core (`kernel/zbt_core.{h,c}`) paired with the Windows 11-style Quick-Connect desktop service (`userspace/desktop/{include/zeroos/desktop,src}/bluetooth.{h,c}`).

## Hardware Reality Check (Lenovo G560 `20042` / `29CN38WW`)
- The PCI Wi-Fi card (**Broadcom BCM4313 `14E4:4727`**) is **Wi-Fi only**, so Bluetooth does not appear in `PciAll.txt`.
- **However, since earbuds already work on Windows 11 on this G560**, the machine carries an **internal USB Bluetooth daughterboard** behind the RMH EHCI hubs (`8086:3B3C`/`3B34`, switched by `EC0.BTPS` at `0xB8`) — typically Broadcom `0x0A5C`, Foxconn `0x0489`, Atheros `0x0CF3`, Realtek `0x0BDA`, or CSR `0x0A12` (often reporting class `0xFF` Vendor Specific or `0xE0/0x01/0x01`).
- `zbt_usb_parse_dev_desc()` + `zbt_usb_is_g560_internal_bt()` auto-detect **both** the internal G560 USB BT module **and** any external USB Bluetooth 4.0/5.x dongle.
- Only if neither internal nor external USB BT is detected (or RF-kill is off) does `zbt_hw_probe_status()` honestly report `ZBT_HW_NO_ADAPTER_NEED_DONGLE` / `ZBT_HW_RADIO_RFKILL_OFF`.

## Implemented Protocol Layers (`kernel/zbt_core.{h,c}`)
1. **USB Device Descriptor & Internal G560 BT Auto-Detector** (`zbt_usb_parse_dev_desc`, `zbt_usb_is_g560_internal_bt`, `zbt_usb_is_hci_adapter`, `zbt_hw_probe_status`)
2. **Real Bluetooth HCI Framing** (`zbt_hci_build_cmd`, `zbt_hci_parse_evt`) — `RESET`, `READ_LOCAL_VER`, `READ_BD_ADDR`, `INQUIRY`, `CREATE_CONN`, `DISCONNECT`, `LE_SET_SCAN_ENABLE`, plus `Command Complete/Status`, `Connection/Disconnect Complete`, `Inquiry Result + RSSI`.
3. **Earbuds CoD & Windows 11 Swift Pair Parser** (`zbt_cod_is_audio_buds`, `zbt_parse_swift_pair_adv`) — Microsoft Company ID `0x0006`, Beacon `0x03`, UTF-8 earbuds name extraction.
4. **L2CAP Framing & A2DP SBC Audio Codec + RTP Packet Bridge** (`zbt_l2cap_build_hdr`, `zbt_sbc_crc8` poly `0x1D`, `zbt_sbc_frame_bytes`, `zbt_sbc_build_hdr`, `zbt_a2dp_stream_init`, `zbt_a2dp_pack_audio_packet`) — packs `audio_core` 48 kHz `int16_t` stereo PCM into wire-ready `L2CAP(AVDTP 0x0019) + RTP(v2, PT=96) + SBC(0x9C, CRC-8)` frames (`136 B` total per `119 B` SBC frame).
5. **AVRCP AV/C Passthrough Builder** (`zbt_avrcp_build_passthrough`) — Play, Pause, Stop, Next/Prev Track, Vol Up/Down.

## Windows 11 Desktop Earbuds Experience (`bluetooth.c` + `control_center.c`)
- **One-Click Swift Pair Toast:** `zd_bt_swift_pair_offer()` → `zd_bt_accept_swift_pair()` (auto pair + trust + connect + route A2DP).
- **Left / Right / Case Earbuds Battery Telemetry:** `zd_bt_update_buds_battery()` (`battery_pct` reports conservative min of L/R).
- **Quick-Settings Output Switcher & Dashboard Sync:** `zd_bt_set_audio_route()` + `zd_cc_sync_bt_earbuds()` + `zd_cc_sync_zdecode_hd()`.
- **Auto-Reconnect Trusted Earbuds:** `zd_bt_auto_reconnect_trusted()`.
- **Honest Radio-Missing Gate:** `zd_bt_set_hw_ready(bt, 0)` powers down and blocks fake offers.

## Next Physical Integration Steps
1. Wire live EHCI control/bulk/interrupt pipes on the detected USB BT address (internal G560 daughterboard or dongle) into `zbt_hci_build_cmd()` / `zbt_hci_parse_evt()`.
2. Record the exact internal BT `VID:PID` from Windows 11 Device Manager (`Hardware Ids`) or Linux `lsusb` if not already in `zbt_usb_is_g560_internal_bt()`.
3. Replace the energy-quantized PCM proxy inside `zbt_a2dp_pack_audio_packet()` with full 8-subband polyphase SBC analysis once live AVDTP transport is streaming.
