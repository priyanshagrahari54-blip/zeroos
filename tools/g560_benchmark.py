#!/usr/bin/env python3
"""Fail-closed Lenovo G560 benchmark report validator and target checker.

No measurements are fabricated or filled from examples. A complete, current,
artifact-hashed report can demonstrate that declared targets were met, but this
host tool cannot authenticate the collector or award hardware certification.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from datetime import datetime
from pathlib import Path
from typing import Any

from evidence_common import (
    ROOT,
    EvidenceError,
    current_commit,
    is_commit_sha,
    is_sha256,
    sha256_file,
    source_tree_sha256,
)

SCHEMA_VERSION = 1
REPORT_TYPE = "zeroos-g560-measurements"
PROTOCOL_VERSION = "ZEROOS-G560-2GB-1080P60-v1"

# Targets are product requirements, not evidence that a device can achieve them.
TARGETS: dict[str, Any] = {
    "profile": "Lenovo G560 exact variant with 2048 MiB installed RAM",
    "memory": {
        "whole_system_idle_used_mb": "100-200 decimal MB",
        "normal_desktop_used_mb": "150-250 decimal MB",
        "ui_private_working_set_mb": "0-50 decimal MB",
    },
    "boot": {"kernel_to_interactive_desktop_s": "6-12 seconds"},
    "idle_render": {
        "static_desktop_generated_fps": "0 FPS while the desktop is unchanged",
        "unnecessary_ui_polling_events": 0,
    },
    "video": {
        "codec": "H.264/AVC",
        "source": "1920x1080 at 60 FPS",
        "sustained_duration_seconds": ">=3600",
        "frames_dropped": 0,
        "stutter_events": 0,
        "audio_underruns": 0,
        "maximum_av_sync_drift_ms": "<=40",
    },
    "hardware_matrix": "all required tests PASS; optional absent devices explicitly NOT_PRESENT",
}

TOP_KEYS = {
    "schema_version", "report_type", "run", "device", "build", "artifacts", "measurements"
}
RUN_KEYS = {"run_id", "test_mode", "protocol_version", "measured_at_utc", "operator_id", "test_asset"}
ASSET_KEYS = {
    "sha256", "codec", "profile", "level", "bit_depth", "chroma_subsampling",
    "width_px", "height_px", "fps", "bitrate_kbps",
}
DEVICE_KEYS = {
    "manufacturer", "family", "variant", "cpu", "chipset", "memory", "gpus",
    "display", "storage", "firmware", "devices",
}
CPU_KEYS = {"model", "cores", "threads", "microcode", "base_clock_mhz"}
CHIPSET_KEYS = {"vendor", "model"}
MEMORY_DEVICE_KEYS = {"installed_mib", "type", "speed_mhz", "channels"}
GPU_KEYS = {"vendor", "model", "pci_id", "driver", "driver_version", "decode_profiles"}
DISPLAY_KEYS = {"model", "native_width_px", "native_height_px", "refresh_hz", "connection"}
STORAGE_KEYS = {"model", "bus", "medium_type", "capacity_gib", "rotational_rpm", "firmware"}
FIRMWARE_KEYS = {"vendor", "version", "boot_mode", "secure_boot"}
DEVICE_INVENTORY_KEYS = {
    "ethernet", "wifi", "bluetooth", "audio", "microphone", "touchpad",
    "webcam", "optical_drive", "acpi_thermal", "battery", "usb",
}
PRESENT_DEVICE_KEYS = {"state", "model", "driver", "driver_version"}
BUILD_KEYS = {
    "commit_sha", "source_tree_sha256", "kernel_elf_sha256", "iso_sha256",
    "build_revision", "build_flags",
}
ARTIFACT_KINDS = {"boot-log", "system-metrics", "video-log", "device-inventory", "test-media"}
ARTIFACT_KEYS = {"kind", "path", "sha256"}
MEASUREMENT_KEYS = {
    "memory", "boot", "idle_render", "compositor", "storage", "video",
    "thermal", "audio", "network", "functional_matrix",
}
SECTION_KEYS = {
    "memory": {"whole_system_idle_used_mb", "normal_desktop_used_mb", "ui_private_working_set_mb"},
    "boot": {"kernel_to_interactive_desktop_s"},
    "idle_render": {
        "static_desktop_generated_fps", "unnecessary_ui_polling_events",
        "idle_cpu_utilization_pct", "idle_gpu_utilization_pct", "wakeups_per_minute",
    },
    "compositor": {
        "refresh_hz", "presented_fps", "frame_time_p95_ms", "frame_time_p99_ms",
        "pixels_written_per_frame_avg", "dropped_frames",
    },
    "storage": {
        "sequential_read_mb_s", "random_4k_read_mb_s", "foreground_io_p95_ms",
        "background_io_p95_ms", "task_switch_p95_ms", "app_wake_p95_ms",
    },
    "video": {
        "source_asset_sha256", "codec", "profile", "level", "width_px", "height_px",
        "fps", "bitrate_kbps", "duration_seconds", "frames_expected",
        "frames_presented", "frames_dropped", "stutter_events", "audio_underruns",
        "av_sync_drift_max_ms", "decoder_path", "cpu_utilization_pct",
        "gpu_utilization_pct", "peak_ram_mb", "peak_cpu_temp_c",
        "thermal_throttle_events",
    },
    "thermal": {
        "ambient_temp_c", "idle_cpu_temp_c", "video_peak_cpu_temp_c",
        "mixed_workload_peak_cpu_temp_c", "thermal_throttle_events",
        "unsafe_shutdowns",
    },
    "audio": {"output_latency_ms", "underruns", "capture_tested"},
    "network": {
        "ethernet_link_mbps", "wifi_link_mbps", "throughput_mbps",
        "packet_loss_pct", "rtt_p95_ms",
    },
    "functional_matrix": {
        "boot", "display_input", "storage_read_write", "ethernet", "wifi",
        "audio_output", "audio_capture", "bluetooth", "webcam", "optical_drive",
        "battery", "usb", "sleep_resume", "shutdown_reboot", "update_rollback",
        "recovery", "security_isolation", "thermal_safety",
    },
}
OPTIONAL_DEVICE_TESTS = {"wifi", "bluetooth", "webcam", "optical_drive", "battery"}
DEVICE_TO_TEST = {
    "ethernet": "ethernet",
    "wifi": "wifi",
    "bluetooth": "bluetooth",
    "audio": "audio_output",
    "microphone": "audio_capture",
    "touchpad": "display_input",
    "webcam": "webcam",
    "optical_drive": "optical_drive",
    "acpi_thermal": "thermal_safety",
    "battery": "battery",
    "usb": "usb",
}
SHA_RE = re.compile(r"^[0-9a-f]{64}$")
PCI_ID_RE = re.compile(r"^[0-9a-fA-F]{4}:[0-9a-fA-F]{4}$")


def _object(value: Any, required: set[str], name: str) -> dict[str, Any]:
    if not isinstance(value, dict):
        raise EvidenceError(f"{name} must be a JSON object")
    actual = set(value)
    missing = sorted(required - actual)
    extra = sorted(actual - required)
    if missing or extra:
        parts = []
        if missing:
            parts.append("missing fields: " + ", ".join(missing))
        if extra:
            parts.append("unknown fields: " + ", ".join(extra))
        raise EvidenceError(f"{name}: " + "; ".join(parts))
    return value


def _text(value: Any, name: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise EvidenceError(f"{name} must be a non-empty string")
    result = value.strip()
    if result.casefold() in {"unknown", "tbd", "n/a", "not known", "unspecified"}:
        raise EvidenceError(f"{name} must record the observed value; unknown is not evidence")
    return result


def _number(value: Any, name: str, *, maximum: float | None = None) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise EvidenceError(f"{name} must be a JSON number; booleans/strings are rejected")
    result = float(value)
    if not math.isfinite(result) or result < 0:
        raise EvidenceError(f"{name} must be a finite, non-negative number")
    if maximum is not None and result > maximum:
        raise EvidenceError(f"{name} must be <= {maximum:g}")
    return result


def _integer(value: Any, name: str, *, minimum: int = 0) -> int:
    number = _number(value, name)
    if not number.is_integer() or number < minimum:
        raise EvidenceError(f"{name} must be an integer >= {minimum}")
    return int(number)


def _timestamp(value: Any, name: str) -> str:
    result = _text(value, name)
    try:
        parsed = datetime.fromisoformat(result.replace("Z", "+00:00"))
    except ValueError as exc:
        raise EvidenceError(f"{name} must be an ISO-8601 timestamp") from exc
    if parsed.tzinfo is None:
        raise EvidenceError(f"{name} must include a timezone")
    return result


def _percent(value: Any, name: str) -> float:
    return _number(value, name, maximum=100.0)


def _check_device_record(value: Any, name: str) -> dict[str, Any]:
    item = _object(value, PRESENT_DEVICE_KEYS, name)
    state = _text(item["state"], f"{name}.state")
    if state == "not_present":
        if any(item[key] is not None for key in ("model", "driver", "driver_version")):
            raise EvidenceError(f"{name}: absent hardware must use null model/driver/version")
        return {"state": state, "model": None, "driver": None, "driver_version": None}
    if state != "present":
        raise EvidenceError(f"{name}.state must be present or not_present")
    return {
        "state": state,
        "model": _text(item["model"], f"{name}.model"),
        "driver": _text(item["driver"], f"{name}.driver"),
        "driver_version": _text(item["driver_version"], f"{name}.driver_version"),
    }


def _validate_run(value: Any) -> dict[str, Any]:
    run = _object(value, RUN_KEYS, "run")
    test_mode = _text(run["test_mode"], "run.test_mode")
    if test_mode != "physical_g560":
        raise EvidenceError("run.test_mode must be physical_g560; host and QEMU evidence are separate")
    protocol = _text(run["protocol_version"], "run.protocol_version")
    if protocol != PROTOCOL_VERSION:
        raise EvidenceError(f"run.protocol_version must be {PROTOCOL_VERSION}")
    asset = _object(run["test_asset"], ASSET_KEYS, "run.test_asset")
    digest = _text(asset["sha256"], "run.test_asset.sha256").lower()
    if not SHA_RE.fullmatch(digest):
        raise EvidenceError("run.test_asset.sha256 must be a SHA-256 digest")
    codec = _text(asset["codec"], "run.test_asset.codec")
    if codec.casefold() not in {"h.264/avc", "h264/avc", "h.264", "avc"}:
        raise EvidenceError("run.test_asset.codec must be H.264/AVC")
    clean_asset = {
        "sha256": digest,
        "codec": "H.264/AVC",
        "profile": _text(asset["profile"], "run.test_asset.profile"),
        "level": _text(asset["level"], "run.test_asset.level"),
        "bit_depth": _integer(asset["bit_depth"], "run.test_asset.bit_depth", minimum=1),
        "chroma_subsampling": _text(asset["chroma_subsampling"], "run.test_asset.chroma_subsampling"),
        "width_px": _integer(asset["width_px"], "run.test_asset.width_px", minimum=1),
        "height_px": _integer(asset["height_px"], "run.test_asset.height_px", minimum=1),
        "fps": _integer(asset["fps"], "run.test_asset.fps", minimum=1),
        "bitrate_kbps": _integer(asset["bitrate_kbps"], "run.test_asset.bitrate_kbps", minimum=1),
    }
    if clean_asset["width_px"] != 1920 or clean_asset["height_px"] != 1080 or clean_asset["fps"] != 60:
        raise EvidenceError("run.test_asset must be exactly 1920x1080 at 60 FPS")
    return {
        "run_id": _text(run["run_id"], "run.run_id"),
        "test_mode": test_mode,
        "protocol_version": protocol,
        "measured_at_utc": _timestamp(run["measured_at_utc"], "run.measured_at_utc"),
        "operator_id": _text(run["operator_id"], "run.operator_id"),
        "test_asset": clean_asset,
    }


def _validate_device(value: Any) -> dict[str, Any]:
    device = _object(value, DEVICE_KEYS, "device")
    if _text(device["manufacturer"], "device.manufacturer").casefold() != "lenovo":
        raise EvidenceError("device.manufacturer must be Lenovo")
    if _text(device["family"], "device.family").casefold() != "g560":
        raise EvidenceError("device.family must be G560")
    variant = _text(device["variant"], "device.variant")
    cpu = _object(device["cpu"], CPU_KEYS, "device.cpu")
    cpu_out = {
        "model": _text(cpu["model"], "device.cpu.model"),
        "cores": _integer(cpu["cores"], "device.cpu.cores", minimum=1),
        "threads": _integer(cpu["threads"], "device.cpu.threads", minimum=1),
        "microcode": _text(cpu["microcode"], "device.cpu.microcode"),
        "base_clock_mhz": _integer(cpu["base_clock_mhz"], "device.cpu.base_clock_mhz", minimum=1),
    }
    if cpu_out["threads"] < cpu_out["cores"]:
        raise EvidenceError("device.cpu.threads cannot be fewer than cores")
    chipset = _object(device["chipset"], CHIPSET_KEYS, "device.chipset")
    memory = _object(device["memory"], MEMORY_DEVICE_KEYS, "device.memory")
    memory_out = {
        "installed_mib": _integer(memory["installed_mib"], "device.memory.installed_mib", minimum=1),
        "type": _text(memory["type"], "device.memory.type"),
        "speed_mhz": _integer(memory["speed_mhz"], "device.memory.speed_mhz", minimum=1),
        "channels": _text(memory["channels"], "device.memory.channels"),
    }
    if memory_out["installed_mib"] != 2048:
        raise EvidenceError("this versioned benchmark protocol is for the 2048-MiB G560 profile")

    gpu_values = device["gpus"]
    if not isinstance(gpu_values, list) or not gpu_values:
        raise EvidenceError("device.gpus must inventory every detected GPU")
    gpus = []
    for index, value in enumerate(gpu_values):
        name = f"device.gpus[{index}]"
        gpu = _object(value, GPU_KEYS, name)
        pci_id = _text(gpu["pci_id"], f"{name}.pci_id")
        if not PCI_ID_RE.fullmatch(pci_id):
            raise EvidenceError(f"{name}.pci_id must use vendor:device hexadecimal notation")
        profiles = gpu["decode_profiles"]
        if not isinstance(profiles, list) or any(not isinstance(p, str) or not p.strip() for p in profiles):
            raise EvidenceError(f"{name}.decode_profiles must be an array of detected codec profiles (empty is allowed)")
        gpus.append({
            "vendor": _text(gpu["vendor"], f"{name}.vendor"),
            "model": _text(gpu["model"], f"{name}.model"),
            "pci_id": pci_id.lower(),
            "driver": _text(gpu["driver"], f"{name}.driver"),
            "driver_version": _text(gpu["driver_version"], f"{name}.driver_version"),
            "decode_profiles": [p.strip() for p in profiles],
        })
    display = _object(device["display"], DISPLAY_KEYS, "device.display")
    display_out = {
        "model": _text(display["model"], "device.display.model"),
        "native_width_px": _integer(display["native_width_px"], "device.display.native_width_px", minimum=1),
        "native_height_px": _integer(display["native_height_px"], "device.display.native_height_px", minimum=1),
        "refresh_hz": _number(display["refresh_hz"], "device.display.refresh_hz"),
        "connection": _text(display["connection"], "device.display.connection"),
    }
    storage_values = device["storage"]
    if not isinstance(storage_values, list) or not storage_values:
        raise EvidenceError("device.storage must inventory every storage device")
    storage_out = []
    for index, value in enumerate(storage_values):
        name = f"device.storage[{index}]"
        storage = _object(value, STORAGE_KEYS, name)
        medium = _text(storage["medium_type"], f"{name}.medium_type").upper()
        if medium not in {"HDD", "SSD", "OPTICAL", "FLASH"}:
            raise EvidenceError(f"{name}.medium_type must be HDD, SSD, OPTICAL, or FLASH")
        rpm = _integer(storage["rotational_rpm"], f"{name}.rotational_rpm")
        if medium == "HDD" and rpm == 0:
            raise EvidenceError(f"{name}: HDD rotational speed must be recorded")
        if medium != "HDD" and rpm != 0:
            raise EvidenceError(f"{name}: non-HDD rotational_rpm must be 0")
        storage_out.append({
            "model": _text(storage["model"], f"{name}.model"),
            "bus": _text(storage["bus"], f"{name}.bus"),
            "medium_type": medium,
            "capacity_gib": _number(storage["capacity_gib"], f"{name}.capacity_gib"),
            "rotational_rpm": rpm,
            "firmware": _text(storage["firmware"], f"{name}.firmware"),
        })
    firmware = _object(device["firmware"], FIRMWARE_KEYS, "device.firmware")
    secure_boot = firmware["secure_boot"]
    if not isinstance(secure_boot, bool):
        raise EvidenceError("device.firmware.secure_boot must be a JSON boolean")
    inventory = _object(device["devices"], DEVICE_INVENTORY_KEYS, "device.devices")
    devices = {
        name: _check_device_record(inventory[name], f"device.devices.{name}")
        for name in sorted(DEVICE_INVENTORY_KEYS)
    }
    return {
        "manufacturer": "Lenovo",
        "family": "G560",
        "variant": variant,
        "cpu": cpu_out,
        "chipset": {
            "vendor": _text(chipset["vendor"], "device.chipset.vendor"),
            "model": _text(chipset["model"], "device.chipset.model"),
        },
        "memory": memory_out,
        "gpus": gpus,
        "display": display_out,
        "storage": storage_out,
        "firmware": {
            "vendor": _text(firmware["vendor"], "device.firmware.vendor"),
            "version": _text(firmware["version"], "device.firmware.version"),
            "boot_mode": _text(firmware["boot_mode"], "device.firmware.boot_mode"),
            "secure_boot": secure_boot,
        },
        "devices": devices,
    }


def _validate_build(value: Any, expected_commit: str, expected_tree_hash: str) -> dict[str, str]:
    build = _object(value, BUILD_KEYS, "build")
    commit = _text(build["commit_sha"], "build.commit_sha").lower()
    if not is_commit_sha(commit):
        raise EvidenceError("build.commit_sha must be a full 40-character Git SHA")
    if commit != expected_commit:
        raise EvidenceError(f"stale report commit: {commit} != current {expected_commit}")
    tree_hash = _text(build["source_tree_sha256"], "build.source_tree_sha256").lower()
    if not SHA_RE.fullmatch(tree_hash):
        raise EvidenceError("build.source_tree_sha256 must be a SHA-256 digest")
    if tree_hash != expected_tree_hash:
        raise EvidenceError("stale report source tree: source_tree_sha256 does not match the current working tree")
    result: dict[str, str] = {"commit_sha": commit, "source_tree_sha256": tree_hash}
    for key in ("kernel_elf_sha256", "iso_sha256"):
        digest = _text(build[key], f"build.{key}").lower()
        if not SHA_RE.fullmatch(digest):
            raise EvidenceError(f"build.{key} must be a SHA-256 digest")
        result[key] = digest
    result["build_revision"] = _text(build["build_revision"], "build.build_revision")
    if not result["build_revision"].startswith(commit[:7]):
        raise EvidenceError("build.build_revision does not identify build.commit_sha")
    suffix = result["build_revision"][7:]
    if suffix not in {"", "-dirty"}:
        raise EvidenceError("build.build_revision has an unexpected revision suffix")
    result["build_flags"] = _text(build["build_flags"], "build.build_flags")
    return result


def _validate_artifacts(value: Any, report_dir: Path, test_asset_hash: str) -> list[dict[str, str]]:
    if not isinstance(value, list):
        raise EvidenceError("artifacts must be an array of raw, hashed evidence files")
    seen: dict[str, str] = {}
    clean = []
    base = report_dir.resolve()
    for index, value in enumerate(value):
        name = f"artifacts[{index}]"
        item = _object(value, ARTIFACT_KEYS, name)
        kind = _text(item["kind"], f"{name}.kind")
        if kind not in ARTIFACT_KINDS:
            raise EvidenceError(f"{name}.kind must be one of: {', '.join(sorted(ARTIFACT_KINDS))}")
        if kind in seen:
            raise EvidenceError(f"duplicate raw artifact kind: {kind}")
        relative = _text(item["path"], f"{name}.path")
        rel_path = Path(relative)
        if rel_path.is_absolute() or ".." in rel_path.parts:
            raise EvidenceError(f"{name}.path must be a relative path under the report directory")
        artifact_path = (base / rel_path).resolve()
        try:
            artifact_path.relative_to(base)
        except ValueError as exc:
            raise EvidenceError(f"{name}.path escapes the report directory") from exc
        if not artifact_path.is_file():
            raise EvidenceError(f"raw evidence file is missing: {relative}")
        expected = _text(item["sha256"], f"{name}.sha256").lower()
        if not SHA_RE.fullmatch(expected):
            raise EvidenceError(f"{name}.sha256 must be a SHA-256 digest")
        actual = sha256_file(artifact_path)
        if actual != expected:
            raise EvidenceError(f"SHA-256 mismatch for raw evidence file: {relative}")
        seen[kind] = actual
        clean.append({"kind": kind, "path": relative, "sha256": actual})
    missing = sorted(ARTIFACT_KINDS - set(seen))
    if missing:
        raise EvidenceError("missing required raw evidence kinds: " + ", ".join(missing))
    if seen.get("test-media") != test_asset_hash:
        raise EvidenceError("test-media artifact hash must match run.test_asset.sha256")
    return clean


def _validate_measurements(value: Any, run: dict[str, Any], device: dict[str, Any]) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    measurements = _object(value, MEASUREMENT_KEYS, "measurements")
    clean: dict[str, Any] = {}
    for section, required in SECTION_KEYS.items():
        clean[section] = dict(_object(measurements[section], required, f"measurements.{section}"))

    numeric_fields: dict[str, set[str]] = {
        "memory": SECTION_KEYS["memory"],
        "boot": SECTION_KEYS["boot"],
        "idle_render": SECTION_KEYS["idle_render"],
        "compositor": SECTION_KEYS["compositor"],
        "storage": SECTION_KEYS["storage"],
        "thermal": {
            "ambient_temp_c", "idle_cpu_temp_c", "video_peak_cpu_temp_c",
            "mixed_workload_peak_cpu_temp_c",
        },
        "audio": {"output_latency_ms", "underruns"},
        "network": SECTION_KEYS["network"],
    }
    integer_fields: dict[str, set[str]] = {
        "idle_render": {"unnecessary_ui_polling_events", "wakeups_per_minute"},
        "compositor": {"dropped_frames"},
        "thermal": {"thermal_throttle_events", "unsafe_shutdowns"},
        "audio": {"underruns"},
    }
    for section, fields in numeric_fields.items():
        for field in fields | integer_fields.get(section, set()):
            if field in integer_fields.get(section, set()):
                clean[section][field] = _integer(clean[section][field], f"measurements.{section}.{field}")
            elif field.endswith("_pct") or field in {"packet_loss_pct"}:
                clean[section][field] = _percent(clean[section][field], f"measurements.{section}.{field}")
            else:
                clean[section][field] = _number(clean[section][field], f"measurements.{section}.{field}")
    for field in {"refresh_hz", "presented_fps"}:
        clean["compositor"][field] = _number(clean["compositor"][field], f"measurements.compositor.{field}")
    clean["compositor"]["pixels_written_per_frame_avg"] = _number(
        clean["compositor"]["pixels_written_per_frame_avg"],
        "measurements.compositor.pixels_written_per_frame_avg",
    )

    video = clean["video"]
    asset = run["test_asset"]
    digest = _text(video["source_asset_sha256"], "measurements.video.source_asset_sha256").lower()
    if not SHA_RE.fullmatch(digest) or digest != asset["sha256"]:
        raise EvidenceError("measurements.video.source_asset_sha256 must match the hashed test media")
    video["codec"] = _text(video["codec"], "measurements.video.codec")
    video["profile"] = _text(video["profile"], "measurements.video.profile")
    video["level"] = _text(video["level"], "measurements.video.level")
    video["decoder_path"] = _text(video["decoder_path"], "measurements.video.decoder_path")
    if video["decoder_path"] not in {"hardware", "software"}:
        raise EvidenceError("measurements.video.decoder_path must be hardware or software")
    video_ints = {
        "width_px", "height_px", "fps", "bitrate_kbps", "duration_seconds",
        "frames_expected", "frames_presented", "frames_dropped", "stutter_events",
        "audio_underruns", "thermal_throttle_events",
    }
    video_numbers = {
        "av_sync_drift_max_ms", "cpu_utilization_pct", "gpu_utilization_pct",
        "peak_ram_mb", "peak_cpu_temp_c",
    }
    for field in video_ints:
        video[field] = _integer(video[field], f"measurements.video.{field}")
    for field in video_numbers:
        video[field] = _percent(video[field], f"measurements.video.{field}") if field.endswith("_pct") else _number(video[field], f"measurements.video.{field}")

    if not isinstance(clean["audio"]["capture_tested"], bool):
        raise EvidenceError("measurements.audio.capture_tested must be a JSON boolean")
    if clean["functional_matrix"]["audio_capture"] == "PASS" and not clean["audio"]["capture_tested"]:
        raise EvidenceError("audio_capture cannot PASS when capture_tested is false")
    matrix = clean["functional_matrix"]
    for name, status in matrix.items():
        if not isinstance(status, str) or status not in {"PASS", "FAIL", "NOT_PRESENT", "NOT_TESTED"}:
            raise EvidenceError(f"measurements.functional_matrix.{name} has an invalid state")
    for device_name, test_name in DEVICE_TO_TEST.items():
        physical_state = device["devices"][device_name]["state"]
        test_state = matrix[test_name]
        if physical_state == "not_present" and test_name in OPTIONAL_DEVICE_TESTS:
            if test_state != "NOT_PRESENT":
                raise EvidenceError(f"{device_name} is absent but functional_matrix.{test_name} is not NOT_PRESENT")
        elif physical_state == "not_present" and test_state != "NOT_PRESENT":
            raise EvidenceError(f"{device_name} is absent but functional_matrix.{test_name} is not NOT_PRESENT")
        elif physical_state == "present" and test_state == "NOT_PRESENT":
            raise EvidenceError(f"{device_name} is present but functional_matrix.{test_name} says NOT_PRESENT")

    checks = evaluate_targets(clean, run)
    return clean, checks


def evaluate_targets(measurements: dict[str, Any], run: dict[str, Any]) -> list[dict[str, Any]]:
    memory = measurements["memory"]
    boot = measurements["boot"]
    idle = measurements["idle_render"]
    video = measurements["video"]
    asset = run["test_asset"]
    matrix = measurements["functional_matrix"]
    expected_frames = video["duration_seconds"] * 60
    checks: list[tuple[str, bool, str, Any]] = [
        ("whole-system idle RAM", 100 <= memory["whole_system_idle_used_mb"] <= 200, "100-200 decimal MB", memory["whole_system_idle_used_mb"]),
        ("normal desktop RAM", 150 <= memory["normal_desktop_used_mb"] <= 250, "150-250 decimal MB", memory["normal_desktop_used_mb"]),
        ("UI private working set", memory["ui_private_working_set_mb"] <= 50, "<=50 decimal MB", memory["ui_private_working_set_mb"]),
        ("kernel to interactive desktop", 6 <= boot["kernel_to_interactive_desktop_s"] <= 12, "6-12 seconds", boot["kernel_to_interactive_desktop_s"]),
        ("unchanged desktop rendering", idle["static_desktop_generated_fps"] == 0, "0 generated FPS", idle["static_desktop_generated_fps"]),
        ("unnecessary UI polling", idle["unnecessary_ui_polling_events"] == 0, "0 events", idle["unnecessary_ui_polling_events"]),
        ("video test codec", video["codec"].casefold() in {"h.264/avc", "h264/avc", "h.264", "avc"}, "H.264/AVC", video["codec"]),
        ("video test asset matches requested mode", asset["width_px"] == 1920 and asset["height_px"] == 1080 and asset["fps"] == 60 and video["width_px"] == 1920 and video["height_px"] == 1080 and video["fps"] == 60, "1920x1080 at 60 FPS", f"{video['width_px']}x{video['height_px']} at {video['fps']} FPS"),
        ("video profile/bitrate match hashed test asset", video["profile"] == asset["profile"] and video["level"] == asset["level"] and video["bitrate_kbps"] == asset["bitrate_kbps"], "measured profile, level, and bitrate match run.test_asset", f"{video['profile']}@{video['level']} {video['bitrate_kbps']} kbps"),
        ("sustained 1080p60 duration", video["duration_seconds"] >= 3600, ">=3600 seconds", video["duration_seconds"]),
        ("expected frames", video["frames_expected"] == expected_frames, f"duration x 60 = {expected_frames}", video["frames_expected"]),
        ("presented frames", video["frames_presented"] >= expected_frames, f">={expected_frames}", video["frames_presented"]),
        ("dropped video frames", video["frames_dropped"] == 0, "0", video["frames_dropped"]),
        ("video stutter events", video["stutter_events"] == 0, "0", video["stutter_events"]),
        ("video audio underruns", video["audio_underruns"] == 0, "0", video["audio_underruns"]),
        ("A/V synchronization drift", video["av_sync_drift_max_ms"] <= 40, "<=40 ms", video["av_sync_drift_max_ms"]),
        ("compositor dropped frames", measurements["compositor"]["dropped_frames"] == 0, "0", measurements["compositor"]["dropped_frames"]),
        ("thermal safety test", measurements["thermal"]["unsafe_shutdowns"] == 0, "0 unsafe shutdowns", measurements["thermal"]["unsafe_shutdowns"]),
        ("audio subsystem", matrix["audio_output"] == "PASS" and measurements["audio"]["underruns"] == 0, "PASS with 0 underruns", matrix["audio_output"]),
    ]
    for name in sorted(matrix):
        status = matrix[name]
        allowed_absent = name in OPTIONAL_DEVICE_TESTS and status == "NOT_PRESENT"
        checks.append((
            f"functional matrix: {name}",
            status == "PASS" or allowed_absent,
            "PASS or explicitly absent optional device" if name in OPTIONAL_DEVICE_TESTS else "PASS",
            status,
        ))
    return [
        {"check": name, "passed": bool(passed), "target": target, "observed": observed}
        for name, passed, target, observed in checks
    ]


def validate_measurement_file(
    path: Path,
    expected_commit: str | None = None,
    expected_tree_hash: str | None = None,
) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    """Read and validate one complete physical-G560 measurements document."""
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise EvidenceError(f"cannot read valid measurement JSON: {exc}") from exc
    report = _object(raw, TOP_KEYS, "measurement report")
    version = report["schema_version"]
    if isinstance(version, bool) or not isinstance(version, int) or version != SCHEMA_VERSION:
        raise EvidenceError(f"schema_version must be integer {SCHEMA_VERSION}")
    if report["report_type"] != REPORT_TYPE:
        raise EvidenceError(f"report_type must be {REPORT_TYPE}")
    run = _validate_run(report["run"])
    device = _validate_device(report["device"])
    expected_commit = expected_commit or current_commit()
    expected_tree_hash = expected_tree_hash or source_tree_sha256()
    build = _validate_build(report["build"], expected_commit, expected_tree_hash)
    artifacts = _validate_artifacts(report["artifacts"], path.resolve().parent, run["test_asset"]["sha256"])
    measurements, checks = _validate_measurements(report["measurements"], run, device)
    normalized = {
        "schema_version": SCHEMA_VERSION,
        "report_type": REPORT_TYPE,
        "run": run,
        "device": device,
        "build": build,
        "artifacts": artifacts,
        "measurements": measurements,
    }
    return normalized, checks


def _base_summary() -> dict[str, Any]:
    return {
        "schema_version": SCHEMA_VERSION,
        "report_type": "zeroos-g560-benchmark-summary",
        "target_profile": "Lenovo G560 exact variant, 2048 MiB RAM",
        "status": "NOT_RUN",
        "measurement_provenance": "not_provided",
        "target_requirements": TARGETS,
        "observations": None,
        "checks": [],
        "hardware_certification": "NOT_CERTIFIED",
        "overall_readiness": "NOT CERTIFIED: no physical G560 measurement report was supplied",
        "certification_note": (
            "Host-side validation checks schema, current source binding, artifact hashes, and target arithmetic only. "
            "Collector identity and physical test execution are not authenticated."
        ),
    }


def generate_report(output_path: Path, measurements_path: Path | None = None) -> int:
    output_path.parent.mkdir(parents=True, exist_ok=True)
    if measurements_path is None:
        report = _base_summary()
        output_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(f"ZEROOS G560 report written to: {output_path}")
        print("measurement provenance: NOT PROVIDED")
        print(report["overall_readiness"])
        return 0
    try:
        observations, checks = validate_measurement_file(measurements_path)
    except EvidenceError as exc:
        report = _base_summary()
        report["status"] = "INCOMPLETE_EVIDENCE"
        report["measurement_provenance"] = "rejected"
        report["overall_readiness"] = "INPUT REJECTED: " + str(exc)
        output_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(report["overall_readiness"], file=sys.stderr)
        return 2

    passed = all(check["passed"] for check in checks)
    report = {
        **_base_summary(),
        "status": "TARGETS_PASS_NOT_CERTIFIED" if passed else "TARGETS_FAIL",
        "measurement_provenance": "structure_source_binding_and_file_hashes_checked_collector_unverified",
        "observations": observations,
        "checks": checks,
        "overall_readiness": (
            "TARGETS PASS; NOT CERTIFIED: physical collection and release sign-off are unverified"
            if passed else "TARGETS FAIL: one or more measured targets or required functional checks failed"
        ),
    }
    output_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"ZEROOS G560 report written to: {output_path}")
    print(f"measurement provenance: {report['measurement_provenance']}")
    for check in checks:
        print(f"  {'PASS' if check['passed'] else 'FAIL'}  {check['check']} (target {check['target']}; observed {check['observed']})")
    print(report["overall_readiness"])
    return 0 if passed else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", nargs="?", default="build/g560_certification_report.json")
    parser.add_argument("--measurements", type=Path, help="complete strict schema-v1 physical G560 report JSON")
    args = parser.parse_args(argv)
    return generate_report(Path(args.output), args.measurements)


if __name__ == "__main__":
    raise SystemExit(main())
