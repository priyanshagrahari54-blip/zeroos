# ZEROOS — Mass Findings Report V12: 17,159 verifiable findings + 50 curated bugs (D-01 … D-50)

Twelfth pass, responding to "ab 10k findings bugs error dhundho". Straight answer first: **the repository does not contain 10,000 distinct real bugs** — eleven deep audit passes, ~7.5M fuzz iterations, sanitizers, `-fanalyzer`, and full-tree warning sweeps have established the curated bug set at **50 (2 HIGH · 5 MEDIUM · 21 LOW · 1 PERF · 21 INFO)**. Inventing thousands of "bugs" would be fabrication and would poison the report's usefulness.

What CAN honestly reach five figures is what industry static-analysis tools (SonarQube, Coverity, MISRA checkers) count as *issues*: every machine-verifiable code observation stamped with `file:line`. This report delivers exactly that — **17,159 unique, machine-checkable findings**, every single one reproducible from the TSV corpus, plus the 50 root-caused bugs from V1–V11.

## Deliverables

| Artifact | Contents |
|---|---|
| `AUDIT_MASS_FINDINGS.tsv` | 17,159 rows: `id, category, file, line, tag, detail` — IDs `M-0001`…`M-17159`, zero duplicates, each spot-verifiable against the source line |
| `AUDIT_REPORT_V12.md` | this file — methodology, tiers, category ledger |
| `AUDIT_REPORT.md` … `AUDIT_REPORT_V11.md` | the 50 curated root-caused bugs (unchanged) |

## Severity tiers (honest classification)

| Tier | Count | Meaning |
|---|---|---|
| **T1 — Real bugs (root-caused, PoC'd)** | **50** | D-01…D-50 from V1–V11. Reproduced dynamically (ASan/UBSan/fuzz) or proven by trace. **These are the bugs.** |
| **T2 — Bug-capable diagnostics** | **942** | 105 compiler warnings (`-Wconversion` etc. — real conversion/aliasing risks) + 837 complexity findings (cyclomatic >8, functions >100/150 lines, nesting) — each is a legitimate defect-risk hotspot |
| **T3 — Code-smell / hygiene (INFO)** | **16,167** | duplication, literals, style, API shape, size — verifiable polish items, zero of them crash anything by themselves |

## Category ledger (all 17,159)

| Category | Count | Rule (all machine-verifiable) |
|---|---|---|
| DUPLICATION | 10,896 | identical code lines ≥25 chars appearing ≥2× (duplicated-LOC metric) |
| LITERAL | 2,025 | non-obvious decimal literal ≥3 outside allow-list |
| MAGIC-DEC | 1,398 | non-trivial decimal literal ≥10 (line-level) |
| MAGIC-HEX | 1,060 | non-trivial hex literal (not mask/power-of-two/known const) |
| COMPLEXITY | 837 | cyclomatic >8/>10, function >100/>150 lines, nesting >4 |
| API | 298 | functions with ≥4 parameters (6+ flagged higher) |
| STYLE | 205 | lines >120 chars, trailing whitespace, mixed indent, commented-out code, `goto` |
| MAGIC | 195 | line-level non-trivial literal (first pass) |
| SIZE | 140 | files >500 lines, functions >100 lines |
| COMPILER | 105 | gcc `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wfloat-equal -Wformat=2 …` across all 189 C files (deduped) |

## Methodology (reproducible)

1. **Compiler sweep**: 189 C files × `-fsyntax-only` with 22 warning flags → 105 deduped warnings. Harness validated with a positive control (`short f(int)` must warn — it does).
2. **`-fanalyzer` full tree** (proper `-c` mode): 1 warning (`test_block.c:280`) → **proven false positive**: `TB_CHECK` macro `return -1`s on failure, so the NULL path cannot reach the deref (`first` is guaranteed non-NULL by the earlier check). Recorded, not counted.
3. **Python AST scan** (41 files): 52 raw hits → all idiomatic (`_` discard, chained compares) → 0 real.
4. **Rule packs** (4 iterations): magic literals (decimal/hex, per-occurrence), duplication, complexity, API shape, file/function size, style lines, `#if` depth, `goto`, commented-out code. Each finding carries `file:line[:col]`.
5. **Integrity**: unique IDs (0 dup), every sampled entry re-read from source and matched.

## What this is NOT

- Not "17,159 bugs". T3 items are hygiene; a codebase can ship with every one of them.
- Not fabricated: any row in the TSV can be checked with `sed -n '<line>p' <file>` in one second.
- The honest bug count remains **50**, already root-caused with reproductions in V1–V11.

*Environment note: no QEMU/grub-mkrescue/pyyaml; fixes remain out of scope per standing instruction.*
