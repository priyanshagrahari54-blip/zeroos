#!/usr/bin/env python3
"""Regression contract for atomic, range-checked contiguous page release."""

from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
MEMORY = ROOT / "kernel" / "memory.c"
KERNEL = ROOT / "kernel" / "kernel.c"
MILESTONES = ROOT / "tools" / "boot_milestones.txt"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
STAGE1_WORKFLOW = ROOT / ".github" / "workflows" / "stage1-scheduler.yml"
STAGE1_CERT = ROOT / "tools" / "stage1_scheduler_cert.sh"
MAKEFILE = ROOT / "Makefile"
HOST_TEST = ROOT / "tests" / "memory_contiguous_free_test.c"
MARKER = "ZEROOS: contiguous allocator release atomicity self-test passed."


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"missing function signature: {signature}")
    opening = source.find("{", start)
    if opening < 0:
        raise AssertionError(f"missing function body: {signature}")
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:index]
    raise AssertionError(f"unterminated function body: {signature}")


class ContiguousFreeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.memory = MEMORY.read_text(encoding="utf-8")
        cls.kernel = KERNEL.read_text(encoding="utf-8")
        cls.milestones = MILESTONES.read_text(encoding="utf-8")
        cls.workflow = WORKFLOW.read_text(encoding="utf-8")
        cls.stage1_workflow = STAGE1_WORKFLOW.read_text(encoding="utf-8")
        cls.stage1_cert = STAGE1_CERT.read_text(encoding="utf-8")
        cls.makefile = MAKEFILE.read_text(encoding="utf-8")
        cls.host_test = HOST_TEST.read_text(encoding="utf-8")

    def test_full_extent_is_validated_before_allocator_lock_or_mutation(self):
        body = function_body(self.memory, "void page_free_contiguous(")
        checks = (
            "!address",
            "count==0",
            "count>ZEROOS_MAX_PAGES",
            "base&(ZEROOS_PAGE_SIZE-1ULL)",
            "count>~0ULL/ZEROOS_PAGE_SIZE",
            "base>~0ULL-length",
            "end=base+length",
            "end>ZEROOS_MAX_PHYS_MEM",
            "memory_is_managed_range(base,length)",
            "first>ZEROOS_MAX_PAGES-count",
        )
        positions = []
        for expression in checks:
            position = body.find(expression)
            self.assertGreaterEqual(position, 0, expression)
            positions.append(position)
        lock = body.find("spin_lock_irqsave(&memory_lock)")
        self.assertGreater(lock, max(positions))
        self.assertNotIn("memory_page_release(", body)

    def test_all_pages_preflight_before_any_release_or_bitmap_update(self):
        body = function_body(self.memory, "void page_free_contiguous(")
        lock = body.find("spin_lock_irqsave(&memory_lock)")
        preflight = body.find("for (uint64_t i=0; i<count; ++i)", lock)
        invalid_page = body.find("!usable_test(page)", preflight)
        invalid_alloc = body.find("!bitmap_test(page)", preflight)
        invalid_ref = body.find("page_references[page]==0", preflight)
        mutation_loop = body.find("--page_references[page]", preflight)
        clear_bitmap = body.find("bitmap_clear(page)", preflight)
        summary = body.find("summary_refresh(", preflight)
        unlock = body.rfind("spin_unlock_irqrestore(&memory_lock,flags)")
        self.assertGreaterEqual(lock, 0)
        self.assertGreater(preflight, lock)
        self.assertGreater(invalid_page, preflight)
        self.assertGreater(invalid_alloc, preflight)
        self.assertGreater(invalid_ref, preflight)
        self.assertGreater(mutation_loop, invalid_ref)
        self.assertGreater(clear_bitmap, mutation_loop)
        self.assertGreater(summary, clear_bitmap)
        self.assertGreater(unlock, summary)
        self.assertLess(body.find("return;", invalid_ref), mutation_loop)

    def test_boot_probe_checks_invalid_middle_is_non_mutating_and_valid_release(self):
        body = function_body(self.kernel, "static void memory_contiguous_free_self_test(")
        self.assertIn("page_alloc_contiguous(3)", body)
        self.assertIn("middle=(uint64_t)run+ZEROOS_PAGE_SIZE", body)
        self.assertIn("memory_page_release(middle)", body)
        self.assertIn("page_free_contiguous(run,3)", body)
        self.assertIn("memory_page_is_allocated((uint64_t)run)", body)
        self.assertIn("memory_page_is_allocated((uint64_t)run+2ULL*ZEROOS_PAGE_SIZE)", body)
        self.assertIn("memory_free_pages()!=before+1ULL", body)
        self.assertIn("memory_page_retain((uint64_t)valid+ZEROOS_PAGE_SIZE)", body)
        self.assertIn("page_free_contiguous(valid,3)", body)
        self.assertIn("memory_page_references((uint64_t)valid+ZEROOS_PAGE_SIZE)!=1", body)
        self.assertIn(MARKER, body)

    def test_marker_is_required_by_boot_and_stage1_contracts(self):
        self.assertIn(MARKER, self.kernel)
        self.assertIn(MARKER, self.milestones)
        self.assertIn(MARKER, self.stage1_cert)
        self.assertIn(f'grep -q "{MARKER}" build/serial-smp4.log', self.workflow)

    def test_host_harness_covers_boundaries_holes_refs_and_accounting(self):
        for contract in (
            "lowest usable managed frame",
            "highest managed pages",
            "malformed range changed the lowest allocated frame",
            "past-ceiling range changed a valid high frame",
            "unallocated middle page allowed a partial prefix release",
            "zero-reference allocated frame allowed a partial release",
            "contiguous release did not drop exactly one ref per frame",
            "memory_free_pages()==baseline",
        ):
            self.assertIn(contract, self.host_test)
        self.assertIn("memory_host_test_set_references(middle,0)", self.host_test)
        self.assertIn("ZEROOS_MEMORY_HOST_TEST", self.memory)

    def test_host_harness_is_part_of_stage1_allocator_cert(self):
        self.assertIn("memory-core-test:", self.makefile)
        self.assertIn("tests/memory_contiguous_free_test.c kernel/memory.c", self.makefile)
        self.assertIn("stage1-scheduler-cert: elf fpu-core-test memory-core-test", self.makefile)

    def test_ci_runs_regression_before_build_tools(self):
        invocation = "python3 tools/test_memory_contiguous_free.py"
        self.assertEqual(self.workflow.count(invocation), 1)
        self.assertLess(
            self.workflow.index(invocation),
            self.workflow.index("- name: Install build and QEMU tools"),
        )
        self.assertIn(invocation, self.stage1_workflow)


if __name__ == "__main__":
    unittest.main(verbosity=2)
