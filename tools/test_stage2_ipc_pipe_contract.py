#!/usr/bin/env python3
"""Guard Stage 2 pipe ring-wrap and repeated-PEEK guest coverage."""
from __future__ import annotations

import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MARKER = "ZEROOS: IPC pipe wrap-around and repeat-PEEK contract passed."


class IpcPipeContractTests(unittest.TestCase):
    def test_production_ipc_host_integration_test_is_in_stage2_gate(self) -> None:
        makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
        test_source = ROOT / "tests/ipc_pipe_host_test.c"

        self.assertTrue(test_source.is_file())
        self.assertIn("ipc-pipe-test: | $(BUILD)", makefile)
        self.assertIn("stage2-userspace-cert: elf ipc-pipe-test", makefile)
        self.assertIn("tests/ipc_pipe_host_test.c kernel/ipc.c", makefile)
        self.assertIn("-pthread", makefile)
        self.assertIn("Scheduler blocking/wakeup paths remain separately gated", makefile)

    def test_stage2_certification_requires_the_guest_probe(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")

        for name, text in (("runtime", user), ("Stage 2 cert", cert),
                           ("boot milestones", milestones)):
            with self.subTest(gate=name):
                self.assertIn(MARKER, text)
        self.assertGreaterEqual(workflow.count(MARKER), 3)
        self.assertIn("python3 \"$repo_root/tools/test_stage2_ipc_pipe_contract.py\"", cert)

    def test_guest_probe_advances_both_ring_indices_and_checks_wrapped_bytes(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        start = user.index("static int userspace_ipc_pipe_wraparound_self_test(")
        end = user.index("static int userspace_ipc_self_test(", start)
        probe = user[start:end]

        self.assertIn("ZEROOS_IPC_PIPE_CAPACITY-5ULL", probe)
        self.assertIn("ZEROOS_SYSCALL_MAX_TRANSFER", probe)
        self.assertIn("ipc_pipe_write_timeout(process,writer", probe)
        self.assertIn("ipc_pipe_read_timeout(process,reader", probe)
        self.assertIn("pattern[(offset+i)%", probe)
        self.assertIn("for (uint32_t peek=0; peek<2; ++peek)", probe)
        self.assertEqual(probe.count("ZEROOS_IPC_FLAG_PEEK"), 1)
        self.assertIn("A consuming read after two PEEKs", probe)

    def test_probe_runs_inside_guest_pipe_self_test(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        pipe_test = user.split("zeroos_ipc_handle_t pipe_local", 1)[1].split(
            "zeroos_ipc_handle_t signal_handle", 1
        )[0]
        self.assertIn("userspace_ipc_pipe_wraparound_self_test(\n                process,pipe_local,pipe_peer,pipe_data,pipe_read,",
                      user)
        self.assertGreaterEqual(pipe_test.count("ZEROOS_IPC_FLAG_PEEK"), 2)

    def test_ring3_pipe_syscalls_cover_partial_repeated_peek_and_timeout(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        start = user.index("static uint64_t build_init_code(")
        end = user.index("static uint64_t build_init_elf(", start)
        init = user[start:end]

        self.assertIn("for (uint32_t peek=0; peek<2; ++peek)", init)
        self.assertGreaterEqual(init.count("ZEROOS_SYS_PIPE_READ"), 4)
        self.assertGreaterEqual(init.count("(uint8_t)init_message[i]"), 2)
        self.assertIn("ZEROOS_IPC_FLAG_PEEK", init)
        self.assertIn("sizeof(init_message)-1U-4U", init)
        self.assertIn("repe cmpsb", init)
        self.assertIn("ZEROOS_ETIMEDOUT", init)
        self.assertIn("ZEROOS: userspace init syscall path passed.", user)

    def test_remaining_pipe_bytes_wake_another_reader(self) -> None:
        ipc = (ROOT / "kernel/ipc.c").read_text(encoding="utf-8")
        start = ipc.index("int ipc_pipe_read_timeout(")
        end = ipc.index("int ipc_event_signal(", start)
        read_body = ipc[start:end]

        self.assertIn("if (endpoint->byte_count)", read_body)
        self.assertIn(
            "wait_queue_wake_one(&endpoint->receive_waiters)", read_body
        )
        self.assertIn("this also passes", read_body)

    def test_remaining_pipe_capacity_wakes_another_writer(self) -> None:
        ipc = (ROOT / "kernel/ipc.c").read_text(encoding="utf-8")
        start = ipc.index("int ipc_pipe_write_timeout(")
        end = ipc.index("int ipc_pipe_read_timeout(", start)
        write_body = ipc[start:end]

        self.assertIn(
            "if (peer->byte_count<ZEROOS_IPC_PIPE_CAPACITY)", write_body
        )
        self.assertIn("wait_queue_wake_one(&peer->send_waiters)", write_body)
        self.assertIn("pass that readiness to another blocked", write_body)

    def test_concurrent_reader_wakeup_is_a_required_boot_probe(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        marker = "ZEROOS: IPC pipe concurrent-reader wakeup passed."

        start = user.index("static int userspace_ipc_pipe_multi_reader_self_test(")
        end = user.index("static int userspace_ipc_send_wakeup_self_test(", start)
        probe = user[start:end]
        self.assertIn("process_set_limits(process,2,1,4)", probe)
        self.assertIn("TASK_BLOCKED", probe)
        self.assertIn("ipc_pipe_write_timeout(process,writer,bytes,sizeof(bytes)", probe)
        self.assertIn("probes[0].byte=='A'", probe)
        self.assertIn("userspace_ipc_pipe_multi_reader_self_test()!=0", user)
        self.assertIn(marker, cert)
        self.assertIn(marker, milestones)
        self.assertEqual(workflow.count(marker), 3)

    def test_ring3_pipe_user_copy_faults_are_exercised_before_data_reads(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        marker = "ZEROOS: Ring-3 pipe PEEK/timeout/user-copy contract passed."
        start = user.index("static uint64_t build_init_code(")
        end = user.index("static uint64_t build_init_elf(", start)
        init = user[start:end]

        self.assertGreaterEqual(init.count("ZEROOS_EFAULT"), 3)
        self.assertIn("Invalid source memory must fail", init)
        self.assertIn("Invalid destination and length pointers", init)
        self.assertIn("INIT_ELF_PIPE_SYSCALL_MESSAGE_OFFSET", init)
        self.assertIn(marker, user)
        self.assertIn(marker, cert)
        self.assertIn(marker, milestones)
        self.assertEqual(workflow.count(marker), 3)

    def test_concurrent_writer_wakeup_is_a_required_boot_probe(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        marker = "ZEROOS: IPC pipe concurrent-writer wakeup passed."

        start = user.index("static int userspace_ipc_pipe_multi_writer_self_test(")
        end = user.index("static int userspace_ipc_send_wakeup_self_test(", start)
        probe = user[start:end]
        self.assertIn("process_set_limits(process,2,1,4)", probe)
        self.assertIn("TASK_BLOCKED", probe)
        self.assertIn("ZEROOS_IPC_PIPE_CAPACITY", probe)
        self.assertIn("sizeof(freed)", probe)
        self.assertIn("ipc_pipe_write_timeout(process,writer,fill,amount", probe)
        self.assertIn("ipc_pipe_read_timeout(process,reader,freed", probe)
        self.assertIn("tail[0]=='A'", probe)
        self.assertIn("userspace_reap_zombie_process_threads", probe)
        self.assertIn("userspace_ipc_pipe_multi_writer_self_test()!=0", user)
        self.assertIn(marker, cert)
        self.assertIn(marker, milestones)
        self.assertEqual(workflow.count(marker), 3)

    def test_pipe_peer_close_propagates_epipe_to_blocked_reader_and_writer(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        marker = "ZEROOS: IPC pipe peer-close wakes blocked readers and writers with EPIPE."
        start = user.index("static void ipc_pipe_close_probe_entry(")
        end = user.index("static uint8_t userspace_ipc_pipe_stream_byte(", start)
        probe = user[start:end]

        self.assertIn("TASK_BLOCKED", probe)
        self.assertIn("ipc_pipe_read_timeout", probe)
        self.assertIn("ipc_pipe_write_timeout", probe)
        self.assertIn("probe.result!=-ZEROOS_EPIPE", probe)
        self.assertIn("USERSPACE_IPC_PIPE_CLOSE_TIMEOUT_TICKS", probe)
        self.assertIn("userspace_ipc_pipe_close_one_self_test(1)", probe)
        self.assertIn("userspace_ipc_pipe_close_one_self_test(0)", probe)
        self.assertIn(marker, user)
        self.assertIn(marker, cert)
        self.assertIn(marker, milestones)
        self.assertEqual(workflow.count(marker), 3)

    def test_guest_concurrent_pipe_stream_checks_all_bytes_after_real_blocking(self) -> None:
        user = (ROOT / "kernel/user.c").read_text(encoding="utf-8")
        cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text(encoding="utf-8")
        milestones = (ROOT / "tools/boot_milestones.txt").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
        marker = "ZEROOS: IPC pipe concurrent producer/consumer integrity passed."
        start = user.index("static void ipc_pipe_stream_writer_entry(")
        end = user.index("static int userspace_ipc_send_wakeup_self_test(", start)
        probe = user[start:end]

        self.assertIn("USERSPACE_IPC_PIPE_STREAM_BYTES (ZEROOS_IPC_PIPE_CAPACITY*4U)", user)
        self.assertIn("task->state==TASK_BLOCKED", probe)
        self.assertIn("userspace_ipc_pipe_stream_byte(consumed+i)", probe)
        self.assertIn("probe.bytes_written!=USERSPACE_IPC_PIPE_STREAM_BYTES", probe)
        self.assertIn("USERSPACE_IPC_PIPE_STREAM_TIMEOUT_TICKS", probe)
        self.assertIn("userspace_ipc_pipe_stream_integrity_self_test()!=0", user)
        self.assertIn(marker, user)
        self.assertIn(marker, cert)
        self.assertIn(marker, milestones)
        self.assertEqual(workflow.count(marker), 3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
