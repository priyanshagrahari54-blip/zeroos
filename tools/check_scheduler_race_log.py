#!/usr/bin/env python3
"""Validate the retained serial evidence from the Stage 1 H4 race guest."""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import Any

ITERATIONS = 10_000
CONCURRENT_WAKE_ITERATIONS = 1_000
UINT64_MASK = (1 << 64) - 1

MARKERS = {
    "start": "ZEROOS: H4 scheduler race stress started ",
    "transition_irq": "ZEROOS: H4 scheduler transition IRQ deferral verified ",
    "wait": "ZEROOS: H4 remote wait prepare/commit race complete ",
    "sleep": "ZEROOS: H4 timed sleep timeout/wake/cancel complete ",
    "timer_wrap": "ZEROOS: H4 timed-sleep timer wrap complete ",
    "concurrent_wake": "ZEROOS: H4 concurrent task_wake callers complete ",
    "child": "ZEROOS: H4 child exit/wait/reap complete ",
    "reuse": "ZEROOS: H4 process/thread/task reuse complete ",
    "passed": "ZEROOS: H4 scheduler race certification PASSED ",
    "debug_exit": "ZEROOS: H4 QEMU debug-exit success code=0x10.",
}


class RaceLogError(ValueError):
    """The serial log is incomplete, contradictory, or from the wrong run."""


def _one_line(text: str, marker: str, name: str) -> str:
    matches = [line.strip() for line in text.splitlines() if line.startswith(marker)]
    if len(matches) != 1:
        raise RaceLogError(f"expected exactly one {name} marker, found {len(matches)}")
    return matches[0]


def _fields(line: str) -> dict[str, int]:
    fields: dict[str, int] = {}
    for key, value in re.findall(r"\b([a-z_]+)=([0-9]+)\b", line):
        if key in fields:
            raise RaceLogError(f"duplicate {key}= counter in marker: {line}")
        fields[key] = int(value)
    return fields


def _require_fields(name: str, fields: dict[str, int], expected: dict[str, int]) -> None:
    for key, value in expected.items():
        actual = fields.get(key)
        if actual != value:
            raise RaceLogError(f"{name}: expected {key}={value}, found {actual!r}")


def validate_h4_log(text: str, expected_vcpus: int) -> dict[str, Any]:
    if expected_vcpus not in (2, 4):
        raise RaceLogError("H4 guest runs must use exactly two or four vCPUs")
    if "ZEROOS PANIC:" in text or "ZEROOS H4 FAILURE:" in text:
        raise RaceLogError("guest log contains a panic or H4 failure marker")
    if "scheduler stress certification timed out" in text:
        raise RaceLogError("guest log contains the scheduler certification timeout")
    for baseline in (
        "ZEROOS: scheduler certification passed.",
        "ZEROOS: per-CPU scheduler ownership verified.",
    ):
        if baseline not in text:
            raise RaceLogError(f"baseline scheduler marker is missing: {baseline}")

    start_line = _one_line(text, MARKERS["start"], "H4 start")
    if not re.search(
        rf"\bvcpus={expected_vcpus}\b.*\battempts_per_class={ITERATIONS}\b"
        r".*\bschedule=early-wake,timeout,deadline-edge,timer-wrap,concurrent-wake\.$",
        start_line,
    ):
        raise RaceLogError("H4 start marker does not match the requested CPU/count/schedule")

    transition_line = _one_line(
        text, MARKERS["transition_irq"], "scheduler-transition IRQ deferral"
    )
    transition_irq = _fields(transition_line)
    _require_fields("scheduler-transition IRQ deferral", transition_irq, {
        "blocked_probes": 1,
        "blocked_tick_skips": 1,
        "blocked_reschedule_skips": 1,
        "runnable_probes": 1,
        "runnable_tick_skips": 1,
        "runnable_reschedule_skips": 1,
        "failures": 0,
    })

    wait_line = _one_line(text, MARKERS["wait"], "wait/commit completion")
    wait = _fields(wait_line)
    _require_fields("wait/commit", wait, {
        "attempts": ITERATIONS,
        "woken": ITERATIONS,
        "committed": ITERATIONS,
        "duplicate_rejects": ITERATIONS,
        "terminal": ITERATIONS,
        "failures": 0,
    })

    sleep_line = _one_line(text, MARKERS["sleep"], "timed-sleep completion")
    sleep = _fields(sleep_line)
    _require_fields("timed-sleep", sleep, {
        "attempts": ITERATIONS,
        "early_wakes": 3334,
        "forced_timeouts": 3333,
        "edge_attempts": 3333,
        "terminal": ITERATIONS,
        "duplicate_rejects": ITERATIONS,
        "failures": 0,
    })
    for key in ("edge_wakes", "edge_timeouts", "wake_wins", "timeout_wins"):
        if key not in sleep:
            raise RaceLogError(f"timed-sleep: required counter {key}= is missing")
    if sleep["edge_wakes"] + sleep["edge_timeouts"] != sleep["edge_attempts"]:
        raise RaceLogError("timed-sleep deadline-edge winners do not reconcile")
    if sleep["wake_wins"] != sleep["early_wakes"] + sleep["edge_wakes"]:
        raise RaceLogError("timed-sleep wake-winner counter does not reconcile")
    if sleep["timeout_wins"] != sleep["forced_timeouts"] + sleep["edge_timeouts"]:
        raise RaceLogError("timed-sleep timeout-winner counter does not reconcile")
    if sleep["wake_wins"] + sleep["timeout_wins"] != ITERATIONS:
        raise RaceLogError("timed-sleep terminal outcome count is not exactly 10,000")

    wrap_line = _one_line(text, MARKERS["timer_wrap"], "timer-wrap completion")
    wrap = _fields(wrap_line)
    _require_fields("timer-wrap", wrap, {
        "delay_ticks": 2_000,
        "wrapped": 1,
        "expired": 1,
        "task_reaped": 1,
        "failures": 0,
    })
    for key in ("start_tick", "deadline_tick", "observed_tick"):
        if key not in wrap:
            raise RaceLogError(f"timer-wrap: required counter {key}= is missing")
    if wrap["deadline_tick"] >= wrap["start_tick"] or (
        wrap["start_tick"] + wrap["delay_ticks"]
    ) & UINT64_MASK != wrap["deadline_tick"]:
        raise RaceLogError("timer-wrap deadline does not cross uint64_t wrap")
    if ((wrap["observed_tick"] - wrap["deadline_tick"]) & UINT64_MASK) >= (1 << 63):
        raise RaceLogError("timer-wrap expiry was observed before its deadline")

    concurrent_line = _one_line(
        text, MARKERS["concurrent_wake"], "concurrent task_wake completion"
    )
    concurrent = _fields(concurrent_line)
    _require_fields("concurrent task_wake", concurrent, {
        "attempts": CONCURRENT_WAKE_ITERATIONS,
        "bsp_wins": CONCURRENT_WAKE_ITERATIONS,
        "ap_wins": 0,
        "rejected": CONCURRENT_WAKE_ITERATIONS,
        "contended": CONCURRENT_WAKE_ITERATIONS,
        "failures": 0,
    })
    if concurrent["bsp_wins"] + concurrent["ap_wins"] != (
        CONCURRENT_WAKE_ITERATIONS
    ):
        raise RaceLogError("concurrent task_wake unique-winner count does not reconcile")

    child_line = _one_line(text, MARKERS["child"], "child exit/wait/reap completion")
    child = _fields(child_line)
    _require_fields("child exit/wait/reap", child, {
        "attempts": ITERATIONS,
        "prepared": ITERATIONS,
        "exits": ITERATIONS,
        "wakeups": ITERATIONS,
        "reaped": ITERATIONS,
        "failures": 0,
    })

    reuse_line = _one_line(text, MARKERS["reuse"], "slot-reuse completion")
    reuse = _fields(reuse_line)
    _require_fields("slot reuse", reuse, {
        "attempts": ITERATIONS,
        "pid_slot_reused": ITERATIONS,
        "tid_slot_reused": ITERATIONS,
        "task_slot_reused": ITERATIONS,
        "stale_ids": ITERATIONS,
        "task_reaped": ITERATIONS,
        "failures": 0,
    })

    passed_line = _one_line(text, MARKERS["passed"], "H4 pass")
    passed = _fields(passed_line)
    _require_fields("H4 pass", passed, {
        "vcpus": expected_vcpus,
        "iterations_per_class": ITERATIONS,
        "failures": 0,
    })
    _one_line(text, MARKERS["debug_exit"], "QEMU debug-exit")

    return {
        "vcpus": expected_vcpus,
        "iterations_per_class": ITERATIONS,
        "scheduler_transition_irq_deferral": transition_irq,
        "wait_prepare_commit": wait,
        "timed_sleep": sleep,
        "timer_wrap": wrap,
        "concurrent_task_wake": concurrent,
        "child_exit_wait_reap": child,
        "process_thread_task_reuse": reuse,
        "result": "PASS",
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", required=True, type=Path)
    parser.add_argument("--smp", required=True, type=int, choices=(2, 4))
    args = parser.parse_args()
    try:
        text = args.log.read_text(encoding="utf-8", errors="replace")
        result = validate_h4_log(text, args.smp)
    except (OSError, RaceLogError) as exc:
        print(f"check_scheduler_race_log: FAIL: {exc}", file=sys.stderr)
        return 1
    print(
        "check_scheduler_race_log: PASS "
        f"smp={result['vcpus']} iterations_per_class={result['iterations_per_class']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
