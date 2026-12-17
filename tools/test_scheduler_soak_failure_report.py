#!/usr/bin/env python3
"""Host regression tests for bounded CI scheduler-soak failure diagnostics."""
from __future__ import annotations

from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest

from report_scheduler_soak_failure import report_failure


class SchedulerSoakFailureReportTests(unittest.TestCase):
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
