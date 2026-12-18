#!/usr/bin/env python3
"""Expose bounded Stage 1 scheduler-soak guest diagnostics in CI annotations."""
from __future__ import annotations

import argparse
from pathlib import Path
import re

from check_scheduler_soak_log import (
    SOAK_PASS_MARKER,
    SOAK_START_MARKER,
    SOAK_START_PREFIX,
    validate_log,
)

ROOT = Path(__file__).resolve().parents[1]
MAX_ANNOTATION_CHARS = 8_000


def _read_tail(path: Path, line_count: int) -> str:
    try:
        with path.open("rb") as stream:
            stream.seek(0, 2)
            size = stream.tell()
            stream.seek(max(0, size - 64 * 1024))
            text = stream.read(64 * 1024).decode("utf-8", errors="replace")
        return "\n".join(text.splitlines()[-line_count:]) or "<empty>"
    except OSError:
        return "<missing>"


def _summarize_soak_log(path: Path) -> str:
    try:
        text = path.read_text(encoding="utf-8", errors="replace").replace("\r", "")
    except OSError:
        return "soak_gate=UNAVAILABLE serial_log=<missing>"

    try:
        result = validate_log(text)
    except ValueError as error:
        progress_ticks = re.findall(
            r"ZEROOS: scheduler SMP soak progress elapsed_ticks=(\d+)", text
        )
        result_records = re.findall(
            r"ZEROOS: scheduler SMP soak result elapsed_ticks=(\d+) "
            r"total_iterations=(\d+) minimum_worker_iterations=(\d+) "
            r"worker_cpu_mask=(\d+) failures=(\d+)\.", text
        )
        progress_summary = ",".join(progress_ticks[:20]) or "<none>"
        if len(progress_ticks)>20:
            progress_summary+=f",...(+{len(progress_ticks)-20})"
        result_summary = ",".join("/".join(values)
                                   for values in result_records[:3]) or "<none>"
        if len(result_records)>3:
            result_summary+=f",...(+{len(result_records)-3})"
        lines = text.splitlines()
        start_exact_lines = lines.count(SOAK_START_MARKER)
        pass_exact_lines = lines.count(SOAK_PASS_MARKER)
        hot_offline_stages = ",".join((
            f"begin={text.count('ZEROOS: scheduler soak hot-offline call started')}",
            f"request={text.count('ZEROOS: scheduler soak hot-offline phase=request-published')}",
            f"ipi={text.count('ZEROOS: scheduler soak hot-offline phase=ipi-sent')}",
            f"ap_ack={text.count('ZEROOS: AP scheduler CPU quiesced and parked')}",
            f"ack={text.count('ZEROOS: scheduler soak hot-offline phase=ack-observed')}",
            f"return={text.count('ZEROOS: scheduler soak hot-offline call returned result=')}",
            f"ack_timeout={text.count('ZEROOS: AP CPU-offline acknowledgement timed out.')}",
            f"pass={text.count('ZEROOS: CPU hot-offline queue evacuation and parking passed.')}",
            f"panic={text.count('ZEROOS PANIC:')}",
        ))
        return (
            f"soak_gate=FAIL reason={error}; "
            f"start_markers={text.count(SOAK_START_PREFIX)}; "
            f"start_exact_lines={start_exact_lines}; "
            f"pass_markers={text.count(SOAK_PASS_MARKER)}; "
            f"pass_exact_lines={pass_exact_lines}; "
            f"progress_records={len(progress_ticks)}; "
            f"progress_ticks={progress_summary}; "
            f"result_records={result_summary}; "
            f"hot_offline_stages={hot_offline_stages}; "
            f"failure_markers={text.count('ZEROOS: scheduler SMP soak failure')}"
        )
    return (
        "soak_gate=PASS "
        f"elapsed_ticks={result['elapsed_ticks']} "
        f"total_iterations={result['total_iterations']} "
        f"minimum_worker_iterations={result['minimum_worker_iterations']} "
        f"worker_cpu_mask={result['worker_cpu_mask']} "
        f"progress_records={result['progress_records']}"
    )


def _escape_command_data(value: str) -> str:
    return value.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def report_failure(build_dir: Path) -> int:
    base = build_dir.resolve() if build_dir.is_absolute() else (ROOT / build_dir).resolve()
    evidence_ids = sorted({
        path.name.removeprefix(prefix).removesuffix(".log")
        for prefix in ("serial-iteration-", "timeout-iteration-", "qemu-iteration-")
        for path in base.glob(f"{prefix}*.log")
    })
    if not evidence_ids and any((base / name).exists()
                                for name in ("serial.log", "timeout.log", "qemu.log")):
        evidence_ids = ["latest"]

    if not evidence_ids:
        message = (
            "Stage 1 soak failed before a serial guest log was retained. "
            f"build_dir={base} timeout_log_tail:\n"
            f"{_read_tail(base / 'timeout.log', 20)}\n"
            f"qemu_log_tail:\n{_read_tail(base / 'qemu.log', 20)}"
        )
        print(f"::error title=Stage 1 soak diagnostics::{_escape_command_data(message)}")
        return 0

    for suffix in evidence_ids:
        if suffix == "latest":
            serial_log = base / "serial.log"
            timeout_log = base / "timeout.log"
            qemu_log = base / "qemu.log"
        else:
            serial_log = base / f"serial-iteration-{suffix}.log"
            timeout_log = base / f"timeout-iteration-{suffix}.log"
            qemu_log = base / f"qemu-iteration-{suffix}.log"
        summary = _summarize_soak_log(serial_log)
        prefix = f"iteration={suffix}\n{summary}\n"
        details = (
            f"serial_log_tail:\n{_read_tail(serial_log, 70)}\n"
            f"timeout_log_tail:\n{_read_tail(timeout_log, 14)}\n"
            f"qemu_log_tail:\n{_read_tail(qemu_log, 14)}"
        )
        message = prefix + details[-max(0, MAX_ANNOTATION_CHARS-len(prefix)):]
        print(f"::error title=Stage 1 soak guest diagnostics::{_escape_command_data(message)}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-stage1-soak"))
    args = parser.parse_args()
    return report_failure(args.build_dir)


if __name__ == "__main__":
    raise SystemExit(main())
