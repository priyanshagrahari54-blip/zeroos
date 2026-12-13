#!/usr/bin/env python3
"""Guard GPT unique partition GUID validation and guest regression wiring."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
gpt = (root / "kernel/storage/gpt.c").read_text()
header = (root / "kernel/storage/gpt.h").read_text()
runtime = (root / "kernel/storage/test_gpt.c").read_text()
milestones = (root / "tools/boot_milestones.txt").read_text()
workflow = (root / ".github/workflows/build.yml").read_text()

assert "GPT_ERR_UNIQUE_GUID=15" in header
assert "GPT_ERR_DISK_GUID=16" in header
assert "error>GPT_ERR_DISK_GUID" in gpt
assert "gpt_guid_zero(e+16)" in gpt
assert "gpt_guid_zero(header+56)" in gpt
assert "gpt_guid_equal(result->partitions[j].unique_guid,e+16)" in gpt
parse = gpt.index("static int gpt_parse_entries")
assert gpt.index("gpt_guid_zero(e+16)", parse) < gpt.index("p->unique_guid", parse)
for phrase in (
    "zero partition unique GUID rejected in both copies",
    "duplicate partition unique GUID rejected in both copies",
    "ZEROOS: GPT rejects zero and duplicate partition unique GUIDs.",
    "zero disk GUID rejected in both copies",
    "ZEROOS: GPT rejects zero disk GUID in both copies.",
):
    assert phrase in runtime, f"missing GPT runtime regression: {phrase}"
marker = "ZEROOS: GPT rejects zero and duplicate partition unique GUIDs."
assert milestones.count(marker) == 1, "GPT GUID milestone must be unique"
assert workflow.count("python3 tools/test_gpt_unique_guid.py") == 1
print("GPT disk/partition GUID integrity regression wiring: PASS")
