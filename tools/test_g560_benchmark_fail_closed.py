#!/usr/bin/env python3
"""Regression coverage for complete, current, evidence-backed G560 reports."""

from __future__ import annotations

import contextlib
import copy
import hashlib
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

import g560_benchmark as benchmark
from evidence_common import ROOT, current_commit, source_tree_sha256


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def current_build_revision() -> str:
    status = subprocess.run(
        ["git", "status", "--porcelain", "--untracked-files=normal"],
        cwd=ROOT, capture_output=True, check=True,
    ).stdout
    return current_commit()[:7] + ("-dirty" if status.strip() else "")


def make_report(report_dir: Path) -> dict:
    raw = {
        "boot-log": b"physical boot serial evidence\n",
        "system-metrics": b"physical system metrics evidence\n",
        "video-log": b"physical video metrics evidence\n",
        "device-inventory": b"complete physical device inventory\n",
        "test-media": b"pinned H.264/AVC 1080p60 test asset\n",
    }
    for name, content in raw.items():
        (report_dir / f"{name}.bin").write_bytes(content)
    asset_hash = digest(raw["test-media"])

    devices = {
        "ethernet": {"state": "present", "model": "Broadcom Ethernet", "driver": "zeroos-bcm", "driver_version": "1.0"},
        "wifi": {"state": "not_present", "model": None, "driver": None, "driver_version": None},
        "bluetooth": {"state": "not_present", "model": None, "driver": None, "driver_version": None},
        "audio": {"state": "present", "model": "HDA controller", "driver": "zeroos-hda", "driver_version": "1.0"},
        "microphone": {"state": "present", "model": "Internal microphone", "driver": "zeroos-hda", "driver_version": "1.0"},
        "touchpad": {"state": "present", "model": "PS/2 touchpad", "driver": "zeroos-ps2", "driver_version": "1.0"},
        "webcam": {"state": "not_present", "model": None, "driver": None, "driver_version": None},
        "optical_drive": {"state": "present", "model": "DVD writer", "driver": "zeroos-ahci", "driver_version": "1.0"},
        "acpi_thermal": {"state": "present", "model": "ACPI thermal zone", "driver": "zeroos-acpi", "driver_version": "1.0"},
        "battery": {"state": "not_present", "model": None, "driver": None, "driver_version": None},
        "usb": {"state": "present", "model": "Intel USB controller", "driver": "zeroos-usb", "driver_version": "1.0"},
    }
    functional = {name: "PASS" for name in benchmark.SECTION_KEYS["functional_matrix"]}
    for name in ("wifi", "bluetooth", "webcam", "battery"):
        functional[name] = "NOT_PRESENT"

    commit = current_commit()
    return {
        "schema_version": benchmark.SCHEMA_VERSION,
        "report_type": benchmark.REPORT_TYPE,
        "run": {
            "run_id": "regression-fixture-run-001",
            "test_mode": "physical_g560",
            "protocol_version": benchmark.PROTOCOL_VERSION,
            "measured_at_utc": "2026-12-16T12:00:00Z",
            "operator_id": "test-operator",
            "test_asset": {
                "sha256": asset_hash,
                "codec": "H.264/AVC",
                "profile": "High",
                "level": "4.2",
                "bit_depth": 8,
                "chroma_subsampling": "4:2:0",
                "width_px": 1920,
                "height_px": 1080,
                "fps": 60,
                "bitrate_kbps": 6000,
            },
        },
        "device": {
            "manufacturer": "Lenovo",
            "family": "G560",
            "variant": "G560 test variant (fixture only)",
            "cpu": {"model": "Intel Core i5 test fixture", "cores": 2, "threads": 4, "microcode": "fixture", "base_clock_mhz": 2260},
            "chipset": {"vendor": "Intel", "model": "HM55 test fixture"},
            "memory": {"installed_mib": 2048, "type": "DDR3", "speed_mhz": 1066, "channels": "dual"},
            "gpus": [{
                "vendor": "Intel", "model": "HD Graphics test fixture", "pci_id": "8086:0046",
                "driver": "zeroos-display", "driver_version": "1.0", "decode_profiles": ["H.264/AVC High@4.2"],
            }],
            "display": {"model": "1366x768 panel test fixture", "native_width_px": 1366, "native_height_px": 768, "refresh_hz": 60, "connection": "LVDS"},
            "storage": [{"model": "test HDD", "bus": "SATA", "medium_type": "HDD", "capacity_gib": 320, "rotational_rpm": 5400, "firmware": "fixture"}],
            "firmware": {"vendor": "Insyde test fixture", "version": "fixture", "boot_mode": "Legacy BIOS", "secure_boot": False},
            "devices": devices,
        },
        "build": {
            "commit_sha": commit,
            "source_tree_sha256": source_tree_sha256(),
            "kernel_elf_sha256": digest(b"fixture kernel ELF"),
            "iso_sha256": digest(b"fixture ISO"),
            "build_revision": current_build_revision(),
            "build_flags": "-m64 -O2 test fixture",
        },
        "artifacts": [
            {"kind": name, "path": f"{name}.bin", "sha256": digest(content)}
            for name, content in raw.items()
        ],
        "measurements": {
            "memory": {"whole_system_idle_used_mb": 150, "normal_desktop_used_mb": 200, "ui_private_working_set_mb": 25},
            "boot": {"kernel_to_interactive_desktop_s": 8},
            "idle_render": {"static_desktop_generated_fps": 0, "unnecessary_ui_polling_events": 0, "idle_cpu_utilization_pct": 1, "idle_gpu_utilization_pct": 0, "wakeups_per_minute": 1},
            "compositor": {"refresh_hz": 60, "presented_fps": 60, "frame_time_p95_ms": 12, "frame_time_p99_ms": 16, "pixels_written_per_frame_avg": 100000, "dropped_frames": 0},
            "storage": {"sequential_read_mb_s": 70, "random_4k_read_mb_s": 0.8, "foreground_io_p95_ms": 20, "background_io_p95_ms": 50, "task_switch_p95_ms": 100, "app_wake_p95_ms": 500},
            "video": {
                "source_asset_sha256": asset_hash, "codec": "H.264/AVC", "profile": "High", "level": "4.2",
                "width_px": 1920, "height_px": 1080, "fps": 60, "bitrate_kbps": 6000,
                "duration_seconds": 3600, "frames_expected": 216000, "frames_presented": 216000,
                "frames_dropped": 0, "stutter_events": 0, "audio_underruns": 0,
                "av_sync_drift_max_ms": 12, "decoder_path": "hardware", "cpu_utilization_pct": 35,
                "gpu_utilization_pct": 45, "peak_ram_mb": 350, "peak_cpu_temp_c": 75,
                "thermal_throttle_events": 0,
            },
            "thermal": {"ambient_temp_c": 24, "idle_cpu_temp_c": 42, "video_peak_cpu_temp_c": 75, "mixed_workload_peak_cpu_temp_c": 80, "thermal_throttle_events": 0, "unsafe_shutdowns": 0},
            "audio": {"output_latency_ms": 40, "underruns": 0, "capture_tested": True},
            "network": {"ethernet_link_mbps": 1000, "wifi_link_mbps": 0, "throughput_mbps": 100, "packet_loss_pct": 0, "rtt_p95_ms": 10},
            "functional_matrix": functional,
        },
    }


class G560BenchmarkFailClosedTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-g560-report-")
        self.addCleanup(self.temp.cleanup)
        self.report_dir = Path(self.temp.name)
        self.input_path = self.report_dir / "measurements.json"
        self.output_path = self.report_dir / "summary.json"
        self.report = make_report(self.report_dir)
        self.write_report()

    def write_report(self):
        self.input_path.write_text(json.dumps(self.report, indent=2), encoding="utf-8")

    def run_report(self, input_path=None):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return benchmark.generate_report(self.output_path, input_path or self.input_path)

    def test_complete_current_hashed_report_only_passes_targets_not_certification(self):
        normalized, checks = benchmark.validate_measurement_file(self.input_path)
        self.assertEqual(normalized["run"]["test_asset"]["fps"], 60)
        self.assertTrue(all(item["passed"] for item in checks))
        self.assertEqual(self.run_report(), 0)
        summary = json.loads(self.output_path.read_text(encoding="utf-8"))
        self.assertEqual(summary["status"], "TARGETS_PASS_NOT_CERTIFIED")
        self.assertEqual(summary["hardware_certification"], "NOT_CERTIFIED")
        self.assertIsNone(summary.get("subsystem_certification_status"))

    def test_no_report_emits_no_sample_measurements_and_is_not_certified(self):
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(benchmark.generate_report(self.output_path), 0)
        summary = json.loads(self.output_path.read_text(encoding="utf-8"))
        self.assertEqual(summary["status"], "NOT_RUN")
        self.assertIsNone(summary["observations"])
        self.assertEqual(summary["checks"], [])
        self.assertEqual(summary["hardware_certification"], "NOT_CERTIFIED")

    def test_partial_synthetic_measurement_is_rejected_without_defaults(self):
        self.input_path.write_text(json.dumps({"memory_measurements": {"total_idle_ram_mb": 150}}), encoding="utf-8")
        self.assertEqual(self.run_report(), 2)
        summary = json.loads(self.output_path.read_text(encoding="utf-8"))
        self.assertEqual(summary["status"], "INCOMPLETE_EVIDENCE")
        self.assertIsNone(summary["observations"])
        self.assertEqual(summary["checks"], [])
        self.assertIn("missing fields", summary["overall_readiness"])

    def test_missing_required_raw_artifact_kind_is_rejected(self):
        self.report["artifacts"] = [item for item in self.report["artifacts"] if item["kind"] != "device-inventory"]
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("missing required raw evidence kinds", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_tampered_raw_artifact_is_rejected(self):
        (self.report_dir / "video-log.bin").write_bytes(b"tampered after measurement")
        self.assertEqual(self.run_report(), 2)
        self.assertIn("SHA-256 mismatch", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_artifact_path_traversal_is_rejected(self):
        self.report["artifacts"][0]["path"] = "../outside.bin"
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("relative path", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_stale_commit_and_source_tree_are_rejected(self):
        self.report["build"]["commit_sha"] = "0" * 40
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("stale report commit", json.loads(self.output_path.read_text())["overall_readiness"])
        self.report = make_report(self.report_dir)
        self.report["build"]["source_tree_sha256"] = "f" * 64
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("stale report source tree", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_missing_nested_metric_is_rejected_not_filled_from_defaults(self):
        del self.report["measurements"]["video"]["frames_dropped"]
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("missing fields: frames_dropped", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_numeric_string_boolean_nan_and_unknown_variant_are_rejected(self):
        mutations = [
            ("measurements", "memory", "whole_system_idle_used_mb", "150"),
            ("measurements", "memory", "whole_system_idle_used_mb", True),
            ("measurements", "video", "av_sync_drift_max_ms", float("nan")),
        ]
        for section, parent, key, value in mutations:
            with self.subTest(section=section, key=key, value=value):
                self.report = make_report(self.report_dir)
                self.report[section][parent][key] = value
                self.write_report()
                self.assertEqual(self.run_report(), 2)
        self.report = make_report(self.report_dir)
        self.report["device"]["variant"] = "unknown"
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("unknown is not evidence", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_qemu_or_host_measurements_cannot_be_mislabelled_as_physical(self):
        self.report["run"]["test_mode"] = "qemu"
        self.write_report()
        self.assertEqual(self.run_report(), 2)
        self.assertIn("physical_g560", json.loads(self.output_path.read_text())["overall_readiness"])

    def test_30_fps_fails_the_requested_1080p60_target(self):
        video = self.report["measurements"]["video"]
        video["fps"] = 30
        video["frames_expected"] = 108000
        video["frames_presented"] = 108000
        self.write_report()
        self.assertEqual(self.run_report(), 1)
        summary = json.loads(self.output_path.read_text(encoding="utf-8"))
        self.assertEqual(summary["status"], "TARGETS_FAIL")
        self.assertEqual(summary["hardware_certification"], "NOT_CERTIFIED")
        failed = {item["check"] for item in summary["checks"] if not item["passed"]}
        self.assertIn("video test asset matches requested mode", failed)
        self.assertIn("expected frames", failed)

    def test_dropped_video_frames_fail_the_1080p60_target(self):
        self.report["measurements"]["video"]["frames_dropped"] = 1
        self.write_report()
        self.assertEqual(self.run_report(), 1)
        summary = json.loads(self.output_path.read_text(encoding="utf-8"))
        self.assertEqual(summary["status"], "TARGETS_FAIL")
        self.assertEqual(summary["hardware_certification"], "NOT_CERTIFIED")
        failed = {item["check"] for item in summary["checks"] if not item["passed"]}
        self.assertIn("dropped video frames", failed)


if __name__ == "__main__":
    unittest.main(verbosity=2)
