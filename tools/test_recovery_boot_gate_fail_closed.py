#!/usr/bin/env python3
"""Regression tests for the fail-closed standalone recovery boot gate.

The recovery gate boots an image whose GRUB config selects the `ZEROOS
recovery` entry, so the kernel reads `zeroos.recovery=1` from the Multiboot2
command line and skips the entire desktop bring-up. Like the ACPI S5 gate the
guest powers the machine off itself, so a QEMU timeout is a failure. These
tests pin that contract with a fake qemu/timeout and verify the workflow,
Makefile, GRUB config and kernel wiring carry the gate.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RECOVERY_TEST = ROOT / "tools" / "recovery_boot_test.sh"
POWEROFF_TEST = ROOT / "tools" / "poweroff_test.sh"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
MAKEFILE = ROOT / "Makefile"
GRUB_CFGS = [ROOT / "grub" / "grub.cfg",
             ROOT / "grub" / "grub-recovery.cfg"]
KERNEL_C = ROOT / "kernel" / "kernel.c"
RECOVERY_C = ROOT / "kernel" / "recovery_boot.c"

ISO_PLACEHOLDER = b"placeholder image; zeroos.recovery=1; never booted"

GOOD_LOG = """\
ZEROOS: ACPI power management initialized (fadt=1 s5=1 reset=0).
ZEROOS: boot mode: standalone recovery (desktop skipped).
ZEROOS: recovery boot requested by the bootloader command line (repair=0 poweroff=1).
ZEROOS: recovery: shutdown active-work core self-test passed.
ZEROOS: recovery storage discovery: sata_disks=0 nvme_namespaces=0.
ZEROOS: recovery boot started (standalone; desktop not started).
ZEROOS: recovery: no ZJFS partition found.
ZEROOS: recovery: checked 0 ZJFS partition(s).
ZEROOS: recovery boot complete.
ZEROOS: ACPI S5 shutdown requested (PM1a=0x604 PM1b=0x0 SLP_TYP=0/0 writes=1).
ZEROOS: shutdown active-work quiesced: phases=8 escalations=0 io_abandoned=0 ipc_abandoned=0 gpu_abandoned=0 caps_revoked=0.
ZEROOS: power: storage quiesced; issuing S5 write plan (1 writes).
ZEROOS: ACPI S5 power-off plan issued.
"""


class RecoveryBootGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-recovery-gate-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.fakebin = self.root / "bin"
        self.fakebin.mkdir()
        self.build = self.root / "build"
        self.build.mkdir()
        (self.build / "zeroos.iso").write_bytes(ISO_PLACEHOLDER)
        staged = self.build / "iso" / "boot" / "grub"
        staged.mkdir(parents=True)
        (staged / "grub.cfg").write_text(
            GRUB_CFGS[1].read_text(encoding="utf-8"), encoding="utf-8")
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
mode = os.environ.get("FAKE_RECOVERY_MODE", "shutdown")
log = os.environ.get("FAKE_RECOVERY_LOG", "")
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
        env["FAKE_RECOVERY_MODE"] = mode
        env["FAKE_RECOVERY_LOG"] = log
        return subprocess.run(
            [
                "bash", str(RECOVERY_TEST),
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

    def test_guest_initiated_recovery_poweroff_passes(self):
        result = self.run_gate("shutdown")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("recovery_boot_test: PASS", result.stdout)

    def test_timeout_is_a_failure(self):
        result = self.run_gate("timeout")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("never completed the recovery power-off", result.stdout)
        self.assertNotIn("recovery_boot_test: PASS", result.stdout)

    def test_unexpected_qemu_status_is_a_failure(self):
        result = self.run_gate("error")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("expected 0 from a guest-initiated recovery power-off",
                      result.stdout)

    def test_missing_recovery_marker_is_a_failure(self):
        result = self.run_gate("shutdown", log=GOOD_LOG.replace(
            "ZEROOS: recovery boot complete.\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("missing:", result.stdout)

    def test_desktop_launch_during_recovery_is_a_failure(self):
        """"A standalone recovery boot must never run the desktop bring-up."""
        result = self.run_gate("shutdown", log=GOOD_LOG.replace(
            "ZEROOS: recovery: checked 0 ZJFS partition(s).\n",
            "ZEROOS: recovery: checked 0 ZJFS partition(s).\n"
            "ZEROOS: storage Stage 3 certification complete.\n"))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("started the normal desktop bring-up", result.stdout)

    def test_out_of_order_recovery_evidence_is_a_failure(self):
        reordered = (
            "ZEROOS: recovery boot started (standalone; desktop not started).\n"
            "ZEROOS: recovery boot requested by the bootloader command line "
            "(repair=0 poweroff=1).\n"
            + "\n".join(line for line in GOOD_LOG.splitlines()
                        if "recovery boot started" not in line
                        and "recovery boot requested" not in line) + "\n"
        )
        result = self.run_gate("shutdown", log=reordered)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("out of order", result.stdout)

    def test_panic_marker_fails_the_gate(self):
        result = self.run_gate("shutdown", log=GOOD_LOG + "ZEROOS PANIC: synthetic\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("panic marker present", result.stdout)

    def test_image_built_with_desktop_grub_config_is_a_failure(self):
        staged = self.build / "iso" / "boot" / "grub" / "grub.cfg"
        staged.write_text(GRUB_CFGS[0].read_text(encoding="utf-8"),
                          encoding="utf-8")
        result = self.run_gate("shutdown")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("does not default to the ZEROOS recovery entry", result.stdout)

    def test_missing_staged_grub_config_is_a_failure(self):
        (self.build / "iso" / "boot" / "grub" / "grub.cfg").unlink()
        result = self.run_gate("shutdown")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("staged GRUB config missing", result.stdout)

    def test_gate_never_passes_no_shutdown_to_qemu(self):
        script = RECOVERY_TEST.read_text(encoding="utf-8")
        qemu_block = script[script.index("timeout --kill-after=5s"):]
        self.assertNotIn("-no-shutdown", qemu_block)
        self.assertIn("-no-reboot", qemu_block)

    def test_grub_configs_declare_the_recovery_entry(self):
        shipping = GRUB_CFGS[0].read_text(encoding="utf-8")
        recovery = GRUB_CFGS[1].read_text(encoding="utf-8")
        for text in (shipping, recovery):
            self.assertIn('menuentry "ZEROOS recovery"', text)
            self.assertIn("multiboot2 /boot/zeroos.elf zeroos.recovery=1 "
                          "zeroos.recovery.poweroff=1", text)
        # The shipped image still defaults to the desktop entry; only the
        # recovery gate image selects the recovery entry by default.
        self.assertIn("set default=0", shipping)
        self.assertIn("set default=1", recovery)
        self.assertIn("set gfxpayload=1024x768x32", shipping)

    def test_makefile_builds_the_recovery_gate_image(self):
        makefile = MAKEFILE.read_text(encoding="utf-8")
        self.assertIn("iso-recovery:", makefile)
        self.assertIn("GRUB_CFG=grub/grub-recovery.cfg", makefile)
        self.assertIn("recovery-boot-test:", makefile)
        clean_block = makefile.split("\nclean:\n", 1)[1].split("\n\n", 1)[0]
        self.assertIn("$(RECOVERY_BUILD)", clean_block)

    def test_kernel_skips_desktop_bringup_on_recovery(self):
        kernel = KERNEL_C.read_text(encoding="utf-8")
        self.assertIn("if (recovery_boot_active())", kernel)
        branch = kernel[kernel.index("if (recovery_boot_active())"):]
        branch = branch[:branch.index("scheduler_self_test")] \
            if "scheduler_self_test" in branch else branch
        # The recovery branch runs inside kernel_main and never falls through
        # into the entropy/ASLR/SMP/desktop bring-up.
        self.assertIn("recovery_boot_start()", kernel)
        self.assertIn("scheduler_start()", kernel)
        self.assertNotIn("storage_start", branch)
        self.assertNotIn("net_start", branch)
        self.assertNotIn("session_start", branch)
        recovery = RECOVERY_C.read_text(encoding="utf-8")
        self.assertIn("zeroos.recovery", recovery)

    def test_workflow_runs_the_recovery_gate(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("name: Standalone recovery boot certification", workflow)
        self.assertIn("make iso-recovery", workflow)
        self.assertIn("tools/recovery_boot_test.sh --build-dir build-recovery",
                      workflow)
        step = workflow[workflow.index("Standalone recovery boot certification"):
                        workflow.index("Build production release image")]
        # The gate script records qemu_status itself; the workflow step must
        # not swallow the run's exit status or the gate could fail green.
        self.assertNotIn("|| true", step)
        self.assertIn("trap 'zeroos_boot_gate_failure", step)
        self.assertIn("qemu_status=$?", RECOVERY_TEST.read_text(encoding="utf-8"))
        self.assertIn("ZEROOS: recovery boot started (standalone; desktop "
                      "not started).", workflow)
        self.assertIn("ZEROOS: recovery boot complete.", workflow)
        step = workflow.split("Standalone recovery boot certification", 1)[1]
        step = step.split("Build production release image", 1)[0]
        self.assertNotIn("-no-shutdown", step)

    def test_workflow_regression_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_recovery_boot_gate_fail_closed.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )

    def test_recovery_gate_is_not_the_poweroff_gate(self):
        """Both gates omit -no-shutdown; the S5 regression still sees only one."""
        self.assertNotEqual(RECOVERY_TEST.read_text(encoding="utf-8"),
                            POWEROFF_TEST.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
