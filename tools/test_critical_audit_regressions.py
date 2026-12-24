#!/usr/bin/env python3
"""Post-fix audit regressions for the two HIGH ledger findings.

The V18 audit ledger records 2 HIGH entries (61 = 2 HIGH - 7 MEDIUM -
25 LOW - 1 PERF - 26 INFO in AUDIT_REPORT_V18.md):

- D-01: PS/2 E0 scancode indices (`0x80 | scancode`) wrote beyond a
  128-entry `down_codes` table (e.g. index 0xC8 for E0+0x48) - a
  reachable kernel input-path out-of-bounds write.
- D-02: TLB shootdown acknowledgement spin waited with interrupts
  disabled, under/around the global TLB lock.

Both fixes are integrated in the current tree (256-entry scancode
table with break-bit masking before index formation; lock-free
bounded `request_remote_wait` outside `tlb_lock` with IRQ-off spin
refusal in `request_slot_lock`). This guard pins the structural
invariants so either fix cannot silently regress, and pins the
post-fix audit re-signing in MASTER_INDEX.md. Long-run SMP evidence
comes from the CI scheduler soak / race-stress gates that exercise
remote shootdowns on four vCPUs.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCANCODE_H = ROOT / "kernel" / "scancode_core.h"
SCANCODE_C = ROOT / "kernel" / "scancode_core.c"
SCANCODE_TEST = ROOT / "tests" / "scancode_core_test.c"
TLB_C = ROOT / "kernel" / "tlb.c"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
MASTER_INDEX = ROOT / "docs" / "ZEROOS_MASTER" / "MASTER_INDEX.md"


def function_body(text, signature):
    """Return the brace-delimited body of the function at `signature`."""
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:i + 1]
    raise AssertionError("unterminated function body: " + signature)


class CriticalAuditRegressionTests(unittest.TestCase):
    # --- D-01: scancode index bounds -------------------------------------
    def test_scancode_table_covers_full_index_namespace(self):
        header = SCANCODE_H.read_text(encoding="utf-8")
        self.assertIn("#define SCANCODER_TABLE_SIZE 256U", header)
        self.assertIn("uint16_t down_codes[SCANCODER_TABLE_SIZE];", header)

    def test_scancode_feed_masks_break_bit_before_index(self):
        body = function_body(SCANCODE_C.read_text(encoding="utf-8"),
                             "int scancode_feed(")
        mask = body.index("byte &= (uint8_t)~SC_BREAK;")
        form = body.index(
            "index = (uint8_t)((extended ? 0x80U : 0U) | byte);")
        self.assertLess(mask, form)

    def test_scancode_down_codes_only_accessed_via_masked_index(self):
        source = SCANCODE_C.read_text(encoding="utf-8")
        body = function_body(source, "int scancode_feed(")
        subscripts = re.findall(r"down_codes\[([^\]]+)\]", body)
        self.assertTrue(subscripts)
        self.assertEqual(set(subscripts), {"index"})
        # The only other access is the init zeroing loop, bounded by the
        # table-size constant itself.
        init = function_body(source, "void scancode_decoder_init(")
        self.assertIn("i < SCANCODER_TABLE_SIZE", init)
        self.assertEqual(set(re.findall(r"down_codes\[([^\]]+)\]", source)),
                         {"index", "i"})

    def test_scancode_host_test_has_exhaustive_d01_sweep(self):
        test = SCANCODE_TEST.read_text(encoding="utf-8")
        self.assertIn("D-01 regression", test)
        self.assertIn("down_codes[0x80 | base]", test)

    # --- D-02: TLB shootdown wait discipline ------------------------------
    def test_tlb_wait_is_bounded_lock_free_and_poisons_on_timeout(self):
        body = function_body(TLB_C.read_text(encoding="utf-8"),
                             "static int request_remote_wait(")
        loop = body.index("for (uint64_t spins=0; spins<100000000ULL; ++spins)")
        lock = body.index("spin_lock_irqsave(&tlb_lock)")
        # The acknowledgement loop starts before the lock is ever taken:
        # no CPU waits for a remote IPI while holding it. The PAUSE sits
        # at the bottom of the loop body, before the timeout path.
        self.assertLess(loop, lock)
        relax = body.index("relax_local();", loop)
        self.assertLess(relax, body.index("request_poisoned=1;", loop))
        # Timeout poisons the mailbox and fails hard, never silently OK.
        self.assertIn("request_poisoned=1;", body)
        self.assertIn("return -1;", body)

    def test_tlb_every_wait_call_site_unlocks_first(self):
        lines = TLB_C.read_text(encoding="utf-8").splitlines()
        sites = [i for i, line in enumerate(lines)
                 if "request_remote_wait(issued_sequence" in line]
        self.assertEqual(len(sites), 3)
        for site in sites:
            window = "\n".join(lines[max(0, site - 6):site])
            unlock = window.rindex(
                "spin_unlock_irqrestore(&tlb_lock,flags);")
            self.assertNotIn("spin_lock", window[unlock:])

    def test_tlb_slot_lock_refuses_to_spin_with_irqs_off(self):
        body = function_body(TLB_C.read_text(encoding="utf-8"),
                             "static int request_slot_lock(")
        self.assertIn("spins<1000000ULL", body)
        flag_check = body.index("if (!(flags&(1ULL<<9)))")
        # The IF-clear refusal must fire immediately after the check: a
        # waiter with interrupts disabled never spins on the slot lock.
        self.assertIn("return -1;", body[flag_check:flag_check + 200])

    # --- audit trail -------------------------------------------------------
    def test_post_fix_audit_re_signed_in_master_index(self):
        text = MASTER_INDEX.read_text(encoding="utf-8")
        self.assertIn("Post-fix audit pass", text)
        section = text.split("Post-fix audit pass", 1)[1].split("\n## ", 1)[0]
        self.assertIn("D-01", section)
        self.assertIn("D-02", section)

    def test_workflow_runs_once_before_tools_are_installed(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        invocation = "python3 tools/test_critical_audit_regressions.py"
        self.assertEqual(workflow.count(invocation), 1)
        self.assertLess(
            workflow.index(invocation),
            workflow.index("Install build and QEMU tools"),
        )


if __name__ == "__main__":
    unittest.main(verbosity=2)
