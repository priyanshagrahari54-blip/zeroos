#!/usr/bin/env python3
"""Regression tests for current QEMU manifest integrity and certification gates."""

from __future__ import annotations

import json
import os
import subprocess
import tempfile
import unittest
from unittest import mock
from pathlib import Path

import qemu_manifest
from evidence_common import ROOT, current_commit


def current_revision() -> str:
    status = subprocess.run(
        ["git", "status", "--porcelain", "--untracked-files=normal"],
        cwd=ROOT, capture_output=True, check=True,
    ).stdout
    return current_commit()[:7] + ("-dirty" if status.strip() else "")


def synthetic_soak_serial_log() -> str:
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


def synthetic_serial_log() -> str:
    alternatives = {
        "entropy core self-test passed": "ZEROOS: entropy core self-test passed (sources=3).",
        "LAPIC/IOAPIC timer routing activated": "ZEROOS: LAPIC/IOAPIC timer routing activated.",
        "display primitive ready": "ZEROOS: display primitive ready.",
        "framebuffer splash painted": "ZEROOS: framebuffer splash painted (build abc1234-dirty).",
        "PS/2 keyboard input stack ready": "ZEROOS: PS/2 keyboard input stack ready.",
        "PS/2 mouse pointer ready": "ZEROOS: PS/2 mouse pointer ready.",
        "session display service attached": "ZEROOS: session display service attached (live).",
        "session desktop painted": "ZEROOS: session desktop painted across the full panel at 1024x768 (build abc1234-dirty).",
        "session pci enumeration visible": "ZEROOS: session pci enumeration visible to Ring-3 (devices=1, first=8086:1234).",
        "net0: dhcp bound address": "ZEROOS: net0: dhcp bound address=10.0.2.15 lease=3600s.",
        "net0: first hop": "ZEROOS: net0: first hop 10.0.2.2 resolved to 52:54:00:12:34:56.",
        "session (scanout present contract": "ZEROOS: session scanout present contract passed.",
        "block health": "ZEROOS: block health media_errors=0 degraded=0 flush_errors=0 flush_timeouts=0 followers_failed=0.",
        "session ai resource measured": "ZEROOS: session ai resource measured idle_peak=0 active_peak=64 load_peak=512 busy_ticks=9.",
    }
    lines = []
    milestone_file = ROOT / "tools/boot_milestones.txt"
    for original in milestone_file.read_text(encoding="utf-8").splitlines():
        line = original.strip()
        if not line or line.startswith("#") or line.startswith("never:"):
            continue
        if line.startswith("re:"):
            pattern = line[3:]
            match = next((value for key, value in alternatives.items() if key in pattern), None)
            if match is None:
                raise AssertionError(f"no synthetic line for regex milestone: {line}")
            lines.append(match)
        elif ".*" in line:
            lines.append(line.replace(".*", "1000 Hz "))
        elif line.endswith("attached at"):
            lines.append(line + " 52:54:00:12:34:56")
        else:
            lines.append(line)
    return "\n".join(lines) + "\n"


class QemuManifestFailClosedTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-qemu-manifest-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.build = self.root / "build"
        self.build.mkdir()
        self.bin_dir = self.root / "bin"
        self.bin_dir.mkdir()
        self.qemu = self.bin_dir / "qemu-system-x86_64"
        self.qemu.write_text("#!/bin/sh\necho 'QEMU emulator version 8.2.0 (manifest test)'\n", encoding="utf-8")
        self.qemu.chmod(0o755)
        self.old_path = os.environ.get("PATH", "")
        os.environ["PATH"] = str(self.bin_dir) + os.pathsep + self.old_path
        self.addCleanup(self._restore_path)
        (self.build / "zeroos.elf").write_bytes(current_revision().encode("ascii") + b"\0linked kernel fixture")
        (self.build / "zeroos.iso").write_bytes(b"linked boot image fixture")
        serial = synthetic_serial_log()
        for iteration in range(1, 4):
            (self.build / f"serial-iteration-{iteration}.log").write_text(serial, encoding="utf-8")
            (self.build / f"debug-iteration-{iteration}.log").write_text("BL\n", encoding="utf-8")
            (self.build / f"qemu-iteration-{iteration}.log").write_text("QEMU guest diagnostics\n", encoding="utf-8")
            (self.build / f"timeout-iteration-{iteration}.log").write_text(
                "timeout: sending signal TERM to command 'qemu-system-x86_64'\n"
                "ZEROOS_QEMU_TIMEOUT_STATUS=124\n",
                encoding="utf-8",
            )

    def _restore_path(self):
        os.environ["PATH"] = self.old_path

    def create(self, iterations=3, smp=2, timeout=45,
               milestones=Path("tools/boot_milestones.txt")):
        return qemu_manifest.create_manifest(
            self.build, iterations, smp, timeout, milestones=milestones
        )

    def test_no_manifest_is_not_qemu_certification(self):
        result = qemu_manifest.validate_manifest(self.build / qemu_manifest.MANIFEST_NAME, self.build)
        self.assertEqual(result["state"], "NOT_PROVIDED")
        self.assertFalse(result["eligible"])

    def test_manifest_records_and_revalidates_a_stage1_specific_milestone_gate(self):
        soak_milestones = Path("tools/stage1_scheduler_soak_milestones.txt")
        soak_serial = synthetic_soak_serial_log()
        for iteration in range(1, 4):
            (self.build / f"serial-iteration-{iteration}.log").write_text(
                soak_serial, encoding="utf-8"
            )

        manifest_path = self.create(milestones=soak_milestones)
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        self.assertEqual(manifest["milestone_gate"]["path"],
                         "tools/stage1_scheduler_soak_milestones.txt")
        result = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(result["state"], "CURRENT_QEMU_PASS_UNATTESTED", result["reason"])

        manifest["milestone_gate"]["path"] = "../boot_milestones.txt"
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        invalid = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(invalid["state"], "INVALID")
        self.assertIn("inside the repository", invalid["reason"])

    def test_manifest_records_the_debug_exit_device_used_by_the_runner(self):
        manifest_path = self.create()
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        arguments = manifest["runs"][0]["command_args"]
        self.assertIn("isa-debug-exit,iobase=0xf4,iosize=0x04", arguments)

    def test_complete_current_manifest_is_only_an_unattested_pass(self):
        manifest_path = self.create()
        result = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(result["state"], "CURRENT_QEMU_PASS_UNATTESTED", result["reason"])
        self.assertEqual(len(result["serial_logs"]), 3)
        self.assertEqual(result["commit_sha"], current_commit())
        self.assertFalse(result["state"] == "CURRENT_QEMU_CERTIFIED")

    def test_qemu_certification_requires_verified_github_attestation(self):
        manifest_path = self.create()
        with mock.patch.object(
            qemu_manifest, "_verify_github_attestation",
            return_value=(True, "GitHub artifact attestation verified"),
        ):
            result = qemu_manifest.validate_manifest(
                manifest_path, self.build, verify_github_attestation=True,
                repository="owner/repository",
            )
        self.assertEqual(result["state"], "CURRENT_QEMU_CERTIFIED", result["reason"])

    def test_failed_github_attestation_verification_stays_unattested(self):
        manifest_path = self.create()
        with mock.patch.object(
            qemu_manifest, "_verify_github_attestation",
            return_value=(False, "attestation not found"),
        ):
            result = qemu_manifest.validate_manifest(
                manifest_path, self.build, verify_github_attestation=True,
                repository="owner/repository",
            )
        self.assertEqual(result["state"], "CURRENT_QEMU_PASS_UNATTESTED")
        self.assertIn("attestation not found", result["reason"])

    def test_static_milestone_text_without_a_manifest_cannot_certify(self):
        self.assertIn("ZEROOS: foundation milestone reached", (ROOT / "tools/boot_milestones.txt").read_text())
        result = qemu_manifest.validate_manifest(self.build / "missing.json", self.build)
        self.assertEqual(result["state"], "NOT_PROVIDED")

    def test_single_run_or_short_timeout_is_only_a_pass_not_certification(self):
        one_run = self.create(iterations=1, smp=1, timeout=1)
        result = qemu_manifest.validate_manifest(one_run, self.build)
        self.assertEqual(result["state"], "CURRENT_QEMU_PASS_NOT_CERTIFIED")
        self.assertFalse(result["eligible"])

    def test_stale_or_tampered_build_artifacts_fail_closed(self):
        manifest_path = self.create()
        (self.build / "zeroos.iso").write_bytes(b"changed image")
        result = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(result["state"], "INVALID")
        self.assertIn("ISO hash", result["reason"])

    def test_modified_serial_evidence_invalidates_manifest(self):
        manifest_path = self.create()
        (self.build / "serial-iteration-2.log").write_text("edited after QEMU\n", encoding="utf-8")
        result = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(result["state"], "INVALID")
        self.assertIn("hash mismatch", result["reason"])

    def test_false_certification_flag_is_rejected(self):
        manifest_path = self.create(iterations=1, smp=1, timeout=1)
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest["qemu"]["certification_eligible"] = True
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        result = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(result["state"], "INVALID")
        self.assertIn("inconsistent", result["reason"])

    def test_missing_any_iteration_log_cannot_be_hidden_by_a_passing_sibling(self):
        manifest_path = self.create()
        (self.build / "timeout-iteration-3.log").unlink()
        result = qemu_manifest.validate_manifest(manifest_path, self.build)
        self.assertEqual(result["state"], "INVALID")
        self.assertIn("missing or hash mismatch", result["reason"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
