#!/usr/bin/env python3
"""Guard the real Ring-3 syscall and VFS sandbox enforcement path."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PROCESS_H = (ROOT / "kernel/process.h").read_text()
PROCESS_C = (ROOT / "kernel/process.c").read_text()
SYSCALL_H = (ROOT / "kernel/syscall.h").read_text()
SYSCALL_C = (ROOT / "kernel/syscall.c").read_text()
FSYSCALL = (ROOT / "kernel/storage/fsyscall.c").read_text()
PATH_POLICY = (ROOT / "kernel/storage/sandbox_path.h").read_text()
SESSION = (ROOT / "kernel/session.c").read_text()
PROBE = (ROOT / "userspace/session/session.c").read_text()
MILESTONES = (ROOT / "tools/boot_milestones.txt").read_text()

checks = {
    "process stores syscall mask and filesystem root":
        "syscall_allow_mask" in PROCESS_H and "sandbox_fs_root" in PROCESS_H,
    "child inherits parent syscall policy":
        "parent->syscall_allow_mask" in PROCESS_C,
    "child inherits filesystem root":
        "parent->sandbox_fs_root[i]" in PROCESS_C,
    "syscall policy is monotonic":
        "(mask&~process->syscall_allow_mask)!=0" in PROCESS_C,
    "exit syscall cannot be removed":
        "mask&(1ULL<<ZEROOS_SYS_EXIT)" in PROCESS_C,
    "sandbox root can only be installed pre-thread":
        "process->state!=PROCESS_NEW || process->thread_count!=0" in PROCESS_C,
    "dispatch checks policy before switch":
        "process_sandbox_check_syscall(process,(uint32_t)frame->rax)" in SYSCALL_C
        and SYSCALL_C.index("process_sandbox_check_syscall(process,(uint32_t)frame->rax)")
        < SYSCALL_C.index("switch (frame->rax)"),
    "unmaskable syscall only shrinks policy":
        "ZEROOS_SYS_SANDBOX_RESTRICT" in SYSCALL_C
        and "process_sandbox_restrict_syscalls(process,frame->rdi)" in SYSCALL_C,
    "VFS paths are checked against the process root":
        "fs_sandbox_path_allowed(process,out)" in FSYSCALL,
    "VFS sandbox rejects dot and parent components":
        "path[start+1]=='.'" in PATH_POLICY,
    "path-based syscalls pass their process to the validator":
        "fs_copy_path(process,frame->rdi,path)" in FSYSCALL
        and "fs_copy_path(process,frame->rsi,path2)" in FSYSCALL,
    "session receives a narrowed syscall policy and /ram root":
        "process_sandbox_restrict_syscalls(process," in SESSION
        and 'process_sandbox_set_fs_root(process,"/ram")' in SESSION,
    "Ring-3 probes privilege escalation denial":
        "sandbox credential escalation" in PROBE,
    "Ring-3 probes filesystem traversal denial":
        "sandbox path traversal" in PROBE,
    "Ring-3 probes syscall regrant denial":
        "sandbox syscall regrant" in PROBE,
    "boot gate requires both sandbox denial results":
        "ZEROOS: kernel syscall sandbox denied credential escalation and regrant."
        in MILESTONES
        and "ZEROOS: kernel VFS sandbox rejected /ram parent traversal." in MILESTONES,
}

failed = [name for name, passed in checks.items() if not passed]
if failed:
    raise SystemExit("Stage 6 kernel sandbox contract failed: " + ", ".join(failed))
print(f"Stage 6 kernel sandbox contract: PASS ({len(checks)} checks)")
