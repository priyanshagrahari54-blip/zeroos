#!/usr/bin/env python3
"""Regression tests for the fail-closed guest driver-isolation gate.

The gate boots the ZEROOS_TEST_DRIVER_ISOLATION certification image.
A supervisor task owns a simulated serving driver (worker task plus a
driver_core instance); injected worker failure must be detected by
heartbeat stall, isolated through driver_core (FAILED + cleanup
releasing every resource), and restarted, while an unrelated witness
task keeps advancing. The guest stays alive, so the expected stop is
the timeout supervisor (124/137 plus its TERM marker); a timeout-like
status without the marker, an early QEMU exit, a missing or
out-of-order marker, a probe-failed line, or a panic all fail. These
tests pin that contract with a fake qemu/timeout and verify the
workflow, Makefile and kernel wiring carry the gate.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
DRIVER_TEST = ROOT / "tools" / "driver_guest_test.sh"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
MAKEFILE = ROOT / "Makefile"
PROBE_C = ROOT / "kernel" / "driver_probe.c"
PROBE_CORE_C = ROOT / "kernel" / "driver_probe_core.c"
KERNEL_C = ROOT / "kernel" / "kernel.c"

ISO_PLACEHOLDER = b"placeholder image; ZEROOS_TEST_DRIVER_ISOLATION; never booted"

# Keep this fixture in order: serving -> fault -> isolated ->
# restarted -> complete.
GOOD_LOG = """\
ZEROOS: driver0: serving heartbeat=3.
ZEROOS: driver0: fault injected.
ZEROOS: driver0: isolated resources_released=3 witness_advanced=87.
ZEROOS: driver0: restarted serving heartbeat=2.
ZEROOS: driver0: driver isolation probe complete isolated=1 restarted=1 witness_ok=1.
ZEROOS: session shell
"""


class DriverGuestGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-driver-gate-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.fakebin = self.root / "bin"
        self.fakebin.mkdir()
        self.build = self.root / "build"
        self.build.mkdir()
        (self.build / "zeroos.iso").write_bytes(ISO_PLACEHOLDER)
        self._executable(
            self.fakebin / "timeout",
            """#!/usr/bin/env python3
import os
import subprocess
import sys
args = sys.argv[1:]
while args and (args[0] == "--verbose" or args[0].startswith("--kill-after=")):
    args = args[1:]
if len(args) < 2:
    sys.exit(125)
result = subprocess.run(args[1:])
if result.returncode == 124 and os.environ.get("FAKE_DRIVER_NO_TERM") != "1":
    sys.stderr.write("timeout: sending signal TERM to command "
                     + args[1] + "\\n")
sys.exit(result.returncode)
""",
        )
        self._executable(
            self.fakebin / "qemu-system-x86_64",
            """#!/usr/bin/env python3
import os
import sys
from pathlib import Path
args = sys.argv[1:]
def after(option):
    try:
        return args[args.index(option) + 1]
    except (ValueError, IndexError):
        return None
def output_path(option):
    value = after(option)
    if value and value.startswith("file:"):
        return Path(value[5:])
    return None
serial = output_path("-serial")
debug = output_path("-debugcon")
qemu = after("-D")
mode = os.environ.get("FAKE_DRIVER_MODE", "good")
log = os.environ.get("FAKE_DRIVER_LOG", "")
if mode == "error":
    sys.exit(1)
if mode == "early":
    sys.exit(0)
if mode != "nolegs" and serial:
    serial.write_text(log, encoding="utf-8")
if mode != "nolegs" and debug:
    debug.write_text("BL\\n", encoding="utf-8")
if mode != "nolegs" and qemu:
    Path(qemu).write_text("synthetic qemu log\\n", encoding="utf-8")
sys.exit(124)
""",
        )

    @staticmethod
    def _executable(path, content):
        path.write_text(content, encoding="utf-8")
        path.chmod(0o755)

    def run_gate(self, mode="good", log=GOOD_LOG, no_term=False):
        env = os.environ.copy()
        env["PATH"] = str(self.fakebin) + os.pathsep + env.get("PATH", "")
        env["FAKE_DRIVER_MODE"] = mode
        env["FAKE_DRIVER_LOG"] = log
        if no_term:
            env["FAKE_DRIVER_NO_TERM"] = "1"
        return subprocess.run(
            [
                "bash", str(DRIVER_TEST),
                "--build-dir", str(self.build),
                "--timeout", "1",
                "--smp", "2",
            ],
            cwd=ROOT,
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )

    def test_timeout_stopped_guest_with_probe_evidence_passes(self):
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("driver_guest_test: PASS", result.stdout)

    def test_missing_restart_marker_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: driver0: restarted serving heartbeat=2.\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)
        self.assertNotIn("driver_guest_test: PASS", result.stdout)

    def test_zero_witness_advance_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "witness_advanced=87", "witness_advanced=0"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("no nonzero witness advance", result.stdout)

    def test_probe_failure_line_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: driver0: driver isolation probe complete isolated=1 "
            "restarted=1 witness_ok=1.\n",
            "ZEROOS: driver0: probe failed stage=isolate.\n"
            "ZEROOS: driver0: driver isolation probe complete isolated=1 "
            "restarted=1 witness_ok=1.\n"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("reported failure", result.stdout)

    def test_out_of_order_evidence_is_a_failure(self):
        lines = GOOD_LOG.splitlines()
        reordered = "\n".join(
            [lines[0], lines[1], lines[3], lines[2], lines[4],
             lines[5]]) + "\n"
        result = self.run_gate(log=reordered)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("out of order", result.stdout)

    def test_panic_marker_fails_the_gate(self):
        result = self.run_gate(log=GOOD_LOG + "ZEROOS PANIC: synthetic\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("panic marker present", result.stdout)

    def test_qemu_exit_zero_is_a_failure(self):
        """An early clean exit means the guest never stayed for the probe."""
        result = self.run_gate(mode="early")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("exited unexpectedly", result.stdout)

    def test_qemu_error_is_a_failure(self):
        result = self.run_gate(mode="error")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("exited unexpectedly", result.stdout)

    def test_timeout_status_without_term_marker_is_a_failure(self):
        result = self.run_gate(no_term=True)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("without the timeout supervisor sending TERM",
                      result.stdout)

    def test_missing_serial_log_is_a_failure(self):
        result = self.run_gate(mode="nolegs")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("serial log not produced", result.stdout)

    def test_offline_serial_log_passes(self):
        captured = self.root / "good.log"
        captured.write_text(GOOD_LOG, encoding="utf-8")
        result = subprocess.run(
            ["bash", str(DRIVER_TEST), "--serial-log", str(captured)],
            cwd=ROOT, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_gate_stays_alive_and_annotates_failures(self):
        script = DRIVER_TEST.read_text(encoding="utf-8")
        self.assertIn("-no-shutdown", script)
        # Failures must be diagnosable from the checks API: the driver0
        # lines are emitted as an annotation instead of relying on the
        # job log.
        self.assertIn("::error title=driver0 serial lines::", script)
        self.assertIn("::error title=driver_guest_test missing marker::",
                      script)
        self.assertIn("-no-reboot", script)
        self.assertIn("qemu_status=$?", script)

    def test_kernel_probe_is_gated_and_pure_core_exists(self):
        probe = PROBE_C.read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_DRIVER_ISOLATION", probe)
        self.assertIn("ZEROOS: driver0: serving heartbeat=", probe)
        self.assertIn("ZEROOS: driver0: isolated resources_released=",
                      probe)
        self.assertIn("ZEROOS: driver0: driver isolation probe complete ",
                      probe)
        self.assertIn("driver_transition(&inst, DRIVER_FAILED)", probe)
        self.assertIn("driver_cleanup(&inst)", probe)
        core = PROBE_CORE_C.read_text(encoding="utf-8")
        for symbol in ("driver_probe_heartbeat_stalled",
                       "driver_probe_advance",
                       "driver_probe_witness_ok",
                       "driver_probe_verdict"):
            self.assertIn(symbol, core)
        kernel = KERNEL_C.read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_DRIVER_ISOLATION", kernel)
        self.assertIn("driver_probe_start()", kernel)

    def test_makefile_builds_probe_image_and_host_test(self):
        makefile = MAKEFILE.read_text(encoding="utf-8")
        self.assertIn("driver_probe_core", makefile)
        self.assertIn("iso-driver-probe:", makefile)
        self.assertIn("-DZEROOS_TEST_DRIVER_ISOLATION", makefile)
        self.assertIn("BUILD=$(DRIVER_PROBE_BUILD)", makefile)
        self.assertIn("driver-probe-guest-test:", makefile)
        self.assertIn("tests/driver_probe_test.c kernel/driver_probe_core.c",
                      makefile)
        clean_block = makefile.split("\nclean:\n", 1)[1].split("\n\n", 1)[0]
        self.assertIn("$(DRIVER_PROBE_BUILD)", clean_block)

    def test_workflow_runs_the_guest_driver_gate(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("name: Guest driver isolation certification",
                      workflow)
        step = workflow.split("Guest driver isolation certification", 1)[1]
        step = step.split("\n      - name:", 1)[0]
        self.assertIn("make iso-driver-probe", step)
        self.assertIn(
            "tools/driver_guest_test.sh --build-dir build-driverprobe",
            step)
        self.assertIn("trap 'zeroos_boot_gate_failure", step)
        self.assertIn("ZEROOS: driver0: serving heartbeat=", step)
        self.assertIn(
            "ZEROOS: driver0: driver isolation probe complete", step)
        self.assertNotIn("|| true", step)

    def test_workflow_regression_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_driver_guest_gate_fail_closed.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
