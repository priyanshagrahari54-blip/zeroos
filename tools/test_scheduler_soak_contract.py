#!/usr/bin/env python3
"""Fail-closed source/CI contract for the dedicated Stage 1 scheduler soak."""
from pathlib import Path
import re

from check_scheduler_soak_log import validate_log

ROOT = Path(__file__).resolve().parents[1]
MAKE = (ROOT / "Makefile").read_text()
STRESS = (ROOT / "kernel/scheduler_stress.c").read_text()
STRESS_H = (ROOT / "kernel/scheduler_stress.h").read_text()
KERNEL = (ROOT / "kernel/kernel.c").read_text()
CERT = (ROOT / "tools/stage1_scheduler_soak_cert.sh").read_text()
RUNNER = (ROOT / "tools/scheduler_soak_test.sh").read_text()
BOOT_TEST = (ROOT / "tools/boot_test.sh").read_text()
QEMU_MANIFEST = (ROOT / "tools/qemu_manifest.py").read_text()
SOAK_MILESTONES = (ROOT / "tools/stage1_scheduler_soak_milestones.txt").read_text()
STAGE1_CI = (ROOT / ".github/workflows/stage1-scheduler.yml").read_text()
BUILD_CI = (ROOT / ".github/workflows/build.yml").read_text()


def check(name: str, condition: bool) -> None:
    if not condition:
        raise AssertionError(f"scheduler soak contract missing: {name}")


check("soak duration and timed-sleep interval are explicit and bounded",
      "#define ZEROOS_STAGE1_SOAK_TICKS 60000ULL" in STRESS_H and
      "#define ZEROOS_STAGE1_SOAK_SLEEP_TICKS 10ULL" in STRESS_H and
      "#define ZEROOS_STAGE1_SOAK_WORKERS 4U" in STRESS_H)
check("soak code fails compilation outside certification builds",
      "ZEROOS_TEST_SCHEDULER_SOAK" in STRESS and
      "ZEROOS_BOOT_CERTIFICATION" in STRESS and
      re.search(r"#\s*error[^\n]*(certification|CERTIFICATION)", STRESS))
check("workers exercise yield, timed sleep, and task-table invariants with a named failure reason",
      "scheduler_yield()" in STRESS and
      "scheduler_sleep_ticks(ZEROOS_STAGE1_SOAK_SLEEP_TICKS)" in STRESS and
      "scheduler_soak_worker_fail(worker,\"timed sleep failed\")" in STRESS and
      "task_debug_validate()" in STRESS)
check("worker progress, CPU coverage, completion, and failure are observable",
      all(token in STRESS for token in (
          "worker_iterations", "worker_cpu_mask", "workers_completed",
          "failures", "scheduler_stress_start", "scheduler_stress_poll",
          "task_lookup")))
soak_start_marker = (
    'serial_write_public("ZEROOS: scheduler SMP soak started '
    '(workers=4, target_ticks=60000).\\n");'
)
soak_start_function = STRESS.find("int scheduler_stress_start(")
soak_start_log = STRESS.find(soak_start_marker, soak_start_function)
soak_first_worker_create = STRESS.find("if (task_create(", soak_start_function)
check("exact soak-start line is emitted before any worker can log",
      soak_start_function >= 0 and soak_start_log > soak_start_function and
      soak_first_worker_create > soak_start_log and
      soak_start_marker not in KERNEL)
check("worker exit preserves a failed phase for post-mortem diagnostics",
      re.search(
          r"if\s*\(atomic_u64_load\(&scheduler_soak_worker_phases\[worker\]\)"
          r"\s*!=\s*ZEROOS_STAGE1_SOAK_PHASE_FAILED\)\s*"
          r"atomic_u64_store\(&scheduler_soak_worker_phases\[worker\],\s*"
          r"ZEROOS_STAGE1_SOAK_PHASE_DONE\)", STRESS) is not None)
check("soak poll retains per-worker iteration, CPU, and phase diagnostics on progress and failure",
      all(token in STRESS_H for token in ("worker_iterations", "worker_cpu_masks", "worker_phases")) and
      all(token in KERNEL for token in ("scheduler SMP soak failure", "worker_cpu_mask=", "_phase=")))
check("boot monitor starts soak after normal scheduler certification and gates hot-offline",
      "#ifdef ZEROOS_TEST_SCHEDULER_SOAK" in KERNEL and
      "scheduler_stress_start()" in KERNEL and
      "scheduler_stress_poll(" in KERNEL and
      "ZEROOS: scheduler SMP soak passed" in KERNEL and
      KERNEL.index("scheduler_stress_poll(") < KERNEL.index("task_cpu_offline(1)"))
check("overall guest deadline accounts for the named soak plus cleanup margin",
      "ZEROOS_STAGE1_SOAK_TICKS" in KERNEL and
      "ZEROOS_STAGE1_SOAK_DRAIN_TICKS" in STRESS_H)
check("drain-time polling cannot emit progress beyond the required soak window",
      re.search(
          r"if\s*\(soak_status==0\s*&&\s*"
          r"result\.elapsed_ticks\s*<\s*ZEROOS_STAGE1_SOAK_TICKS\s*&&\s*"
          r"result\.elapsed_ticks\s*>=scheduler_soak_last_report\s*\+",
          KERNEL) is not None)
check("dedicated Make target builds and certifies the isolated certification image, then runs QEMU",
      re.search(r"(?m)^stage1-scheduler-soak:", MAKE) is not None and
      "ZEROOS_CERTIFICATION=1" in MAKE and
      "ZEROOS_TEST_SCHEDULER_SOAK" in MAKE and
      "stage1_scheduler_soak_cert.sh" in MAKE and
      "python3 tools/test_scheduler_soak_contract.py" in MAKE and
      "python3 tools/test_scheduler_soak_failure_report.py" in MAKE and
      "scheduler_soak_test.sh" in MAKE and
      'command -v "$$tool"' in MAKE)
check("soak linked-image certification requires the real API symbols",
      all(name in CERT for name in ("scheduler_stress_start", "scheduler_stress_poll")))
check("runner uses one 4-vCPU boot with a 900-second external timeout and requires completion",
      "--iterations 1" in RUNNER and "--smp 4" in RUNNER and
      'timeout_s="${2:-900}"' in RUNNER and
      "scheduler_soak_test.sh $(STAGE1_SOAK_BUILD) 900" in MAKE and
      '--timeout "$timeout_s"' in RUNNER and
      "check_scheduler_soak_log.py" in RUNNER and
      "minimum_worker_iterations" in (ROOT / "tools/check_scheduler_soak_log.py").read_text())
check("QEMU manifest binds its selected milestone path and hash during create and validation",
      "--milestones \"$milestones\"" in BOOT_TEST and
      "milestones: Path = Path(\"tools/boot_milestones.txt\")" in QEMU_MANIFEST and
      "milestone_relative" in QEMU_MANIFEST and
      "_required_boot_gate_passed(serial_path,current_milestone_file)" in QEMU_MANIFEST and
      "milestone_gate.path must be a normalized repository-relative path" in QEMU_MANIFEST)
check("soak uses a Stage 1-only boot milestone set, not unrelated Stage 2 gates",
      "--milestones) milestones=\"$2\"" in BOOT_TEST and
      "--milestones tools/stage1_scheduler_soak_milestones.txt" in RUNNER and
      all(marker in SOAK_MILESTONES for marker in (
          "ZEROOS: scheduler certification passed.",
          "ZEROOS: scheduler SMP soak started",
          "ZEROOS: scheduler SMP soak passed.",
          "ZEROOS: CPU hot-offline queue evacuation and parking passed.",
          "never:ZEROOS PANIC:")) and
      "ZEROOS: Ring-3 transition" not in SOAK_MILESTONES)
check("Stage 1 CI runs a bounded soak and always uploads raw guest logs",
      "timeout-minutes: 30" in STAGE1_CI and
      "make stage1-scheduler-soak" in STAGE1_CI and
      "timeout-minutes: 25" in STAGE1_CI and
      "grub-pc-bin" in STAGE1_CI and "xorriso" in STAGE1_CI and
      "qemu-system-x86" in STAGE1_CI and
      "actions/attest-build-provenance@v2" in STAGE1_CI and
      "report_scheduler_soak_failure.py" in STAGE1_CI and
      "subject-path: build-stage1-soak/qemu_certification_manifest.json" in STAGE1_CI and
      "if: always()" in STAGE1_CI and
      "build-stage1-soak/serial-iteration-*.log" in STAGE1_CI and
      "build-stage1-soak/qemu-iteration-*.log" in STAGE1_CI)
TASK = (ROOT / "kernel/task.c").read_text()
check("kernel and task-invariant panics fail the QEMU guest immediately instead of waiting for the wall timeout",
      "ZEROOS_TEST_SCHEDULER_SOAK" in KERNEL and
      "qemu_failure_code=0x11U" in KERNEL and
      '"outl %0, %1"' in KERNEL and
      "ZEROOS: scheduler SMP soak failure" in KERNEL and
      "task_test_qemu_failure_exit();" in TASK and
      "task-table invariant dump" in TASK and
      "isa-debug-exit,iobase=0xf4,iosize=0x04" in BOOT_TEST)
check("post-soak hot-offline diagnostics identify each request/ack stage",
      "ZEROOS: scheduler soak hot-offline call started" in KERNEL and
      "ZEROOS: scheduler soak hot-offline call returned result=" in KERNEL and
      all(marker in TASK for marker in (
          "phase=request-published", "phase=ipi-sent", "phase=ack-observed",
          "AP CPU-offline acknowledgement timed out.",
          "AP scheduler CPU quiesced and parked")))
check("failure-tail diagnostics are tested and run only after a failed soak",
      "python3 tools/test_scheduler_soak_failure_report.py" in STAGE1_CI and
      "if: failure()" in STAGE1_CI and
      "report_scheduler_soak_failure.py" in STAGE1_CI)
check("main Build CI executes the soak contract and diagnostics regression",
      "python3 tools/test_scheduler_soak_contract.py" in BUILD_CI and
      "python3 tools/test_scheduler_soak_failure_report.py" in BUILD_CI)

valid_log = [
    "ZEROOS: SMP CPU topology: discovered=4 online=4.",
    "ZEROOS: scheduler certification passed.",
    "ZEROOS: per-CPU scheduler ownership verified.",
    "ZEROOS: scheduler SMP soak started (workers=4, target_ticks=60000).",
]
valid_log.extend(
    f"ZEROOS: scheduler SMP soak progress elapsed_ticks={tick} total_iterations=400000 workers_completed=4."
    for tick in range(6000, 60000, 6000)
)
valid_log.extend([
    "ZEROOS: scheduler SMP soak passed.",
    "ZEROOS: scheduler SMP soak result elapsed_ticks=60000 total_iterations=400000 minimum_worker_iterations=100000 worker_cpu_mask=15 failures=0.",
    "ZEROOS: CPU hot-offline queue evacuation and parking passed.",
])
valid_text = "\r\n".join(valid_log) + "\r\n"
check("host parser accepts complete ten-minute SMP evidence",
      validate_log(valid_text)["progress_records"] == 9)
boundary_progress = (
    "ZEROOS: scheduler SMP soak progress elapsed_ticks=60000 "
    "total_iterations=400000 workers_completed=4.\r\n"
)
check("host parser permits the bounded stop-tick progress record",
      validate_log(valid_text.replace("ZEROOS: scheduler SMP soak passed.",
                                     boundary_progress + "ZEROOS: scheduler SMP soak passed."))["progress_records"] == 10)
for label, invalid in (
    ("missing progress", valid_text.replace(next(line for line in valid_log if "soak progress" in line) + "\r\n", "", 1)),
    ("short duration", valid_text.replace("elapsed_ticks=60000 total_iterations", "elapsed_ticks=59999 total_iterations")),
    ("single CPU", valid_text.replace("worker_cpu_mask=15", "worker_cpu_mask=1")),
    ("low worker progress", valid_text.replace("minimum_worker_iterations=100000", "minimum_worker_iterations=99999")),
    ("reported failure", valid_text.replace("failures=0", "failures=1")),
):
    try:
        validate_log(invalid)
    except ValueError:
        pass
    else:
        raise AssertionError(f"scheduler soak log parser accepted invalid case: {label}")
print("Stage 1 scheduler soak contract: PASS (10-minute 4-vCPU gate, bounded and fail-closed)")
