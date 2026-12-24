#!/usr/bin/env python3
"""Assemble a schema-v1 physical-G560 measurement report from real inputs.

tools/g560_benchmark.py validates a strict measurement document but could
not produce one; tools/g560_hardware_report.py inventories the machine but
measures nothing. This collector closes that gap without inventing data:

* Guest-measured quantities come only from the serial log of the
  ZEROOS_TEST_G560_MEASURE_PROBE guest task (kernel/g560_measure_probe.c):
  boot-to-session-launch time, idle and settled-desktop managed-page
  counts, and the 60-sample idle thermal gauge. The log is parsed and
  cross-checked arithmetically (used + free == total, thermal gaps,
  sample count, marker uniqueness); anything incoherent or incomplete
  refuses the run.
* Hardware identity facts (CPU model/cores/threads, GPU and storage PCI
  ids, device presence from PCI class codes, capacity) come from the
  hardware-inventory JSON produced by tools/g560_hardware_report.py on
  the same machine. DMI vendor/product, when observed, must not
  contradict Lenovo G560.
* Everything else (run identity, test asset, chipset/memory/display/
  firmware details, GPU driver attestation, storage medium/rpm, the
  operator-rig sections: idle_render, compositor, storage timings,
  video, audio, network, functional matrix, remaining thermal fields,
  UI working set) is supplied by the operator JSON. The collector
  merges sources, lists EVERY missing or conflicting field, hashes the
  raw evidence artifacts, and only writes the report after
  g560_benchmark.validate_measurement_file accepts it. On any refusal
  no report file is retained.

The collector cannot authenticate that the inputs came from real G560
hardware; run.test_mode = "physical_g560" remains an operator
attestation, and g560_benchmark.py still owns target evaluation and the
NOT_CERTIFIED boundary. Exit 0 means "complete, schema-valid evidence
assembled" (targets may still fail); exit 2 means refused.

Operator JSON shape (all paths relative to --evidence-dir)::

    {
      "run": {...verbatim schema-v1 run section...},
      "device": {
        "variant": "...",
        "chipset": {"vendor": "...", "model": "..."},
        "memory": {"installed_mib": 2048, "type": "...",
                   "speed_mhz": 1067, "channels": "..."},
        "display": {"model": "...", "native_width_px": 1366,
                    "native_height_px": 768, "refresh_hz": 60,
                    "connection": "internal LVDS"},
        "firmware": {"vendor": "...", "version": "...",
                     "boot_mode": "legacy|uefi", "secure_boot": false},
        "gpus": [{"vendor": "...", "driver": "...",
                  "driver_version": "...", "decode_profiles": []}],
        "storage": [{"medium_type": "HDD", "rotational_rpm": 5400}],
        "devices": {"<inventory-key>": {"state": "present",
                    "model": "...", "driver": "...",
                    "driver_version": "..."}, ...}
      },
      "measurements": {
        "memory": {"ui_private_working_set_mb": 42.0},
        "thermal": {"ambient_temp_c": 23.0, "video_peak_cpu_temp_c": 61.0,
                    "mixed_workload_peak_cpu_temp_c": 66.0,
                    "thermal_throttle_events": 0, "unsafe_shutdowns": 0},
        "idle_render": {...verbatim...}, "compositor": {...verbatim...},
        "storage": {...verbatim...}, "video": {...verbatim...},
        "audio": {...verbatim...}, "network": {...verbatim...},
        "functional_matrix": {...verbatim...}
      },
      "artifacts": {"boot-log": "serial.log", "system-metrics": "metrics.csv",
                    "video-log": "video.json", "device-inventory": "inventory.json",
                    "test-media": "asset.mp4"}
    }

Collector-owned fields (rejected when the operator supplies them):
measurements.memory.whole_system_idle_used_mb,
measurements.memory.normal_desktop_used_mb,
measurements.boot.kernel_to_interactive_desktop_s,
measurements.thermal.idle_cpu_temp_c.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any

from evidence_common import (
    ROOT,
    EvidenceError,
    current_commit,
    sha256_file,
    source_tree_sha256,
)
import g560_benchmark as bench

PAGE_BYTES = 4096
EXPECTED_THERMAL_SAMPLES = 60
REPORT_NAME = "g560_measurements.json"

RE_BEGIN = re.compile(r"ZEROOS: g560measure0: measure probe begin\.")
RE_COMPLETE = re.compile(r"ZEROOS: g560measure0: measure probe complete\.")
RE_TIMEOUT = re.compile(r"ZEROOS: g560measure0: session wait timeout")
RE_FAILED = re.compile(r"ZEROOS: g560measure0: probe failed")
RE_SESSION = re.compile(
    r"ZEROOS: g560measure0: session interactive boot_ms=(\d+) "
    r"idle_used_pages=(\d+) total_pages=(\d+) free_pages=(\d+)\."
)
RE_THERMAL = re.compile(
    r"ZEROOS: g560measure0: thermal idle samples=(\d+) gaps=(\d+) "
    r"mean_mc=(-?\d+) peak_mc=(-?\d+) min_mc=(-?\d+) state=(\d+)\."
)
RE_DESKTOP = re.compile(
    r"ZEROOS: g560measure0: session desktop used_pages=(\d+) "
    r"total_pages=(\d+) free_pages=(\d+)\."
)

ARTIFACT_KINDS = ("boot-log", "system-metrics", "video-log", "device-inventory", "test-media")
DEVICE_KEYS = (
    "ethernet", "wifi", "bluetooth", "audio", "microphone", "touchpad",
    "webcam", "optical_drive", "acpi_thermal", "battery", "usb",
)
# Presence derivable from PCI class codes in the inventory.
PCI_PRESENCE_KEYS = ("ethernet", "wifi", "audio")
OPERATOR_MEASUREMENT_KEYS = {
    "idle_render", "compositor", "storage", "video", "audio", "network",
    "functional_matrix",
}
OPERATOR_THERMAL_KEYS = {
    "ambient_temp_c", "video_peak_cpu_temp_c",
    "mixed_workload_peak_cpu_temp_c", "thermal_throttle_events",
    "unsafe_shutdowns",
}
OPERATOR_MEMORY_KEYS = {"ui_private_working_set_mb"}


def _read_json(path: Path, what: str) -> dict[str, Any]:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise EvidenceError(f"cannot read {what} JSON {path}: {exc}") from exc
    if not isinstance(value, dict):
        raise EvidenceError(f"{what} JSON must be an object: {path}")
    return value


def parse_guest_log(path: Path) -> dict[str, Any]:
    """Parse and cross-check one g560measure0 serial log. Pure checking:
    raises EvidenceError on any missing, duplicated or incoherent marker."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise EvidenceError(f"cannot read guest serial log {path}: {exc}") from exc

    if RE_FAILED.search(text):
        raise EvidenceError("guest log reports a probe failure; refusing its data")
    if RE_TIMEOUT.search(text):
        raise EvidenceError("guest log shows the session never launched (wait timeout)")
    if len(RE_BEGIN.findall(text)) != 1:
        raise EvidenceError("guest log must contain exactly one measure-probe begin marker")
    if len(RE_COMPLETE.findall(text)) != 1:
        raise EvidenceError("guest log must contain exactly one measure-probe complete marker")

    sessions = RE_SESSION.findall(text)
    thermals = RE_THERMAL.findall(text)
    desktops = RE_DESKTOP.findall(text)
    if len(sessions) != 1:
        raise EvidenceError(f"guest log must contain exactly one session-interactive marker, found {len(sessions)}")
    if len(thermals) != 1:
        raise EvidenceError(f"guest log must contain exactly one thermal-idle marker, found {len(thermals)}")
    if len(desktops) != 1:
        raise EvidenceError(f"guest log must contain exactly one session-desktop marker, found {len(desktops)}")

    boot_ms, idle_used, total, idle_free = (int(v) for v in sessions[0])
    desk_used, desk_total, desk_free = (int(v) for v in desktops[0])
    samples, gaps, mean_mc, peak_mc, min_mc, state = (int(v) for v in thermals[0])

    if boot_ms <= 0:
        raise EvidenceError("guest boot_ms must be positive")
    if total <= 0 or idle_used + idle_free != total:
        raise EvidenceError("guest idle page counts are incoherent (used + free != total)")
    if desk_total != total or desk_used + desk_free != desk_total:
        raise EvidenceError("guest desktop page counts are incoherent (used + free != total, or totals differ)")
    if gaps != 0:
        raise EvidenceError(
            f"guest thermal window has {gaps} unreadable sample(s); incomplete data is not evidence"
        )
    if samples != EXPECTED_THERMAL_SAMPLES:
        raise EvidenceError(
            f"guest thermal window recorded {samples} samples, expected {EXPECTED_THERMAL_SAMPLES}"
        )
    if not (min_mc <= mean_mc <= peak_mc):
        raise EvidenceError("guest thermal mean lies outside [min, peak]; log is incoherent")

    return {
        "boot_ms": boot_ms,
        "idle_used_pages": idle_used,
        "desktop_used_pages": desk_used,
        "total_pages": total,
        "thermal_samples": samples,
        "thermal_mean_mc": mean_mc,
        "thermal_peak_mc": peak_mc,
        "thermal_min_mc": min_mc,
        "thermal_state": state,
    }


def _unwrap(value: Any) -> Any:
    """Inventory _field() wrappers carry the observed value under 'value'."""
    if isinstance(value, dict) and "value" in value:
        return value["value"]
    return value


def inventory_facts(inventory: dict[str, Any]) -> dict[str, Any]:
    hardware = inventory.get("hardware")
    if not isinstance(hardware, dict):
        raise EvidenceError("inventory JSON has no hardware section")
    identity = hardware.get("device_identity") or {}
    cpu = hardware.get("cpu") or {}
    graphics = [g for g in (hardware.get("graphics") or []) if isinstance(g, dict)]
    storage = [s for s in (hardware.get("storage") or []) if isinstance(s, dict)]
    audio_pci = [a for a in (hardware.get("pci_audio_controllers") or []) if isinstance(a, dict)]
    network_pci = [n for n in (hardware.get("pci_network_controllers") or []) if isinstance(n, dict)]

    def class_prefixes(records: list[dict[str, Any]]) -> list[str]:
        return [str(r.get("class_code") or "")[:4] for r in records]

    network_classes = class_prefixes(network_pci)
    audio_classes = class_prefixes(audio_pci)

    gpus = []
    for gpu in graphics:
        vendor_id = str(gpu.get("vendor_id") or "").lower()
        device_id = str(gpu.get("device_id") or "").lower()
        pci_id = f"{vendor_id}:{device_id}" if vendor_id and device_id else None
        gpus.append({"pci_id": pci_id, "name": gpu.get("name_from_lspci")})

    disks = []
    for disk in storage:
        size_bytes = disk.get("size_bytes")
        disks.append({
            "model": disk.get("model"),
            "bus": disk.get("bus"),
            "firmware": disk.get("firmware_revision"),
            "capacity_gib": (size_bytes / 1073741824.0) if isinstance(size_bytes, (int, float)) and size_bytes > 0 else None,
            "rotational": disk.get("rotational"),
        })

    return {
        "dmi_vendor": _unwrap(identity.get("system_vendor")),
        "dmi_product": _unwrap(identity.get("product_name")),
        "cpu_model": _unwrap(cpu.get("model")),
        "cpu_cores": _unwrap(cpu.get("physical_cores_observed")),
        "cpu_threads": _unwrap(cpu.get("logical_processors")),
        "gpus": gpus,
        "storage": disks,
        "pci_present": {
            "ethernet": any(c.startswith("0200") for c in network_classes),
            "wifi": any(c.startswith("0280") for c in network_classes),
            "audio": any(c.startswith("0403") for c in audio_classes),
        },
    }


def _pick(problems: list[str], dotted: str, inventory_value: Any, operator_value: Any,
          *, strict_equal: bool = True) -> Any:
    if inventory_value is not None and operator_value is not None:
        if strict_equal and inventory_value != operator_value:
            problems.append(
                f"{dotted}: inventory value {inventory_value!r} conflicts with "
                f"operator value {operator_value!r}"
            )
            return inventory_value
        return inventory_value
    if inventory_value is not None:
        return inventory_value
    if operator_value is not None:
        return operator_value
    problems.append(f"{dotted}: not observed in inventory and not supplied by operator")
    return None


def merge_device(facts: dict[str, Any], op_device: Any, problems: list[str]) -> dict[str, Any]:
    if not isinstance(op_device, dict):
        problems.append("operator.device must be an object")
        op_device = {}
    unknown = sorted(set(op_device) - {"variant", "cpu", "chipset", "memory", "display", "firmware", "gpus", "storage", "devices"})
    if unknown:
        problems.append("operator.device: unknown fields: " + ", ".join(unknown))

    variant = op_device.get("variant")
    if not isinstance(variant, str) or not variant.strip():
        problems.append("device.variant: operator must supply the exact G560 variant")
        variant = None

    op_cpu = op_device.get("cpu") if isinstance(op_device.get("cpu"), dict) else {}
    cpu = {
        "model": _pick(problems, "device.cpu.model", facts["cpu_model"], op_cpu.get("model")),
        "cores": _pick(problems, "device.cpu.cores", facts["cpu_cores"], op_cpu.get("cores")),
        "threads": _pick(problems, "device.cpu.threads", facts["cpu_threads"], op_cpu.get("threads")),
    }
    for key in ("microcode", "base_clock_mhz"):
        cpu[key] = _pick(problems, f"device.cpu.{key}", None, op_cpu.get(key))

    op_gpus = op_device.get("gpus")
    inv_gpus = facts["gpus"]
    gpus: list[dict[str, Any]] = []
    if not isinstance(op_gpus, list):
        problems.append("device.gpus: operator must attest ZEROOS-side GPU vendor/driver fields")
        op_gpus = []
    if inv_gpus and len(op_gpus) != len(inv_gpus):
        problems.append(
            f"device.gpus: inventory lists {len(inv_gpus)} GPU(s) but operator attests {len(op_gpus)}"
        )
    for index in range(max(len(inv_gpus), len(op_gpus))):
        inv_gpu = inv_gpus[index] if index < len(inv_gpus) else {"pci_id": None, "name": None}
        op_gpu = op_gpus[index] if index < len(op_gpus) and isinstance(op_gpus[index], dict) else {}
        gpus.append({
            "vendor": _pick(problems, f"device.gpus[{index}].vendor", None, op_gpu.get("vendor")),
            "model": _pick(problems, f"device.gpus[{index}].model", inv_gpu.get("name"), op_gpu.get("model"),
                          strict_equal=False),
            "pci_id": _pick(problems, f"device.gpus[{index}].pci_id", inv_gpu.get("pci_id"), op_gpu.get("pci_id")),
            "driver": _pick(problems, f"device.gpus[{index}].driver", None, op_gpu.get("driver")),
            "driver_version": _pick(problems, f"device.gpus[{index}].driver_version", None,
                                    op_gpu.get("driver_version")),
            "decode_profiles": _pick(problems, f"device.gpus[{index}].decode_profiles", None,
                                     op_gpu.get("decode_profiles")),
        })

    op_storage = op_device.get("storage")
    inv_storage = facts["storage"]
    storage: list[dict[str, Any]] = []
    if not isinstance(op_storage, list):
        problems.append("device.storage: operator must attest medium type and rotational speed per disk")
        op_storage = []
    if inv_storage and len(op_storage) != len(inv_storage):
        problems.append(
            f"device.storage: inventory lists {len(inv_storage)} disk(s) but operator attests {len(op_storage)}"
        )
    for index in range(max(len(inv_storage), len(op_storage))):
        inv_disk = inv_storage[index] if index < len(inv_storage) else {}
        op_disk = op_storage[index] if index < len(op_storage) and isinstance(op_storage[index], dict) else {}
        medium = op_disk.get("medium_type")
        rotational_inv = inv_disk.get("rotational")
        if medium is not None and rotational_inv is not None:
            if rotational_inv is True and medium != "HDD":
                problems.append(f"device.storage[{index}].medium_type: inventory shows a rotational disk but operator says {medium!r}")
            if rotational_inv is False and medium == "HDD":
                problems.append(f"device.storage[{index}].medium_type: inventory shows a non-rotational disk but operator says HDD")
        storage.append({
            "model": _pick(problems, f"device.storage[{index}].model", inv_disk.get("model"), op_disk.get("model")),
            "bus": _pick(problems, f"device.storage[{index}].bus", inv_disk.get("bus"), op_disk.get("bus")),
            "medium_type": _pick(problems, f"device.storage[{index}].medium_type", None, medium),
            "capacity_gib": _pick(problems, f"device.storage[{index}].capacity_gib",
                                  inv_disk.get("capacity_gib"), op_disk.get("capacity_gib")),
            "rotational_rpm": _pick(problems, f"device.storage[{index}].rotational_rpm", None,
                                    op_disk.get("rotational_rpm")),
            "firmware": _pick(problems, f"device.storage[{index}].firmware", inv_disk.get("firmware"),
                              op_disk.get("firmware")),
        })

    op_devices = op_device.get("devices") if isinstance(op_device.get("devices"), dict) else {}
    devices: dict[str, Any] = {}
    for key in DEVICE_KEYS:
        op_record = op_devices.get(key)
        pci_present = facts["pci_present"].get(key)
        if isinstance(op_record, dict):
            state = op_record.get("state")
            if pci_present is not None and state in ("present", "not_present"):
                if state == "present" and not pci_present:
                    problems.append(f"device.devices.{key}: operator claims present but inventory PCI shows no such device")
                if state == "not_present" and pci_present:
                    problems.append(f"device.devices.{key}: operator claims absent but inventory PCI shows the device present")
            devices[key] = op_record
        elif pci_present is True:
            problems.append(
                f"device.devices.{key}: present in inventory PCI; operator must supply "
                "model/driver/driver_version attestation"
            )
            devices[key] = None
        elif pci_present is False:
            devices[key] = {"state": "not_present", "model": None, "driver": None, "driver_version": None}
        else:
            problems.append(f"device.devices.{key}: not derivable from inventory; operator must supply the record")
            devices[key] = None

    device = {
        "manufacturer": "Lenovo",
        "family": "G560",
        "variant": variant,
        "cpu": cpu,
        "chipset": op_device.get("chipset"),
        "memory": op_device.get("memory"),
        "gpus": gpus,
        "display": op_device.get("display"),
        "storage": storage,
        "firmware": op_device.get("firmware"),
        "devices": devices,
    }
    for section in ("chipset", "memory", "display", "firmware"):
        if not isinstance(device[section], dict):
            problems.append(f"device.{section}: operator must supply this section verbatim")
            device[section] = {}
    return device


def merge_measurements(guest: dict[str, Any], op_measurements: Any, problems: list[str]) -> dict[str, Any]:
    if not isinstance(op_measurements, dict):
        problems.append("operator.measurements must be an object")
        op_measurements = {}
    unknown = sorted(set(op_measurements) - OPERATOR_MEASUREMENT_KEYS - {"memory", "thermal", "boot"})
    if unknown:
        problems.append("operator.measurements: unknown sections: " + ", ".join(unknown))
    if "boot" in op_measurements:
        problems.append("operator.measurements.boot: boot time is collector-owned (guest log); do not supply it")

    op_memory = op_measurements.get("memory") if isinstance(op_measurements.get("memory"), dict) else {}
    for key in sorted(set(op_memory) - OPERATOR_MEMORY_KEYS):
        problems.append(f"operator.measurements.memory.{key}: collector-owned from the guest log; do not supply it")
    if "ui_private_working_set_mb" not in op_memory:
        problems.append("measurements.memory.ui_private_working_set_mb: operator must supply the measured UI working set")

    op_thermal = op_measurements.get("thermal") if isinstance(op_measurements.get("thermal"), dict) else {}
    for key in sorted(set(op_thermal) - OPERATOR_THERMAL_KEYS):
        problems.append(f"operator.measurements.thermal.{key}: collector-owned or unknown; do not supply it")
    for key in sorted(OPERATOR_THERMAL_KEYS):
        if key not in op_thermal:
            problems.append(f"measurements.thermal.{key}: operator must supply this measured field")

    measurements: dict[str, Any] = {
        "memory": {
            "whole_system_idle_used_mb": round(guest["idle_used_pages"] * PAGE_BYTES / 1_000_000.0, 6),
            "normal_desktop_used_mb": round(guest["desktop_used_pages"] * PAGE_BYTES / 1_000_000.0, 6),
            "ui_private_working_set_mb": op_memory.get("ui_private_working_set_mb"),
        },
        "boot": {"kernel_to_interactive_desktop_s": round(guest["boot_ms"] / 1000.0, 6)},
        "thermal": {
            **op_thermal,
            "idle_cpu_temp_c": round(guest["thermal_mean_mc"] / 1000.0, 6),
        },
    }
    for section in sorted(OPERATOR_MEASUREMENT_KEYS):
        if section not in op_measurements:
            problems.append(f"operator.measurements.{section}: operator must supply this section verbatim")
        else:
            measurements[section] = op_measurements[section]
    return measurements


def _is_dirty() -> bool:
    try:
        result = subprocess.run(
            ["git", "status", "--porcelain"], cwd=ROOT, text=True,
            capture_output=True, check=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        raise EvidenceError(f"cannot determine working-tree state: {exc}") from exc
    return bool(result.stdout.strip())


def collect(args: argparse.Namespace) -> Path:
    problems: list[str] = []

    operator = _read_json(args.operator, "operator")
    unknown = sorted(set(operator) - {"run", "device", "measurements", "artifacts"})
    if unknown:
        problems.append("operator: unknown top-level fields: " + ", ".join(unknown))
    run = operator.get("run")
    if not isinstance(run, dict):
        problems.append("operator.run must be the verbatim schema-v1 run section")
        run = {}
    elif run.get("test_mode") != "physical_g560":
        problems.append("operator.run.test_mode must be physical_g560 for this collector")

    guest = parse_guest_log(args.guest_log)
    inventory = _read_json(args.inventory, "hardware inventory")
    facts = inventory_facts(inventory)

    vendor = facts["dmi_vendor"]
    if isinstance(vendor, str) and vendor.strip() and vendor.casefold() != "lenovo":
        problems.append(f"identity: inventory DMI vendor {vendor!r} is not Lenovo; refusing a non-G560 machine")
    product = facts["dmi_product"]
    if isinstance(product, str) and product.strip() and "g560" not in product.casefold():
        problems.append(f"identity: inventory DMI product {product!r} does not name a G560; refusing")

    device = merge_device(facts, operator.get("device"), problems)
    measurements = merge_measurements(guest, operator.get("measurements"), problems)

    # --- artifacts: hash real files, cross-check the two shared ones ---
    evidence_dir = args.evidence_dir.resolve()
    op_artifacts = operator.get("artifacts")
    if not isinstance(op_artifacts, dict):
        problems.append("operator.artifacts must map each artifact kind to a relative path")
        op_artifacts = {}
    unknown_kinds = sorted(set(op_artifacts) - set(ARTIFACT_KINDS))
    if unknown_kinds:
        problems.append("operator.artifacts: unknown kinds: " + ", ".join(unknown_kinds))
    for kind in ARTIFACT_KINDS:
        if kind not in op_artifacts:
            problems.append(f"operator.artifacts.{kind}: missing artifact path")

    artifact_records: list[dict[str, str]] = []
    copied: dict[str, Path] = {}
    if not problems:
        out_dir = args.out
        out_dir.mkdir(parents=True, exist_ok=True)
        for kind in ARTIFACT_KINDS:
            relative = op_artifacts[kind]
            if not isinstance(relative, str) or not relative.strip():
                raise EvidenceError(f"artifacts.{kind}.path must be a non-empty relative path")
            rel_path = Path(relative)
            if rel_path.is_absolute() or ".." in rel_path.parts:
                raise EvidenceError(f"artifacts.{kind}.path must stay under the evidence directory")
            source = (evidence_dir / rel_path).resolve()
            try:
                source.relative_to(evidence_dir)
            except ValueError as exc:
                raise EvidenceError(f"artifacts.{kind}.path escapes the evidence directory") from exc
            if not source.is_file():
                raise EvidenceError(f"raw evidence file is missing: {relative} ({kind})")
            destination = (out_dir / rel_path).resolve()
            destination.parent.mkdir(parents=True, exist_ok=True)
            if source != destination:
                shutil.copyfile(source, destination)
            copied[kind] = destination
            artifact_records.append({"kind": kind, "path": relative, "sha256": sha256_file(destination)})

        # Integrity cross-checks on the artifacts shared with collector inputs.
        boot_log_guest = parse_guest_log(copied["boot-log"])
        if boot_log_guest != guest:
            raise EvidenceError("boot-log artifact measurements differ from the --guest-log parse; refusing")
        if sha256_file(copied["device-inventory"]) != sha256_file(args.inventory.resolve()):
            raise EvidenceError("device-inventory artifact differs from the --inventory file; refusing")
        asset = run.get("test_asset") if isinstance(run.get("test_asset"), dict) else {}
        expected_asset = str(asset.get("sha256") or "").lower()
        test_media_hash = next(r["sha256"] for r in artifact_records if r["kind"] == "test-media")
        if expected_asset and test_media_hash != expected_asset:
            raise EvidenceError("test-media artifact hash does not match run.test_asset.sha256; refusing")

    if problems:
        raise EvidenceError("incomplete or conflicting evidence:\n  - " + "\n  - ".join(problems))

    # --- build section: bound to the current tree and real artifacts ---
    commit = current_commit()
    build = {
        "commit_sha": commit,
        "source_tree_sha256": source_tree_sha256(),
        "kernel_elf_sha256": sha256_file(args.kernel_elf),
        "iso_sha256": sha256_file(args.iso),
        "build_revision": commit[:7] + ("-dirty" if _is_dirty() else ""),
        "build_flags": args.build_flags,
    }

    report = {
        "schema_version": bench.SCHEMA_VERSION,
        "report_type": bench.REPORT_TYPE,
        "run": run,
        "device": device,
        "build": build,
        "artifacts": artifact_records,
        "measurements": measurements,
    }
    out_dir = args.out
    out_dir.mkdir(parents=True, exist_ok=True)
    report_path = out_dir / REPORT_NAME
    report_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    try:
        _normalized, checks = bench.validate_measurement_file(report_path)
    except EvidenceError as exc:
        report_path.unlink(missing_ok=True)
        raise EvidenceError(f"assembled report failed schema validation ({exc}); report file removed") from exc

    passed = sum(1 for check in checks if check["passed"])
    status = "TARGETS_PASS_NOT_CERTIFIED" if passed == len(checks) else "TARGETS_FAIL"
    print(f"g560_collect: wrote schema-valid report {report_path}")
    print(f"g560_collect: {passed}/{len(checks)} benchmark targets pass ({status}); hardware certification NOT awarded")
    return report_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--guest-log", type=Path, required=True,
                        help="serial log from the ZEROOS_TEST_G560_MEASURE_PROBE guest run")
    parser.add_argument("--inventory", type=Path, required=True,
                        help="g560_hardware_inventory.json from tools/g560_hardware_report.py")
    parser.add_argument("--operator", type=Path, required=True,
                        help="operator JSON (run/device/measurements/artifacts); see module docstring")
    parser.add_argument("--evidence-dir", type=Path, default=None,
                        help="directory artifact paths are relative to (default: operator file directory)")
    parser.add_argument("--kernel-elf", type=Path, required=True, help="booted kernel ELF (hashed into build section)")
    parser.add_argument("--iso", type=Path, required=True, help="booted ISO image (hashed into build section)")
    parser.add_argument("--build-flags", required=True,
                        help="build flags used for the booted images, e.g. 'ZEROOS_CERTIFICATION=1 EXTRA_CFLAGS=-DZEROOS_TEST_G560_MEASURE_PROBE'")
    parser.add_argument("--out", type=Path, default=Path("build/g560_evidence"),
                        help="output directory for the report and copied artifacts")
    args = parser.parse_args(argv)
    if args.evidence_dir is None:
        args.evidence_dir = args.operator.resolve().parent
    try:
        collect(args)
    except EvidenceError as exc:
        print(f"g560_collect: REFUSED: {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
