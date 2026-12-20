#!/usr/bin/env python3
"""Guard for Section H crash-dump / panic-forensics evidence."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
    opening = source.index("{", start)
    depth, i = 0, opening
    while i < len(source):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: " + signature)


src = (ROOT / "userspace/desktop/src/crashreport.c").read_text()
hdr = (ROOT / "userspace/desktop/include/zeroos/desktop/crashreport.h").read_text()
session = (ROOT / "userspace/session/session.c").read_text()
test = (ROOT / "userspace/desktop/tests/test_crashreport.c").read_text()
test_main = (ROOT / "userspace/desktop/tests/test_main.c").read_text()
milestones = (ROOT / "tools/boot_milestones.txt").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/CRASH_DUMP_FORENSICS_POLICY.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()

code = body(src, "const char *zd_cr_reason_code(")
check("ZCR-PAGE-FAULT" in code and "ZCR-ALLOCATOR-CORRUPTION" in code and
      "ZCR-UNKNOWN" in code,
      "panic reason codes are enumerated and stable")
collect = body(src, "int zd_cr_collect(")
check("d->cpu = f->cpu" in collect and "d->task_id = task_id" in collect and
      "d->process_id = process_id" in collect,
      "dump includes CPU, task and process identifiers")
regs = body(src, "int zd_cr_set_registers(")
check("d->registers[2] = frame_pointer" in regs and
      "d->lock_depth = lock_depth" in regs,
      "dump includes register state and lock depth")
stack = body(src, "int zd_cr_set_stack(")
check("if (!valid)" in stack and "d->stack_frames = 0" in stack,
      "stack trace recorded only where valid")
sched = body(src, "int zd_cr_set_scheduler(")
check("scheduler_runnable" in sched and "scheduler_current" in sched,
      "dump includes scheduler state")
alloc = body(src, "int zd_cr_set_allocator(")
check("allocator_free_bytes" in alloc and "allocator_corrupt" in alloc,
      "dump includes allocator state")
fctx = body(src, "int zd_cr_fault_record(")
check("instruction_pointer" in fctx and "timestamp_ns" in fctx,
      "recent fault context is recorded")
valid = body(src, "int zd_cr_validate(")
check("d->magic != ZD_CR_MAGIC" in valid and
      "d->register_count > ZD_CR_REG_CAP" in valid and
      "d->stack_frames > ZD_CR_STACK_FRAMES" in valid,
      "crash data is validated before parsing")
parse = body(src, "int zd_cr_parse(")
check("zd_cr_validate(&d)" in parse and "parse_failures" in parse,
      "parse refuses malformed data and counts failures")
persist = body(src, "int zd_cr_persist(")
check("ZD_CR_RATE_WINDOW_NS" in persist and "rate_limited" in persist,
      "repeated crash persistence is rate-limited")
redact = body(src, "int zd_cr_redact(")
check("cr_redact_text" in redact and "redactions" in redact,
      "sensitive data is redacted")
purge = body(src, "uint32_t zd_cr_purge_expired(")
check("retention_ns" in purge and "stats.expired" in purge,
      "crash-dump retention expires old dumps")
lockp = body(src, "int zd_cr_panic_with_locks(")
check("irq_depth" in lockp and "lock_depth" in lockp,
      "panic with locks/interrupts held preserves depths")
allcp = body(src, "int zd_cr_panic_allocator_corruption(")
check("zd_cr_set_allocator(cr, 0, 0, 0, 1)" in allcp,
      "panic after allocator corruption flags the allocator state")
mcpu = body(src, "int zd_cr_panic_multicpu(")
check("cpu_a == cpu_b" in mcpu and "multicpu_tests" in mcpu,
      "panic from multiple CPUs records both CPUs")

for sym in ["zd_cr_init", "zd_cr_reason_code", "zd_cr_reason_text",
            "zd_cr_fault_record", "zd_cr_collect", "zd_cr_set_registers",
            "zd_cr_set_stack", "zd_cr_set_scheduler", "zd_cr_set_allocator",
            "zd_cr_set_context", "zd_cr_set_retention", "zd_cr_validate",
            "zd_cr_parse", "zd_cr_serialize", "zd_cr_persist",
            "zd_cr_purge_expired", "zd_cr_redact", "zd_cr_panic_with_locks",
            "zd_cr_panic_allocator_corruption", "zd_cr_panic_multicpu"]:
    check(sym in hdr, "public contract declares " + sym)

cases = ["test_cr_panic_reason_codes", "test_cr_cpu_task_process_ids",
         "test_cr_register_state", "test_cr_stack_trace_where_valid",
         "test_cr_scheduler_state", "test_cr_allocator_state",
         "test_cr_recent_fault_context", "test_cr_validate_before_parse",
         "test_cr_rate_limited_persistence", "test_cr_sensitive_data_redaction",
         "test_cr_dump_retention", "test_cr_panic_with_locks_held",
         "test_cr_panic_from_multiple_cpus"]
for c in cases:
    check(("static void %s(void)" % c) in test and ("ZD_RUN(%s)" % c) in test,
          "test case present and registered: " + c)
check("zd_test_crashreport_suite" in test and
      "zd_test_crashreport_suite" in test_main,
      "crash-report suite is wired into the desktop test runner")
check("ZEROOS: crash dumps and panic forensics policy passed." in session,
      "Ring-3 session exercises the Section H policy")
check("ZEROOS: crash dumps and panic forensics policy passed.\n" in milestones,
      "boot milestone listed")
check("userspace/desktop/src/crashreport.c" in makefile and
      "crash-dump-policy-test:" in makefile,
      "makefile builds the core and exposes crash-dump-policy-test")
check("python3 tools/test_crash_dump_policy.py" in workflow,
      "CI runs the Section H guard")
for path in ["userspace/desktop/include/zeroos/desktop/crashreport.h",
             "userspace/desktop/src/crashreport.c",
             "userspace/desktop/tests/test_crashreport.c",
             "userspace/session/session.c",
             "tools/test_crash_dump_policy.py"]:
    check(path in doc, "doc references " + path)
section_h = gap.split("## H. CRASH DUMPS / PANIC FORENSICS")[1].split("## I.")[0]
check(section_h.count("- [x]") == 14 and "- [ ]" not in section_h,
      "all 14 Section H ledger bullets are ticked")

if failures:
    print("crash-dump-policy-test: FAIL (%d)" % len(failures))
    raise SystemExit(1)
print("crash-dump-policy-test: PASS")
