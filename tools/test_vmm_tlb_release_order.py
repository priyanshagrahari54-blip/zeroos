#!/usr/bin/env python3
"""Regression contract for VMM frame lifetime and remote per-page shootdown."""

from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
VMM = ROOT / "kernel" / "vmm.c"
VMM_H = ROOT / "kernel" / "vmm.h"
TLB = ROOT / "kernel" / "tlb.c"
TLB_H = ROOT / "kernel" / "tlb.h"
KERNEL = ROOT / "kernel" / "kernel.c"
MILESTONES = ROOT / "tools" / "boot_milestones.txt"
WORKFLOW = ROOT / ".github" / "workflows" / "build.yml"
STAGE1_WORKFLOW = ROOT / ".github" / "workflows" / "stage1-scheduler.yml"
STAGE1_CERT = ROOT / "tools" / "stage1_scheduler_cert.sh"
MARKER = "ZEROOS: remote per-page TLB invalidation and frame-reuse self-test passed."
FULL_FLUSH_MARKER = "ZEROOS: remote TLB full-flush acknowledgement self-test passed."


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


class VmmTlbReleaseOrderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.vmm = VMM.read_text(encoding="utf-8")
        cls.vmm_header = VMM_H.read_text(encoding="utf-8")
        cls.tlb = TLB.read_text(encoding="utf-8")
        cls.tlb_header = TLB_H.read_text(encoding="utf-8")
        cls.kernel = KERNEL.read_text(encoding="utf-8")
        cls.milestones = MILESTONES.read_text(encoding="utf-8")
        cls.workflow = WORKFLOW.read_text(encoding="utf-8")
        cls.stage1_workflow = STAGE1_WORKFLOW.read_text(encoding="utf-8")
        cls.stage1_cert = STAGE1_CERT.read_text(encoding="utf-8")

    def test_direct_unmap_revokes_before_releasing_owned_frame(self):
        body = function_body(self.vmm, "int vmm_unmap_page(")
        clear_leaf = body.find("pt[pt_index] = 0")
        invalidate = body.find("invalidate_page(virtual_address)")
        release = body.find("release_owned_leaf_after_invalidation(old_leaf)")
        self.assertGreaterEqual(clear_leaf, 0)
        self.assertGreater(invalidate, clear_leaf)
        self.assertGreater(release, invalidate)

    def test_space_unmap_acknowledges_before_table_and_frame_reclamation(self):
        body = function_body(self.vmm, "int vmm_space_unmap_page(")
        clear_leaf = body.find("pt[pt_index]=0")
        invalidate = body.find("invalidate_page(virtual_address)")
        detach_parent = body.find("pd[pd_index]=0")
        full_flush = body.find("tlb_flush_all()")
        free_table = body.find("page_free(free_pt)")
        release = body.find("release_owned_leaf_after_invalidation(old_leaf)")
        self.assertGreaterEqual(clear_leaf, 0)
        self.assertGreater(invalidate, clear_leaf)
        self.assertGreater(detach_parent, clear_leaf)
        self.assertGreater(full_flush, detach_parent)
        self.assertGreater(free_table, full_flush)
        self.assertGreater(release, free_table)

    def test_owned_release_helper_fails_closed_on_refcount_corruption(self):
        body = function_body(
            self.vmm, "static void release_owned_leaf_after_invalidation("
        )
        release = body.find("memory_page_release(")
        halt = body.find("cli; hlt")
        self.assertGreaterEqual(release, 0)
        self.assertGreater(halt, release)

    def test_missing_remote_acknowledgement_fails_closed_before_release(self):
        invalidate = function_body(self.vmm, "static inline void invalidate_page(")
        self.assertIn("tlb_invalidate_page(address)", invalidate)
        self.assertIn("for (;;)", invalidate)
        self.assertIn("cli; hlt", invalidate)
        start = function_body(
            self.tlb, "static int request_remote_start_locked("
        )
        wait = function_body(
            self.tlb, "static int request_remote_wait("
        )
        invalidate_page = function_body(
            self.tlb, "int tlb_invalidate_page("
        )
        flush_all = function_body(
            self.tlb, "int tlb_flush_all("
        )
        self.assertNotIn("relax_local()", start)
        self.assertIn("request_busy=1;", start)
        self.assertIn("request_poisoned=1;", start)
        ack = wait.find("(acknowledged&target_mask)==target_mask")
        release_slot = wait.find("request_busy=0;")
        timeout = wait.find("for (uint64_t spins=")
        poison = wait.find("request_poisoned=1;", timeout)
        self.assertGreaterEqual(ack, 0)
        self.assertGreater(release_slot, ack)
        self.assertGreater(poison, timeout)
        self.assertNotIn(
            "__atomic_store_n(&request.target_mask,0,__ATOMIC_RELEASE);",
            wait[poison:],
        )
        self.assertLess(
            invalidate_page.find("spin_unlock_irqrestore(&tlb_lock,flags);"),
            invalidate_page.find("request_remote_wait("),
        )
        self.assertLess(
            flush_all.find("spin_unlock_irqrestore(&tlb_lock,flags);"),
            flush_all.find("request_remote_wait("),
        )

    def test_inactive_space_destroy_preflights_and_detaches_before_release(self):
        preflight = function_body(
            self.vmm, "static int vmm_space_destroy_preflight("
        )
        self.assertIn("memory_page_references(physical)==0", preflight)
        self.assertIn("owned_count!=space->mapped_pages", preflight)
        destroy = function_body(self.vmm, "int vmm_space_destroy(")
        inactive_guard = destroy.find("root_active_on_any_cpu")
        preflight_call = destroy.find("vmm_space_destroy_preflight")
        detach = destroy.find("space->root[VMM_USER_PML4_INDEX]=0")
        clear_leaf = destroy.find("pt[k]=0")
        release = destroy.find("release_owned_leaf_after_invalidation(e4)")
        self.assertGreaterEqual(inactive_guard, 0)
        self.assertGreater(preflight_call, inactive_guard)
        self.assertGreater(detach, preflight_call)
        self.assertGreater(clear_leaf, detach)
        self.assertGreater(release, clear_leaf)

    def test_mutations_cover_roots_active_on_remote_cpus(self):
        for signature in (
            "int vmm_map_page(",
            "int vmm_unmap_page(",
            "int vmm_protect_page(",
        ):
            body = function_body(self.vmm, signature)
            self.assertIn("root_mappings_visible_on_any_cpu", body, signature)
        visibility = function_body(
            self.vmm, "static int root_mappings_visible_on_any_cpu("
        )
        self.assertIn("root==root_physical", visibility)
        self.assertIn("root_active_on_any_cpu", visibility)
        split = function_body(self.vmm, "static int split_2m(")
        self.assertIn("root_mappings_visible_on_any_cpu", split)
        space_map = function_body(self.vmm, "int vmm_space_map_page(")
        self.assertIn("root_active_on_any_cpu", space_map)
        space_unmap = function_body(self.vmm, "int vmm_space_unmap_page(")
        self.assertIn("root_active_on_any_cpu", space_unmap)

    def test_remote_handler_checks_frame_reference_before_acknowledging(self):
        body = function_body(self.tlb, "int tlb_handle_ipi(")
        retained_check = body.find("memory_page_references(")
        ack = body.find("acknowledged_mask")
        self.assertGreaterEqual(retained_check, 0)
        self.assertGreater(ack, retained_check)
        self.assertIn("tlb_self_test_expect_retained", self.tlb_header)
        self.assertIn("tlb_self_test_retention_result", self.tlb_header)

    def test_runtime_probe_primes_remote_tlb_then_reuses_frame_without_flush_masking(self):
        body = function_body(
            self.vmm, "int vmm_tlb_remote_self_test("
        )
        first_probe = body.find("tlb_self_test_probe_page(")
        unmap = body.find("vmm_unmap_page(")
        retained = body.find("tlb_self_test_retention_result(")
        recycle = body.find("page_alloc()", retained)
        no_flush_map = body.find("vmm_selftest_map_leaf_without_invalidation(")
        second_probe = body.find("tlb_self_test_probe_page(", first_probe + 1)
        self.assertGreaterEqual(first_probe, 0)
        self.assertGreater(unmap, first_probe)
        self.assertGreater(retained, unmap)
        self.assertGreater(recycle, retained)
        self.assertGreater(no_flush_map, recycle)
        self.assertGreater(second_probe, no_flush_map)
        helper = function_body(
            self.vmm, "static int vmm_selftest_map_leaf_without_invalidation("
        )
        self.assertNotIn("tlb_invalidate_page(", helper)
        self.assertNotIn("invalidate_page(", helper)
        self.assertNotIn("tlb_flush_all(", helper)
        self.assertIn("tlb_self_test_expect_retained", body)
        self.assertIn("memory_page_references", body)
        self.assertIn("memory_page_is_allocated", body)
        self.assertIn("tlb_self_test_retention_result", body)
        self.assertIn("tlb_self_test_probe_page", self.tlb_header)
        self.assertIn("vmm_tlb_remote_self_test", self.vmm_header)

    def test_page_probe_reads_expected_value_on_remote_cpu(self):
        body = function_body(self.tlb, "int tlb_handle_ipi(")
        self.assertIn("operation==TLB_REQUEST_PROBE_READ", body)
        self.assertIn("request.expected_value", body)
        self.assertIn("request.virtual_address", body)
        self.assertIn("request.failure_flags", body)

    def test_certification_probe_is_compile_time_gated(self):
        guard = "#ifdef ZEROOS_BOOT_CERTIFICATION"
        for source, symbol in (
            (self.tlb, "int tlb_self_test_probe_page("),
            (self.tlb_header, "int tlb_self_test_probe_page("),
            (self.vmm, "int vmm_tlb_remote_self_test("),
            (self.vmm_header, "int vmm_tlb_remote_self_test("),
            (self.kernel, "if (vmm_tlb_remote_self_test()!=0)"),
        ):
            start = source.find(symbol)
            self.assertGreaterEqual(start, 0, symbol)
            guard_start = source.rfind(guard, 0, start)
            guard_end = source.find("#endif", start)
            self.assertGreaterEqual(guard_start, 0, symbol)
            self.assertGreater(guard_end, start, symbol)

    def test_guest_marker_is_gated_by_assertion_and_required_by_stage1(self):
        self.assertIn(MARKER, self.kernel)
        self.assertIn(MARKER, self.stage1_cert)
        self.assertIn(FULL_FLUSH_MARKER, self.kernel)
        self.assertIn(FULL_FLUSH_MARKER, self.milestones)
        # The shared list also tests production boots, so the certification-only
        # marker is documented there but is not a universal required milestone.
        required_milestones = [
            line for line in self.milestones.splitlines()
            if line.strip() and not line.lstrip().startswith("#")
        ]
        self.assertNotIn(MARKER, required_milestones)
        assertion = self.kernel.find("if (vmm_tlb_remote_self_test()!=0)")
        marker = self.kernel.find(MARKER)
        self.assertGreater(marker, assertion)
        self.assertIn(f'grep -q "{MARKER}" build/serial-smp4.log', self.workflow)
        self.assertIn(f'grep -q "{MARKER}" build/serial-nx-off.log', self.workflow)

    def test_remote_probe_accounts_for_page_table_setup_in_frame_count(self):
        body = function_body(self.vmm, "int vmm_tlb_remote_self_test(")
        mapping = body.find("vmm_map_page(")
        baseline = body.find("free_after_mapping=memory_free_pages()")
        free_after_unmap = body.find("memory_free_pages()!=free_after_mapping+1ULL")
        final_accounting = body.find("memory_free_pages()==free_after_mapping+1ULL")
        self.assertGreaterEqual(mapping, 0)
        self.assertGreater(baseline, mapping)
        self.assertGreater(free_after_unmap, baseline)
        self.assertGreater(final_accounting, free_after_unmap)

    def test_ci_runs_targeted_contract_before_build_tools(self):
        invocation = "python3 tools/test_vmm_tlb_release_order.py"
        self.assertEqual(self.workflow.count(invocation), 1)
        self.assertLess(
            self.workflow.index(invocation),
            self.workflow.index("- name: Install build and QEMU tools"),
        )
        self.assertIn(invocation, self.stage1_workflow)


if __name__ == "__main__":
    unittest.main(verbosity=2)
