#!/usr/bin/env python3
"""Regression for invalid block-op rejection before statistics indexing."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, f"missing function: {signature}"
    opening = source.find("{", start)
    depth = 0
    state = "code"
    i = opening
    while i < len(source):
        ch = source[i]
        nxt = source[i + 1] if i + 1 < len(source) else ""
        if state == "code":
            if ch == '"': state = "string"
            elif ch == "'": state = "char"
            elif ch == "/" and nxt == "/": state = "line"; i += 1
            elif ch == "/" and nxt == "*": state = "block"; i += 1
            elif ch == "{": depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return source[opening + 1:i]
        elif state == "string":
            if ch == "\\": i += 1
            elif ch == '"': state = "code"
        elif state == "char":
            if ch == "\\": i += 1
            elif ch == "'": state = "code"
        elif state == "line" and ch == "\n":
            state = "code"
        elif state == "block" and ch == "*" and nxt == "/":
            state = "code"; i += 1
        i += 1
    raise AssertionError("unterminated function: " + signature)


header = (ROOT / "kernel/storage/block_op_stats.h").read_text()
block_h = (ROOT / "kernel/storage/block.h").read_text()
block = (ROOT / "kernel/storage/block.c").read_text()
tests = (ROOT / "kernel/storage/test_block.c").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
host_test = (ROOT / "tests/block_op_stats_test.c").read_text()

assert "BLOCK_OP_STATS_COUNT (BLOCK_OP_FLUSH+1U)" in header
assert "if (!index || op>=BLOCK_OP_STATS_COUNT)" in header
assert "*index=op;" in header
assert "enum block_op {" not in block_h, "operation enum must have one authoritative definition"
assert "submitted[BLOCK_OP_STATS_COUNT]" in block_h
assert "completed[BLOCK_OP_STATS_COUNT]" in block_h
assert "uint64_t invalid_ops;" in block_h

account = body(block, "static void block_account_locked(")
guard = account.find("block_op_stats_index(request->op,&op)")
invalid = account.find("++device->stats.invalid_ops;")
ret = account.find("return;", invalid)
first_index = account.find("device->stats.completed[op]")
assert min(guard, invalid, ret, first_index) >= 0
assert guard < invalid < ret < first_index, "validate op before every per-op stats subscript"

submit = body(block, "void block_submit(")
guard = submit.find("block_op_stats_index(request->op,&op_index)")
subscript = submit.find("root->stats.submitted[op_index]")
assert min(guard, subscript) >= 0 and guard < subscript
assert "request->op<=BLOCK_OP_FLUSH ? request->op : 0" not in submit

report = body(block, "void block_report(")
assert "invalid_ops=%llu" in report and "s.invalid_ops" in report

runtime = body(tests, "static int tb_request_lifecycle(")
for phrase in (
    "invalid->op=0xffU",
    "invalid_status==-SE_INVAL",
    "after_invalid.invalid_ops==before_invalid.invalid_ops+1ULL",
    "after_invalid.submitted[BLOCK_OP_READ]==before_invalid.submitted[BLOCK_OP_READ]",
    "after_invalid.completed[BLOCK_OP_READ]==before_invalid.completed[BLOCK_OP_READ]",
    "ZEROOS: invalid block operation rejected without statistics corruption.",
):
    assert phrase in runtime, "missing runtime invalid-op assertion: " + phrase

assert "block-op-stats-test" in makefile
assert "tests/block_op_stats_test.c" in makefile
assert "block_op_stats_index(BLOCK_OP_STATS_COUNT,&index)!=0" in host_test
assert workflow.count("python3 tools/test_block_op_stats_bounds.py") == 1
assert workflow.index("python3 tools/test_block_op_stats_bounds.py") < workflow.index(
    "- name: Install build and QEMU tools"
)
milestone = "ZEROOS: invalid block operation rejected without statistics corruption."
assert milestones.count(milestone) == 1
print("Block invalid-operation statistics bounds regression: PASS")
