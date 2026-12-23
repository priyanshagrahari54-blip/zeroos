#!/usr/bin/env python3
"""Regression tests for the fail-closed guest thermal gate.

The gate boots the ZEROOS_TEST_THERMAL_PROBE certification image. The
probe injects a WARNING thermal fault through the production
thermal_report() path (system must keep running) and then a CRITICAL
fault that must drive a controlled ACPI S5 shutdown. This gate is the
inverse of the timeout gates: it boots WITHOUT -no-shutdown, so QEMU
exit 0 (guest-requested power-off) is the pass condition and a timeout
status (124/137) is a hard failure. A missing or out-of-order marker,
a probe-failed line, output after the S5 plan line, or a panic all
fail. These tests pin that contract with a fake qemu/timeout and
verify the workflow, Makefile and kernel wiring carry the gate.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
THERMAL_TEST = ROOT / "tools" / "thermal_guest_test.sh"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
MAKEFILE = ROOT / "Makefile"
PROBE_C = ROOT / "kernel" / "thermal_probe.c"
GLUE_C = ROOT / "kernel" / "thermal.c"
CORE_C = ROOT / "kernel" / "thermal_core.c"
KERNEL_C = ROOT / "kernel" / "kernel.c"

ISO_PLACEHOLDER = b"placeholder image; ZEROOS_TEST_THERMAL_PROBE; never booted"

# Keep this fixture in order: started -> warning -> handled ->
# critical -> initiating -> quiesced -> issued (last line).
GOOD_LOG = """\
ZEROOS: thermal0: fault injection probe started.
ZEROOS: thermal0: state warning temperature_mc=75000.
ZEROOS: thermal0: warning handled state=1 ticks=20.
ZEROOS: thermal0: state critical temperature_mc=95000.
ZEROOS: thermal0: critical; initiating controlled shutdown.
ZEROOS: power: storage quiesced; issuing S5 write plan (2 writes).
ZEROOS: ACPI S5 power-off plan issued.
"""


class ThermalGuestGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-thermal-gate-")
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
import subprocess
import sys
args = sys.argv[1:]
while args and args[0].startswith("--kill-after="):
    args = args[1:]
if len(args) < 2:
    sys.exit(125)
result = subprocess.run(args[1:])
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
mode = os.environ.get("FAKE_THERMAL_MODE", "good")
log = os.environ.get("FAKE_THERMAL_LOG", "")
if mode == "error":
    sys.exit(1)
if mode != "nolegs" and serial:
    serial.write_text(log, encoding="utf-8")
if mode != "nolegs" and debug:
    debug.write_text("BL\\n", encoding="utf-8")
if mode != "nolegs" and qemu:
    Path(qemu).write_text("synthetic qemu log\\n", encoding="utf-8")
if mode == "timeout":
    sys.exit(124)
sys.exit(0)
""",
        )

    @staticmethod
    def _executable(path, content):
        path.write_text(content, encoding="utf-8")
        path.chmod(0o755)

    def run_gate(self, mode="good", log=GOOD_LOG):
        env = os.environ.copy()
        env["PATH"] = str(self.fakebin) + os.pathsep + env.get("PATH", "")
        env["FAKE_THERMAL_MODE"] = mode
        env["FAKE_THERMAL_LOG"] = log
        return subprocess.run(
            [
                "bash", str(THERMAL_TEST),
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

    def test_guest_poweroff_with_probe_evidence_passes(self):
        result = self.run_gate()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("thermal_guest_test: PASS", result.stdout)

    def test_timeout_status_is_a_failure(self):
        """Unlike the timeout gates, a killed QEMU means no shutdown."""
        result = self.run_gate(mode="timeout")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("had to be killed", result.stdout)
        self.assertNotIn("thermal_guest_test: PASS", result.stdout)

    def test_qemu_error_is_a_failure(self):
        result = self.run_gate(mode="error")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("exited with status 1", result.stdout)

    def test_missing_warning_marker_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: thermal0: state warning temperature_mc=75000.\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)

    def test_missing_critical_marker_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: thermal0: state critical temperature_mc=95000.\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)

    def test_zero_warning_ticks_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace("ticks=20", "ticks=0"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("no nonzero tick advance", result.stdout)

    def test_probe_failure_line_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: thermal0: critical; initiating controlled "
            "shutdown.\n",
            "ZEROOS: thermal0: critical; initiating controlled "
            "shutdown.\n"
            "ZEROOS: thermal0: probe failed stage=shutdown-refused.\n"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("reported failure", result.stdout)

    def test_out_of_order_evidence_is_a_failure(self):
        lines = GOOD_LOG.splitlines()
        reordered = "\n".join(
            [lines[0], lines[2], lines[1], lines[3], lines[4],
             lines[5], lines[6]]) + "\n"
        result = self.run_gate(log=reordered)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("out of order", result.stdout)

    def test_output_after_s5_plan_is_a_failure(self):
        result = self.run_gate(
            log=GOOD_LOG + "ZEROOS: timer tick=4242\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("does not end immediately after the S5 plan",
                      result.stdout)

    def test_panic_marker_fails_the_gate(self):
        result = self.run_gate(log=GOOD_LOG + "ZEROOS PANIC: synthetic\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("panic marker present", result.stdout)

    def test_missing_serial_log_is_a_failure(self):
        result = self.run_gate(mode="nolegs")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("serial log not produced", result.stdout)

    def test_offline_serial_log_passes(self):
        captured = self.root / "good.log"
        captured.write_text(GOOD_LOG, encoding="utf-8")
        result = subprocess.run(
            ["bash", str(THERMAL_TEST), "--serial-log", str(captured)],
            cwd=ROOT, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_gate_powers_off_and_annotates_failures(self):
        script = THERMAL_TEST.read_text(encoding="utf-8")
        # The guest must power itself off: -no-shutdown would defeat
        # the gate (QEMU would never exit on its own).
        self.assertNotIn("-no-shutdown", script)
        self.assertIn("-no-reboot", script)
        # Failures must be diagnosable from the checks API: the
        # thermal0 lines are emitted as an annotation.
        self.assertIn("::error title=thermal0 serial lines::", script)
        self.assertIn("::error title=thermal_guest_test missing marker::",
                      script)
        self.assertIn("qemu_status=$?", script)

    def test_kernel_probe_is_gated_and_cores_exist(self):
        probe = PROBE_C.read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_THERMAL_PROBE", probe)
        self.assertIn("ZEROOS: thermal0: fault injection probe started.",
                      probe)
        self.assertIn("ZEROOS: thermal0: warning handled state=%d",
                      probe)
        glue = GLUE_C.read_text(encoding="utf-8")
        self.assertIn("thermal_zone_update(&zone0", glue)
        self.assertIn("ZEROOS_POWER_ACTION_POWEROFF", glue)
        self.assertIn("thermal_test_inject", glue)
        core = CORE_C.read_text(encoding="utf-8")
        for symbol in ("thermal_zone_init", "thermal_zone_update"):
            self.assertIn(symbol, core)
        kernel = KERNEL_C.read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_THERMAL_PROBE", kernel)
        self.assertIn("thermal_probe_start()", kernel)

    def test_makefile_builds_probe_image_and_host_test(self):
        makefile = MAKEFILE.read_text(encoding="utf-8")
        self.assertIn("thermal_core", makefile)
        self.assertIn("iso-thermal-probe:", makefile)
        self.assertIn("-DZEROOS_TEST_THERMAL_PROBE", makefile)
        self.assertIn("BUILD=$(THERMAL_PROBE_BUILD)", makefile)
        self.assertIn("thermal-probe-guest-test:", makefile)
        self.assertIn("tests/thermal_core_test.c kernel/thermal_core.c",
                      makefile)
        clean_block = makefile.split("\nclean:\n", 1)[1].split("\n\n", 1)[0]
        self.assertIn("$(THERMAL_PROBE_BUILD)", clean_block)

    def test_workflow_runs_the_guest_thermal_gate(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("name: Guest thermal fault certification", workflow)
        step = workflow.split("Guest thermal fault certification", 1)[1]
        step = step.split("\n      - name:", 1)[0]
        self.assertIn("make iso-thermal-probe", step)
        self.assertIn(
            "tools/thermal_guest_test.sh --build-dir build-thermalprobe",
            step)
        self.assertIn("trap 'zeroos_boot_gate_failure", step)
        self.assertIn("ZEROOS: thermal0: warning handled state=", step)
        self.assertIn(
            "ZEROOS: thermal0: critical; initiating controlled shutdown.",
            step)
        self.assertNotIn("|| true", step)

    def test_workflow_regression_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_thermal_guest_gate_fail_closed.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
