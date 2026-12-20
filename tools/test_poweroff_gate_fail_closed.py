#!/usr/bin/env python3
"""Regression tests for the fail-closed ACPI S5 power-off gate.

The power-off gate is the only QEMU gate that must NOT accept a timeout: a
healthy guest writes SLP_EN and QEMU exits on its own. These tests pin that
contract with a fake qemu/timeout so the gate cannot silently regress into
"timeout is fine", and verify the milestone list and workflow carry the S5
evidence markers the gate depends on.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
POWEROFF_TEST = ROOT / "tools" / "poweroff_test.sh"
MILESTONES = ROOT / "tools" / "boot_milestones.txt"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"


GOOD_LOG = """\
ZEROOS: scheduler certification passed.
ZEROOS: ACPI power core self-test passed.
ZEROOS: ACPI power management initialized (fadt=1 s5=1 reset=0).
ZEROOS: storage Stage 3 certification complete.
ZEROOS: session shell process reaped cleanly.
ZEROOS: ACPI S5 certification shutdown triggered.
ZEROOS: power: storage quiesced; issuing S5 write plan (2 writes).
ZEROOS: ACPI S5 power-off plan issued.
"""


class PowerOffGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-s5-gate-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.fakebin = self.root / "bin"
        self.fakebin.mkdir()
        self.build = self.root / "build"
        self.build.mkdir()
        (self.build / "zeroos.iso").write_bytes(b"placeholder; never booted")
        self._executable(
            self.fakebin / "timeout",
            """#!/usr/bin/env python3
import os
import sys
args = sys.argv[1:]
if args and args[0].startswith("--kill-after="):
    args = args[1:]
if len(args) < 2:
    sys.exit(125)
os.execvp(args[1], args[1:])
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
mode = os.environ.get("FAKE_POWEROFF_MODE", "shutdown")
log = os.environ.get("FAKE_POWEROFF_LOG", "")
if mode != "none" and serial:
    serial.write_text(log, encoding="utf-8")
if mode != "none" and debug:
    debug.write_text("BL\\n", encoding="utf-8")
if mode != "none" and qemu:
    Path(qemu).write_text("synthetic qemu log\\n", encoding="utf-8")
if mode == "shutdown":
    sys.exit(0)
if mode == "error":
    sys.exit(1)
# mode == "timeout": the guest never powered off.
sys.exit(124)
""",
        )

    @staticmethod
    def _executable(path, content):
        path.write_text(content, encoding="utf-8")
        path.chmod(0o755)

    def run_gate(self, mode, log=GOOD_LOG):
        env = os.environ.copy()
        env["PATH"] = str(self.fakebin) + os.pathsep + env.get("PATH", "")
        env["FAKE_POWEROFF_MODE"] = mode
        env["FAKE_POWEROFF_LOG"] = log
        return subprocess.run(
            [
                "bash", str(POWEROFF_TEST),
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

    def test_guest_initiated_shutdown_passes_with_ordered_markers(self):
        result = self.run_gate("shutdown")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("poweroff_test: PASS", result.stdout)

    def test_timeout_is_a_failure(self):
        """A guest that never reaches SLP_EN is killed by timeout -> FAIL."""
        result = self.run_gate("timeout")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("never completed an ACPI S5 power-off", result.stdout)
        self.assertNotIn("poweroff_test: PASS", result.stdout)

    def test_unexpected_qemu_status_is_a_failure(self):
        result = self.run_gate("error")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("expected 0 from a guest-initiated ACPI power-off", result.stdout)

    def test_clean_exit_without_s5_markers_is_a_failure(self):
        result = self.run_gate("shutdown", log=GOOD_LOG.replace(
            "ZEROOS: ACPI S5 power-off plan issued.\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)

    def test_out_of_order_s5_evidence_is_a_failure(self):
        reordered = (
            "ZEROOS: ACPI S5 certification shutdown triggered.\n"
            "ZEROOS: ACPI S5 power-off plan issued.\n"
            "ZEROOS: power: storage quiesced; issuing S5 write plan (2 writes).\n"
            + "\n".join(line for line in GOOD_LOG.splitlines()
                        if "storage quiesced" not in line
                        and "S5 certification shutdown triggered" not in line
                        and "S5 power-off plan issued" not in line) + "\n"
        )
        result = self.run_gate("shutdown", log=reordered)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("out of order", result.stdout)

    def test_panic_marker_fails_the_gate(self):
        result = self.run_gate("shutdown", log=GOOD_LOG + "ZEROOS PANIC: synthetic\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("panic marker present", result.stdout)

    def test_gate_never_passes_no_shutdown_to_qemu(self):
        script = POWEROFF_TEST.read_text(encoding="utf-8")
        qemu_block = script[script.index("timeout --kill-after=5s"):]
        self.assertNotIn("-no-shutdown", qemu_block)
        self.assertIn("-no-reboot", qemu_block)

    def test_boot_milestones_assert_the_power_layer(self):
        milestones = MILESTONES.read_text(encoding="utf-8")
        self.assertIn("ZEROOS: ACPI power core self-test passed.", milestones)
        self.assertIn("ZEROOS: ACPI power management initialized (fadt=1 s5=1",
                      milestones)

    def test_ci_runs_the_poweroff_gate_and_sources_from_it(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("name: ACPI S5 power-off certification", workflow)
        self.assertIn("make iso-poweroff", workflow)
        self.assertIn("tools/poweroff_test.sh --build-dir build-poweroff", workflow)
        self.assertIn("ZEROOS: ACPI S5 certification shutdown triggered.",
                      workflow)
        self.assertIn("ZEROOS: ACPI S5 power-off plan issued.", workflow)
        # The power-off gate must be the only workflow QEMU invocation that
        # omits -no-shutdown; the timeout-based gates keep it.
        self.assertNotIn("-no-shutdown", workflow[
            workflow.index("name: ACPI S5 power-off certification"):
            workflow.index("name: Build production release image")])

    def test_kernel_emits_plan_marker_before_slp_en(self):
        """The SLP_EN write ends the CPU, so the marker must precede it."""
        source = (ROOT / "kernel" / "power.c").read_text(encoding="utf-8")
        self.assertIn("zeroos_power_execute_split_s5", source)
        self.assertIn("power_log_s5_plan_issued", source)
        # The marker callback is passed to the split executor rather than
        # logged after a single whole-plan execute() call.
        call = source[source.index("zeroos_power_execute_split_s5"):
                      source.index("zeroos_power_execute_split_s5") + 200]
        self.assertIn("power_log_s5_plan_issued", call)
        self.assertNotIn("int rc = zeroos_power_execute(plan, count, &io);",
                         source)
        core = (ROOT / "kernel" / "power_core.c").read_text(encoding="utf-8")
        self.assertIn("zeroos_power_plan_split_s5", core)
        self.assertIn("before_enable(context);", core)

    def test_ci_regression_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_poweroff_gate_fail_closed.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
