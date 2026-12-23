#!/usr/bin/env python3
"""Static source contracts for the Stage 2 in-place exec path."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
KERNEL_ABI = (ROOT / "kernel/syscall.h").read_text()
PUBLIC_ABI = (ROOT / "userspace/include/zeroos/syscall.h").read_text()
SYSCALL = (ROOT / "kernel/syscall.c").read_text()
EXEC = (ROOT / "kernel/exec.c").read_text()
EXEC_H = (ROOT / "kernel/exec.h").read_text()
ELF = (ROOT / "kernel/elf.c").read_text()
PROCESS = (ROOT / "kernel/process.c").read_text()
SHMEM = (ROOT / "kernel/shmem.c").read_text()
IPC = (ROOT / "kernel/ipc.c").read_text()
USER = (ROOT / "kernel/user.c").read_text()
STORAGE = (ROOT / "kernel/storage/fsyscall.c").read_text()
CERT = (ROOT / "tools/stage2_userspace_cert.sh").read_text()
MAKEFILE = (ROOT / "Makefile").read_text()
WORKFLOW = (ROOT / ".github/workflows/build.yml").read_text()
MILESTONES = (ROOT / "tools/boot_milestones.txt").read_text()


def require(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit(f"stage2-exec-contract: FAIL: {message}")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    require(start >= 0, f"missing function {signature}")
    opening = source.find("{", start)
    require(opening >= 0, f"missing body for {signature}")
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1 : index]
    raise SystemExit(f"stage2-exec-contract: FAIL: unterminated {signature}")


for source, label in ((KERNEL_ABI, "kernel"), (PUBLIC_ABI, "public")):
    require(re.search(r"ZEROOS_SYS_EXEC\s*=\s*56\b", source) is not None,
            f"{label} syscall ID is not 56")
    require(re.search(r"ZEROOS_ABI_FEATURE_EXEC\s+\(1ULL << 12\)", source)
            is not None, f"{label} exec feature bit is missing")

for source, label in ((EXEC_H, "kernel"), (PUBLIC_ABI, "public")):
    for name, expression in (
        ("ZEROOS_EXEC_MAX_IMAGE", r"\(64U\s*\*\s*1024U\)"),
        ("ZEROOS_EXEC_MAX_ARGUMENTS", r"16U\b"),
        ("ZEROOS_EXEC_MAX_STRING", r"128U\b"),
        ("ZEROOS_EXEC_MAX_STRING_BYTES", r"2048U\b"),
    ):
        require(re.search(r"#define\s+"+name+r"\s+"+expression, source)
                is not None,
                f"{label} exec limit {name} is missing or inconsistent")

require("ZEROOS_SYS_EXEC" in function_body(SYSCALL, "void syscall_dispatch"),
        "syscall dispatcher does not implement exec")
exec_dispatch = function_body(SYSCALL, "void syscall_dispatch")
require("exec_replace(process,thread" in exec_dispatch and
        "frame->rip=replacement.entry" in exec_dispatch and
        "frame->rsp=replacement.stack_pointer" in exec_dispatch and
        "frame->rflags=0x202ULL" in exec_dispatch,
        "successful exec does not replace the Ring-3 return frame")
require("ZEROOS_ABI_FEATURE_EXEC" in exec_dispatch,
        "ABI_INFO does not advertise exec")

exec_replace = function_body(EXEC, "int exec_replace")
for required in (
    "process_exec_begin(process,thread)",
    "exec_copy_from_user(process,user_image",
    "elf_load_image_into_space",
    "process_exec_commit(process,&exec_workspace.staging_space",
    "vmm_space_activate(&process->address_space)",
    "vmm_space_destroy(&old_space)",
    "storage_process_exec(process->pid,process->generation)",
    "process_exec_finish(process)",
):
    require(required in exec_replace, f"exec transaction is missing {required}")

# 1. Keep image and vector-count limits identical on SPAWN and EXEC.
spawn = function_body(EXEC, "int exec_spawn")
for function, label in ((spawn, "SPAWN"), (exec_replace, "EXEC")):
    for required in (
        "image_size==0 || image_size>ZEROOS_EXEC_MAX_IMAGE",
        "argc>ZEROOS_EXEC_MAX_ARGUMENTS",
        "envc>ZEROOS_EXEC_MAX_ARGUMENTS",
        "(argc && !user_argv)",
        "(envc && !user_envp)",
    ):
        require(required in function,
                f"{label} is missing image/vector guard {required}")

# 2. Check vector arithmetic before dereference and reject overflowing pointers.
for function, label in ((spawn, "SPAWN"), (exec_replace, "EXEC")):
    require("user_argv>~0ULL-(argc-1ULL)*sizeof(uint64_t)" in function and
            "user_envp>~0ULL-(envc-1ULL)*sizeof(uint64_t)" in function,
            f"{label} vector pointer arithmetic is not overflow checked")
copy_from_user = function_body(EXEC, "static int exec_copy_from_user")
require("process_address_space_copy_from(process,source,destination,length)" in
        copy_from_user and "-ZEROOS_EFAULT" in copy_from_user,
        "exec does not validate user-image/vector/string memory before copying")

# 3. Keep per-string and aggregate argv/envp byte budgets bounded and NUL-terminated.
copy_string = function_body(EXEC, "static int exec_copy_string")
copy_vectors = function_body(EXEC, "static int exec_copy_vectors")
require("while (length<ZEROOS_EXEC_MAX_STRING)" in copy_string and
        "if (byte==0)" in copy_string and
        "offset+length>=ZEROOS_EXEC_MAX_STRING_BYTES" in copy_string and
        "return -ZEROOS_E2BIG" in copy_string and
        "exec_workspace.string_bytes>=ZEROOS_EXEC_MAX_STRING_BYTES" in
        copy_vectors and
        "exec_workspace.string_bytes+=length" in copy_vectors,
        "exec argv/envp terminator, per-string, or aggregate bound is missing")

# 4. Dynamic interpreter/relocation tags must fail closed in the static loader.
elf_collect = function_body(ELF, "static int elf_collect")
require("program->type==ZEROOS_ELF_PT_INTERP" in elf_collect and
        "program->type==ZEROOS_ELF_PT_DYNAMIC" in elf_collect and
        "return -ZEROOS_EINVAL" in elf_collect,
        "static ELF loader no longer rejects PT_INTERP/PT_DYNAMIC")

# 5. Transaction rollback and lifecycle admission are contract-checked below.
require("vmm_space_destroy(&exec_workspace.staging_space)" in exec_replace,
        "failed staged images are not destroyed")
failure_path = exec_replace.split("\nfail:\n", 1)[1].split("\nout:\n", 1)[0]
require("vmm_space_destroy(&exec_workspace.staging_space)" in failure_path and
        "process_exec_finish(process)" in failure_path and
        "vmm_space_destroy(&old_space)" not in failure_path,
        "failed exec does not discard staging state and release its gate while preserving the old image")
old_space_destroy = exec_replace.find("vmm_space_destroy(&old_space)")
storage_exec_cleanup = exec_replace.find("storage_process_exec(process->pid,process->generation)")
require(old_space_destroy >= 0 and storage_exec_cleanup > old_space_destroy,
        "exec does not defer old file-mapping cleanup until after old-root destruction")

begin = function_body(PROCESS, "int process_exec_begin")
for required in (
    "process->thread_count!=1", "process->live_thread_count!=1",
    "process->creating_threads!=0", "process->lifetime_refs!=0",
    "process->execing=1",
):
    require(required in begin, f"exec admission gate is missing {required}")
commit = function_body(PROCESS, "int process_exec_commit")
shared_revoke = commit.find("shmem_process_revoke(process)")
ipc_revoke = commit.find("ipc_process_revoke(process)")
require(shared_revoke >= 0 and ipc_revoke > shared_revoke and
        "if (shmem_process_revoke(process)<0)\n        goto out;" in commit and
        "if (ipc_process_revoke(process)<0)\n        for (;;) __asm__ volatile (\"cli; hlt\");" in commit and
        "process->address_space=*staging" in commit and
        "staging->root=0" in commit,
        "commit can return to the old image after shared-memory revocation")
ipc_process_revoke_body = function_body(IPC, "int ipc_process_revoke")
require(ipc_process_revoke_body.count("return -") == 1 and
        "if (!owner)\n        return -ZEROOS_EINVAL;" in ipc_process_revoke_body and
        "return (int)revoked;" in ipc_process_revoke_body,
        "IPC revoke has an unhandled error after exec's shared-memory commit")
require("process->execing ||" in function_body(PROCESS, "int process_acquire_live") and
        "process->state==PROCESS_ZOMBIE || process->execing" in
        function_body(PROCESS, "int process_thread_reserve"),
        "exec does not block new incoming pins and threads")
for field in ("pid", "generation", "parent", "first_child", "next_sibling",
              "child_count", "uid", "gid"):
    require(re.search(rf"\bprocess->{field}\s*(?:=|\+=|-=|\+\+|--)", commit)
            is None,
            f"exec commit unexpectedly replaces process identity/state field {field}")

storage_exec = function_body(STORAGE, "void storage_process_exec")
storage_exit = function_body(STORAGE, "void storage_process_exit")
require("storage_regions_mark_dead(pid,generation)" in storage_exec and
        "vfs_process_exit" not in storage_exec and
        "vfs_process_exit(pid,generation)" in storage_exit,
        "exec does not retire old file mappings without applying process-exit descriptor cleanup")

revoke = function_body(SHMEM, "int shmem_process_revoke")
revoke_mutation_start = revoke.find("/* All translations and counters are now proven")
revoke_mutation = revoke[revoke_mutation_start:]
require(revoke_mutation_start >= 0 and
        revoke_mutation_start < revoke.find("vmm_space_unmap_page") and
        "owner->resident_pages!=\n        vmm_space_mapped_pages" in revoke and
        "object_mapping_refs!=mapping->object->mapping_refs" in revoke and
        "return -ZEROOS_EBUSY" not in revoke_mutation and
        "for (;;) __asm__ volatile (\"cli; hlt\");" in revoke_mutation,
        "shared-memory revocation can partially mutate then return an error")

require("ZEROOS_SYS_EXEC" in USER and
        "code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0xf8; code[offset++]=0xea;" in USER and
        "build_exec_target_elf" in USER and
        "EXEC_TARGET_ELF_IMAGE_SIZE" in USER and
        "exec_target_message" in USER,
        "Ring-3 test does not cover EINVAL rollback and successful replacement")
require("stage2-userspace-cert: elf ipc-pipe-test exec-replace-test process-exec-host-test" in MAKEFILE and
        "exec-replace-test: | $(BUILD)" in MAKEFILE and
        "tests/exec_replace_host_test.c kernel/exec.c" in MAKEFILE and
        "process-exec-host-test: | $(BUILD)" in MAKEFILE and
        "tests/process_exec_host_test.c kernel/process.c" in MAKEFILE and
        "exec-replace-test" in MAKEFILE.split(".PHONY:",1)[1].split("\n",1)[0] and
        "process-exec-host-test" in MAKEFILE.split(".PHONY:",1)[1].split("\n",1)[0],
        "the in-place exec host transaction/process commit tests are not wired into Stage 2 certification")
marker = "ZEROOS: Ring-3 in-place exec transaction and argv/envp contract passed."
require(marker in CERT and marker in WORKFLOW and marker in MILESTONES,
        "guest exec marker is missing from certification gates")

print("stage2-exec-contract: PASS")
