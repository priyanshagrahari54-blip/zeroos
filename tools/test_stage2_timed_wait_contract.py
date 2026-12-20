#!/usr/bin/env python3
"""Guard Stage 2 deadline waits, timeout cleanup, and child-wait evidence."""
from __future__ import annotations

from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]


def function_body(source: str, signature: str, next_signature: str) -> str:
    start = source.index(signature)
    end = source.index(next_signature, start)
    return source[start:end]


class Stage2TimedWaitContractTests(unittest.TestCase):
    def test_ipc_and_input_finite_waits_are_event_driven(self) -> None:
        ipc = (ROOT / "kernel/ipc.c").read_text(encoding="utf-8")
        input_source = (ROOT / "kernel/input.c").read_text(encoding="utf-8")
        helper = function_body(
            ipc,
            "static int ipc_wait_locked(",
            "static struct ipc_endpoint endpoints[",
        )
        input_wait = function_body(
            input_source,
            "int input_wait(",
            "int input_inject(",
        )

        for name, body in (("IPC", helper), ("input", input_wait)):
            with self.subTest(path=name):
                self.assertIn("wait_queue_prepare_until", body)
                self.assertIn("wait_queue_finish_timeout", body)
                self.assertIn("ZEROOS_ETIMEDOUT", body)
                self.assertNotIn("task_sleep_ticks", body)

    def test_child_wait_uses_one_deadline_queue_for_finite_and_infinite_waits(self) -> None:
        process = (ROOT / "kernel/process.c").read_text(encoding="utf-8")
        process_header = (ROOT / "kernel/process.h").read_text(encoding="utf-8")
        syscall = (ROOT / "kernel/syscall.c").read_text(encoding="utf-8")
        prepare = function_body(
            process,
            "static int process_child_wait_prepare_common(",
            "int process_child_wait_prepare(",
        )
        timed_api = function_body(
            process,
            "int process_child_wait_prepare_until(",
            "int process_thread_reserve(",
        )
        wait_syscall = function_body(
            syscall,
            "case ZEROOS_SYS_WAIT:",
            "case ZEROOS_SYS_DISPLAY_INFO:",
        )

        self.assertIn("wait_queue_prepare_until", prepare)
        self.assertIn("wait_queue_prepare(&parent->child_waiters", prepare)
        self.assertIn("process_child_wait_prepare_until", process_header)
        self.assertIn("process_child_wait_prepare_until", timed_api)
        self.assertIn("process_child_wait_prepare_until", wait_syscall)
        self.assertIn("wait_queue_finish_timeout", wait_syscall)
        self.assertIn("ZEROOS_ETIMEDOUT", wait_syscall)
        self.assertNotIn("task_sleep_ticks", wait_syscall)
        self.assertIn("timeout>0x7fffffffffffffffULL", wait_syscall)

    def test_thread_exit_notification_follows_the_reapability_boundary(self) -> None:
        process = (ROOT / "kernel/process.c").read_text(encoding="utf-8")
        thread = (ROOT / "kernel/thread.c").read_text(encoding="utf-8")
        reapable = function_body(
            process,
            "static int process_child_reapable_locked(",
            "/* Validate the complete child/sibling chain",
        )
        publish = function_body(
            thread,
            "int thread_publish_exit_state(",
            "int thread_exit(",
        )
        exited = function_body(
            process,
            "int process_thread_exited(",
            "int process_thread_detach(",
        )
        exit_path = function_body(
            thread,
            "int thread_exit(",
            "int thread_debug_validate(",
        )

        self.assertIn("child->reaping_threads!=0", reapable)
        self.assertIn("child->first_child", reapable)
        self.assertIn("thread->state!=THREAD_ZOMBIE", reapable)
        self.assertIn("thread->scheduler_task_id!=0", reapable)
        self.assertIn("thread->state=THREAD_ZOMBIE", publish)
        self.assertIn("thread->scheduler_task_id=0", publish)
        self.assertIn("thread_publish_exit_state(thread,exit_status)", exited)
        self.assertIn("wait_queue_wake_all(&parent_to_wake->child_waiters)", exited)
        self.assertLess(exit_path.index("task_detach_thread()"),
                        exit_path.index("process_thread_exited(thread,exit_status)"))

    def test_guest_timeout_probe_is_required_by_certification_and_ci(self) -> None:
        marker = "ZEROOS: timed child wait timeout semantics passed."
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")

        for name, text in (("runtime", user), ("cert", cert),
                           ("milestones", milestones)):
            with self.subTest(gate=name):
                self.assertIn(marker, text)
        self.assertGreaterEqual(workflow.count(marker), 3)
        self.assertIn("process_child_wait_prepare_until", user)


if __name__ == "__main__":
    unittest.main(verbosity=2)
