#!/usr/bin/env python3
"""Source-contract regression for safe block_add_partition() argument handling."""
from pathlib import Path

source = Path("kernel/storage/block.c").read_text()
start = source.index("int block_add_partition(")
end = source.index("/* ---------------------------------------------------------------- pool */", start)
fn = source[start:end]

checks = 0
def require(condition, message):
    global checks
    checks += 1
    if not condition:
        raise SystemExit("FAIL: " + message)

clear_out = fn.find("if (out)\n        *out=0;")
validate = fn.find("!type_guid || !unique_guid")
allocate = fn.find("block_device_alloc()")
copy_type = fn.find("memcpy(part->type_guid,type_guid,16)")
copy_unique = fn.find("memcpy(part->guid,unique_guid,16)")
require(clear_out >= 0 and clear_out < validate, "out pointer cleared before validation")
require(validate >= 0 and validate < allocate, "both GUID pointers checked before allocation")
require(allocate >= 0 and allocate < copy_type < copy_unique, "GUID copies occur only after validation/allocation")
require("block_count()==devices_before" in Path("kernel/storage/test_gpt.c").read_text(), "runtime test checks allocation did not advance device table")
require("block partition GUID pointers rejected before allocation" in Path("tools/boot_milestones.txt").read_text(), "guest milestone is required")
print(f"partition-guid-source: {checks} checks, 0 failures")
