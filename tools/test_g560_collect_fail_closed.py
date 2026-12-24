#!/usr/bin/env python3
"""Fail-closed tests for the G560 measurement-report collector.

tools/g560_collect.py assembles a schema-v1 report (tools/g560_benchmark.py)
from three real inputs: the guest probe serial log, the hardware inventory
JSON, and an operator JSON. These tests pin the refusal behaviour: any
missing, gapped, incoherent or conflicting input must refuse (exit 2) and
leave NO report file behind. The happy path must produce a report that
g560_benchmark.validate_measurement_file accepts.

All fixture numbers below are synthetic test data inside a temp directory;
they exercise the collector's arithmetic and refusal paths only and are not
evidence about any hardware.
"""

from __future__ import annotations

import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import g560_benchmark as bench  # noqa: E402

COLLECT = ROOT / "tools" / "g560_collect.py"

GUEST_LOG = """\
noise line from boot
ZEROOS: g560measure0: measure probe begin.
ZEROOS: g560measure0: session interactive boot_ms=8123 idle_used_pages=30000 total_pages=524288 free_pages=494288.
ZEROOS: g560measure0: thermal idle samples=60 gaps=0 mean_mc=45000 peak_mc=52000 min_mc=39000 state=0.
ZEROOS: g560measure0: session desktop used_pages=41000 total_pages=524288 free_pages=483288.
ZEROOS: g560measure0: measure probe complete.
"""

INVENTORY = {
    "hardware": {
        "device_identity": {
            "system_vendor": {"value": "LENOVO", "status": "OBSERVED"},
            "product_name": {"value": "20352 G560", "status": "OBSERVED"},
        },
        "cpu": {
            "model": {"value": "Intel(R) Core(TM) i3-380M CPU"},
            "physical_cores_observed": {"value": 2},
            "logical_processors": {"value": 4},
        },
        "graphics": [{
            "category": "display", "vendor_id": "8086", "device_id": "0046",
            "name_from_lspci": "Intel Corporation Core Processor Integrated Graphics Controller",
            "driver": "i915",
        }],
        "storage": [{
            "model": "WDC WD3200BEKT-00PVMT0", "bus": "SATA/SCSI",
            "firmware_revision": "11.01A11", "size_bytes": 320072933376,
            "rotational": True,
        }],
        "pci_audio_controllers": [{"class_code": "040300", "vendor_id": "8086", "device_id": "3b56"}],
        "pci_network_controllers": [
            {"class_code": "020000", "vendor_id": "10ec", "device_id": "8136"},
            {"class_code": "028000", "vendor_id": "168c", "device_id": "002b"},
        ],
    }
}

ASSET_BYTES = b"synthetic test asset bytes (fixture only, not media)"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def operator_doc(asset_hash: str) -> dict:
    return {
        "run": {
            "run_id": "fixture-run-1",
            "test_mode": "physical_g560",
            "protocol_version": bench.PROTOCOL_VERSION,
            "measured_at_utc": "2026-12-17T10:00:00+00:00",
            "operator_id": "fixture-operator",
            "test_asset": {
                "sha256": asset_hash,
                "codec": "H.264/AVC",
                "profile": "High",
                "level": "4.1",
                "bit_depth": 8,
                "chroma_subsampling": "4:2:0",
                "width_px": 1920,
                "height_px": 1080,
                "fps": 60,
                "bitrate_kbps": 12000,
            },
        },
        "device": {
            "variant": "20352",
            "cpu": {"microcode": "0x00000002", "base_clock_mhz": 2530},
            "chipset": {"vendor": "Intel", "model": "HM55"},
            "memory": {"installed_mib": 2048, "type": "DDR3", "speed_mhz": 1067, "channels": "dual"},
            "display": {
                "model": "fixture panel", "native_width_px": 1366,
                "native_height_px": 768, "refresh_hz": 60, "connection": "internal LVDS",
            },
            "firmware": {"vendor": "Lenovo", "version": "fixture", "boot_mode": "legacy", "secure_boot": False},
            "gpus": [{
                "vendor": "Intel", "driver": "fixture-gpu-driver",
                "driver_version": "0", "decode_profiles": [],
            }],
            "storage": [{"medium_type": "HDD", "rotational_rpm": 7200}],
            "devices": {
                "ethernet": {"state": "present", "model": "Realtek RTL810xE", "driver": "fixture-net", "driver_version": "0"},
                "wifi": {"state": "present", "model": "Qualcomm Atheros AR9285", "driver": "fixture-wifi", "driver_version": "0"},
                "bluetooth": {"state": "not_present", "model": None, "driver": None, "driver_version": None},
                "audio": {"state": "present", "model": "Intel 5 Series HDA", "driver": "fixture-audio", "driver_version": "0"},
                "microphone": {"state": "present", "model": "fixture mic", "driver": "fixture-audio", "driver_version": "0"},
                "touchpad": {"state": "present", "model": "fixture touchpad", "driver": "fixture-input", "driver_version": "0"},
                "webcam": {"state": "not_present", "model": None, "driver": None, "driver_version": None},
                "optical_drive": {"state": "present", "model": "fixture optical", "driver": "fixture-storage", "driver_version": "0"},
                "acpi_thermal": {"state": "present", "model": "fixture thermal zone", "driver": "fixture-thermal", "driver_version": "0"},
                "battery": {"state": "present", "model": "fixture battery", "driver": "fixture-power", "driver_version": "0"},
                "usb": {"state": "present", "model": "fixture usb host", "driver": "fixture-usb", "driver_version": "0"},
            },
        },
        "measurements": {
            "memory": {"ui_private_working_set_mb": 30.0},
            "thermal": {
                "ambient_temp_c": 23.0, "video_peak_cpu_temp_c": 58.0,
                "mixed_workload_peak_cpu_temp_c": 64.0,
                "thermal_throttle_events": 0, "unsafe_shutdowns": 0,
            },
            "idle_render": {
                "static_desktop_generated_fps": 0, "unnecessary_ui_polling_events": 0,
                "idle_cpu_utilization_pct": 1.5, "idle_gpu_utilization_pct": 0.0,
                "wakeups_per_minute": 3,
            },
            "compositor": {
                "refresh_hz": 60, "presented_fps": 60, "frame_time_p95_ms": 16.7,
                "frame_time_p99_ms": 16.9, "pixels_written_per_frame_avg": 786432,
                "dropped_frames": 0,
            },
            "storage": {
                "sequential_read_mb_s": 92.0, "random_4k_read_mb_s": 0.8,
                "foreground_io_p95_ms": 12.0, "background_io_p95_ms": 20.0,
                "task_switch_p95_ms": 2.0, "app_wake_p95_ms": 45.0,
            },
            "video": {
                "source_asset_sha256": asset_hash, "codec": "H.264/AVC",
                "profile": "High", "level": "4.1", "width_px": 1920, "height_px": 1080,
                "fps": 60, "bitrate_kbps": 12000, "duration_seconds": 3600,
                "frames_expected": 216000, "frames_presented": 216000,
                "frames_dropped": 0, "stutter_events": 0, "audio_underruns": 0,
                "av_sync_drift_max_ms": 12.5, "decoder_path": "software",
                "cpu_utilization_pct": 55.0, "gpu_utilization_pct": 0.0,
                "peak_ram_mb": 210.0, "peak_cpu_temp_c": 58.0,
                "thermal_throttle_events": 0,
            },
            "audio": {"output_latency_ms": 10.0, "underruns": 0, "capture_tested": True},
            "network": {
                "ethernet_link_mbps": 100, "wifi_link_mbps": 72,
                "throughput_mbps": 85.0, "packet_loss_pct": 0.0, "rtt_p95_ms": 4.0,
            },
            "functional_matrix": {
                **{name: "PASS" for name in sorted(bench.SECTION_KEYS["functional_matrix"])},
                "bluetooth": "NOT_PRESENT",
                "webcam": "NOT_PRESENT",
            },
        },
        "artifacts": {
            "boot-log": "serial.log",
            "system-metrics": "metrics.csv",
            "video-log": "video.json",
            "device-inventory": "inventory.json",
            "test-media": "asset.mp4",
        },
    }


class CollectorFixture:
    """Builds a complete synthetic evidence directory in a temp dir."""

    def __init__(self, case: unittest.TestCase) -> None:
        self.dir = Path(tempfile.mkdtemp(prefix="g560-collect-test-"))
        case.addCleanup(lambda: __import__("shutil").rmtree(self.dir, ignore_errors=True))
        self.evidence = self.dir / "evidence"
        self.evidence.mkdir()
        self.serial = self.evidence / "serial.log"
        self.serial.write_text(GUEST_LOG, encoding="utf-8")
        self.inventory = self.evidence / "inventory.json"
        self.inventory.write_text(json.dumps(INVENTORY), encoding="utf-8")
        (self.evidence / "metrics.csv").write_text("fixture,metrics\n", encoding="utf-8")
        (self.evidence / "video.json").write_text("{}\n", encoding="utf-8")
        (self.evidence / "asset.mp4").write_bytes(ASSET_BYTES)
        self.operator_path = self.evidence / "operator.json"
        self.doc = operator_doc(sha256(ASSET_BYTES))
        self.kernel = self.dir / "kernel.elf"
        self.kernel.write_bytes(b"fixture kernel")
        self.iso = self.dir / "zeroos.iso"
        self.iso.write_bytes(b"fixture iso")
        self.out = self.dir / "out"

    def write_operator(self) -> None:
        self.operator_path.write_text(json.dumps(self.doc), encoding="utf-8")

    def run(self, **overrides) -> subprocess.CompletedProcess:
        self.write_operator()
        argv = [
            sys.executable, str(COLLECT),
            "--guest-log", str(overrides.get("guest_log", self.serial)),
            "--inventory", str(overrides.get("inventory", self.inventory)),
            "--operator", str(overrides.get("operator", self.operator_path)),
            "--evidence-dir", str(self.evidence),
            "--kernel-elf", str(self.kernel),
            "--iso", str(self.iso),
            "--build-flags", "fixture build flags",
            "--out", str(self.out),
        ]
        return subprocess.run(argv, cwd=ROOT, capture_output=True, text=True, timeout=120)

    @property
    def report(self) -> Path:
        return self.out / "g560_measurements.json"


class TestCollectorHappyPath(unittest.TestCase):
    def test_complete_inputs_produce_valid_report(self) -> None:
        fx = CollectorFixture(self)
        result = fx.run()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(fx.report.is_file())
        _normalized, checks = bench.validate_measurement_file(fx.report)
        self.assertTrue(all(c["passed"] for c in checks), checks)
        self.assertIn("TARGETS_PASS_NOT_CERTIFIED", result.stdout)

    def test_collector_owned_values_come_from_guest_log(self) -> None:
        fx = CollectorFixture(self)
        self.assertEqual(fx.run().returncode, 0)
        report = json.loads(fx.report.read_text(encoding="utf-8"))
        m = report["measurements"]
        # 30000 pages * 4096 / 1e6 = 122.88 MB; 41000 pages = 167.936 MB.
        self.assertAlmostEqual(m["memory"]["whole_system_idle_used_mb"], 122.88)
        self.assertAlmostEqual(m["memory"]["normal_desktop_used_mb"], 167.936)
        self.assertAlmostEqual(m["boot"]["kernel_to_interactive_desktop_s"], 8.123)
        self.assertAlmostEqual(m["thermal"]["idle_cpu_temp_c"], 45.0)
        self.assertEqual(report["device"]["cpu"]["cores"], 2)
        self.assertEqual(report["device"]["gpus"][0]["pci_id"], "8086:0046")
        self.assertEqual(report["device"]["devices"]["bluetooth"]["state"], "not_present")


class TestCollectorRefusals(unittest.TestCase):
    def assert_refused(self, fx: CollectorFixture, result: subprocess.CompletedProcess) -> None:
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertFalse(fx.report.exists(), "refused runs must not retain a report file")

    def run_with_serial(self, fx: CollectorFixture, text: str) -> subprocess.CompletedProcess:
        fx.serial.write_text(text, encoding="utf-8")
        return fx.run()

    def test_thermal_gaps_refused(self) -> None:
        fx = CollectorFixture(self)
        broken = GUEST_LOG.replace("samples=60 gaps=0", "samples=0 gaps=60")
        self.assert_refused(fx, self.run_with_serial(fx, broken))

    def test_missing_desktop_marker_refused(self) -> None:
        fx = CollectorFixture(self)
        broken = "\n".join(l for l in GUEST_LOG.splitlines() if "session desktop" not in l)
        self.assert_refused(fx, self.run_with_serial(fx, broken))

    def test_incoherent_page_counts_refused(self) -> None:
        fx = CollectorFixture(self)
        broken = GUEST_LOG.replace("idle_used_pages=30000", "idle_used_pages=30001")
        self.assert_refused(fx, self.run_with_serial(fx, broken))

    def test_duplicate_session_marker_refused(self) -> None:
        fx = CollectorFixture(self)
        line = [l for l in GUEST_LOG.splitlines() if "session interactive" in l][0]
        self.assert_refused(fx, self.run_with_serial(fx, GUEST_LOG + line + "\n"))

    def test_operator_supplied_collector_field_refused(self) -> None:
        fx = CollectorFixture(self)
        fx.doc["measurements"]["memory"]["whole_system_idle_used_mb"] = 150.0
        self.assert_refused(fx, fx.run())

    def test_missing_operator_section_refused(self) -> None:
        fx = CollectorFixture(self)
        del fx.doc["measurements"]["video"]
        result = fx.run()
        self.assert_refused(fx, result)
        self.assertIn("measurements.video", result.stderr)

    def test_gpu_pci_conflict_refused(self) -> None:
        fx = CollectorFixture(self)
        fx.doc["device"]["gpus"][0]["pci_id"] = "8086:9999"
        self.assert_refused(fx, fx.run())

    def test_non_g560_dmi_refused(self) -> None:
        fx = CollectorFixture(self)
        bad = json.loads(json.dumps(INVENTORY))
        bad["hardware"]["device_identity"]["system_vendor"]["value"] = "Dell Inc."
        fx.inventory.write_text(json.dumps(bad), encoding="utf-8")
        self.assert_refused(fx, fx.run())

    def test_wifi_presence_conflict_refused(self) -> None:
        fx = CollectorFixture(self)
        fx.doc["device"]["devices"]["wifi"] = {
            "state": "not_present", "model": None, "driver": None, "driver_version": None,
        }
        fx.doc["measurements"]["functional_matrix"]["wifi"] = "NOT_PRESENT"
        self.assert_refused(fx, fx.run())

    def test_tampered_boot_log_artifact_refused(self) -> None:
        fx = CollectorFixture(self)
        tampered = GUEST_LOG.replace("boot_ms=8123", "boot_ms=9000")
        (fx.evidence / "serial.log").write_text(tampered, encoding="utf-8")
        # --guest-log still points at the untampered parse via a second copy.
        fx.serial = fx.dir / "guest-copy.log"
        fx.serial.write_text(GUEST_LOG, encoding="utf-8")
        self.assert_refused(fx, fx.run())

    def test_test_media_hash_mismatch_refused(self) -> None:
        fx = CollectorFixture(self)
        fx.doc["run"]["test_asset"]["sha256"] = sha256(b"different bytes")
        fx.doc["measurements"]["video"]["source_asset_sha256"] = sha256(b"different bytes")
        self.assert_refused(fx, fx.run())

    def test_inventory_artifact_mismatch_refused(self) -> None:
        fx = CollectorFixture(self)
        doc = json.loads(fx.inventory.read_text(encoding="utf-8"))
        doc["hardware"]["cpu"]["model"]["value"] = "tampered"
        (fx.evidence / "inventory-copy.json").write_text(json.dumps(doc), encoding="utf-8")
        fx.doc["artifacts"]["device-inventory"] = "inventory-copy.json"
        self.assert_refused(fx, fx.run())

    def test_missing_operator_device_field_refused(self) -> None:
        fx = CollectorFixture(self)
        del fx.doc["device"]["gpus"][0]["driver"]
        result = fx.run()
        self.assert_refused(fx, result)
        self.assertIn("device.gpus[0].driver", result.stderr)


class TestProbeWiring(unittest.TestCase):
    """Static pins for the guest-probe wiring the CI guest gate exercises.

    Regression background: the session stamp assignment was once lost to a
    same-file edit race, leaving session_interactive_ns() permanently 0;
    the guest probe then reported a wait timeout on every boot. These
    pins fail locally instead of waiting for a QEMU run.
    """

    def test_session_start_records_stamp_before_task_create(self) -> None:
        text = (ROOT / "kernel" / "session.c").read_text(encoding="utf-8")
        start = text.index("void session_start(void) {")
        body = text[start:text.index("\n}\n", start)]
        stamp = body.index("session_interactive_stamp = timer_monotonic_ns();")
        create = body.index("task_create(session_main")
        self.assertLess(stamp, create)

    def test_kernel_launches_probe_under_guard(self) -> None:
        text = (ROOT / "kernel" / "kernel.c").read_text(encoding="utf-8")
        self.assertIn('#include "g560_measure_probe.h"', text)
        self.assertIn("g560_measure_probe_start();", text)
        self.assertIn("ZEROOS_TEST_G560_MEASURE_PROBE", text)

    def test_makefile_has_measurement_image_target(self) -> None:
        text = (ROOT / "Makefile").read_text(encoding="utf-8")
        self.assertIn("iso-g560-measure:", text)
        self.assertIn("EXTRA_CFLAGS=-DZEROOS_TEST_G560_MEASURE_PROBE", text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
