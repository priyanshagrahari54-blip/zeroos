#!/usr/bin/env python3
"""Publish compact H4 guest failure tails as GitHub check annotations.

GitHub Actions artifacts and full job logs may be stored outside the runner's
reachable network. This annotation keeps just enough bounded diagnostic context
in the check API so a failed certification can be triaged without a raw-log
archive; the complete logs remain in the normal retained artifact.
"""
from __future__ import annotations

import argparse
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAX_ANNOTATION_CHARS = 8_000


def _read_tail(path: Path, lines: int) -> str:
    try:
        return "\n".join(path.read_text(encoding="utf-8", errors="replace").splitlines()[-lines:])
    except OSError:
        return "<missing>"


def _escape_command_data(value: str) -> str:
    return value.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def report_failure(build_dir: Path) -> int:
    base = build_dir.resolve() if build_dir.is_absolute() else (ROOT / build_dir).resolve()
    evidence_dirs = sorted(base.glob("race-evidence-*/smp-*"))
    if not evidence_dirs:
        message = "H4 runner failed before any per-vCPU evidence directory was created."
        print(f"::error title=H4 guest diagnostics::{_escape_command_data(message)}")
        return 0

    for run_dir in evidence_dirs:
        timeout_tail = _read_tail(run_dir / "timeout.log", 8)
        serial_tail = _read_tail(run_dir / "serial.log", 40)
        qemu_tail = _read_tail(run_dir / "qemu.log", 12)
        message = (
            f"smp={run_dir.name.removeprefix('smp-')}\n"
            f"timeout_log_tail:\n{timeout_tail}\n"
            f"serial_log_tail:\n{serial_tail}\n"
            f"qemu_log_tail:\n{qemu_tail}"
        )[-MAX_ANNOTATION_CHARS:]
        print(f"::error title=H4 guest diagnostics::{_escape_command_data(message)}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-stage1-race"))
    args = parser.parse_args()
    return report_failure(args.build_dir)


if __name__ == "__main__":
    raise SystemExit(main())
