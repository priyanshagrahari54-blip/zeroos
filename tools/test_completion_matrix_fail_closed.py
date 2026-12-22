#!/usr/bin/env python3
"""Regression tests for distinct implementation, QEMU, and hardware evidence."""

from __future__ import annotations

import contextlib
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

import completion_matrix as matrix
import test_g560_benchmark_fail_closed as benchmark_fixture

ROOT = Path(__file__).resolve().parents[1]


class CompletionMatrixFailClosedTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-completion-matrix-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.hardware_dir = self.root / "hardware"
        self.hardware_dir.mkdir()
        self.build_dir = self.root / "build"
        self.build_dir.mkdir()

    def test_area_boot_coverage_names_real_shared_milestones(self):
        milestones = matrix.boot_milestones()
        for spec in matrix.AREA:
            for marker in spec["boot"]:
                with self.subTest(area=spec["area"], marker=marker):
                    self.assertIn(marker, milestones)

    def test_ci_attests_qemu_manifest_before_requiring_certified_matrix(self):
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        self.assertIn("id-token: write", workflow)
        self.assertIn("attestations: write", workflow)
        self.assertIn("uses: actions/attest-build-provenance@v2", workflow)
        self.assertIn("subject-path: build/qemu_certification_manifest.json", workflow)
        self.assertIn("--verify-qemu-attestation --qemu-repository", workflow)
        self.assertIn("Generate unattested pull-request completion matrix", workflow)

    def test_completion_matrix_builds_every_host_binary_it_inspects(self):
        """COMPLETION_MATRIX.md must be generated from the same inputs in every build order.

        `make check` runs `completion-matrix` alongside the host-test targets.
        If a compiled host-test binary is missing from its prerequisite list,
        the matrix is written (and the tracked doc rewritten) before that binary
        exists, producing a "host test binary missing" document that differs
        from the post-build one. In CI that leaves the working tree dirty after
        the kernel was compiled, which breaks the clean-revision binding of the
        QEMU manifest (qemu_manifest.py create then exits non-zero after the
        boots passed).
        """
        import re
        makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
        lines = makefile.splitlines()
        builders: dict[str, set[str]] = {}
        current = None
        for line in lines:
            header = re.match(r"^([A-Za-z0-9_.-]+):", line)
            if header and not line.startswith(("\t", " ")):
                current = header.group(1)
                continue
            if line.startswith("\t") and current:
                for binary in re.findall(r"\$\(BUILD\)/([A-Za-z0-9_.-]+)", line):
                    builders.setdefault(binary, set()).add(current)
        # The prerequisite list of the completion-matrix rule, joining
        # backslash-continued lines (a continued line may start with a tab and
        # is still part of the prerequisite list, not a recipe).
        prereqs: list[str] = []
        joined = makefile.replace("\\\n", " ")
        for line in joined.splitlines():
            if line.startswith("completion-matrix:"):
                prereqs = line.split(":", 1)[1].split()
                break
        self.assertTrue(prereqs, "completion-matrix rule not found in Makefile")
        inspected = set()
        for spec in matrix.AREA:
            inspected.update(spec["host"])
        compiled = sorted(name for name in inspected if name in builders)
        self.assertTrue(compiled, "expected at least one compiled host-test binary")
        # A binary may be an output of a shared target (hardware-core-test
        # builds many of them); require that at least one builder is a
        # prerequisite of completion-matrix for every compiled binary.
        unbuilt = [name for name in compiled
                   if not (builders[name] & set(prereqs))]
        self.assertEqual(
            unbuilt, [],
            "completion-matrix must depend on the targets that build the "
            f"compiled host-test binaries it inspects; missing: {unbuilt}",
        )

    def test_bluetooth_host_policy_tests_do_not_claim_real_a2dp_audio(self):
        spec = next(item for item in matrix.AREA if item["area"] == "Bluetooth")
        status, evidence, _qemu_state = matrix.classify(
            spec, None, {"desktop-tests"}, set(),
            {"state": "NOT_PROVIDED"}, {}, [], "build",
        )
        self.assertNotEqual(status, "G560_VALIDATED")
        self.assertIn("no real HCI transport", evidence)
        self.assertIn("physical earbuds test", evidence)

    def test_static_boot_milestones_do_not_award_qemu_certification(self):
        spec = {
            "area": "Boot",
            "sources": ["boot/boot.S"],
            "linked": [],
            "host": [],
            "boot": ["foundation milestone reached"],
            "docs": [],
        }
        self.assertIn("foundation milestone reached", matrix.boot_milestones())
        status, evidence, qemu_state = matrix.classify(
            spec, None, set(), matrix.boot_milestones(),
            {"state": "NOT_PROVIDED"}, {}, [], "build",
        )
        self.assertNotEqual(status, "QEMU_CERTIFIED")
        self.assertEqual(qemu_state, "NOT_PROVIDED")
        self.assertIn("expectations only", evidence)

    def test_unattested_current_qemu_logs_do_not_award_qemu_certification(self):
        spec = {
            "area": "Boot",
            "sources": ["boot/boot.S"],
            "linked": [],
            "host": [],
            "boot": ["foundation milestone reached"],
            "docs": [],
        }
        status, evidence, qemu_state = matrix.classify(
            spec, None, set(), matrix.boot_milestones(),
            {"state": "CURRENT_QEMU_PASS_UNATTESTED"}, {}, [], "build",
        )
        self.assertNotEqual(status, "QEMU_CERTIFIED")
        self.assertEqual(qemu_state, "CURRENT_QEMU_PASS_UNATTESTED")
        self.assertIn("static milestones are expectations only", evidence)

    def test_nonempty_hardware_directory_does_not_validate_hardware(self):
        (self.hardware_dir / "notes.txt").write_text("G560 certified", encoding="utf-8")
        result = matrix.inspect_hardware_reports(self.hardware_dir)
        self.assertEqual(result["state"], "NOT_PROVIDED")
        (self.hardware_dir / "partial.json").write_text(
            json.dumps({"memory_measurements": {"total_idle_ram_mb": 150}}),
            encoding="utf-8",
        )
        result = matrix.inspect_hardware_reports(self.hardware_dir)
        self.assertEqual(result["state"], "INCOMPLETE_OR_TARGETS_FAIL")
        self.assertIn("INVALID/STALE", result["details"])

    def test_complete_hashed_hardware_targets_are_never_labeled_certified(self):
        report = benchmark_fixture.make_report(self.hardware_dir)
        report_path = self.hardware_dir / "physical-run.json"
        report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
        result = matrix.inspect_hardware_reports(self.hardware_dir)
        self.assertEqual(result["state"], "TARGETS_PASS_NOT_CERTIFIED")
        self.assertIn("collector/sign-off unverified", result["details"])

    def test_matrix_cli_marks_static_expectations_and_rejects_qemu_floor(self):
        command = [
            "python3", str(ROOT / "tools/completion_matrix.py"),
            "--build-dir", str(self.build_dir),
            "--hardware-report-dir", str(self.hardware_dir),
        ]
        result = subprocess.run(command, cwd=ROOT, text=True,
                               capture_output=True, check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Current QEMU evidence: **NOT_PROVIDED**", result.stdout)
        self.assertIn("Physical G560 evidence: **NOT_PROVIDED**", result.stdout)
        self.assertNotIn("| Boot | QEMU_CERTIFIED |", result.stdout)
        self.assertNotIn("| G560 hardware | G560_VALIDATED |", result.stdout)

        failed = subprocess.run(
            command + ["--strict", "Boot=QEMU_CERTIFIED"],
            cwd=ROOT, text=True, capture_output=True, check=False,
        )
        self.assertEqual(failed.returncode, 1, failed.stdout + failed.stderr)
        self.assertIn("Boot:", failed.stderr)

    def test_unattested_current_run_is_not_misreported_as_historical_invalid(self):
        text = matrix.render(
            [], "build",
            {"state": "CURRENT_QEMU_PASS_UNATTESTED", "reason": "attestation absent"},
            {"state": "NOT_PROVIDED", "details": "no JSON measurement reports"},
        )
        self.assertIn("Current QEMU evidence: **CURRENT_QEMU_PASS_UNATTESTED**", text)
        self.assertIn("Historical QEMU record: no separate historical manifest supplied", text)

    def test_historical_qemu_record_is_separated_from_current_status(self):
        qemu_manifest = self.build_dir / "old-qemu.json"
        qemu_manifest.write_text(
            json.dumps({
                "schema_version": 1,
                "manifest_type": "zeroos-qemu-boot-manifest",
                "run_id": "not-a-real-run",
            }),
            encoding="utf-8",
        )
        # The malformed historical record is shown as invalid and never affects
        # current QEMU or physical-hardware status.
        command = [
            "python3", str(ROOT / "tools/completion_matrix.py"),
            "--build-dir", str(self.build_dir),
            "--hardware-report-dir", str(self.hardware_dir),
            "--historical-qemu-manifest", str(qemu_manifest),
        ]
        result = subprocess.run(command, cwd=ROOT, text=True,
                               capture_output=True, check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Current QEMU evidence: **NOT_PROVIDED**", result.stdout)
        self.assertIn("Historical QEMU record: manifest invalid", result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
