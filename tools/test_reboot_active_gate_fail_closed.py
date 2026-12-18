#!/usr/bin/env python3
"""Regression tests for the fail-closed reboot-during-active-work gate (section AF).

The gate is the QEMU evidence for "reboot during active I/O / IPC / AI / GPU
work": the kernel arms one unit of active work per class, runs the ordered
shutdown and then requests a real platform reset inside a -no-reboot QEMU.
A passing run proves the transition escalated instead of wedging, recorded the
abandoned work, and actually issued the reset plan. These tests pin that
contract with a fake qemu/timeout so the gate cannot silently regress into
"timeout is fine" or "a log without abandoned-work counters is fine", and
verify the workflow carries the gate.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REBOOT_TEST = ROOT / "tools" / "reboot_active_test.sh"
KERNEL_C = ROOT / "kernel" / "kernel.c"
SHUTDOWN_C = ROOT / "kernel" / "shutdown.c"
SHUTDOWN_H = ROOT / "kernel" / "shutdown.h"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
MAKEFILE = ROOT / "Makefile"
MILESTONES = ROOT / "tools" / "boot_milestones.txt"


GOOD_LOG = """\
ZEROOS: scheduler certification passed.
ZEROOS: storage Stage 3 certification complete.
ZEROOS: session shell process reaped cleanly.
ZEROOS: shutdown active-work core self-test passed.
ZEROOS: reboot during active work gate triggered.
ZEROOS: shutdown active-work quiesced: phases=8 escalations=2 io_abandoned=1 ipc_abandoned=1 gpu_abandoned=1 caps_revoked=2.
ZEROOS: reboot during active work evidence verified: io=1 ipc=1 gpu=1.
ZEROOS: platform reset requested (8042 port=0x64 writes=1).
ZEROOS: power: storage quiesced; issuing reset write plan (1 writes).
"""


class RebootActiveGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-reboot-active-")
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
mode = os.environ.get("FAKE_REBOOT_MODE", "reset")
log = os.environ.get("FAKE_REBOOT_LOG", "")
if mode != "none" and serial:
    serial.write_text(log, encoding="utf-8")
if mode != "none" and debug:
    debug.write_text("BL\\n", encoding="utf-8")
if mode != "none" and qemu:
    Path(qemu).write_text("synthetic qemu log\\n", encoding="utf-8")
if mode == "reset":
    sys.exit(0)
if mode == "error":
    sys.exit(1)
# mode == "timeout": the guest never reset.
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
        env["FAKE_REBOOT_MODE"] = mode
        env["FAKE_REBOOT_LOG"] = log
        return subprocess.run(
            [
                "bash", str(REBOOT_TEST),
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

    def test_guest_initiated_reset_passes_with_ordered_markers(self):
        result = self.run_gate("reset")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("reboot_active_test: PASS", result.stdout)

    def test_timeout_is_a_failure(self):
        result = self.run_gate("timeout")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("never completed the platform reset", result.stdout)
        self.assertNotIn("reboot_active_test: PASS", result.stdout)

    def test_unexpected_qemu_status_is_a_failure(self):
        result = self.run_gate("error")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("expected 0 from a guest-initiated reset", result.stdout)

    def test_clean_exit_without_reset_plan_is_a_failure(self):
        result = self.run_gate("reset", log=GOOD_LOG.replace(
            "ZEROOS: power: storage quiesced; issuing reset write plan (1 writes).\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)

    def test_zero_abandoned_work_is_a_failure(self):
        """The gate exists to prove active work was abandoned, not zero."""
        result = self.run_gate("reset", log=GOOD_LOG.replace(
            "io_abandoned=1 ipc_abandoned=1 gpu_abandoned=1",
            "io_abandoned=0 ipc_abandoned=0 gpu_abandoned=0"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("does not record abandoned I/O, IPC and GPU work", result.stdout)

    def test_out_of_order_evidence_is_a_failure(self):
        reordered = (
            "ZEROOS: reboot during active work gate triggered.\n"
            "ZEROOS: reboot during active work evidence verified: io=1 ipc=1 gpu=1.\n"
            "ZEROOS: shutdown active-work quiesced: phases=8 escalations=2 io_abandoned=1 ipc_abandoned=1 gpu_abandoned=1 caps_revoked=2.\n"
            "ZEROOS: power: storage quiesced; issuing reset write plan (1 writes).\n"
            "ZEROOS: platform reset requested (8042 port=0x64 writes=1).\n"
            + "\n".join(line for line in GOOD_LOG.splitlines()
                        if "gate triggered" not in line
                        and "evidence verified" not in line
                        and "reset write plan" not in line
                        and "platform reset requested" not in line) + "\n"
        )
        result = self.run_gate("reset", log=reordered)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("out of order", result.stdout)

    def test_panic_marker_fails_the_gate(self):
        result = self.run_gate("reset", log=GOOD_LOG + "ZEROOS PANIC: synthetic\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("panic marker present", result.stdout)

    def test_gate_never_passes_no_shutdown_and_keeps_no_reboot(self):
        script = REBOOT_TEST.read_text(encoding="utf-8")
        qemu_block = script[script.index("timeout --kill-after=5s"):]
        self.assertNotIn("-no-shutdown", qemu_block)
        self.assertIn("-no-reboot", qemu_block)

    def test_workflow_runs_the_reboot_active_gate(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("name: Reboot during active work certification", workflow)
        self.assertIn("make iso-reboot-active", workflow)
        self.assertIn("tools/reboot_active_test.sh --build-dir build-reboot-active", workflow)
        self.assertIn("ZEROOS: reboot during active work gate triggered.", workflow)
        self.assertIn("ZEROOS: shutdown active-work quiesced: phases=8", workflow)
        self.assertIn("ZEROOS: reboot during active work evidence verified:", workflow)
        step = workflow.split("Reboot during active work certification", 1)[1]
        step = step.split("Build production release image", 1)[0]
        self.assertNotIn("-no-shutdown", step)

    def test_gate_is_a_compile_time_opt_in(self):
        self.assertIn("ZEROOS_TEST_REBOOT_ACTIVE", SHUTDOWN_C.read_text(encoding="utf-8"))
        self.assertIn("ZEROOS_TEST_REBOOT_ACTIVE", SHUTDOWN_H.read_text(encoding="utf-8"))
        self.assertIn("ZEROOS_TEST_REBOOT_ACTIVE", KERNEL_C.read_text(encoding="utf-8"))
        makefile = MAKEFILE.read_text(encoding="utf-8")
        self.assertIn("iso-reboot-active", makefile)
        self.assertIn("EXTRA_CFLAGS=-DZEROOS_TEST_REBOOT_ACTIVE", makefile)
        default_cflags = next(line for line in makefile.splitlines()
                              if line.startswith("CFLAGS :="))
        self.assertNotIn("ZEROOS_TEST_REBOOT_ACTIVE", default_cflags)

    def test_boot_milestone_asserts_the_active_work_core(self):
        milestones = MILESTONES.read_text(encoding="utf-8")
        self.assertIn("ZEROOS: shutdown active-work core self-test passed.", milestones)

    def test_ci_regression_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_reboot_active_gate_fail_closed.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
