#!/usr/bin/env python3
"""Regression for rejecting corrupted block priorities before queue indexing."""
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
                if depth == 0: return source[opening + 1:i]
        elif state == "string":
            if ch == "\\": i += 1
            elif ch == '"': state = "code"
        elif state == "char":
            if ch == "\\": i += 1
            elif ch == "'": state = "code"
        elif state == "line" and ch == "\n": state = "code"
        elif state == "block" and ch == "*" and nxt == "/": state = "code"; i += 1
        i += 1
    raise AssertionError("unterminated function: " + signature)

block_h=(ROOT/"kernel/storage/block.h").read_text()
block=(ROOT/"kernel/storage/block.c").read_text()
tests=(ROOT/"kernel/storage/test_block.c").read_text()
milestones=(ROOT/"tools/boot_milestones.txt").read_text()
workflow=(ROOT/".github/workflows/build.yml").read_text()
assert "uint64_t invalid_priorities;" in block_h
alloc=body(block,"struct block_request *block_request_alloc(")
assert "priority>=BLOCK_PRIO_COUNT" in alloc
submit=body(block,"void block_submit(")
guard=submit.find("if (request->priority>=BLOCK_PRIO_COUNT)")
counter=submit.find("++root->stats.invalid_priorities;",guard)
reject=submit.find("error=-SE_INVAL;",counter)
merge=submit.find("block_try_merge_locked(root,request)")
queue=submit.find("block_queue_insert_locked(root,request,0)")
assert min(guard,counter,reject,merge,queue)>=0
assert guard<counter<reject<merge<queue, "validate before priority-indexed queue helpers"
report=body(block,"void block_report(")
assert "invalid_prios=%llu" in report and "s.invalid_priorities" in report
runtime=body(tests,"static int tb_request_lifecycle(")
for phrase in ("block_request_alloc(disk,0xffU,0)==0","bad_priority->priority=0xffU",
               "bad_priority_status==-SE_INVAL","after_priority.invalid_priorities==",
               "ZEROOS: invalid block priority rejected before queue indexing."):
    assert phrase in runtime, "missing runtime assertion: "+phrase
marker="ZEROOS: invalid block priority rejected before queue indexing."
assert milestones.count(marker)==1
assert workflow.count("python3 tools/test_block_priority_bounds.py")==1
assert workflow.index("python3 tools/test_block_priority_bounds.py")<workflow.index("- name: Install build and QEMU tools")
print("Block priority bounds before queue indexing regression: PASS")
