# ZEROOS — Crash Dumps and Panic Forensics Policy (Section H)

This document defines the crash-dump and panic-forensics policy that closes
Section H of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/crashreport.h` /
`userspace/desktop/src/crashreport.c` (`zd_cr_*`). It layers on the gap ledger
(`docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md`), the desktop
reliability policy (`docs/ZEROOS_MASTER/DESKTOP_RELIABILITY.md`), the privacy
redaction model (`docs/ZEROOS_MASTER/PRIVACY_POLICY.md`) and the boot
exercise
(`userspace/session/session.c` step 6p, milestone
`ZEROOS: crash dumps and panic forensics policy passed.`). Freestanding,
fixed capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM,
-16 EBUSY, -28 ENOSPC.

## 1. Panic reason codes

`zd_cr_init` sets up the forensics state (redaction on by default). Every
panic carries an enumerated reason (`zd_cr_reason`: page fault, general
protection, invalid opcode, double fault, triple fault, allocator corruption,
lock violation, watchdog, explicit panic) with a stable machine code
(`ZCR-…`, `zd_cr_reason_code`) and a human text (`zd_cr_reason_text`). An
unknown reason is refused -22 when recorded or collected.

## 2. CPU, task and process identifiers

`zd_cr_collect(in, fault, task_id, process_id, context)` populates the dump's
`cpu` (from the fault record), `task_id` and `process_id`. `zd_cr_fault_record`
records the panicking CPU id and instruction pointer of a fault.

## 3. Register state

`zd_cr_set_registers(in, frame_pointer, irq_depth, lock_depth)` records the
fault address and instruction pointer (from the fault) plus the frame pointer,
and the number of interrupts/locks held at panic time.

## 4. Stack trace where valid

`zd_cr_set_stack(in, frames, count, valid)` records up to
`ZD_CR_STACK_FRAMES` return addresses when the stack is valid. When the stack
is not valid (`valid == 0`) the trace is omitted (`stack_valid == 0`,
`stack_frames == 0`) rather than fabricating a bogus trace; an out-of-range
count is refused -22.

## 5. Scheduler state

`zd_cr_set_scheduler(in, runnable, current_task)` records how many tasks were
runnable and which task was current at panic time.

## 6. Memory allocator state

`zd_cr_set_allocator(in, free_bytes, used_bytes, fragments, corrupt)` records
the allocator's free/used bytes, fragmentation count and whether the metadata
was already suspected corrupt.

## 7. Recent fault context

`zd_cr_fault_record` keeps the recent fault ring (up to `ZD_CR_MAX_FAULTS`
entries) with sequence, reason, fault address, instruction pointer, timestamp,
CPU and held-lock/irq depths. `zd_cr_set_context(in, context)` records the
recent free-form fault context in the dump.

## 8. Validate crash data before parsing

`zd_cr_validate(dump)` checks the magic (`ZD_CR_MAGIC`), version, that the
reason code is a known code, that register count and stack frame count are
within bounds and that the fault context is NUL-terminated within its bound.
`zd_cr_parse(in, blob, len, out)` validates the serialized record produced by
`zd_cr_serialize` before trusting any field; malformed or truncated data is
refused -22 and counted in `stats.parse_failures`/`stats.dumps_rejected`.

## 9. Rate-limit repeated crash persistence

`zd_cr_persist(in, dump_index, now_ns)` persists a dump, but at most
`ZD_CR_RATE_MAX` persistences per `ZD_CR_RATE_WINDOW_NS` window are allowed.
Requests beyond the budget inside one window are refused -16 and counted in
`stats.rate_limited`, so a crash loop cannot fill the crash store.
`zd_cr_persisted` and `zd_cr_dump_count` report the stored set.

## 10. Sensitive-data redaction

`zd_cr_redact(in, dump_index)` rewrites `key=value` secrets in the fault
context and raw excerpt to `key=***` (keys: password, token, secret, api_key,
cookie, key; case-insensitive) and counts `stats.redactions`. Redaction is on
by default (`zd_cr_redaction_active` returns 1). A dump that must stay raw is
refused -3 when redaction is disabled by policy.

## 11. Crash-dump retention

Each dump has a retention window (default `ZD_CR_DEFAULT_RETENTION_NS`, 30
days, set by `zd_cr_set_retention`; zero is refused -22).
`zd_cr_purge_expired(in, now_ns)` removes every dump whose retention window has
elapsed and counts `stats.expired`. When the store is full at collect time the
oldest slot is recycled rather than refusing a fresh dump.

## 12. Panic while locks and interrupts are held

`zd_cr_panic_with_locks(in, lock_depth, irq_depth, now_ns)` records a panic
that occurred inside a critical section: the lock/irq depths are stored in the
dump so forensics can tell the panic happened with locks or interrupts held.
Covered by `test_cr_panic_with_locks_held`.

## 13. Panic after allocator corruption

`zd_cr_panic_allocator_corruption(in, now_ns)` records an allocator-corruption
panic and flags the dump's allocator state as corrupt, so the recorded
allocator numbers are explicitly marked untrustworthy. Covered by
`test_cr_allocator_state`.

## 14. Panic from multiple CPUs

`zd_cr_panic_multicpu(in, cpu_a, cpu_b, now_ns)` records both panicking CPUs'
faults, produces a dump preserving the panicking CPU, and counts the scenario
(`zd_cr_multicpu_count`); passing the same CPU twice is refused -22. Covered by
`test_cr_panic_from_multiple_cpus`.

## 15. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/crashreport.h`,
  `userspace/desktop/src/crashreport.c`.
- Tests: `userspace/desktop/tests/test_crashreport.c` (13 cases, suite
  `crash-dump-forensics-policy`: `test_cr_panic_reason_codes`,
  `test_cr_cpu_task_process_ids`, `test_cr_register_state`,
  `test_cr_stack_trace_where_valid`, `test_cr_scheduler_state`,
  `test_cr_allocator_state`, `test_cr_recent_fault_context`,
  `test_cr_validate_before_parse`, `test_cr_rate_limited_persistence`,
  `test_cr_sensitive_data_redaction`, `test_cr_dump_retention`,
  `test_cr_panic_with_locks_held`, `test_cr_panic_from_multiple_cpus`),
  wired into `userspace/desktop/tests/test_main.c` via
  `zd_test_crashreport_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6p; boot milestone
  `ZEROOS: crash dumps and panic forensics policy passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_crash_dump_policy.py`, Makefile target
  `crash-dump-policy-test`.
