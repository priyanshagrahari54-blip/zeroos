#!/usr/bin/env python3
"""Regression checks for x86-64 Ring-3 interrupt GS-base ownership."""

from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
CPU_C = ROOT / "kernel" / "cpu.c"
CPU_H = ROOT / "kernel" / "cpu.h"
ISR = ROOT / "boot" / "isr.S"
USER_ENTRY = ROOT / "kernel" / "user_entry.S"
INTERRUPTS_C = ROOT / "kernel" / "interrupts.c"
INTERRUPTS_H = ROOT / "kernel" / "interrupts.h"
KERNEL_C = ROOT / "kernel" / "kernel.c"
USER_C = ROOT / "kernel" / "user.c"
MILESTONES = ROOT / "tools" / "boot_milestones.txt"
STAGE1_CERT = ROOT / "tools" / "stage1_scheduler_cert.sh"
DISASSEMBLY_CHECK = ROOT / "tools" / "verify_isr_abi_disassembly.py"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
STAGE1_WORKFLOW = ROOT / ".github" / "workflows" / "stage1-scheduler.yml"
BOOT_TEST = ROOT / "tools" / "boot_test.sh"
CONTEXT = ROOT / "kernel" / "context.S"


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"missing function signature: {signature}")
    opening = source.find("{", start)
    if opening < 0:
        raise AssertionError(f"missing function body: {signature}")
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:index]
    raise AssertionError(f"unterminated function body: {signature}")


class InterruptGsOwnershipTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cpu = CPU_C.read_text(encoding="utf-8")
        cls.cpu_header = CPU_H.read_text(encoding="utf-8")
        cls.isr = ISR.read_text(encoding="utf-8")
        cls.user_entry = USER_ENTRY.read_text(encoding="utf-8")
        cls.interrupts = INTERRUPTS_C.read_text(encoding="utf-8")
        cls.interrupts_header = INTERRUPTS_H.read_text(encoding="utf-8")
        cls.kernel = KERNEL_C.read_text(encoding="utf-8")
        cls.user = USER_C.read_text(encoding="utf-8")
        cls.milestones = MILESTONES.read_text(encoding="utf-8")
        cls.stage1_cert = STAGE1_CERT.read_text(encoding="utf-8")
        cls.disassembly_check = DISASSEMBLY_CHECK.read_text(encoding="utf-8")
        cls.workflow = WORKFLOW.read_text(encoding="utf-8")
        cls.stage1_workflow = STAGE1_WORKFLOW.read_text(encoding="utf-8")
        cls.boot_test = BOOT_TEST.read_text(encoding="utf-8")
        cls.context = CONTEXT.read_text(encoding="utf-8")

    def test_cpu_local_validation_is_shared_by_lookup_and_entry(self):
        validator = function_body(self.cpu, "static int cpu_local_base_valid(")
        self.assertIn("&cpu_locals[0]", validator)
        self.assertIn("&cpu_locals[ZEROOS_MAX_CPUS]", validator)
        self.assertIn("sizeof(cpu_locals[0])", validator)

        lookup = function_body(self.cpu, "const struct cpu_local *cpu_local(")
        self.assertIn("cpu_local_base_valid(base)", lookup)

        entry = function_body(self.cpu, "int cpu_interrupt_gs_enter(")
        self.assertIn("cpu_local_base_valid(gs_base)", entry)
        self.assertIn("IA32_KERNEL_GS_BASE_MSR", entry)
        self.assertIn('volatile ("swapgs"', entry)
        self.assertIn("return 1", entry)

    def test_interrupt_entry_fails_closed_if_kernel_gs_is_not_published(self):
        entry = function_body(self.cpu, "int cpu_interrupt_gs_enter(")
        self.assertLess(
            entry.find("cpu_local_base_valid(cpu_read_msr(IA32_KERNEL_GS_BASE_MSR))"),
            entry.find('volatile ("swapgs"'),
        )
        self.assertIn("cpu_gs_transition_halt()", entry)

    def test_interrupt_return_restores_same_frame_or_target_privilege(self):
        restore = function_body(
            self.cpu, "void cpu_interrupt_gs_restore("
        )
        self.assertIn("target_frame==original_frame", restore)
        self.assertIn("if (entry_swapped)", restore)
        self.assertIn("cpu_interrupt_gs_select_target(target_frame)", restore)
        self.assertIn("cpu_local_base_valid(cpu_read_msr(IA32_GS_BASE_MSR))", restore)

    def test_isr_c_entry_clears_df_and_aligns_every_call_without_moving_frame(self):
        body = self.isr.split("isr_common:", 1)[1].split(".global isr_abi_test_noerror", 1)[0]
        expected_calls = (
            "cpu_interrupt_gs_enter",
            "interrupt_dispatch",
            "task_handoff_complete",
            "cpu_interrupt_gs_restore",
        )
        call_positions = []
        for target in expected_calls:
            position = body.index(f"call {target}")
            call_positions.append(position)
            self.assertEqual(body[:position].rstrip().splitlines()[-1].strip(), "cld")
        self.assertEqual(call_positions, sorted(call_positions))
        self.assertIn("movq %rsp, %r12", body)
        self.assertIn("andq $-16, %rsp", body)
        self.assertIn("movq %r12, %rdi", body)
        self.assertIn("movq %r12, %rsp", body)
        self.assertIn("addq $16, %rsp\n    iretq", body)
        self.assertNotIn("movq %r13, (%rsp)", body)

    def test_frame_return_restores_gs_after_handoff_and_before_iret(self):
        body = self.isr.split("isr_common:", 1)[1].split(".global isr_abi_test_noerror", 1)[0]
        cooperative_return = body.index("retq")
        handoff = body.index("call task_handoff_complete")
        restore = body.index("call cpu_interrupt_gs_restore")
        iret = body.index("iretq")
        self.assertLess(cooperative_return, restore)
        self.assertLess(handoff, restore)
        self.assertLess(restore, iret)
        self.assertIn("movq %r12, %r14", body)
        self.assertIn("movq %r12, %rsi", body)
        self.assertIn("movq %r13, %rdx", body)


    def test_df_probe_covers_both_stack_alignments_and_both_frame_shapes(self):
        noerror = self.isr.split(
            "isr_abi_test_noerror:", 1
        )[1].split(".size isr_abi_test_noerror", 1)[0]
        gp = self.isr.split("isr_abi_test_gp:", 1)[1].split(
            ".size isr_abi_test_gp", 1
        )[0]
        for helper in (noerror, gp):
            self.assertIn("testb $1, %dil", helper)
            self.assertIn("subq $8, %rsp", helper)
            self.assertIn("stc", helper)
            self.assertIn("std", helper)
            self.assertIn("pushfq", helper)
            self.assertIn("andq $0x601, %rax", helper)
            self.assertIn("cld", helper)
        self.assertIn("int $0x5f", noerror)
        self.assertIn("movw %ax, %ds", gp)
        self.assertIn("isr_abi_test_gp_resume:", gp)

        run_case = function_body(
            self.interrupts, "static int isr_abi_probe_run_case("
        )
        self.assertIn("stack_alignment<2", self.interrupts)
        self.assertIn("error_code_vector<2", self.interrupts)
        self.assertIn("interrupted_alignment", run_case)
        self.assertIn("isr_abi_probe_callsite_rsp_mod16[i]!=0", run_case)
        self.assertIn("isr_abi_probe_callsite_df[i]!=0", run_case)
        self.assertIn("error_code==0", run_case)
        self.assertIn("ISR_ABI_TEST_CF_IF_DF", self.interrupts)

    def test_gp_and_noerror_dispatch_preserve_ring0_and_ring3_iret_contracts(self):
        dispatch = function_body(self.interrupts, "uint64_t interrupt_dispatch(")
        gp_probe = dispatch.index("frame->vector==13")
        gp_return = dispatch.index("return result;", gp_probe)
        exception = dispatch.index("if (frame->vector < 32)")
        self.assertLess(gp_probe, gp_return)
        self.assertLess(gp_return, exception)
        self.assertIn("frame->rip=(uint64_t)(uintptr_t)isr_abi_test_gp_resume", dispatch)
        self.assertIn("frame->vector==ZEROOS_ISR_ABI_TEST_VECTOR", dispatch)
        self.assertIn("ZEROOS_SYSCALL_VECTOR", dispatch)
        self.assertIn("frame->cs&3ULL", dispatch)
        self.assertIn("frame->rax", dispatch)
        self.assertIn("current_task->thread==probe_thread", dispatch)

        begin = function_body(self.user, "int user_thread_enter(")
        self.assertLess(begin.index("interrupt_isr_abi_user_probe_begin(thread)"),
                        begin.index("zeroos_user_enter("))
        result = function_body(
            self.interrupts, "int interrupt_isr_abi_user_probe_result("
        )
        self.assertIn("isr_abi_probe_user_cpl", result)
        self.assertIn("ZEROOS_SYS_WRITE", result)
        self.assertIn("ISR_ABI_TEST_CF_IF_DF", result)
        self.assertIn("i<ISR_ABI_TEST_CALL_COUNT", result)

    def test_ring3_probe_checks_syscall_iret_flags_before_publishing_success(self):
        build_init = function_body(self.user, "static uint64_t build_init_code(")
        carry_set = build_init.index("code[offset++]=0xf9")
        direction_set = build_init.index("code[offset++]=0xfd")
        first_syscall = build_init.index(
            "code[offset++]=0xcd; code[offset++]=0x80"
        )
        self.assertLess(carry_set, direction_set)
        self.assertLess(direction_set, first_syscall)
        self.assertIn("0x601U", build_init)
        self.assertIn("put_u32(&code[offset],0x100U)", build_init)
        self.assertIn("code[offset++]=0xf4", build_init)
        self.assertIn("INIT_ELF_ISR_ABI_OFFSET", build_init)
        self.assertIn("init_elf_image[INIT_ELF_ISR_ABI_OFFSET+i]", self.user)
        self.assertLess(
            build_init.index("code[offset++]=0xfc"),
            build_init.index("sizeof(init_isr_abi_message)-1U"),
        )
        validation = self.kernel.index("interrupt_isr_abi_user_probe_result()")
        marker = self.kernel.index(
            "ZEROOS: Ring-3 privilege-transition DF/ABI/IRET probe passed."
        )
        self.assertLess(validation, marker)
        self.assertIn("ZEROOS: Ring-3 IRET restored DF/CF/IF after syscall.", self.milestones)
        self.assertIn("ZEROOS: Ring-3 privilege-transition DF/ABI/IRET probe passed.", self.milestones)

    def test_linked_image_disassembly_gate_is_run_by_stage1_certification(self):
        self.assertIn("objdump", self.disassembly_check)
        self.assertIn("EXPECTED_CALLS", self.disassembly_check)
        self.assertIn('verify_isr_abi_disassembly.py" "$kernel_elf"', self.stage1_cert)
        self.assertIn("interrupt_isr_abi_self_test", self.stage1_cert)
        self.assertIn("python3 tools/test_interrupt_gs_entry.py", self.stage1_workflow)
        for marker in (
            "ZEROOS: ISR DF/ABI no-error probe passed (interrupted RSP mod 16 = 8).",
            "ZEROOS: ISR DF/ABI no-error probe passed (interrupted RSP mod 16 = 0).",
            "ZEROOS: ISR DF/ABI error-code probe passed (interrupted RSP mod 16 = 8).",
            "ZEROOS: ISR DF/ABI error-code probe passed (interrupted RSP mod 16 = 0).",
            "ZEROOS: Ring-3 IRET restored DF/CF/IF after syscall.",
            "ZEROOS: Ring-3 privilege-transition DF/ABI/IRET probe passed.",
        ):
            self.assertIn(marker, self.stage1_cert)
            self.assertIn(marker, self.workflow)
            self.assertIn(marker, self.milestones)

    def test_cooperative_frame_resume_selects_gs_before_iret(self):
        body = self.context.split(".Lresume_frame:", 1)[1].split(".section", 1)[0]
        handoff = body.index("call task_handoff_complete")
        prepare = body.index("call cpu_interrupt_gs_prepare_frame")
        iret = body.index("iretq")
        self.assertLess(handoff, prepare)
        self.assertLess(prepare, iret)
        self.assertIn("movq %rsp, %rdi", body[handoff:prepare])

    def test_cooperative_frame_gs_helper_fails_closed_and_uses_target_ring(self):
        select = function_body(
            self.cpu, "static void cpu_interrupt_gs_select_target("
        )
        self.assertIn(
            "cpu_local_base_valid(cpu_read_msr(IA32_GS_BASE_MSR))", select
        )
        self.assertIn("(target_frame->cs & 3ULL)==3ULL", select)
        self.assertIn("(target_frame->cs & 3ULL)!=0", select)
        self.assertIn("cpu_gs_transition_halt()", select)
        self.assertIn('volatile ("swapgs"', select)

        prepare = function_body(
            self.cpu, "void cpu_interrupt_gs_prepare_frame("
        )
        self.assertIn("cpu_interrupt_gs_select_target(target_frame)", prepare)

    def test_first_ring3_entry_switches_from_kernel_gs_before_iret(self):
        body = self.user_entry.split("zeroos_user_enter:", 1)[1]
        self.assertLess(body.index("swapgs"), body.index("iretq"))

    def test_bsp_and_ap_initialize_the_user_gs_slot(self):
        self.assertEqual(
            self.cpu.count("cpu_write_msr(IA32_KERNEL_GS_BASE_MSR,0);"),
            2,
            "BSP and AP bring-up must both start with a known user GS base",
        )
        self.assertIn(
            "void cpu_interrupt_gs_restore(const struct interrupt_frame *original_frame,",
            self.cpu_header,
        )

    def test_qemu_boot_timeout_force_kills_paused_emulator(self):
        # The timeout supervisor must reach its deadline before a QEMU result is accepted.
        self.assertIn(
            'LC_ALL=C timeout --verbose --kill-after=5s "${timeout_s}s" qemu-system-x86_64',
            self.boot_test,
        )
        self.assertIn('[ "$qemu_status" -ne 124 ] && [ "$qemu_status" -ne 137 ]', self.boot_test)
        self.assertIn('timeout_log="$build_root/timeout-iteration-$iteration.log"', self.boot_test)
        self.assertIn('2>"$timeout_log"', self.boot_test)
        deadline_guard = self.boot_test.index(
            'grep -Fq "timeout: sending signal TERM to command"'
        )
        milestone_check = self.boot_test.index(
            'assert_log "$serial_log" "boot_test iteration ${iteration}"'
        )
        self.assertLess(deadline_guard, milestone_check)

    def test_ci_runs_regression_before_installing_build_tools(self):
        invocation = "python3 tools/test_interrupt_gs_entry.py"
        self.assertIn(invocation, self.workflow)
        self.assertLess(
            self.workflow.index(invocation),
            self.workflow.index("- name: Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
