#!/usr/bin/env python3
"""Guard the Stage 1 scheduler certification contract against source drift."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
CERT = (ROOT / "tools/stage1_scheduler_cert.sh").read_text()
KERNEL = (ROOT / "kernel/kernel.c").read_text()
TASK = (ROOT / "kernel/task.c").read_text()
SCHED = (ROOT / "kernel/scheduler.c").read_text()
VMM = (ROOT / "kernel/vmm.c").read_text()
MAKE = (ROOT / "Makefile").read_text()
WORKFLOW = (ROOT / ".github/workflows/build.yml").read_text()

markers = (
    "ZEROOS: SMP startup recovery contract self-test passed.",
    "ZEROOS: remote TLB full-flush acknowledgement self-test passed.",
    "ZEROOS: remote per-page TLB invalidation and frame-reuse self-test passed.",
    "ZEROOS: scheduler context bounds self-test passed.",
    "ZEROOS: scheduler priority-aging policy self-test passed.",
    "ZEROOS: scheduler affinity/offline race self-test passed.",
    "ZEROOS: scheduler deterministic trace: 01-02-04-08-10-20-40.",
    "ZEROOS: scheduler policy and affinity self-test passed.",
    "ZEROOS: timer-only preemption stress passed.",
    "ZEROOS: scheduler fairness and latency stress passed.",
    "ZEROOS: per-task FPU/SSE state isolation passed.",
    "ZEROOS: FPU/SSE state survived forced cross-CPU migration.",
    "ZEROOS: zombie reaping and slot-reuse stress passed.",
    "ZEROOS: interrupt-frame ownership invariant verified.",
    "ZEROOS: scheduler certification passed.",
    "ZEROOS: per-CPU scheduler ownership verified.",
    "ZEROOS: CPU hot-offline queue evacuation and parking passed.",
    "ZEROOS: per-task kernel-stack/TSS handoff self-test passed.",
    "ZEROOS PANIC: scheduler panic diagnostics self-test",
    "task-table invariant dump",
)
for marker in markers:
    assert marker in CERT, f"cert script omits required marker: {marker}"
    assert marker in KERNEL or marker in TASK, f"marker not emitted by kernel: {marker}"

symbols = {
    "scheduler_init": SCHED,
    "scheduler_start": SCHED,
    "scheduler_tick": SCHED,
    "scheduler_yield": SCHED,
    "scheduler_tick_remote": SCHED,
    "scheduler_sleep_ticks": SCHED,
    "task_block": TASK,
    "task_scheduler_tick": TASK,
    "task_debug_validate": TASK,
    "task_frame_resume_count": TASK,
    "task_cpu_offline": TASK,
    "task_scheduler_task_cpu_mask": TASK,
    "scheduler_fpu_probe_task": KERNEL,
    "vmm_tlb_remote_self_test": VMM,
}
for name, source in symbols.items():
    definition = re.compile(
        rf"(?m)^\s*(?:static\s+)?(?:void|int|uint64_t)\s+{re.escape(name)}\s*\("
    )
    assert definition.search(source), f"cert requires undefined/misnamed symbol: {name}"
    assert re.search(rf"\b{re.escape(name)}\b", CERT), f"cert omits linked symbol: {name}"

assert "scheduler_sleep_until" not in CERT, "nonexistent scheduler symbol must not gate certification"
assert any(
    line.startswith("check:") and "stage1-scheduler-cert" in line
    for line in MAKE.splitlines()
), "Stage 1 cert must remain in make check"
assert "stage1-scheduler-cert: CFLAGS += -DZEROOS_BOOT_CERTIFICATION" in MAKE, \
    "Stage 1 cert must compile the certification-only TLB probe"
assert "stage1-scheduler-cert: SESSION_CFLAGS += -DZEROOS_BOOT_CERTIFICATION" in MAKE, \
    "Stage 1 cert must build a consistent finite-probe image"
assert "python3 tools/test_stage1_scheduler_cert_contract.py" in WORKFLOW, \
    "Build CI must execute this regression test"
print(f"stage1 scheduler cert contract: PASS ({len(markers)} markers, {len(symbols)} linked symbols)")
