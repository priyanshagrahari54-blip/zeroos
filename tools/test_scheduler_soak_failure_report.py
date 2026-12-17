#!/usr/bin/env python3
"""Host regression tests for bounded CI scheduler-soak failure diagnostics."""
from __future__ import annotations

from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest

from report_scheduler_soak_failure import report_failure


def _valid_soak_log() -> str:
    lines = [
        "ZEROOS: SMP CPU topology: discovered=4 online=4.",
        "ZEROOS: scheduler certification passed.",
        "ZEROOS: per-CPU scheduler ownership verified.",
        "ZEROOS: scheduler SMP soak started (workers=4, target_ticks=60000).",
    ]
    lines.extend(
        f"ZEROOS: scheduler SMP soak progress elapsed_ticks={tick} "
        "total_iterations=400000 minimum_worker_iterations=100000 "
        "worker_cpu_mask=15 workers_completed=4 failures=0."
        for tick in range(6000, 60000, 6000)
    )
    lines.extend([
        "ZEROOS: scheduler SMP soak passed.",
        "ZEROOS: scheduler SMP soak result elapsed_ticks=60000 "
        "total_iterations=400000 minimum_worker_iterations=100000 "
        "worker_cpu_mask=15 failures=0.",
        "ZEROOS: CPU hot-offline queue evacuation and parking passed.",
    ])
    return "\n".join(lines) + "\n"


class SchedulerSoakFailureReportTests(unittest.TestCase):
    def test_summarizes_full_soak_even_when_the_serial_tail_has_only_later_ticks(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            serial = build_dir / "serial-iteration-1.log"
            serial.write_text(_valid_soak_log() +
                              "".join("ZEROOS: timer tick 100.\n" for _ in range(90)),
                              encoding="utf-8")
            (build_dir / "timeout-iteration-1.log").write_text(
                "timeout: sending signal TERM to command\n", encoding="utf-8"
            )
            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(build_dir)

            report = output.getvalue()
            self.assertEqual(status, 0)
            self.assertIn("soak_gate=PASS elapsed_ticks=60000", report)
            self.assertIn("progress_records=9", report)
            self.assertIn("ZEROOS: timer tick 100.", report)
            self.assertNotIn("serial_log_tail:%0AZEROOS: scheduler SMP soak passed.", report)

    def test_failure_summary_exposes_non_exact_soak_marker_lines(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            serial = build_dir / "serial-iteration-1.log"
            start = "ZEROOS: scheduler SMP soak started (workers=4, target_ticks=60000)."
            passed = "ZEROOS: scheduler SMP soak passed."
            serial.write_text(
                _valid_soak_log().replace(start, "prefix " + start).replace(
                    passed, passed + " suffix"
                ),
                encoding="utf-8",
            )
            (build_dir / "timeout-iteration-1.log").write_text(
                "timeout: sending signal TERM to command\n", encoding="utf-8"
            )

            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(build_dir)

            report = output.getvalue()
            self.assertEqual(status, 0)
            self.assertIn("soak_gate=FAIL reason=expected exactly one soak start", report)
            self.assertIn(
                "start_markers=1; start_exact_lines=0; "
                "pass_markers=1; pass_exact_lines=0",
                report,
            )
            self.assertIn(
                "start_lines=[4:'prefix ZEROOS: scheduler SMP soak started "
                "(workers=4, target_ticks=60000).']",
                report,
            )
            self.assertIn(
                "pass_lines=[14:'ZEROOS: scheduler SMP soak passed. suffix']",
                report,
            )

    def test_failure_summary_includes_out_of_window_ticks_and_final_metrics(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            serial = build_dir / "serial-iteration-1.log"
            late_progress = (
                "ZEROOS: scheduler SMP soak progress elapsed_ticks=60001 "
                "total_iterations=400000 minimum_worker_iterations=100000 "
                "worker_cpu_mask=15 workers_completed=4 failures=0.\n"
            )
            serial.write_text(
                _valid_soak_log().replace(
                    "ZEROOS: scheduler SMP soak passed.\n",
                    late_progress + "ZEROOS: scheduler SMP soak passed.\n",
                ), encoding="utf-8"
            )
            (build_dir / "timeout-iteration-1.log").write_text(
                "timeout: sending signal TERM to command\n", encoding="utf-8"
            )
            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(build_dir)

            report = output.getvalue()
            self.assertEqual(status, 0)
            self.assertIn("soak_gate=FAIL reason=progress record lies outside", report)
            self.assertIn(
                "progress_ticks=6000,12000,18000,24000,30000,36000,42000,48000,54000,60001",
                report,
            )
            self.assertIn("result_records=60000/400000/100000/15/0", report)

    def test_failure_summary_surfaces_a_stalled_hot_offline_transition(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            serial = build_dir / "serial-iteration-1.log"
            text = _valid_soak_log().replace(
                "ZEROOS: CPU hot-offline queue evacuation and parking passed.\n", ""
            )
            text += (
                "ZEROOS: scheduler soak hot-offline call started cpu=1.\n"
                "ZEROOS: scheduler soak hot-offline phase=request-published cpu=1.\n"
                "ZEROOS: scheduler soak hot-offline phase=ipi-sent cpu=1.\n"
            )
            serial.write_text(text, encoding="utf-8")
            (build_dir / "timeout-iteration-1.log").write_text(
                "timeout: sending signal TERM to command\n", encoding="utf-8"
            )
            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(build_dir)

            report = output.getvalue()
            self.assertEqual(status, 0)
            self.assertIn("required Stage 1 marker is missing", report)
            self.assertIn(
                "hot_offline_stages=begin=1,request=1,ipi=1,ap_ack=0,ack=0,"
                "return=0,ack_timeout=0,pass=0,panic=0",
                report,
            )

    def test_reports_bounded_log_tails_and_escapes_workflow_commands(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            serial = build_dir / "serial-iteration-1.log"
            serial.write_text("".join(f"serial-line-{index}\n" for index in range(90))
                              + "ZEROOS%PANIC\n", encoding="utf-8")
            (build_dir / "timeout-iteration-1.log").write_text(
                "timeout: sending signal TERM to command\n", encoding="utf-8"
            )
            (build_dir / "qemu-iteration-1.log").write_text(
                "qemu-tail-entry\n", encoding="utf-8"
            )

            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(build_dir)

            report = output.getvalue()
            self.assertEqual(status, 0)
            self.assertIn("::error title=Stage 1 soak guest diagnostics::", report)
            self.assertIn("serial-line-89", report)
            self.assertNotIn("serial-line-0%0A", report)
            self.assertIn("timeout: sending signal TERM to command", report)
            self.assertIn("qemu-tail-entry", report)
            self.assertIn("ZEROOS%25PANIC", report)
            self.assertIn("%0A", report)

    def test_reports_partial_artifacts_when_serial_log_is_missing(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            (build_dir / "timeout-iteration-2.log").write_text(
                "timeout diagnostic\n", encoding="utf-8"
            )
            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(build_dir)

            self.assertEqual(status, 0)
            self.assertIn("iteration=2", output.getvalue())
            self.assertIn("serial_log_tail:%0A<missing>", output.getvalue())
            self.assertIn("timeout diagnostic", output.getvalue())

    def test_reports_failure_before_any_guest_logs_exist(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            output = StringIO()
            with redirect_stdout(output):
                status = report_failure(Path(directory))

            self.assertEqual(status, 0)
            self.assertIn("failed before a serial guest log", output.getvalue())
            self.assertIn("<missing>", output.getvalue())


if __name__ == "__main__":
    unittest.main(verbosity=2)
