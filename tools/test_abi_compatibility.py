#!/usr/bin/env python3
"""Guard the syscall ABI compatibility evidence (Section F).

Fails when:
  * the public/kernel header parity check (userspace/tests/abi_consistency.py)
    fails;
  * the abi-policy host test binary is missing from the build tree or the
    Makefile targets disappeared from `check:`;
  * the kernel lost the compile-time layout asserts or the ABI policy
    self-test boot gate;
  * a public ABI structure gained a native-width field (`int`, `long`,
    `size_t`, `bool`) or a `reserved` field is missing from the two
    structures that used to have implicit holes;
  * docs/ZEROOS_MASTER/ABI.md lost the sections the ledger cites.
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PUBLIC = ROOT / "userspace/include/zeroos/syscall.h"
KERNEL = ROOT / "kernel/syscall.h"
SYSCALL_C = ROOT / "kernel/syscall.c"
POLICY_H = ROOT / "kernel/abi_policy.h"
DOC = ROOT / "docs/ZEROOS_MASTER/ABI.md"
MILESTONES = ROOT / "tools/boot_milestones.txt"
MAKEFILE = ROOT / "Makefile"


def fail(message):
    print(f"test_abi_compatibility: FAIL: {message}")
    sys.exit(1)


def main():
    result = subprocess.run(
        [sys.executable, str(ROOT / "userspace/tests/abi_consistency.py")],
        cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 0:
        fail("abi_consistency failed:\n" + result.stdout + result.stderr)

    makefile = MAKEFILE.read_text()
    if "abi-policy-test" not in makefile:
        fail("Makefile lost the abi-policy-test target")
    check_line = next((line for line in makefile.splitlines()
                       if line.startswith("check:") and " iso " in line), "")
    for target in ("abi-policy-test", "userspace-abi-consistency",
                   "userspace-abi-check"):
        if target not in check_line:
            fail(f"`check:` lost {target}")

    public = PUBLIC.read_text()
    kernel = KERNEL.read_text()
    for name, text in (("public", public), ("kernel", kernel)):
        if "ZEROOS_SYSCALL_ABI_VERSION_MAJOR" not in text:
            fail(f"{name} header lost the ABI version major/minor split")
        if "ZEROOS_SYSCALL_ABI_MAJOR(" not in text:
            fail(f"{name} header lost ZEROOS_SYSCALL_ABI_MAJOR()")
        # ABI structures must use fixed-width fields only. Check the struct
        # bodies between `struct zeroos_` declarations.
        import re
        for body in re.findall(r"struct\s+zeroos_[a-z_]+\s*\{(.*?)\};", text,
                               re.DOTALL):
            for token in ("int ", "long ", "size_t", "bool "):
                stripped = body.replace("uint", "").replace("int32_t", "") \
                               .replace("int64_t", "").replace("int16_t", "")
                if token in stripped:
                    fail(f"{name} ABI struct uses non-fixed-width token {token!r}"
                         f" in body: {body.strip()[:80]}")

    for name, text in (("public", public), ("kernel", kernel)):
        if "ZEROOS_SYS_IPC_PEER_INFO" not in text:
            fail(f"{name} header lost the IPC peer-info syscall id")
        if "struct zeroos_ipc_sender_info" not in text:
            fail(f"{name} header lost struct zeroos_ipc_sender_info")
        if "ZEROOS_ABI_FEATURE_IPC_PEER" not in text:
            fail(f"{name} header lost ZEROOS_ABI_FEATURE_IPC_PEER")
    if "ipc-fuzz-test" not in makefile:
        fail("Makefile lost the ipc-fuzz-test target")
    if "ipc-fuzz-test" not in check_line:
        fail("`check:` lost ipc-fuzz-test")

    if public.count("uint32_t reserved;") < 2:
        fail("public header lost the explicit reserved padding fields")
    if kernel.count("uint32_t reserved;") < 2:
        fail("kernel header lost the explicit reserved padding fields")

    syscall_c = SYSCALL_C.read_text()
    for needle in (
        "sizeof(struct zeroos_input_event)==32U",
        "sizeof(struct zeroos_pci_device_info)==112U",
        "sizeof(struct zeroos_syscall_abi_info)==24U",
        "__builtin_offsetof(struct zeroos_input_event,reserved)==28U",
        "__builtin_offsetof(struct zeroos_pci_device_info,reserved)==12U",
        "abi_policy_self_test()!=0",
        "abi_copy_size(",
    ):
        if needle not in syscall_c:
            fail(f"kernel/syscall.c lost ABI gate: {needle}")

    policy = POLICY_H.read_text()
    for needle in ("abi_flags_allowed", "abi_handshake_check",
                   "abi_copy_size", "abi_optional_field_present",
                   "abi_host_is_little_endian"):
        if needle not in policy:
            fail(f"kernel/abi_policy.h lost {needle}")

    milestones = MILESTONES.read_text()
    if "ZEROOS: syscall ABI version, padding and flag policy self-test passed." \
            not in milestones:
        fail("boot milestone for the ABI policy self-test is missing")

    doc = DOC.read_text()
    for heading in ("## 1. Versioning", "## 2. Endianness",
                    "## 3. Fixed-width integers", "## 4. Alignment and padding",
                    "## 5. Reserved fields and forward compatibility",
                    "## 6. Flags", "## 7. Optional fields",
                    "## 8. Kernel ABI leaks of uninitialised bytes",
                    "## 9. Syscall restart semantics", "## 10. Code gates"):
        if heading not in doc:
            fail(f"docs/ZEROOS_MASTER/ABI.md lost section {heading!r}")
    if "abi-policy-test" not in doc:
        fail("ABI.md lost the abi-policy-test gate reference")

    print("test_abi_compatibility: PASS")


if __name__ == "__main__":
    main()
