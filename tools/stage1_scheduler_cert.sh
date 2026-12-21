#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; the Makefile passes $(BUILD) so BUILD= overrides work.
build_dir="${1:-build}"
kernel_elf="$(cert_resolve_build "$build_dir")/zeroos.elf"

# Marker strings are the serial contract the guest boot harness matches on.
require_marker "stage1-scheduler-cert" \
  "$repo_root/kernel/kernel.c" "$repo_root/kernel/task.c" \
  "$repo_root/kernel/interrupts.c" "$repo_root/kernel/user.c" -- \
  "ZEROOS: contiguous allocator release atomicity self-test passed." \
  "ZEROOS: ISR DF/ABI no-error probe passed (interrupted RSP mod 16 = 8)." \
  "ZEROOS: ISR DF/ABI no-error probe passed (interrupted RSP mod 16 = 0)." \
  "ZEROOS: ISR DF/ABI error-code probe passed (interrupted RSP mod 16 = 8)." \
  "ZEROOS: ISR DF/ABI error-code probe passed (interrupted RSP mod 16 = 0)." \
  "ZEROOS: ISR C-entry ABI, DF and IRET-state self-test passed." \
  "ZEROOS: Ring-3 IRET restored DF/CF/IF after syscall." \
  "ZEROOS: Ring-3 privilege-transition DF/ABI/IRET probe passed." \
  "ZEROOS: SMP startup recovery contract self-test passed." \
  "ZEROOS: remote TLB full-flush acknowledgement self-test passed." \
  "ZEROOS: remote per-page TLB invalidation and frame-reuse self-test passed." \
  "ZEROOS: scheduler context bounds self-test passed." \
  "ZEROOS: scheduler priority-aging policy self-test passed." \
  "ZEROOS: scheduler affinity/offline race self-test passed." \
  "ZEROOS: scheduler deterministic trace: 01-02-04-08-10-20-40." \
  "ZEROOS: scheduler policy and affinity self-test passed." \
  "ZEROOS: timer-only preemption stress passed." \
  "ZEROOS: scheduler fairness and latency stress passed." \
  "ZEROOS: per-task FPU/SSE state isolation passed." \
  "ZEROOS: FPU/SSE state survived forced cross-CPU migration." \
  "ZEROOS: zombie reaping and slot-reuse stress passed." \
  "ZEROOS: interrupt-frame ownership invariant verified." \
  "ZEROOS: scheduler certification passed." \
  "ZEROOS: per-CPU scheduler ownership verified." \
  "ZEROOS: CPU hot-offline queue evacuation and parking passed." \
  "ZEROOS: per-task kernel-stack/TSS handoff self-test passed." \
  "ZEROOS PANIC: scheduler panic diagnostics self-test" \
  "task-table invariant dump"

# Stronger than the markers: these must be in the linked image, proving the
# scheduler is compiled and linked rather than merely present in source.
require_symbols "stage1-scheduler-cert" "$kernel_elf" \
  scheduler_init scheduler_start scheduler_tick scheduler_yield \
  scheduler_tick_remote scheduler_sleep_ticks task_block \
  task_scheduler_tick task_debug_validate task_frame_resume_count \
  vmm_tlb_remote_self_test \
  task_cpu_offline task_scheduler_task_cpu_mask \
  fpu_system_init fpu_cpu_init fpu_state_reset fpu_task_switch \
  scheduler_fpu_probe_task interrupt_isr_abi_self_test \
  interrupt_isr_abi_user_probe_begin interrupt_isr_abi_user_probe_result \
  isr_abi_test_noerror isr_abi_test_gp isr_abi_test_gp_resume \
  isr_abi_probe_callsite_rsp_mod16 isr_abi_probe_callsite_df

python3 "$repo_root/tools/verify_isr_abi_disassembly.py" "$kernel_elf"

# Runtime evidence (audit D-04): the milestone literals above must be compiled
# into the linked image, and tools/boot_test.sh asserts them against the guest
# serial log of the real QEMU boot.
require_compiled "stage1-scheduler-cert" "$kernel_elf" -- \
  "ZEROOS: scheduler certification passed." \
  "ZEROOS: per-CPU scheduler ownership verified." \
  "ZEROOS: scheduler policy and affinity self-test passed." \
  "ZEROOS: scheduler context bounds self-test passed." \
  "ZEROOS: ISR C-entry ABI, DF and IRET-state self-test passed." \
  "ZEROOS: SMP startup recovery contract self-test passed."

echo "stage1-scheduler-cert: PASS"
