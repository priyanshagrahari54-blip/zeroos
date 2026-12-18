#!/usr/bin/env python3
"""Validate the retained guest serial evidence for the Stage 1 scheduler soak."""
from pathlib import Path
import re
import sys

RESULT_PATTERN = re.compile(
    r"ZEROOS: scheduler SMP soak result elapsed_ticks=(\d+) "
    r"total_iterations=(\d+) minimum_worker_iterations=(\d+) "
    r"worker_cpu_mask=(\d+) failures=(\d+)\."
)
PROGRESS_PATTERN = re.compile(r"ZEROOS: scheduler SMP soak progress elapsed_ticks=(\d+)")
SOAK_START_MARKER = "ZEROOS: scheduler SMP soak started (workers=4, target_ticks=60000)."
SOAK_START_PREFIX = "ZEROOS: scheduler SMP soak started "
SOAK_PASS_MARKER = "ZEROOS: scheduler SMP soak passed."
MAX_MARKER_CANDIDATES = 3
MAX_MARKER_LINE_CHARS = 512


def _marker_candidates(lines: list[str], marker: str) -> str:
    """Return bounded, escaped line excerpts containing a marker substring."""
    candidates = []
    total = 0
    for index, line in enumerate(lines, start=1):
        if marker not in line:
            continue
        total += 1
        if len(candidates) < MAX_MARKER_CANDIDATES:
            excerpt = line
            if len(excerpt) > MAX_MARKER_LINE_CHARS:
                excerpt = excerpt[:MAX_MARKER_LINE_CHARS - 3] + "..."
            candidates.append(f"{index}:{excerpt!r}")
    if total == 0:
        return "<none>"
    omitted = f", ... (+{total - len(candidates)} more)" if total > len(candidates) else ""
    return "[" + ", ".join(candidates) + omitted + "]"


def validate_log(text: str) -> dict[str, int]:
    text = text.replace("\r", "")
    lines = text.splitlines()

    if "ZEROOS: SMP CPU topology: discovered=4 online=4." not in lines:
        raise ValueError("expected four online guest CPUs")
    start_count = lines.count(SOAK_START_MARKER)
    pass_count = lines.count(SOAK_PASS_MARKER)
    if start_count != 1 or pass_count != 1:
        raise ValueError(
            "expected exactly one soak start and completion marker "
            f"(exact_start={start_count}, exact_pass={pass_count}; "
            f"start_lines={_marker_candidates(lines, SOAK_START_PREFIX)}; "
            f"pass_lines={_marker_candidates(lines, SOAK_PASS_MARKER)})"
        )
    soak_start = SOAK_START_MARKER
    soak_pass = SOAK_PASS_MARKER
    for marker in (
        "ZEROOS: scheduler certification passed.",
        "ZEROOS: per-CPU scheduler ownership verified.",
        soak_pass,
        "ZEROOS: CPU hot-offline queue evacuation and parking passed.",
    ):
        if marker not in lines:
            raise ValueError(f"required Stage 1 marker is missing: {marker}")
    positions = [
        lines.index("ZEROOS: scheduler certification passed."),
        lines.index("ZEROOS: per-CPU scheduler ownership verified."),
        lines.index(soak_start),
        lines.index(soak_pass),
        lines.index("ZEROOS: CPU hot-offline queue evacuation and parking passed."),
    ]
    if positions != sorted(positions):
        raise ValueError("scheduler soak did not run between certification and hot-offline")

    progress = [int(tick) for tick in PROGRESS_PATTERN.findall(text)]
    if len(progress) < 9:
        raise ValueError(f"expected at least nine minute progress records, found {len(progress)}")
    if any(tick < 6000 or tick > 60000 for tick in progress):
        raise ValueError("progress record lies outside the required ten-minute window")
    if any(right <= left for left, right in zip(progress, progress[1:])):
        raise ValueError("progress ticks are not strictly increasing")

    result_positions = [
        index for index, line in enumerate(lines)
        if RESULT_PATTERN.fullmatch(line)
    ]
    if len(result_positions) != 1:
        raise ValueError(
            f"expected exactly one complete metrics record, found {len(result_positions)}"
        )
    result_position = result_positions[0]
    if not positions[3] < result_position < positions[4]:
        raise ValueError("soak metrics are not between completion and hot-offline markers")
    elapsed, total, minimum, cpu_mask, failures = map(
        int, RESULT_PATTERN.fullmatch(lines[result_position]).groups()
    )
    if elapsed < 60000:
        raise ValueError(f"soak ran for only {elapsed} ticks")
    if minimum < 100000 or total < 4 * 100000:
        raise ValueError(
            f"worker progress below threshold (min={minimum}, total={total})"
        )
    if cpu_mask & ~0xF or cpu_mask.bit_count() < 2 or cpu_mask & ~1 == 0:
        raise ValueError(f"insufficient four-vCPU worker coverage (mask={cpu_mask})")
    if failures != 0:
        raise ValueError(f"guest reported {failures} failure(s)")
    if "ZEROOS PANIC:" in text:
        raise ValueError("guest log contains a panic marker")

    return {
        "elapsed_ticks": elapsed,
        "total_iterations": total,
        "minimum_worker_iterations": minimum,
        "worker_cpu_mask": cpu_mask,
        "progress_records": len(progress),
        "failures": failures,
    }


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {Path(sys.argv[0]).name} SERIAL_LOG", file=sys.stderr)
        return 2
    try:
        result = validate_log(Path(sys.argv[1]).read_text(errors="replace"))
    except (OSError, ValueError) as error:
        print(f"scheduler_soak_log: FAIL: {error}", file=sys.stderr)
        return 1
    print(
        "Stage 1 scheduler soak PASS: "
        f"elapsed_ticks={result['elapsed_ticks']}, "
        f"total_iterations={result['total_iterations']}, "
        f"minimum_worker_iterations={result['minimum_worker_iterations']}, "
        f"worker_cpu_mask={result['worker_cpu_mask']}, "
        f"progress_records={result['progress_records']}, "
        f"failures={result['failures']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
