#!/usr/bin/env python3
"""Guard the audited kernel FP boundary and per-task state integration."""
from pathlib import Path
import sys

sys.path.insert(0,str(Path(__file__).resolve().parent))
from check_kernel_fp import inspect_disassembly

ROOT = Path(__file__).resolve().parents[1]
MAKE = (ROOT / "Makefile").read_text()
KERNEL = (ROOT / "kernel/kernel.c").read_text()
TASK = (ROOT / "kernel/task.c").read_text()
SMP = (ROOT / "kernel/smp.c").read_text()
CPU = (ROOT / "kernel/cpu.c").read_text()
AP_TRAMPOLINE = (ROOT / "boot/ap_trampoline.S").read_text()
FPU = (ROOT / "kernel/fpu.c").read_text()
TASK_H = (ROOT / "kernel/task.h").read_text()
BOOT_MILESTONES = (ROOT / "tools/boot_milestones.txt").read_text()
STAGE1_CERT = (ROOT / "tools/stage1_scheduler_cert.sh").read_text()
BUILD_WORKFLOW = (ROOT / ".github/workflows/build.yml").read_text()
STAGE1_WORKFLOW = (ROOT / ".github/workflows/stage1-scheduler.yml").read_text()


def check(name: str, condition: bool) -> None:
    if not condition:
        raise AssertionError(name)


def main() -> None:
    safe = """
0000000000100000 <fpu_cpu_init>:
  100000: fxrstor64 (%rax)
0000000000100010 <fpu_task_switch>:
  100010: fxsave64 (%rdi)
  100014: fxrstor64 (%rsi)
0000000000100020 <scheduler_fpu_probe_task>:
  100020: movq %rax,%xmm0
  100024: fldcw (%rsp)
  100028: ldmxcsr (%rsp)
  10002c: stmxcsr (%rsp)
  100030: fildll (%rsp)
  100034: fistpll (%rsp)
0000000000100040 <scheduler_yield>:
  100030: ret
0000000000100050 <fpu_task_switch.cold>:
  100050: fxsave64 (%rdi)
0000000000100060 <fpu_cpu_init.part.0>:
  100060: fxrstor64 (%rax)
0000000000100070 <scheduler_fpu_probe_task.constprop.0>:
  100070: movq %rax,%xmm1
  100074: fnstcw (%rsp)
"""
    check("audited FXSAVE/FXRSTOR and certification probe are permitted",
          inspect_disassembly(safe)==[])
    bad = """
0000000000100000 <scheduler_yield>:
  100000: movaps %xmm0,%xmm1
0000000000100010 <kernel_main>:
  100010: fldcw (%rsp)
0000000000100020 <kernel_vzeroupper>:
  100020: vzeroupper
  100024: ldmxcsr (%rax)
0000000000100028 <scheduler_fpu_probe_task>:
  100028: vaddps %ymm0,%ymm0,%ymm1
  10002c: filds (%rax)
0000000000100030 <fpu_task_switch>:
  100030: fxsave64 (%rdi)
  100034: fxrstor64 (%rsi)
  100038: fld1
0000000000100040 <scheduler_yield.cold>:
  100040: movaps %xmm0,%xmm1
0000000000100050 <kernel_main.constprop.1>:
  100050: fldcw (%rsp)
"""
    failures = inspect_disassembly(bad)
    check("reject ordinary SSE, x87, MXCSR, AVX and non-whitelisted probe ops",
          len(failures)==9)

    # Range mode (the mode main() uses): only instructions inside sized
    # FUNC ranges are inspected, attributed to the containing function.
    # Garbage decoded from padding/hand-asm extents between ranges (the
    # _start window) must not flag; the same op inside a real function
    # must. Audited asm inside a clone range stays permitted.
    ranged = """
0000000000100000 <fpu_task_switch.cold>:
  100000:  fxsave64 (%rdi)
  100010:  fadds (%rbx)
0000000000100020 <scheduler_yield>:
  100020:  movaps %xmm0,%xmm1
  100024:  fadds (%rbx)
"""
    from check_kernel_fp import func_ranges
    ranges = func_ranges("""
     10: 0000000000100000        16 FUNC    GLOBAL DEFAULT    2 fpu_task_switch.cold
     11: 0000000000100020        16 FUNC    GLOBAL DEFAULT    2 scheduler_yield
     12: 0000000000100347         0 FUNC    GLOBAL DEFAULT    2 _start
""")
    check("sized FUNC ranges only (zero-size _start excluded)",
          [name for _, _, name in ranges] == ["fpu_task_switch", "scheduler_yield"])
    ranged_failures = inspect_disassembly(ranged, ranges)
    check("range mode ignores padding garbage, flags real functions, "
          "permits audited clone asm", len(ranged_failures) == 2)

    check("kernel C flags preserve general-register-only invariant",
          "CFLAGS := -m64 -mno-red-zone -mgeneral-regs-only" in MAKE)
    check("only explicit FPU boundary is linked into kernel",
          "$(BUILD)/fpu.o" in MAKE and "check_kernel_fp.py" in MAKE)
    check("host FPU regression is required by Stage 1 certification",
          "stage1-scheduler-cert: elf fpu-core-test" in MAKE and
          "fpu-core-test" in MAKE)
    check("FP ownership source regression runs in Build and Stage 1 CI",
          "python3 tools/test_kernel_fp_policy.py" in BUILD_WORKFLOW and
          "python3 tools/test_kernel_fp_policy.py" in STAGE1_WORKFLOW)
    check("task descriptors own aligned legacy FP state",
          "struct fpu_state fpu;" in TASK_H and "aligned(ZEROOS_FPU_STATE_ALIGNMENT)" in FPU)
    check("FXSAVE layout and 512-byte size are compile-time asserted",
          "sizeof(struct fpu_fxsave_image)==ZEROOS_FPU_STATE_BYTES" in FPU and
          "__builtin_offsetof(struct fpu_fxsave_image,xmm_space)==160" in FPU)
    check("cooperative and interrupt handoffs switch FPU state",
          TASK.count("fpu_task_switch(&previous->fpu,&target->fpu)") == 2)
    check("new tasks initialize state and reaping clears it",
          "fpu_state_reset(&task->fpu)" in TASK and "fpu_state_clear(&task->fpu)" in TASK)
    check("AP initializes FPU before being marked online",
          SMP.index("fpu_cpu_init()") < SMP.index("cpu_mark_online(cpu_id)"))
    check("BSP clears CR0.EM/TS before FXSAVE64 is enabled",
          "cr0 &= ~(CR0_EM | CR0_TS | CR0_CD | CR0_NW);" in CPU)
    check("AP clears CR0.EM/TS in the trampoline and checks TS before online",
          "andl $~0x6000000c, %eax" in AP_TRAMPOLINE and
          "CR0_EM|CR0_TS|CR0_CD|CR0_NW" in SMP)
    check("host FPU regression covers per-task MXCSR isolation",
          "restore task A SSE control state" in
          (ROOT / "tests/fpu_context_test.c").read_text() and
          "restore task B SSE control state" in
          (ROOT / "tests/fpu_context_test.c").read_text())
    check("every boot runs the real scheduler FPU probe",
          "scheduler_fpu_probe_task" in KERNEL and
          "ZEROOS: per-task FPU/SSE state isolation passed." in KERNEL)
    check("SMP probe forces migration with live state and verifies the destination",
          "task_set_affinity(task_current(),1ULL<<target)" in KERNEL and
          "cpu_current_id()!=target" in KERNEL and
          "fpu_probe_migrations" in KERNEL)
    check("hot-offline waits until the pinned FPU migration probe completes",
          "per_cpu_reported && fpu_reported" in KERNEL)
    check("SMP4, NX-off and fault-recovery CI require the migration marker",
          BUILD_WORKFLOW.count(
              "ZEROOS: FPU/SSE state survived forced cross-CPU migration.") >= 3)
    check("boot gate and Stage 1 cert require FPU isolation and migration markers/code",
          "ZEROOS: per-task FPU/SSE state isolation passed." in BOOT_MILESTONES and
          "ZEROOS: per-task FPU/SSE state isolation passed." in STAGE1_CERT and
          "ZEROOS: FPU/SSE state survived forced cross-CPU migration." in
          BOOT_MILESTONES and
          "ZEROOS: FPU/SSE state survived forced cross-CPU migration." in
          STAGE1_CERT and "scheduler_fpu_probe_task" in STAGE1_CERT)

    print("kernel FP policy: PASS (disassembly whitelist, task/AP integration, boot gate)")


if __name__ == "__main__":
    main()
