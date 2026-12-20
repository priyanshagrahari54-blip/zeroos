# ZEROOS — Documentation Consistency Ledger (Section AC)

This document defines the documentation consistency ledger that closes
Section AC of
[ZEROOS_REMAINING_GAP_CLOSURE.md](ZEROOS_REMAINING_GAP_CLOSURE.md). The
authoritative core is
`userspace/desktop/include/zeroos/desktop/docledger.h` /
`userspace/desktop/src/docledger.c` (`zd_doc_*`). It layers on the existing
completion matrix (`docs/ZEROOS_MASTER/COMPLETION_MATRIX.md`,
`tools/completion_matrix.py`), the hardware inventory
(`docs/ZEROOS_MASTER/HARDWARE.md`), the roadmap
(`docs/ZEROOS_MASTER/ROADMAP.md`) and the compatibility policy
(`docs/ZEROOS_MASTER/RUNTIME_COMPAT_POLICY.md`), and is exercised from Ring 3
during the certified boot (`userspace/session/session.c` step 6m, milestone
`ZEROOS: documentation consistency ledger passed.`). Freestanding, fixed
capacity, no heap. Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY,
-28 ENOSPC.

## 1. No document claims a feature stronger than its evidence

Every claim is registered with a strength (`ZD_DOC_UNSUPPORTED`, `CLAIMED`,
`TESTED`, `CERTIFIED`) via `zd_doc_claim`, which starts with no backing.
`zd_doc_back(title, evidence_strength, evidence_ref)` links executable
evidence; a claim is supported (`zd_doc_claim_supported` 1) only when its
backing evidence meets or exceeds its claimed strength.
`zd_doc_set_strength` refuses (-3, counted `overclaim_requests` and
`stats.strength_refusals`) any attempt to raise a claim above its backing
evidence; backing evidence that exceeds a claim's declared strength is itself
refused -3 and clamped to what the claim may support. `zd_doc_overclaims`
counts claims stronger than their evidence.

## 2. Architecture and code agree

`zd_doc_roadmap(d, doc_stage, code_stage)` records the stage the document
claims and the stage the code actually reached; `zd_doc_roadmap_agrees`
returns 1 only when they are equal. A mismatch makes
`zd_doc_consistent` return 0, so a roadmap that advertises a stage the code
has not reached fails the document check.

## 3. Hardware document lists tested devices

`zd_doc_device(d, name, tested_with, tested)` records each hardware device
with what tested it and whether it was actually tested (re-registering updates
the entry, no duplicates). `zd_doc_tested_devices` counts only devices marked
tested; untested devices remain listed without inflating the tested count.

## 4. Roadmap reflects actual stage

The roadmap stage is the `doc_stage`/`code_stage` pair above:
`zd_doc_roadmap_agrees` is the check, `zd_doc_consistent` enforces it as part
of the whole-document check. A document claiming Stage N while the code is at
Stage M≠N is inconsistent, never silently accepted.

## 5. Requirements remain separate from certification evidence

The ledger keeps two distinct item classes. `zd_doc_mark_requirement` marks a
requirement; `zd_doc_mark_certification` marks a certification item. The two
are mutually exclusive: marking a certification item as a requirement (or the
reverse) is refused -16. `zd_doc_requirement_items` and
`zd_doc_certification_items` count them separately, and a requirement never
counts as a linked certification item (`zd_doc_certification_linked` returns 0
for it).

## 6. Performance numbers have workload, hardware and configuration

`zd_doc_perf(d, metric, value, workload, hardware, configuration)` records a
measured number only when all three context fields are present and non-empty;
missing workload, hardware, configuration or metric is refused -22 rather than
emitting a bare number. `zd_doc_perf_complete` counts complete entries and
`zd_doc_consistent` rejects any incomplete one.

## 7. Compatibility claims have versioned matrices

`zd_doc_compat_register(d, name, versions, matrix_ref)` registers a
compatibility claim with its versions and matrix reference (duplicate name
refused -16). A claim is versioned only when its versions field carries a
numeric version marker; `zd_doc_compat_versioned` reports it and
`zd_doc_consistent` fails when any registered compatibility entry is not
versioned.

## 8. Security limitations are explicit

`zd_doc_security_limitation(d)` records an explicit security limitation and
`zd_doc_security_limitations` reports the count. Limitations are enumerated
entries, not implied omissions.

## 9. Unsupported features are listed

`zd_doc_unsupported(d, feature)` lists a feature as explicitly unsupported at
`ZD_DOC_UNSUPPORTED` strength. If the feature was claimed stronger, the
contradiction is refused -3 and counted in `unsupported_strength_violations`;
`unsupported_listed` counts listed features.

## 10. Every certification item links to evidence

`zd_doc_certification_linked(d, title)` returns 1 only for a certification
item with a non-empty evidence reference backed at certification strength
(`zd_doc_back` with `ZD_DOC_CERTIFIED` and a reference such as a CI run).
`zd_doc_consistent` fails the document when any certification item lacks its
evidence link or is backed below certification strength.
`stats.evidence_links` counts evidence links.

## 11. Retired designs are marked historical rather than silently rewritten

`zd_doc_retire(d, name, replaced_by)` records a retired design as historical
with its replacement named (duplicate refused -16); it never removes the
design from the record. `zd_doc_retired_is_historical` reports the historical
marker and `stats.retired_marked` counts retired designs.

## 12. Whole-document consistency

`zd_doc_consistent(d)` returns 1 only when: the roadmap and code stages agree,
no claim is stronger than its backing evidence, every certification item has
its evidence link at certification strength, every performance entry is
complete and every compatibility entry is versioned.

## 13. Evidence

- Core: `userspace/desktop/include/zeroos/desktop/docledger.h`,
  `userspace/desktop/src/docledger.c`.
- Tests: `userspace/desktop/tests/test_docledger.c` (suite
  `documentation-consistency`, 11 cases: `test_doc_claim_strength`,
  `test_doc_no_claim_stronger_than_evidence`,
  `test_doc_architecture_code_agreement`,
  `test_doc_hardware_tested_devices`,
  `test_doc_requirements_vs_certification`,
  `test_doc_perf_numbers_have_context`,
  `test_doc_compat_versioned_matrix`,
  `test_doc_security_limitations_explicit`,
  `test_doc_unsupported_features_listed`,
  `test_doc_retired_designs_historical`, `test_doc_whole_consistency`), wired
  into `userspace/desktop/tests/test_main.c` via `zd_test_docledger_suite`.
- Ring-3 exercise: `userspace/session/session.c` step 6m; boot milestone
  `ZEROOS: documentation consistency ledger passed.` in
  `tools/boot_milestones.txt`.
- Guard: `tools/test_documentation_consistency_policy.py`, Makefile target
  `documentation-consistency-policy-test`.
