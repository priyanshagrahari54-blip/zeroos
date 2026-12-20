#!/usr/bin/env python3
"""Collect a privacy-conscious, inventory-only G560 hardware report.

This reads local OS hardware interfaces and optional diagnostic utilities. It
never changes the machine, never uses the network, never requests elevation,
and deliberately excludes serial numbers, UUIDs, MAC addresses, IP addresses,
user names, and host names. Inventory is not playback-performance evidence and
cannot certify a decoder or a 1080p60/UHD target.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable

ROOT = Path(__file__).resolve().parents[1]
REPORT_TYPE = "zeroos-hardware-inventory"
SCHEMA_VERSION = 1
COLLECTOR_VERSION = "1.0"


class CollectionError(RuntimeError):
    """A fatal error prevented the inventory report from being written."""


def _utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def _field(value: Any, source: str, *, note: str | None = None) -> dict[str, Any]:
    observed = value is not None and value != ""
    result: dict[str, Any] = {
        "value": value if observed else None,
        "status": "OBSERVED" if observed else "UNKNOWN",
        "source": source,
    }
    if note:
        result["note"] = note
    return result


def _read_text(path: Path) -> str | None:
    try:
        value = path.read_text(encoding="utf-8", errors="replace").strip()
    except (OSError, UnicodeError):
        return None
    return value or None


def _remove_prefix(value: str, prefix: str) -> str:
    return value[len(prefix):] if value.startswith(prefix) else value


def _remove_suffix(value: str, suffix: str) -> str:
    return value[:-len(suffix)] if suffix and value.endswith(suffix) else value


def _run_command(
    args: list[str],
    *,
    timeout: float = 8.0,
    env: dict[str, str] | None = None,
) -> dict[str, Any]:
    """Run a local read-only probe without a shell; never fail the whole report."""
    executable = shutil.which(args[0])
    if not executable:
        return {
            "status": "NOT_INSTALLED",
            "returncode": None,
            "stdout": "",
            "stderr": "",
        }
    try:
        completed = subprocess.run(
            [executable, *args[1:]],
            check=False,
            capture_output=True,
            text=True,
            errors="replace",
            timeout=timeout,
            env=env,
        )
    except subprocess.TimeoutExpired as exc:
        return {
            "status": "TIMEOUT",
            "returncode": None,
            "stdout": _bounded_text(exc.stdout),
            "stderr": _bounded_text(exc.stderr),
        }
    except OSError as exc:
        return {
            "status": "ERROR",
            "returncode": None,
            "stdout": "",
            "stderr": str(exc)[:1000],
        }
    return {
        "status": "OK" if completed.returncode == 0 else "ERROR",
        "returncode": completed.returncode,
        "stdout": _bounded_text(completed.stdout),
        "stderr": _bounded_text(completed.stderr),
    }


def _bounded_text(value: str | bytes | None, limit: int = 12000) -> str:
    if value is None:
        return ""
    if isinstance(value, bytes):
        text = value.decode("utf-8", errors="replace")
    else:
        text = value
    return text[:limit]


def _parse_meminfo(text: str | None) -> int | None:
    if not text:
        return None
    match = re.search(r"^MemTotal:\s*(\d+)\s*kB\s*$", text, re.MULTILINE)
    return int(match.group(1)) if match else None


def _parse_xrandr(text: str) -> tuple[list[dict[str, Any]], list[str]]:
    """Return connected outputs and advertised modes, without retaining EDID."""
    outputs: list[dict[str, Any]] = []
    all_modes: list[str] = []
    current: dict[str, Any] | None = None
    for line in text.splitlines():
        header = re.match(r"^(\S+)\s+(connected|disconnected)\b(.*)$", line)
        if header:
            current = {
                "name": header.group(1),
                "connected": header.group(2) == "connected",
                "current_mode": None,
                "modes": [],
            }
            outputs.append(current)
            geometry = re.search(r"(?<!\d)(\d{3,5}x\d{3,5})(?:[+-]\d+[+-]\d+)", header.group(3))
            if geometry and current["connected"]:
                current["current_mode"] = geometry.group(1)
            continue
        if current is None:
            continue
        mode = re.match(r"^\s+(\d{3,5}x\d{3,5})\s+(.+)$", line)
        if not mode:
            continue
        resolution = mode.group(1)
        rates = re.findall(r"(\d+(?:\.\d+)?)\s*([*+]?)", mode.group(2))
        current_rate = next((float(rate) for rate, marker in rates if "*" in marker), None)
        record = {"resolution": resolution, "refresh_rates_hz": [float(rate) for rate, _ in rates]}
        if current_rate is not None:
            record["current_refresh_hz"] = current_rate
            if current["connected"]:
                current["current_refresh_hz"] = current_rate
        current["modes"].append(record)
        all_modes.append(resolution)
    return outputs, sorted(set(all_modes))


def _parse_lspci(text: str) -> dict[str, str]:
    names: dict[str, str] = {}
    for line in text.splitlines():
        match = re.match(r"^([0-9a-fA-F:.]+)\s+(.+)$", line.strip())
        if match:
            names[match.group(1).lower()] = match.group(2).strip()
    return names


def _pci_devices(sys_bus_pci: Path, lspci_text: str = "") -> list[dict[str, Any]]:
    names = _parse_lspci(lspci_text)
    devices: list[dict[str, Any]] = []
    try:
        paths = sorted(sys_bus_pci.iterdir())
    except OSError:
        return devices
    for path in paths:
        class_text = _read_text(path / "class")
        if not class_text or not re.fullmatch(r"0x[0-9a-fA-F]{6}", class_text):
            continue
        class_code = class_text[2:]
        base_class = class_code[:2].lower()
        if base_class not in {"02", "03", "04"}:
            continue
        vendor = _read_text(path / "vendor")
        device = _read_text(path / "device")
        if vendor:
            vendor = _remove_prefix(vendor, "0x").lower().zfill(4)
        if device:
            device = _remove_prefix(device, "0x").lower().zfill(4)
        driver = None
        try:
            driver = (path / "driver").resolve(strict=True).name
        except (OSError, RuntimeError):
            pass
        category = {"02": "network", "03": "display", "04": "multimedia"}[base_class]
        record = {
            "category": category,
            "pci_address": path.name.lower(),
            "class_code": class_code.lower(),
            "vendor_id": vendor,
            "device_id": device,
            "subsystem_vendor_id": _remove_prefix(_read_text(path / "subsystem_vendor") or "", "0x").lower() or None,
            "subsystem_device_id": _remove_prefix(_read_text(path / "subsystem_device") or "", "0x").lower() or None,
            "name_from_lspci": names.get(path.name.lower()),
            "driver": driver,
        }
        devices.append(record)
    return devices


def _linux_storage(sys_block: Path) -> list[dict[str, Any]]:
    records: list[dict[str, Any]] = []
    try:
        paths = sorted(sys_block.iterdir())
    except OSError:
        return records
    ignored = ("loop", "ram", "zram", "dm-", "md")
    for path in paths:
        if path.name.startswith(ignored) or not (path / "device").exists():
            continue
        model = _read_text(path / "device" / "model")
        vendor = _read_text(path / "device" / "vendor")
        revision = _read_text(path / "device" / "rev")
        sectors_text = _read_text(path / "size")
        try:
            size_bytes = int(sectors_text) * 512 if sectors_text else None
        except ValueError:
            size_bytes = None
        try:
            device_path = str((path / "device").resolve(strict=True)).lower()
        except (OSError, RuntimeError):
            device_path = ""
        if "nvme" in device_path or path.name.startswith("nvme"):
            bus = "NVMe"
        elif "ata" in device_path or path.name.startswith("sd"):
            bus = "SATA/SCSI (exact transport may need lspci/udev)"
        elif "usb" in device_path:
            bus = "USB"
        elif "mmc" in device_path or path.name.startswith("mmcblk"):
            bus = "MMC"
        else:
            bus = "unknown"
        rotational_text = _read_text(path / "queue" / "rotational")
        rotational = rotational_text == "1" if rotational_text in {"0", "1"} else None
        records.append({
            "device_name": path.name,
            "model": model,
            "vendor": vendor,
            "firmware_revision": revision,
            "bus": bus,
            "size_bytes": size_bytes,
            "rotational": rotational,
        })
    return records


def _linux_usb_bluetooth(sys_usb: Path) -> list[dict[str, Any]]:
    """Identify USB Bluetooth HCI interfaces without reading USB serials."""
    adapters: dict[str, dict[str, Any]] = {}
    try:
        interfaces = sorted(sys_usb.glob("*:*"))
    except OSError:
        return []
    for interface in interfaces:
        interface_class = _remove_prefix((_read_text(interface / "bInterfaceClass") or "").lower(), "0x")
        interface_subclass = _remove_prefix((_read_text(interface / "bInterfaceSubClass") or "").lower(), "0x")
        interface_protocol = _remove_prefix((_read_text(interface / "bInterfaceProtocol") or "").lower(), "0x")
        if (interface_class, interface_subclass, interface_protocol) != ("e0", "01", "01"):
            continue
        device_name = interface.name.split(":", 1)[0]
        device = sys_usb / device_name
        vendor_id = _read_text(device / "idVendor")
        product_id = _read_text(device / "idProduct")
        if vendor_id:
            vendor_id = _remove_prefix(vendor_id.lower(), "0x").zfill(4)
        if product_id:
            product_id = _remove_prefix(product_id.lower(), "0x").zfill(4)
        record = {
            "bus": "USB",
            "vendor_id": vendor_id,
            "product_id": product_id,
            "manufacturer": _read_text(device / "manufacturer"),
            "product": _read_text(device / "product"),
            "device_revision": _read_text(device / "bcdDevice"),
            "driver": _safe_link_name(interface / "driver"),
            "interface_path": interface.name,
        }
        adapters[device_name] = record
    return list(adapters.values())


def _collect_linux_bluetooth(sys_root: Path, runner: Callable[..., dict[str, Any]]) -> dict[str, Any]:
    usb_adapters = _linux_usb_bluetooth(sys_root / "bus/usb/devices")
    rfkill = runner(["rfkill", "list", "bluetooth"], timeout=4.0)
    rfkill_records: list[dict[str, Any]] = []
    current: dict[str, Any] | None = None
    if rfkill["status"] == "OK":
        for line in rfkill["stdout"].splitlines():
            header = re.match(r"^\s*(\d+):\s*([^:]+):\s*Bluetooth\s*$", line, re.IGNORECASE)
            if header:
                current = {"index": int(header.group(1)), "label": header.group(2).strip()}
                rfkill_records.append(current)
                continue
            blocked = re.match(r"^\s*(Soft|Hard) blocked:\s*(yes|no)\s*$", line, re.IGNORECASE)
            if current and blocked:
                current[f"{blocked.group(1).lower()}_blocked"] = blocked.group(2).lower() == "yes"
    service = runner(["systemctl", "is-active", "bluetooth.service"], timeout=4.0)
    version = runner(["bluetoothctl", "--version"], timeout=4.0)
    controller = runner(["bluetoothctl", "show"], timeout=5.0)
    controller_state: dict[str, Any] = {"status": controller["status"]}
    if controller["status"] == "OK":
        allowed = {"Powered", "Pairable", "Discoverable", "Discovering"}
        for line in controller["stdout"].splitlines():
            key, separator, value = line.strip().partition(":")
            if separator and key in allowed:
                controller_state[key.lower()] = value.strip()
            elif separator and key == "UUID":
                controller_state.setdefault("advertised_service_uuids", []).append(value.strip())
        # Bluetooth addresses, host-derived aliases and paired-device records are
        # deliberately not copied into the report.
    return {
        "collection_status": "OBSERVED" if usb_adapters or rfkill["status"] == "OK" or controller["status"] == "OK" else "PARTIAL",
        "adapters": usb_adapters,
        "rfkill_status": rfkill["status"],
        "rfkill": rfkill_records,
        "bluez_service_status": service["stdout"].strip() or service["status"],
        "bluez_version": version["stdout"].strip() if version["status"] == "OK" else None,
        "bluez_version_status": version["status"],
        "controller_state": controller_state,
        "a2dp_audio_performance": "NOT_MEASURED",
        "paired_device_names_or_addresses_collected": False,
    }


def _linux_thermal(sys_thermal: Path, sys_hwmon: Path) -> list[dict[str, Any]]:
    results: list[dict[str, Any]] = []
    try:
        zones = sorted(sys_thermal.glob("thermal_zone*"))
    except OSError:
        zones = []
    for zone in zones:
        zone_type = _read_text(zone / "type")
        raw = _read_text(zone / "temp")
        try:
            temperature_c = int(raw) / 1000.0 if raw else None
        except ValueError:
            temperature_c = None
        if temperature_c is not None:
            results.append({"source": "thermal_zone", "name": zone_type or zone.name, "temperature_c": temperature_c})
    try:
        monitors = sorted(sys_hwmon.glob("hwmon*"))
    except OSError:
        monitors = []
    for monitor in monitors:
        monitor_name = _read_text(monitor / "name") or monitor.name
        for value_path in sorted(monitor.glob("temp*_input")):
            raw = _read_text(value_path)
            try:
                temperature_c = int(raw) / 1000.0 if raw else None
            except ValueError:
                temperature_c = None
            if temperature_c is None:
                continue
            stem = _remove_suffix(value_path.name, "_input")
            label = _read_text(monitor / f"{stem}_label") or stem
            results.append({"source": "hwmon", "name": f"{monitor_name}:{label}", "temperature_c": temperature_c})
    return results


def _parse_vainfo(text: str) -> dict[str, Any]:
    pairs = sorted(set(re.findall(
        r"\b(VAProfile[A-Za-z0-9_]+)\s*:\s*(VAEntrypoint[A-Za-z0-9_]+)", text
    )))
    driver = None
    match = re.search(r"^Driver version:\s*(.+)$", text, re.MULTILINE)
    if match:
        driver = match.group(1).strip()
    h264_decode = sorted({profile for profile, entry in pairs if profile.startswith("VAProfileH264") and entry == "VAEntrypointVLD"})
    return {
        "driver_reported_profiles": [{"profile": profile, "entrypoint": entry} for profile, entry in pairs],
        "driver_version_text": driver,
        "h264_decode_profiles_reported": h264_decode,
    }


def _collect_linux_media_probes(dev_root: Path, sys_root: Path = Path("/sys")) -> dict[str, Any]:
    result: dict[str, Any] = {
        "vaapi": {
            "status": "NOT_PROBED",
            "devices": [],
            "driver_reported_profiles": [],
            "h264_decode_profiles_reported": [],
            "verification": "NOT_PERFORMANCE_VERIFIED",
        },
        "ffmpeg_build": {
            "status": "NOT_PROBED",
            "compiled_hardware_accelerators": [],
            "note": "A compiled FFmpeg backend is not proof that this GPU/driver can use it.",
        },
    }
    render_nodes = sorted(dev_root.glob("dri/renderD*"))
    vainfo_exe = shutil.which("vainfo")
    if not vainfo_exe:
        result["vaapi"]["status"] = "UTILITY_NOT_INSTALLED"
    elif not render_nodes:
        result["vaapi"]["status"] = "NO_DRM_RENDER_NODE_OBSERVED"
    else:
        device_statuses: list[str] = []
        all_profiles: set[tuple[str, str]] = set()
        all_h264: set[str] = set()
        for render_node in render_nodes:
            command = _run_command([
                vainfo_exe,
                "--display", "drm",
                "--device", str(render_node),
            ], timeout=12.0)
            parsed = _parse_vainfo(command["stdout"] + "\n" + command["stderr"])
            device_statuses.append(command["status"])
            all_profiles.update(
                (item["profile"], item["entrypoint"])
                for item in parsed["driver_reported_profiles"]
            )
            all_h264.update(parsed["h264_decode_profiles_reported"])
            try:
                resolved_node = (sys_root / "class/drm" / render_node.name / "device").resolve(strict=True)
                pci_address = next((part.lower() for part in resolved_node.parts if re.fullmatch(r"[0-9a-fA-F]{4}:[0-9a-fA-F]{2}:[0-9a-fA-F]{2}[.][0-7]", part)), None)
            except (OSError, RuntimeError):
                pci_address = None
            result["vaapi"]["devices"].append({
                "render_node": render_node.name,
                "pci_address": pci_address,
                "status": command["status"],
                **parsed,
                "probe_returncode": command["returncode"],
            })
        result["vaapi"]["status"] = "OK" if "OK" in device_statuses else "ERROR"
        result["vaapi"]["driver_reported_profiles"] = [
            {"profile": profile, "entrypoint": entrypoint}
            for profile, entrypoint in sorted(all_profiles)
        ]
        result["vaapi"]["h264_decode_profiles_reported"] = sorted(all_h264)
        result["vaapi"]["verification"] = "DRIVER_REPORTED_NOT_PERFORMANCE_VERIFIED" if all_h264 else "NOT_VERIFIED"

    ffmpeg_exe = shutil.which("ffmpeg")
    if not ffmpeg_exe:
        result["ffmpeg_build"]["status"] = "UTILITY_NOT_INSTALLED"
    else:
        command = _run_command([ffmpeg_exe, "-hide_banner", "-hwaccels"], timeout=8.0)
        lines = [line.strip() for line in command["stdout"].splitlines()]
        values: list[str] = []
        started = False
        for line in lines:
            if line.casefold().startswith("hardware acceleration methods"):
                started = True
                continue
            if started and line and re.fullmatch(r"[A-Za-z0-9_+-]+", line):
                values.append(line)
        result["ffmpeg_build"]["status"] = command["status"]
        result["ffmpeg_build"]["compiled_hardware_accelerators"] = sorted(set(values))
        result["ffmpeg_build"]["probe_returncode"] = command["returncode"]
    return result


def _collect_linux(
    *,
    sys_root: Path = Path("/sys"),
    proc_root: Path = Path("/proc"),
    dev_root: Path = Path("/dev"),
    runner: Callable[..., dict[str, Any]] = _run_command,
) -> dict[str, Any]:
    dmi_root = sys_root / "class/dmi/id"
    dmi = {
        "system_vendor": _field(_read_text(dmi_root / "sys_vendor"), "sysfs DMI"),
        "product_name": _field(_read_text(dmi_root / "product_name"), "sysfs DMI"),
        "product_version": _field(_read_text(dmi_root / "product_version"), "sysfs DMI"),
        "board_vendor": _field(_read_text(dmi_root / "board_vendor"), "sysfs DMI"),
        "board_name": _field(_read_text(dmi_root / "board_name"), "sysfs DMI"),
        "bios_vendor": _field(_read_text(dmi_root / "bios_vendor"), "sysfs DMI"),
        "bios_version": _field(_read_text(dmi_root / "bios_version"), "sysfs DMI"),
        "bios_date": _field(_read_text(dmi_root / "bios_date"), "sysfs DMI"),
    }

    cpu_text = _read_text(proc_root / "cpuinfo") or ""
    cpu_model = None
    cpu_vendor = None
    family = model_number = stepping = None
    flags: list[str] = []
    for line in cpu_text.splitlines():
        key, separator, value = line.partition(":")
        if not separator:
            continue
        key, value = key.strip(), value.strip()
        if key in {"model name", "Hardware"} and not cpu_model:
            cpu_model = value
        elif key == "vendor_id" and not cpu_vendor:
            cpu_vendor = value
        elif key == "cpu family" and not family:
            family = value
        elif key == "model" and not model_number:
            model_number = value
        elif key == "stepping" and not stepping:
            stepping = value
        elif key in {"flags", "Features"} and not flags:
            flags = sorted(set(value.split()))
    logical_cores = os.cpu_count()
    unique_cores: set[tuple[str, str]] = set()
    physical_ids: set[str] = set()
    current_physical: str | None = None
    current_core: str | None = None
    for line in cpu_text.splitlines() + [""]:
        if not line.strip():
            if current_physical is not None and current_core is not None:
                unique_cores.add((current_physical, current_core))
            current_physical = current_core = None
            continue
        key, separator, value = line.partition(":")
        if not separator:
            continue
        if key.strip() == "physical id":
            current_physical = value.strip()
            physical_ids.add(current_physical)
        elif key.strip() == "core id":
            current_core = value.strip()
    physical_core_count = len(unique_cores) or None
    memory_kib = _parse_meminfo(_read_text(proc_root / "meminfo"))

    lspci = runner(["lspci", "-Dnn"], timeout=8.0)
    pci = _pci_devices(sys_root / "bus/pci/devices", lspci["stdout"] if lspci["status"] == "OK" else "")
    graphics = [item for item in pci if item["category"] == "display"]
    audio = [item for item in pci if item["category"] == "multimedia"]
    networks = [item for item in pci if item["category"] == "network"]

    drm_connectors: list[dict[str, Any]] = []
    drm_modes: set[str] = set()
    drm_root = sys_root / "class/drm"
    try:
        for connector in sorted(drm_root.iterdir()):
            if not re.match(r"^card\d+-", connector.name):
                continue
            status = _read_text(connector / "status")
            modes = (_read_text(connector / "modes") or "").splitlines()
            modes = [mode.strip() for mode in modes if re.fullmatch(r"\d{3,5}x\d{3,5}", mode.strip())]
            drm_modes.update(modes)
            drm_connectors.append({
                "name": connector.name,
                "status": status or "unknown",
                "advertised_modes": modes,
                "mode_source": "DRM sysfs; advertised modes, not guaranteed active/native mode",
            })
    except OSError:
        pass

    xrandr_command = runner(["xrandr", "--current"], timeout=5.0)
    xrandr_outputs: list[dict[str, Any]] = []
    xrandr_modes: list[str] = []
    if xrandr_command["status"] == "OK":
        xrandr_outputs, xrandr_modes = _parse_xrandr(xrandr_command["stdout"])
    active_modes = [
        {"output": output["name"], "resolution": output.get("current_mode"), "refresh_hz": output.get("current_refresh_hz")}
        for output in xrandr_outputs if output.get("connected") and output.get("current_mode")
    ]

    mem_cards = _read_text(proc_root / "asound/cards")
    sound_list = runner(["aplay", "-l"], timeout=5.0)
    storage = _linux_storage(sys_root / "block")
    temperatures = _linux_thermal(sys_root / "class/thermal", sys_root / "class/hwmon")
    media_probes = _collect_linux_media_probes(dev_root, sys_root)
    bluetooth = _collect_linux_bluetooth(sys_root, runner)
    # Permit unit tests to inject a fake command runner while keeping production
    # command execution on the standard, bounded helper.
    _ = runner

    return {
        "platform": "Linux",
        "device_identity": dmi,
        "cpu": {
            "model": _field(cpu_model, "/proc/cpuinfo"),
            "vendor": _field(cpu_vendor, "/proc/cpuinfo"),
            "family": _field(family, "/proc/cpuinfo"),
            "model_number": _field(model_number, "/proc/cpuinfo"),
            "stepping": _field(stepping, "/proc/cpuinfo"),
            "architecture": _field(platform.machine() or None, "platform.machine()"),
            "logical_processors": _field(logical_cores, "os.cpu_count()"),
            "physical_cores_observed": _field(physical_core_count, "/proc/cpuinfo"),
            "flags": flags,
        },
        "memory": {
            "os_visible_total_mib": _field(round(memory_kib / 1024, 1) if memory_kib is not None else None, "/proc/meminfo MemTotal"),
            "installed_dimm_details": "NOT_COLLECTED (no privileged dmidecode access is attempted)",
        },
        "graphics": graphics,
        "pci_audio_controllers": audio,
        "pci_network_controllers": networks,
        "display": {
            "drm_connectors": drm_connectors,
            "drm_advertised_modes": sorted(drm_modes),
            "xrandr_outputs": xrandr_outputs,
            "xrandr_advertised_modes": xrandr_modes,
            "active_modes_observed": active_modes,
        },
        "storage": storage,
        "audio": {
            "proc_asound_cards": mem_cards,
            "aplay_probe_status": sound_list["status"],
            "aplay_devices": sound_list["stdout"],
        },
        "network": {
            "interfaces": _linux_network_interfaces(sys_root / "class/net"),
            "pci_controllers": networks,
        },
        "bluetooth": bluetooth,
        "thermal_sensors": temperatures,
        "media_api_probes": media_probes,
        "collection_diagnostics": {
            "lspci_status": lspci["status"],
            "xrandr_status": xrandr_command["status"],
        },
    }


def _linux_network_interfaces(sys_net: Path) -> list[dict[str, Any]]:
    interfaces: list[dict[str, Any]] = []
    try:
        paths = sorted(sys_net.iterdir())
    except OSError:
        return interfaces
    for path in paths:
        if path.name == "lo":
            continue
        interfaces.append({
            "name": path.name,
            "operstate": _read_text(path / "operstate"),
            "speed_mbps": _safe_int(_read_text(path / "speed")),
            "driver": _safe_link_name(path / "device/driver"),
            # MAC address is intentionally never read.
        })
    return interfaces


def _safe_int(value: str | None) -> int | None:
    try:
        return int(value) if value is not None else None
    except ValueError:
        return None


def _as_list(value: Any) -> list[Any]:
    if value is None:
        return []
    return value if isinstance(value, list) else [value]


def _safe_link_name(path: Path) -> str | None:
    try:
        return path.resolve(strict=True).name
    except (OSError, RuntimeError):
        return None


WINDOWS_CIM_SCRIPT = r"""
$ErrorActionPreference = 'Stop'
function Get-List($className) {
    try { return @(Get-CimInstance -ClassName $className -ErrorAction Stop) }
    catch { return @() }
}
$cs = (Get-List 'Win32_ComputerSystem' | Select-Object -First 1)
$bb = (Get-List 'Win32_BaseBoard' | Select-Object -First 1)
$bios = (Get-List 'Win32_BIOS' | Select-Object -First 1)
$cpus = @(Get-List 'Win32_Processor' | ForEach-Object {
    [pscustomobject]@{ name=$_.Name; manufacturer=$_.Manufacturer; cores=$_.NumberOfCores; logical_processors=$_.NumberOfLogicalProcessors; max_clock_mhz=$_.MaxClockSpeed }
})
$memory = @(Get-List 'Win32_PhysicalMemory' | ForEach-Object {
    [pscustomobject]@{ manufacturer=$_.Manufacturer; part_number=$_.PartNumber; capacity_bytes=$_.Capacity; speed_mhz=$_.Speed; configured_speed_mhz=$_.ConfiguredClockSpeed }
})
$pnp = @(Get-List 'Win32_PnPEntity')
$bluetoothAdapters = @($pnp | Where-Object { ($_.PNPClass -eq 'Bluetooth' -or $_.Name -match 'Bluetooth') -and $_.HardwareID } | ForEach-Object {
    $safeIds = @()
    foreach ($id in @($_.HardwareID)) {
        if ($id -match '^(USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}|PCI\\VEN_[0-9A-F]{4}&DEV_[0-9A-F]{4})') { $safeIds += $Matches[1] }
    }
    if ($safeIds.Count -gt 0) {
        [pscustomobject]@{ name=$_.Name; manufacturer=$_.Manufacturer; status=$_.Status; service=$_.Service; config_error=$_.ConfigManagerErrorCode; hardware_ids=$safeIds }
    }
})
$bluetoothDrivers = @(Get-List 'Win32_PnPSignedDriver' | Where-Object { $_.DeviceClass -eq 'BLUETOOTH' -or $_.DeviceName -match 'Bluetooth' } | ForEach-Object {
    $safeId = $null
    if ($_.DeviceID -match '^(USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}|PCI\\VEN_[0-9A-F]{4}&DEV_[0-9A-F]{4})') { $safeId = $Matches[1] }
    if ($safeId) {
        [pscustomobject]@{ hardware_id=$safeId; device_name=$_.DeviceName; provider=$_.DriverProviderName; version=$_.DriverVersion; date=$_.DriverDate; inf=$_.InfName }
    }
})
$serviceNames = @('bthserv','BTAGService','BthAvctpSvc','AudioSrv','AudioEndpointBuilder')
$bluetoothServices = @(Get-List 'Win32_Service' | Where-Object { $serviceNames -contains $_.Name } | ForEach-Object {
    [pscustomobject]@{ name=$_.Name; state=$_.State; start_mode=$_.StartMode }
})
$audioEndpointCount = @($pnp | Where-Object { $_.PNPClass -eq 'AudioEndpoint' }).Count
$gpus = @(Get-List 'Win32_VideoController' | ForEach-Object {
    $hardwareId = $null
    if ($_.PNPDeviceID -match '^(PCI\\[^\\]+)') { $hardwareId = $Matches[1] }
    [pscustomobject]@{ name=$_.Name; video_processor=$_.VideoProcessor; adapter_ram_bytes=$_.AdapterRAM; driver_version=$_.DriverVersion; driver_date=$_.DriverDate; current_width=$_.CurrentHorizontalResolution; current_height=$_.CurrentVerticalResolution; current_refresh_hz=$_.CurrentRefreshRate; pnp_id=$hardwareId; status=$_.Status }
})
$monitors = @(Get-List 'Win32_DesktopMonitor' | ForEach-Object {
    [pscustomobject]@{ name=$_.Name; manufacturer=$_.MonitorManufacturer; width=$_.ScreenWidth; height=$_.ScreenHeight; status=$_.Status }
})
$disks = @(Get-List 'Win32_DiskDrive' | ForEach-Object {
    [pscustomobject]@{ model=$_.Model; manufacturer=$_.Manufacturer; interface_type=$_.InterfaceType; media_type=$_.MediaType; size_bytes=$_.Size; firmware=$_.FirmwareRevision }
})
$audio = @(Get-List 'Win32_SoundDevice' | ForEach-Object {
    [pscustomobject]@{ name=$_.Name; manufacturer=$_.Manufacturer; status=$_.Status }
})
$network = @(Get-List 'Win32_NetworkAdapter' | Where-Object { $_.PhysicalAdapter -eq $true } | ForEach-Object {
    [pscustomobject]@{ name=$_.Name; manufacturer=$_.Manufacturer; speed_bps=$_.Speed; net_enabled=$_.NetEnabled; adapter_type=$_.AdapterType }
})
$thermal = @()
try {
    $thermal = @(Get-CimInstance -Namespace 'root/wmi' -ClassName 'MSAcpi_ThermalZoneTemperature' -ErrorAction Stop | ForEach-Object {
        [pscustomobject]@{ name=$_.InstanceName; current_c=([double]$_.CurrentTemperature / 10.0 - 273.15) }
    })
} catch { $thermal = @() }
$biosVersion = $null
if ($bios) { $biosVersion = ($bios.SMBIOSBIOSVersion -join '; ') }
$physicalMemoryBytes = 0
foreach ($item in $memory) { if ($item.capacity_bytes) { $physicalMemoryBytes += [double]$item.capacity_bytes } }
[pscustomobject]@{
    identity = [pscustomobject]@{ manufacturer=$cs.Manufacturer; model=$cs.Model; product_version=$cs.SystemSKUNumber; system_type=$cs.SystemType; board_manufacturer=$bb.Manufacturer; board_product=$bb.Product; board_version=$bb.Version; bios_manufacturer=$bios.Manufacturer; bios_version=$biosVersion; bios_release_date=$bios.ReleaseDate }
    cpu = $cpus
    memory = [pscustomobject]@{ installed_total_bytes=$physicalMemoryBytes; dimms=$memory }
    gpu = $gpus
    monitors = $monitors
    disks = $disks
    audio = $audio
    network = $network
    bluetooth = [pscustomobject]@{ adapters=$bluetoothAdapters; drivers=$bluetoothDrivers; services=$bluetoothServices; audio_endpoint_count=$audioEndpointCount; paired_device_names_or_addresses_collected=$false }
    thermal = $thermal
} | ConvertTo-Json -Depth 7 -Compress
"""


def _pci_ids_from_pnp_id(value: str | None) -> dict[str, str] | None:
    if not value:
        return None
    fields: dict[str, str] = {}
    for key, pattern in (
        ("vendor_id", r"VEN_([0-9A-F]{4})"),
        ("device_id", r"DEV_([0-9A-F]{4})"),
        ("subsystem_id", r"SUBSYS_([0-9A-F]{8})"),
    ):
        match = re.search(pattern, value, re.IGNORECASE)
        if match:
            fields[key] = match.group(1).lower()
    return fields or None


def _safe_windows_hardware_id(value: str | None) -> str | None:
    if not value:
        return None
    match = re.match(r"^(USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}|PCI\\VEN_[0-9A-F]{4}&DEV_[0-9A-F]{4})", value, re.IGNORECASE)
    return match.group(1).upper() if match else None


def _collect_windows() -> dict[str, Any]:
    shell = shutil.which("powershell.exe") or shutil.which("pwsh") or shutil.which("powershell")
    if not shell:
        return {
            "platform": "Windows",
            "collection_error": "PowerShell was not found; install/use Windows PowerShell or PowerShell 7 and rerun.",
            "device_identity": {}, "cpu": {}, "memory": {}, "graphics": [], "display": {},
            "storage": [], "audio": [], "network": {}, "bluetooth": {"status": "NOT_PROBED"}, "thermal_sensors": [],
            "media_api_probes": {"dxva": {"status": "NOT_PROBED", "verification": "NOT_PERFORMANCE_VERIFIED"}},
        }
    command = _run_command([shell, "-NoLogo", "-NoProfile", "-NonInteractive", "-Command", WINDOWS_CIM_SCRIPT], timeout=25.0)
    try:
        raw = json.loads(command["stdout"])
    except (json.JSONDecodeError, TypeError):
        return {
            "platform": "Windows",
            "collection_error": "PowerShell/CIM inventory did not return valid JSON.",
            "powershell_status": command["status"],
            "device_identity": {}, "cpu": {}, "memory": {}, "graphics": [], "display": {},
            "storage": [], "audio": [], "network": {}, "bluetooth": {"status": "NOT_PROBED"}, "thermal_sensors": [],
            "media_api_probes": {"dxva": {"status": "NOT_PROBED", "verification": "NOT_PERFORMANCE_VERIFIED"}},
        }

    identity = raw.get("identity") or {}
    identity_fields = {
        "system_vendor": _field(identity.get("manufacturer"), "Windows CIM Win32_ComputerSystem"),
        "product_name": _field(identity.get("model"), "Windows CIM Win32_ComputerSystem"),
        "product_version": _field(identity.get("product_version"), "Windows CIM Win32_ComputerSystem SystemSKUNumber"),
        "system_type": _field(identity.get("system_type"), "Windows CIM Win32_ComputerSystem"),
        "board_vendor": _field(identity.get("board_manufacturer"), "Windows CIM Win32_BaseBoard"),
        "board_name": _field(identity.get("board_product"), "Windows CIM Win32_BaseBoard"),
        "board_version": _field(identity.get("board_version"), "Windows CIM Win32_BaseBoard"),
        "bios_vendor": _field(identity.get("bios_manufacturer"), "Windows CIM Win32_BIOS"),
        "bios_version": _field(identity.get("bios_version"), "Windows CIM Win32_BIOS"),
        "bios_date": _field(identity.get("bios_release_date"), "Windows CIM Win32_BIOS"),
    }
    cpu_items = _as_list(raw.get("cpu"))
    first_cpu = cpu_items[0] if cpu_items else {}
    cpu = {
        "model": _field(first_cpu.get("name"), "Windows CIM Win32_Processor"),
        "vendor": _field(first_cpu.get("manufacturer"), "Windows CIM Win32_Processor"),
        "physical_cores": _field(first_cpu.get("cores"), "Windows CIM Win32_Processor"),
        "logical_processors": _field(first_cpu.get("logical_processors"), "Windows CIM Win32_Processor"),
        "max_clock_mhz": _field(first_cpu.get("max_clock_mhz"), "Windows CIM Win32_Processor"),
        "architecture": _field(platform.machine() or None, "platform.machine()"),
    }
    memory_raw = raw.get("memory") or {}
    dimms = _as_list(memory_raw.get("dimms"))
    memory = {
        "installed_total_mib": _field(round(float(memory_raw.get("installed_total_bytes") or 0) / (1024 * 1024), 1) if memory_raw.get("installed_total_bytes") else None, "Windows CIM Win32_PhysicalMemory"),
        "dimms": [{key: item.get(key) for key in ("manufacturer", "part_number", "capacity_bytes", "speed_mhz", "configured_speed_mhz")} for item in dimms],
    }
    graphics: list[dict[str, Any]] = []
    current_modes: list[dict[str, Any]] = []
    for item in _as_list(raw.get("gpu")):
        graphics.append({
            "name": item.get("name"),
            "video_processor": item.get("video_processor"),
            "adapter_ram_bytes_driver_reported": item.get("adapter_ram_bytes"),
            "driver_version": item.get("driver_version"),
            "driver_date": item.get("driver_date"),
            "pci_ids": _pci_ids_from_pnp_id(item.get("pnp_id")),
            "status": item.get("status"),
            "source": "Windows CIM Win32_VideoController",
        })
        width, height, refresh = item.get("current_width"), item.get("current_height"), item.get("current_refresh_hz")
        if width and height:
            current_modes.append({"resolution": f"{width}x{height}", "refresh_hz": refresh, "source": "driver-reported current mode"})
    monitors = _as_list(raw.get("monitors"))
    display = {
        "current_modes_observed": current_modes,
        "monitor_records": monitors,
        "mode_limit": "Win32_VideoController reports current mode; it does not prove panel-native mode or every supported refresh mode.",
    }
    network_records = _as_list(raw.get("network"))
    bluetooth_raw = raw.get("bluetooth") or {}
    bluetooth_adapters = []
    for item in _as_list(bluetooth_raw.get("adapters")):
        hardware_ids = [
            safe_id for safe_id in (_safe_windows_hardware_id(value) for value in _as_list(item.get("hardware_ids")))
            if safe_id
        ]
        if hardware_ids:
            bluetooth_adapters.append({
                "name": item.get("name"),
                "manufacturer": item.get("manufacturer"),
                "status": item.get("status"),
                "service": item.get("service"),
                "config_manager_error_code": item.get("config_error"),
                "hardware_ids": sorted(set(hardware_ids)),
            })
    bluetooth_drivers = []
    for item in _as_list(bluetooth_raw.get("drivers")):
        hardware_id = _safe_windows_hardware_id(item.get("hardware_id"))
        if hardware_id:
            bluetooth_drivers.append({
                "hardware_id": hardware_id,
                "device_name": item.get("device_name"),
                "provider": item.get("provider"),
                "version": item.get("version"),
                "date": item.get("date"),
                "inf": item.get("inf"),
            })
    return {
        "platform": "Windows",
        "device_identity": identity_fields,
        "cpu": cpu,
        "memory": memory,
        "graphics": graphics,
        "display": display,
        "storage": _as_list(raw.get("disks")),
        "audio": _as_list(raw.get("audio")),
        "network": {"adapters": network_records},
        "bluetooth": {
            "collection_status": "OBSERVED" if command["status"] == "OK" else "PARTIAL",
            "adapters": bluetooth_adapters,
            "drivers": bluetooth_drivers,
            "services": _as_list(bluetooth_raw.get("services")),
            "audio_endpoint_count": bluetooth_raw.get("audio_endpoint_count"),
            "paired_device_names_or_addresses_collected": False,
            "a2dp_audio_performance": "NOT_MEASURED",
        },
        "thermal_sensors": _as_list(raw.get("thermal")),
        "media_api_probes": {
            "dxva": {
                "status": "NOT_PROBED_BY_THIS_COLLECTOR",
                "verification": "NOT_PERFORMANCE_VERIFIED",
                "note": "GPU names and Windows driver versions do not establish DXVA codec-profile support or playback performance.",
            },
            "ffmpeg_build": _collect_ffmpeg_build(),
        },
        "collection_diagnostics": {"powershell_status": command["status"]},
    }


def _collect_ffmpeg_build() -> dict[str, Any]:
    executable = shutil.which("ffmpeg")
    if not executable:
        return {"status": "UTILITY_NOT_INSTALLED", "compiled_hardware_accelerators": []}
    command = _run_command([executable, "-hide_banner", "-hwaccels"], timeout=8.0)
    values: list[str] = []
    started = False
    for line in command["stdout"].splitlines():
        stripped = line.strip()
        if stripped.casefold().startswith("hardware acceleration methods"):
            started = True
            continue
        if started and stripped and re.fullmatch(r"[A-Za-z0-9_+-]+", stripped):
            values.append(stripped)
    return {
        "status": command["status"],
        "compiled_hardware_accelerators": sorted(set(values)),
        "note": "Compiled FFmpeg backends are not proof that this GPU/driver can use them.",
    }


def _collect_other() -> dict[str, Any]:
    return {
        "platform": platform.system() or "unknown",
        "collection_error": "This collector currently supports Linux and Windows only.",
        "device_identity": {}, "cpu": {}, "memory": {}, "graphics": [], "display": {},
        "storage": [], "audio": [], "network": {}, "bluetooth": {"collection_status": "NOT_PROBED"}, "thermal_sensors": [],
        "media_api_probes": {"status": "NOT_PROBED", "verification": "NOT_PERFORMANCE_VERIFIED"},
    }


def _field_value(section: dict[str, Any], key: str) -> Any:
    value = section.get(key)
    return value.get("value") if isinstance(value, dict) else value


def _assess_coverage(collected: dict[str, Any]) -> dict[str, Any]:
    identity = collected.get("device_identity") or {}
    cpu = collected.get("cpu") or {}
    memory = collected.get("memory") or {}
    display = collected.get("display") or {}
    missing: list[str] = []
    graphics = collected.get("graphics") or []
    pci_identity = any(
        (item.get("vendor_id") and item.get("device_id"))
        or (item.get("pci_ids") and item["pci_ids"].get("vendor_id") and item["pci_ids"].get("device_id"))
        for item in graphics
    )
    variant_detail = _field_value(identity, "product_version") or _field_value(identity, "board_name")
    checks = [
        ("system vendor", _field_value(identity, "system_vendor")),
        ("system model/product", _field_value(identity, "product_name")),
        ("board/model variant detail", variant_detail),
        ("CPU model", _field_value(cpu, "model")),
        ("memory capacity", _field_value(memory, "os_visible_total_mib") or _field_value(memory, "installed_total_mib")),
        ("GPU PCI identity", pci_identity),
        ("display mode or connector inventory", bool(display.get("active_modes_observed") or display.get("current_modes_observed") or display.get("drm_connectors") or display.get("monitor_records"))),
    ]
    for label, value in checks:
        if value is None or value is False or value == "":
            missing.append(label)
    return {
        "inventory_status": "IDENTITY_COMPLETE" if not missing else "PARTIAL",
        "required_identity_fields_missing": missing,
        "note": "Identity completeness is not media capability or performance certification.",
    }


def collect_report() -> dict[str, Any]:
    system = platform.system()
    if system == "Linux":
        collected = _collect_linux()
    elif system == "Windows":
        collected = _collect_windows()
    else:
        collected = _collect_other()
    coverage = _assess_coverage(collected)
    return {
        "schema_version": SCHEMA_VERSION,
        "report_type": REPORT_TYPE,
        "generated_at_utc": _utc_now(),
        "collector": {
            "name": "tools/g560_hardware_report.py",
            "version": COLLECTOR_VERSION,
            "platform": collected.get("platform", system),
            "platform_release": platform.release(),
            "python_version": platform.python_version(),
            "requires_elevation": False,
            "network_access": False,
            "machine_changes": False,
        },
        "privacy": {
            "serial_numbers_collected": False,
            "system_uuid_collected": False,
            "host_name_collected": False,
            "user_name_collected": False,
            "mac_addresses_collected": False,
            "ip_addresses_collected": False,
            "bluetooth_controller_addresses_collected": False,
            "paired_bluetooth_device_names_or_addresses_collected": False,
            "note": "Review the generated JSON/Markdown before sharing; optional utility output is bounded and local-only.",
        },
        "coverage": coverage,
        "hardware": collected,
        "media_capability_and_performance": {
            "hardware_decode": "NOT_VERIFIED",
            "fhd_1920x1080_60fps": "NOT_MEASURED",
            "uhd_3840x2160": "NOT_MEASURED",
            "bluetooth_a2dp_music_playback": "NOT_MEASURED",
            "note": "Inventory and driver-advertised API profiles do not prove sustained decode/render performance or Bluetooth audio playback.",
        },
        "acceptance_target_reference": {
            "fhd": {
                "codec": "H.264/AVC",
                "width_px": 1920,
                "height_px": 1080,
                "fps": 60,
                "duration_seconds_minimum": 3600,
                "dropped_frames_maximum": 0,
                "stutter_events_maximum": 0,
                "audio_underruns_maximum": 0,
                "av_sync_drift_maximum_ms": 40,
            },
            "uhd": {
                "resolution": "3840x2160",
                "fps": None,
                "status": "FPS_AND_TARGET_HARDWARE_REQUIRE_USER_CONFIRMATION",
            },
            "bluetooth_audio_proposed": {
                "role": "ZEROOS A2DP source to earbuds/headphones",
                "baseline_codec": "SBC (subject to adapter/earbud interoperability test)",
                "playback_soak_seconds": 3600,
                "dropouts_maximum": 0,
                "unexpected_disconnects_maximum": 0,
                "audio_underruns_maximum": 0,
                "status": "PROPOSED_ACCEPTANCE_PENDING_PHYSICAL_TEST_AND_USER_APPROVAL",
            },
        },
        "limitations": [
            "This report is an inventory snapshot, not a playback benchmark or certification report.",
            "Linux VA-API profiles are driver-reported capabilities only; a physical decode-and-present test is still required.",
            "Windows GPU inventory does not enumerate or prove DXVA codec-profile support in this collector.",
            "Current display mode is not necessarily the panel's native mode or every mode supported by the connector.",
            "A temperature snapshot does not establish a sustained thermal result.",
            "Bluetooth adapter/service inventory does not prove pairing, A2DP profile negotiation, music output, or dropout-free playback.",
            "Network adapters and link speed do not establish internet throughput or zero buffering.",
            "Missing data is left null/unknown; the collector never guesses model, codec support, or performance.",
        ],
    }


def _display_value(value: Any) -> str:
    if value is None or value == "":
        return "UNKNOWN"
    if isinstance(value, (dict, list)):
        return json.dumps(value, sort_keys=True, ensure_ascii=False)
    return str(value)


def render_markdown(report: dict[str, Any]) -> str:
    hardware = report["hardware"]
    identity = hardware.get("device_identity") or {}
    cpu = hardware.get("cpu") or {}
    memory = hardware.get("memory") or {}
    media = report["media_capability_and_performance"]
    lines = [
        "# ZEROOS Hardware Inventory Report",
        "",
        f"- **Generated (UTC):** {report['generated_at_utc']}",
        f"- **Inventory status:** {report['coverage']['inventory_status']}",
        f"- **Platform:** {hardware.get('platform', 'unknown')} {report['collector'].get('platform_release', '')}",
        "- **Certification:** NOT AWARDED (inventory-only report)",
        "",
        "> Review this report before sharing. It intentionally excludes serial numbers, UUIDs, host names, user names, MAC addresses, and IP addresses.",
        "",
        "## System identity",
        "",
        "| Field | Observed value |",
        "|---|---|",
    ]
    for label, key in (
        ("System vendor", "system_vendor"),
        ("Product/model", "product_name"),
        ("Product version", "product_version"),
        ("Board vendor", "board_vendor"),
        ("Board name", "board_name"),
        ("BIOS vendor", "bios_vendor"),
        ("BIOS version", "bios_version"),
        ("BIOS date", "bios_date"),
    ):
        value = identity.get(key)
        lines.append(f"| {label} | {_display_value(_field_value(identity, key))} |")
    lines += ["", "## CPU and memory", "", "| Field | Observed value |", "|---|---|"]
    for label, section, key in (
        ("CPU model", cpu, "model"),
        ("CPU vendor", cpu, "vendor"),
        ("Architecture", cpu, "architecture"),
        ("Logical processors", cpu, "logical_processors"),
        ("Physical cores observed", cpu, "physical_cores_observed"),
        ("OS-visible memory MiB", memory, "os_visible_total_mib"),
        ("Installed memory MiB", memory, "installed_total_mib"),
    ):
        lines.append(f"| {label} | {_display_value(_field_value(section, key))} |")
    lines += ["", "## Graphics adapters", ""]
    graphics = hardware.get("graphics") or []
    if graphics:
        lines += ["| Adapter | PCI IDs | Driver |", "|---|---|---|"]
        for gpu in graphics:
            ids = f"{gpu.get('vendor_id', '')}:{gpu.get('device_id', '')}"
            if gpu.get("pci_ids"):
                ids = json.dumps(gpu["pci_ids"], sort_keys=True)
            name = gpu.get("name_from_lspci") or gpu.get("name") or gpu.get("pci_address") or "UNKNOWN"
            lines.append(f"| {name} | {ids} | {gpu.get('driver') or gpu.get('driver_version') or 'UNKNOWN'} |")
    else:
        lines.append("No graphics adapter identity was observed.")
    lines += ["", "## Display", ""]
    active_modes = (hardware.get("display") or {}).get("active_modes_observed") or (hardware.get("display") or {}).get("current_modes_observed") or []
    lines.append(f"Current mode(s) observed: `{_display_value(active_modes)}`")
    lines.append("")
    lines.append(f"Display detail: `{_display_value(hardware.get('display'))}`")
    bluetooth = hardware.get("bluetooth") or {}
    lines += ["", "## Bluetooth / earbuds", ""]
    bt_adapters = bluetooth.get("adapters") or []
    if bt_adapters:
        for adapter in bt_adapters:
            lines.append(f"- Adapter: `{_display_value(adapter)}`")
    else:
        lines.append("No Bluetooth controller adapter was identified by this collector; inspect the diagnostics and driver state.")
    lines.append(f"- Bluetooth details: `{_display_value(bluetooth)}`")
    lines.append("- Pairing/A2DP audio playback: **NOT TESTED** by this inventory tool.")
    lines += ["", "## Decoder/API probes", "", f"`{_display_value(hardware.get('media_api_probes'))}`", ""]
    lines += [
        "## Media performance status",
        "",
        f"- Hardware decode: **{media['hardware_decode']}**",
        f"- FHD 1920x1080 at 60 FPS: **{media['fhd_1920x1080_60fps']}**",
        f"- UHD 3840x2160: **{media['uhd_3840x2160']}**",
        f"- Bluetooth A2DP music playback: **{media['bluetooth_a2dp_music_playback']}**",
        "- This inventory cannot pass the playback acceptance gate.",
        "",
        "## Missing identity fields",
        "",
    ]
    missing = report["coverage"].get("required_identity_fields_missing") or []
    lines.append("None." if not missing else "- " + "\n- ".join(missing))
    lines += ["", "## Limitations", ""]
    lines.extend(f"- {item}" for item in report.get("limitations", []))
    lines += ["", "The JSON file beside this document is the structured report. Do not edit its values before review.", ""]
    return "\n".join(lines)


def _write_atomic(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name(path.name + ".tmp")
    temp.write_text(content, encoding="utf-8")
    temp.replace(path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--output",
        type=Path,
        default=ROOT / "build" / "g560_hardware_inventory.json",
        help="JSON report path (a Markdown sibling is written automatically)",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="return exit code 2 if required identity fields are missing; reports are still written",
    )
    args = parser.parse_args(argv)
    try:
        report = collect_report()
        json_text = json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False) + "\n"
        markdown_text = render_markdown(report)
        _write_atomic(args.output, json_text)
        markdown_path = args.output.with_suffix(".md")
        _write_atomic(markdown_path, markdown_text)
    except (OSError, CollectionError, TypeError, ValueError) as exc:
        print(f"hardware inventory report failed: {exc}", file=sys.stderr)
        return 2
    print(f"ZEROOS hardware inventory status: {report['coverage']['inventory_status']}")
    print(f"JSON report: {args.output}")
    print(f"Markdown report: {markdown_path}")
    print("Playback performance/certification: NOT MEASURED")
    if args.strict and report["coverage"]["inventory_status"] != "IDENTITY_COMPLETE":
        print("strict inventory check: missing identity fields: " + ", ".join(report["coverage"]["required_identity_fields_missing"]), file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
