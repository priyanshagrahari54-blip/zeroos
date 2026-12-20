#!/usr/bin/env python3
"""Validate linked isr_common stack/DF instructions from objdump output."""

import re
import subprocess
import sys
from pathlib import Path

EXPECTED_CALLS = (
    "cpu_interrupt_gs_enter",
    "interrupt_dispatch",
    "task_handoff_complete",
    "cpu_interrupt_gs_restore",
)
ALIGN = "and    rsp,0xfffffffffffffff0"


def fail(message: str) -> int:
    print(f"verify_isr_abi_disassembly: FAIL: {message}", file=sys.stderr)
    return 1


def disassemble(elf: Path) -> list[tuple[str, str]]:
    result = subprocess.run(
        ["objdump", "-d", "-Mintel", "--disassemble=isr_common", str(elf)],
        check=True,
        capture_output=True,
        text=True,
    )
    instructions: list[tuple[str, str]] = []
    for line in result.stdout.splitlines():
        if not re.match(r"\s*[0-9a-fA-F]+:", line):
            continue
        fields = line.split("\t")
        if len(fields) >= 3:
            instructions.append((fields[-1].strip(), line.strip()))
    return instructions


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {Path(sys.argv[0]).name} KERNEL_ELF", file=sys.stderr)
        return 2
    elf = Path(sys.argv[1])
    if not elf.is_file():
        return fail(f"linked image does not exist: {elf}")
    try:
        instructions = disassemble(elf)
    except FileNotFoundError:
        return fail("objdump is required (install binutils)")
    except subprocess.CalledProcessError as error:
        return fail(f"objdump failed: {error}")

    calls: list[tuple[int, str]] = []
    for index, (assembly, _) in enumerate(instructions):
        if not assembly.startswith("call "):
            continue
        match = re.search(r"<([^>]+)>", assembly)
        if match:
            calls.append((index, match.group(1).split("+", 1)[0]))
    names = tuple(name for _, name in calls)
    if names != EXPECTED_CALLS:
        return fail(f"isr_common calls {names!r}, expected {EXPECTED_CALLS!r}")

    for call_index, name in calls:
        if call_index == 0 or not instructions[call_index - 1][0].startswith("cld"):
            return fail(f"call to {name} is not immediately preceded by cld")

    first_alignment = next(
        (i for i, (assembly, _) in enumerate(instructions)
         if assembly.startswith(ALIGN)),
        -1,
    )
    if first_alignment < 0 or first_alignment > calls[0][0]:
        return fail("entry stack is not aligned before cpu_interrupt_gs_enter")

    # The dispatcher call inherits the still-aligned call stack after the
    # first C helper returns. The two target-frame calls each realign after
    # switching RSP to a different interrupt-frame stack.
    if not first_alignment < calls[1][0] or not calls[0][0] < calls[1][0]:
        return fail("interrupt_dispatch is not reached from the aligned entry stack")
    for call_index, name in (calls[2], calls[3]):
        prior_realign = max(
            (i for i in range(call_index)
             if instructions[i][0].startswith(ALIGN)),
            default=-1,
        )
        prior_stack_switch = max(
            (i for i in range(call_index)
             if instructions[i][0].startswith("mov    rsp,r12")),
            default=-1,
        )
        if prior_stack_switch < 0 or prior_realign <= prior_stack_switch or prior_realign >= call_index:
            return fail(f"call to {name} lacks target-stack realignment")

    print(
        "verify_isr_abi_disassembly: PASS "
        "(4 C calls clear DF; entry and target stacks are SysV-aligned)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
