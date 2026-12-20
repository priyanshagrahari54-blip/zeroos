#!/usr/bin/env python3
"""Regression tests for the isolated H4 scheduler-race evidence gate."""
from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from check_scheduler_race_log import RaceLogError, validate_h4_log  # noqa: E402


ITERATIONS = 10_000


def _valid_log(smp: int = 2) -> str:
    return f"""ZEROOS: scheduler certification passed.
ZEROOS: per-CPU scheduler ownership verified.
ZEROOS: H4 scheduler race stress started vcpus={smp} attempts_per_class=10000 schedule=early-wake,timeout,deadline-edge,timer-wrap,concurrent-wake.
ZEROOS: H4 scheduler transition IRQ deferral verified blocked_probes=1 blocked_tick_skips=1 blocked_reschedule_skips=1 runnable_probes=1 runnable_tick_skips=1 runnable_reschedule_skips=1 failures=0.
ZEROOS: H4 remote wait prepare/commit race complete attempts=10000 woken=10000 committed=10000 duplicate_rejects=10000 terminal=10000 failures=0.
ZEROOS: H4 timed sleep timeout/wake/cancel complete attempts=10000 early_wakes=3334 forced_timeouts=3333 edge_attempts=3333 edge_wakes=2000 edge_timeouts=1333 wake_wins=5334 timeout_wins=4666 terminal=10000 duplicate_rejects=10000 failures=0.
ZEROOS: H4 timed-sleep timer wrap complete start_tick=18446744073709550615 deadline_tick=999 observed_tick=1000 delay_ticks=2000 wrapped=1 expired=1 task_reaped=1 failures=0.
ZEROOS: H4 concurrent task_wake callers complete attempts=1000 bsp_wins=1000 ap_wins=0 rejected=1000 contended=1000 failures=0.
ZEROOS: H4 child exit/wait/reap complete attempts=10000 prepared=10000 exits=10000 wakeups=10000 reaped=10000 failures=0.
ZEROOS: H4 process/thread/task reuse complete attempts=10000 pid_slot_reused=10000 tid_slot_reused=10000 task_slot_reused=10000 stale_ids=10000 task_reaped=10000 failures=0.
ZEROOS: H4 scheduler race certification PASSED vcpus={smp} iterations_per_class=10000 failures=0.
ZEROOS: H4 QEMU debug-exit success code=0x10.
"""


class SchedulerRaceLogTests(unittest.TestCase):
    def test_valid_two_vcpu_log(self) -> None:
        result = validate_h4_log(_valid_log(2), 2)
        self.assertEqual(result["result"], "PASS")
        self.assertEqual(result["iterations_per_class"], ITERATIONS)

    def test_valid_four_vcpu_log(self) -> None:
        self.assertEqual(validate_h4_log(_valid_log(4), 4)["vcpus"], 4)

    def test_rejects_unbalanced_deadline_edge_winners(self) -> None:
        text = _valid_log().replace("edge_timeouts=1333", "edge_timeouts=1332")
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_missing_edge_winner_counter(self) -> None:
        text = _valid_log().replace(" edge_wakes=2000", "")
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_timer_deadline_that_did_not_wrap(self) -> None:
        text = _valid_log().replace("deadline_tick=999", "deadline_tick=18446744073709550615")
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_missing_concurrent_wake_evidence(self) -> None:
        text = _valid_log().replace(
            "ZEROOS: H4 concurrent task_wake callers complete attempts=1000 "
            "bsp_wins=1000 ap_wins=0 rejected=1000 contended=1000 failures=0.\n",
            "",
        )
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_unexpected_concurrent_wake_winner_split(self) -> None:
        text = _valid_log().replace("bsp_wins=1000 ap_wins=0", "bsp_wins=999 ap_wins=1")
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_nonzero_failure_count(self) -> None:
        text = _valid_log().replace("failures=0.", "failures=1.", 1)
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_wrong_vcpu_count(self) -> None:
        with self.assertRaises(RaceLogError):
            validate_h4_log(_valid_log(4), 2)

    def test_rejects_missing_transition_interrupt_probe(self) -> None:
        text = _valid_log().replace(
            "ZEROOS: H4 scheduler transition IRQ deferral verified "
            "blocked_probes=1 blocked_tick_skips=1 "
            "blocked_reschedule_skips=1 runnable_probes=1 "
            "runnable_tick_skips=1 runnable_reschedule_skips=1 failures=0.\n",
            "",
        )
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_failed_transition_interrupt_probe(self) -> None:
        text = _valid_log().replace(
            "runnable_reschedule_skips=1 failures=0.",
            "runnable_reschedule_skips=0 failures=1.",
        )
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_missing_runnable_transition_probe(self) -> None:
        text = _valid_log().replace(
            "runnable_probes=1 runnable_tick_skips=1 "
            "runnable_reschedule_skips=1 ",
            "",
        )
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)

    def test_rejects_guest_panic(self) -> None:
        with self.assertRaises(RaceLogError):
            validate_h4_log(_valid_log() + "ZEROOS PANIC: injected\n", 2)

    def test_rejects_duplicate_completion(self) -> None:
        text = _valid_log() + next(
            line for line in _valid_log().splitlines()
            if line.startswith("ZEROOS: H4 remote wait prepare/commit race complete ")
        ) + "\n"
        with self.assertRaises(RaceLogError):
            validate_h4_log(text, 2)


class SchedulerRaceSourceContractTests(unittest.TestCase):
    def test_split_block_irq_paths_defer_without_weakening_ownership(self) -> None:
        task = task_text()
        prepare = task.split("int task_prepare_block(", 1)[1].split(
            "static int task_block_locked(", 1
        )[0]
        tick = task.split("void task_scheduler_tick(", 1)[1].split(
            "int task_preempt_disable(", 1
        )[0]
        reschedule = task.split("uint64_t task_reschedule_from_interrupt(", 1)[1].split(
            "void task_scheduler_tick(", 1
        )[0]
        offline = task.split("uint64_t task_cpu_offline_from_interrupt(", 1)[1].split(
            "int task_cpu_offline(", 1
        )[0]
        race = (ROOT / "kernel/scheduler_race_stress.c").read_text(encoding="utf-8")

        self.assertIn("task_irq_save()", prepare)
        self.assertIn("Keep local interrupts disabled until the caller commits", prepare)
        for path in (tick, reschedule, offline):
            self.assertIn("task_current_transition_owner_locked", path)
        self.assertIn("if (transitioning || task==&tasks[0])", tick)
        self.assertIn("if (transition_owner)\n            return (uint64_t)frame;", reschedule)
        self.assertIn("task_scheduler_tick();", race)
        self.assertIn("task_reschedule_from_interrupt(&frame)", race)
        self.assertIn("scheduler_race_probe_transition_irq(current,TASK_BLOCKED)", race)
        self.assertIn("scheduler_race_probe_transition_irq(current,TASK_RUNNABLE)", race)
        self.assertIn("H4 scheduler transition IRQ deferral verified", race)

    def test_certification_only_guard_and_production_isolation(self) -> None:
        source = (ROOT / "kernel/scheduler_race_stress.c").read_text(encoding="utf-8")
        header = (ROOT / "kernel/scheduler_race_stress.h").read_text(encoding="utf-8")
        kernel = (ROOT / "kernel/kernel.c").read_text(encoding="utf-8")
        self.assertIn("#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS", source)
        self.assertIn("#ifndef ZEROOS_BOOT_CERTIFICATION", source)
        self.assertIn("#error \"ZEROOS_TEST_SCHEDULER_RACE_STRESS requires ZEROOS_BOOT_CERTIFICATION\"", source)
        self.assertIn("#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS", header)
        self.assertIn("#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS", kernel)
        task = (ROOT / "kernel/task.c").read_text(encoding="utf-8")
        task_header = (ROOT / "kernel/task.h").read_text(encoding="utf-8")
        timer = (ROOT / "kernel/timer.c").read_text(encoding="utf-8")
        timer_header = (ROOT / "kernel/timer.h").read_text(encoding="utf-8")
        for source in (task, task_header, timer, timer_header):
            self.assertIn("#ifdef ZEROOS_TEST_SCHEDULER_RACE_STRESS", source)
        self.assertIn("scheduler_race_stress_run()!=0", kernel)

    def test_child_exit_probe_waits_for_the_deferred_wakeup(self) -> None:
        source = (ROOT / "kernel/scheduler_race_stress.c").read_text(encoding="utf-8")
        iteration = source.split("static int scheduler_race_process_child_iteration(", 1)[1].split(
            "static int scheduler_race_process_lifecycle_test(", 1
        )[0]
        wake_poll = iteration.split(
            "atomic_u64_store(&context.release_sequence,context.expected_release);", 1
        )[1].split("if (wait_queue_commit(wait_flags)", 1)[0]

        # process_thread_exited publishes both zombie states under process_lock,
        # then drops that lock before it drains the parent's wait queue. The
        # probe must allow that interval and assert only after task_wake has
        # removed the waiter and published RUNNABLE on the queueing CPU.
        for condition in (
            "parent_task->state,__ATOMIC_ACQUIRE)==TASK_RUNNABLE",
            "parent_task->scheduler_transition,__ATOMIC_ACQUIRE)",
            "child_wake_completed=1",
            "wait_queue_count(&parent->child_waiters)!=0",
            "parent_task->wait_queue || parent_task->wait_next",
            "if (!child_wake_completed ||",
        ):
            with self.subTest(condition=condition):
                self.assertIn(condition, wake_poll)

    def test_guest_drives_production_race_and_lifecycle_apis(self) -> None:
        source = (ROOT / "kernel/scheduler_race_stress.c").read_text(encoding="utf-8")
        for api in (
            "wait_queue_prepare(", "wait_queue_commit(", "wait_queue_wake_one(",
            "task_sleep_until(", "task_wake(", "process_child_wait_prepare(",
            "process_child_reap_claim(", "thread_reap(", "process_reap(",
            "process_create(", "thread_create_kernel(", "task_lookup(",
            "process_lookup(", "thread_lookup(", "timer_test_set_ticks(",
            "task_test_concurrent_wake_arm(",
        ):
            with self.subTest(api=api):
                self.assertIn(api, source)
        self.assertIn("#define ZEROOS_STAGE1_RACE_ITERATIONS 10000ULL", header_text())
        self.assertIn("scheduler_race_qemu_exit_failure", source)
        self.assertIn("worker's post-commit self-check is authoritative", source)
        self.assertIn("ZEROOS: H4 precondition diagnostics cpu=", source)
        self.assertIn("timer_test_set_ticks(~0ULL-ZEROOS_RACE_TIMER_WRAP_START_MARGIN)", source)
        self.assertIn("task_test_concurrent_wake_arm(", source)
        self.assertIn("owner_locked_sequence", source)
        self.assertIn("caller_ready_sequence", source)
        self.assertIn("scheduler_race_irq_save()", source)
        self.assertIn("ZEROOS_RACE_CONCURRENT_WAKE_SPIN_LIMIT", source)
        caller = source.split("static void scheduler_race_concurrent_wake_caller(", 1)[1].split(
            "static int scheduler_race_concurrent_wake_test(", 1)[0]
        self.assertLess(caller.index("scheduler_race_irq_save()"),
                        caller.index("caller_ready_sequence"))
        self.assertLess(caller.index("caller_ready_sequence"),
                        caller.index("task_wake(state->target_task)"))
        self.assertIn("bsp_wins!=ZEROOS_RACE_CONCURRENT_WAKE_ITERATIONS || ap_wins!=0", source)
        task = task_text()
        self.assertIn("spin_try_lock(&task_lock)", task)
        wake_hook = task.split("static void task_wake_test_after_lock(", 1)[1].split(
            "#endif", 1
        )[0]
        wake_path = task.split("int task_wake(", 1)[1].split(
            "int task_sleep_until(", 1
        )[0]
        self.assertIn("atomic_u64_store(competitor,expected)", wake_path)
        self.assertIn("TASK_CONCURRENT_WAKE_SPIN_LIMIT", wake_hook)

    def test_make_target_is_isolated_and_retains_a_separate_build(self) -> None:
        makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
        self.assertIn("stage1-scheduler-race-stress", makefile)
        self.assertIn("STAGE1_RACE_BUILD := build-stage1-race", makefile)
        self.assertIn("EXTRA_CFLAGS=-DZEROOS_TEST_SCHEDULER_RACE_STRESS", makefile)
        self.assertIn("$(BUILD)/scheduler_race_stress.o", makefile)
        runner = (ROOT / "tools/scheduler_race_stress_test.sh").read_text(encoding="utf-8")
        self.assertIn("isa-debug-exit,iobase=0xf4,iosize=0x04", runner)
        self.assertIn("-smp \"$smp\"", runner)
        self.assertIn("-m 2048", runner)
        manifest = (ROOT / "tools/create_scheduler_race_manifest.py").read_text(encoding="utf-8")
        self.assertIn('"-m", "2048"', manifest)
        self.assertIn("for smp in 2 4; do", runner)

    def test_ci_attests_and_retains_the_dedicated_guest_manifest(self) -> None:
        workflow = (ROOT / ".github/workflows/stage1-scheduler.yml").read_text(encoding="utf-8")
        self.assertIn("scheduler-race-stress:", workflow)
        self.assertIn("attest-build-provenance@v2", workflow)
        self.assertIn("scheduler_race_certification_manifest.json", workflow)
        self.assertIn("report_scheduler_race_failure.py", workflow)
        self.assertIn("zeroos-stage1-scheduler-race", workflow)
        self.assertIn("race-evidence-*/smp-*/*.log", workflow)


def header_text() -> str:
    return (ROOT / "kernel/scheduler_race_stress.h").read_text(encoding="utf-8")


def task_text() -> str:
    return (ROOT / "kernel/task.c").read_text(encoding="utf-8")


if __name__ == "__main__":
    unittest.main(verbosity=2)
