# ZEROOS — Test Infrastructure Policy (Section AA)

This document defines the test infrastructure policy that closes Section AA of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/testmeta.h` /
`userspace/desktop/src/testmeta.c` (`zd_tm_*`). It layers on the existing
desktop test harness
(`userspace/desktop/tests/test_harness.h`), the deterministic fuzz suite
(`userspace/desktop/tests/test_parser_fuzz.c`) and the boot harness
(`tools/boot_test.sh`), and is exercised from Ring 3 during the certified boot
(`userspace/session/session.c` step 6k, milestone
`ZEROOS: test infrastructure policy passed.`). Freestanding, fixed capacity,
no heap. Error codes are the negative syscall errno subset: -22 EINVAL, -2
ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.

## 1. Unique test identifiers

`zd_tm_define(t, id)` registers a test identifier, bounded by
`ZD_TM_ID_CAP`. A duplicate identifier is refused -16 and counted in
`stats.duplicate_ids`; empty/null or overlong identifiers are refused -22; an
exhausted table returns -28 and never overwrites an existing test.

## 2. Declared prerequisites

`zd_tm_set_prereqs(t, id, prereqs)` declares the prerequisites a test needs
to run (for example `nic=up,link` or `qemu,iso`). Empty, null or overlong
strings are refused -22; unknown ids -2. A test with no prerequisites declared
is incomplete (`zd_tm_complete` returns 0, `zd_tm_incomplete_count` counts
it).

## 3. Declared expected output

`zd_tm_set_expected(t, id, expected)` declares the expected output a test
asserts. Empty, null or overlong strings are refused -22; unknown ids -2.
Missing expected output leaves the test incomplete.

## 4. Declared timeout

`zd_tm_set_timeout(t, id, timeout_ms)` declares the test timeout in
milliseconds. Zero and values above `ZD_TM_MAX_TIMEOUT_MS` (one day) are
refused -22; unknown ids -2. The timeout is part of the metadata required for
a test to be complete and is emitted in the machine-readable result.

## 5. Machine-readable result

`zd_tm_emit(t, id, outcome, duration_ms, infra_fault, out, out_cap)` records
the outcome in the test and, when `out` is supplied, emits a single-line JSON
record with a deterministic field order: `id`, `outcome`, `duration_ms`,
`timeout_ms`, `seed`, `quarantined`. The same emission yields byte-identical
text. Invalid outcomes are refused -22, unknown ids -2, and a too-small output
buffer -28 rather than a truncated record. Counted in `stats.results_emitted`.
Outcome names (`zd_tm_outcome_name`) are stable: `pass`, `product_fail`,
`infra_fail`, `skip`.

## 6. Infrastructure failure versus product failure

`zd_tm_emit` maintains the two failure classes separately: a failing test with
`infra_fault` set is classified `ZD_TM_INFRA_FAIL` and counted in
`stats.infra_failures`, while a product failure is counted in
`stats.product_failures`. An explicit `ZD_TM_INFRA_FAIL` stays
`infra_fail`; a pass or skip is never reclassified by the fault flag. The two
counters are independent so a harness or host fault never masquerades as a
product defect.

## 7. QEMU command line recording

`zd_tm_record_qemu(t, id, cmdline)` records the exact QEMU command line a
QEMU test was run with (marked `is_qemu`, `qemu_recorded`);
`zd_tm_qemu_cmdline` returns it. A QEMU test without a recorded command line
cannot certify. Empty or overlong command lines are refused -22 and unknown
ids -2.

## 8. Hardware identity and configuration recording

`zd_tm_record_hardware(t, identity)` records the machine identity and
configuration once (bounded); `zd_tm_hardware_identity` returns it.
`zd_tm_attach_hardware(t, id)` attaches that identity to a hardware test and
refuses -3 when no identity was recorded first. A hardware test without a
recorded identity cannot certify. Empty or overlong identities are refused
-22.

## 9. Fuzzers retain minimized crashing inputs

`zd_tm_fuzz_record_crash(t, input, len, seed, predicate, context)` retains a
crashing input only when the predicate reproduces the crash; it delta-debugs
the input (removes trailing bytes while the crash still reproduces) and
stores the minimized input, with the original length, the minimized length,
the `minimized` flag and the seed that produced it. Each retained crash is
readable with `zd_tm_crash(index)`; `zd_tm_crash_count` reports the count;
capacity is bounded by `ZD_TM_MAX_CRASHES` (-28). Non-crashing inputs, null
predicates and empty inputs are refused -22. Counted in
`stats.crashes_retained`.

## 10. Regression corpus is versioned

`zd_tm_corpus_register(t, name, version, entries)` registers a regression
corpus with an explicit version and entry count; duplicate registration is
refused -16. `zd_tm_corpus_bump(t, name, add_entries)` increments the version
and entry count (zero additions refused -22); `zd_tm_corpus_version` reads the
current version. Corpora are independent, and re-registration never silently
overwrites the version.

## 11. Randomized tests record seeds

`zd_tm_set_seed(t, id, seed)` records the seed a randomized test ran with and
marks it declared; `zd_tm_seed` reads it (0 for unknown ids). The seed is part
of the declared metadata and appears in the machine-readable result, so a
randomized failure can be replayed exactly.

## 12. Flaky tests are quarantined with an owner and issue

`zd_tm_quarantine(t, id, owner, issue)` requires both a non-empty owner and a
non-empty issue reference (-22 otherwise). A quarantined test's runs are
counted (`stats.quarantined_runs`) and a quarantined failure is still recorded
(`quarantined_failures`, outcome preserved), never silently ignored or turned
into a pass, and a quarantined test can never certify. `zd_tm_is_quarantined`,
`zd_tm_quarantine_owner`, `zd_tm_quarantine_issue` read the state;
`zd_tm_unquarantine` lifts it and clears owner and issue.

## 13. CI artifacts have a retention policy

`zd_tm_init` establishes a default retention policy (7 days);
`zd_tm_artifact_retention(t, days)` sets it explicitly (0 or > 3650 refused
-22) and `zd_tm_artifact_retention_days` reads it. `zd_tm_artifact_add` adds
an artifact that inherits the policy in force at creation (created tick,
retention days, size). `zd_tm_artifact_expired` reports expiry;
`zd_tm_artifact_purge_expired` removes expired artifacts and returns the count
purged. Changing the policy later does not retroactively shorten existing
artifacts.

## 14. Certification tests cannot be bypassed by a documentation-only flag

`zd_tm_certify(t, id, doc_only_flag)` returns 1 only when the test has
complete declared metadata (prerequisites, expected output, timeout), a
`PASS` outcome, is not quarantined, and — for QEMU/hardware tests — has its
command line or hardware identity recorded. A documentation-only flag never
satisfies the gate: the call is refused and counted in
`stats.certification_refusals`, and the gate falls through to the real
evidence checks. Unknown ids and any non-pass outcome (`PRODUCT_FAIL`,
`INFRA_FAIL`, `SKIP`) never certify.

## 15. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/testmeta.h`,
  `userspace/desktop/src/testmeta.c`.
- Tests: `userspace/desktop/tests/test_testmeta.c` (suite
  `test-infrastructure-policy`, 11 cases: `test_tm_unique_identifiers`,
  `test_tm_declared_metadata`, `test_tm_machine_readable_result`,
  `test_tm_infra_vs_product_failure`, `test_tm_qemu_command_recording`,
  `test_tm_hardware_identity_recording`,
  `test_tm_fuzzer_minimized_crash_retention`,
  `test_tm_regression_corpus_versioning`,
  `test_tm_quarantine_requires_owner_and_issue`, `test_tm_ci_artifact_retention`,
  `test_tm_certification_not_bypassable`), wired into
  `userspace/desktop/tests/test_main.c` via `zd_test_testmeta_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6k; boot milestone
  `ZEROOS: test infrastructure policy passed.` in `tools/boot_milestones.txt`.
- Guard: `tools/test_testmeta_policy.py`, Makefile target `testmeta-policy-test`.
