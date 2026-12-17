#!/usr/bin/env python3
"""Bind Stage 1 H4 race-run logs to the source, ELF, ISO, and QEMU."""
from __future__ import annotations

import argparse
import json
import platform
import re
import shutil
import subprocess
import sys
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from check_scheduler_race_log import RaceLogError, validate_h4_log
from evidence_common import ROOT, EvidenceError, current_commit, sha256_file, source_tree_sha256

MANIFEST_NAME = "scheduler_race_certification_manifest.json"
PROVENANCE_NOTE = (
    "Locally generated manifest; not a cryptographic signature. A non-PR CI run may "
    "attach a GitHub build-provenance attestation to this manifest."
)


def _utc_now() -> str:
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")


def _timestamp(value: str) -> str:
    try:
        parsed = datetime.fromisoformat(value.replace("Z", "+00:00"))
    except ValueError as exc:
        raise EvidenceError("started-at must be an ISO-8601 timestamp") from exc
    if parsed.tzinfo is None:
        raise EvidenceError("started-at must include a timezone")
    return value


def _record_file(base: Path, path: Path) -> dict[str, str]:
    if not path.is_file():
        raise EvidenceError(f"required retained evidence is missing: {path}")
    try:
        relative = path.resolve().relative_to(base.resolve()).as_posix()
    except ValueError as exc:
        raise EvidenceError(f"evidence file is outside the build directory: {path}") from exc
    return {"path": relative, "sha256": sha256_file(path)}


def _git_dirty() -> bool:
    try:
        result = subprocess.run(
            ["git", "status", "--porcelain", "--untracked-files=normal"],
            cwd=ROOT, capture_output=True, check=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        raise EvidenceError("cannot inspect repository status") from exc
    return bool(result.stdout.strip())


def _qemu_version(binary: Path) -> str:
    result = subprocess.run(
        [str(binary), "--version"], cwd=ROOT, capture_output=True,
        text=True, check=False,
    )
    lines = (result.stdout or result.stderr).strip().splitlines()
    if result.returncode != 0 or not lines:
        raise EvidenceError("cannot identify the QEMU executable/version")
    return lines[0]


def _qemu_args(base: Path, run_dir: Path, smp: int) -> list[str]:
    return [
        "-smp", str(smp),
        "-m", "2048",
        "-cdrom", str((base / "zeroos.iso").resolve()),
        "-netdev", "user,id=net0",
        "-device", "rtl8139,netdev=net0",
        "-serial", f"file:{(run_dir / 'serial.log').resolve()}",
        "-display", "none",
        "-no-reboot",
        "-no-shutdown",
        "-debugcon", f"file:{(run_dir / 'debug.log').resolve()}",
        "-global", "isa-debugcon.iobase=0xe9",
        "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
        "-d", "guest_errors,cpu_reset",
        "-D", str((run_dir / "qemu.log").resolve()),
    ]


def create_manifest(build_dir: Path, evidence_dir: Path, timeout_seconds: int,
                    started_at: str) -> Path:
    base = build_dir.resolve() if build_dir.is_absolute() else (ROOT / build_dir).resolve()
    evidence = evidence_dir.resolve() if evidence_dir.is_absolute() else (ROOT / evidence_dir).resolve()
    try:
        evidence.relative_to(base)
    except ValueError as exc:
        raise EvidenceError("evidence directory must remain inside the build directory") from exc
    if timeout_seconds < 60:
        raise EvidenceError("timeout_seconds must be >= 60")

    kernel = base / "zeroos.elf"
    iso = base / "zeroos.iso"
    for artifact in (kernel, iso):
        if not artifact.is_file():
            raise EvidenceError(f"required build artifact is missing: {artifact}")

    commit = current_commit()
    dirty = _git_dirty()
    build_revision = commit[:7] + ("-dirty" if dirty else "")
    try:
        kernel_bytes = kernel.read_bytes()
    except OSError as exc:
        raise EvidenceError("cannot read the linked kernel image") from exc
    if build_revision.encode("ascii") not in kernel_bytes:
        raise EvidenceError(f"kernel is not bound to current build revision {build_revision}")

    qemu_name = shutil.which("qemu-system-x86_64")
    timeout_name = shutil.which("timeout")
    if not qemu_name or not timeout_name:
        raise EvidenceError("QEMU and GNU timeout must be available on PATH")
    qemu = Path(qemu_name).resolve()
    timeout = Path(timeout_name).resolve()

    run_records: list[dict[str, Any]] = []
    for smp in (2, 4):
        run_dir = evidence / f"smp-{smp}"
        serial = run_dir / "serial.log"
        debug = run_dir / "debug.log"
        qemu_log = run_dir / "qemu.log"
        timeout_log = run_dir / "timeout.log"
        stdout_log = run_dir / "stdout.log"
        status_text = timeout_log.read_text(encoding="utf-8", errors="replace")
        statuses = re.findall(r"^ZEROOS_QEMU_STATUS=([0-9]+)$", status_text, re.MULTILINE)
        if statuses != ["33"]:
            raise EvidenceError(
                f"smp={smp}: expected exactly one guest debug-exit status 33, found {statuses}"
            )
        if "timeout: sending signal TERM to command" in status_text:
            raise EvidenceError(f"smp={smp}: QEMU was stopped by the timeout supervisor")

        try:
            serial_text = serial.read_text(encoding="utf-8", errors="replace")
            test_result = validate_h4_log(serial_text, smp)
        except (OSError, RaceLogError) as exc:
            raise EvidenceError(f"smp={smp}: H4 serial gate failed: {exc}") from exc
        try:
            debug_text = debug.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            raise EvidenceError(f"smp={smp}: debug log is missing") from exc
        if "B" not in debug_text or "L" not in debug_text:
            raise EvidenceError(f"smp={smp}: debug log lacks 32-bit/long-mode entry markers")

        args = _qemu_args(base, run_dir, smp)
        command = [
            str(timeout), "--verbose", "--kill-after=5s", f"{timeout_seconds}s",
            str(qemu), *args,
        ]
        run_records.append({
            "smp": smp,
            "exit_status": 33,
            "expected_exit_status": 33,
            "timeout_seconds": timeout_seconds,
            "environment": {"LC_ALL": "C"},
            "command": command,
            "qemu_arguments": args,
            "result": test_result,
            "logs": {
                "serial": _record_file(base, serial),
                "debug": _record_file(base, debug),
                "qemu": _record_file(base, qemu_log),
                "timeout_supervisor": _record_file(base, timeout_log),
                "stdout": _record_file(base, stdout_log),
            },
        })

    manifest = {
        "schema_version": 1,
        "manifest_type": "zeroos-stage1-scheduler-race-manifest",
        "run_id": evidence.name,
        "started_at_utc": _timestamp(started_at),
        "completed_at_utc": _utc_now(),
        "provenance": PROVENANCE_NOTE,
        "source": {
            "commit_sha": commit,
            "working_tree_dirty": dirty,
            "build_revision": build_revision,
            "source_tree_sha256": source_tree_sha256(),
        },
        "build": {
            "kernel_path": "zeroos.elf",
            "kernel_sha256": sha256_file(kernel),
            "iso_path": "zeroos.iso",
            "iso_sha256": sha256_file(iso),
        },
        "qemu": {
            "executable_path": str(qemu),
            "executable_sha256": sha256_file(qemu),
            "version": _qemu_version(qemu),
            "host_platform": platform.platform(),
            "architecture": "x86_64",
            "machine": "QEMU default PC machine (version and arguments recorded)",
            "vcpus": [2, 4],
            "runs": run_records,
        },
    }
    target = evidence / MANIFEST_NAME
    if target.exists():
        raise EvidenceError(f"refusing to overwrite existing evidence manifest: {target}")
    target.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return target


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    parser.add_argument("--timeout", required=True, type=int)
    parser.add_argument("--started-at", required=True)
    args = parser.parse_args()
    try:
        manifest = create_manifest(args.build_dir, args.evidence_dir,
                                   args.timeout, args.started_at)
    except (EvidenceError, OSError) as exc:
        print(f"create_scheduler_race_manifest: FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"create_scheduler_race_manifest: PASS: {manifest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
