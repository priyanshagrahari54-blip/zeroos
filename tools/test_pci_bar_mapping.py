#!/usr/bin/env python3
"""Guard PCI BAR range arithmetic and MMIO guard-page reservation wiring."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    assert start >= 0, f"missing function: {signature}"
    opening = source.find("{", start)
    assert opening >= 0, f"missing body: {signature}"
    depth = 0
    state = "code"
    index = opening
    while index < len(source):
        ch = source[index]
        nxt = source[index + 1] if index + 1 < len(source) else ""
        if state == "code":
            if ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            elif ch == "/" and nxt == "/":
                state = "line"
                index += 1
            elif ch == "/" and nxt == "*":
                state = "block"
                index += 1
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return source[opening + 1:index]
        elif state == "string":
            if ch == "\\":
                index += 1
            elif ch == '"':
                state = "code"
        elif state == "char":
            if ch == "\\":
                index += 1
            elif ch == "'":
                state = "code"
        elif state == "line" and ch == "\n":
            state = "code"
        elif state == "block" and ch == "*" and nxt == "/":
            state = "code"
            index += 1
        index += 1
    raise AssertionError(f"unterminated function: {signature}")


pci = (ROOT / "kernel/pci.c").read_text()
header = (ROOT / "kernel/pci_bar_math.h").read_text()
pci_header = (ROOT / "kernel/pci.h").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
runtime_test = (ROOT / "tests/pci_bar_test.c").read_text()

assert '#include "pci_bar_math.h"' in pci
mapping = function_body(pci, "uint64_t pci_map_bar(")
assert "if (!device || index>=6U)" in mapping
assert "pci_bar_mapping_span(" in mapping
assert "pci_bar_window_advance(" in mapping
assert "pci_mmio_next=next" in mapping
assert "length+offset+VMM_PAGE_SIZE-1ULL" not in mapping
assert "pages>=available" in header
assert "reserved_pages=pages+1ULL" in header
assert "guard page" in pci_header.lower()
assert "pci_bar_mapping_span" in runtime_test
assert "pci_bar_window_advance" in runtime_test
assert "tests/pci_bar_test.c" in makefile
assert "pci-bar-test" in makefile

invocation = "python3 tools/test_pci_bar_mapping.py"
assert workflow.count(invocation) == 1
assert workflow.index(invocation) < workflow.index(
    "- name: Install build and QEMU tools"
), "source regression must run before installing build tools"

print("PCI BAR span and MMIO guard-page regression: PASS")
