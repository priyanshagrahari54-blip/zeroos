#!/usr/bin/env python3
"""Regression tests for the fail-closed guest Wi-Fi capability gate.

The gate boots the ZEROOS_TEST_WIFI_PROBE certification image. The
probe exercises the kernel Wi-Fi driver core in the guest and proves
the staging claim discipline ("Wi-Fi support is claimed only for
tested adapters"): the explicit capability report shows zero claimed
adapters, a synthetic untested registration is refused by the claimed
lookup, and the association lifecycle validates. No adapter is bound
(QEMU has no WLAN device model to test one against), so the claim
stays empty by construction. The guest stays alive, so the expected
stop is the timeout supervisor (124/137 plus its TERM marker); a
timeout-like status without the marker, an early QEMU exit, a missing
or out-of-order marker, a nonzero claimed count, a probe-failed line,
or a panic all fail. These tests pin that contract with a fake
qemu/timeout and verify the workflow, Makefile and kernel wiring.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
WIFI_TEST = ROOT / "tools" / "wifi_guest_test.sh"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
MAKEFILE = ROOT / "Makefile"
PROBE_C = ROOT / "kernel" / "wifi_probe.c"
CORE_C = ROOT / "kernel" / "wifi_core.c"
KERNEL_C = ROOT / "kernel" / "kernel.c"

ISO_PLACEHOLDER = b"placeholder image; ZEROOS_TEST_WIFI_PROBE; never booted"

# Keep this fixture in order: capability -> refused -> lifecycle ->
# complete.
GOOD_LOG = """\
ZEROOS: wifi0: capability adapters_registered=0 adapters_claimed=0.
ZEROOS: wifi0: untested adapter refused vendor=0x8086 device=0x24f3 claimed=0.
ZEROOS: wifi0: assoc lifecycle verified state=0 backoff_ms=800.
ZEROOS: wifi0: wifi capability probe complete claimed=0 refused_untested=1.
ZEROOS: session shell
"""


class WifiGuestGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-wifi-gate-")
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
if result.returncode == 124 and os.environ.get("FAKE_WIFI_NO_TERM") != "1":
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
mode = os.environ.get("FAKE_WIFI_MODE", "good")
log = os.environ.get("FAKE_WIFI_LOG", "")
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
        env["FAKE_WIFI_MODE"] = mode
        env["FAKE_WIFI_LOG"] = log
        if no_term:
            env["FAKE_WIFI_NO_TERM"] = "1"
        return subprocess.run(
            [
                "bash", str(WIFI_TEST),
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
        self.assertIn("wifi_guest_test: PASS", result.stdout)

    def test_missing_refusal_marker_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: wifi0: untested adapter refused vendor=0x8086 "
            "device=0x24f3 claimed=0.\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)
        self.assertNotIn("wifi_guest_test: PASS", result.stdout)

    def test_nonzero_claimed_count_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "adapters_registered=0 adapters_claimed=0.",
            "adapters_registered=1 adapters_claimed=1."))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("nonzero adapter count", result.stdout)

    def test_probe_failure_line_is_a_failure(self):
        result = self.run_gate(log=GOOD_LOG.replace(
            "ZEROOS: wifi0: wifi capability probe complete claimed=0 "
            "refused_untested=1.\n",
            "ZEROOS: wifi0: probe failed stage=claim-gate.\n"
            "ZEROOS: wifi0: wifi capability probe complete claimed=0 "
            "refused_untested=1.\n"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("reported failure", result.stdout)

    def test_out_of_order_evidence_is_a_failure(self):
        lines = GOOD_LOG.splitlines()
        reordered = "\n".join(
            [lines[0], lines[2], lines[1], lines[3], lines[4]]) + "\n"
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
            ["bash", str(WIFI_TEST), "--serial-log", str(captured)],
            cwd=ROOT, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_gate_stays_alive_and_annotates_failures(self):
        script = WIFI_TEST.read_text(encoding="utf-8")
        self.assertIn("-no-shutdown", script)
        # Failures must be diagnosable from the checks API: the wifi0
        # lines are emitted as an annotation instead of relying on the
        # job log.
        self.assertIn("::error title=wifi0 serial lines::", script)
        self.assertIn("::error title=wifi_guest_test missing marker::",
                      script)
        self.assertIn("-no-reboot", script)
        self.assertIn("qemu_status=$?", script)

    def test_kernel_probe_is_gated_and_pure_core_exists(self):
        probe = PROBE_C.read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_WIFI_PROBE", probe)
        self.assertIn("ZEROOS: wifi0: capability adapters_registered=",
                      probe)
        self.assertIn("ZEROOS: wifi0: untested adapter refused vendor=", 
                      probe)
        self.assertIn("ZEROOS: wifi0: wifi capability probe complete ",
                      probe)
        self.assertIn("wifi_adapter_claimed(&registry", probe)
        core = CORE_C.read_text(encoding="utf-8")
        for symbol in ("wifi_register_adapter",
                       "wifi_claimed_count",
                       "wifi_adapter_claimed",
                       "wifi_capability_report",
                       "wifi_assoc_next",
                       "wifi_reconnect_backoff_ms"):
            self.assertIn(symbol, core)
        kernel = KERNEL_C.read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_WIFI_PROBE", kernel)
        self.assertIn("wifi_probe_start()", kernel)

    def test_makefile_builds_probe_image_and_host_test(self):
        makefile = MAKEFILE.read_text(encoding="utf-8")
        self.assertIn("wifi_core", makefile)
        self.assertIn("iso-wifi-probe:", makefile)
        self.assertIn("-DZEROOS_TEST_WIFI_PROBE", makefile)
        self.assertIn("BUILD=$(WIFI_PROBE_BUILD)", makefile)
        self.assertIn("wifi-probe-guest-test:", makefile)
        self.assertIn("tests/wifi_core_test.c kernel/wifi_core.c", makefile)
        clean_block = makefile.split("\nclean:\n", 1)[1].split("\n\n", 1)[0]
        self.assertIn("$(WIFI_PROBE_BUILD)", clean_block)

    def test_workflow_runs_the_guest_wifi_gate(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("name: Guest Wi-Fi capability certification",
                      workflow)
        step = workflow.split("Guest Wi-Fi capability certification",
                              1)[1]
        step = step.split("\n      - name:", 1)[0]
        self.assertIn("make iso-wifi-probe", step)
        self.assertIn("tools/wifi_guest_test.sh --build-dir build-wifiprobe",
                      step)
        self.assertIn("trap 'zeroos_boot_gate_failure", step)
        self.assertIn("ZEROOS: wifi0: capability adapters_registered=0",
                      step)
        self.assertIn("ZEROOS: wifi0: wifi capability probe complete",
                      step)
        self.assertNotIn("|| true", step)

    def test_workflow_regression_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_wifi_guest_gate_fail_closed.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
