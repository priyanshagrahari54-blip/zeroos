#!/usr/bin/env python3
"""Regression: partition API validates nullable GUID inputs before allocation/copy."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
block = (ROOT / "kernel/storage/block.c").read_text()
gpt = (ROOT / "kernel/storage/test_gpt.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()

def body(source: str, signature: str) -> str:
    start = source.find(signature)
    assert start >= 0, f"missing function: {signature}"
    brace = source.find("{", start)
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1:i]
    raise AssertionError(f"unterminated function: {signature}")

partition = body(block, "int block_add_partition(")
clear_out = partition.find("if (out)\n        *out=0;")
null_guard = partition.find("!type_guid || !unique_guid")
alloc = partition.find("block_device_alloc()")
copy_type = partition.find("memcpy(part->type_guid,type_guid,16)")
copy_unique = partition.find("memcpy(part->guid,unique_guid,16)")
assert clear_out >= 0 and clear_out < null_guard, "clear optional output before validation"
assert null_guard >= 0 and alloc > null_guard, "null GUIDs must reject before allocation"
assert copy_type > null_guard and copy_unique > null_guard, "guard must precede GUID dereferences"

runtime = body(gpt, "int storage_selftest_gpt(")
for phrase in (
    "block_add_partition(disk,99,2048,64,0,good[0].type",
    "block_add_partition(disk,99,2048,64,good[0].type,0",
    "&& !invalid_part",
    "ZEROOS: partition API rejects null GUIDs and clears output.",
):
    assert phrase in runtime, f"missing guest regression: {phrase}"
marker = "ZEROOS: partition API rejects null GUIDs and clears output."
assert milestones.count(marker) == 1, "milestone must be unique"
step = "python3 tools/test_block_partition_args.py"
assert workflow.count(step) == 1, "test must be wired into Build exactly once"
print("Block partition API argument guards regression: PASS")
