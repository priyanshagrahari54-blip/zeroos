#!/usr/bin/env python3
"""Guard for Section G per-process resource accounting evidence.

Fails if the accounting core, its kernel integration, the syscall surface, the
host test, the boot milestones or the documentation drift apart.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
    opening = source.index("{", start)
    depth, i = 0, opening
    while i < len(source):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: " + signature)


acc_h = (ROOT / "kernel/proc_accounting.h").read_text()
acc_c = (ROOT / "kernel/proc_accounting.c").read_text()
process_c = (ROOT / "kernel/process.c").read_text()
process_h = (ROOT / "kernel/process.h").read_text()
kernel_c = (ROOT / "kernel/kernel.c").read_text()
syscall_c = (ROOT / "kernel/syscall.c").read_text()
syscall_h = (ROOT / "kernel/syscall.h").read_text()
public_h = (ROOT / "userspace/include/zeroos/syscall.h").read_text()
task_c = (ROOT / "kernel/task.c").read_text()
interrupts_c = (ROOT / "kernel/interrupts.c").read_text()
fsyscall_c = (ROOT / "kernel/storage/fsyscall.c").read_text()
ipc_c = (ROOT / "kernel/ipc.c").read_text()
shmem_c = (ROOT / "kernel/shmem.c").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/PROCESS.md").read_text()
abi_doc = (ROOT / "docs/ZEROOS_MASTER/ABI.md").read_text()
host_test = (ROOT / "tests/proc_accounting_test.c").read_text()

# --- core: every resource kind has a counter and every counter is overflow safe
for kind in ("CPU_TICKS", "RESIDENT_PAGES", "OPEN_FDS", "IPC_HANDLES",
             "SHM_HANDLES", "CHILDREN"):
    check("PROC_ACCT_" + kind in acc_h, "accounting kind %s defined" % kind)
for fn in ("proc_acct_charge", "proc_acct_release", "proc_acct_set_limit",
           "proc_acct_valid", "proc_acct_is_idle", "proc_acct_self_test",
           "proc_acct_charge_user", "proc_acct_user_set_limit",
           "proc_acct_release_user"):
    check(fn in acc_h and fn in acc_c, "accounting core provides %s" % fn)
check("__builtin_add_overflow" in acc_c,
      "overflow is checked with the compiler intrinsic")
check("__atomic_compare_exchange_n" in acc_c,
      "counters update with CAS (lock-free, no lock-order edge)")
check("charge[kind]>limit" in acc_c or ">limit" in acc_c,
      "limits are enforced against charges")

# --- per-process integration
check("#include \"proc_accounting.h\"" in process_h,
      "process.h includes the accounting core")
check("struct proc_accounting accounting;" in process_h,
      "process carries an accounting table")
for fn in ("process_account_charge", "process_account_release",
           "process_account_get", "process_account_set_limit",
           "process_account_limit", "process_user_usage",
           "process_user_set_limit", "process_account_charge_nolock",
           "process_account_release_nolock", "process_account_cpu_tick",
           "process_quota_exceeded", "process_cpu_quota_reset",
           "process_set_cpu_quota_preempt"):
    check(fn in process_h and fn in process_c,
          "process accounting API provides %s" % fn)
check("proc_acct_init(&process->accounting)" in body(process_c, "int process_create("),
      "a new process starts with a pristine accounting table")
check("process_account_dispose_locked" in body(process_c, "void process_reset_locked("),
      "process reset returns outstanding charges to the per-user aggregate")
for kind in ("PROC_ACCT_OPEN_FDS", "PROC_ACCT_IPC_HANDLES",
             "PROC_ACCT_SHM_HANDLES", "PROC_ACCT_CHILDREN"):
    check(kind in body(process_c, "int process_create("),
          "process_create installs the default %s ceiling" % kind)
check("PROC_ACCT_RESIDENT_PAGES" in body(process_c,
                                         "process_address_space_map_page"),
      "address-space map charges RSS")
check("PROC_ACCT_RESIDENT_PAGES" in body(process_c,
                                         "process_address_space_unmap_page"),
      "address-space unmap releases RSS")
check("PROC_ACCT_RESIDENT_PAGES" in body(process_c,
                                         "process_address_space_unmap_range"),
      "address-space range unmap releases RSS")
check("PROC_ACCT_CHILDREN" in body(process_c, "int process_create("),
      "child creation charges the parent")
check("PROC_ACCT_CHILDREN" in body(process_c, "int process_reap("),
      "child reap releases the parent's child charge")
check("PROC_ACCT_CHILDREN" in body(process_c, "int process_abort_new("),
      "child abort releases the parent's child charge")
check("!proc_acct_is_idle(&process->accounting)" in process_c,
      "validator rejects an unused slot with a non-idle accounting table")
check("!proc_acct_valid(&process->accounting)" in process_c,
      "validator rejects an inconsistent accounting table")

# --- CPU accounting and runaway containment
check("process_account_cpu_tick(task->thread->process)" in
      body(task_c, "void task_scheduler_tick("),
      "scheduler tick charges one CPU tick to the owning process")
check("contain_user_quota" in interrupts_c,
      "trap path contains a process whose CPU quota is exhausted")
check("contain_user_quota(frame)" in body(interrupts_c,
                                          "interrupt_dispatch"),
      "interrupt dispatch invokes the quota containment check")
check("thread_is_user(thread)" in body(interrupts_c, "static void contain_user_quota("),
      "containment applies only to Ring-3 processes")
check("thread_exit(0x1feULL)" in body(interrupts_c, "static void contain_user_quota("),
      "containment terminates the process with a distinct status")

# --- resource hooks: fd, IPC, shm
check("PROC_ACCT_OPEN_FDS" in body(fsyscall_c, "void fsyscall_dispatch("),
      "fd open/close/dup charge and release the descriptor counter")
check("PROC_ACCT_IPC_HANDLES" in ipc_c, "IPC handle alloc/drop charged")
check("PROC_ACCT_SHM_HANDLES" in shmem_c, "shared-memory handle alloc/drop charged")
check("PROC_ACCT_RESIDENT_PAGES" in body(shmem_c, "int shmem_process_revoke("),
      "shared-memory revoke releases the RSS charge with the raw page counter")
check("proc_acct_user_migrate" in acc_h and "proc_acct_user_migrate" in acc_c,
      "credential changes re-book per-user charges")
check("process_set_credentials" in process_h and "process_set_credentials" in process_c,
      "process API exposes the credential-change migration")
check("process_set_credentials(process" in fsyscall_c,
      "SETCRED migrates the per-user charges before switching uid")

# --- syscall surface
check("ZEROOS_SYS_PROC_ACCOUNT = 67" in syscall_h and
      "ZEROOS_SYS_PROC_ACCOUNT = 67" in public_h,
      "ZEROOS_SYS_PROC_ACCOUNT is syscall 67 in both headers")
check("ZEROOS_ABI_FEATURE_PROC_ACCOUNT (1ULL << 19)" in public_h,
      "public header declares the PROC_ACCOUNT feature bit")
check("struct zeroos_proc_account" in syscall_h and
      "struct zeroos_proc_account" in public_h,
      "the account struct exists in both headers")
check("ZEROOS_ABI_FEATURE_PROC_ACCOUNT" in body(syscall_c, "void syscall_dispatch("),
      "ABI_INFO advertises the PROC_ACCOUNT feature")
check("case ZEROOS_SYS_PROC_ACCOUNT" in body(syscall_c, "void syscall_dispatch("),
      "syscall dispatch handles ZEROOS_SYS_PROC_ACCOUNT")
check("ZEROOS_SYS_PROC_ACCOUNT+1U!=ZEROOS_SYS_MAX" in syscall_c,
      "syscall_debug_validate keeps the syscall table contiguous")
check("sizeof(struct zeroos_proc_account)==64U" in syscall_c,
      "compile-time struct size assert present")
check("ZEROOS_SYSCALL_ABI_VERSION_MINOR 5U" in syscall_h,
      "ABI minor bumped to 5 for the additive syscall")

# --- boot path
check("proc_acct_self_test()!=0" in kernel_c,
      "boot runs the pure accounting core self-test")
check("process_account_charge(process_probe_parent" in kernel_c,
      "boot selftest exercises live process accounting")
check("process_set_cpu_quota_preempt(process_probe_child,1)" in kernel_c,
      "boot selftest exercises CPU quota containment")
for marker in ("ZEROOS: process resource accounting self-test passed.",
               "ZEROOS: process resource accounting charge and quota "
               "self-test passed."):
    check(marker in kernel_c, "boot emits: " + marker)
    check(marker in milestones, "boot milestone listed: " + marker)

# --- host test, Makefile and CI wiring
check("proc_acct_self_test() == 0" in host_test or
      "proc_acct_self_test()" in host_test,
      "host test agrees with the boot self-test")
check("proc-accounting-test:" in makefile, "Makefile has proc-accounting-test")
check(re.search(r"^check:.*proc-accounting-test", makefile, re.M) is not None,
      "make check depends on proc-accounting-test")
check("proc_accounting.o" in makefile, "kernel links proc_accounting.o")
check("tools/test_proc_accounting.py" in workflow,
      "CI runs this guard test")

# --- docs and ledger
check("## Resource accounting (Section G)" in doc,
      "PROCESS.md documents Section G accounting")
for heading in ("CPU accounting", "Memory RSS", "File descriptors",
                "IPC and shared memory", "Children", "Quotas and limits",
                "Runaway containment", "Per-user limits", "Overflow safety"):
    check(heading in doc, "PROCESS.md covers: " + heading)
check("currently 5" in abi_doc, "ABI.md records minor version 5")
check("PROC_ACCOUNT" in abi_doc, "ABI.md documents the PROC_ACCOUNT syscall")

print()
if failures:
    print("test_proc_accounting: %d FAILURE(S)" % len(failures))
    sys.exit(1)
print("test_proc_accounting: PASS")
