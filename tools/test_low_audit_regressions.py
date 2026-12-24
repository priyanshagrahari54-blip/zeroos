#!/usr/bin/env python3
"""Regression pins for the LOW-severity audit ledger (D-06..D-60).

Each test pins one audit finding against the current tree. Findings that
were still live when re-verified got a minimal fix (D-08, D-12, D-15,
D-16, D-19, D-20, D-26, D-30, D-31, D-52); the rest were already fixed in
tree and are pinned here so they cannot silently regress (D-06, D-09,
D-18, D-21/D-43, D-23, D-27, D-32, D-35, D-42, D-45, D-46, D-53, D-59,
D-60). Source-invariant checks, mirroring
tools/test_critical_audit_regressions.py and
tools/test_medium_audit_regressions.py.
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


class LowAuditRegressionTest(unittest.TestCase):
    def test_d06_exit_irq_exit_once(self):
        text = read("kernel/syscall.c")
        win = region(text, "case ZEROOS_SYS_EXIT:", "thread_exit")
        self.assertEqual(win.count("cpu_irq_exit()"), 1)

    def test_d08_stale_ipi_benign_and_generous_budget(self):
        tlb = read("kernel/tlb.c")
        self.assertIn("return 1;", region(tlb, "int tlb_handle_ipi"))
        self.assertIn("spins<100000000ULL", tlb)
        interrupts = read("kernel/interrupts.c")
        self.assertIn("tlb_handle_ipi(cpu_current_id())<0", interrupts)

    def test_d09_destroy_preflight(self):
        vmm = read("kernel/vmm.c")
        self.assertGreaterEqual(vmm.count("vmm_space_destroy_preflight"), 2)

    def test_d12_ist_guard_is_read(self):
        gdt = read("kernel/gdt.c")
        # define + write + init-time verify + clobbered-mask reader
        self.assertGreaterEqual(gdt.count("ZEROOS_STACK_GUARD"), 4)
        self.assertIn("gdt_ist_guard_clobbered_mask", read("kernel/gdt.h"))
        self.assertIn("gdt_ist_guard_clobbered_mask",
                      read("kernel/interrupts.c"))

    def test_d15_pause_releases_resident_accounting(self):
        android = read("userspace/compat/src/android.c")
        pause = region(android, "int zandroid_pause_app",
                       "int zandroid_stop_app")
        self.assertIn("total_resident_bytes -=", pause)
        self.assertIn("app->resident_bytes = 0", pause)

    def test_d16_rec_fill_bounds_clamp(self):
        zjfs = read("kernel/storage/zjfs.c")
        fill = region(zjfs, "static void zj_rec_fill")
        self.assertIn("rec_len<8U", fill)
        self.assertIn("length>rec_len-8U", fill)

    def test_d18_ipc_waits_on_deadline_not_poll(self):
        ipc = read("kernel/ipc.c")
        self.assertIn("wait_queue_prepare_until", ipc)
        self.assertNotIn("task_sleep_ticks(1)", ipc)

    def test_d19_data_descriptor_l_bit_clear(self):
        boot = read("boot/boot.S")
        self.assertIn(".quad 0x00cf92000000ffff", boot)
        self.assertNotIn(".quad 0x00af92000000ffff", boot)
        self.assertIn("0x00cf00000000ffffULL", read("kernel/gdt.c"))

    def test_d20_exec_unterminated_string_clamp(self):
        exec_text = read("kernel/exec.c")
        self.assertEqual(
            exec_text.count("offset+length>=exec_workspace.string_bytes"), 2)

    def test_d21_d43_int64_min_without_ub_negation(self):
        kstring = read("kernel/kstring.c")
        self.assertIn("-(value + 1)) + 1ULL", kstring)
        self.assertNotIn("(uint64_t)(-value)", kstring)

    def test_d23_ioapic_masks_before_destination(self):
        apic = read("kernel/apic.c")
        route = region(apic, "int apic_route_legacy_irq", "\nint ")
        masked = route.index("low|(1U<<16)")
        dest = route.index("state.local_apic_id<<24")
        self.assertLess(masked, dest)

    def test_d26_ramdisk_range_checks_wrap_safe(self):
        ramdisk = read("kernel/storage/ramdisk.c")
        self.assertEqual(
            ramdisk.count("sectors>root->sectors || lba>root->sectors-sectors"), 2)
        self.assertEqual(ramdisk.count("~0ULL-device->start_lba"), 2)

    def test_d27_fb_bounds_check_every_pixel_path(self):
        fb = read("kernel/fb.c")
        self.assertGreaterEqual(fb.count("x>=display_state.width"), 2)
        self.assertIn("!tag->width", fb)

    def test_d30_unmount_refuses_while_inodes_held(self):
        vfs = read("kernel/storage/vfs.c")
        idx = vfs.index("refused: inodes still referenced")
        self.assertIn("-SE_BUSY", vfs[idx:idx + 120])
        self.assertIn("held_refs", vfs)

    def test_d31_rename_depth_exhaustion_fails(self):
        vfs = read("kernel/storage/vfs.c")
        idx = vfs.index("depth>=4096U")
        self.assertIn("-SE_INVAL", vfs[idx:idx + 200])

    def test_d32_want_parent_dot_divergence_documented(self):
        self.assertIn("audit D-32", read("kernel/storage/vfs.c"))

    def test_d35_rtl8139_partial_alloc_releases(self):
        nic = read("kernel/net_nic.c")
        attach = region(nic, "static int rtl8139_attach", "\nint net_nic_probe_all")
        self.assertIn("rtl8139_release_buffers();", attach)

    def test_d42_translate_path_stays_bounded(self):
        android = read("userspace/compat/src/android.c")
        translate = region(android, "zandroid_translate_path", "\nint zandroid_")
        self.assertIn("za_valid_package_name", translate)
        self.assertIn("za_append", translate)

    def test_d45_term_row_reserves_whole_utf8_unit(self):
        term = read("userspace/desktop/src/term.c")
        self.assertIn("cap - 1U - n", term)

    def test_d46_iso_boot_extent_validated_both_sides(self):
        self.assertIn("load_bytes > boot_image_size",
                      read("tools/build_iso.py"))
        self.assertIn("exceeds declared volume", read("tools/verify_iso.py"))

    def test_d52_stage6_requires_live_firewall_path(self):
        stage6 = read("tools/stage6_security_update_recovery_cert.sh")
        self.assertGreaterEqual(stage6.count("net_fw_decide"), 2)

    def test_d53_scheduler_stress_is_the_live_soak(self):
        self.assertIn("scheduler_stress_start()",
                      read("kernel/kernel.c"))
        stress = read("kernel/scheduler_stress.c")
        self.assertIn("int scheduler_stress_start", stress)
        self.assertNotIn("run_scheduler_stress_test", stress)

    def test_d59_stages_6_to_10_resolve_build_via_cert_lib(self):
        for name in (
            "stage6_security_update_recovery_cert.sh",
            "stage7_gpu_media_browser_apps_cert.sh",
            "stage8_windows_android_gaming_cert.sh",
            "stage9_zero_ai_ecosystem_performance_cert.sh",
            "stage10_certification_release.sh",
        ):
            text = read(f"tools/{name}")
            self.assertIn("cert_lib.sh", text, name)
            self.assertIn("cert_resolve_build", text, name)

    def test_d60_stage9_symbol_check_anchored(self):
        stage9 = read(
            "tools/stage9_zero_ai_ecosystem_performance_cert.sh")
        self.assertNotIn('grep -F " T $symbol"', stage9)
        self.assertIn("require_symbols", stage9)


if __name__ == "__main__":
    unittest.main(verbosity=2)
