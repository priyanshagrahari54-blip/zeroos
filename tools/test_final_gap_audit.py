#!/usr/bin/env python3
"""Guard the Section AG final-gap audit evidence.

Fails when:
  * the audit reports a finding that no allow-list entry justifies (or a
    stale allow-list entry that no longer matches the source);
  * docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md is stale relative to
    `tools/final_gap_audit.py --write`;
  * the closure ledger's AG section lost its generated audit block or one of
    the 17 checked bullets;
  * the audit itself regresses (a category yields no data at all);
  * the build or CI no longer runs this gate.
"""
import importlib.util
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/final_gap_audit.py"
LEDGER = ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md"
MAKEFILE = ROOT / "Makefile"
WORKFLOW = ROOT / ".github/workflows/build.yml"


def fail(message):
    print(f"test_final_gap_audit: FAIL: {message}")
    sys.exit(1)


def main():
    result = subprocess.run([sys.executable, str(TOOL)], cwd=ROOT,
                            capture_output=True, text=True)
    if result.returncode != 0:
        fail("final_gap_audit failed:\n" + result.stderr)

    spec = importlib.util.spec_from_file_location("final_gap_audit", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    # Every category must have produced data: a scanner that silently stopped
    # matching (a renamed API, a broken regex) must not look like a clean tree.
    results = module.audit()
    minimums = {
        "placeholders": ("tokens", None),
        "empty-paths": ("functions_scanned", 100),
        "ignored-returns": ("declared", 100),
        "user-lengths": ("sites", 10),
        "unchecked-allocations": ("sites", 10),
        "missing-cleanup": ("functions_with_alloc", 10),
        "lock-balance": ("functions_with_acquire", 50),
        "refcounts": ("increments", 1),
        "timer-registration": ("registrations", 1),
        "device-teardown": ("drivers", 3),
        "queue-ownership": ("submit_sites", 1),
        "background-loops": ("loop_functions", 10),
        "busy-polls": ("busy_polls", 1),
        "flags": ("guards", 10),
        "doc-claims": ("files", 10),
    }
    for category, (key, floor) in minimums.items():
        _hits, data = results[category]
        value = data.get(key)
        if key in data and value is None:
            fail(f"{category}: scanner reported no data for {key}")
        if floor is not None and (value is None or value < floor):
            fail(f"{category}: {key}={value} below sanity floor {floor} "
                 f"(scanner regression?)")

    # The generated table must be current.
    doc = LEDGER.read_text()
    original = module.LEDGER
    with tempfile.TemporaryDirectory() as tmp:
        copy = Path(tmp) / "ZEROOS_REMAINING_GAP_CLOSURE.md"
        copy.write_text(doc)
        module.LEDGER = copy
        sys.argv = ["final_gap_audit.py", "--write", "--quiet"]
        rc = module.main(sys.argv)
        module.LEDGER = original
        if rc != 0:
            fail("final_gap_audit --write reported a failure")
        if copy.read_text() != doc:
            fail("ZEROOS_REMAINING_GAP_CLOSURE.md is stale; run: "
                 "python3 tools/final_gap_audit.py --write")

    # The AG section keeps all 17 bullets and the generated block.
    ag = doc.split("## AG. FINAL GAP POLICY", 1)
    if len(ag) != 2:
        fail("ledger lost the AG. FINAL GAP POLICY section")
    section = ag[1].split("## MASTER COMPLETION RULE", 1)[0]
    unchecked = section.count("- [ ]")
    checked = section.count("- [x]")
    if checked < 17:
        fail(f"AG section has {checked} checked bullets, expected 17")
    if unchecked != 0:
        fail(f"AG section still has {unchecked} unchecked bullet(s)")
    if "<!-- BEGIN FINAL_GAP_AUDIT -->" not in section:
        fail("AG section lost the generated FINAL_GAP_AUDIT block")
    if "| AG check | Result | Evidence |" not in section:
        fail("AG section lost the audit result table")

    # The build and CI must run this gate.
    makefile = MAKEFILE.read_text()
    workflow = WORKFLOW.read_text()
    if "test_final_gap_audit.py" not in workflow:
        fail("CI workflow does not run tools/test_final_gap_audit.py")
    if "final_gap_audit.py" not in makefile:
        fail("Makefile has no final-gap-audit target")

    print("test_final_gap_audit: PASS")


if __name__ == "__main__":
    main()
