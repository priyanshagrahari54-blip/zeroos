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
Post-ledger findings fixed here: D-62 (wait-queue wake unlink deferred
under task_lock; the timed-wait ownership checkpoint flake), D-63
(session panel cap 1366 -> 4096 with 16-row strips), D-64 (certification
battery made certification-only; production boots paint -> interactive),
D-65 (Multiboot2 channel positions honoured; DISPLAY_PRESENT source is
always XRGB8888, kernel converts to native), D-66 (desktop owns the
panel after the first full-width present; shell I/O renders in the
desktop Terminal window).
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

    def test_d63_session_panel_cap_covers_wide_displays(self):
        # D-63 (user-reported: ISO booted to a tiny corner window, no
        # desktop): the strip buffer capped panels at 1366 px, so wider
        # displays got no paint at all. 16-row strips over a 4096 cap cost
        # less memory than the old geometry and cover every common panel.
        session = read("userspace/session/session.c")
        self.assertIn("#define SESSION_PANEL_MAX_W 4096", session)
        self.assertIn("#define SESSION_STRIP_H 16", session)
        self.assertNotIn("#define SESSION_PANEL_MAX_W 1366", session)

    def test_d64_production_session_skips_fatal_battery(self):
        # D-64 (user-reported: desktop painted but nothing worked): the
        # certification contract battery ran fatally in production too, so
        # one hardware-disagreeing contract exited the only session and
        # froze the painted desktop. The battery is certification-only now;
        # production goes paint -> interactive terminal.
        session = read("userspace/session/session.c")
        battery = region(session, "#ifdef ZEROOS_BOOT_CERTIFICATION\n    /* Certification battery")
        self.assertIn("session shell process complete", battery)
        main_region = region(session, "int session_main(void) {")
        self.assertIn("interactive desktop session ready", main_region)
        self.assertIn("term_window_geometry(term_panel_w, term_panel_h)",
                      main_region)

    def test_d65_framebuffer_channel_positions_honoured(self):
        # D-65 (user-reported: inverted lines/colours): the Multiboot2
        # tag's red/green/blue positions were ignored and BGR byte order
        # hardcoded, inverting colours on RGB-order panels; DISPLAY_PRESENT
        # also assumed native-packed source rows, garbling 16/24bpp boots.
        fb = read("kernel/fb.c")
        self.assertIn("fb_red_position=tag->red_position", fb)
        self.assertIn("destination[fb_red_position/8U]", fb)
        self.assertIn("void fb_convert_xrgb_to_native", fb)
        syscall = read("kernel/syscall.c")
        self.assertIn("fb_convert_xrgb_to_native(xrgb,native+px*bytes_pp)",
                      syscall)
        core = read("kernel/display_core.c")
        self.assertIn("stride_bytes<(uint64_t)width*4U", core)
        user = read("kernel/user.c")
        self.assertIn("present_stride=FB_PRESENT_PROBE_W*4U", user)
        self.assertNotIn("fb_fill_probe_native(\n            &init_elf_image",
                         user)

    def test_d66_desktop_owns_panel_and_terminal_renders(self):
        # D-66 (user-reported: boot log lines scribbled over the desktop,
        # shell I/O invisible): after the first full-width present the
        # kernel console mirror stops, and the session renders shell I/O
        # into the desktop's Terminal window for real.
        fb = read("kernel/fb.c")
        self.assertIn("fb_desktop_owned", fb)
        self.assertIn("void fb_mark_desktop_owned(void)", fb)
        syscall = read("kernel/syscall.c")
        self.assertIn("fb_mark_desktop_owned();", syscall)
        session = read("userspace/session/session.c")
        self.assertIn("session_terminal_overlay", session)
        self.assertIn("term_redraw();", session)
        self.assertIn("static void term_feed(const char *s)", session)

    def test_d61_stage_certs_link_and_freshness_proof(self):
        for stage in ("stage6_security_update_recovery_cert.sh",
                      "stage7_gpu_media_browser_apps_cert.sh",
                      "stage8_windows_android_gaming_cert.sh"):
            self.assertIn("require_symbols", read(f"tools/{stage}"), stage)
        stage9 = read("tools/stage9_zero_ai_ecosystem_performance_cert.sh")
        self.assertIn("desktop/include", stage9)


    def test_d67_session_pointer_cursor_and_window_drag(self):
        session = read("userspace/session/session.c")
        # Interactive loop routes pointer events before the key filter.
        loop = region(session, "interactive desktop session ready.",
                      "\n#endif\n}")
        self.assertIn("ZEROOS_INPUT_KIND_POINTER", loop)
        self.assertIn("session_pointer_event(&event);", loop)
        # Handler: device y-up negated to screen space, title-bar drag.
        handler = region(session, "static void session_pointer_event",
                         "\n#ifndef ZEROOS_BOOT_CERTIFICATION\n/* Repaint")
        self.assertIn("dy = -(int32_t)ev->y", handler)
        term_press = region(session, "static void session_terminal_press",
                            "\nstatic void session_files_press")
        self.assertIn("cursor_y < term_body.y", term_press)
        self.assertIn("term_window_geometry(term_panel_w, term_panel_h)",
                      handler)
        # Cursor is painted in the band path and erased via prev-rect bands.
        self.assertIn("session_cursor_overlay(&panel, y0, rows)", session)
        self.assertIn("cursor_prev_y", session)

    def test_d68_thermal_dts_feeder_never_reports_absent_sensor(self):
        feeder = read("kernel/thermal_sensor.c")
        self.assertIn("cpu_is_intel()", feeder)
        self.assertIn("MSR_IA32_THERMAL_STATUS 0x19CU", feeder)
        self.assertIn("thermal_dts_decode((uint32_t)status", feeder)
        # Absent sensor must never feed thermal_report(0, ...): that
        # forces CRITICAL + shutdown for a machine with simply no DTS.
        self.assertNotIn("thermal_report(0", feeder)
        self.assertIn("thermal_report(1, temp_mc)", feeder)
        kernel = read("kernel/kernel.c")
        self.assertIn("thermal_sensor_start();", kernel)
        core = read("kernel/thermal_core.c")
        self.assertIn("int thermal_dts_decode(", core)

    def test_d69_wifi_detect_registers_candidates_never_claimed(self):
        detect = read("kernel/wifi_detect.c")
        self.assertIn("wifi_is_candidate(device->vendor", detect)
        # Candidates register untested; the claim boundary stays shut.
        self.assertIn("device->device, 0)", detect)
        self.assertIn("wifi_claimed_count(&production_registry)", detect)
        self.assertIn("(no driver bound)", detect)
        core = read("kernel/wifi_core.c")
        self.assertIn("int wifi_is_candidate(", core)
        self.assertIn("0x24F3U", core)
        kernel = read("kernel/kernel.c")
        self.assertIn("wifi_detect_start();", kernel)



    def test_d70_files_window_drag_focus_and_key_gate(self):
        session = read("userspace/session/session.c")
        handler = region(session, "static void session_pointer_event",
                         "\nstatic int band_hits_rect")
        # Drag + resize modes exist for both windows.
        for mode in ("POINTER_MODE_DRAG_TERMINAL",
                     "POINTER_MODE_RESIZE_TERMINAL",
                     "POINTER_MODE_DRAG_FILES",
                     "POINTER_MODE_RESIZE_FILES"):
            self.assertIn(mode, handler, mode)
        # Files title bar drags, body press parks shell keys (press
        # routing lives in the per-window press helpers since D-73).
        files_press = region(session, "static void session_files_press",
                             "\n/* Dock pin click")
        self.assertIn("cursor_y < fw->y + 36", files_press)
        term_press = region(session, "static void session_terminal_press",
                            "\nstatic void session_files_press")
        self.assertIn("cursor_y < term_body.y", term_press)
        self.assertIn("term_focused = 0;", handler)
        # Hint shows while Files holds focus; loop gates shell keys.
        self.assertIn("Click Terminal to type", session)
        loop = region(session, "interactive desktop session ready.",
                      "\n#endif\n}")
        self.assertIn("if (!term_focused)", loop)

    def test_d71_shared_rect_helpers_single_source(self):
        session = read("userspace/session/session.c")
        # One definition each; composition + interactive geometry share.
        self.assertEqual(
            session.count("static struct zd_rect session_terminal_rect("), 1)
        self.assertEqual(
            session.count("static struct zd_rect session_files_rect("), 1)
        self.assertIn("tw = session_terminal_rect(w, h);", session)
        self.assertIn("fw = session_files_rect(w, h);", session)
        self.assertIn("term_rect = session_terminal_rect(w, h);", session)
        handler = region(session, "static void session_pointer_event",
                         "\nstatic int band_hits_rect")
        self.assertIn("term_extra_w += new_w - term_rect.w;", handler)
        self.assertIn("file_extra_w += new_w - cur.w;", handler)

    def test_d72_context_menu_and_dock_pin_focus(self):
        session = read("userspace/session/session.c")
        handler = region(session, "static void session_pointer_event",
                         "\nstatic int band_hits_rect")
        # Right button opens the menu; items activate/dismiss correctly.
        self.assertIn("ev->code == 2", handler)
        self.assertIn("menu_open = 1;", handler)
        self.assertIn("term_full_repaint = 1;", handler)
        self.assertIn('"Refresh desktop"', session)
        self.assertIn("session_menu_items[SESSION_MENU_ITEMS]", session)
        # Dock pins mirror zd_paint_bar hit geometry.
        self.assertIn("session_dock_pin_rect(term_panel_w, term_panel_h, 0,",
                      handler)
        self.assertIn("session_dock_pin_rect(term_panel_w, term_panel_h, 1,",
                      handler)
        # Escape closes; full repaint clears after one pass.
        loop = region(session, "interactive desktop session ready.",
                      "\n#endif\n}")
        self.assertIn("ZEROOS_KEY_ESCAPE", loop)
        redraw = region(session, "static void term_redraw(void)",
                        "\n#endif\n\nint session_main")
        self.assertIn("term_full_repaint = 0;", redraw)



    def test_d73_window_chrome_glyphs_inside_and_hit_test_mirrors(self):
        paint = read("userspace/desktop/src/paint.c")
        # Glyphs anchored to the right edge, inside the title bar:
        # the historical close X overflowed 6 px past the window.
        self.assertIn("int32_t wx = r.x + r.w - 14;", paint)
        self.assertIn("wx - 58, r.y + 17, 10, 2", paint)
        self.assertIn("wx - 10, r.y + 13, wx - 2, r.y + 21", paint)
        self.assertNotIn("wx + 36", paint)
        session = read("userspace/session/session.c")
        chrome = region(session, "static int session_window_chrome",
                        "\nstatic void session_window_apply")
        self.assertIn("r->x + r->w - 27", chrome)  # close hit rect
        self.assertIn("r->x + r->w - 51", chrome)  # maximize hit rect
        self.assertIn("r->x + r->w - 75", chrome)  # minimize hit rect
        self.assertIn("dot_dx[3] = { 15, 37, 59 }", chrome)

    def test_d74_min_close_max_state_and_dock_reopen(self):
        session = read("userspace/session/session.c")
        self.assertIn("static int term_minimized, term_closed, term_maximized;",
                      session)
        self.assertIn("static int file_minimized, file_closed, file_maximized;",
                      session)
        # Composition + live text skip hidden windows (cert flags stay 0).
        self.assertIn("if (!term_minimized && !term_closed)", session)
        self.assertIn("if (!file_minimized && !file_closed)", session)
        self.assertIn("term_minimized || term_closed", session)
        # Maximized helpers return the dock-excluded full rect.
        self.assertIn("if (term_maximized) {", session)
        self.assertIn("if (file_maximized) {", session)
        # Focus never strands on a hidden window; dock pin reopens.
        apply_fn = region(session, "static void session_window_apply",
                          "\n/* Title-bar double-click tracking")
        self.assertIn("session_files_rect(term_panel_w, term_panel_h);",
                      apply_fn)
        dock = region(session, "static void session_dock_pin_activate",
                      "\nstatic void session_pointer_event")
        self.assertIn("file_closed = 0;", dock)
        self.assertIn("term_closed = 0;", dock)
        self.assertIn("file_minimized = 0;", dock)
        self.assertIn("term_minimized = 0;", dock)

    def test_d75_double_click_maximize_and_topmost_first(self):
        session = read("userspace/session/session.c")
        handler = region(session, "static void session_pointer_event",
                         "\nstatic int band_hits_rect")
        # Topmost (Files) hit-tested before Terminal.
        files_at = handler.index("session_rect_contains(&fw,")
        term_at = handler.index("session_rect_contains(&term_rect,")
        self.assertLess(files_at, term_at)
        # Chrome before drag/focus handling in both branches.
        self.assertIn("session_window_chrome(&fw,", handler)
        self.assertIn("session_window_chrome(&term_rect,", handler)
        # Double-click toggles maximize with fresh geometry.
        self.assertIn("session_title_double_click(0, ev)", session)
        self.assertIn("session_title_double_click(1, ev)", session)
        dbl = region(session, "static int session_title_double_click",
                     "\nstatic void session_terminal_press")
        self.assertIn("now - title_click_tick[which] <= 50U", dbl)
        self.assertIn("dx <= 8 && dy <= 8", dbl)



if __name__ == "__main__":
    unittest.main(verbosity=2)
