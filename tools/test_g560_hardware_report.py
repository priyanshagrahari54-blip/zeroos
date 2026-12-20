#!/usr/bin/env python3
"""Host-independent regressions for the inventory-only G560 report collector."""

from __future__ import annotations

import base64
import json
import re
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import g560_hardware_report as inventory


class G560HardwareReportTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-hardware-inventory-")
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def test_linux_collection_reports_exact_pci_identity_and_never_reads_serials(self):
        sys_root = self.root / "sys"
        proc_root = self.root / "proc"
        dev_root = self.root / "dev"
        dmi = sys_root / "class/dmi/id"
        dmi.mkdir(parents=True)
        for name, value in {
            "sys_vendor": "LENOVO",
            "product_name": "LENOVO 20042",
            "product_version": "G560",
            "board_vendor": "LENOVO",
            "board_name": "KL3",
            "bios_vendor": "LENOVO",
            "bios_version": "29CNxxWW",
            "bios_date": "2011-01-01",
            "product_serial": "DO_NOT_COLLECT_PRODUCT_SERIAL",
            "board_serial": "DO_NOT_COLLECT_BOARD_SERIAL",
            "product_uuid": "DO_NOT_COLLECT_SYSTEM_UUID",
        }.items():
            (dmi / name).write_text(value, encoding="utf-8")

        proc_root.mkdir(parents=True)
        (proc_root / "cpuinfo").write_text(
            "processor : 0\nphysical id : 0\ncore id : 0\n"
            "vendor_id : GenuineIntel\ncpu family : 6\nmodel : 37\n"
            "stepping : 2\nmodel name : Intel(R) Core(TM) i3 CPU\nflags : fpu sse sse2\n\n"
            "processor : 1\nphysical id : 0\ncore id : 1\nmodel name : Intel(R) Core(TM) i3 CPU\n",
            encoding="utf-8",
        )
        (proc_root / "meminfo").write_text("MemTotal:        2097152 kB\n", encoding="utf-8")
        (proc_root / "asound").mkdir()
        (proc_root / "asound/cards").write_text(" 0 [Intel ]: HDA-Intel - HDA Intel\n", encoding="utf-8")

        pci = sys_root / "bus/pci/devices/0000:00:02.0"
        pci.mkdir(parents=True)
        for name, value in {
            "class": "0x030000",
            "vendor": "0x8086",
            "device": "0x0046",
            "subsystem_vendor": "0x17aa",
            "subsystem_device": "0x3901",
        }.items():
            (pci / name).write_text(value, encoding="utf-8")

        connector = sys_root / "class/drm/card0-eDP-1"
        connector.mkdir(parents=True)
        (connector / "status").write_text("connected", encoding="utf-8")
        (connector / "modes").write_text("1366x768\n1280x720\n", encoding="utf-8")

        usb_device = sys_root / "bus/usb/devices/1-1"
        usb_device.mkdir(parents=True)
        for name, value in {
            "idVendor": "8087", "idProduct": "07dc", "manufacturer": "Intel", "product": "Bluetooth radio",
            "bcdDevice": "0001", "serial": "DO_NOT_COLLECT_USB_SERIAL",
        }.items():
            (usb_device / name).write_text(value, encoding="utf-8")
        usb_interface = sys_root / "bus/usb/devices/1-1:1.0"
        usb_interface.mkdir()
        for name, value in {
            "bInterfaceClass": "e0", "bInterfaceSubClass": "01", "bInterfaceProtocol": "01",
        }.items():
            (usb_interface / name).write_text(value, encoding="utf-8")

        block = sys_root / "block/sda"
        (block / "device").mkdir(parents=True)
        (block / "device/model").write_text("SATA DISK MODEL", encoding="utf-8")
        (block / "device/vendor").write_text("ATA", encoding="utf-8")
        (block / "device/rev").write_text("1.0", encoding="utf-8")
        (block / "size").write_text("1000000", encoding="utf-8")
        (block / "queue").mkdir()
        (block / "queue/rotational").write_text("1", encoding="utf-8")

        def fake_runner(args, **_kwargs):
            if args[0] == "lspci":
                return {
                    "status": "OK", "returncode": 0,
                    "stdout": "0000:00:02.0 VGA compatible controller [0300]: Intel GPU [8086:0046]\n",
                    "stderr": "",
                }
            if args[0] == "xrandr":
                return {
                    "status": "OK", "returncode": 0,
                    "stdout": "Screen 0: minimum 320 x 200\neDP-1 connected primary 1366x768+0+0\n  1366x768 60.00*+ 59.79\n",
                    "stderr": "",
                }
            if args[:3] == ["rfkill", "list", "bluetooth"]:
                return {"status": "OK", "returncode": 0, "stdout": "0: hci0: Bluetooth\n\\tSoft blocked: no\n\\tHard blocked: no\n", "stderr": ""}
            if args[:3] == ["systemctl", "is-active", "bluetooth.service"]:
                return {"status": "OK", "returncode": 0, "stdout": "active\n", "stderr": ""}
            if args[:2] == ["bluetoothctl", "--version"]:
                return {"status": "OK", "returncode": 0, "stdout": "5.66\n", "stderr": ""}
            if args[:2] == ["bluetoothctl", "show"]:
                return {"status": "OK", "returncode": 0, "stdout": "Controller 00:11:22:33:44:55 (public)\nName: PRIVATE_HOST_ALIAS\nAlias: PRIVATE_HOST_ALIAS\nPowered: yes\nPairable: yes\nUUID: Audio Source\n", "stderr": ""}
            return {"status": "NOT_INSTALLED", "returncode": None, "stdout": "", "stderr": ""}

        with mock.patch.object(inventory, "_collect_linux_media_probes", return_value={"vaapi": {"status": "NOT_PROBED"}}):
            result = inventory._collect_linux(
                sys_root=sys_root,
                proc_root=proc_root,
                dev_root=dev_root,
                runner=fake_runner,
            )
        report_json = json.dumps(result, sort_keys=True)
        self.assertNotIn("DO_NOT_COLLECT", report_json)
        self.assertEqual(result["device_identity"]["product_name"]["value"], "LENOVO 20042")
        self.assertEqual(result["graphics"][0]["vendor_id"], "8086")
        self.assertEqual(result["graphics"][0]["device_id"], "0046")
        self.assertEqual(result["display"]["active_modes_observed"][0]["resolution"], "1366x768")
        self.assertEqual(result["memory"]["os_visible_total_mib"]["value"], 2048.0)
        self.assertEqual(result["bluetooth"]["adapters"][0]["vendor_id"], "8087")
        self.assertEqual(result["bluetooth"]["adapters"][0]["product_id"], "07dc")
        self.assertEqual(result["bluetooth"]["controller_state"]["powered"], "yes")
        self.assertNotIn("00:11:22:33:44:55", report_json)
        self.assertNotIn("PRIVATE_HOST_ALIAS", report_json)
        self.assertNotIn("DO_NOT_COLLECT_USB_SERIAL", report_json)

        coverage = inventory._assess_coverage(result)
        self.assertEqual(coverage["inventory_status"], "IDENTITY_COMPLETE")
        self.assertEqual(coverage["required_identity_fields_missing"], [])

    def test_windows_probe_does_not_query_unique_or_network_identifiers(self):
        script = inventory.WINDOWS_CIM_SCRIPT.casefold()
        for forbidden in ("serialnumber", "macaddress", "ipaddress", "uuid", "computername"):
            with self.subTest(field=forbidden):
                self.assertNotIn(forbidden, script)

    def test_windows_single_device_cim_records_are_normalized_and_redacted(self):
        raw = {
            "identity": {
                "manufacturer": "LENOVO", "model": "20042", "product_version": "G560",
                "system_type": "x64-based PC", "board_manufacturer": "LENOVO",
                "board_product": "KL3", "board_version": "1.0", "bios_manufacturer": "LENOVO",
                "bios_version": "29CNxxWW", "bios_release_date": "2011-01-01",
            },
            "cpu": {"name": "Intel Core i3", "manufacturer": "GenuineIntel", "cores": 2, "logical_processors": 4, "max_clock_mhz": 2000},
            "memory": {"installed_total_bytes": 2147483648, "dimms": {"manufacturer": "Example", "part_number": "RAM-PART", "capacity_bytes": 2147483648, "speed_mhz": 1066, "configured_speed_mhz": 1066}},
            "gpu": {"name": "Intel HD Graphics", "video_processor": "Intel HD", "adapter_ram_bytes": 0, "driver_version": "1.2.3", "driver_date": "2011-01-01", "current_width": 1366, "current_height": 768, "current_refresh_hz": 60, "pnp_id": "PCI\\VEN_8086&DEV_0046&SUBSYS_17AA3901\\UNIQUE_INSTANCE", "status": "OK"},
            "monitors": {"name": "Generic PnP Monitor", "manufacturer": "LEN", "width": 1366, "height": 768, "status": "OK"},
            "disks": {"model": "SATA disk", "manufacturer": "ATA", "interface_type": "IDE", "media_type": "Fixed hard disk media", "size_bytes": 500000000000, "firmware": "1.0"},
            "audio": {"name": "High Definition Audio", "manufacturer": "Example", "status": "OK"},
            "network": {"name": "Wireless adapter", "manufacturer": "Example", "speed_bps": 150000000, "net_enabled": True, "adapter_type": "Ethernet 802.3"},
            "thermal": {"name": "ACPI\\ThermalZone", "current_c": 45.0},
            "bluetooth": {
                "adapters": {"name": "Intel Bluetooth", "manufacturer": "Intel", "status": "OK", "service": "BTHUSB", "config_error": 0, "hardware_ids": [r"USB\VID_8087&PID_07DC", r"USB\VID_8087&PID_07DC\UNIQUE_INSTANCE"]},
                "drivers": {"hardware_id": r"USB\VID_8087&PID_07DC\UNIQUE_INSTANCE", "device_name": "Intel Bluetooth", "provider": "Intel", "version": "1.0", "date": "2011-01-01", "inf": "oem1.inf"},
                "services": {"name": "bthserv", "state": "Running", "start_mode": "Auto"},
                "audio_endpoint_count": 2,
            },
        }
        command = {"status": "OK", "returncode": 0, "stdout": json.dumps(raw), "stderr": ""}
        with mock.patch.object(inventory.shutil, "which", return_value="/fake/powershell"):
            with mock.patch.object(inventory, "_run_command", return_value=command):
                result = inventory._collect_windows()
        self.assertEqual(result["graphics"][0]["pci_ids"]["device_id"], "0046")
        self.assertEqual(result["display"]["current_modes_observed"][0]["resolution"], "1366x768")
        self.assertEqual(result["memory"]["installed_total_mib"]["value"], 2048.0)
        self.assertEqual(result["bluetooth"]["adapters"][0]["hardware_ids"], [r"USB\VID_8087&PID_07DC"])
        self.assertEqual(result["bluetooth"]["audio_endpoint_count"], 2)
        self.assertNotIn("UNIQUE_INSTANCE", json.dumps(result))
        self.assertEqual(inventory._assess_coverage(result)["inventory_status"], "IDENTITY_COMPLETE")

    def test_pnp_parser_keeps_only_hardware_ids_not_instance_string(self):
        parsed = inventory._pci_ids_from_pnp_id(
            r"PCI\\VEN_10DE&DEV_0A68&SUBSYS_12345678&REV_A1\\4&UNIQUE_INSTANCE_TEXT"
        )
        self.assertEqual(parsed, {
            "vendor_id": "10de",
            "device_id": "0a68",
            "subsystem_id": "12345678",
        })
        self.assertNotIn("UNIQUE_INSTANCE_TEXT", json.dumps(parsed))

    def test_vaapi_decode_profile_is_reported_but_never_marked_verified(self):
        dev_root = self.root / "dev"
        sys_root = self.root / "sys"
        render_node = dev_root / "dri/renderD128"
        second_render_node = dev_root / "dri/renderD129"
        render_node.parent.mkdir(parents=True)
        render_node.touch()
        second_render_node.touch()
        for node_name, address in (("renderD128", "0000:00:02.0"), ("renderD129", "0000:01:00.0")):
            pci_device = sys_root / "bus/pci/devices" / address
            pci_device.mkdir(parents=True)
            drm_device = sys_root / "class/drm" / node_name
            drm_device.mkdir(parents=True)
            (drm_device / "device").symlink_to(pci_device)
        vainfo = {
            "status": "OK", "returncode": 0,
            "stdout": "Driver version: Mesa test\nVAProfileH264Main : VAEntrypointVLD\nVAProfileH264High : VAEntrypointVLD\n",
            "stderr": "",
        }
        second_vainfo = {"status": "ERROR", "returncode": 1, "stdout": "", "stderr": "no driver"}
        ffmpeg = {"status": "OK", "returncode": 0, "stdout": "Hardware acceleration methods:\nvaapi\n", "stderr": ""}

        def which(name):
            return {"vainfo": "/usr/bin/vainfo", "ffmpeg": "/usr/bin/ffmpeg"}.get(name)

        with mock.patch.object(inventory.shutil, "which", side_effect=which):
            with mock.patch.object(inventory, "_run_command", side_effect=[vainfo, second_vainfo, ffmpeg]):
                result = inventory._collect_linux_media_probes(dev_root, sys_root)
        self.assertEqual(len(result["vaapi"]["devices"]), 2)
        self.assertEqual(result["vaapi"]["devices"][0]["pci_address"], "0000:00:02.0")
        self.assertEqual(result["vaapi"]["devices"][1]["pci_address"], "0000:01:00.0")
        self.assertEqual(result["vaapi"]["devices"][0]["h264_decode_profiles_reported"], ["VAProfileH264High", "VAProfileH264Main"])
        self.assertEqual(result["vaapi"]["devices"][1]["h264_decode_profiles_reported"], [])
        self.assertEqual(result["vaapi"]["h264_decode_profiles_reported"], ["VAProfileH264High", "VAProfileH264Main"])
        self.assertEqual(result["vaapi"]["verification"], "DRIVER_REPORTED_NOT_PERFORMANCE_VERIFIED")
        self.assertEqual(result["ffmpeg_build"]["compiled_hardware_accelerators"], ["vaapi"])

    def test_incomplete_inventory_fails_strict_but_still_writes_honest_report(self):
        fake_report = {
            "generated_at_utc": "2026-12-16T00:00:00Z",
            "coverage": {
                "inventory_status": "PARTIAL",
                "required_identity_fields_missing": ["GPU PCI identity"],
            },
            "hardware": {"platform": "test", "device_identity": {}, "cpu": {}, "memory": {}, "graphics": [], "display": {}, "media_api_probes": {}},
            "collector": {"platform_release": "test"},
            "media_capability_and_performance": {
                "hardware_decode": "NOT_VERIFIED",
                "fhd_1920x1080_60fps": "NOT_MEASURED",
                "uhd_3840x2160": "NOT_MEASURED",
                "bluetooth_a2dp_music_playback": "NOT_MEASURED",
            },
            "limitations": ["inventory only"],
        }
        output = self.root / "inventory.json"
        with mock.patch.object(inventory, "collect_report", return_value=fake_report):
            self.assertEqual(inventory.main(["--strict", "--output", str(output)]), 2)
        self.assertTrue(output.is_file())
        self.assertTrue(output.with_suffix(".md").is_file())
        saved = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(saved["coverage"]["inventory_status"], "PARTIAL")
        self.assertEqual(saved["media_capability_and_performance"]["fhd_1920x1080_60fps"], "NOT_MEASURED")

    def test_batch_launcher_embeds_comprehensive_windows_7_wmi_report_read_only(self):
        batch_path = Path(__file__).with_name("run_g560_hardware_report.bat")
        data = batch_path.read_bytes()
        batch_text = data.decode("ascii").replace("\r\n", "\n")
        batch = batch_text.casefold()
        self.assertEqual(data.count(b"\n"), data.count(b"\r\n"))
        self.assertIn("powershell.exe", batch)
        self.assertIn("text.encoding]::unicode", batch)
        self.assertIn("g560_full_hardware_report.txt", batch)
        self.assertIn("begin_embedded_read_only_payload", batch)
        payload_block = batch_text.split("rem BEGIN_EMBEDDED_READ_ONLY_PAYLOAD", 1)[1].split(
            "rem END_EMBEDDED_READ_ONLY_PAYLOAD", 1
        )[0]
        chunks = re.findall(r"^echo ([A-Za-z0-9+/=]+)$", payload_block, flags=re.MULTILINE)
        self.assertGreater(len(chunks), 10, "the .bat should contain the self-contained PowerShell collector")
        script = base64.b64decode("".join(chunks), validate=True).decode("utf-16le")
        script_folded = script.casefold()
        for section in (
            "win32_operatingsystem", "win32_computersystem", "win32_baseboard", "win32_bios",
            "win32_processor", "win32_cachememory", "win32_physicalmemoryarray", "win32_physicalmemory",
            "win32_videocontroller", "win32_desktopmonitor", "win32_diskdrive", "win32_diskpartition",
            "win32_logicaldisk", "win32_usbcontroller", "win32_systemslot", "win32_networkadapter",
            "win32_battery", "win32_pnpentity", "win32_pnpsigneddriver", "win32_irqresource",
            "win32_portresource", "win32_devicememoryaddress", "win32_dmachannel",
            "msacpi_thermalzonetemperature", "win32_perfformatteddata_perfos_memory",
            "win32_perfformatteddata_perfos_processor", "win32_perfformatteddata_perfdisk_physicaldisk",
            "safe-hardwareid", "configmanagererrorcode", "not_reported",
        ):
            with self.subTest(section=section):
                self.assertIn(section, script_folded)
        for omitted in (
            "serialnumber", "macaddress", "ipaddress", "processorid",
            "smbiosuuid", "registereduser", "get-ciminstance",
        ):
            with self.subTest(field=omitted):
                self.assertNotIn(omitted, script_folded)
        self.assertIn("pnpdeviceid", script_folded)  # inspected only to redact paired endpoints
        self.assertIn("pairedinstance", script_folded)
        self.assertNotIn("pnpdeviceid=", script_folded)  # never serialized into the report
        for forbidden in (
            "pnputil /add-driver", "set-service", "new-service", "set-itemproperty",
            "reg add", "sc config", "start-process", "remove-itemproperty",
        ):
            with self.subTest(command=forbidden):
                self.assertNotIn(forbidden, batch + script_folded)

    def test_inventory_report_never_promotes_hardware_listing_to_video_pass(self):
        with mock.patch.object(inventory.platform, "system", return_value="UnsupportedOS"):
            result = inventory.collect_report()
        self.assertEqual(result["report_type"], "zeroos-hardware-inventory")
        self.assertEqual(result["media_capability_and_performance"]["hardware_decode"], "NOT_VERIFIED")
        self.assertEqual(result["media_capability_and_performance"]["fhd_1920x1080_60fps"], "NOT_MEASURED")
        self.assertEqual(result["media_capability_and_performance"]["uhd_3840x2160"], "NOT_MEASURED")


if __name__ == "__main__":
    unittest.main(verbosity=2)
