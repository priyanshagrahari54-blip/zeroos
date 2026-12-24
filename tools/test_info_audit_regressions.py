#!/usr/bin/env python3
"""Regression pins for the PERF/INFO audit ledger (D-13, D-07..D-61).

Completes the post-fix audit re-signing started with the HIGH
(D-01/D-02), MEDIUM (D-03..D-58) and LOW (D-06..D-60) passes. Live
items fixed in this pass: D-13 (fs_mmap wrap), D-17 (vmm_map_page
table leak), D-22 (AP unregister race), D-24/D-55 (dead duplicated
branches), D-25 (nvme_admin completion claim), D-28 (MSI BSP pin),
D-29 (audio_ring SPSC contract), D-33 (ramdisk_create leak),
D-36 (desktop input-wait death), D-38 (url reject_reason),
D-39 (cert binary freshness), D-54 (net_tcp_input -2 contract),
D-56 (shmem revoke count), D-57 (shmem_grant subset-or-refuse).
Post-ledger finding fixed here: D-62 (wait-queue wake unlink deferred
under task_lock; the timed-wait ownership checkpoint flake).
Verified already fixed in tree: D-07, D-10 (documented contract),
D-11, D-14, D-37, D-40, D-44, D-47 (subsumed by the D-03 SYS_WAIT
rewrite), D-48, D-49 (two-pass preflight revoke), D-50, D-61.
Source-invariant checks, mirroring the earlier audit guards.
"""

import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def region(text, start, end=None):
    i = text.index(start)
    if end is None:
        return text[i:]
    return text[i:text.index(end, i + len(start))]


class InfoAuditRegressionTest(unittest.TestCase):
    def test_d13_mmap_length_and_eof_guards_wrap_safe(self):
        # Canonical D-13 (V2/V3 sections) is the fs_mmap past-EOF wrap.
        # (The V7/V8 cumulative tables mislabel the PERF slot "D-13
        # string compare loops"; the only bounded string compare in the
        # kernel is kstrneq's limit-bounded byte loop, which is the
        # safe shape for non-terminated bounded buffers — pinned in
        # test_d13b_kstrneq_stays_bounded_byte_loop.)
        fs = read("kernel/storage/fsyscall.c")
        self.assertIn("ZEROOS_MMAP_MAX_PAGES*4096ULL", fs)
        mmap = region(fs, "static int fs_mmap", "\nstatic struct fs_region")
        self.assertIn("offset>end_limit", mmap)

    def test_d13b_kstrneq_stays_bounded_byte_loop(self):
        kstring = read("kernel/kstring.c")
        loop = region(kstring, "int kstrneq", "\nstruct kfmt_out")
        self.assertIn("i<limit", loop)

    def test_d07_reap_harvests_status_before_teardown(self):
        process = read("kernel/process.c")
        reap = region(process, "int process_reap(", "\nint process_abort_new")
        harvest = reap.index("*exit_status_out=process->exit_status")
        teardown = reap.index("ipc_process_revoke(process)")
        self.assertLess(harvest, teardown)

    def test_d10_unmap_range_contract_documented(self):
        self.assertIn("audit D-10", read("kernel/vmm.c"))

    def test_d11_second_capability_failure_rolls_back(self):
        ipc = read("kernel/ipc.c")
        create = region(ipc, "static int ipc_create_kind", "\nint ipc_create(")
        first = create.index("capability_alloc_locked(owner,local")
        second = create.index("capability_alloc_locked(owner,peer")
        drop = create.index("capability_drop_locked(capability)", second)
        self.assertLess(first, second)
        self.assertLess(second, drop)

    def test_d14_multiboot_handoff_zero_extends(self):
        boot = read("boot/boot.S")
        self.assertIn("mov %ebx, %edi", boot)
        self.assertIn("zero-extend", boot)

    def test_d17_map_page_unwinds_created_tables(self):
        vmm = read("kernel/vmm.c")
        self.assertGreaterEqual(vmm.count("vmm_prune_empty_table"), 4)

    def test_d22_ap_unregister_not_refused_by_unrelated_request(self):
        tlb = read("kernel/tlb.c")
        unregister = region(tlb, "int tlb_unregister_current_cpu",
                            "\nint tlb_install_ipi_sender")
        self.assertNotIn("request_busy", unregister)
        smp = read("kernel/smp.c")
        self.assertIn("tries<10000000U", smp)

    def test_d24_d55_capability_drop_single_branch(self):
        ipc = read("kernel/ipc.c")
        drop = region(ipc, "static void capability_drop_locked",
                      "\nstatic int capability_alloc_locked")
        self.assertEqual(drop.count("endpoint_destroy_locked(endpoint)"), 1)

    def test_d25_nvme_admin_claims_completion_under_lock(self):
        nvme = read("kernel/storage/nvme.c")
        admin = region(nvme, "static int nvme_admin", "\nstatic int nvme_status_to_error")
        self.assertIn("cqe->cid==cid", admin)
        self.assertGreaterEqual(admin.count("spin_lock_irqsave(&q->lock)"), 2)

    def test_d28_msi_address_spreads_across_cpus(self):
        pci = read("kernel/pci.c")
        addr = region(pci, "static uint32_t pci_msi_address", "\nint pci_enable_msi")
        self.assertNotIn("cpu_local_for_id(0)", addr)
        self.assertIn("next_cpu", addr)

    def test_d29_audio_ring_spsc_contract_documented(self):
        self.assertIn("SPSC", read("kernel/audio_core.h"))

    def test_d33_ramdisk_register_failure_frees_pages(self):
        ramdisk = read("kernel/storage/ramdisk.c")
        branch = region(ramdisk, "block_register(device)!=0", "\n    return device;")
        self.assertIn("page_free((void *)disk->pages[j])", branch)
        self.assertIn("goto fail", branch)

    def test_d36_desktop_survives_input_wait_errors(self):
        session = read("userspace/session/session.c")
        self.assertNotIn('"persistent input wait"', session)
        self.assertIn("desktop continuing", session)

    def test_d37_dhcp_xid_from_kernel_rng(self):
        nic = read("kernel/net_nic.c")
        gen = region(nic, "static uint32_t net_dhcp_transaction_id",
                     "\nstatic")
        self.assertIn("random_u64()", gen)

    def test_d38_url_reject_reason_cleared_on_success(self):
        header = read("userspace/desktop/include/zeroos/desktop/url.h")
        self.assertIn("ZD_URL_R_NONE = 0", header)
        self.assertIn("reject_reason = ZD_URL_R_NONE",
                      read("userspace/desktop/src/url.c"))

    def test_d39_require_binary_refuses_stale_artifacts(self):
        cert_lib = read("tools/cert_lib.sh")
        require_binary = region(cert_lib, "require_binary()", "\n# require_runtime_marker")
        self.assertIn("stale test binary", require_binary)

    def test_d40_zj_write_batch_checks_alloc_results(self):
        zjfs = read("kernel/storage/zjfs.c")
        batch = region(zjfs, "static int zj_write_batch", "\nstatic int zj_commit")
        self.assertIn("-SE_NOMEM", batch)
        self.assertIn("block_request_free(r)", batch)

    def test_d44_ksnprintf_width_saturates(self):
        kstring = read("kernel/kstring.c")
        self.assertIn("parsed_width == width_limit/10ULL", kstring)

    def test_d47_sys_wait_no_signed_deadline_cast(self):
        syscall = read("kernel/syscall.c")
        self.assertIn("timeout>0x7fffffffffffffffULL", syscall)
        self.assertNotIn("(long long)(deadline", syscall)

    def test_d48_block_sector_size_floor_and_wide_count(self):
        validation = read("kernel/storage/block_validation.h")
        self.assertIn("ZEROOS_BLOCK_MIN_SECTOR_SIZE 512U", validation)
        self.assertIn("sectors > 0xffffffffULL", validation)

    def test_d49_shmem_revoke_preflights_before_mutation(self):
        shmem = read("kernel/shmem.c")
        revoke = region(shmem, "int shmem_process_revoke(", "\nint shmem_process_revoke_handles")
        preflight = revoke.index("Preflight every mapping")
        mutate = revoke.index("vmm_space_unmap_page(&owner->address_space,address)!=0")
        self.assertLess(preflight, mutate)

    def test_d50_no_stray_backtick_file_in_kernel(self):
        names = [p.name for p in (ROOT / "kernel").iterdir()]
        self.assertFalse(any("`" in n for n in names), names)

    def test_d54_net_tcp_input_return_contract_documented(self):
        self.assertIn("-2 = out-of-sequence", read("kernel/net_transport.h"))

    def test_d56_shmem_revoke_returns_count(self):
        shmem = read("kernel/shmem.c")
        revoke = region(shmem, "int shmem_process_revoke(", "\nint shmem_process_revoke_handles")
        self.assertIn("++revoked", revoke)
        self.assertIn("return (int)revoked", revoke)

    def test_d57_shmem_grant_subset_or_refuse(self):
        shmem = read("kernel/shmem.c")
        grant = region(shmem, "int shmem_grant(", "\nint shmem_map(")
        self.assertIn("(rights & ~capability->rights)!=0", grant)

    def test_d62_wake_unlink_deferred_under_task_lock(self):
        # D-62 (found post-ledger, timed-wait ownership flake): pop used
        # to clear task->wait_queue under queue->lock only, exposing a
        # BLOCKED+ARMED+no-queue window to the task_lock checkpoint.
        wait = read("kernel/wait.c")
        pop = region(wait, "static struct task *wait_queue_pop_locked",
                     "\nvoid wait_queue_init")
        self.assertNotIn("task->wait_queue=0;", pop)
        wake = region(wait, "uint64_t wait_queue_wake_one",
                      "\nuint64_t wait_queue_count")
        self.assertIn("task->wait_queue=0;", wake)
        task_wake = region(read("kernel/task.c"), "int task_wake(",
                           "\nint task_sleep_until")
        self.assertIn("task->wait_queue=0;", task_wake)

    def test_d61_stage_certs_link_and_freshness_proof(self):
        for stage in ("stage6_security_update_recovery_cert.sh",
                      "stage7_gpu_media_browser_apps_cert.sh",
                      "stage8_windows_android_gaming_cert.sh"):
            self.assertIn("require_symbols", read(f"tools/{stage}"), stage)
        stage9 = read("tools/stage9_zero_ai_ecosystem_performance_cert.sh")
        self.assertIn("desktop/include", stage9)


if __name__ == "__main__":
    unittest.main(verbosity=2)
