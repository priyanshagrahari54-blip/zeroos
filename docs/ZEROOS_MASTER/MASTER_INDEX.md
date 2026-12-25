## 2026-12-17 — D-73..D-75: window chrome (min/close/maximize), double-click zoom, topmost-first hit-testing

- Scope: remaining offered desktop slice after D-70..D-72 — real window controls. Both windows now support minimize, close and maximize (button + title-bar double-click), hit-testing is topmost-first, and the dock pins reopen/restore hidden windows. No 93-item stage-ledger counts change (74 of 93, 19 open). The other dock icons (mail/calendar/photos/settings) still have no windows: no painters exist for them in `paint.c`, so their apps need a content-design slice rather than plumbing (recorded honestly, unchanged behaviour).
- D-73 (chrome glyphs inside + mirrored hit-test): `zd_paint_window` drew its close X 6 px beyond the window's right edge (`wx + 36` with `wx = r.x + r.w - 30`), so the glyph floated over the wallpaper and would have been off-panel entirely for a maximized window. Glyphs are now anchored inside the title bar (24 px pitch ending 14 px from the edge), and the session hit-test mirrors both painted sets: right-edge min/max/close rects and the left traffic dots (close/minimize/maximize). All six controls are functional on both windows.
- D-74 (minimize/close/maximize state + dock reopen): per-window `minimized/closed/maximized` state (zero in the certification flavour, so battery composition is unchanged apart from the D-73 glyph placement). Composition and the live terminal overlay skip hidden windows; maximized rects are the dock-excluded full panel from the shared helpers, with drag/resize disabled while maximized and previous geometry restored automatically on unmaximize. Focus fix-up never strands keyboard focus on a hidden window while the other is visible. Dock pin clicks now reopen a closed window at default geometry (offsets reset), restore a minimized one, or focus a visible one.
- D-75 (double-click zoom + topmost-first): hit-testing now resolves the topmost painted window first (Files paints over Terminal; previously a click on the overlap region operated the Terminal beneath). Title-bar double-click (500 ms / 8 px from kernel event timestamps) toggles maximize on both windows; the existing single-press drag is unaffected because the second press is detected before drag routing. Press routing moved into per-window helpers (`session_terminal_press`/`session_files_press`), chrome actions into `session_window_chrome`/`session_window_apply`.
- Guards: `tools/test_info_audit_regressions.py` pins D-73/D-74/D-75 (41 tests; D-67/D-70 title-bar asserts repointed at the press helpers). Both session flavours + `paint.c` compile `-Werror` clean; generated docs regenerated and both script gates (`test_final_gap_audit.py`, `test_lock_inventory.py`) run explicitly pre-commit.

## 2026-12-17 — D-70..D-72: desktop windows fully interactive (Files drag/focus, resize, context menu, dock pins)

- Scope: follow-up to D-67 (mouse cursor + Terminal drag only). Both painted windows are now real interactive surfaces and the duplicate rect formulas are gone. No 93-item stage-ledger counts change (74 of 93, 19 open); pointer behaviour is verified by host guards + compile, CI guest gates assert serial markers (desktop pixels/mouse motion are not guest-observable in CI today).
- D-70 (Files drag + focus semantics): Files was painted but inert, and shell keys went to the Terminal no matter what was clicked. `session_files_rect()` is now the single source for the Files rect (composition, hit-testing and repaint bands all consume it); its title bar drags, its corner resizes, and clicking it focuses it — `term_focused` parks shell key input while Files holds focus, with a sky accent border around the focused window and a "Click Terminal to type" hint drawn in the Files title bar so the parked keyboard is never a mystery. Any Terminal interaction (or the dock terminal pin, or the context menu) returns focus.
- D-71 (corner-drag resize + shared rect helpers): both windows resize from their bottom-right 14 px handle (Terminal min 180x140, Files min 200x150, panel-clamped), with the previous rect saved into the repaint set so old pixels are always restored. The Terminal rect formula existed twice (composition + `term_window_geometry`) and could desync under drag/resize; both now consume `session_terminal_rect()`, and with all offsets zero the helpers reproduce the historical layout bit-for-bit (certification battery unchanged).
- D-72 (right-click context menu + dock pins): right press opens a 180 px menu at the cursor (Focus Terminal / Focus Files / Refresh desktop) with hover highlight and band-clipped text; left press activates an item or dismisses-and-falls-through, Escape dismisses, and Refresh forces one full-panel repaint. The dock bar's pinned folder/terminal tiles now focus their windows (hit rects mirror `zd_paint_bar`'s layout math); the other tiles remain inert because their apps have no windows yet (honest no-op, unchanged).
- Guards: `tools/test_info_audit_regressions.py` pins D-70/D-71/D-72 (38 tests). Both session flavours compile `-Werror` clean; full python sweep 453 OK; `make check` EXIT=0; generated docs unchanged (no kernel line shifts).

## 2026-12-17 — D-67..D-69: mouse interaction, thermal DTS feeder, Wi-Fi enumeration skeleton

- Scope: the three remaining slices offered after the D-63..D-66 desktop pass — pointer input in the production session, a production thermal sensor feed, and a Wi-Fi driver skeleton — implemented as first slices with fail-closed honesty rules. No 93-item stage-ledger counts change (74 of 93, 19 open): the thermal and Wi-Fi items still need physical sensors/adapters and tested drivers, and QEMU evidence alone never ticks them.
- D-67 (mouse cursor + window interaction): the production interactive loop dropped every non-key event, so the PS/2 mouse (IRQ12 -> `mouse_decoder` -> pointer events) moved nothing. The loop now routes `ZEROOS_INPUT_KIND_POINTER` to a session handler: relative motion (device y-up negated to screen y-down) moves an arrow cursor clamped to the panel, painted black-outlined over the desktop composition in the band path (band-checked writes; the previous cursor rect and previous window rect join the repaint set so old pixels are always restored). The primary button pressed on the Terminal title bar drags the window (offset clamped on-panel, applied identically in composition painting and `term_window_geometry`); a press in the body focuses without dragging. Certification flavour is untouched (offsets zero, no pointer handling), so battery pixel contracts still hold.
- D-68 (thermal sensor first slice): zone0 had policy but no production producer. A feeder task now samples the Intel digital thermal sensor (CPUID.6 bit 0 + IA32_THERMAL_STATUS MSR 0x19C, pure decode in `thermal_core` with host checks) every ~2 s and feeds `thermal_report(1, ...)`. Absent/invalid sensors (non-Intel parts, QEMU's qemu64) are never reported as invalid samples — `thermal_report(0, ...)` forces CRITICAL + shutdown, which is right for a mid-run sensor failure but wrong for "this machine has no DTS", so unknown temperature leaves zone0 at its last state. TjMax is assumed 100 C (documented in `thermal_dts_decode`); the AML `_TMP` feed remains future work.
- D-69 (Wi-Fi enumeration skeleton): a deferred detect task (PCI enumeration runs inside the storage task) scans the PCI table for WLAN candidates (known vendor/device table + generic class 02/80 in `wifi_core`, host-checked) and registers them in the production registry with tested=0, logging each candidate and the totals. No driver binds and no radio is touched; the claimed count stays zero per the staging clause, so the Wi-Fi ledger item remains open until a real driver is tested on hardware.
- Guards: `tools/test_info_audit_regressions.py` pins D-67/D-68/D-69 (35 tests); `tests/thermal_core_test.c` (29 checks) and `tests/wifi_core_test.c` (56 checks) cover the pure decoders/matcher. Generated LOCKING/gap-closure docs regenerated.

## 2026-12-17 — D-63..D-66: ISO desktop boot made usable (panel cap, fatal battery, inverted colours, invisible shell)

- Scope: user-reported from a real ISO boot — desktop showed only a small corner piece, nothing responded, colours/lines came out inverted. Root-caused to four independent defects in the boot-to-desktop path (post-ledger findings D-63..D-66, following the HIGH D-01/D-02 and MEDIUM/LOW/PERF/INFO ledger passes below). No 93-item stage-ledger counts change (74 of 93, 19 open); CI guest gates never caught these because they assert serial markers, not pixels or production-path survival.
- D-63 (panel cap): the session strip buffer capped panels at 1366 px (`SESSION_PANEL_MAX_W`), so every wider display (1920-class panels included) silently got no desktop paint at all — only the 320x200 contract-test window in the corner. Strips are now 16 rows over a 4096 px cap: 256 KB, less memory than the old 1366x64 geometry, covering every common panel; wider panels are still refused honestly with a serial diagnosis.
- D-64 (fatal battery in production): the ~2000-line certification contract battery ran in the production session too and every failure exited the only session process (the kernel launcher does not respawn it), freezing the already-painted desktop with input dead — the paint-first comment already anticipated contract stalls on real hardware, but the contracts stayed fatal. The battery (steps 3-5 + policy contracts) is now certification-only (`ZEROOS_BOOT_CERTIFICATION`, which is what CI's boot gate boots); production goes display-adopt -> paint -> interactive terminal. Production boot smoke assertions (interactive-ready marker, no panic, stays alive) are unaffected.
- D-65 (inverted colours): `fb_validate_geometry` ignored the Multiboot2 tag's red/green/blue positions and every kernel pixel path hardcoded BGR byte order, so RGB-order scanouts rendered with red/blue swapped. Channel positions/fields are now validated (sane disjoint permutation; anything else degrades to serial-only as before) and kernel-private; splash, console, probe and readback all convert through them. DISPLAY_PRESENT's source contract is now uniformly XRGB8888 words at every depth with per-pixel kernel conversion (`display_present_request_valid` stride floor is width*4; host test updated), instead of assuming native-packed rows that garbled 16/24bpp boots. The kernel present-probe preload now supplies XRGB words so the boot readback contract round-trips through the real conversion.
- D-66 (scribbled desktop, invisible shell): the kernel serial-console mirror kept drawing boot/session text over the painted desktop forever, and shell I/O went only to serial (invisible without a cable). After the first full-width present at y=0 the mirror now stops (`fb_mark_desktop_owned`), and the production session mirrors `say()` output into a live terminal model rendered into the desktop's Terminal.app window (band repaints: deterministic composition + text clipped to the window body, prompt/echo/backspace handled). Keyboard shell I/O is now visible on the panel; pointer events remain unhandled in the interactive loop (honest limitation, unchanged).
- Guards: `tools/test_info_audit_regressions.py` (32 tests) pins D-63/D-64/D-65/D-66; `tests/display_core_test.c` pins the new stride contract. Generated LOCKING/gap-closure docs regenerated.

## 2026-12-17 — D-62: timed-wait ownership checkpoint flake root-caused and fixed (candidate)

- Scope: the one-off CI panic seen on the first attempt at `9a08e3c` (`ZEROOS PANIC: timed wait queue/deadline ownership invalid`, task id=32, `wait_queue=0`, `sleep_armed=1`; identical-code rerun passed) is root-caused and fixed here. This is a post-ledger finding (D-62), following the HIGH D-01/D-02 and MEDIUM/LOW/PERF/INFO ledger passes below; no 93-item stage-ledger counts change (74 of 93, 19 open).
- Root cause: the task-table checkpoint (`task_validate_table_at`, invoked under `task_lock` by `task_debug_validate`) validates the timed-wait ownership invariant under `task_lock` alone, but `wait_queue_pop_locked` (`kernel/wait.c`) cleared `task->wait_queue` under `queue->lock` only — before `task_wake` (called by `wait_queue_wake_one`/`wait_queue_wake_all` while holding `queue->lock`) takes `task_lock` to disarm the sleeper and mark it RUNNABLE. A checkpoint landing in that window observed BLOCKED + ARMED + `sleep_armed=1` + `wait_queue=NULL` and panicked. The scheduler-transition exemption at the top of the slot loop does not cover this case: the owner is the task itself (armed by `task_prepare_block_until` and already sleeping), not a current task mid-transition.
- Fix: defer the `wait_queue` unlink to the same lock that the checkpoint validates under. `wait_queue_pop_locked` no longer clears `task->wait_queue` (it unlinks the node from the queue list only); `task_wake` clears the link under `task_lock` in the same critical section as the disarm + RUNNABLE transition; the deadline-stale fallbacks in `wait_queue_wake_one`/`wait_queue_wake_all` clear it for entries that were already expired/dis-armed (checkpoint-consistent for those). A checkpoint under `task_lock` therefore cannot observe ARMED-with-no-queue mid-wake. The prepare-side window (ARMED + `sleep_armed` + BLOCKED + transition with IRQs disabled before the push) is unchanged and was never the observed shape.
- Guard: `tools/test_info_audit_regressions.py::test_d62_wake_unlink_deferred_under_task_lock` (28 tests total, CI pre-install) pins all three clear sites and the pop site's no-clear.

## 2026-12-17 — Boot-sequence coverage closure: kernel_main fully reviewed, no defects (candidate)

- Scope: V8 recorded `kernel/kernel.c`'s boot sequence as the only large file with merely partial (V4-era) coverage. `kernel_main` and its self-test entry points have now been read end-to-end (following the HIGH D-01/D-02 and MEDIUM/LOW/PERF/INFO ledger passes below), closing that coverage gap. No code defect was found and no code changed; this section is the review record.
- Findings of the review (all sound): the fatal-on-failure discipline is consistent — CPU/FPU init, Multiboot2 magic, recovery command-line self-test, memory (zero-pages), GDT, VMM, APIC probe + ACPI invariant, lock-rank/deferred-reclaim/ABI/proc-accounting self-tests, ISR ABI self-test, power-core self-test, entropy, ASLR, verification core, SMP startup and its recovery contract all panic on failure. The void self-tests (`memory_self_test`, `gdt_self_test`, `sync_self_test`, …) panic internally on every failed check, so discarding their (absent) returns at the call site is safe. The deliberately non-fatal calls are exactly the documented degrade contracts: `fb_capture_boot_descriptor`/`fb_init` (framebuffer-less boot continues), `acpi_discover` (missing FADT only loses S5), `input_init` (serial-reported degradation). The recovery branch checks every subsystem init, `recovery_boot_start` panics via `recovery_fail` if its task cannot be created, and the branch can never fall through into desktop bring-up. `boot_stack_guard_ok()` is a real check: `boot/boot.S` plants its magic at the bootstrap stack bottom before calling `kernel_main`. Two apparent smells verified benign: the second `deferred_reclaim_init()` in the recovery branch (queue is empty at both call sites — nothing can enqueue before the scheduler start gate), and the "remote TLB full-flush acknowledgement self-test passed" line (the flush-ack exercise runs inside `smp_startup_self_test` in all builds; the certification-only per-page test prints separately after running).
- Ledger unchanged: 74 of 93, 19 open (all physical-hardware or unimplemented-subsystem items, per the verification sweep recorded below).

## 2026-12-17 — Post-audit verification sweep: 19 open items re-surveyed, annotations corrected (candidate)

- Scope: with the 61-item V18 audit ledger fully re-signed (HIGH D-01/D-02, MEDIUM, LOW, PERF/INFO passes below), all 19 open stage-ledger items in `ZEROOS_10_STAGE_HARDENING.md` were re-surveyed for sandbox tickability. Verdict: **none tickable from the sandbox** — every open item needs physical hardware (G560 runs, physical HDD/panel/adapters, real GPU), an unimplemented subsystem (GPU driver/shader engine, hardware decode, Wi-Fi device driver, thermal sensor feed/AML, real Android workloads), or is an explicit release-gate statement that closes only with physical release evidence (security-suite-green and release-evidence items say so in their own annotations). Ledger unchanged: 74 of 93, 19 open.
- Fix-safety spot verification (this session's audit-pass changes): the D-22 TLB change rests on shootdown publication snapshotting `online_mask` under `tlb_lock` — re-verified at `kernel/tlb.c` (`targets=online_mask&~self` inside the slot lock at both issue sites), so unregister-vs-issue is atomic and the relaxed refusal cannot strand a waiter that is actually targeted. The G560 measurement probe (`kernel/g560_measure_probe.c` + core gauge) got a fresh-eyes review: sample accounting, mean/peak/min seeding, poll budgets and the fail-closed collector contract are consistent; no live defect found.
- Annotation accuracy: two open-item annotations in `ZEROOS_10_STAGE_HARDENING.md` described blockers that no longer exist and are corrected in place (items themselves remain open): the G560 item now credits the measurement producer (probe + collector + CI guest gate) while recording that no physical run has produced accepted evidence; the reboot/recovery item no longer claims "no recovery boot path" — `kernel/recovery_boot.c` exists and is guest-tested (`make iso-recovery` / `recovery-boot-test`, stage6 cert), and only the repeated physical cycles are missing.

## 2026-12-17 — Post-fix audit pass: PERF/INFO findings re-verified, fourteen fixed (candidate)

- Scope: re-audit of the remaining V18 ledger entries — the 1 PERF item (D-13) and 26 INFO items (D-07, D-10, D-11, D-14, D-17, D-22, D-24, D-25, D-28, D-29, D-33, D-36, D-37, D-38, D-39, D-40, D-44, D-47, D-48, D-49, D-50, D-54, D-55, D-56, D-57, D-61) — against current code, completing the HIGH (D-01/D-02), MEDIUM and LOW passes recorded below. Fourteen were still live (D-24/D-55 share one root cause) and are fixed in this pass; the rest were already fixed in tree. No ledger count changes: the 93-item stage ledger is untouched (74 of 93, 19 open). With this pass the entire 61-item V18 audit ledger (2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 26 INFO) is re-verified and re-signed.
- D-13 (fs_mmap past-EOF guard wrap; the PERF slot): **was still open; fixed here**. `fs_mmap` (`kernel/storage/fsyscall.c`) computed `(length+4095)/4096` before any bound, so lengths near 2^64 wrapped to a tiny page count that passed the MAX_PAGES check, and the EOF test added caller-controlled `offset + pages*4096` unchecked. Length is now bounded by `ZEROOS_MMAP_MAX_PAGES*4096` before rounding, and the EOF test is wrap-safe (`offset > end_limit || pages*4096 > end_limit - offset`). Note: the V7/V8 cumulative tables label this slot "D-13 string compare loops", which matches no section in any report; the canonical D-13 (V2/V3) is this fs_mmap wrap. The kernel's only bounded string compare, `kstrneq`, is a limit-bounded byte loop — the safe shape for non-terminated bounded buffers — and stays as is.
- D-17 (`vmm_map_page` leaks empty intermediate tables): **was still open; fixed here**. The function now records which hierarchy levels it created and unwinds them bottom-up on late failure via `vmm_prune_empty_table` (unlink + `page_free` only when the table is present, not huge, and all-zero), instead of leaking a page per failed map.
- D-22 (AP startup-failure racing a shootdown): **was still open; fixed here**. `tlb_unregister_current_cpu` (`kernel/tlb.c`) no longer refuses merely because *some* request is busy: publication snapshots `online_mask` under `tlb_lock`, so a CPU absent from the live `target_mask` is safe to unregister even mid-request. `smp_ap_fail` (`kernel/smp.c`) additionally retries the unregister briefly (10M relax iterations) so an IPI ack in flight can land before parking, instead of discarding the result with `(void)` and stranding the waiter.
- D-24/D-55 (`capability_drop_locked` duplicated identical branches): **was still open; fixed here**. The count==0 split carried byte-identical bodies (V15 rediscovered it as D-55); collapsed to the single unconditional path in `kernel/ipc.c`. (D-24's scancode half — `scancode_decoder_init` clearing only the old 128-entry table — was fixed by the D-01 resize to 256.)
- D-25 (`nvme_admin` consumes completions without the queue lock): **was still open; fixed here**. The poll loop claimed CQEs lock-free and advanced `cq_head` even for foreign completions, so concurrent admin callers could consume each other's results. Completions are now claimed under `q->lock`, checking `cid == ours` before advancing the head; a foreign CQE is left for its owner.
- D-28 (MSI always targets the BSP): **was still open; fixed here**. `pci_msi_address` (`kernel/pci.c`) hard-coded `cpu_local_for_id(0)`; it now round-robins across online CPUs at enable time, spreading device interrupt delivery instead of serialising everything onto CPU 0.
- D-29 (`audio_ring` SPSC assumption undocumented): **was still open; documented here**. `kernel/audio_core.h` now states the single-producer/single-consumer contract explicitly.
- D-33 (`ramdisk_create` leaks all pages when `block_register` fails): **was still open; fixed here**. The registration-failure branch in `kernel/storage/ramdisk.c` freed nothing; it now frees every data page and falls through the shared `fail:` cleanup (pointer array + log), exactly like the allocation-failure paths.
- D-36 (production desktop dies on one input error): **was still open; fixed here**. The production session loop (`userspace/session/session.c`) returned `fail("persistent input wait", …)` on any non-EINTR `zeroos_input_wait` error, ending the sole desktop for the boot (the kernel launcher does not respawn it). Transient errors are now logged rate-limited, yielded on, and retried; the error counter resets on the next successful wait.
- D-38 (`zd_url_parse` never clears `reject_reason`): **was still open; fixed here**. `ZD_URL_R_NONE = 0` joins the enum and is installed at entry; every failure path overwrites it with its specific reason, so success no longer reports a stale reason from a reused struct.
- D-39 (cert freshness gate only in stage9): **was still open; fixed here**. `require_binary` in `tools/cert_lib.sh` now refuses (with a rebuild hint) any test binary older than any kernel/userspace/tests C source or header — stage9's `-nt` loop generalised to every stage that executes binaries. The Makefile path is unaffected (phony recipes rebuild first); direct invocation against a stale artifact now fails closed.
- D-54 (`net_tcp_input` undocumented `-2`): **was still open; documented here**. `kernel/net_transport.h` now specifies the full return contract of `net_tcp_input` (`1` consumed, `0` no-op, `-1` error/unhandled, `-2` out-of-sequence in ESTABLISHED → drop silently) and `net_tcp_timeout`.
- D-56 (`shmem_process_revoke` returns hardcoded 0): **was still open; fixed here**. It now counts revoked capabilities and returns the count, mirroring `ipc_process_revoke` (`kernel/shmem.c`).
- D-57 (`shmem_grant` silently downscopes partial rights): **was still open; fixed here**. Granting now requires the requested rights to be a subset of the source capability's, else `-ZEROOS_EPERM` — mirroring `ipc_grant_rights` instead of masking and allocating a reduced cap the caller cannot distinguish from a full grant.
- Verified already fixed in tree (pinned here, no code change): D-07 (reap harvests `exit_status` under lock before any teardown step; claim/cancel keeps the status re-readable, `kernel/process.c` + `kernel/syscall.c`); D-10 (the no-rollback contract of `vmm_unmap_range` is now documented at the function; sole direct caller checks the return); D-11 (second capability-alloc failure drops the first cap and destroys both endpoints, `kernel/ipc.c`); D-14 (Multiboot2 handoff uses 32-bit movs, which zero-extend RDI/RSI by construction, `boot/boot.S` — now commented); D-37 (DHCP xid from `random_u64()` with a tick-mix fallback, `kernel/net_nic.c`); D-40 (`zj_write_batch` checks alloc/add results, frees on failure, returns the first error, `kernel/storage/zjfs.c`); D-44 (ksnprintf width parsing saturates at a size-derived limit with overflow-safe accumulation, `kernel/kstring.c`); D-47 (subsumed by the D-03 SYS_WAIT rewrite: timeouts above INT64_MAX are EINVAL and expiry uses unsigned elapsed ticks — no signed deadline cast remains, `kernel/syscall.c`); D-48 (`zeroos_block_sector_size_valid` enforces 512 ≤ sector_size ≤ 4096 and `zeroos_block_request_sector_count` compares in 64-bit before narrowing, host-tested in `tests/block_validation_test.c`); D-49 (`shmem_process_revoke` preflights every mapping — object state, per-page translate, aggregate resident count — before the first PTE mutation, so EBUSY implies nothing changed, `kernel/shmem.c`); D-50 (the stray backtick-named duplicate `kernel/memory.c\`` is long gone from the tree); D-61 (stages 6–8 pair their source markers with `require_symbols` link-time proof — stage6 on `zeroos.elf`, stage7 on `desktop-tests`, stage8 on `compat-tests` — and stage9's freshness loop covers desktop and include headers).
- Guard: `tools/test_info_audit_regressions.py` (27 tests, CI pre-install step) pins all 27 invariants fail-closed, mirroring the HIGH/MEDIUM/LOW guards.
- Residual risk, stated explicitly: this pass completes the V18-ledger re-signing (61 findings: 2 HIGH, 7 MEDIUM, 25 LOW, 1 PERF, 26 INFO — every entry now has a fix or a verified-fixed record with a guard pin); it is not a fresh full-system audit, and no hardware certification is asserted by this pass.

## 2026-12-17 — Post-fix audit pass: LOW findings re-verified, eleven fixed (candidate)

- Scope: re-audit of the 25 LOW entries in the V8/V14/V18 ledgers (D-06, D-08, D-09, D-12, D-15, D-16, D-18, D-19, D-20, D-21, D-23, D-26, D-27, D-30, D-31, D-32, D-35, D-42, D-43, D-45, D-46, D-52, D-53, D-59, D-60) against current code, following the HIGH (D-01/D-02) and MEDIUM passes recorded below. Eleven were still live and are fixed in this pass; twelve were already fixed in tree and are now pinned; D-32 is a deliberate, documented divergence (below). No ledger count changes: the 93-item stage ledger is untouched (74 of 93, 19 open).
- D-08 (TLB late-IPI panic + fixed spin budget): **was still open; fixed here**. `tlb_handle_ipi` (`kernel/tlb.c`) returns 1 (benign) when the calling CPU is no longer a target — the shootdown already retired before the IPI was taken — and the interrupt handler (`kernel/interrupts.c`) panics only on a genuine protocol error (-1). `request_remote_wait`'s budget rises from 1,000,000 to 100,000,000 PAUSE spins (seconds-scale); expiry still poisons the mailbox and fails hard, preserving the D-02 contract (the HIGH guard's budget pin updated accordingly; the separate slot-lock 1,000,000-spin bound is unchanged).
- D-12 (IST stack guard never read): **was still open; fixed here**. The guard words written at each IST stack base (`kernel/gdt.c`) are now verified at CPU bring-up (a word that does not stick fails `gdt_init_cpu` closed) and read on the fatal-exception path: `halt_exception` reports `gdt_ist_guard_clobbered_mask` as an exception-stack-overflow diagnostic.
- D-15 (Android resident double-count): **was still open; fixed here**. `zandroid_pause_app` (`userspace/compat/src/android.c`) now releases resident accounting (saturating subtract + zero, mirroring stop/crash), so a PAUSED -> start cycle no longer adds the new heap size on top of the stale one in `total_resident_bytes`.
- D-16 (`zj_rec_fill` had no bounds check): **was still open; fixed here**. The helper (`kernel/storage/zjfs.c`) now refuses sub-header records and clamps the name copy to `rec_len - 8` even if a future caller breaks the pre-check invariant its current callers all satisfy; the length byte and zero-fill follow the clamped copy, keeping the record structurally consistent.
- D-19 (GDT64 data descriptor L-bit): **was still open; fixed here**. `boot/boot.S` GDT64 data entry `0x00af92000000ffff` set L (bit 53) on a data segment (SDM: L=1 is code-only); restored to `0x00cf92000000ffff` (G=1, D/B=1, L=0), matching the runtime GDT from `gdt_set_data`. (The V2-flagged original constant already had L=0; the `0xaf` variant is what introduced it.)
- D-20 (exec stack unterminated-string overread): **was still open; fixed here**. Both string loops in `exec_build_stack` (`kernel/exec.c`) now reject a string that reaches the workspace end without a NUL with `-ZEROOS_E2BIG` before the `++length` that would have read one byte past `strings[]`. Unreachable via `exec_copy_string` today; the scan is now defensively clamped to match.
- D-23 (IOAPIC re-route destination while unmasked): **half-fixed; completed here**. `apic_route_legacy_irq` (`kernel/apic.c`) wrote the destination register before the masked low-half write — despite its comment — leaving a window where a previously unmasked entry delivered the old vector to the new CPU. Order is now mask, retarget, publish.
- D-26 (ramdisk LBA wrap): **was still open; fixed here**. `ramdisk_peek`/`ramdisk_poke` (`kernel/storage/ramdisk.c`) used wrappable `lba + sectors` and unchecked `start_lba` addition; both now check addition overflow and use a wrap-safe `sectors > total || lba > total - sectors` comparison.
- D-30 (forced unmount vs transient inode holders): **was still open; fixed here**. `vfs_unmount` (`kernel/storage/vfs.c`) now refuses with `-SE_BUSY` (clearing `VFS_SB_DYING`, freeing nothing) while any inode of the superblock is still held beyond the root's own reference — checked before the root is dropped or any slot freed. Force may bypass a writeback error, never a live holder.
- D-31 (rename cycle-walk silent give-up): **was still open; fixed here**. The `vfs_rename` parent walk (`kernel/storage/vfs.c`) now fails with `-SE_INVAL` when 4096 parents are walked without reaching the root (corrupt/cyclic `fs_parent` chain) instead of proceeding with a half-checked guard.
- D-52 (stage6 cert greps never-called wrappers): **was still open; fixed here**. `tools/stage6_security_update_recovery_cert.sh` now also requires `net_fw_decide` — the live enforcement path called from `kernel/net_stack.c` — in both its source-marker and linked-symbol lists, so unwiring live firewall enforcement fails the cert again.
- Verified already fixed in tree (pinned here, no code change): D-06 (SYS_EXIT performs exactly one `cpu_irq_exit()` before `thread_exit`, `kernel/syscall.c`); D-09 (`vmm_space_destroy_preflight` validates owned leaves and root-active state before any detach/free, `kernel/vmm.c`); D-18 (timed IPC waits sleep on `wait_queue_prepare_until(deadline)`, no 1-tick polling, `kernel/ipc.c`); D-21/D-43 (`kfmt` magnitude via `(uint64_t)(-(value + 1)) + 1ULL`, no INT64_MIN negation, `kernel/kstring.c`); D-27 (framebuffer probe rejects width 0 and every pixel path bounds-checks `x >= width`, `kernel/fb.c`); D-35 (`rtl8139_attach` releases rx/tx buffers on partial allocation; early returns precede any allocation, `kernel/net_nic.c`); D-42 (`zandroid_translate_path` uses the package grammar, a safety check and bounded `za_append`, `userspace/compat/src/android.c`); D-45 (`zd_term_row_text` reserves a whole UTF-8 unit plus NUL before copying, empty cells emit a space, `userspace/desktop/src/term.c`); D-46 (`validate_boot_load` in `tools/build_iso.py` and `boot_image_extent` in `tools/verify_iso.py` both fail closed on over-declared boot extents); D-53 (`kernel/scheduler_stress.c` is the live Stage-1 soak — `scheduler_stress_start`/`poll` called from `kernel/kernel.c` under `ZEROOS_TEST_SCHEDULER_SOAK` — the dead exports from the finding no longer exist); D-59 (stages 6-10 all source `cert_lib.sh` and resolve via `cert_resolve_build`; re-verified behaviorally with an absolute build path); D-60 (stage9 uses the anchored `require_symbols` helper; the unanchored `grep -F` is gone).
- D-32 (`open("/x/.")` EINVAL): **documented deliberate divergence**. The `want_parent` final-component branch in `vfs_resolve` rejects `.`/`..` because that path serves create/unlink/rename-style operations where they are never valid targets; the simplification is now commented as such at the site (`kernel/storage/vfs.c`). No in-tree caller depends on POSIX resolution there.
- Guard: `tools/test_low_audit_regressions.py` (24 tests, CI pre-install step) pins all 25 invariants fail-closed, mirroring the HIGH/MEDIUM guards.
- Residual risk, stated explicitly: this pass re-verifies the LOW ledger and fixes the eleven live items; it is not a fresh full-system audit — PERF/INFO entries are unchanged and stay tracked in `AUDIT_REPORT_V18.md` — and no hardware certification is asserted by this pass.

## 2026-12-17 — Post-fix audit pass: MEDIUM findings re-verified, D-51 fixed (candidate)

- Scope: re-audit of the seven MEDIUM entries in the V18 audit ledger (`61 = 2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 26 INFO`, `AUDIT_REPORT_V18.md`) against current code, following the HIGH D-01/D-02 pass recorded below. This section is the re-signing record; the historical findings text below is unchanged. No ledger count changes: the 93-item stage ledger (`ZEROOS_10_STAGE_HARDENING.md`) is untouched (74 of 93, 19 open); these audit findings are tracked here and in `AUDIT_REPORT_V18.md`.
- D-03 (wait-time wrap): **verified fixed**. `kernel/syscall.c` SYS_WAIT rejects `timeout > 0x7fffffffffffffff` with EINVAL, captures one start tick, and expires on the unsigned elapsed comparison `(timer_ticks()-start_tick) >= timeout`; `kernel/deadline.h` bounds timeouts to the signed half-range so unsigned subtraction is unambiguous across tick wrap (host `deadline-test` in `make check`). The old signed `(long long)(deadline - now) <= 0` test is gone.
- D-04 (cert markers grep source): **verified fixed, helper surface completed this pass**. `tools/cert_lib.sh:require_marker` matches comment-stripped source, `require_compiled` requires the literal in linked-artifact bytes, `require_symbols` anchors whole symbols, and the runtime half is asserted against captured serial output (`tools/boot_test.sh`, `tools/*_guest_test.sh`). The previously dangling `require_runtime_marker` helper (referenced in a comment, never defined) is now implemented in `tools/cert_lib.sh` and behaves fail-closed on absent markers and missing logs; pinned by `tools/test_cert_runtime_evidence.py` and the new guard below.
- D-05 (Android package path traversal): **verified fixed**. `userspace/compat/src/android.c:za_valid_package_name` enforces a dot-separated ASCII identifier grammar (segments start alphabetic; later characters alphanumeric/underscore; at least one dot; bounded NUL scan) and is applied at install (`zandroid_install_apk`) and lookup, so `/`, `\` and `..` segments can never reach the `<storage_root>/data/<package>/...` splice.
- D-34 (DHCP FAILED absorbs errors): **verified fixed**. `kernel/dhcp_core.c:dhcp_client_tick` treats `DHCP_FAILED` as a backoff state, not a terminal one: entering FAILED arms `deadline = now + interval`, and the next tick at/after the deadline restarts discovery via `dhcp_client_start` and returns `DHCP_ACTION_DISCOVER`. Host regression `tests/dhcp_client_test.c` (D-34 blocks).
- D-41 (ZJFS credit invariant): **verified fixed**. `kernel/storage/zjfs.c:zj_begin` refuses `credits > txn_max` with `-SE_NOSPC` before any commit or metadata write, and the truncate path derives/clamps credits from `txn_max`; the mid-operation `zj_bdirty` abort that reported success is unreachable through over-reservation.
- D-51 (IPv6 firewall ignores rule direction): **was still open; fixed in this pass**. `kernel/firewall.c:net_fw_check_ipv6` overwrote `flow.dir = rule->dir` inside the per-rule loop, making `fw_match_common`'s direction guard compare the rule against itself — OUT-only ALLOW rules authorized inbound IPv6 packets (dynamically proven in V13, and re-proven here: the new host regression aborts on the old code). Fix: the packet direction (`ZD_FW_IN`, set once) is never overwritten. Evidence: regression block in `tests/net_stack_test.c` (OUT-only TCP/UDP ALLOW rules now DENY inbound IPv6; IN rules still ALLOW), run in `hardware-core-test` (`net-stack-test`).
- D-58 (fsck fail-open): **verified fixed**. `kernel/storage/zjfs.c:zjfs_check` sets the sticky `ZJ_STATE_ERROR` flag when a repair leaves fatal findings and returns `-SE_UCLEAN` whenever `report->fatal > 0`, so the read-write mount gate refuses corrupt metadata instead of writing on top of it (boot self-test `mg_fatal_fsck_case`, host mirror, `tools/test_zjfs_fsck_fail_closed.py`).
- Guard: `tools/test_medium_audit_regressions.py` (9 tests, CI pre-install step) pins all seven invariants fail-closed, mirroring `tools/test_critical_audit_regressions.py`.
- Residual risk, stated explicitly: this pass re-verifies the seven MEDIUM fixes (one fixed here), it is not a fresh full-system audit — LOW/PERF/INFO ledger entries are unchanged and stay tracked in `AUDIT_REPORT_V18.md` — and no hardware certification is asserted by this pass.

---

## 2026-12-21 — ZJFS fatal-fsck fail-closed and stage-cert evidence hardening (candidate)

- Audit D-58 (medium): `zjfs_check()` in `kernel/storage/zjfs.c` returned success whenever the scan completed, even when the report counted fatal findings (unrepairable structural damage), and a `repair=1` attempt cleared nothing while the next read-write mount proceeded on top of the damage. The scan now maps fatal findings onto `-SE_UCLEAN`, and a repair that leaves fatal findings keeps the sticky `ZJ_STATE_ERROR` flag set (persisted in the superblock) so the mount gate forces read-only; a repair with zero fatal findings still clears ERROR. Evidence: boot self-test `mg_fatal_fsck_case` in `kernel/storage/test_fs_malicious.c` (checksum-flip the root inode, assert `zjfs_check(dev,1) == -SE_UCLEAN`, fatal > 0, remount is read-only, restore), host mirror `tools/storage/malicious_images.py:case_fatal_fsck`, `tools/storage/zjfs.py` CLI `fsck --repair` sets `STATE_ERROR`, audit harness `audit_v17_zjfs_fuzz.c` case H now asserts fail-closed, source guard `tools/test_zjfs_fsck_fail_closed.py`, and `docs/ZEROOS_MASTER/ZJFS.md` §7.
- Audit D-04 (medium): stage certification gates proved a runtime property with a source-text grep, which a comment or unreachable code satisfied. `tools/cert_lib.sh:require_marker` now matches comment-stripped source (`tools/cert_strip_comments.py`), a new `require_compiled` helper requires the milestone literal to be present in the linked kernel/session image bytes, and stages 1–6 pair the boot milestones with that proof; the same milestones are asserted against captured guest serial output by `tools/boot_test.sh` (`tools/boot_milestones.txt`), the gate that actually executes kernel code. Guard `tools/test_cert_runtime_evidence.py` (wired into the Build workflow and `make check`).
- Audit D-59 (low): stages 6–10 joined `$repo_root/$build_dir` by hand, so an absolute `BUILD=` produced a doubled path and every stage failed to find its binaries when run directly. Stages 7–10 now source `tools/cert_lib.sh` and resolve the build tree with `cert_resolve_build`, matching stages 1–6. Verified by running every stage with an absolute build directory (`/tmp/absbuild`).
- Audit D-60 (low): stage 9 proved a linked NLP symbol with `grep -F " T $symbol"`, an unanchored substring match that also accepts a prefixed sibling. It now uses the anchored `require_symbols` helper (whole-symbol match on `nm -g --defined-only`), and the shared helper's anchoring is pinned by the guard.
- Audit D-61 (info): stages 6–8 accepted a raw source grep with no link-time proof, and stage 9's freshness gate compared the desktop test binary only against `userspace/desktop/src/*.c`. Stages 6–8 now require their enforcement points as linked symbols in the kernel ELF / desktop / compat binaries, and stage 9's `-nt` staleness loop also covers `userspace/desktop/include/zeroos/desktop/*.h` and `userspace/include/zeroos/*.h`. Guard `tools/test_stage_cert_evidence_strength.py`.
- Documentation: `docs/ZEROOS_MASTER/ZJFS.md` §7 states the fatal-fsck fail-closed contract and the ERROR-stays-set rule.
- Local only: native `make -o iso BUILD=build elf` and `make -o iso BUILD=build check` pass, all ten stage cert scripts pass against `build/` and against an absolute build directory, and the new guards plus the existing ZJFS/storage host suites pass. Exact-head Build, Stage 1, QEMU and hardware runs remain pending; no hardware or Stage-10 claim is changed.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop/input certification; Stage 2 IPC lifecycle. Audit D-58, D-04, D-59, D-60 and D-61 are fixed in code on this candidate pending CI. Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-21 — DHCP retry recovery and ZJFS credit bound (candidate)

- Audit D-34 (medium): `dhcp_client_tick()` in `kernel/dhcp_core.c` treats retry exhaustion as terminal only until a backoff deadline. Exhausted discovery/request sets `DHCP_FAILED` with `deadline = now + interval`; the next tick at or after the deadline restarts discovery through `dhcp_client_start()` and reports `DHCP_ACTION_DISCOVER`. Lease expiry and renew/rebind retries also keep a backoff deadline, so a host booted ahead of its DHCP server, or one that loses its link, recovers without a reboot. Host regression `tests/dhcp_client_test.c` (D-34 blocks) and source guard `tools/test_dhcp_recovery_contract.py` (wired into the Build workflow and `make check` as `dhcp-recovery-test`).
- Audit D-41 (medium): `zj_begin()` in `kernel/storage/zjfs.c` now refuses a reservation above `txn_max` with `-SE_NOSPC` before touching metadata (it previously committed and returned success, letting `zj_bdirty` abort the filesystem mid-operation). `zj_truncate_blocks()` derives its credits from `txn_max` and shrinks the chunk so a small journal commits in bounded transactions instead of aborting. Evidence: in-tree boot self-test `tf_credit_bounds` (journal 16 refuses an over-size create and stays fsck clean; journal 64 chunks a 100-block truncate with commits, no abort, fsck clean), boot milestone in `tools/boot_milestones.txt`, `tools/stage3_storage_cert.sh` marker, and source guard `tools/test_zjfs_credit_bound_contract.py`.
- Documentation: `docs/ZEROOS_MASTER/ZJFS.md` §5 and §6 state the hard credit bound and chunked truncate; `docs/ZEROOS_MASTER/NETWORKING.md` §4.9a states the retry/backoff/expiry recovery contract with its evidence row.
- Local only: native `make -o iso BUILD=build elf` and `make -o iso BUILD=build check` pass, as do the two new guards and the existing ZJFS/DHCP host tests. Exact-head Build, Stage 1, QEMU and storage-persistence runs remain pending; no hardware or Stage-10 claim is changed.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop/input certification; Stage 2 IPC lifecycle. Audit D-05, D-34, D-41 and D-40 are fixed in code (D-05 on main, D-34/D-41 on this candidate pending CI). Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-17 — Post-fix audit pass: HIGH D-01/D-02 verified resolved (candidate)

- Scope: re-audit of the two HIGH entries in the V18 audit ledger (`61 = 2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 26 INFO`, `AUDIT_REPORT_V18.md`) against current code, closing the "ledger never re-signed / no post-fix audit pass recorded" gap carried in `ZEROOS_10_STAGE_HARDENING.md` Stage 10. This section is the re-signing record; the historical findings text below is unchanged.
- D-01 (PS/2 E0 scancode out-of-bounds write): **verified fixed**. `kernel/scancode_core.c` masks the break bit (`byte &= (uint8_t)~SC_BREAK`) before forming `index = (extended ? 0x80U : 0U) | byte`, so the index spans 0x00..0xFF exactly, and `SCANCODER_TABLE_SIZE` is 256 (`kernel/scancode_core.h`); every `down_codes[]` access goes through that masked index. Evidence: exhaustive make/break sweep added to `tests/scancode_core_test.c` (all base and E0 codes; E0+0x48 -> index 0xC8 was the reported OOB case), clean under ASan/UBSan locally, plus source-invariant guard `tools/test_critical_audit_regressions.py`.
- D-02 (TLB shootdown acknowledgement spin with interrupts disabled): **verified fixed**. `kernel/tlb.c` publishes under `tlb_lock` and waits in `request_remote_wait` with no lock held at all three call sites (the unlock immediately precedes the wait); the wait is bounded (1,000,000 PAUSE spins), a timeout poisons the mailbox and returns -1 rather than succeeding silently, and `request_slot_lock` refuses to spin at all when the caller entered with interrupts clear (IF check), so an IRQ-off waiter cannot starve a remote handler. Evidence: structural assertions in `tools/test_critical_audit_regressions.py`; long-run SMP evidence is the CI scheduler soak + race-stress gates (four-vCPU stress exercises remote shootdowns) on this revision — exact-head Build/Stage 1 remain the arbiters.
- Residual risk, stated explicitly: this pass re-verifies the two HIGH fixes and pins them with regression guards. It is not a fresh full-system audit — MEDIUM/LOW ledger entries are unchanged and stay tracked in `AUDIT_REPORT_V18.md` — and a long-duration soak on physical hardware remains the separate Stage 10 hardware item. No hardware certification is asserted by this pass.

---

## 2026-12-19 — SYS_WAIT timeout wrap-safety fix (candidate)

- Latest commit in the repository commit feed: `2a6b3cc84573605b0c3ea88c284513fb11e16a5e` (TLB shootdown wait-lock fix). Associated push workflows #50316196473 (Build) and #50316196395 (Stage 1) completed SUCCESS; duplicate associated runs #50316189363/#50316189239, #50316184442/#50316184316 and #50315988091/#50315988143 also completed SUCCESS. The integration did not expose per-step logs or a resolved main ref SHA, so no QEMU milestone count or release ISO digest is newly asserted.
- PR #81 merged as `b68275e75e2107484164be6966693e6e118b5df9`; its 256-entry PS/2 E0 scancode fix is integrated. Later commits include a terminal UTF-8 row-buffer fix and the TLB shootdown wait-lock fix; these do not establish physical hardware certification.
- Audit D-47 (PR #80 V8) identifies WAIT timeout values at/above 2^63 as immediately expiring because a signed conversion of an unsigned deadline delta is invalid after saturation. Candidate fix rejects values above INT64_MAX and measures elapsed unsigned ticks from a captured start tick, avoiding deadline overflow and signed casts.
- Candidate branch `fix/sys-wait-timeout-wrap-20261219` adds a source-contract regression and required Build workflow step. Exact-head CI, native build, QEMU/ISO and Stage 1 remain pending; no local execution is claimed.
- Remaining blockers: branch protection/required checks; scheduler 600-second SMP soak; physical Lenovo G560/device matrix; physical interrupted-write/power-loss recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical desktop/input certification; Stage 2 IPC lifecycle; medium audit items D-34, D-41 and D-05. Preserve the full Stage 0–10 product scope. No completion percentage increase.

---

## 2026-12-18 — extended PS/2 scancode index bounds fix (candidate)

- Current main remains `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`; latest main Build #2247 (run 49205272746) and Stage 1 #668 (run 49205272659) passed on 2026-12-14. Build job steps confirm native build, reproducible release gate, kernel verification, QEMU boot test, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, production boot smoke, diagnostic retention and release publication all succeeded. No newer main push run was returned by the repository API at this review.
- Main branch metadata reports `protected=false` and required status checks disabled.
- PR #80's 2026-12-18 audit reports HIGH D-01: `scancode_feed()` forms extended-key indices as `0x80 | scancode` but `down_codes` had only 128 entries; E0 arrow/key events therefore index beyond the array (e.g. 0xC8). This is a reachable kernel input-path out-of-bounds write.
- Candidate branch `fix/input-scancode-extended-index-20261218` changes `SCANCODER_TABLE_SIZE` to 256, matching the full 8-bit index namespace, and adds regression assertions for E0 right-Super make/break at index 0xDC plus exact table capacity. This is candidate code only; no implementation/boot claim until exact-head checks pass.
- Open release/engineering blockers: physical G560/device matrix; 600-second/four-vCPU scheduler soak; physical power-loss/interrupted-write recovery; ACPI S5/suspend-resume; standalone installer/recovery media; physical display/input certification; Stage 2 IPC semantics; branch protection. PR #79 separately reports an unresolved TLB shootdown acknowledgement spin with interrupts disabled (D-02); PR #78 carries ACPI S5 and package/lifecycle work; PR #77 carries the UI stack. These remain candidate work, not main capabilities.
- Preserve the full Stage 0–10 product scope. No completion percentage increase. Require candidate source regressions, native build, clean `make check`, QEMU, storage persistence, production ISO/smoke and Stage 1 before merge; then repeat on post-merge main and verify release digest.

---
> **Audit snapshot — 2026-12-16:** branch `arena/f6b6f951-zeroos`, HEAD `668b82bb6af7c91433ddbb1e87acf2a1a2e6316c`. Local ELF build, reproducibility, host-test evidence, and current limitations are summarized in [`ZEROOS_COMPREHENSIVE_AUDIT_2026-12-16.md`](./ZEROOS_COMPREHENSIVE_AUDIT_2026-12-16.md). No QEMU or physical-hardware validation was run locally. Entries below are historical evidence snapshots, not live status.
>
> **Stage 1 closure work:** active requirement/evidence ledger and tracked plan at [`STAGE_1_FINALIZATION_PLAN.md`](./STAGE_1_FINALIZATION_PLAN.md). This plan is not certification; guest, soak, and hardware gates remain open until observed.

> 2026-12-03: PR #66 merged as `d95c2f2` after exact-head Build #2125 (QEMU 3/3 × 121/121; storage persistence and production smoke) and Stage 1 #546 passed. Post-merge main Build #2136 / Stage 1 #557 are still running; release freshness remains pending. Main branch protection/recovery and physical hardware gates remain open.

> **2026-12-02 review:** PR #65 is merged as `b6b9857`; its Build #2111 and Stage 1 #532 passed. Main code `e906f6a` passed Build #2104 (QEMU 3/3 × 120/120, persistence, production smoke) and Stage 1 #525. Main post-doc Build #2113 / Stage 1 #534 were running at the initial review snapshot. Stable ISO remains `zeroos-e906f6a.iso` / `zeroos.iso` (12,392,448 bytes; SHA-256 `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8`). A new unvalidated candidate branch adds null-GUID/output guards to partition registration with a GPT runtime test; do not count it as merged or boot-certified. No completion estimate change.

> Main `e906f6a`: PR #64 block-priority validation fix merged. Candidate Build #2103 / Stage 1 #524 passed; post-merge main Build #2104 and Stage 1 #525 passed. QEMU 3/3 × 120/120, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production smoke passed.
>
> Current stable/versioned ISO pair `zeroos-e906f6a.iso` / `zeroos.iso`: 12,392,448 bytes each, matching SHA-256 `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8`.
>
> Main is unprotected (`protected=false`; required checks off). Preserve Stage 0–10 and all product requirements; no completion estimate increase.

Version: 5.22
Updated: 2026-12-01

## Current execution gate

- Main `e906f6a`: PR #64 is merged; post-merge Build #2104 and Stage 1 #525 passed. QEMU 3/3 × 120/120 and stable ISO digest are verified.
- Current stable/versioned ISO pair: `zeroos-e906f6a.iso` / `zeroos.iso`, 12,392,448 bytes, SHA-256 `3cc315962ebc8bca0e10f5b76d61d66940b93678804367bc871fe300562ce6c8`.
- The four-document synchronization is documentation-only and does not alter kernel code or the verified `e906f6a` release; keep Build and Stage 1 required on subsequent main updates.
- Main is not branch-protected. Configure required Build and Stage 1 checks.
- Preserve all Stage 0–10 requirements. No completion estimate increase for CI/docs/test work.


---

> 2026-11-30 main update: PR #61 merged as 8ffacae4eb40df4412cc9c1f113b66c935797bca after exact PR-head Build #2070 [46223270799] and Stage 1 #491 [46223270783] passed. Candidate QEMU: 3/3 boots, 118/118 milestones per boot; SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke passed. Post-merge main Build/Stage 1 and a new release asset pair remain pending; the currently verified dd0084b ISO is pre-merge and must not be attributed to the new code.

Version: 5.16
Updated: 2026-11-30

## Current execution gate

- Main code HEAD: 8ffacae4eb40df4412cc9c1f113b66c935797bca (PR #61 squash merge). PCI memory BAR decoding now rejects reserved/orphan encodings, validates 20/32/64-bit forms and probes 64-bit pairs atomically.
- Exact PR-head Build #2070 and Stage 1 #491 passed on 2f91cf4; these are candidate evidence, not post-merge main evidence.
- Require fresh post-merge main Build/QEMU and Stage 1, then publish and verify the stable/versioned ISO pair and SHA-256.
- Branch-protection state remains unverified through the integration (HTTP 403); verify required Build and Stage 1 checks in repository Settings.
- Preserve all Stage 0–10 product requirements. No completion estimate increase for CI/docs/test-only work.

---

> 2026-11-29 candidate exact-code validation: PR #61 code `3936afdc` passed Build #2066 [46222467702] including source regressions, native x86-64, `make check`, kernel verification, QEMU 3/3 × 118/118, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Stage 1 #486/#487 passed. PR Build skips release publication. Main `dd0084b` remains release-verified with SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`.

Version: 5.15
Updated: 2026-11-29

## Current execution gate

- PR #61 code validation is complete on `3936afdc`; do not merge until the latest docs-head Build and Stage 1 pass.
- Docs head `561a1ce`: Stage 1 #488/#489 passed; Build #2068 had passed source/tool/native build and was at `make check`. This refresh creates a new docs head and requires fresh exact-head checks.
- PR workflow does not publish a GitHub release. After merge, require fresh main Build/QEMU and release asset checksum verification.
- Branch-protection state remains unverified through the integration (HTTP 403). Verify required Build and Stage 1 protections in repository Settings.
- Preserve all Stage 0–10 requirements. No completion estimate increase for CI/docs/test-only work.

---

> 2026-11-29 candidate checkpoint: main `dd0084b` is release-verified (Build #2063, Stage 1 #484, QEMU 3/3 × 118/118, AHCI/NVMe persistence, production smoke). Stable/versioned pair `zeroos-dd0084b.iso` / `zeroos.iso`: 12,388,352 bytes, SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`. PR #61 code commit `3936afdc`: source contract, native build, `make check`, kernel verification and Stage 1 #486/#487 passed; Build #2066 QEMU Boot test still in progress, later storage/production gates pending.

Version: 5.14
Updated: 2026-11-29

## Current execution gate

- Main release freshness is closed for `dd0084b`; do not attribute PR #61 to main or the current stable ISO.
- PR #61 adds safe PCI memory BAR type decoding and correct 64-bit paired probing. Candidate source/build/host checks and Stage 1 pass; QEMU/storage/production acceptance is still pending.
- Merge only after exact-head Build/QEMU/storage/production and Stage 1 pass. Branch-protection state is unverified through the integration (HTTP 403).
- Preserve all Stage 0–10 requirements. Do not increase implementation estimate for CI, documentation, or test-only work.

---

> 2026-11-29 verified main snapshot: `dd0084bc41dd17aef4709663a312970942ceb162`. Build #2063 [46221448261] and Stage 1 #484 [46221448273] passed. Build #2063: QEMU 3/3 × 118/118, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, desktop/network smoke, release publication. Stable/versioned pair `zeroos-dd0084b.iso` / `zeroos.iso`, 12,388,352 bytes, SHA-256 `c8bc51b7ddf7035edd03ba2bcb317f152f3783bb4e310434358e0a8767c6c181`.

Version: 5.13
Updated: 2026-11-29

## Current execution gate

- Main release freshness is closed for `dd0084b`; the PCI BAR span/guard-page mapping fix is included in the boot-tested and released main snapshot.
- Candidate branch `fix/pci-bar-type-decode-20261129` addresses memory BAR type decoding and 64-bit BAR pair-probe ordering. It is not merged; exact-head source/host tests, Build/QEMU/storage/production, and Stage 1 must pass before merge.
- Branch-protection state is unverified through the integration (HTTP 403). Verify required Build and Stage 1 protections manually in repository Settings.
- Preserve all Stage 0–10 requirements. Do not increase implementation estimate for CI, documentation, or test-only work.

---

> 2026-11-29 verified update: Main Build #2058 (run 46099287994) and #2059 (run 46099433717) passed. Build #2059 on `1902c10` passed `make check`, kernel/ISO verification, QEMU 3/3 × 118/118, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production desktop/network smoke, and release verification. Stage 1 #479 passed on merge SHA `9b14e08`. Stable/versioned ISO pair `zeroos-1902c10.iso` / `zeroos.iso`: 12,388,352 bytes, identical SHA-256 `6535d989211d8cd4840b658b1d26d95daaa5b3c7f8298358e336ad95c6d2383a`.

Version: 5.12
Updated: 2026-11-29

## Current execution gate

- Current main docs HEAD: `1902c10a95cc044bf540f71da1909ab2daf450f7`; code-bearing main: `9b14e082df769a8225666a152affb4829c48894f`.
- P0 main build/QEMU/release freshness is closed for `1902c10`. Main Build #2059 log explicitly records 3/3 boots with 118/118 milestones each and stable ISO SHA equality.
- New candidate: PCI BAR mapping span/guard-page hardening on branch `fix/pci-bar-span-and-window-guard-20261129`; source regression, host arithmetic test, and full candidate CI are pending. Do not merge before exact-head Build/QEMU/storage/production and Stage 1 pass.
- Branch protection is not verifiable through this integration (protection endpoint 403; no rulesets returned). Verify manually in repository Settings.
- Preserve Stage 0–10 requirements. Do not increase implementation estimate for CI, docs, or test-only work.

---

> 2026-11-28 verified update: PR #59 merged as `9b14e082df769a8225666a152affb4829c48894f` after candidate Build #2057 and Stage 1 #478 passed. Candidate QEMU: 3/3 × 118/118; SMP4, NX-off, failed-IPI, storage persistence, production ISO and smoke passed. Post-merge main Build #2058 and Stage 1 #479 were running; stable release still targets `04732d7`. Main branch metadata reports unprotected; manual protection setup remains a release-integrity action.

Version: 5.12
Updated: 2026-11-29

## Current execution gate

- Code fix: block request lifecycle single-submit/ownership guard and immutable submitted DMA segments, merged in PR #59.
- Exact candidate evidence: Build #2057 [45930038783] and Stage 1 #478 [45930038835] passed; Build #2056 [45930033962] and Stage 1 #477 [45930033854] also passed on the same PR head.
- Main merge: `9b14e082df769a8225666a152affb4829c48894f`.
- Post-merge Build #2058 [46099287994] and Stage 1 #479 [46099287963] were in progress. Do not mark the merged SHA boot-certified until they pass.
- Release freshness: current stable/versioned asset `zeroos-04732d7.iso`; new ISO publication and hash verification are pending post-merge acceptance.
- Main is unprotected. Configure required Build + Stage 1 checks in repository Settings.
- Preserve all Stage 0–10 requirements. No completion percentage increase for CI, docs, or merge work.

---

> 2026-11-27 refresh: PR #59 head `e826ec4` passed Stage 1 #475 and #476. Build #2054/#2055 passed source regressions, native kernel build and kernel verification; both are currently at `make check`. QEMU/storage/production remain pending.

> 2026-11-27 exact evidence: Main Build #2023 / Stage 1 #444 remain PASS on ccf9399. PR #59 Build #2052 and PR Build #2053 failed at QEMU storage self-test line 437 (background admission reserve) after the new lifecycle/DMA/double-free milestones passed. Stage 1 #473/#474 passed. Boot artifact identifies a synthetic request-state cleanup leak in tb_duplicate_completion; cleanup fix and pool-baseline assertion committed, exact-head rerun pending.

> 2026-11-26 evidence update: PR #59 Build #2048/#2049 failed at the runtime free-pool test's total-capacity assumption. Commit #4a405175 fixed the runtime test, but Build #2050 then exposed the older source-contract test's stale `pool_size` expectation; Stage 1 #471 passed. The source guard is now synchronized; exact-head Build pending.

Version: 5.10
Updated: 2026-11-27

## Current candidate state

- PR #59 lifecycle implementation remains unmerged. Original candidate `355ba8d` passed native build, `make check`, kernel/ISO checks and Stage 1 #469/#470 but QEMU failed at `tb_double_free()` line 416 because it assumed every pool slot was free.
- Commit `4a405175` changed the runtime test to use the captured available free count, but Build #2050 failed before compilation because `tools/test_block_request_double_free.py` retained the old `count==disk->pool_size` contract. Stage 1 #471 passed.
- This follow-up updates that source regression to enforce `free_before`. New exact-head Build must run all source tests, build, `make check`, QEMU, storage and production acceptance before merge.

> Current evidence update — 2026-11-26: Main Build #2023 / Stage 1 #444 pass on `ccf9399`. PR #59 exact-head Build #2048 and PR Build #2049 failed in QEMU at the double-free test's incorrect `pool_size` assumption; Stage 1 #469/#470 passed. Follow-up adjusts the test to use baseline free count and awaits exact-head CI.

Version: 5.7
Updated: 2026-11-26

## Current main

- Main Build #2023 [45318242398] and Stage 1 #444 [45318242427] passed. QEMU 3/3 × 117/117, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production smoke passed.
- Stable/versioned `zeroos-ccf9399.iso` / `zeroos.iso`: 12,388,352 bytes, byte-identical; SHA-256 `0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7`. Legacy BIOS live ISO, not installer.
- PR #59 exact head `355ba8d`: Build #2048 and PR Build #2049 failed at `test_block.c:416` because the test expected all `pool_size` slots to be free. Stage 1 #469/#470 passed. Follow-up corrects the runtime regression to drain/restore the baseline free count; exact-head Build/QEMU is pending.
- No candidate merge or completion-percentage increase until all gates pass. Physical G560, scheduler soak, device/power-loss recovery, ACPI S5, installer and physical desktop input/display remain uncertified/unimplemented.

> Evidence correction — 2026-11-25: The 2026-11-24 pending snapshot below is superseded. Main Build #2023 and Stage 1 #444 passed on `ccf9399`; stable/versioned ISO pair verified. Candidate `fix/block-request-single-submit-lifecycle-20261125` is pending exact-head CI.

Version: 5.6
Updated: 2026-11-25

## Current main snapshot

- Build #2023 [45318242398](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242398) passed native x86-64, reproducible `make check`, kernel/ISO checks, QEMU 3/3 × 117/117 milestones, SMP4, NX-off, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO, desktop/network smoke and release.
- Stage 1 Scheduler #444 [45318242427](https://github.com/priyanshagrahari54-blip/zeroos/actions/runs/45318242427) passed. Stable/versioned ISO pair: 12,388,352 bytes, byte-identical, SHA-256 `0d991c2cc97382704221c3be2f07f6615dc3e028528e88fbe143d559a34265a7`. Optional pycdlib cross-check skipped; required ISO checks passed. Legacy BIOS live image; no installer.
- Code-bearing main `04732d7` (PR #58); docs HEAD `ccf9399`. Candidate `fix/block-request-single-submit-lifecycle-20261125` rejects duplicate submit and post-submit buffer mutation; runtime/source regression and milestone added, exact-head CI pending.
- Remaining: scheduler soak, physical G560/device/recovery, ACPI S5, installer/recovery, physical desktop input/display, later browser/media/AI/compatibility. Estimate ~43%; CI/docs not feature completion.

# ZEROOS — MASTER DOCUMENT INDEX

> Evidence correction — 2026-11-24 08:43 IST: main Build #2021 remains in progress; Stage 1 #442 was cancelled (not passed). Candidate Stage 1 #439 passed on the PR code commit. Re-run Stage 1 after Build #2021 if needed.


> Daily verification snapshot — 2026-11-24: PR #58 merged as `04732d7`. Candidate Build #2020 passed; post-merge main Build #2021 and Stage 1 #442 are in progress. New stable ISO publication remains gated on main validation.

Version: 5.6
Updated: 2026-11-23 (main Build #2013 / Stage 1 #434 / stable ISO verified; PR #58 Stage 1 #439 passed on current head; exact-head full Build pending).

## Current main snapshot — 2026-11-23

- Latest completed main Build #2013 on `af3e6bf` passed native build/check, kernel/ISO verification, QEMU 3/3 × 116/116, SMP4, NX-disabled, failed-IPI, AHCI/NVMe persistence, production ISO and desktop/network smoke. Stage 1 #434 passed.
- Stable/versioned `zeroos-af3e6bf.iso` and `zeroos.iso` are 12,384,256 bytes and byte-identical at SHA-256 `95cb636d08163b01a669dbd19088ebe02565985c710892176a52306df9552d3c`. Legacy BIOS El Torito live session; no disk installer.
- PR #58 candidate head `883a332` adds DMA physical-range overflow and segment-count bounds. Stage 1 #439 passed on exact current head. Build #2016 source regression/native/make-check/kernel verification passed only on predecessor `1a19769`; its QEMU was in progress. Exact-head Build #2018 pending; do not claim current-head QEMU/storage/production acceptance.
- Remaining: scheduler soak, physical G560/device/recovery, ACPI S5, installer/recovery and physical desktop display/input. Estimate ~43%; no CI/docs completion credit.

## Historical PR #57 candidate record — 2026-11-21 (superseded 2026-11-22)

- Main code commit `de3c44c` passed Build #1978 and Stage 1 #399; QEMU 3/3 × 115/115, SMP4, NX-disabled, failed-IPI, storage persistence and production smoke passed. Stable/versioned ISO SHA-256: `beb72531c7c52234bc6903c22f779c804fe2656d766f32fa81a5e2414468c0fd`.
- Candidate PR #57 adds a locked duplicate-free guard and a runtime full-pool uniqueness regression. Initial Build #1990 source regression passed but compilation failed on a struct-versus-pointer comparison; corrected to compare the pool element address.
- Corrected PR head `c253333` passed Stage 1 #420. Full corrected candidate Build #1999 completed successfully with 3/3 QEMU boots × 116/116 milestones, native build, `make check`, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production smoke. The candidate did not publish a release; post-merge main validation remains pending.

Historical update: 2026-11-20 (superseded by the 2026-11-22 main snapshot above).

## Current main snapshot — 2026-11-22

- Code-bearing main merge: `7d586d40ea80d52337403ec8e5ed9aef6f4c04a7` (PR #57 squash merge).
- PR #57 guards `block_request_free()` against duplicate free-list insertion: validate pool index/slot identity, FREE state and capacity under the root device lock. Runtime test drains the pool after a duplicate-free attempt and verifies pointer uniqueness and exact count restoration. Source regression: `tools/test_block_request_double_free.py`; guest milestone: `ZEROOS: block request double-free rejected without pool corruption.`
- Corrected candidate Build #1999 passed native x86-64 build, reproducible `make check`, kernel/ISO verification, QEMU 3/3 with 116/116 milestones, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Stage 1 #420 passed. Initial Build #1990 compile failure was corrected before #1999.
- Candidate Build #1999 did not publish a release (candidate event). Post-merge main Build/QEMU/Stage 1 for `7d586d4` and a fresh stable ISO are pending. Last verified release remains `de3c44c`, SHA-256 `beb72531c7c52234bc6903c22f779c804fe2656d766f32fa81a5e2414468c0fd`.
- Remaining gates: post-merge main Build and stable release; 600-second/four-vCPU scheduler soak; physical G560/device/recovery matrix; ACPI S5; standalone installer/recovery; physical desktop display/input; later browser/media/AI/compatibility. Overall estimate remains ~43%; CI and docs do not count as feature completion.

## Current main snapshot — 2026-11-20

- Code-bearing main merge: `de3c44c1a9e4711f49415381a348b8142ebb666d` (PR #56 squash merge).
- PR #56 prevents a stale block-watchdog pointer from timing out a different request after request-pool slot reuse. The watchdog now snapshots the per-submit sequence under the device lock; timeout claim validates sequence, STALL disposition, DISPATCHED state and in-flight membership under the same lock.
- Runtime regression forces same-slot reuse and replays the old sequence; source regression `tools/test_block_watchdog_reuse.py` is integrated before tool installation. Required boot milestone: `ZEROOS: block watchdog stale timeout snapshot ignored after request reuse.`
- Final candidate Build #1976/#1977 passed native build, reproducible `make check`, kernel verification, 3/3 QEMU boots with 115/115 milestones, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Stage 1 #397/#398 passed.
- Post-merge main Stage 1 #399 passed. Main Build #1978 has passed all source regressions, native x86-64 build, reproducible `make check`, and kernel-image verification; its QEMU boot-test step is in progress. Storage persistence, production smoke and release publication remain pending.
- The last stable/versioned ISO still identifies `6ef1fcb` at SHA-256 `b7afd71af0d5e8b0868ca4172061c28898dfe99050a4a3c91d2f8d2f3b2cabce`; it is not yet a release for `de3c44c`.
- Remaining gates: 600-second/four-vCPU scheduler soak; physical G560/device and recovery matrix; ACPI S5; standalone installer/recovery; physical desktop display/input; later browser/media/AI/compatibility. Overall implementation estimate remains ~43%; CI and documentation do not count as feature completion.

## Historical main snapshot — 2026-11-19 (superseded by 2026-11-20)

- Code-bearing main merge: `6ef1fcb550d6b1eff9b857cd6d67809d4d58336e` (PR #55 squash merge); this index update is documentation-only.
- PR #55 protects VFS superblock lifetime: forced unmount cannot bypass live open-file/mmap references. The runtime regression and source-contract test are merged.
- Exact candidate Build #1971/#1972 passed native build, reproducible `make check`, kernel verification, 3/3 QEMU boots with 114/114 milestones, SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO and desktop/network smoke. Stage 1 #392/#393 passed.
- Post-merge Stage 1 #394 passed. Main Build #1973 is running; source regressions have passed, while native build and post-merge QEMU/storage/release acceptance remain pending.
- The stable/versioned release still identifies `9935533` at SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`; it is not yet a release for `6ef1fcb`.
- Remaining gates: 600-second/four-vCPU scheduler soak; physical G560/device and recovery matrix; ACPI S5; standalone installer/recovery; physical desktop display/input; later browser/media/AI/compatibility. Overall implementation estimate remains ~43%; CI and documentation do not count as feature completion.

This is the navigation layer for the complete ZEROOS documentation set. `ZEROOS_ALL_IN_ONE_MASTER_SPEC.md` remains the canonical consolidated product/architecture specification. Stage 6-10 execution is split into dedicated production master documents so an implementation agent can work one stage at a time without losing cross-cutting requirements.

## Historical main and release acceptance — 2026-11-18 (superseded by 2026-11-19)

- Latest main HEAD is `a6fdbd1aaa6982888730b975358c368ef75161fa`; the commits after code-bearing merge `99355334375300383b7eeb1c956babfe3ab2db5c` are documentation-only.
- Post-merge main ZEROOS Build #1970 (run `44006506107`) and Stage 1 Scheduler #391 (run `44006506109`) both completed successfully on code-bearing commit `9935533`.
- Build #1970 passed the full configured regression suite, native x86-64 build, clean `make check`, kernel/ISO verification, three sequential QEMU boots with **113/113 required milestones per boot**, SMP4, NX-disabled compatibility, failed-IPI recovery, scheduler panic-diagnostics certification, AHCI/NVMe two-boot persistence, production desktop/network smoke, diagnostic retention and release publication.
- The Build log explicitly reports `boot_test: PASS - 3/3 boots reached every milestone`. The storage step completed its two-boot persistence checks; fsck reported clean results after replay. The production smoke required the interactive desktop-session marker and passed.
- The release workflow downloaded and byte-compared the versioned and stable ISO assets against the production image. `zeroos-9935533.iso` and `zeroos.iso` are both **12,384,256 bytes** with SHA-256 `e7024915fa4e8be008c56c5e944959ca6bff7c1b79ac16c7437e5f2e10383836`. Release notes identify `9935533`. This closes the P0 build/boot/stable-release gate for that code snapshot.
- The release is a **legacy BIOS El Torito live ISO**, not a standalone disk installer and not physical-hardware certification.
- New storage-safety candidate PR #55 (`fix/vfs-forced-unmount-live-refs-20261118`, code commit `92d4fa631fbcf147c772784822514d6de701f934`) prevents `force` from bypassing open-file/mmap busy checks in `vfs_unmount`. Its source regression passed in Build #1971 and #1972; Stage 1 #392 and #393 passed. At this documentation snapshot, push Build #1971 has passed native build, clean `make check` and kernel-image verification and is in the QEMU Boot test; PR Build #1972 has passed source regressions and native build and is in the reproducible `make check`. Both remain in progress; no candidate QEMU, storage-persistence or production-smoke result is claimed.
- Remaining independent gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; ACPI S5; standalone installer/recovery; physical desktop display/input. Browser/media/AI/compatibility remain later priorities. Overall estimate remains ~43%; CI and documentation do not count as feature completion.

## Historical VFS lifetime candidate — 2026-11-18 (merged 2026-11-19)

- Main-source review found that `vfs_unmount(path, force)` allowed `force=1` to bypass `sb->refcount` and mmap busy checks. It could continue to filesystem unmount and `block_close` while an open file still retained an inode/superblock pointer.
- PR #55 changes the rule: live file/mmap references always return `-SE_BUSY` before the mount is marked DYING. The existing force flag remains limited to the writeback-error path; it does not override reference safety.
- The boot-time VFS regression writes a payload to an open file, requires both normal and forced unmount to return EBUSY, then reads the same payload through the still-open file before closing it and performing a clean unmount.
- Required QEMU marker: `ZEROOS: VFS forced unmount refuses live references.` Source-contract regression: `tools/test_vfs_forced_unmount_refs.py`, wired exactly once before tool installation.
- Local focused fixture execution and Python syntax compilation passed. Exact candidate Build #1971/#1972 and Stage 1 #392/#393 are in progress/passed as stated above. Do not merge until a full Build reports successful `make check`, QEMU boot matrix, storage persistence and production smoke.

## Historical main verification — 2026-11-15 (superseded)

- Main includes PR #51 merge commit `4c36c2cf796bcedb9399b8488f431087441bc318`; exact tested PR head was `16660e532a7c32dcd648724e6214bbdb31b80275`.
- Build #1930 (run `43669231347`) and Stage 1 Scheduler #351 (run `43669231292`) passed on the exact PR head. Build #1930 verified native build/check, 3/3 QEMU boots with 111/111 milestones each, SMP4, NX-disabled, failed-IPI recovery, scheduler panic diagnostics, q35 AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke.
- Build #1930 was a PR event; release publication was skipped. A post-merge main Build and stable ISO byte comparison for `4c36c2c` are not yet verified.
- Last verified stable release remains `zeroos-129707f.iso` / `zeroos.iso`, SHA-256 `cfd4f2c57962fd139699445a1a28ce29120ac58b84019f70b747dcf1c6fdff38`; it must not be attributed to the new merge.
- The ISO verifier's optional `pycdlib` warning was incorrectly summarized as `THIS IMAGE WILL NOT BOOT`. PR #52 adds accurate warning/waiver classification and regression tests without weakening bootability checks; exact-head CI is pending.
- Open gates: post-merge main Build/release freshness; PR #52 full validation; 600-second scheduler soak; physical G560/device/power-recovery matrix; ACPI S5; standalone installer; physical desktop integration; then browser/media/AI/compatibility. Overall estimate remains ~43%; CI and documentation do not count as feature completion.



## Historical main verification — 2026-11-16 (superseded by 2026-11-18)

- Latest main HEAD: `a363dbed7d027351ab9f3cdfe22e3da9e016aab2` (PR #52 merged). Exact PR #52 head `c861709` passed Build #1942 and Stage 1 #363, including 3/3 QEMU boots with 111/111 milestones, SMP4, NX-disabled, failed-IPI recovery, AHCI/NVMe persistence and production desktop/network smoke.
- Post-merge main Build #1943 is in progress; Stage 1 Scheduler #364 passed on exact main SHA.
- The current stable/versioned assets `zeroos.iso` and `zeroos-4c36c2c.iso` match at SHA-256 `63e328cbe3672a31ced65d6b8e3483a06fa1efd70c66545d1d79381279e2559e`. This digest is verified for code-bearing snapshot `4c36c2c`; a fresh release publication for metadata merge `a363dbed` is pending.
- Candidate `fix/process-child-list-integrity-20261116` adds bounded child/sibling traversal, pointer/PID/generation/owner checks, count consistency and preflighted process unlink before destructive teardown. Its boot self-test covers invalid pointer, cycle and count mismatch; source regression and mandatory milestone are integrated.
- Candidate head `304562a58bb5a3e375cc3c975da4f3da12ddd309`: Build #1946 pending; Stage 1 #367 in progress. No QEMU result for the candidate is claimed.
- Priority order: candidate full Build/QEMU/storage/production; 600-second/four-vCPU soak; physical G560/device/power recovery; ACPI S5 and installer; physical desktop; then browser/media/AI/compatibility. Overall estimate remains ~43%.

## Historical snapshot — 2026-11-12 (superseded by 2026-11-13)

- Code-bearing main is `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9` (merged PR #47). Duplicate block completion is now guarded by in-flight membership and a lock-protected `BLOCK_REQ_COMPLETING` state, with runtime/source regressions and a required boot milestone.
- Candidate Build #1904/#1905 passed on the exact code-equivalent candidate tree: 3/3 QEMU boots, 108 milestones per boot, two-boot AHCI/NVMe persistence and production desktop/network smoke.
- Main Stage 1 #327/#328 passed. Main Build #1906/#1907 failed `make check` because GCC now diagnoses two fixed-size RFC 8439 string initializers under `-Werror=unterminated-string-initialization`.
- PR #48 fixes those test declarations and passes the reproducible check/kernel-image steps, but its Build #1908/#1909 fail first QEMU boot with #UD/#GP/triple fault at RIP `0x11a5db`; do not merge until the exact failing ELF is symbolicated and full QEMU/storage gates pass.
- Stable release remains `zeroos-1af592d.iso` / `zeroos.iso` (12,374,016 bytes, SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`); it is not verified for `2dac661`. P0 release freshness is open.
- 600-second scheduler soak and physical G560/device/power-recovery certification remain open. Overall estimate remains ~43%; CI and documentation do not count as feature completion.



## Historical snapshot — 2026-11-11 (superseded by 2026-11-12 evidence)

- Code-bearing main commit `1af592d300e648ffddb7e76f644d28d9156c34fb` passed Main Build #1901 and Stage 1 Scheduler #322. Latest main HEAD `af626f1e802f0c76bb87cb3f6e18392bf6c2c24a` is documentation-only.
- Main Build evidence: 3/3 QEMU boots, 107 milestones per boot, SMP4/NX-disabled/failed-IPI/scheduler diagnostics, two-boot AHCI/NVMe persistence, production ISO and production desktop/network smoke.
- Stable and versioned ISO assets match at SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`; legacy BIOS El Torito live image, not an installer.
- Candidate PR #47 code SHA `abac8c3c027416755102d44f2a5301c0be1372a9` adds in-flight membership validation, a `BLOCK_REQ_COMPLETING` claim state, deterministic runtime regression and CI source contract. Stage 1 #325/#326 passed; full Build #1904/#1905 are pending without jobs, so QEMU validation remains pending.
- 600-second scheduler soak and physical G560/device/power-recovery certification remain open. Overall implementation estimate stays ~43%; no completion credit for CI/docs alone.


## Source-of-truth hierarchy
1. `ZEROOS_ALL_IN_ONE_MASTER_SPEC.md` — canonical consolidated system/product specification.
2. `ZEROOS_MASTER_ROADMAP.md` — authoritative execution order and stage gates.
3. `STAGE_6_SECURITY_UPDATE_RECOVERY_MASTER.md` — Stage 6 execution contract.
4. `STAGE_7_GPU_MEDIA_BROWSER_APPS_MASTER.md` — Stage 7 execution contract.
5. `STAGE_8_WINDOWS_ANDROID_GAMING_MASTER.md` — Stage 8 execution contract.
6. `STAGE_9_ZERO_AI_ECOSYSTEM_PERFORMANCE_MASTER.md` — Stage 9 execution contract.
7. `STAGE_10_CERTIFICATION_RELEASE_MASTER.md` — Stage 10 certification/release contract.
8. `ZEROOS_MASTER_IMPLEMENTATION_PROMPT.md` — implementation-agent operating contract.
9. `ZEROOS_MASTER_CONTRACT_AND_FEATURE_EXPANSION.md` — cross-cutting engineering/product contract.
10. `ZEROOS_VISUAL_DESIGN_THEMES_AND_APP_SUITE.md` — canonical visual themes, desktop/tablet adaptation and first-party app UX contract.
11. `ZEROOS_ZERO_RENDER_IDLE_ARCHITECTURE.md` — mandatory zero-render idle, retained-surface, damage-driven presentation and optional-animation architecture.
12. `ZEROOS_LENOVO_G560_REFERENCE_PROFILE.md` — Lenovo G560 hardware capability profile, resource targets, HDD optimization, thermal/audio/Bluetooth and complete UI token/behavior profile.
13. `DESIGN_UI_UX.md` — UI/UX design-system summary.
14. `ZEROOS_MASTER_BLUEPRINT.md`, `PRD.md`, `ARCHITECTURE.md`, `TECHSPEC.md`, `RULES.md`, `AGENTS.md`, `PHASES.md`, `MEMORY.md`, `VALIDATION.md` and subsystem specifications — supporting source documents.

## Stage 6-10 rule
Stages are dependency gates, not feature-quality levels. Every stage starts with the intended production architecture. No placeholder implementation may be introduced solely to move the stage number.

## Reference PDF audit — 2026-10-26

`ZEROOS_REFERENCE_PDF_AUDIT_AND_ADOPTION_MATRIX.md` records the initial disposition of the 100-item and 120-item optimization catalogues plus the operating-system reference PDFs. It separates safe-to-adapt concepts from unsafe defaults, hardware-dependent techniques, and upstream components requiring license/ABI/security review. Two PDFs uploaded in commit `5f0d1a3a012d1f397e9d5561f5081109ced1e521` still need content-level extraction; the audit does not claim their text was reviewed. The 220 optimization entries still need an individually numbered disposition ledger. No implementation percentage increases from this documentation work.

## Full completion directive

`ZEROOS_MASTER_IMPLEMENTATION_PROMPT.md` includes the full-repository directive for stages 0–10 and all documented features. Follow the dependency order: reproducible build/boot, kernel and userspace correctness, storage integrity, real hardware paths, desktop/apps, security/recovery, ZERO AI, compatibility, then measured release certification. The directive is a work contract, not evidence that these features are implemented. Latest evidence snapshot: `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`; latest roadmap: `ZEROOS_MASTER_ROADMAP.md`.

## Universal execution loop
AUDIT -> DESIGN -> IMPLEMENT -> TEST -> STRESS -> MEASURE -> DOCUMENT -> INTEGRATE

## Universal production gate
A feature is not complete because it parses, detects hardware, has a UI, passes a host test, or has a design. Completion requires real enforcement/operation plus relevant positive, negative, boundary, concurrency, fault, resource and recovery evidence; CI/QEMU/hardware evidence where applicable; measured resource/performance behavior; and synchronized documentation.

## Feature lifecycle
STOPPED -> DORMANT -> WARM -> ACTIVE -> THROTTLED -> SUSPENDED -> DORMANT/STOPPED

Installed != loaded != running != active. Dormant features must not create unnecessary continuous CPU/GPU/network work.

## Stage map
| Stage | Focus | Dedicated plan |
|---|---|---|
| 6 | Security, package trust, transactional updates, snapshots, recovery | `STAGE_6_SECURITY_UPDATE_RECOVERY_MASTER.md` |
| 7 | GPU, compositor acceleration, media, browser, native apps | `STAGE_7_GPU_MEDIA_BROWSER_APPS_MASTER.md` |
| 8 | Windows, Android, compatibility, gaming | `STAGE_8_WINDOWS_ANDROID_GAMING_MASTER.md` |
| 9 | ZERO AI, automation, ecosystem, performance/regression | `STAGE_9_ZERO_AI_ECOSYSTEM_PERFORMANCE_MASTER.md` |
| 10 | Hardware certification, soak, release gates | `STAGE_10_CERTIFICATION_RELEASE_MASTER.md` |

## Visual/product system
`ZEROOS_LENOVO_G560_REFERENCE_PROFILE.md` specializes the system for the Lenovo G560 reference envelope: 1366x768, legacy Intel/NVIDIA graphics variants, 5400-RPM SATA HDD behavior, thermal/fan policy, audio/Bluetooth, eye protection, multitasking and the complete Aurora Legacy UI profile. `ZEROOS_VISUAL_DESIGN_THEMES_AND_APP_SUITE.md` defines the premium but resource-aware visual direction: rounded glass-like materials with solid fallbacks, Dynamic Capsule, adaptive ZERO Bar/dock, desktop/hybrid/tablet layouts, UHD/high-DPI behavior, theme catalog, motion levels, first-party app suite and per-app resource/accessibility contracts. `ZEROOS_ZERO_RENDER_IDLE_ARCHITECTURE.md` adds the stronger requirement that an unchanged visible scene produces no new software/GPU frame; animation is optional and event/pacing driven. `DESIGN_UI_UX.md` is the concise UI/UX design-system reference.

## Cross-cutting requirements
See `ZEROOS_MASTER_CONTRACT_AND_FEATURE_EXPANSION.md` for boot/firmware, hardware certification, networking, packages, SDK, observability, accounts, backup/recovery, privacy, supply-chain security, accessibility/i18n, virtualization, power-loss testing, performance/compatibility labs, ZERO AI safety and additional product features.

## Boot/release truth (2026-10-18)

ZEROOS has a native x86-64 kernel and QEMU boot certification infrastructure, but is not a 100%-complete consumer OS. PR #16 was merged as `d6b58292df7e00b4b2f15ba22f3a0405035ee549`. Commit `a72c171d` expanded the full-completion directive but changed documentation only. A status lookup returned no entries for that commit; run the clean release gate and verify main CI. Use `tools/release.sh` for the full gate. Physical G560 support, standalone installer, full dynamic linker, production browser/media, Windows/Android runtimes, and the full ZERO AI execution stack remain open. Never equate a passing marker/host test with real subsystem support.

## Documentation synchronization
When implementation changes a contract, update the closest subsystem document and the affected master/roadmap/stage plan in the same change. Never mark an item implemented without evidence.


## Current implementation status
The live percentage/evidence snapshot is maintained in `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`. The latest reviewed estimate remains ~43% (Stage 1 92%, Stage 2 84%, Stage 3 48%, Stage 4 43%, Stage 5 44%, Stage 6 22%, Stage 7 15%, Stage 8 13%, Stage 9 16%, Stage 10 10%). These are engineering estimates, not certification or source-line percentages; documentation maturity and CI pass counts do not increase implementation.

## Release pipeline status — 2026-10-24
The main-only stable ISO publishing guard is under review on `fix/stable-iso-main-only-20261024`. The workflow regression test is `tools/test_release_publish_guard.py`. Candidate workflow #1429 and documentation-synchronized head workflow #1435 passed; post-merge `main` and stable release-asset verification remain pending. See `VALIDATION.md` and `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`. This change does not certify additional OS functionality.

### Candidate CI update — 2026-10-24
Workflow #1429 passed on candidate head `0f17ee1d8da6ea606bb43070faa6514000ed3a84`, including the new release-policy regression and production QEMU smoke test. The stable release upload was correctly skipped for a PR event. This does not establish merged-main or published-release verification; see `VALIDATION.md`.


## Production boot diagnostics — 2026-10-24
The release candidate adds unconditional upload of production serial/QEMU/debug logs when boot smoke tests fail. Regression coverage lives in `tools/test_production_boot_diagnostics.py`; see `VALIDATION.md` for the pending exact-commit CI gate. This improves diagnosis only and is not additional OS feature evidence.

### Workflow test invocation uniqueness — 2026-10-24
The release-policy regression script now also asserts that CI invokes it exactly once, preventing duplicate or missing guard checks. The production-diagnostic retention check remains separate; CI for the exact corrected commit is pending.

## Release artifact integrity — 2026-10-24
- The release workflow's main-only publication guard and production diagnostic retention are already present on `main`.
- Candidate follow-up adds ordered download and byte-for-byte verification that the mutable `zeroos.iso` release asset matches the production ISO boot-tested in that workflow. See `VALIDATION.md` and `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` for validation state and limitations.

## Evidence navigation update — 2026-10-25
- PR #20 merged as `34010187ef16b4a71b476a22c782cabf4558dc06`, adding stable bootable ISO byte-integrity verification to the main-only release workflow.
- Candidate CI #1464 passed the full available QEMU/storage/production smoke gates; release publication was skipped on the PR event as intended.
- Post-merge `main` workflow and live stable-asset verification are still pending confirmation. See the 2026-10-25 entry in `VALIDATION.md` and `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`.

## Release alias rollback hardening — 2026-10-26
- Candidate branch `fix/stable-iso-rollback-20261026` adds fail-safe restoration/removal for a failed stable ISO update.
- See `VALIDATION.md` for regression assertions and evidence. Candidate workflow #1484 passed the build/QEMU/storage/production smoke gates; main-push publication and live stable-asset verification remain pending. This is release-pipeline hardening, not additional kernel or desktop functionality.


## Complete implementation and bootable release contract

- [ZEROOS_ALL_FEATURES_IMPLEMENTATION_AND_BOOTABLE_RELEASE_CONTRACT.md](./ZEROOS_ALL_FEATURES_IMPLEMENTATION_AND_BOOTABLE_RELEASE_CONTRACT.md) — mandatory execution plan for all 10 stages, native bootable ISO acceptance gates, all ZEROOS product requirements, traceability for both uploaded optimization catalogs (220 entries total), safe/adaptive optimization policy, AI permission boundaries, performance measurements, recovery, and evidence-based completion status.


## Low-level optimization catalogs (separate source-derived references)
- [`LOW_LEVEL_SYSTEM_OPTIMIZATIONS_CATALOG_100.md`](./LOW_LEVEL_SYSTEM_OPTIMIZATIONS_CATALOG_100.md) — separate 100-feature catalog covering storage, memory, CPU/scheduling, networking/IPC and hardware management.
- [`LOW_LEVEL_SYSTEM_NETWORK_BROWSER_CATALOG_120.md`](./LOW_LEVEL_SYSTEM_NETWORK_BROWSER_CATALOG_120.md) — separate 120-feature catalog with storage, memory, CPU, network/IPC and low-RAM browser optimization guidance.

These documents transcribe and technically qualify the two supplied PDF catalogs. They are design/evaluation inventories, not proof that every item is implemented. Linux-specific APIs/settings and hardware-dependent optimizations must be adapted, capability-gated, security-reviewed and benchmarked for native ZEROOS.


## External reference audit — 2026-10-26
- [EXTERNAL_REFERENCE_AUDIT_2026-10-26.md](./EXTERNAL_REFERENCE_AUDIT_2026-10-26.md) — audit of six uploaded PDFs (four distinct reference families), with adopt/adapt/reject decisions, safety caveats, G560/2 GB policy, import/licensing workflow, and implementation order. This is an audit document, not an implementation claim.

## Library research and selective reuse — 2026-10-26

- `EXTERNAL_REFERENCE_AUDIT_2026-10-26.md`: findings from the PDF/reference audit; two uploaded hardware/kernel PDFs still require full content extraction.
- `LIBRARY_REUSE_AND_INTEGRATION_PLAN.md`: maps reusable libraries and ideas to ZEROOS subsystems, labels candidates vs actual imports, defines license/provenance/testing gates, and inventories the user's Library research bundles. **No third-party component is marked imported merely because it appears here.**
- `LOW_LEVEL_SYSTEM_OPTIMIZATIONS_CATALOG_100.md` and `LOW_LEVEL_SYSTEM_NETWORK_BROWSER_CATALOG_120.md`: catalogues supporting the adoption ledger.

Priority is still boot/release gate → kernel/userspace lifecycle correctness → storage integrity → native interactive session → carefully isolated third-party ports → browser/media/compatibility/AI expansion. Research documentation does not raise implementation completion.

## Current review note — 2026-10-27
- Release publishing has a candidate guard ensuring final release notes are updated only after the stable ISO alias has passed byte-for-byte comparison with the production ISO from the same run.
- Regression coverage is in `tools/test_release_publish_guard.py`. Current candidate branch: `fix/release-notes-verify-order-20261027`; exact CI is pending.
- See `VALIDATION.md` and `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` for the known successful main workflow SHA and the limits of that evidence. Do not infer current-HEAD CI status from an earlier run.

## Evidence update — 2026-10-27
- PR #24 release-note ordering correction is merged to `main` as `1cd514b641d148b4094c0de524925dbd323b92eb`.
- Candidate workflow #1553 passed build, clean `make check`, QEMU boot, storage persistence, production desktop/network smoke, and release-policy/diagnostic regression gates. Release publication was skipped for the PR event.
- Remaining verification: post-merge `main` workflow and the live stable ISO's byte identity against the production image from that run. Do not raise completion estimates based on this workflow-only fix.


## Current CI and boot-gate evidence — 2026-10-28

- Latest reviewed `main`: `7c45183332f895ad778f08b98458f580b18a0067`; its exact-head CI status is not available from the current lookup.
- Last inspected completed main run #40491492164 belongs to `b1c848f193940bfd18691f942daf6e32d0dae210`, passed build/QEMU/storage/production smoke and release publication, and verified the stable ISO SHA-256 `9d9c5594a4669936e2ac37320a025365018b785768f73d6d52aebfb56a818529`.
- Boot-gate integrity candidate: `fix/boot-gate-fail-closed-20261028`; shared QEMU gate and inline CI boots now require expected timeout status, fresh logs and long-mode debug markers. Regression test `tools/test_boot_gate_fail_closed.py` is wired into CI. Candidate CI remains pending; no completion increase is claimed.

## Current engineering queue — 2026-10-28

- Latest `main` ref: `731e9e8856976beb2e717eef169ded72f4917741`; exact-head CI status was not returned, so current CI remains unverified.
- New candidate: `fix/scheduler-affinity-offline-race-20261028`. `task_set_affinity` now rechecks that at least one requested CPU is online and not offlining while holding `task_lock`, before changing affinity. A policy self-test and boot milestone cover the offline-mask rule; `tools/test_task_affinity_offline_race.py` checks the guard ordering and CI wiring.
- Exact candidate head `8fe3ee0a97788b762e990ef253238eb51c49b008` passed ZEROOS Build workflow #1610 and Stage 1 Scheduler CI #31: clean check, repeated QEMU, scheduler fault, AHCI/NVMe persistence, production ISO and desktop/network smoke all passed. Release publication was skipped on the PR event. The fix is verified in candidate CI but not merged; current-main CI and live release-asset verification remain open.
- Release blockers remain: exact-main CI, post-merge stable ISO verification, full Stage 1 scheduler exit evidence/soak, and physical hardware certification. Overall completion estimate unchanged.

## Engineering queue update — 2026-10-28

- Kernel scheduler priority: remote `task_set_affinity()` calls previously tested affinity against the caller CPU rather than the CPU actually running the target task. Candidate branch `fix/affinity-remote-owner-reschedule-20261028` uses the actual owner under `task_lock` and adds host/runtime regression coverage.
- Baseline `main` SHA: `218cbc43eaeba24612a91838ee381460aa2212e8`; exact-head CI is unverified by the current connected status lookup. Candidate SHA `f6450de619a4ea052b84d9394fe0d4dd58d98236` passed Build workflow #1626 and Stage 1 Scheduler CI #47, including the affinity regression, clean `make check`, QEMU boot matrix, storage persistence and production smoke. Merge remains pending; this candidate result is not current-main evidence.
- The change does not close the Stage 1 soak or physical-hardware gates and does not increase the OS completion estimate.

## Post-merge engineering status — 2026-10-28

- PR #30's remote-affinity owner fix is merged to `main` at `acae3eba7b2f9c6cf2c52038d7b5606c28f4a077`.
- Candidate Build workflows #1626 and #1632 and Stage 1 Scheduler workflows #47 and #53 passed. Verified gates include host regressions, clean `make check`, repeated QEMU boots, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO and desktop/network smoke. Release publication was skipped for PR events.
- Post-merge main workflow and live stable ISO verification are not yet established. The Stage 1 soak and physical hardware matrix remain open; no completion estimate increase.

## Candidate kernel lifecycle fix — 2026-10-29
- Branch `fix/process-create-parent-pointer-validation-20261029` adds early process-parent pointer provenance validation in `process_create`, plus a boot-time invalid-pointer rejection probe and CI regression script.
- Candidate CI and QEMU evidence are pending; see `VALIDATION.md`. Do not count this as implemented-and-verified until the exact candidate workflow passes. Existing release and hardware blockers remain open.

## Candidate kernel lifecycle fix — 2026-10-29
- Branch `fix/process-create-parent-pointer-validation-20261029` adds early process-parent pointer provenance validation in `process_create`, plus a boot-time invalid-pointer rejection probe and CI regression script.
- Candidate CI and QEMU evidence are pending; see `VALIDATION.md`. Do not count this as implemented-and-verified until the exact candidate workflow passes. Existing release and hardware blockers remain open.

## Process lifecycle candidate — evidence update 2026-10-29
- `process_create` parent-provenance guard and runtime invalid-pointer probe passed candidate Build workflow #1651 and Stage 1 Scheduler CI #72 at code head `f767841d9e6dd98df07005d44ebaf086472512e0`.
- The full candidate build/check/QEMU/storage/production desktop smoke gates passed; PR release publication was skipped as intended. This does not establish current-main CI or live release integrity. See `VALIDATION.md`; completion estimate unchanged.

## Latest evidence snapshot — 2026-10-29
- Main SHA observed: `b99e5705fa56558637b1983f5f45992d7ae509cb`; exact-main CI status is unverified because no check entries were returned.
- Current candidate `fix/process-api-pointer-provenance-20261029` hardens direct process-table pointer arguments and adds source regression + boot-time negative certification. Candidate CI is pending; this is not yet an accepted implementation.
- Consult `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` and `VALIDATION.md` for evidence limits and open gates. Completion estimates remain unchanged.

## Latest implementation and validation snapshot — 2026-10-30

- PR #33's process API pointer-provenance hardening merged to `main` at `4e3691c64079d6a50f3a0cf5230336b49dfb0bee`.
- Candidate Build workflow #1677 and Stage 1 Scheduler workflow (run ID `40813814986`) passed. Verified candidate gates include the new 20-API pointer regression and boot-time negative probe, native build, clean reproducible release gate, QEMU boot, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO and desktop/network smoke. PR-triggered run skipped actual GitHub Release publication.
- Exact post-merge main CI and live stable ISO comparison remain unverified. See `VALIDATION.md` and `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` for precise evidence boundaries and open blockers. Completion estimate unchanged.


## Main review — 2026-10-31
- Current `main` HEAD is `9f7b715ee9c15506514c4e563ea78801d9c77e9d`; exact-head CI status was not returned, so treat it as unverified.
- Candidate `fix/atomic-process-user-copy-20261031` addresses a process address-space mapping TOCTOU in syscall and exec user-copy paths. It introduces lock-serialized process copy APIs, a cross-page guest certification milestone, a source regression test, and a CI invocation. Candidate checks are pending; this is not yet an accepted/merged implementation.
- Priority remains kernel/process memory safety after build/ISO/boot. Preserve the later storage, driver/security/recovery, native desktop, browser/media/AI and compatibility requirements. See `VALIDATION.md` for exact evidence boundaries.

## Latest implementation snapshot — 2026-11-01

- PR #35's process address-space user-copy TOCTOU fix is merged to `main` at `6521dcf3e2b7d0caef25cb47515b8572f0358fcc`.
- Build #1702 (run ID `41164323843`) passed on PR integration merge commit `59654aa954f56a56eaa1ff7ea444b3a6e486da45`: new atomic-copy regression (5 tests), native build, clean `make check`, repeated QEMU/SMP4/NX-off/failed-IPI gates, scheduler fault certification, two-boot AHCI/NVMe persistence, production ISO and desktop/network smoke. Stage 1 Scheduler #123 also passed.
- GitHub Release publication was skipped on the PR event. Post-merge main CI and live stable ISO verification remain unconfirmed; the 600-second soak and physical hardware matrix remain outstanding. Overall completion estimate unchanged.


## Evidence update — 2026-11-03: stable release race

- Main `28112603` Build #41265715805 and Stage 1 Scheduler #41265715839 passed, including QEMU boot variants, storage persistence, production desktop/network smoke and release publication.
- A later-finishing older main workflow #41265707574 overwrote stable `zeroos.iso`: current release digest `c80f4270...` and notes name `3ba0dbe`, while latest-main immutable asset `zeroos-2811260.iso` is `eea7d77...`. The missing per-ref workflow concurrency allowed out-of-order publication.
- Candidate `fix/serialize-stable-release-publish-20261103` adds non-cancelling per-ref serialization plus a stale-main SHA guard, with regression coverage in `tools/test_release_publish_guard.py`. Not merged; PR CI and a post-merge release repair run remain required. Completion estimate unchanged.


## Follow-up evidence — 2026-11-03

- PR #38 release serialization/stale-main regression, all pre-build regressions, native build, reproducible release gate and kernel/ISO verification passed. Its full QEMU Boot test remains in progress; Stage 1 Scheduler #165 passed. Candidate is not merge-ready on partial evidence.
- PR #37 full Build #1740 and Stage 1 #161 passed, but code review found `context_switch_ex`'s direct frame `iretq` path in `kernel/context.S` bypasses GS restoration. Keep that separate kernel PR open until covered.
- Main QEMU serial evidence shows desktop/compositor/input and storage self-tests; network reports no supported device. Do not index the smoke-gate pass as network-driver support.
- Latest release pointer is stale versus latest main due out-of-order publisher runs; PR #38 is the candidate fix. Completion estimate unchanged.

## Final evidence update — 2026-11-04

- Merged PR #38: stable ISO publication is now serialized per ref and stale-main runs are prevented from mutating the stable alias/final release notes. Main merge: `84f8a5cf23e03098419d92231a25908174e3c21f`.
- Candidate Build #41574953029 and push Build #41574947638 passed; candidate Stage 1 workflows #41574953139 and #41574947653 passed. Full candidate QEMU, storage, production ISO and desktop/network smoke steps completed successfully.
- Post-merge main Build #41766774251 and Stage 1 Scheduler #41766774267 passed on `84f8a5cf...`. Main CI completed the native build, clean `make check`, QEMU boot variants, scheduler diagnostics, AHCI/NVMe two-boot persistence, production ISO, production smoke and release publication.
- Release log byte-compared the stable ISO with the boot-tested production ISO. Stable and versioned release assets both report SHA-256 `297ac5218d9c4e9b4b59cb85638a087fb2633a569c91bd40b8dc23e0e7a6016e`; release notes name `84f8a5c`. The previous stale-alias blocker is closed for this release.
- QEMU RTL8139/DHCP evidence exists (`10.0.2.15` lease and gateway ARP resolution); physical NIC/G560 support remains unverified.
- Next indexed work: PR #37 GS ownership return-path correction; PR #36 address-space unmap hardening; 600-second scheduler soak; physical hardware matrix; then storage recovery, drivers/security, desktop hardware integration, browser/media/AI/compatibility. No completion increase.

## Latest current-main evidence — 2026-11-04

- Documentation-tip main snapshot `9d77ad3befb6c782b548020d67d6af38401533b2`: Build #41767825881 **SUCCESS** and Stage 1 Scheduler #41767825887 **SUCCESS**.
- Full Build gates passed: release-policy and existing regressions, native x86-64 build, clean `make check`, kernel/ISO checks, QEMU boot variants, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO, production boot smoke and release publication.
- Current release notes identify `9d77ad3`. Versioned and stable ISO assets both have SHA-256 `cebb728732f1cd04e2058182842e53c5d988cc0463fc7bb2ac4b8217314da413` (12,369,920 bytes); workflow log confirms the stable ISO byte comparison passed.
- QEMU RTL8139 attach, DHCP lease and gateway ARP resolution are evidenced. Physical NIC/G560 certification is still separate.
- The final follow-up is documentation-only and skips CI; the tested OS code/release remains `9d77ad3`. Keep PR #37 GS return-path review, PR #36 range-unmap review, scheduler soak, physical hardware, and the remaining product roadmap open. No percentage increase.

## Evidence update — 2026-11-05: complete GS ownership on direct frame resume (candidate)

- Current `main` HEAD is `49eb15d2aad3e96bb67efe9808c25ac40937e756`, a documentation-only `[skip ci]` commit. The latest OS-bearing snapshot is `9d77ad3befb6c782b548020d67d6af38401533b2`; Build #1748 / run `41767825881` and Stage 1 Scheduler #169 / run `41767825887` both completed successfully.
- Build #41767825881 passed existing source regressions, native x86-64 build, clean `make check`, kernel/ISO verification, repeated QEMU boot, SMP4, NX-disabled and failed-IPI boots, scheduler fault diagnostics, two-boot AHCI/NVMe persistence, production ISO, production desktop/network smoke, diagnostic preservation and GitHub Release publication.
- Release API metadata reports versioned `zeroos-9d77ad3.iso` and stable `zeroos.iso` with the same SHA-256 `cebb728732f1cd04e2058182842e53c5d988cc0463fc7bb2ac4b8217314da413` and size 12,369,920 bytes. The main Build log confirms the stable asset was downloaded and byte-compared with the production ISO; release notes identify `9d77ad3`.
- Existing PR #37 candidate `cb92e9b9aa944bfaaa5be8dbce48800bc193494e` passed Build #41573450851 and Stage 1 Scheduler #41573450849. It establishes GS ownership in `boot/isr.S:isr_common`, but source review found that its separate cooperative `kernel/context.S:.Lresume_frame` path can also resume a saved Ring-3 interrupt frame via `iretq` without selecting the target GS state.
- Candidate branch `fix/complete-gs-frame-resume-20261105` ports the reviewed GS entry/return changes onto current main and adds `cpu_interrupt_gs_prepare_frame()`: it verifies that kernel per-CPU GS is active and selects user GS only for a Ring-3 target immediately before the direct frame restore. No C call follows the Ring-3 `SWAPGS`.
- Added source regressions for the direct `.Lresume_frame` call order and fail-closed target-CPL selection; the Build workflow runs `python3 tools/test_interrupt_gs_entry.py` before toolchain installation. The exact new candidate head has not yet completed CI/QEMU; no new boot pass is claimed.
- PR #36 range-unmap preflight remains a separate unmerged candidate. The 600-second scheduler soak and physical Lenovo G560/device matrix remain outstanding. QEMU RTL8139/DHCP evidence does not certify a physical NIC. Browser/media/AI/compatibility remain roadmap work.
- Overall completion estimate is unchanged; source assertions and documentation do not earn feature-completion credit.


## Candidate validation correction — 2026-11-05

- First exact-head Build #41960677907 stopped at `Verify Ring-3 interrupt GS ownership`: the inherited regression expected `timeout --kill-after=5s`, but current-main `tools/boot_test.sh` used plain `timeout`. This was a test/harness contract mismatch, not a compiler or guest-kernel failure; build and all later QEMU steps were skipped in that run.
- The candidate now ports the bounded QEMU termination behavior into `tools/boot_test.sh`: `timeout --kill-after=5s` and explicit acceptance of timeout status 124 or forced-kill status 137. This prevents a paused `-no-shutdown` QEMU process from hanging the boot gate and makes the existing regression match the actual harness.
- The updated exact-head Build/QEMU run must still complete. No native build, QEMU boot, storage or production-smoke pass is inferred from the failed first run.


## Candidate validation correction — second CI attempt (2026-11-05)

- Build #41960835677 stopped in `Verify QEMU boot gate fails closed`, before native build or QEMU. The newly bounded timeout command added `--kill-after=5s`, but the test's fake `timeout` executable treated that option as the duration and attempted to execute `1s`; the regression then saw the wrapper's traceback instead of the expected exit diagnostic.
- Updated `tools/test_boot_gate_fail_closed.py` to strip the optional `--kill-after=...` argument before invoking its fake child, match the revised 124/137 diagnostic, and add a case proving forced-kill status 137 is accepted only as a timeout outcome while boot milestones are still mandatory.
- The next exact-head Build must rerun both the fail-closed boot-gate suite and the GS ownership suite before the compiler/build/QEMU stages. No kernel build or QEMU result is claimed for Build #41960835677.

## Current-main implementation/evidence update — 2026-11-05

- Current main baseline reviewed: `c3c4eb6ba1a508ff8258d4cf96864317de2da6b4`.
- GS frame-resume and process range-unmap corrections are now included in main; see the current implementation status and validation evidence.
- New candidate boot fix: Multiboot2 information-block addresses are no longer constrained to the first 16 MiB; the candidate accepts aligned starts within the 1 GiB boot identity map while retaining a 16 MiB maximum block size; the allocator still manages only the first 512 MiB.
- New regression file: `tools/test_multiboot_info_range.py`; new required boot milestone: `ZEROOS: Multiboot2 info range policy self-test passed.`
- Candidate branch: `fix/multiboot-info-window-20261105`. Its new Build/QEMU result is pending; do not list the fix as merged or boot-certified until CI finishes and the candidate is integrated.
- Main candidate evidence: Build #41963710252 and Stage 1 Scheduler #41963710086 passed; PR-event release publication was skipped. Post-merge main workflow and stable ISO verification for the current main SHA remain open.
- The canonical product specification and all Stage 0-10 requirements remain unchanged. No completion percentage increase.

## PR #40 validation status — 2026-11-05

- New Multiboot2 handoff-range regression was added to the Build workflow. Its first Build #1770 failed at the new test because the runtime self-test lacked the expected 17-byte size-alignment case; no native release build or QEMU step ran in that attempt.
- The missing C self-test case and whitespace-sensitive test assertion have been corrected. Candidate head: `c2010a2175ea6f73b0057143def8d4172fc54d65`; exact-head Build/QEMU validation is pending.
- Do not merge PR #40 until the new regression, clean release gate, QEMU, storage and production smoke checks pass. No completion percentage increase.
## PR #40 latest validation snapshot — 2026-11-05

- Stage 1 Scheduler #203 passed on PR tip `7043444b45c5cd068651b7a2bb054851ae5d18cb`, including native x86-64 build and Stage 1 scheduler certification.
- Build #1782 for that tip was pending with no job started at the last lookup; Build #1770 failed earlier in the new source regression before native release build/QEMU, and Build #1781 was cancelled during PR close/reopen.
- Corrected PR head has not yet completed the full Build/QEMU/storage/production smoke gate. Keep PR #40 unmerged until it does.
## Latest PR #40 CI snapshot — 2026-11-05

- Stage 1 Scheduler #203 passed native kernel build and scheduler certification on PR tip `7043444b45c5cd068651b7a2bb054851ae5d18cb`.
- Build #1770 failed in the new Multiboot2 regression before native release build/QEMU; the missing 17-byte runtime case and whitespace-sensitive assertion were corrected.
- Build #1782 was cancelled; latest Build #1789 for docs tip `beaba6139cc06426ce5dc0243f6978a48e842e1f` is pending with no job started. No full QEMU/production validation is claimed for PR #40.
- Keep PR #40 open/unmerged until the exact current head passes the full Build workflow.
## Final candidate-head validation snapshot — 2026-11-05

- Final code/test head: `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99`; Multiboot2 metadata is accepted within the 1 GiB identity map while allocator reservation is clipped to 512 MiB.
- Build #1810 remained pending without a job; Build #1809 was cancelled. Build #1770 failed in the first source-regression version before native build/QEMU.
- Stage 1 #230's native build and scheduler-certification steps passed, but the overall workflow was cancelled. Stage 1 #231 remained pending.
- Full QEMU, storage, production ISO and desktop validation for this final candidate are not established. PR #40 remains open/unmerged.
## PR #40 latest CI result — 2026-11-05

- Stage 1 Scheduler #231 passed on code/test head `9c14a4a4fed9d0f3a8e21e3f5c2ecbf45a819a99`, including native x86-64 kernel build and Stage 1 scheduler certification.
- Build #1816 for docs tip `9c1d3b1d5d9fc04c0857056b2fe5dea6a0cd9928` was pending with no job started; Build #1810 was cancelled. The corrected Multiboot2 regression and full QEMU/production gates remain unverified.
- PR #40 remains open and unmerged.

## Current implementation/evidence note — 2026-11-06

- Latest main merge: PR #40, `f20ea855fc30baf54cdc5d45915d357266f2ae6e` — Multiboot2 information-block range validation.
- The boot handoff start is validated within the 1 GiB identity map; total size is separately capped at 16 MiB; metadata reservation is clipped by the existing 512 MiB allocator window.
- Candidate Build #1822 and Stage 1 Scheduler #243 both completed SUCCESS. Build #1822 passed the new regression, clean build/check, repeated QEMU boot, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. PR-event release publication was skipped.
- See `VALIDATION.md` for evidence classes and the remaining post-merge main/stable-ISO, scheduler-soak and physical-hardware gates. The canonical product specification and all Stage 0–10 requirements remain unchanged; no completion estimate increase.


## 2026-11-07 — release freshness correction

- Current main documentation head: `9a0d4d30`; latest code-bearing commit: `f20ea855`.
- Main Build #1823 passed the complete configured QEMU/storage/production smoke gates and uploaded a verified versioned ISO. Its stable-alias update was skipped because documentation-only commits had advanced main.
- Current stable `zeroos.iso` digest remains `ef092a8c...` (older `c3c4eb6` image), while `zeroos-f20ea85.iso` is `e40ac527...`. Treat the live stable alias as stale until post-fix main publication and byte comparison complete.
- Release-publisher source: `.github/workflows/build.yml`; regression: `tools/test_release_publish_guard.py`. Candidate branch `fix/release-guard-docs-only-20261107` tests that docs-only advances are allowed but kernel/source changes still block stale publication. Candidate CI is pending; do not mark the release gate closed yet.


## 2026-11-08 — PR #41 merged; release publication pending

- Merged release-publisher freshness correction: `fff32e9b35fa61f1911d43d45fc1b99aabfbdd57` (PR #41).
- Candidate Build #1826 and branch Build #1825 both passed the release regression, native build/check, repeated QEMU boot matrix, storage persistence, production ISO, and desktop/network smoke. Stage 1 Scheduler #247 and #246 passed.
- Post-merge main Build #1827 is the authoritative acceptance run and was still in progress at the last check; main Stage 1 #248 passed.
- Stable `zeroos.iso` was still the older `c3c4eb6` image at the last release API query. Do not mark the release current until Build #1827 publishes and the downloaded stable asset matches that run's production ISO byte-for-byte.
- 600-second scheduler soak and physical G560/device matrix remain open. Product roadmap and all Stage 0–10 requirements are preserved; overall completion estimate unchanged (~43%).


## Current main validation snapshot — 2026-11-09

- Main Build #1827 and Stage 1 Scheduler #248 passed on release/CI commit `fff32e9`; the latest main HEAD `1b2caeb7` is a documentation-only successor.
- The stable `zeroos.iso` and immutable `zeroos-fff32e9.iso` release assets match exactly by GitHub's SHA-256 digest: `18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a`. Release notes identify `fff32e9`.
- The P0 stable-release alignment issue is closed for the QEMU-tested code snapshot. Physical hardware, installation, and long-soak certification remain separate requirements.
- A candidate boot-test hardening change requires GNU `timeout` to emit its deadline TERM marker before a 124/137 QEMU result can satisfy the repeated-boot gate. Candidate CI is pending; see `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` and `VALIDATION.md`.
- Preserve the canonical specification and all Stage 0–10 requirements. No implementation percentage increase is recorded for CI, release, or test-harness work.


## Candidate CI correction — 2026-11-09

- The first PR #42 Build #1829 and PR Build #1830 stopped at the existing GS/boot source regression because it expected the old timeout command literal. The implementation's new `LC_ALL=C timeout --verbose` invocation made that assertion stale.
- Updated `tools/test_interrupt_gs_entry.py` to verify the new command, retained timeout diagnostics, and deadline-marker ordering. No native build/QEMU result is claimed for the failed attempts; rerun exact-head CI.


## Main/boot evidence snapshot — 2026-11-09

- PR #42 merged as 1a57d5cebe0e1eff87fd10450be841708de4e01d; this hardens the QEMU observation deadline check and artifact retention. No kernel source changed.
- Candidate Build #1833 and #1834 passed on 3f36bb5; Stage 1 Scheduler #254 and #255 passed. Three repeated QEMU boots each reached all 104 milestones; the timeout diagnostics artifact contains the supervisor TERM-at-deadline marker.
- Post-merge main Stage 1 Scheduler #256 and Build #1835 both passed. Main Build #1835 completed 3/3 QEMU boots, storage persistence, production desktop/network smoke and release publication.
- Latest fully verified release pair remains zeroos-fff32e9.iso and zeroos.iso, both SHA-256 18cfe872ab7c946d6e4adc75e411043971d5e3878eb4a4df499e4320b94af15a. New main release verification is pending.
- Open: 600-second scheduler soak; physical G560/device matrix; expanded storage recovery/fault testing; kernel/process lifecycle hardening. Preserve the canonical specification and all Stage 0–10 requirements. No completion estimate increase.

## Main/release acceptance snapshot — 2026-11-09

- Current main HEAD documentation-only main successor is documentation-only; latest code-bearing commit 1a57d5d passed Build #1835 and Stage 1 Scheduler #256.
- Build #1835 passed all configured checks. The boot test passed 3/3 QEMU iterations with all 104 milestones and 32-bit/long-mode markers. The timeout diagnostics artifact contains the supervisor TERM-at-deadline marker.
- Retained storage serial logs for both QEMU disk boots show SATA/NVMe discovery, destructive driver tests, persistent /data counters 1 and 2, file check, Ring-3 fsync probe and Stage 3 completion without panic/failure markers.
- Production QEMU smoke reached the desktop session, RTL8139 attached, DHCP bound and gateway ARP resolved.
- Versioned and stable ISO assets match SHA-256 082bd06046aad31f8f9d2d39b20b5361b46d0a44cd39ddda26bff07a321e58cd; release notes identify 1a57d5c. The P0 post-merge boot/release gate is closed for this snapshot.
- Remaining: 600-second scheduler soak; physical G560/device certification; physical crash/power-cut storage recovery; physical NIC/USB/graphics. No completion estimate increase.

## 2026-11-10 — ordered-data durability review

- Main remains verified at code-bearing commit `1a57d5c` (Build #1835 and Stage 1 #256 passed; stable ISO checksum is recorded in `VALIDATION.md`).
- Candidate branch `fix/zjfs-ordered-data-writeback-20261110` fixes a ZJFS ordered-data error path: failed page-cache writeback now aborts before metadata journaling. A block-LBA-scoped EIO runtime test and source-contract regression are included.
- Candidate CI/QEMU is pending. The candidate is not part of main or the published stable ISO until the exact full Build passes and the change is integrated.

## 2026-11-10 — current main review and ordered-data durability barrier candidate

- Reviewed `main` HEAD `3f42def2a0695c53f6d9b6d37d807ce627feaae0`. PR #43 is closed and its ordered-data writeback error-propagation change is present in main. The tested PR head was `fb1e973b0b41ebeb273c37350bd0bb0d785c1b09`; comparing it to the main merge commit reports one additional commit and no changed-file delta.
- PR Build #1837 (run `42747010883`, head `fb1e973b0b41ebeb273c37350bd0bb0d785c1b09`) and Stage 1 Scheduler #258 (run `42747011119`) completed successfully. Build #1837's successful steps include the new ordered-writeback source regression, native x86-64 build, reproducible release gate, kernel/ISO verification, the three-boot QEMU gate (105 required milestones), scheduler panic diagnostics, two-boot AHCI/NVMe persistence, production ISO generation and production desktop/network smoke. The GitHub Release publication step was skipped because this was a PR run.
- The post-merge push-triggered main workflow for `3f42def2a0695c53f6d9b6d37d807ce627feaae0` was not returned by the available commit-workflow/status queries. Do not label post-merge main CI as passed based on the PR run. The last release snapshot recorded in the repository documents remains `1a57d5c`; a release for `3f42def2a0695c53f6d9b6d37d807ce627feaae0` has not been verified in this review.
- Additional storage-integrity finding: ordered page-cache writeback completion does not itself prove data reached stable media. The commit protocol needs a device FLUSH barrier after all ordered data writes complete and before any journal metadata/commit record is submitted. The later journal FLUSH cannot guarantee that ordering if the device reorders volatile-cache writes.
- Candidate branch `fix/zjfs-ordered-data-flush-barrier-20261110` adds that pre-journal FLUSH, aborts/read-only on barrier failure, injects EIO into the first FLUSH in a RAM-disk runtime test, and verifies after remount that the uncommitted file is absent. A source-contract regression and required QEMU boot milestone are included. Historical pre-merge status; superseded by PR #44, main Build #1855 and the verified stable ISO.
- Open gates remain: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and device matrix; physical power-loss/recovery; USB/graphics/NIC certification; clean ACPI S5 shutdown. Overall estimate remains ~43%; no completion percentage increase.

## 2026-11-10 — PR #44 merged; main CI and stable ISO verified

- PR #44 was squash-merged as `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`. The latest code-bearing main commit is `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`; subsequent documentation updates do not change executable code.
- Main push Build #1855 (`42752361937`) completed successfully. Main Stage 1 Scheduler #276 (`42752361843`) completed successfully. The Build job passed the source regressions, native x86-64 build, reproducible release gate, kernel-image verification, QEMU boot test, scheduler panic-diagnostics fault certification, two-boot AHCI/NVMe persistence, production ISO generation, production desktop/network smoke, artifact preservation and GitHub Release publication.
- The main Build log records that main had advanced only through documentation files and that it published the boot-tested code snapshot `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`. It ends with: `stable release ISO matches the boot-tested production ISO`.
- The main boot-diagnostics artifact was downloaded and inspected: 3/3 normal QEMU boots reached all 106 required milestones; the new ordered-data FLUSH-EIO self-test marker is present; the four-vCPU log reports 4 CPUs online and scheduler certification passed.
- The eight-round crash/power-cut matrix passed. Round 2 explicitly exercised the torn journal-superblock fallback (`journal superblock invalid; checking descriptor/commit`) and recovered with fsck clean. All eight rounds report recovered/fsck clean.
- AHCI/NVMe two-boot persistence passed: the /data counter advanced from 1 on boot 1 to 2 on boot 2; both runs emitted the persistence-check and Stage 3 completion markers. Production desktop/network smoke passed.
- Release assets `zeroos-100c8e2.iso` and `zeroos.iso` are both 12,374,016 bytes and have identical SHA-256 `4628a75807bb9a074ce48eaf8e627997fd86b9c33c63201d66dacc785b498e80`. The Build release artifact's extracted production ISO independently hashes to the same value. Release notes identify commit `100c8e2` and describe a legacy BIOS El Torito live session; there is no disk installer.
- Candidate Build #1851 initially failed in crash round 2 because a torn journal-superblock write caused recovery to return `-SE_UCLEAN`. Descriptor/commit fallback recovery was added; Build #1854 passed the complete candidate matrix, and main Build #1855 then passed and published the verified image. Preserve this failed-run/correction history.
- No P0 build/boot/stable-release blocker remains for this snapshot. Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and device matrix; physical power-loss/recovery; USB/graphics/NIC certification; clean ACPI S5 shutdown; and a disk installer if installation (rather than live boot) is required.
- Overall completion estimate remains ~43%. No completion credit is assigned for CI or release-pipeline work.


## 2026-11-10 — current open engineering queue

Open PRs remain, but their branches are stale and not merge-ready. Ahead/behind counts below are measured against the code-bearing main commit 100c8e2; later documentation-only commits are excluded:

| PR | Workstream | Ahead | Behind | Current action |
|---|---|---:|---:|---|
| #26 | Stage 1 QEMU boot evidence | 6 | 52 | Rebase; retain only still-missing evidence |
| #27 | Scheduler certification | 1 | 51 | Reconcile with main; do not merge stale snapshot |
| #9 | Repeated-boot SMP/storage stress | 4 | 244 | Rebase selectively |
| #14 | Kernel/runtime hardening | 7 | 137 | Isolate individual fixes and retest |
| #23 | Release-note ordering | 16 | 84 | Reconcile; main Build #1855 already published verified notes/assets |
| #4 | Storage/device/desktop stack | 10 | 343 | Do not merge wholesale; review per subsystem |
| #32 | Process-parent documentation | 4 | 34 | Documentation reconciliation only |
| #25 | Current-main evidence docs | 3 | 52 | Superseded documentation; close or rebase after review |
| #8 | Shell/platform activation | 147 | 244 | Major staged rebase required |
| #6 | Pipe semantics | 19 | 343 | Rebase and rerun IPC tests |

The release pipeline itself is no longer a P0 blocker for code snapshot `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651`: main Build #1855 verified and published the stable/versioned ISO pair at SHA-256 `4628a75807bb9a074ce48eaf8e627997fd86b9c33c63201d66dacc785b498e80`. The open #23 branch is therefore a reconciliation item, not evidence that publication is currently broken.

## 2026-11-10 — post-merge main build and stable ISO verification

- Latest code-bearing main merge is `100c8e2cf4cdd049c4bf5565b5eebbc0f5284651` (PR #44, ZJFS ordered-data FLUSH barrier and torn journal-superblock recovery); subsequent main commits in this review are documentation-only.
- Post-merge main Build #1855 (run `42752361937`) completed **successfully** on exact code-bearing commit `100c8e2`. Completed steps include source regressions, native x86-64 build, reproducible release gate, kernel image verification, QEMU boot test, scheduler panic diagnostics, two-boot AHCI/NVMe storage persistence, production ISO build, production desktop/network smoke, production artifact upload, and GitHub Release publication. Main Stage 1 Scheduler #276 (run `42752361843`) also completed successfully on the same commit.
- The `zeroos-bootable` release now contains `zeroos-100c8e2.iso` and stable `zeroos.iso`, each 12,374,016 bytes with identical SHA-256 `4628a75807bb9a074ce48eaf8e627997fd86b9c33c63201d66dacc785b498e80`. Release notes identify `100c8e2`, GRUB/El Torito legacy BIOS boot, and a live session; there is no disk installer. This closes the post-merge CI and stable-ISO P0 blockers for the current code-bearing main snapshot.
- Candidate PR #46 (`fix/block-flush-inflight-barrier-20261110`) addresses a block-layer ordering defect: a dispatched FLUSH was removed from `flush_waiting`, allowing later requests to become eligible while it remained in-flight. Current PR head is `4b7e8a6215fd03da62faa99e0c473c7cbd46a48c`. Stage 1 Scheduler #301 passed on this exact head; Build #1880 (run `42754005097`) is pending, while the earlier pre-rebase Build #1872 (run `42753158241`) reached QEMU boot but has not produced a final result. The source regression passed on the earlier code-equivalent head before one additional source assertion was added; exact-current-head source/build/QEMU/storage/production validation remains pending. Do not merge until Build #1880 completes successfully.
- Remaining release/engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 boot and physical SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/recovery; clean ACPI S5 shutdown. Existing broad PRs #26/#27/#14/#9/#8/#6/#4 remain heavily diverged and require selective rebase/review rather than blind merge. Overall estimate remains ~43%; no completion percentage increase for CI or documentation work.



## 2026-11-11 — latest verified code-bearing main snapshot

- Code-bearing main: `1af592d300e648ffddb7e76f644d28d9156c34fb`; latest release verified by Main Build #1901.
- Merged PR #46: in-flight block FLUSH sequence remains an ordering barrier until completion; runtime stalled-FLUSH regression is part of the required QEMU milestone set.
- Main Build #1901 and Stage 1 #322 passed. Three QEMU boots reached 107/107 milestones each; SMP4, NX-disabled, failed-IPI, storage persistence (two boots), production ISO and production desktop/network smoke passed.
- Stable and versioned ISO SHA-256: `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`; size 12,374,016 bytes each. Release is a legacy BIOS El Torito live image; no disk installer.
- P0 release gate is closed for this snapshot. Physical hardware, 600-second scheduler soak, physical power-loss recovery and ACPI S5 remain unverified.
- Next P1 review: duplicate block completion accounting race candidate in `kernel/storage/block.c:block_complete()`; needs membership guard and deterministic regression before closure.
- Completion estimate unchanged at ~43%. Stage 0–10 and all product requirements remain in force.


## Current engineering and release state — 2026-11-12

- Main code commit `2dac661` includes PR #47's block duplicate-completion guard; main Stage 1 #327/#328 passed, while Build #1906/#1907 failed at `make check` on Ubuntu 26.04 before QEMU.
- PR #48 current head `318faf3` pins Build and Stage 1 to Ubuntu 24.04 and fixes RFC 8439 host-test string lengths. The prior #1908/#1909 QEMU triple fault occurred on Ubuntu 26.04 before the pin; do not attribute it to the test-only change without a failing ELF/map.
- Candidate diagnostic follow-up emits `zeroos.map` and preserves the exact ELF/map/ISO in always-uploaded boot and production artifacts, guarded by `tools/test_boot_image_artifacts.py`. Full CI for the pinned head remains unverified.
- Stable release still identifies `1af592d`, not current code commit `2dac661`; P0 release freshness stays open until post-merge Build and ISO digest verification.
- Preserve all Stage 0–10 and product requirements. Overall estimate remains ~43%; no completion credit for CI or diagnostic infrastructure.


## Candidate follow-up — 2026-11-12

- Latest code/test change on PR #48 is `e141602158927633f76216d7b85d9e885ba0586b`: emit a per-build kernel linker map and retain exact ELF/map/ISO artifacts for failed certification and production boots.
- The new artifact-retention regression and existing runner-pin regression pass bounded local fixture checks; GNU ld map-output smoke passes. Full native `make check`, QEMU, storage and production CI remain unverified for this candidate.
- PR #48 remains open and one commit behind main. Do not merge or update the stable ISO until a complete pinned-runner Build and post-merge main Build pass.


## 2026-11-13 — pinned-runner candidate full Build evidence

- Main HEAD remains `52ef007547e06045bf1c07998d78f581de71779c`; code-bearing main commit is `2dac661e73655dfc5e6513bbb5a70b0f7791c8c9`. Main Stage 1 #327/#328 passed, but main Build #1906/#1907 failed at the host `make check` gate on the Ubuntu 26.04 hosted image before QEMU.
- PR #48 code/test commit `e141602158927633f76216d7b85d9e885ba0586b` was validated by Build #1912 (run `43151270438`, push event) and Stage 1 Scheduler #333 (run `43151270516`). Both completed successfully on the candidate branch pinned to Ubuntu 24.04.
- Build #1912 passed the runner-image, boot-artifact-retention, crypto-vector, block, process, scheduler, storage and boot-gate regressions; native x86-64 build; reproducible `make check`; Multiboot2 verification; QEMU boot gate; scheduler fault diagnostics; AHCI/NVMe two-boot persistence; production ISO generation; and production desktop/network smoke.
- The QEMU log explicitly reports 3/3 boots passing with all 108 required milestones on each iteration. The four-vCPU certification log contains the required 4/4 CPU-online, remote TLB, scheduler, affinity/offline and service lifecycle assertions. NX-disabled and failed-IPI recovery steps completed successfully.
- The retained storage logs show SATA/AHCI and NVMe discovery, destructive QEMU device probes, ZJFS mounts and persistence counters 1 (previous 0) then 2 (previous 1), with the persistence check passing on both boots. The production smoke step passed its desktop-session and RTL8139 attachment assertions.
- Build #1912 artifacts were downloaded and inspected. `zeroos.elf` (499,312 bytes), `zeroos.map` (117,818 bytes), `zeroos.iso` (12,374,016 bytes), serial/timeout/debug/QEMU logs, SMP4/NX logs and both storage-boot logs are present. The timeout log contains the actual TERM deadline marker. This is candidate evidence, not post-merge main evidence.
- The GitHub Release publication step was skipped on the branch push by design. The current stable release still contains `zeroos-1af592d.iso` and `zeroos.iso`, both 12,374,016 bytes with SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`; that image does not certify code-bearing main commit `2dac661`.
- The PR documentation tip `049ee9909706df5cbd3ba2a9ae8e5a467bb0e6b3` is a documentation-only successor to the Build-tested code commit `e141602`. It was one documentation commit behind main before synchronization. The branch has not been merged; require a full Build on the synchronized exact head, then a post-merge main Build and stable/versioned ISO digest equality before closing P0 release freshness.
- The ISO verifier continues to print a generic one-warning summary (`THIS IMAGE WILL NOT BOOT`); do not use that warning as a substitute for guest evidence. The separate QEMU test passed all three iterations. Physical G560 and device compatibility remain unverified.
- Remaining gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560, SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; clean ACPI S5 shutdown. Overall estimate remains ~43%; no completion credit for CI or documentation.


## 2026-11-13 — PR #48 merged; post-merge main validation

- PR #48 was squash-merged as `b37b9542da719cc8dda30d5e08728b73602fe021`. It fixes the RFC 8439 host test-vector declarations (inferred-size arrays, `sizeof(...)-1` lengths, compile-time 114/34-byte assertions), pins both CI workflows to Ubuntu 24.04, emits `zeroos.map`, and retains exact ELF/map/ISO diagnostics for certification and production artifacts. This is build/test/diagnostic infrastructure; it does not change kernel runtime code.
- The synchronized PR head `6143ffa750715d9e2ba2315023e81216570ad106` passed exact-head Build #1913 (push, run `43354185009`) and Build #1914 (PR, run `43354190293`); Stage 1 Scheduler #334/#335 also passed. Both full Build runs passed native build, `make check`, kernel/Multiboot2 verification, QEMU, scheduler fault diagnostics, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. PR Build #1914 release publication was skipped by policy because it was a PR event.
- The exact candidate QEMU log reports 3/3 boots with all 108 milestones each. The SMP4 log reports 4 CPUs discovered and online and scheduler certification passed. NX-disabled and failed-IPI recovery checks passed. The two storage serial logs report `/data` counter 1 (previous 0) and 2 (previous 1), with clean-unmount/remount persistence checks passing on both boots. No panic or triple-fault marker appears in the retained serial logs.
- Candidate Build #1914 artifacts were downloaded and inspected: boot diagnostics contain the 499,312-byte ELF, 117,818-byte linker map, 12,374,016-byte ISO, serial/timeout/debug/QEMU logs, SMP4/NX logs and both storage boot logs. The timeout log contains the actual GNU timeout TERM-deadline marker. The candidate production ISO SHA-256 is `26ebd351cd758f814ec83a5f1f9d7f8b721c26d76d1494fa2a2e10d745e03356`; this is a CI artifact, not yet the mutable stable release asset.
- Post-merge main Stage 1 Scheduler #336 passed on code commit `b37b954`. Main Build #1915 (run `43355195504`) has passed all source regressions, native build, reproducible `make check`, and kernel image verification; its QEMU boot gate is running at the time of this update. Do not claim post-merge main QEMU/storage/production/release success until the workflow completes.
- The stable release currently still identifies `1af592d`, with versioned and stable ISO assets both 12,374,016 bytes and SHA-256 `5df87ed020a9d5695a113ad75e163b4b85f8d086dd9a9c8ee89310dcec37f789`. It does not yet certify `b37b954`. The main Build must publish the tested image, then the versioned/stable assets must be downloaded and compared by SHA-256.
- The ISO verifier prints a generic one-warning message (`THIS IMAGE WILL NOT BOOT`); the independent QEMU evidence above is the boot acceptance signal. The G560 report in the candidate artifact explicitly says its performance/thermal values are declared targets, not measured observations, and that no physical boot occurred. Lenovo G560 hardware support is therefore still uncertified.
- Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical Lenovo G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss recovery; clean ACPI S5 shutdown. Overall estimate remains ~43%; no completion credit for CI or documentation.


## 2026-11-13 — post-merge main Build and stable ISO verified

- PR #48 is merged as code-bearing main commit `b37b9542da719cc8dda30d5e08728b73602fe021`. Main Stage 1 Scheduler #336 (run `43355195594`) and main Build #1915 (run `43355195504`) both completed successfully on that exact code commit.
- Build #1915 passed all source regressions, native x86-64 build, reproducible `make check`, Multiboot2/kernel-image verification, QEMU boot certification, scheduler panic diagnostics, AHCI/NVMe two-boot persistence, production ISO generation, production desktop/network smoke, diagnostic/artifact preservation and GitHub Release publication.
- Main QEMU boot log reports 3/3 iterations passing with all 108 required milestones per iteration. SMP4 reported `discovered=4 online=4` and scheduler certification passed. NX-disabled and failed-IPI recovery steps passed. Retained serial logs contain no panic or triple-fault marker.
- AHCI/NVMe persistence logs show `/data` counter 1 (previous 0) on boot 1 and 2 (previous 1) on boot 2; clean-unmount/CLEAN-superblock/remount checks passed on both. Production serial log contains `interactive desktop session ready` and RTL8139 attachment. This is QEMU evidence, not physical NIC or display certification.
- The main Build ran on `b37b954` while main advanced to documentation-only commit `7dd512d`. The release freshness guard fetched the newer main tip, verified that the difference was documentation-only, and explicitly published the boot-tested code snapshot `b37b954`. This directly validates the docs-only freshness exception.
- The release workflow downloaded the newly uploaded stable alias and byte-compared it with `build-production/zeroos.iso`; it reported `stable release ISO matches the boot-tested production ISO`. The downloaded Build #1915 production artifact was independently hashed and matches the GitHub Release API digests.
- Versioned asset `zeroos-b37b954.iso` and stable asset `zeroos.iso` are each 12,374,016 bytes and have identical SHA-256 `cb544ebfe3d91fb50d594aa6c8b81db32f8e24e416f7e71cb72ee596f54516ad`. Release notes identify `b37b954`, GRUB/El Torito legacy BIOS boot, and a live session; there is no disk installer.
- The ISO verifier still emits a generic one-warning string (`THIS IMAGE WILL NOT BOOT`); the three successful guest QEMU iterations are the direct boot evidence. The G560 certification report in the Build artifact says its performance/thermal values are declared targets, not measured observations, and that no physical boot occurred. Physical Lenovo G560 certification remains open.
- P0 build/boot/post-merge CI/stable-release freshness is closed for code snapshot `b37b954`. Remaining engineering gates: 600-second/four-vCPU scheduler soak; physical G560 and SATA/NVMe/NIC/USB/graphics matrix; physical power-loss/recovery; clean ACPI S5 shutdown; standalone disk installer. Overall estimate remains ~43%; no completion credit for CI or documentation.


## Latest verified repository state — 2026-11-16

- Main HEAD `aaf09738a9b3762e2e0b038addba8ca22421cf64`: Build #1949 and Stage 1 #370 passed. Main QEMU evidence is 3/3 boots with 112/112 milestones each; SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production smoke passed.
- Main stable/versioned ISO assets `zeroos-aaf0973.iso` and `zeroos.iso` are byte-identical, each 12,378,112 bytes, SHA-256 `4afd97c7b7b14d1f0fcb3d04a4f6c0a7bb70c54e4d8d1dff8f75e0f4c8d1d6a2`.
- PR #54 candidate `a48de5e2045e65d185da444adb5fcc84f821de2d` passes full Build #1966/#1967 and Stage 1 #387/#388. It adds exclusive zombie process reaping across kernel-owned userspace, session and storage teardown paths. It was merged as `99355334375300383b7eeb1c956babfe3ab2db5c`; post-merge main CI is pending.
- Candidate QEMU evidence is 3/3 boots with 113/113 milestones each, plus SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production smoke.
- The process lifecycle regression suite has 16 methods. Main completion estimate remains ~43%; no CI/documentation completion credit.
- Primary remaining gates: long scheduler soak, physical G560/device matrix, physical power-loss recovery, ACPI S5, disk installer and physical desktop/input certification.

Canonical product and architecture requirements remain in `ZEROOS_ALL_IN_ONE_MASTER_SPEC.md`; this index update does not remove or relax any Stage 0-10 requirement.


## Latest repository state — 2026-11-17

- The code-bearing main commit is `99355334375300383b7eeb1c956babfe3ab2db5c` (PR #54 squash merge); subsequent documentation commits do not change the tested code snapshot. which adds exclusive zombie process reaping across syscall wait and audited kernel-owned cleanup paths, with 16 source-contract regressions and a boot-time negative probe.
- Final PR head `551374301154ca8de6c84acb341640489bca33b8` passed Build #1968/#1969 and Stage 1 #389/#390. QEMU: 3/3 boots with 113/113 milestones per boot; SMP4, NX-disabled, failed-IPI, scheduler diagnostics, AHCI/NVMe persistence and production desktop/network smoke passed.
- Post-merge main Build #1970 and Stage 1 #391 are in progress on `99355334375300383b7eeb1c956babfe3ab2db5c`. Source regressions are green; full main QEMU/storage/release acceptance is not yet established.
- Last verified stable/versioned ISO pair remains `zeroos-aaf0973.iso` and `zeroos.iso`, SHA-256 `4afdc8a2d519e2ecdfb39b65c58538c33bc441825623033976a04c9afe6503d7`. Do not attribute it to `99355334375300383b7eeb1c956babfe3ab2db5c` until Build #1970 publishes and byte-verifies the new pair.
- Product gaps remain: scheduler long soak, physical G560/device and recovery matrix, ACPI S5, standalone installer, physical desktop display/input. Completion estimate remains ~43%; no CI/documentation completion credit.

Canonical product and architecture requirements remain in `ZEROOS_ALL_IN_ONE_MASTER_SPEC.md`; this index update preserves all Stage 0-10 requirements.


> **2026-12-04 evidence:** PR #67 merged as `0c9ef0a`; exact-head Build #2142 and Stage 1 #563 passed. Code-bearing main `d95c2f2` passed Build #2136 and Stage 1 #557, including QEMU/storage/production/release gates. Current main Build #2143 and Stage 1 #564 are running after the docs merge. GPT unique partition-GUID hardening is a candidate only; exact-head CI pending. Preserve Stage 0–10 scope; no completion estimate increase.

Version: 5.23
Updated: 2026-12-04


## 2026-12-05 — latest main evidence and GPT candidate build correction

- Latest main HEAD observed: `0c9ef0acdc8c745fcbf9442e14c4767645dca591` (documentation-only successor to code-bearing `d95c2f2e788f5691c06b5020b83bc89124564499`). Main Build #2143 (run 47253350243) and #2144 (run 47253397529) completed successfully; exact Build #2144 log reports 3/3 QEMU boots, each with all 121 required milestones. Main Stage 1 #564 (run 47253350239) and #565 (run 47253397533) passed. Build #2143 completed storage persistence, production ISO, production smoke and release publication; Build #2144 release publication was skipped. Do not attribute candidate GPT code to main or the current release.
- PR #68 GPT unique-partition-GUID candidate head `6bc2f005d60a3b7a7f19853b0240d8c617046fa6` failed Build #2161 (run 47253672132) and Stage 1 #582 (run 47253672010) at compile time: `kernel/storage/test_gpt.c:244: implicit declaration of function 'strcmp'` under `-Werror`. The new freestanding test already includes `../kstring.h`, which declares `memcmp`, not libc `strcmp`. The GPT source-contract regression passed; boot/QEMU/storage/production gates were skipped after compilation failed.
- Corrective commit `282d64255c6c10b34931c4d7d5b5eca680dc7dff` replaces that assertion with bounded `memcmp(..., sizeof("unique-guid"))`, including the terminating NUL, consistent with the kernel's freestanding string API. This is a build-blocker correction, not evidence that the GPT feature has passed. New exact-head Build and Stage 1 results are pending; no local full build was possible because this runtime could not resolve github.com for git clone.
- Next: inspect exact-head CI for branch `fix/storage-gpt-unique-guid-build-20261205`; require compiler, clean `make check`, QEMU milestones, SMP4/NX-off/failed-IPI, scheduler diagnostics, AHCI/NVMe persistence, production ISO/smoke and Stage 1 before merge. Then run fresh main checks and verify release digest equality.
- Release/hardware blockers remain: main branch protection/re-required checks, 600-second four-vCPU scheduler soak, physical Lenovo G560 boot and device matrix, physical power-loss recovery, ACPI S5, standalone installer/recovery, and physical desktop input/display. Stage 2 pipe semantics and later browser/media/AI/compatibility remain open. Preserve all Stage 0–10 requirements; do not raise completion estimates for CI/docs.

## 2026-12-07 — scheduler certification contract merged

- PR #71 merged as `a90f87513a5d3391961129e32cc1b2e8abea9ca9` after exact-head Build #2209 and Stage 1 #630 both passed. It requires the Stage 1 serial contract plus actual linked scheduler/task symbol definitions and fixes the certification's stale sleep symbol reference. Runtime scheduler code is unchanged.
- Previous main `f2c2c02` Build #2170 / Stage 1 #591 passed; Build included QEMU 3/3, required milestones, AHCI/NVMe two-boot persistence, production ISO/smoke and release publication. These results are predecessor evidence only.
- New main Build #2210 was queued on merge SHA `a90f875`; exact-main boot/release freshness must wait for it and Stage 1. Do not increase feature completion for tests or CI.
- Main is unprotected; enable Build and Stage 1 required status checks. Physical G560/device/recovery, long scheduler soak, ACPI S5, standalone installer and physical desktop certification remain open; then proceed to Stage 2 pipe semantics and later browser/media/AI/compatibility.

## Current verification pointer — 2026-12-08

Latest main documentation HEAD `1a947f8343055f2578470c3103924e66d5f20757` is backed by Build #2211 (run 47737929787) and Stage 1 #632 (run 47737929851), both SUCCESS. Build #2211 records QEMU 3/3 × 122/122 milestones, scheduler recovery variants, AHCI/NVMe two-boot persistence, production ISO and desktop/network smoke. Stable ISO alias matches the boot-tested image; SHA-256 `8e44b7d30dd33a994bfac2190f471bf78bc6b13a298bf23c5251ce9c55a8de5d`. The code-bearing merge is `a90f875`; this is certification test hardening, not a kernel scheduler runtime enhancement. Physical hardware, power-loss, ACPI S5, installer, native desktop hardware, long soak and remaining Stage 2+ gates stay open. See `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md`, `VALIDATION.md`, and the roadmap for detail. No implementation percentage adjustment.


> **2026-12-09 current-main refresh:** `c8539cb` exact-head Build #2215 [47972637569] and Stage 1 #636 [47972637512] passed. Build reports QEMU 3/3 with every required milestone, AHCI/NVMe persistence, production ISO/smoke and release publication. Stable ISO `zeroos.iso`: 12,392,448 bytes; SHA-256 `7441b018389f14237a32e6b86574e1cc9066a70570bb8834509d23f99ce0497b`, byte-matched to the boot-tested production image. Local runtime edit was blocked by DNS (`github.com` unresolved); no unrun code fix is represented as complete. Branch protection, soak, physical G560/device/power-loss, ACPI S5, installer/recovery, physical desktop and Stage 2 pipe review remain open.
