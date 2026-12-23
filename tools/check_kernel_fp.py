#!/usr/bin/env python3
"""Reject compiler-generated FP/SIMD while allowing the audited FXSAVE boundary."""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

SYMBOL_RE = re.compile(r"^\s*[0-9a-fA-F]+\s+<([^>]+)>:\s*$")
INSTRUCTION_RE = re.compile(
    r"^\s*[0-9a-fA-F]+:\s+([A-Za-z][A-Za-z0-9.]*)\s*(.*?)\s*$"
)
FP_REGISTER_RE = re.compile(r"%(?:[xyz]mm\d+|mm\d+|st(?:\(\d+\))?)\b", re.I)
STATE_INSTRUCTIONS = {
    "ldmxcsr", "stmxcsr", "emms", "femms", "xsave", "xsave64", "xsavec",
    "xsavec64", "xsaveopt", "xsaveopt64", "xsaves", "xsaves64", "xrstor",
    "xrstor64", "xrstors", "xrstors64",
}
SAFE_NON_FP_F_MNEMONICS = {"fence"}
PROBE_ALLOWED_MNEMONICS = {
    "movq", "fldcw", "fnstcw", "ldmxcsr", "stmxcsr", "fildll", "fistpll",
}


def fp_instruction(mnemonic: str, operands: str) -> bool:
    mnemonic = mnemonic.lower()
    if FP_REGISTER_RE.search(operands):
        return True
    if mnemonic.startswith("f") and mnemonic not in SAFE_NON_FP_F_MNEMONICS:
        return True
    if mnemonic in STATE_INSTRUCTIONS or mnemonic.startswith("vzero"):
        return True
    return False


def probe_instruction_allowed(mnemonic: str) -> bool:
    """Allow only the exact x87/SSE mnemonics used by the scheduler probe."""
    return mnemonic.lower() in PROBE_ALLOWED_MNEMONICS


def inspect_disassembly(text: str) -> list[str]:
    """Return forbidden instruction descriptions from `objdump -d` output."""
    function = "<unknown>"
    failures: list[str] = []
    for line in text.splitlines():
        symbol_match = SYMBOL_RE.match(line)
        if symbol_match:
            function = symbol_match.group(1).split("+", 1)[0]
            # GCC IPA clones/splits (".cold", ".part.0", ".constprop.0",
            # ".isra.0") keep the audited asm under derived symbol names;
            # canonicalise to the base function so the audited boundary
            # is recognised under any clone, while unrelated functions
            # (cloned or not) stay rejected. C identifiers contain no
            # dots, so only compiler-generated suffixes are stripped.
            function = function.split(".", 1)[0]
            continue
        instruction_match = INSTRUCTION_RE.match(line)
        if not instruction_match:
            continue
        mnemonic, operands = instruction_match.groups()
        if not fp_instruction(mnemonic, operands):
            continue

        mnemonic = mnemonic.lower()
        if function == "fpu_cpu_init" and mnemonic == "fxrstor64":
            continue
        if function == "fpu_task_switch" and mnemonic in {"fxsave64", "fxrstor64"}:
            continue
        # The scheduler probe deliberately exercises architectural state
        # across actual task switches. Permit only its audited inline-assembly
        # operations; accidentally compiler-generated FP/SIMD still fails.
        if (function.startswith("scheduler_fpu_probe_task") and
                probe_instruction_allowed(mnemonic)):
            continue
        failures.append(f"{function}: {mnemonic} {operands}".rstrip())
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path, help="linked kernel ELF")
    args = parser.parse_args()
    if not args.kernel.is_file():
        print(f"kernel-fp-check: kernel image missing: {args.kernel}", file=sys.stderr)
        return 2
    try:
        result = subprocess.run(
            ["objdump", "-d", "--no-show-raw-insn", str(args.kernel)],
            check=True, capture_output=True, text=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        print(f"kernel-fp-check: objdump failed: {exc}", file=sys.stderr)
        return 2
    failures = inspect_disassembly(result.stdout)
    if failures:
        print("kernel-fp-check: unexpected FP/SIMD instructions in kernel image:",
              file=sys.stderr)
        for failure in failures[:40]:
            print(f"  {failure}", file=sys.stderr)
        return 1
    print("kernel-fp-check: PASS (only audited FXSAVE/FXRSTOR and certification probe allowed)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
