#!/usr/bin/env python3
"""Guard the lock-policy evidence (Section D).

Fails when:
  * the lock inventory audit fails (unranked initialiser, unresolved lock
    expression, rank inversion, sleep-under-spinlock);
  * docs/ZEROOS_MASTER/LOCKING.md is stale relative to `--write` output;
  * the rank table or LOCKING.md has lost the policy anchors the closure
    ledger cites.
"""
import importlib.util
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/lock_inventory.py"
DOC = ROOT / "docs/ZEROOS_MASTER/LOCKING.md"


def fail(message):
    print(f"test_lock_inventory: FAIL: {message}")
    sys.exit(1)


def main():
    result = subprocess.run([sys.executable, str(TOOL)], cwd=ROOT,
                            capture_output=True, text=True)
    if result.returncode != 0:
        fail("lock_inventory audit failed:\n" + result.stderr)

    spec = importlib.util.spec_from_file_location("lock_inventory", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    original = module.LOCKING_DOC
    with tempfile.TemporaryDirectory() as tmp:
        copy = Path(tmp) / "LOCKING.md"
        copy.write_text(DOC.read_text())
        module.LOCKING_DOC = copy
        sys.argv = ["lock_inventory.py", "--write", "--quiet"]
        rc = module.main()
        if rc != 0:
            fail("lock_inventory --write reported a failure")
        module.LOCKING_DOC = original
        if copy.read_text() != DOC.read_text():
            fail("LOCKING.md is stale; run: python3 tools/lock_inventory.py --write")

    doc = DOC.read_text()
    core = (ROOT / "kernel/lock_core.h").read_text()
    for symbol in ("LOCK_POLICY_IRQ_SAFE_SPINLOCKS",
                   "LOCK_POLICY_NMI_TAKES_NO_LOCKS",
                   "lock_context_may_block",
                   "LOCK_RANK_BLOCK_DEVICE", "LOCK_RANK_BLOCK_CHANNEL",
                   "LOCK_RANK_DRIVER_RECOVERY",
                   "ZEROOS_LOCK_HOLD_TICK_LIMIT"):
        if symbol not in core:
            fail(f"kernel/lock_core.h lost {symbol}")
    for symbol in ("spinlock_rank_policy_self_test",
                   "spinlock_set_diagnostics",
                   "spinlock_metrics",
                   "spinlock_bind_tracker",
                   "lock_report_write"):
        if symbol not in (ROOT / "kernel/sync.c").read_text():
            fail(f"kernel/sync.c lost {symbol}")
    for marker in ("BEGIN LOCK_INVENTORY", "BEGIN LOCK_NESTING",
                   "BEGIN ATOMIC_ORDERS", "weak-order SMP message-passing test",
                   "spinlock_rank_policy_self_test"):
        if marker not in doc:
            fail(f"LOCKING.md lost '{marker}'")
    for marker in ("ZEROOS: lock rank policy self-test passed.",
                   "ZEROOS: weak-order SMP message-passing test passed.",
                   "ZEROOS: deferred reclamation core self-test passed."):
        if marker not in (ROOT / "tools/boot_milestones.txt").read_text():
            fail(f"boot gate lost '{marker}'")
    print("test_lock_inventory: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
