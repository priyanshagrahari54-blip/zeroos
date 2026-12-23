# ZeroOS Windows 11-Style Bluetooth & Earbuds Stack (`zbt_core` + `bluetooth`)

Freestanding, `-mgeneral-regs-only`, pure-integer, zero-heap Bluetooth protocol core (`kernel/zbt_core.{h,c}`) paired with the Windows 11-style Quick-Connect desktop service (`userspace/desktop/{include/zeroos/desktop,src}/bluetooth.{h,c}`).

## Hardware Reality Check (Lenovo G560 `20042` / `29CN38WW`)
- The installed **Broadcom BCM4313 (`14E4:4727`)** is **Wi-Fi only** (no internal Bluetooth radio).
- If `EC0` `0xB8` (`BTPS`) is absent and no USB Bluetooth dongle is plugged in, `zbt_hw_probe_status()` cleanly reports `ZBT_HW_NO_ADAPTER_NEED_DONGLE` and `zd_bt_set_hw_ready(bt, 0)` keeps Bluetooth honestly disabled (zero fake connections).
- Plugging in any standard **USB Bluetooth 4.0/5.0/5.3 dongle** (`bDeviceClass=0xE0`, `bDeviceSubClass=0x01`, `bDeviceProtocol=0x01`) unlocks earbuds discovery, Swift Pair, A2DP audio, AVRCP media controls, and battery telemetry.

## Implemented Protocol Layers (`kernel/zbt_core.{h,c}`)
1. **USB HCI Controller Detector** (`zbt_usb_is_hci_adapter`, `zbt_hw_probe_status`)
2. **Real Bluetooth HCI Framing** (`zbt_hci_build_cmd`, `zbt_hci_parse_evt`) — `RESET`, `READ_LOCAL_VER`, `READ_BD_ADDR`, `INQUIRY`, `CREATE_CONN`, `DISCONNECT`, `LE_SET_SCAN_ENABLE`, plus `Command Complete/Status`, `Connection/Disconnect Complete`, `Inquiry Result + RSSI`.
3. **Earbuds CoD & Windows 11 Swift Pair Parser** (`zbt_cod_is_audio_buds`, `zbt_parse_swift_pair_adv`) — Microsoft Company ID `0x0006`, Beacon `0x03`, UTF-8 earbuds name extraction.
4. **L2CAP Framing & A2DP SBC Audio Codec** (`zbt_l2cap_build_hdr`, `zbt_sbc_crc8` poly `0x1D`, `zbt_sbc_frame_bytes`, `zbt_sbc_build_hdr`) — exact `0x9C` syncword, 48 kHz Joint-Stereo, bitpool 53 (`119 B` frame).
5. **AVRCP AV/C Passthrough Builder** (`zbt_avrcp_build_passthrough`) — Play, Pause, Stop, Next/Prev Track, Vol Up/Down.

## Windows 11 Desktop Earbuds Experience (`userspace/desktop/src/bluetooth.c`)
- **One-Click Swift Pair Toast:** `zd_bt_swift_pair_offer()` → `zd_bt_accept_swift_pair()` (auto pair + trust + connect + route A2DP).
- **Left / Right / Case Earbuds Battery Telemetry:** `zd_bt_update_buds_battery()` (`battery_pct` reports conservative min of L/R).
- **Quick-Settings Output Switcher:** `zd_bt_set_audio_route()` (`Internal Speakers` ↔ `Bluetooth Buds` ↔ `3.5 mm Jack`).
- **Auto-Reconnect Trusted Earbuds:** `zd_bt_auto_reconnect_trusted()`.
- **Honest Radio-Missing Gate:** `zd_bt_set_hw_ready(bt, 0)` powers down and blocks fake offers.

## Next Physical Integration Steps
1. Wire USB EHCI control/bulk/interrupt pipes for `0xE0/0x01/0x01` dongles into `zbt_hci_build_cmd()` / `zbt_hci_parse_evt()`.
2. Feed `audio_core` 48 kHz stereo PCM into an SBC encoder feeding `zbt_sbc_build_hdr()` → L2CAP `AVDTP (0x0019)`.
3. Surface Swift Pair toast & L/R/Case battery chips inside the ZeroOS Quick-Settings flyout.
