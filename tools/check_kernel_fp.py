#!/usr/bin/env python3
"""Reject compiler-generated FP/SIMD while allowing the audited FXSAVE boundary.

Coverage: instructions are only inspected inside sized FUNC symbol
ranges (readelf). Compiler-generated functions always carry a size;
hand-written asm without .size (the 32-bit _start stub, ISR entries)
is skipped because a 64-bit linear-sweep disassembly of mixed-mode
hand asm decodes embedded bytes as layout-dependent garbage
instructions (observed: `fadds (%rbx)` decoded from the _start extent
under gcc-13/binutils-2.42 while the same tree passed under gcc-12).
Objdump resyncs at symbol labels, so garbage windows stay confined
to the containing hand-asm extent and never enter a sized C range.
"""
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


SYMBOL_TABLE_RE = re.compile(
    r"^\s*\d+:\s+([0-9a-fA-F]+)\s+(\d+)\s+FUNC\s+\S+\s+\S+\s+\S+\s+(\S+)\s*$"
)
INSTRUCTION_ADDR_RE = re.compile(r"^\s*([0-9a-fA-F]+):\s+")


def canonical_function(name: str) -> str:
    # GCC IPA clones/splits (".cold", ".part.0", ".constprop.0",
    # ".isra.0") keep the audited asm under derived symbol names;
    # canonicalise to the base function so the audited boundary
    # is recognised under any clone, while unrelated functions
    # (cloned or not) stay rejected. C identifiers contain no
    # dots, so only compiler-generated suffixes are stripped.
    return name.split("+", 1)[0].split(".", 1)[0]


def func_ranges(readelf_text: str) -> list[tuple[int, int, str]]:
    """Sized FUNC symbol ranges (start, end, canonical name), sorted."""
    ranges = []
    for line in readelf_text.splitlines():
        match = SYMBOL_TABLE_RE.match(line)
        if not match:
            continue
        start = int(match.group(1), 16)
        size = int(match.group(2))
        if size == 0:
            continue
        ranges.append((start, start + size,
                       canonical_function(match.group(3))))
    ranges.sort()
    return ranges


def containing_function(ranges, addr):
    """Canonical name of the innermost sized-FUNC range holding addr."""
    lo, hi = 0, len(ranges)
    while lo < hi:
        mid = (lo + hi) // 2
        if ranges[mid][0] <= addr:
            lo = mid + 1
        else:
            hi = mid
    idx = lo - 1
    while idx >= 0 and ranges[idx][0] <= addr:
        if addr < ranges[idx][1]:
            return ranges[idx][2]
        idx -= 1
    return None


def inspect_disassembly(text: str, ranges=None) -> list[str]:
    """Return forbidden instruction descriptions from `objdump -d` output.

    With ranges (from func_ranges), only instructions inside a sized
    FUNC range are inspected and attributed to the containing
    function; bytes in padding/hand-asm extents between ranges are
    ignored. Without ranges, fall back to objdump label tracking
    (unit-test mode)."""
    function = "<unknown>"
    failures: list[str] = []
    for line in text.splitlines():
        symbol_match = SYMBOL_RE.match(line)
        if symbol_match:
            function = canonical_function(symbol_match.group(1))
            continue
        instruction_match = INSTRUCTION_RE.match(line)
        if not instruction_match:
            continue
        if ranges is not None:
            addr_match = INSTRUCTION_ADDR_RE.match(line)
            owner = (containing_function(ranges,
                                         int(addr_match.group(1), 16))
                     if addr_match else None)
            if owner is None:
                continue
            function = owner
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
    try:
        symbols = subprocess.run(
            ["readelf", "-sW", str(args.kernel)],
            check=True, capture_output=True, text=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        print(f"kernel-fp-check: readelf failed: {exc}", file=sys.stderr)
        return 2
    failures = inspect_disassembly(result.stdout,
                                   func_ranges(symbols.stdout))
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
