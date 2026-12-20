#!/usr/bin/env python3
"""Regression for the storage reliability policy core (gap-closure section M).

The classification/retry/degraded/flush-ordering decisions live in one pure
header (kernel/storage/block_health.h) used by both the host unit test and the
block layer. This script fails if the policy, its integration points, or the
evidence wiring drift apart.
"""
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


health_h = (ROOT / "kernel/storage/block_health.h").read_text()
block_h = (ROOT / "kernel/storage/block.h").read_text()
block = (ROOT / "kernel/storage/block.c").read_text()
tests = (ROOT / "kernel/storage/test_block.c").read_text()
fs_tests = (ROOT / "kernel/storage/test_fs.c").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
host_test = (ROOT / "tests/block_health_test.c").read_text()
cert = (ROOT / "tools/stage3_storage_cert.sh").read_text()
reliability = (ROOT / "tools/storage/reliability_test.py").read_text()

# --- policy core is pure and complete ------------------------------------
for phrase in (
    "enum block_health_state",
    "enum block_error_class",
    "BLOCK_HEALTH_DEGRADED",
    "BLOCK_ERR_TRANSIENT",
    "BLOCK_ERR_PERMANENT",
    "BLOCK_ERR_DEVICE_GONE",
    "BLOCK_ERR_REQUEST",
    "block_health_classify(",
    "block_health_op_retry_safe(",
    "block_health_retryable(",
    "block_health_on_error(",
    "block_health_on_flush_ok(",
    "block_health_on_state(",
    "block_health_flush_failure_fails_followers(",
    "block_health_flush_timeout(",
):
    assert phrase in health_h, "block_health.h missing policy element: " + phrase
for forbidden in ("kmutex_", "spin_lock", "klog(", "timer_ticks", "block_rw("):
    assert forbidden not in health_h, "block_health.h must stay pure (found %s)" % forbidden
assert "status == -SE_IO || status == -SE_TIMEDOUT" in health_h
assert "op == (uint32_t)BLOCK_OP_READ || op == (uint32_t)BLOCK_OP_WRITE" in health_h
assert "op == (uint32_t)BLOCK_OP_FLUSH && status < 0" in health_h

# --- block layer integration ---------------------------------------------
assert '#include "block_health.h"' in block_h
assert "uint32_t health;" in block_h
assert "uint32_t flush_timeout_ticks;" in block_h
assert "uint64_t media_errors;" in block_h
assert "uint64_t flush_errors;" in block_h
assert "uint64_t flush_timeouts;" in block_h
assert "uint64_t followers_failed;" in block_h
assert "uint64_t degraded_events;" in block_h
assert "uint32_t block_device_health(struct block_device *device);" in block_h

complete = body(block, "static int block_complete_internal(")
for phrase in (
    "block_health_classify(status,device->state)",
    "++device->stats.media_errors;",
    "block_health_on_error(device->health",
    "block_health_on_flush_ok(device->health)",
    "block_health_flush_failure_fails_followers(request->op,status)",
    "block_drain_queued_locked(device)",
    "++device->stats.followers_failed;",
    "block_health_retryable(request->op,request->priority,status,",
    "block_fail_list(device,followers,status);",
):
    assert phrase in complete, "block_complete_internal missing: " + phrase
assert complete.index("block_health_classify") < complete.index("block_health_retryable")
assert "status==-SE_IO || status==-SE_TIMEDOUT" not in complete, \
    "inline retry predicate must not return; use block_health_retryable"

set_state = body(block, "void block_device_set_state(")
assert "block_health_on_state(state)" in set_state

health = body(block, "uint32_t block_device_health(")
assert "root->health" in health

scan = body(block, "static void block_watchdog_scan(")
assert "block_health_flush_timeout(device->flush_timeout_ticks," in scan
assert "r->op==BLOCK_OP_FLUSH ? flush_timeout : device->timeout_ticks" in scan

report = body(block, "void block_report(")
for phrase in ("media_errors=%llu", "degraded=%llu", "flush_errors=%llu",
               "flush_timeouts=%llu", "followers_failed=%llu", "block_device_health(device)"):
    assert phrase in report, "block_report missing: " + phrase

reset = body(block, "int block_reset_device(")
assert "block_health_on_reset_ok(device->health)" in reset

# --- host + kernel tests -------------------------------------------------
assert "tests/block_health_test.c" in makefile
assert "block-health-test" in makefile
assert "block-health-test: %u checks, %u failures" in host_test
for phrase in (
    "block_health_classify(",
    "block_health_retryable(",
    "block_health_on_error(",
    "block_health_on_flush_ok(",
    "block_health_on_state(",
    "block_health_flush_failure_fails_followers(",
    "block_health_flush_timeout(",
):
    assert phrase in host_test, "host test missing: " + phrase

runtime = body(tests, "static int tb_health(")
for phrase in (
    "BLOCK_HEALTH_DEGRADED",
    "BLOCK_HEALTH_GONE",
    "BLOCK_HEALTH_FAILED",
    "health: flush failure reported",
    "health: follower fails with barrier error",
    "health: stalled flush times out",
    "health: flush never retried",
    "health: disappearance -> GONE",
    "health: clean flush clears DEGRADED",
    "ZEROOS: storage block reliability health/degraded/flush-ordering passed.",
):
    assert phrase in runtime, "tb_health missing: " + phrase

for func, label in (
    ("static int tf_fragmented(", "fragmentation"),
    ("static int tf_sparse(", "sparse"),
    ("static int tf_metadata_exhaustion(", "metadata exhaust"),
    ("static int tf_many_entries(", "many entries"),
    ("static int tf_device_health(", "device health"),
):
    assert func in fs_tests, "test_fs.c missing " + label
for marker in (
    "ZEROOS: storage fragmentation workload:",
    "ZEROOS: storage sparse file:",
    "ZEROOS: storage metadata exhaustion:",
    "ZEROOS: storage directory scale:",
    "ZEROOS: storage device health:",
):
    assert marker in fs_tests, "test_fs.c missing marker: " + marker
    assert marker in cert, "stage3 cert missing marker: " + marker

# --- evidence wiring -----------------------------------------------------
assert milestones.count("ZEROOS: storage block reliability health/degraded/flush-ordering passed.") == 1
for kw in ("storage fragmentation workload:", "storage sparse file: 2 MiB hole",
           "storage metadata exhaustion:", "storage directory scale:",
           "storage device health: degraded served I/O", "block health "):
    assert kw in milestones, "boot milestone missing: " + kw
assert workflow.count("python3 tools/test_block_reliability_policy.py") == 1
assert workflow.index("python3 tools/test_block_reliability_policy.py") < workflow.index(
    "- name: Install build and QEMU tools")
assert "reliability_test.py" in cert
for case in ("case_data_exhaustion", "case_metadata_exhaustion", "case_fragmentation",
             "case_many_entries", "case_large_file", "case_sparse", "case_million_entries"):
    assert case in reliability, "host reliability suite missing: " + case

print("Block storage reliability policy regression: PASS")
