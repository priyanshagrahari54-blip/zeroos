#!/usr/bin/env python3
"""Create and validate a reproducible manifest for real QEMU boot-gate runs."""

from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import uuid
from datetime import datetime, timezone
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
MANIFEST_TYPE = "zeroos-qemu-boot-manifest"
MANIFEST_NAME = "qemu_certification_manifest.json"
PROVENANCE_TEXT = (
    "local-script-generated; manifest is unsigned; verify the external GitHub artifact attestation before certification"
)
RUN_KEYS = {
    "iteration", "command_args", "timeout_status", "serial_log", "debug_log",
    "qemu_log", "timeout_log", "milestone_assertion", "debug_markers",
}
LOG_KEYS = {"path", "sha256"}
TOP_KEYS = {
    "schema_version", "manifest_type", "run_id", "started_at_utc", "completed_at_utc",
    "provenance", "source", "build", "qemu", "milestone_gate", "runs",
}
SOURCE_KEYS = {"commit_sha", "source_tree_sha256"}
BUILD_KEYS = {"kernel_path", "kernel_sha256", "iso_path", "iso_sha256", "build_revision"}
QEMU_KEYS = {
    "executable_path", "executable_sha256", "version", "host_platform", "architecture",
    "machine_type", "smp", "iterations", "timeout_seconds", "certification_eligible",
}
MILESTONE_KEYS = {"path", "sha256", "required_count"}
SHA_RE = re.compile(r"^[0-9a-f]{64}$")


def _utc_now() -> str:
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")


def _timestamp(value: Any, name: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise EvidenceError(f"{name} must be an ISO-8601 timestamp")
    try:
        parsed = datetime.fromisoformat(value.replace("Z", "+00:00"))
    except ValueError as exc:
        raise EvidenceError(f"{name} must be an ISO-8601 timestamp") from exc
    if parsed.tzinfo is None:
        raise EvidenceError(f"{name} must include a timezone")
    return value


def _exact_object(value: Any, keys: set[str], name: str) -> dict[str, Any]:
    if not isinstance(value, dict):
        raise EvidenceError(f"{name} must be an object")
    missing = sorted(keys - set(value))
    extra = sorted(set(value) - keys)
    if missing or extra:
        details = []
        if missing:
            details.append("missing fields: " + ", ".join(missing))
        if extra:
            details.append("unknown fields: " + ", ".join(extra))
        raise EvidenceError(f"{name}: " + "; ".join(details))
    return value


def _nonempty(value: Any, name: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise EvidenceError(f"{name} must be a non-empty string")
    return value.strip()


def _integer(value: Any, name: str, minimum: int = 0) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or value < minimum:
        raise EvidenceError(f"{name} must be an integer >= {minimum}")
    return value


def _safe_build_path(base: Path, relative: Any, name: str) -> Path:
    value = _nonempty(relative, name)
    rel = Path(value)
    if rel.is_absolute() or ".." in rel.parts:
        raise EvidenceError(f"{name} must stay under the build directory")
    resolved = (base / rel).resolve()
    try:
        resolved.relative_to(base.resolve())
    except ValueError as exc:
        raise EvidenceError(f"{name} escapes the build directory") from exc
    return resolved


def _log_record(base: Path, path: Path) -> dict[str, str]:
    try:
        relative = path.resolve().relative_to(base.resolve()).as_posix()
    except ValueError as exc:
        raise EvidenceError(f"QEMU log {path} is outside the build directory") from exc
    if not path.is_file():
        raise EvidenceError(f"required QEMU log is missing: {relative}")
    return {"path": relative, "sha256": sha256_file(path)}


def _current_revision(commit: str) -> str:
    try:
        status = subprocess.run(
            ["git", "status", "--porcelain", "--untracked-files=normal"],
            cwd=ROOT, capture_output=True, check=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError) as exc:
        raise EvidenceError("cannot inspect repository dirtiness for QEMU build binding") from exc
    return commit[:7] + ("-dirty" if status.strip() else "")


def _resolve_milestone_file(value: Path | str) -> tuple[str, Path]:
    candidate = Path(value)
    if candidate.is_absolute():
        resolved = candidate.resolve()
    else:
        resolved = (ROOT / candidate).resolve()
    try:
        relative = resolved.relative_to(ROOT.resolve()).as_posix()
    except ValueError as exc:
        raise EvidenceError("milestone file must remain inside the repository") from exc
    if not resolved.is_file():
        raise EvidenceError(f"milestone file is missing: {relative}")
    return relative, resolved


def _required_boot_gate_passed(serial_log: Path, milestone_file: Path) -> None:
    command = [
        "bash", str(ROOT / "tools/boot_test.sh"), "--serial-log", str(serial_log),
        "--milestones", str(milestone_file),
    ]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 0:
        raise EvidenceError(
            f"boot log failed the current milestone gate ({serial_log.name}): "
            + (result.stdout + result.stderr).strip()
        )


def create_manifest(
    build_dir: Path,
    iterations: int,
    smp: int,
    timeout_seconds: int,
    started_at: str | None = None,
    milestones: Path = Path("tools/boot_milestones.txt"),
) -> Path:
    iterations = _integer(iterations, "iterations", 1)
    smp = _integer(smp, "smp", 1)
    timeout_seconds = _integer(timeout_seconds, "timeout_seconds", 1)
    base = build_dir.resolve() if build_dir.is_absolute() else (ROOT / build_dir).resolve()
    if not base.is_dir():
        raise EvidenceError(f"build directory does not exist: {base}")
    kernel = base / "zeroos.elf"
    iso = base / "zeroos.iso"
    for artifact in (kernel, iso):
        if not artifact.is_file():
            raise EvidenceError(f"required build artifact is missing: {artifact}")

    commit = current_commit()
    tree_hash = source_tree_sha256()
    revision = _current_revision(commit)
    kernel_bytes = kernel.read_bytes()
    if revision.encode("ascii") not in kernel_bytes:
        raise EvidenceError(
            f"kernel ELF is not bound to current build revision {revision}; rebuild before QEMU validation"
        )

    qemu_path = shutil.which("qemu-system-x86_64")
    if not qemu_path:
        raise EvidenceError("qemu-system-x86_64 is not available on PATH")
    qemu_executable = Path(qemu_path).resolve()
    version_result = subprocess.run(
        [str(qemu_executable), "--version"], cwd=ROOT,
        capture_output=True, text=True, check=False,
    )
    version = (version_result.stdout or version_result.stderr).strip().splitlines()
    if version_result.returncode != 0 or not version:
        raise EvidenceError("cannot identify the QEMU executable/version used by this run")

    milestone_relative, milestone_path = _resolve_milestone_file(milestones)
    milestone_text = milestone_path.read_text(encoding="utf-8")
    required_count = sum(
        1 for line in milestone_text.splitlines()
        if line.strip() and not line.lstrip().startswith("#") and not line.startswith("never:")
    )
    if required_count <= 0:
        raise EvidenceError("the QEMU boot milestone list is empty")

    runs: list[dict[str, Any]] = []
    for iteration in range(1, iterations + 1):
        serial = base / f"serial-iteration-{iteration}.log"
        debug = base / f"debug-iteration-{iteration}.log"
        qemu_log = base / f"qemu-iteration-{iteration}.log"
        timeout_log = base / f"timeout-iteration-{iteration}.log"
        _required_boot_gate_passed(serial,milestone_path)
        if not debug.is_file() or not qemu_log.is_file() or not timeout_log.is_file():
            raise EvidenceError(f"iteration {iteration} is missing raw debug/QEMU/timeout logs")
        debug_text = debug.read_text(encoding="utf-8", errors="replace")
        markers = [marker for marker in ("B", "L") if marker in debug_text]
        if markers != ["B", "L"]:
            raise EvidenceError(f"iteration {iteration} lacks 32-bit/long-mode debug markers")
        timeout_text = timeout_log.read_text(encoding="utf-8", errors="replace")
        if "timeout: sending signal TERM to command" not in timeout_text:
            raise EvidenceError(f"iteration {iteration} lacks the supervised timeout marker")
        runs.append({
            "iteration": iteration,
            "command_args": _command_args(base, iso, serial, debug, qemu_log, smp),
            "timeout_status": _recorded_timeout_status(timeout_text),
            "serial_log": _log_record(base, serial),
            "debug_log": _log_record(base, debug),
            "qemu_log": _log_record(base, qemu_log),
            "timeout_log": _log_record(base, timeout_log),
            "milestone_assertion": "PASS",
            "debug_markers": markers,
        })

    eligible = iterations >= 3 and smp >= 2 and timeout_seconds >= 45
    manifest = {
        "schema_version": SCHEMA_VERSION,
        "manifest_type": MANIFEST_TYPE,
        "run_id": str(uuid.uuid4()),
        "started_at_utc": _timestamp(started_at or _utc_now(), "started_at_utc"),
        "completed_at_utc": _utc_now(),
        "provenance": PROVENANCE_TEXT,
        "source": {"commit_sha": commit, "source_tree_sha256": tree_hash},
        "build": {
            "kernel_path": "zeroos.elf",
            "kernel_sha256": sha256_file(kernel),
            "iso_path": "zeroos.iso",
            "iso_sha256": sha256_file(iso),
            "build_revision": revision,
        },
        "qemu": {
            "executable_path": str(qemu_executable),
            "executable_sha256": sha256_file(qemu_executable),
            "version": version[0],
            "host_platform": platform.platform(),
            "architecture": "x86_64",
            "machine_type": "QEMU default PC machine",
            "smp": smp,
            "iterations": iterations,
            "timeout_seconds": timeout_seconds,
            "certification_eligible": eligible,
        },
        "milestone_gate": {
            "path": milestone_relative,
            "sha256": sha256_file(milestone_path),
            "required_count": required_count,
        },
        "runs": runs,
    }
    target = base / MANIFEST_NAME
    target.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return target


def _command_args(base: Path, iso: Path, serial: Path, debug: Path,
                  qemu_log: Path, smp: int) -> list[str]:
    return [
        "-smp", str(smp), "-cdrom", str(iso),
        "-netdev", "user,id=net0", "-device", "rtl8139,netdev=net0",
        "-serial", f"file:{serial}", "-display", "none", "-no-reboot", "-no-shutdown",
        "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
        "-debugcon", f"file:{debug}", "-global", "isa-debugcon.iobase=0xe9",
        "-d", "int,guest_errors,cpu_reset", "-D", str(qemu_log),
    ]


def _recorded_timeout_status(text: str) -> int:
    # The exact QEMU wait status is emitted by the boot wrapper into the timeout
    # log as a provenance line. Older/test logs may not have it; absent values
    # are rejected instead of inferred from a stale file.
    match = re.search(r"ZEROOS_QEMU_TIMEOUT_STATUS=(124|137)\b", text)
    if not match:
        raise EvidenceError("timeout log does not record the QEMU timeout supervisor exit status")
    return int(match.group(1))


def validate_manifest(path: Path, build_dir: Path, *,
                      verify_github_attestation: bool = False,
                      repository: str | None = None) -> dict[str, Any]:
    """Return a neutral state; QEMU certification also requires GitHub attestation."""
    if not path.is_file():
        return {"state": "NOT_PROVIDED", "current": False, "eligible": False, "commit_sha": None, "reason": "no QEMU manifest"}
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
        manifest = _exact_object(raw, TOP_KEYS, "QEMU manifest")
        if (isinstance(manifest["schema_version"], bool) or
                not isinstance(manifest["schema_version"], int) or
                manifest["schema_version"] != SCHEMA_VERSION):
            raise EvidenceError(f"schema_version must be integer {SCHEMA_VERSION}")
        if manifest["manifest_type"] != MANIFEST_TYPE:
            raise EvidenceError(f"manifest_type must be {MANIFEST_TYPE}")
        if not isinstance(manifest["run_id"], str):
            raise EvidenceError("run_id must be a UUID")
        uuid.UUID(manifest["run_id"])
        _timestamp(manifest["started_at_utc"], "started_at_utc")
        _timestamp(manifest["completed_at_utc"], "completed_at_utc")
        provenance = _nonempty(manifest["provenance"], "provenance")
        if provenance != PROVENANCE_TEXT:
            raise EvidenceError("unexpected QEMU manifest provenance statement")
        source = _exact_object(manifest["source"], SOURCE_KEYS, "source")
        commit = source["commit_sha"]
        tree_hash = source["source_tree_sha256"]
        if not is_commit_sha(commit) or not is_sha256(tree_hash):
            raise EvidenceError("source commit/tree hash is malformed")

        expected_commit = current_commit()
        expected_tree = source_tree_sha256()
        if commit != expected_commit or tree_hash != expected_tree:
            return {
                "state": "HISTORICAL_NOT_CURRENT",
                "current": False,
                "eligible": False,
                "commit_sha": commit,
                "reason": "manifest source commit or working-tree hash differs from the current tree",
            }

        base = build_dir.resolve() if build_dir.is_absolute() else (ROOT / build_dir).resolve()
        build = _exact_object(manifest["build"], BUILD_KEYS, "build")
        kernel = _safe_build_path(base, build["kernel_path"], "build.kernel_path")
        iso = _safe_build_path(base, build["iso_path"], "build.iso_path")
        if kernel.name != "zeroos.elf" or iso.name != "zeroos.iso":
            raise EvidenceError("QEMU evidence must bind zeroos.elf and zeroos.iso")
        if not kernel.is_file() or not iso.is_file():
            raise EvidenceError("current QEMU evidence is missing its kernel or ISO")
        if not is_sha256(build["kernel_sha256"]) or sha256_file(kernel) != build["kernel_sha256"]:
            raise EvidenceError("kernel ELF hash does not match QEMU manifest")
        if not is_sha256(build["iso_sha256"]) or sha256_file(iso) != build["iso_sha256"]:
            raise EvidenceError("ISO hash does not match QEMU manifest")
        revision = _current_revision(expected_commit)
        if build["build_revision"] != revision or revision.encode("ascii") not in kernel.read_bytes():
            raise EvidenceError("kernel build revision does not match the current source snapshot")

        qemu = _exact_object(manifest["qemu"], QEMU_KEYS, "qemu")
        executable = Path(_nonempty(qemu["executable_path"], "qemu.executable_path"))
        if not executable.is_absolute() or not executable.is_file():
            raise EvidenceError("QEMU executable path is absent or not absolute")
        if not is_sha256(qemu["executable_sha256"]) or sha256_file(executable) != qemu["executable_sha256"]:
            raise EvidenceError("QEMU executable hash does not match manifest")
        recorded_version = _nonempty(qemu["version"], "qemu.version")
        actual_version = subprocess.run(
            [str(executable), "--version"], cwd=ROOT,
            capture_output=True, text=True, check=False,
        )
        actual_lines = (actual_version.stdout or actual_version.stderr).strip().splitlines()
        if actual_version.returncode != 0 or not actual_lines or actual_lines[0] != recorded_version:
            raise EvidenceError("QEMU version output does not match manifest")
        if qemu["architecture"] != "x86_64" or qemu["machine_type"] != "QEMU default PC machine":
            raise EvidenceError("QEMU architecture/machine type is not the supported manifest profile")
        smp = _integer(qemu["smp"], "qemu.smp", 1)
        iterations = _integer(qemu["iterations"], "qemu.iterations", 1)
        timeout_seconds = _integer(qemu["timeout_seconds"], "qemu.timeout_seconds", 1)
        eligible = iterations >= 3 and smp >= 2 and timeout_seconds >= 45
        if not isinstance(qemu["certification_eligible"], bool) or qemu["certification_eligible"] != eligible:
            raise EvidenceError("qemu.certification_eligible is inconsistent with the recorded test protocol")
        _nonempty(qemu["host_platform"], "qemu.host_platform")

        milestone = _exact_object(manifest["milestone_gate"], MILESTONE_KEYS, "milestone_gate")
        milestone_relative, current_milestone_file = _resolve_milestone_file(
            _nonempty(milestone["path"], "milestone_gate.path")
        )
        if milestone["path"] != milestone_relative:
            raise EvidenceError("milestone_gate.path must be a normalized repository-relative path")
        if not is_sha256(milestone["sha256"]) or sha256_file(current_milestone_file) != milestone["sha256"]:
            raise EvidenceError("QEMU milestone definition hash is stale")
        if _integer(milestone["required_count"], "milestone_gate.required_count", 1) != _required_count(current_milestone_file):
            raise EvidenceError("QEMU required milestone count is stale")

        runs = manifest["runs"]
        if not isinstance(runs, list) or len(runs) != iterations:
            raise EvidenceError("runs must contain one raw evidence set for every iteration")
        validated_serial_logs = []
        for expected_iteration, run_value in enumerate(runs, 1):
            run = _exact_object(run_value, RUN_KEYS, f"runs[{expected_iteration - 1}]")
            if _integer(run["iteration"], "run.iteration", 1) != expected_iteration:
                raise EvidenceError("QEMU iteration numbering must be consecutive starting at 1")
            if not isinstance(run["command_args"], list) or any(not isinstance(arg, str) for arg in run["command_args"]):
                raise EvidenceError("run.command_args must be an array of strings")
            args = run["command_args"]
            if _option(args, "-smp") != str(smp) or Path(_option(args, "-cdrom")).resolve() != iso.resolve():
                raise EvidenceError(f"iteration {expected_iteration} command does not bind SMP/ISO")
            if _option(args, "-display") != "none" or "-no-reboot" not in args or "-no-shutdown" not in args:
                raise EvidenceError(f"iteration {expected_iteration} command is missing headless/no-shutdown flags")
            serial_record = _exact_object(run["serial_log"], LOG_KEYS, "run.serial_log")
            debug_record = _exact_object(run["debug_log"], LOG_KEYS, "run.debug_log")
            qemu_record = _exact_object(run["qemu_log"], LOG_KEYS, "run.qemu_log")
            expected_args = _command_args(
                base, iso,
                _safe_build_path(base, serial_record["path"], "serial_log.path"),
                _safe_build_path(base, debug_record["path"], "debug_log.path"),
                _safe_build_path(base, qemu_record["path"], "qemu_log.path"),
                smp,
            )
            if args != expected_args:
                raise EvidenceError(f"iteration {expected_iteration} QEMU arguments differ from the supported reproducibility profile")
            if run["milestone_assertion"] != "PASS":
                raise EvidenceError(f"iteration {expected_iteration} was not marked as a passing boot gate")
            timeout_status = _integer(run["timeout_status"], "run.timeout_status", 1)
            if timeout_status not in {124, 137}:
                raise EvidenceError(f"iteration {expected_iteration} has an unexpected timeout status")
            if run["debug_markers"] != ["B", "L"]:
                raise EvidenceError(f"iteration {expected_iteration} debug marker record is incomplete")
            for log_key in ("serial_log", "debug_log", "qemu_log", "timeout_log"):
                log = _exact_object(run[log_key], LOG_KEYS, f"runs[{expected_iteration - 1}].{log_key}")
                log_path = _safe_build_path(base, log["path"], f"{log_key}.path")
                if not log_path.is_file() or not is_sha256(log["sha256"]) or sha256_file(log_path) != log["sha256"]:
                    raise EvidenceError(f"iteration {expected_iteration} {log_key} missing or hash mismatch")
            serial_path = _safe_build_path(base, run["serial_log"]["path"], "serial_log.path")
            _required_boot_gate_passed(serial_path,current_milestone_file)
            validated_serial_logs.append(str(serial_path))
            debug_path = _safe_build_path(base, run["debug_log"]["path"], "debug_log.path")
            debug_text = debug_path.read_text(encoding="utf-8", errors="replace")
            if "B" not in debug_text or "L" not in debug_text:
                raise EvidenceError(f"iteration {expected_iteration} debug markers are absent from log")
            timeout_path = _safe_build_path(base, run["timeout_log"]["path"], "timeout_log.path")
            timeout_text = timeout_path.read_text(encoding="utf-8", errors="replace")
            if "timeout: sending signal TERM to command" not in timeout_text:
                raise EvidenceError(f"iteration {expected_iteration} lacks supervised timeout evidence")
            recorded_status = _recorded_timeout_status(timeout_text)
            if timeout_status != recorded_status:
                raise EvidenceError(f"iteration {expected_iteration} timeout exit status does not match its raw log")

        if not eligible:
            state = "CURRENT_QEMU_PASS_NOT_CERTIFIED"
            reason = "run passed but did not meet the minimum certification repetition/SMP/timeout protocol"
        elif not verify_github_attestation:
            state = "CURRENT_QEMU_PASS_UNATTESTED"
            reason = "manifest and raw logs are internally consistent, but no external GitHub artifact attestation was verified"
        else:
            attested, attestation_reason = _verify_github_attestation(path, repository)
            if attested:
                state = "CURRENT_QEMU_CERTIFIED"
                reason = "current QEMU manifest, raw logs, and GitHub artifact attestation verified"
            else:
                state = "CURRENT_QEMU_PASS_UNATTESTED"
                reason = attestation_reason
        return {
            "state": state,
            "current": True,
            "eligible": eligible,
            "commit_sha": commit,
            "serial_logs": validated_serial_logs,
            "reason": reason,
        }
    except (OSError, json.JSONDecodeError, EvidenceError, ValueError, KeyError, TypeError) as exc:
        return {
            "state": "INVALID",
            "current": False,
            "eligible": False,
            "commit_sha": None,
            "reason": str(exc),
        }


def _verify_github_attestation(path: Path, repository: str | None) -> tuple[bool, str]:
    if not repository or not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repository):
        return False, "GitHub attestation verification requires --repository OWNER/REPO"
    if not shutil.which("gh"):
        return False, "GitHub CLI unavailable; QEMU run remains UNATTESTED"
    try:
        result = subprocess.run(
            ["gh", "attestation", "verify", str(path), "--repo", repository],
            cwd=ROOT, capture_output=True, text=True, timeout=120, check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return False, f"GitHub attestation verification could not run: {exc}"
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip().splitlines()[-3:]
        suffix = "; ".join(detail) if detail else f"exit={result.returncode}"
        return False, "GitHub artifact attestation not verified: " + suffix
    return True, "GitHub artifact attestation verified"


def _option(arguments: list[str], option: str) -> str:
    try:
        index = arguments.index(option)
        return arguments[index + 1]
    except (ValueError, IndexError) as exc:
        raise EvidenceError(f"QEMU command is missing {option}") from exc


def _required_count(path: Path) -> int:
    text = path.read_text(encoding="utf-8")
    return sum(
        1 for line in text.splitlines()
        if line.strip() and not line.lstrip().startswith("#") and not line.startswith("never:")
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    create = subparsers.add_parser("create", help="record a just-completed real QEMU boot run")
    create.add_argument("--build-dir", type=Path, required=True)
    create.add_argument("--iterations", type=int, required=True)
    create.add_argument("--smp", type=int, required=True)
    create.add_argument("--timeout", type=int, required=True)
    create.add_argument("--started-at")
    create.add_argument("--milestones", type=Path,
                        default=Path("tools/boot_milestones.txt"))
    validate = subparsers.add_parser("validate", help="validate a QEMU manifest")
    validate.add_argument("--manifest", type=Path, required=True)
    validate.add_argument("--build-dir", type=Path, required=True)
    validate.add_argument("--verify-github-attestation", action="store_true")
    validate.add_argument("--repository", help="GitHub OWNER/REPO expected to attest the manifest")
    args = parser.parse_args(argv)
    try:
        if args.command == "create":
            path = create_manifest(args.build_dir, args.iterations, args.smp,
                                   args.timeout,args.started_at,args.milestones)
            state = validate_manifest(path, args.build_dir)
            print(f"QEMU manifest written: {path}")
            print(f"QEMU manifest status: {state['state']} ({state['reason']})")
            return 0 if state["state"] in {
                "CURRENT_QEMU_CERTIFIED", "CURRENT_QEMU_PASS_NOT_CERTIFIED",
                "CURRENT_QEMU_PASS_UNATTESTED",
            } else 2
        state = validate_manifest(
            args.manifest, args.build_dir,
            verify_github_attestation=args.verify_github_attestation,
            repository=args.repository,
        )
        print(json.dumps(state, indent=2))
        return 0 if state["state"] == "CURRENT_QEMU_CERTIFIED" else 1
    except (OSError, EvidenceError, ValueError) as exc:
        print(f"qemu-manifest: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
