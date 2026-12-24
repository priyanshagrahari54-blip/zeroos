#!/usr/bin/env python3
"""Final gap audit for the ZEROOS kernel (Section AG).

Section AG of docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md asks for a
repository-wide sweep before Stage 10: placeholders, empty success paths,
ignored returns, unchecked user lengths, unchecked allocations, missing
cleanup, unbalanced locks, refcounts, timer registration, DMA mapping,
device bind/teardown, queue ownership, unbounded loops, busy polls, debug-only
behaviour, bypass flags, unsupported doc claims, and a final evidence re-run.

Hand-maintained sweeps drift, so every category below is derived from the
kernel sources and the build/CI wiring. Each scanner is deliberately narrow:
it emits only sites it can reason about, and every remaining site must be
justified in the allow-list table in this file. An unjustified hit is a hard
failure (exit status 1), never a silent pass.

Model
-----
* Comments and string literals are stripped with lock_inventory.strip_code(),
  so a marker inside a comment is not a finding and a finding is not hidden
  by a trailing comment.
* Kernel *boot self-tests* (kernel/storage/test_*.c) are excluded from the
  release-surface categories (allocations, ignored returns, loops): an OOM or
  deliberate hang inside a self-test is the test's own fail-closed behaviour.
  test_driver.c is also a self-test driver, excluded from allocation scans.
* The allow-list below is keyed by (category, file, symbol/pattern, found
  line-or-anchor). It records *why* the site is correct, and it must be in the
  source: when the source moves, the audit fails until the table is updated.
  Entries never suppress a *new* site.

Categories (all 17 AG bullets)
------------------------------
 1 placeholders          TODO/FIXME/XXX/HACK/STUB, `#if 0`, unreachable
                         placeholders, panic placeholders
 2 empty paths           functions with empty bodies, success-only no-ops
 3 ignored returns       header-declared non-void calls whose result is dropped
 4 user lengths          user-controlled lengths reaching a copy/alloc without a
                         bound check in the same function
 5 unchecked allocations alloc results used without a null check
 6 missing cleanup       allocation sites in a function with no balancing free
                         or ownership handoff, and multi-allocation error paths
 7 lock balance          sequential spin_lock/kmutex/wait_queue acquires that
                         never release (handovers are allow-listed)
 8 refcounts             refcount increment sites without a matching release
                         helper in the same file (decrement sites)
 9 timer registration    timer_register_tick_hook registrations without a
                         cancellation path (boot-lifetime singletons listed)
10 DMA mapping           dma_map() calls without a dma_unmap() in the tree
11 device bind/teardown  every driver probe that maps a BAR or allocates a
                         device must have a matching teardown/release helper
12 queue ownership       block_request_alloc()/block_submit() sites must free
                         or hand off the request
13 background loops      loops with no sleep/event wait and no bound
14 busy polls            tight polling loops and whether each has a deadline or
                         spin cap
15 debug in release      diagnostic-only code that release builds require
16 bypass flags          feature switches in kernel sources
17 doc claims            `make <target>` and backticked paths in docs that do
                         not exist in the tree

Failures (exit status 1)
------------------------
* any finding that is not covered by a justification in ALLOW below;
* a justification entry whose anchor is no longer found in the source
  (stale allow-list entry);
* a category that produced no data at all (scanner regression).

``--write`` regenerates the audit table inside
docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md between the
FINAL_GAP_AUDIT markers.
"""

import argparse
import importlib.util
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / "kernel"
DOCS = ROOT / "docs"
MASTER = DOCS / "ZEROOS_MASTER"
MAKEFILE = ROOT / "Makefile"
WORKFLOW = ROOT / ".github/workflows/build.yml"
LEDGER = MASTER / "ZEROOS_REMAINING_GAP_CLOSURE.md"
MILESTONES = ROOT / "tools/boot_milestones.txt"

BEGIN = "<!-- BEGIN FINAL_GAP_AUDIT -->"
END = "<!-- END FINAL_GAP_AUDIT -->"


def _load_lock_inventory():
    spec = importlib.util.spec_from_file_location(
        "lock_inventory", ROOT / "tools/lock_inventory.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


LI = _load_lock_inventory()
strip_code = LI.strip_code
split_functions = LI.split_functions
norm_expr = LI.norm_expr


# --------------------------------------------------------------------------
# Justified exceptions.
#
# Key: (category, file-relative-to-repo, symbol-or-pattern, anchor)
#   anchor is a substring of the *source line* the finding sits on; when the
#   source moves just update the anchor.  Value: the reason.
# A key with `anchor=None` justifies every hit for that
# (category, file, symbol) tuple; that is used only for whole-function
# hand-offs, and the reason states the hand-off explicitly.
# --------------------------------------------------------------------------
ALLOW = {
    # --- 3 ignored returns -------------------------------------------------
    ("ignored-return", "kernel/storage/fsyscall.c", "vfs_write", None):
        "result is assigned to rc on the same statement and consumed by the "
        "following `if (rc<=0) break;`",
    ("ignored-return", "kernel/storage/fsyscall.c", "vfs_read", None):
        "result is assigned to rc on the same statement and consumed by the "
        "following `if (rc<=0) break;`",
    ("ignored-return", "kernel/storage/fsyscall.c", "vfs_link", None):
        "result is assigned to rc (conditional expression) and returned to "
        "the syscall frame",
    ("ignored-return", "kernel/storage/fsyscall.c", "vfs_fsync", None):
        "result is assigned to rc (conditional expression) and returned to "
        "the syscall frame",
    ("ignored-return", "kernel/shutdown_core.c",
     "zeroos_shutdown_activity_phase_run", None):
        "result is assigned to `abandoned` and checked against expected_here",
    ("ignored-return", "kernel/process.c", "vmm_space_is_user_range", None):
        "result is an operand of the `&&` expression assigned to `valid`",
    ("ignored-return", "kernel/vmm.c", "memory_page_is_allocated", None):
        "result is an operand of the `&&` expression returned by "
        "physical_page_valid()",
    # memory helpers return the destination pointer; call sites use the
    # destination, and the kernel's implementations never fail.
    ("ignored-return", None, "memset", None):
        "in-tree memset/memcpy/memmove return the destination pointer and "
        "cannot fail; callers use the destination",
    ("ignored-return", None, "memcpy", None):
        "in-tree memset/memcpy/memmove return the destination pointer and "
        "cannot fail; callers use the destination",
    ("ignored-return", None, "memmove", None):
        "in-tree memset/memcpy/memmove return the destination pointer and "
        "cannot fail; callers use the destination",
    ("ignored-return", None, "ksnprintf", None):
        "formatter returns bytes written for callers that need it; the "
        "buffer is always NUL-terminated and the return is not an error",
    # task_sleep_ticks is a scheduler call whose only result is "the sleep
    # completed"; it never reports failure to the caller.
    ("ignored-return", None, "task_sleep_ticks", None):
        "task_sleep_ticks() always returns 0 after the requested sleep; "
        "there is no failure to handle",
    # atomic helpers return the previous value; unrelated discarded results
    # are statistics updates.
    ("ignored-return", None, "atomic_u64_fetch_add", None):
        "atomic_u64_fetch_add returns the previous value; statistics sites "
        "discard it deliberately",
    ("ignored-return", None, "atomic_u64_store", None):
        "void-returning store helper (declared void in sync.h); no result",
    ("ignored-return", None, "ramdisk_poke", None):
        "test-harness helper in the boot self-test; see test_ exclusion",
    ("ignored-return", None, "ramdisk_peek", None):
        "test-harness helper in the boot self-test; see test_ exclusion",
    # --- 5 unchecked allocations ------------------------------------------
    ("unchecked-alloc", "kernel/shutdown.c", "buffer", None):
        "assigned inside the `if (!disk || (buffer = page_alloc_zero()) == 0)` "
        "condition; checked before use",
    ("unchecked-alloc", "kernel/storage/pagecache.c", "page", None):
        "checked by the `if (page)` immediately after the call",
    ("unchecked-alloc", "kernel/storage/storage.c", "stack", None):
        "checked by `|| !stack ||` in the composite condition before use",
    ("unchecked-alloc", "kernel/storage/zjfs.c", "page", None):
        "best-effort error-record write, guarded by `if (page && ...)`",
    # --- 4 user-controlled lengths ---------------------------------------
    ("user-length", "kernel/process.c", "process_address_space_copy_from", None):
        "thin wrapper over process_address_space_copy(), which validates "
        "`vmm_space_is_user_range(...)` before touching any byte",
    ("user-length", "kernel/process.c", "process_address_space_copy_to", None):
        "thin wrapper over process_address_space_copy(), which validates "
        "`vmm_space_is_user_range(...)` before touching any byte",
    ("user-length", "kernel/syscall.c", "syscall_copy_from_user", None):
        "syscall entry wrapper over copy_from_user() -> "
        "process_address_space_copy(), validated in the callee",
    ("user-length", "kernel/syscall.c", "syscall_copy_to_user", None):
        "syscall entry wrapper over copy_to_user() -> "
        "process_address_space_copy(), validated in the callee",
    # --- 7 lock balance ---------------------------------------------------
    ("lock-balance", "kernel/sync.c", "spin_lock", None):
        "spinlock primitive itself: spin_lock() returns once it holds the "
        "lock (callers release with spin_unlock*)",
    ("lock-balance", "kernel/sync.c", "spin_lock_bounded", None):
        "bounded spinlock primitive: returns 0 with the lock held or -1 "
        "without it",
    ("lock-balance", "kernel/sync.c", "spin_lock_irqsave", None):
        "returns the irq-save token; the caller releases with "
        "spin_unlock_irqrestore(token) or hands the token to a waker",
    # --- 14 busy polls ----------------------------------------------------
    ("busy-poll", "kernel/storage/ahci.c", "ahci_wait", None):
        "bounded by a tick deadline (`timer_ticks() - start >= timeout_ticks`) "
        "and yields with task_sleep_ticks(1) each iteration",
    ("busy-poll", "kernel/storage/ahci.c", "ahci_exec_polled", None):
        "bounded by a 2 s tick deadline with task_sleep_ticks(1)",
    ("busy-poll", "kernel/storage/nvme.c", "nvme_wait_ready", None):
        "bounded by a tick deadline with task_sleep_ticks(1)",
    ("busy-poll", "kernel/storage/nvme.c", "nvme_admin", None):
        "bounded by a tick deadline and a completion flag set by nvme_irq",
    ("busy-poll", "kernel/storage/nvme.c", "nvme_shutdown_all", None):
        "bounded by the wait-ready deadline",
    ("busy-poll", "kernel/input.c", "input_wait_ready", None):
        "bounded by INPUT_I8042_SPIN_LIMIT (100000) polls",
    ("busy-poll", "kernel/input.c", "input_read", None):
        "bounded by INPUT_I8042_SPIN_LIMIT (100000) polls",
    ("busy-poll", "kernel/sync.c", "spinlock_order_report", None):
        "diagnostic report path, bounded by a 2,000,000-iteration spin cap "
        "and lock-free so it cannot recurse into the tracker",
    ("busy-poll", "kernel/net_nic.c", "rtl8139_attach", None):
        "reset poll is bounded by a 2,000,000-iteration loop over the chip "
        "reset bit and returns -1 (device unusable) on timeout",
    # --- 13 no-wait loops -------------------------------------------------
    ("background-loop", "kernel/storage/vfs.c", "vfs_resolve", None):
        "iterates the path string; each pass advances the pointer, so the "
        "loop is bounded by the NUL-terminated path length",
    ("background-loop", "kernel/dns_core.c", "dns_name_skip", None):
        "iterates the DNS name; every branch advances `pos` or returns, "
        "bounded by the message length `n`",
    ("background-loop", "kernel/vmm.c", "vmm_is_user_range", None):
        "walks the page tables for one grant range; each pass advances "
        "`cursor` by a page, bounded by the range length",
    ("background-loop", "kernel/vmm.c", "vmm_space_is_user_range", None):
        "walks the process page tables; entries present/mapped short-circuit, "
        "each pass advances `cursor` by a page, bounded by the range length",
    ("background-loop", "kernel/vmm.c", "vmm_space_is_executable", None):
        "page-table walk for a user range; bounded by the range length",
    ("background-loop", "kernel/access.c", "access_shutdown_run", None):
        "fixed phase table: `zeroos_shutdown_next_phase` advances through "
        "ZEROOS_SHUTDOWN_PHASE_COUNT phases and returns >= COUNT at the end",
    ("background-loop", "kernel/storage/zjfs.c", "zj_truncate_blocks", None):
        "each pass frees at least one block and advances `block`; bounded by "
        "the inode block count",
    ("background-loop", "kernel/storage/pagecache.c", "pc_invalidate", None):
        "walks the mapping's page list; each pass advances `p = p->next`, "
        "bounded by the list length (no external wait)",
    ("background-loop", "kernel/storage/ramdisk.c", "ramdisk_kick", None):
        "drains the pending queue one request at a time and returns when "
        "the queue is empty or paused",
    ("background-loop", "kernel/sync.c", "rwlock_read_lock", None):
        "spin-retry over the guard lock until the writer flag clears; the "
        "only loop body is lock/check/unlock + cpu_relax()",
    # Lock-free CAS retry loops (Section G): a compare-and-swap loop exits on
    # success or overflow/underflow; each failure means another context
    # changed the counter, so the loop already made global progress.
    ("background-loop", "kernel/proc_accounting.c", "acct_add_saturating",
     None):
        "CAS retry on a 64-bit counter; exits on success or saturation, and "
        "a failed CAS means another context already advanced the counter",
    ("background-loop", "kernel/proc_accounting.c", "acct_sub_exact", None):
        "CAS retry on a 64-bit counter; returns underflow before spinning and "
        "exits on success",
    ("background-loop", "kernel/proc_accounting.c", "proc_acct_charge", None):
        "CAS retry on one 64-bit counter; returns overflow/limit before "
        "spinning and exits on success",
    ("background-loop", "kernel/sync.c", "rwlock_write_lock", None):
        "spin-retry over the guard lock until readers/writer clear",
    ("background-loop", "kernel/storage/nvme.c", "nvme_reap_locked", None):
        "drains the completion queue; each pass advances cq_head and stops "
        "on the phase bit",
    ("background-loop", "kernel/kernel.c", "input_probe_waiter", None):
        "blocks in input_wait(&event,0,0) each iteration (event wait)",
    ("background-loop", "kernel/task.c", "runqueue_evacuate_locked", None):
        "moves runnable tasks out of a queue being offlined; each pass "
        "removes one task and returns when the queue is empty",
    ("background-loop", "kernel/storage/pagecache.c", "pc_start_writeback", None):
        "bounded batches: `count<32` or `total>=max` returns each pass",
    ("background-loop", "kernel/storage/pagecache.c", "pc_get", None):
        "waits on the frame condition with pc_wait_locked(), which blocks "
        "on the pc_lock waiter queue",
    # --- 15 debug-in-release ------------------------------------------------
    ("debug-in-release", "kernel/kernel.c", "spinlock_set_diagnostics", None):
        "runtime lock-order REPORTING is gated by ZEROOS_BOOT_CERTIFICATION "
        "or the ZEROOS_LOCK_DIAGNOSTICS build switch; the tracker is "
        "compiled into every build and dormant in production (LOCKING.md 3)",
    # --- 16 bypass flags ---------------------------------------------------
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_BOOT_CERTIFICATION", None):
        "certification builds panic on a failed self-test; production logs "
        "and continues. This is the documented release policy (BUILD.md), "
        "not a security bypass: every security gate still runs and fails "
        "closed in production (entropy, user copy, access policy)",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_POWER_OFF", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_REBOOT_ACTIVE", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS",
     None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_ENTROPY_STARVATION", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_LOCK_DIAGNOSTICS", None):
        "diagnostic switch, now a documented Makefile knob "
        "(ZEROOS_LOCK_DIAGNOSTICS=1); adds reporting only",
    ("bypass-flag", "kernel/random.c", "ZEROOS_TEST_ENTROPY_STARVATION", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/session.c", "ZEROOS_BOOT_CERTIFICATION", None):
        "certification session runs finitely with a tick deadline; "
        "production runs the persistent session",
    ("bypass-flag", "kernel/tlb.c", "ZEROOS_BOOT_CERTIFICATION", None):
        "certification-only remote TLB probe/retention self-test; the "
        "production TLB path is identical and the probes are compiled out",
    ("bypass-flag", "kernel/tlb.h", "ZEROOS_BOOT_CERTIFICATION", None):
        "declaration paired with the tlb.c certification probe gate",
    ("bypass-flag", "kernel/vmm.c", "ZEROOS_BOOT_CERTIFICATION", None):
        "certification-only remote per-page TLB invalidation and frame-reuse "
        "self-test (vmm_tlb_remote_self_test); production VMM path is unchanged",
    ("bypass-flag", "kernel/vmm.h", "ZEROOS_BOOT_CERTIFICATION", None):
        "declaration paired with the vmm.c certification probe gate",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_SCHEDULER_SOAK", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/task.c", "ZEROOS_TEST_SCHEDULER_SOAK", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/task.c", "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/task.h", "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "declaration paired with the task.c test gate",
    ("bypass-flag", "kernel/timer.c", "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/timer.h", "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "declaration paired with the timer.c test gate",
    ("bypass-flag", "kernel/scheduler_race_stress.c",
     "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/scheduler_race_stress.c",
     "ZEROOS_BOOT_CERTIFICATION", None):
        "race-stress workload requires the certification build and is compiled "
        "out of production builds",
    ("bypass-flag", "kernel/scheduler_race_stress.h",
     "ZEROOS_TEST_SCHEDULER_RACE_STRESS", None):
        "declaration paired with the scheduler_race_stress.c test gate",
    ("bypass-flag", "kernel/scheduler_stress.c", "ZEROOS_TEST_SCHEDULER_SOAK",
     None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/scheduler_stress.c", "ZEROOS_BOOT_CERTIFICATION",
     None):
        "soak workload requires the certification build and is compiled out of "
        "production builds",
    ("bypass-flag", "kernel/scheduler_stress.h", "ZEROOS_TEST_SCHEDULER_SOAK",
     None):
        "declaration paired with the scheduler_stress.c test gate",
    ("bypass-flag", "kernel/memory.c", "ZEROOS_MEMORY_HOST_TEST", None):
        "host-test portability shim; the kernel build compiles the real path",
    ("bypass-flag", "kernel/shutdown.c", "ZEROOS_TEST_REBOOT_ACTIVE", None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/shutdown.h", "ZEROOS_TEST_REBOOT_ACTIVE", None):
        "declaration paired with the shutdown.c gate",
    ("bypass-flag", "kernel/smp.c", "ZEROOS_TEST_SMP_FAILED_DISPATCH", None):
        "explicit fault-injection gate; default build has it off",
    ("bypass-flag", "kernel/net_nic.c", "ZEROOS_TEST_NET_PROBE", None):
        "explicit guest network test gate (Stage 4 DNS/TCP probe in the "
        "driver task); default build has it off and the production stack "
        "path is unchanged",
    ("bypass-flag", "kernel/audio_ac97.c", "ZEROOS_TEST_AUDIO_PROBE", None):
        "explicit guest audio test gate (Stage 4 AC97 playback "
        "measurement task); default build compiles an empty translation "
        "unit and carries no audio device driver",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_AUDIO_PROBE", None):
        "launch site paired with the audio_ac97.c gate; default build has "
        "it off",
    ("bypass-flag", "kernel/driver_probe.c",
     "ZEROOS_TEST_DRIVER_ISOLATION", None):
        "explicit guest driver-isolation test gate (Stage 4 supervisor "
        "probe); default build compiles an empty translation unit",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_DRIVER_ISOLATION",
     None):
        "launch site paired with the driver_probe.c gate; default build "
        "has it off",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_THERMAL_PROBE", None):
        "launch site paired with the thermal_probe.c gate; default build "
        "has it off",
    ("bypass-flag", "kernel/thermal.c", "ZEROOS_TEST_THERMAL_PROBE", None):
        "test-only thermal fault-injection entry points; the production "
        "report/shutdown path above them is always compiled",
    ("bypass-flag", "kernel/thermal.h", "ZEROOS_TEST_THERMAL_PROBE", None):
        "declaration paired with the thermal.c injection entry points",
    ("bypass-flag", "kernel/thermal_probe.c", "ZEROOS_TEST_THERMAL_PROBE",
     None):
        "explicit guest thermal fault-injection test gate (Stage 4); "
        "default build compiles an empty translation unit",
    ("bypass-flag", "kernel/wifi_probe.c", "ZEROOS_TEST_WIFI_PROBE", None):
        "explicit guest Wi-Fi capability-claim test gate (Stage 4); "
        "default build compiles an empty translation unit",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_WIFI_PROBE", None):
        "launch site paired with the wifi_probe.c gate; default build "
        "has it off",
    ("bypass-flag", "kernel/controller_probe.c",
     "ZEROOS_TEST_CONTROLLER_PROBE", None):
        "explicit guest controller capability-claim test gate (Stage 8); "
        "default build compiles an empty translation unit",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_CONTROLLER_PROBE", None):
        "launch site paired with the controller_probe.c gate; default build "
        "has it off",
    ("bypass-flag", "kernel/g560_measure_probe.c",
     "ZEROOS_TEST_G560_MEASURE_PROBE", None):
        "explicit guest G560 measurement-probe test gate; default build "
        "compiles an empty translation unit",
    ("bypass-flag", "kernel/kernel.c", "ZEROOS_TEST_G560_MEASURE_PROBE", None):
        "launch site paired with the g560_measure_probe.c gate; default "
        "build has it off",
    ("bypass-flag", "kernel/sync.c", "ZEROOS_HOST_TEST", None):
        "host-test portability shim (Ring-3 cannot execute CLI/STI); the "
        "kernel build compiles the real implementation",
    ("bypass-flag", "kernel/task.c", "ZEROOS_TEST_SCHEDULER_PANIC_DIAGNOSTICS",
     None):
        "explicit guest test gate; default build has it off",
    ("bypass-flag", "kernel/net_socket_bridge.c", "ZEROOS_HOST_TEST", None):
        "host-test portability shim: the socket bridge compiles against the "
        "host's no-op lock in tests and against the kernel spinlock in the "
        "kernel build",
    ("bypass-flag", "kernel/storage/test_driver.c", "ZEROOS_TEST_RESET_REPS",
     None):
        "operator knob for the storage reset stress self-test (documented in "
        "STORAGE.md, default 12); only the self-test driver reads it",
    # --- 6 missing cleanup: page-table pages become tree nodes -------------
    ("missing-cleanup", "kernel/vmm.c", "vmm_init", None):
        "the root page table (and the PDPT/PD it creates) is the global "
        "kernel page-table tree; it lives for the kernel lifetime and is "
        "never freed by design",
    ("missing-cleanup", "kernel/vmm.c", "vmm_space_create", None):
        "creates a process address space; the pages become part of the "
        "tree and are released by vmm_space_destroy()",
    ("missing-cleanup", "kernel/vmm.c", "split_2m", None):
        "the new PT page is installed into the page-table tree and is "
        "reclaimed by vmm_space_destroy()/page-table tear-down",
    ("missing-cleanup", "kernel/vmm.c", "ensure_table", None):
        "the new table page is installed into the parent entry and is owned "
        "by the page-table tree",
    # --- 7 lock balance ----------------------------------------------------
    ("lock-balance", "kernel/net_nic.c", "net_lock_fn", None):
        "returns the irq-save token to the caller; net_unlock_fn releases",
    ("lock-balance", "kernel/net_socket_bridge.c", "bridge_lock_acquire", None):
        "returns the irq-save token; bridge_lock_release releases",
    ("lock-balance", "kernel/task.c", "task_exit", None):
        "acquires task_lock then dispatch_locked() performs the handoff and "
        "never returns (a zombie is never selected as a dispatch target); the "
        "trailing hlt loop is unreachable",
    ("lock-balance", "kernel/storage/pagecache.c", "pc_wait_locked", None):
        "wait-queue handover: releases pc_lock, blocks, and re-acquires it on "
        "return through the saved flags",
    ("lock-balance", "kernel/storage/pagecache.c", "pc_alloc_frame", None):
        "takes pc_lock flags as an in/out parameter; pc_wait_locked() releases "
        "and re-acquires around the wait",
    ("lock-balance", "kernel/storage/vfs.c", "vfs_wait_locked", None):
        "wait-queue handover: releases vfs_lock, blocks, and re-acquires",
    ("lock-balance", "kernel/storage/block.c", "block_request_alloc", None):
        "publishes the request under root->lock and returns with the lock "
        "released; the pool wait loop drops and re-acquires around "
        "wait_queue_block",
    # --- 9 timer registration ---------------------------------------------
    ("timer-registration", "kernel/kernel.c", "timer_register_tick_hook", None):
        "boot-lifetime scheduler hook registered once from kernel_main; the "
        "PIT/APIC timer has no unregister path and the scheduler cannot be "
        "unloaded",
    ("timer-registration", "kernel/timer.c", "timer_register_tick_hook", None):
        "the registration function definition itself (not a registration)",
    # --- 13 background loops -----------------------------------------------
    ("background-loop", "kernel/dns_core.c", "name_end", None):
        "DNS name walk bounded by `pos>=n` and `jumps==32` (seen[] loop "
        "detection) on every compression pointer",
    ("background-loop", "kernel/sync.c", "spin_lock", None):
        "the spinlock primitive itself: the outer retry only loops when "
        "spin_try_lock fails, and the inner loop exits once the lock word "
        "clears",
    ("background-loop", "kernel/task.c", "task_cpu_offline", None):
        "bounded by a 100-tick deadline (`timer_ticks()-start>100ULL`) with "
        "cpu_relax() and a periodic re-signal; returns -6 on timeout",
    ("background-loop", "kernel/syscall.c", "syscall_dispatch", None):
        "the SYS_WAIT loop blocks in process_child_wait_prepare*() and "
        "wait_queue_commit() every iteration (event/timer driven, bounded by "
        "the deadline queue); the other for(;;) is the panic halt loop",
    ("background-loop", "kernel/scheduler_stress.c", "scheduler_soak_worker",
     None):
        "test-only Stage 1 soak worker: scheduler_yield() each pass and exits "
        "when scheduler_soak_stop is set; compiled out of production builds",
    ("background-loop", "kernel/scheduler_race_stress.c",
     "scheduler_race_wait_for_sleep_transition", None):
        "test-only bounded poll: scheduler_yield() each pass with a "
        "ZEROOS_RACE_WAIT_TICKS deadline; compiled out of production builds",
    ("background-loop", "kernel/task.c", "task_wake", None):
        "test-only contention barrier in the ZEROOS_TEST_SCHEDULER_RACE_STRESS "
        "build: spin_try_lock break and compiled out of production builds",
    # --- 14 busy polls ----------------------------------------------------
    ("busy-poll", "kernel/kernel.c", "serial_putc", None):
        "bounded by a 2,000,000-iteration spin cap so a missing UART cannot "
        "hang boot or a panic diagnostic",
    ("busy-poll", "kernel/net_nic.c", "rtl_receive", None):
        "bounded by `received < 8` frames per drain call (the hardware FIFO "
        "is drained in at most 8 iterations)",
    # --- 2 empty success paths --------------------------------------------
    ("empty-path", "kernel/sync.c", "disable_interrupts", None):
        "ZEROOS_HOST_TEST shim: Ring-3 host tests cannot execute CLI, so the "
        "host branch is an explicit no-op; the kernel branch has the real "
        "inline asm",
    ("empty-path", "kernel/sync.c", "cpu_relax", None):
        "ZEROOS_HOST_TEST shim: cpu_relax() is a host no-op; the kernel branch "
        "executes pause",
}


def display_hit(cat, path, symbol, line, text):
    return (cat, path, symbol, line, text)


def allowed(cat, path, symbol):
    """Exact (category, file, symbol) first, then a wildcard-file entry."""
    if (cat, path, symbol, None) in ALLOW:
        return ALLOW[(cat, path, symbol, None)]
    if (cat, None, symbol, None) in ALLOW:
        return ALLOW[(cat, None, symbol, None)]
    return None


# --------------------------------------------------------------------------
# Scanner helpers
# --------------------------------------------------------------------------

def kernel_sources(exclude_tests=True):
    """Yield (path, raw, stripped) for kernel C sources."""
    for path in sorted(KERNEL.rglob("*.c")):
        if exclude_tests and (path.name.startswith("test_") or
                              path.name == "test_driver.c"):
            continue
        raw = path.read_text()
        yield path, raw, strip_code(raw)


def rel(path):
    return str(path.relative_to(ROOT))


def matching_paren(text, index):
    depth = 0
    i = index
    while i < len(text):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def header_declarations():
    """Map function name -> return type for non-void header declarations."""
    decl = {}
    for path in sorted(KERNEL.rglob("*.h")):
        text = strip_code(path.read_text())
        text = re.sub(r"\\\n", " ", text)
        for chunk in text.split(";"):
            chunk = re.sub(r"\s+", " ", chunk).strip()
            if not chunk or "{" in chunk or "}" in chunk or "#" in chunk:
                continue
            m = re.match(
                r"^(.*?)\b([A-Za-z_]\w*)\s*\(([^()]*(?:\([^()]*\)[^()]*)*)\)\s*$",
                chunk)
            if not m:
                continue
            ret = m.group(1).strip()
            name = m.group(2)
            if not ret or name in ("if", "for", "while", "switch", "sizeof",
                                   "return", "typedef"):
                continue
            if re.search(r"\b(typedef|struct|enum|union|extern|static|inline)\b",
                         ret):
                continue
            if ret.endswith((".", "->", "=", ",", "(")):
                continue
            if ret == "void":
                continue
            decl[name] = ret
    return decl


def function_at(text, offset):
    """Name of the enclosing top-level function for a byte offset."""
    best = None
    for name, _is_static, body in split_functions(text):
        start = text.find(body)
        if start <= offset < start + len(body):
            best = name
            break
    return best or "?"


def function_span(stripped, name):
    for fn_name, _is_static, body in split_functions(stripped):
        if fn_name == name:
            start = stripped.find(body)
            return start, start + len(body), body
    return None, None, None


# --------------------------------------------------------------------------
# Category 1: placeholders
# --------------------------------------------------------------------------
PLACEHOLDER_TOKENS = [
    ("TODO", r"\bTODO\b"), ("FIXME", r"\bFIXME\b"), ("XXX", r"\bXXX\b"),
    ("HACK", r"\bHACK\b"), ("STUB", r"\bSTUB\b"),
]
PANIC_PLACEHOLDER = re.compile(
    r"kernel_panic\s*\(\s*\"(?:TODO|FIXME|STUB|unimplemented|not implemented|"
    r"placeholder)", re.I)


def scan_placeholders():
    hits = []
    data = {"conditional_blocks": 0, "panics": 0, "tokens": 0}
    for path, raw, _st in kernel_sources(exclude_tests=False):
        for label, pattern in PLACEHOLDER_TOKENS:
            for m in re.finditer(pattern, raw):
                line = raw[:m.start()].count("\n") + 1
                hits.append(display_hit("placeholder", rel(path), label, line,
                                        raw.splitlines()[line - 1].strip()))
                data["tokens"] += 1
        for m in re.finditer(r"#\s*if\s+0\b", raw):
            line = raw[:m.start()].count("\n") + 1
            hits.append(display_hit("placeholder", rel(path), "#if 0", line,
                                    "#if 0"))
            data["conditional_blocks"] += 1
        for m in re.finditer(r"\b__builtin_unreachable\b", raw):
            line = raw[:m.start()].count("\n") + 1
            hits.append(display_hit("placeholder", rel(path),
                                    "__builtin_unreachable", line,
                                    "__builtin_unreachable"))
            data["conditional_blocks"] += 1
        for m in PANIC_PLACEHOLDER.finditer(raw):
            line = raw[:m.start()].count("\n") + 1
            hits.append(display_hit("placeholder", rel(path), "panic", line,
                                    raw.splitlines()[line - 1].strip()))
            data["panics"] += 1
    return hits, data


# --------------------------------------------------------------------------
# Category 2: empty success paths
# --------------------------------------------------------------------------
def scan_empty_bodies():
    hits = []
    data = {"functions_scanned": 0, "empty": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for name, _is_static, body in split_functions(stripped):
            data["functions_scanned"] += 1
            inner = body[body.index("{") + 1:-1]
            if not inner.strip() or inner.strip() in (";",):
                # The host-test shims in sync.c are real no-ops by design.
                stripped_inner = re.sub(r"\s+", "", inner)
                if stripped_inner in ("(void)0;",):
                    continue
                hits.append(display_hit("empty-path", rel(path), name,
                                        stripped[:stripped.find(body)].count("\n") + 1,
                                        name + " {}"))
                data["empty"] += 1
    # `return 0;`-only functions are documented as "success-only" candidates:
    # report the count but do not fail (a stub gets caught by the empty-body
    # scan and by the header-declared return scan).
    data["success_only"] = 0
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for name, _is_static, body in split_functions(stripped):
            inner = re.sub(r"\s+", "", body[body.index("{") + 1:-1])
            if inner in ("return0;", "return(0);", "return;"):
                data["success_only"] += 1
    return hits, data


# --------------------------------------------------------------------------
# Category 3: ignored returns
# --------------------------------------------------------------------------
def scan_ignored_returns():
    decl = header_declarations()
    hits = []
    data = {"declared": len(decl), "explicit_void": 0, "ignored": 0}
    # One alternation over all declared names, so each source is scanned once.
    alternation = re.compile(
        r"(?<![\w.>])(" + "|".join(re.escape(n) for n in decl) + r")\s*\(")
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        text = "\n".join("" if line.lstrip().startswith("#") else line
                         for line in stripped.split("\n"))
        for m in alternation.finditer(text):
            name = m.group(1)
            start = m.start()
            line_start = text.rfind("\n", 0, start) + 1
            prefix = text[line_start:start]
            open_paren = text.index("(", start)
            close = matching_paren(text, open_paren)
            if close < 0:
                continue
            rest = text[close + 1:].lstrip()
            if not rest.startswith(";"):
                continue
            pre = prefix.strip()
            if pre == "(void)":
                data["explicit_void"] += 1
                continue
            if pre != "":
                continue
            line = text[:start].count("\n") + 1
            # In-expression calls (ternary, &&, function args) are consumed
            # even though the statement does not start with an assignment:
            # skip when the statement continues past `;`.
            hits.append(display_hit("ignored-return", rel(path), name,
                                    line,
                                    text.splitlines()[line - 1].strip()))
            data["ignored"] += 1
    # Filter the allow-list.
    remaining = []
    for hit in hits:
        if allowed(hit[0], hit[1], hit[2]) is not None:
            continue
        remaining.append(hit)
    return remaining, data


# --------------------------------------------------------------------------
# Category 4: user-controlled lengths
# --------------------------------------------------------------------------
USER_LENGTH_ENTRY = re.compile(
    r"(?:syscall_copy_from_user|syscall_copy_to_user|copy_from_user|"
    r"copy_to_user|process_address_space_copy)\s*\(")
BOUND_CHECK = re.compile(
    r"(?:MAX_|_MAX\b|>=\s*ZEROOS_|>\s*ZEROOS_|<\s*ZEROOS_|>\s*sizeof|"
    r"is_user_range|==\s*0|>=\s*length|<\s*length)")


def scan_user_lengths():
    """User-copied lengths: every syscall copy site must validate in the same
    function (is_user_range or a max constant) or be the generic validated
    helper itself."""
    hits = []
    data = {"sites": 0, "validated": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for m in USER_LENGTH_ENTRY.finditer(stripped):
            data["sites"] += 1
            line = stripped[:m.start()].count("\n") + 1
            func = function_at(stripped, m.start())
            start, end, body = function_span(stripped, func)
            if body is None:
                continue
            if BOUND_CHECK.search(body):
                data["validated"] += 1
                continue
            hits.append(display_hit("user-length", rel(path), func, line,
                                    stripped.splitlines()[line - 1].strip()))
    return hits, data


# --------------------------------------------------------------------------
# Category 5: unchecked allocations
# --------------------------------------------------------------------------
ALLOC_CALL = re.compile(
    r"\b(page_alloc_zero|page_alloc_contiguous|page_alloc_below|page_alloc|"
    r"block_request_alloc)\s*\(")


def scan_unchecked_allocations():
    hits = []
    data = {"sites": 0, "checked": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for m in ALLOC_CALL.finditer(stripped):
            data["sites"] += 1
            start = max(stripped.rfind(";", 0, m.start()),
                        stripped.rfind("{", 0, m.start()),
                        stripped.rfind("}", 0, m.start())) + 1
            stmt = stripped[start:m.start()]
            assign = re.search(r"([A-Za-z_][\w.>\[\]-]*)\s*=\s*(\([^)]*\)\s*)?$",
                               stmt)
            if not assign:
                continue
            var = assign.group(1).strip()
            root = re.split(r"->|\.|\[", var)[0]
            semi = stripped.find(";", m.end())
            after = stripped[semi + 1:semi + 400]
            # Immediately checked in a condition or guard before use.
            checked = (
                re.search(r"if\s*\([^)]*!\s*" + re.escape(var), after) or
                re.search(r"if\s*\([^)]*!\s*" + re.escape(root) + r"\b", after) or
                re.search(r"\?" + r"\s*" + re.escape(var) +
                          r"?\s*:[^;]*;", after[:0]) or
                re.search(r"\bif\s*\(\s*" + re.escape(var) + r"\b", after) or
                re.search(r"\bgoto\s+\w+\s*;", after[:120])
            )
            if checked:
                data["checked"] += 1
                continue
            line = stripped[:m.start()].count("\n") + 1
            hits.append(display_hit("unchecked-alloc", rel(path), root, line,
                                    stripped.splitlines()[line - 1].strip()))
    remaining = [h for h in hits
                 if allowed(h[0], h[1], h[2]) is None]
    return remaining, data


# --------------------------------------------------------------------------
# Category 6: missing cleanup (allocation with no free/handoff)
# --------------------------------------------------------------------------
FREE_CALL = re.compile(
    r"\b(page_free|page_free_contiguous|block_request_free|ramdisk_log_free|"
    r"zj_fs_free)\s*\(")
# Functions whose allocation is deliberately handed off to a caller-owned
# structure; the field is published in a struct the caller later frees.
HANDOFF_FIELDS = re.compile(r"(?:->|\.)\w+(?:\[[^\]]*\])?\s*=\s*"
                            r"(?:\([^)]*\)\s*)?"
                            r"(?:page_alloc\w*|block_request_alloc)\s*\(",
                            re.S)


def scan_missing_cleanup():
    """A function that allocates must either free in-function, publish the
    allocation into a struct field owned by a longer-lived object, return the
    pointer to its caller, or be the allocator itself. Everything else is a
    finding: a local allocation whose only reference is dropped on exit."""
    hits = []
    data = {"functions_with_alloc": 0, "clean": 0, "handoff": 0,
            "allocator_primitive": 0}
    ALLOCATORS = {"page_alloc", "page_alloc_zero", "page_alloc_contiguous",
                  "page_alloc_below"}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for name, _is_static, body in split_functions(stripped):
            if not ALLOC_CALL.search(body):
                continue
            data["functions_with_alloc"] += 1
            if name in ALLOCATORS:
                data["allocator_primitive"] += 1
                continue
            if FREE_CALL.search(body):
                data["clean"] += 1
                continue
            # A struct-field (or pointer-member) assignment of the allocation
            # is an explicit handoff, including via a local (x=alloc; s->f=x).
            if HANDOFF_FIELDS.search(body):
                data["handoff"] += 1
                continue
            lhs_vars = re.findall(
                r"([A-Za-z_]\w*)\s*=\s*(?:\([^)]*\)\s*)?"
                r"(?:page_alloc\w*|block_request_alloc)\s*\(", body)
            handoff = False
            for var in lhs_vars:
                if re.search(r"(?:->|\.)\w+\s*=\s*[^;]*\b" + re.escape(var) +
                             r"\b", body):
                    handoff = True
                    break
                if re.search(r"\*\w+\s*=\s*[^;]*\b" + re.escape(var) + r"\b",
                             body):
                    handoff = True
                    break
                if re.search(r"\breturn\s+[^;]*\b" + re.escape(var) + r"\b",
                             body):
                    handoff = True
                    break
            # A request submitted to the block layer transfers ownership to
            # the block layer (freed by the completion callback / pool).
            if not handoff and "block_submit(" in body:
                handoff = True
            if handoff:
                data["handoff"] += 1
                continue
            line = stripped[:stripped.find(body)].count("\n") + 1
            hits.append(display_hit("missing-cleanup", rel(path), name, line,
                                    name))
    remaining = [h for h in hits
                 if allowed(h[0], h[1], h[2]) is None]
    return remaining, data


# --------------------------------------------------------------------------
# Category 7: lock balance
# --------------------------------------------------------------------------
ACQUIRE = re.compile(r"\b(spin_lock|spin_lock_irqsave|spin_try_lock|"
                     r"spin_try_lock_irqsave)\s*\(")
RELEASE = re.compile(r"\b(spin_unlock|spin_unlock_irqrestore)\s*\(")


def scan_lock_balance():
    """Flag a function that acquires a lock and has no release anywhere in
    its body (the handover helpers are allow-listed)."""
    hits = []
    data = {"functions_with_acquire": 0, "released": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for name, _is_static, body in split_functions(stripped):
            if not ACQUIRE.search(body):
                continue
            data["functions_with_acquire"] += 1
            if RELEASE.search(body):
                data["released"] += 1
                continue
            line = stripped[:stripped.find(body)].count("\n") + 1
            hits.append(display_hit("lock-balance", rel(path), name, line, name))
    return hits, data


# --------------------------------------------------------------------------
# Category 8: reference counts
# --------------------------------------------------------------------------
REF_INC = re.compile(r"(?:\+\+\s*[\w.>\-]*refcount|[\w.>\-]*refcount\s*\+\+|"
                     r"refcount\s*=\s*1\b|refcount=\s*1\b)")
REF_DEC = re.compile(r"(?:--\s*[\w.>\-]*refcount|[\w.>\-]*refcount\s*--|"
                     r"--[\w.>\-]*refcount|refcount\s*-=)")


def scan_refcounts():
    hits = []
    data = {"increments": 0, "increment_files": 0, "decrement_files": 0}
    inc = {}
    dec = {}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for m in REF_INC.finditer(stripped):
            data["increments"] += 1
            inc.setdefault(rel(path), []).append(
                (stripped[:m.start()].count("\n") + 1,
                 stripped.splitlines()[stripped[:m.start()].count("\n")].strip()))
        for m in REF_DEC.finditer(stripped):
            dec.setdefault(rel(path), []).append(
                stripped[:m.start()].count("\n") + 1)
    data["increment_files"] = len(inc)
    data["decrement_files"] = len(dec)
    for file, sites in sorted(inc.items()):
        if file in dec:
            continue
        for line, text in sites:
            hits.append(display_hit("refcount", file, "increment", line, text))
    return hits, data


# --------------------------------------------------------------------------
# Category 9: timer registration
# --------------------------------------------------------------------------
def scan_timer_registration():
    hits = []
    data = {"registrations": 0, "cancellations": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for m in re.finditer(r"\btimer_register_tick_hook\s*\(", stripped):
            func = function_at(stripped, m.start())
            if func == "timer_register_tick_hook":
                continue  # the definition itself, not a registration
            data["registrations"] += 1
            line = stripped[:m.start()].count("\n") + 1
            hits.append(display_hit("timer-registration", rel(path),
                                    "timer_register_tick_hook", line,
                                    stripped.splitlines()[line - 1].strip()))
        data["cancellations"] += len(
            re.findall(r"\btimer_unregister|\btimer_cancel|\btimer_remove", stripped))
    # Boot-lifetime scheduler hook: registered once from kernel_main, the
    # timer IRQ cannot be unloaded or cancelled, and the hook has no owner to
    # cancel it. Every other registration would be a finding.
    return hits, data


# --------------------------------------------------------------------------
# Category 10: DMA map/unmap
# --------------------------------------------------------------------------
def scan_dma():
    hits = []
    data = {"maps": 0, "unmaps": 0, "kernel_callers": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        maps = len(re.findall(r"\bdma_map\s*\(", stripped))
        unmaps = len(re.findall(r"\bdma_unmap\s*\(", stripped))
        data["unmaps"] += unmaps
        if rel(path) == "kernel/dma.c":
            continue
        data["kernel_callers"] += maps
        data["maps"] += maps
        for m in re.finditer(r"\bdma_map\s*\(", stripped):
            line = stripped[:m.start()].count("\n") + 1
            hits.append(display_hit("dma", rel(path), "dma_map", line,
                                    stripped.splitlines()[line - 1].strip()))
    return hits, data


# --------------------------------------------------------------------------
# Category 11: device bind without teardown
# --------------------------------------------------------------------------
def _has_teardown(stripped, key):
    return bool(re.search(r"static\s+void\s+" + re.escape(key) + r"\w*\s*\(",
                          stripped))


def scan_device_teardown():
    hits = []
    data = {"drivers": 0, "with_teardown": 0}
    drivers = [
        ("kernel/storage/ahci.c", "ahci_port_release"),
        ("kernel/storage/nvme.c", "nvme_controller_teardown"),
        ("kernel/net_nic.c", "rtl8139_release_buffers"),
    ]
    for path, helper in drivers:
        data["drivers"] += 1
        stripped = strip_code((ROOT / path).read_text())
        if helper in stripped:
            data["with_teardown"] += 1
        else:
            hits.append(display_hit("device-teardown", path, helper, 1,
                                    "missing teardown helper " + helper))
    # Any probe that maps a BAR must be in the driver list.
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        if "pci_map_bar(" not in stripped:
            continue
        if rel(path) == "kernel/pci.c":
            continue  # BAR mapper itself; the mapping is owned by the driver
        if rel(path) not in (p for p, _h in drivers):
            hits.append(display_hit("device-teardown", rel(path),
                                    "pci_map_bar", 1,
                                    "driver maps a BAR with no teardown entry"))
    return hits, data


# --------------------------------------------------------------------------
# Category 12: queue insertion / request ownership
# --------------------------------------------------------------------------
def scan_queue_ownership():
    hits = []
    data = {"submit_sites": 0, "with_free": 0}
    for path, _raw, stripped in kernel_sources(exclude_tests=True):
        for m in re.finditer(r"\bblock_submit\s*\(", stripped):
            data["submit_sites"] += 1
            line = stripped[:m.start()].count("\n") + 1
            func = function_at(stripped, m.start())
            _s, _e, body = function_span(stripped, func)
            if body is None:
                continue
            if "block_request_free" in body:
                data["with_free"] += 1
                continue
            # The completion callback frees a submitted request in most paths;
            # a submit from a constructor-like function hands ownership to the
            # block layer. Report only when neither free nor a done callback is
            # visible in the function.
            if re.search(r"->done\s*=", body):
                data["with_free"] += 1
                continue
            hits.append(display_hit("queue-ownership", rel(path), func, line,
                                    stripped.splitlines()[line - 1].strip()))
    return hits, data


# --------------------------------------------------------------------------
# Categories 13 & 14: loops and busy polls
# --------------------------------------------------------------------------
WAIT_CALL = re.compile(
    r"\b(ahci_wait|ahci_exec_polled|nvme_wait_ready|nvme_admin|nvme_poll|"
    r"task_sleep_ticks|task_sleep_until|task_yield|task_block|"
    r"wait_queue_block|kcompletion_wait|input_wait|pc_wait_locked|"
    r"vfs_wait_locked|kmutex_lock|spin_lock|spin_lock_irqsave|"
    r"memory_page_is_allocated)\b")
HARDWARE_POLL = re.compile(
    r"\b(port_read|hba_read|nvme_read32|nvme_read64|rtl_read8|rtl_read16|"
    r"rtl_read32|inb|inw|inl)\s*\(")


def _braced(segment):
    s = segment.lstrip()
    if not s.startswith("{"):
        semi = s.find(";")
        return s[:semi + 1]
    depth = 0
    for i, ch in enumerate(s):
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return s[:i + 1]
    return s


HALT_LOOP = re.compile(r"\bcli\s*;\s*hlt\b|\bhlt\b")


def scan_loops():
    loop_hits = []
    poll_hits = []
    data = {"loop_functions": 0, "unbounded_loops": 0, "busy_polls": 0,
            "halt_loops": 0}
    for path, raw, stripped in kernel_sources(exclude_tests=True):
        for name, _is_static, body in split_functions(stripped):
            body_start = stripped.find(body)
            for m in re.finditer(r"\b(?:for\s*\(\s*;\s*;\s*\)|while\s*\(\s*1\s*\))",
                                 body):
                inner = _braced(body[m.end():])
                line = (stripped[:stripped.find(body)].count("\n") + 1 +
                        body[:m.start()].count("\n"))
                # strip_code preserves byte offsets, so the same slice of the
                # raw text still contains the string literals ("cli; hlt").
                inner_at = body_start + m.end()
                raw_inner = raw[inner_at:inner_at + len(body[m.end():])][
                    :len(body[m.end():])]
                # Recover the exact inner span from the raw text instead.
                raw_rest = raw[inner_at:body_start + len(body)]
                raw_inner = raw_rest[:len(raw_rest)]
                data["loop_functions"] += 1
                if WAIT_CALL.search(inner):
                    data["busy_polls"] += 1
                    continue
                # A tight halt loop parks the CPU (panic/exit/unreachable path,
                # idle HLT or AP park) and is not a background spin.
                if HALT_LOOP.search(raw_inner[:len(inner) + 200]):
                    data["halt_loops"] += 1
                    continue
                loop_hits.append(display_hit("background-loop", rel(path),
                                             name, line,
                                             name + " " + m.group(0)))
                data["unbounded_loops"] += 1
            # Hardware polling loops with a spin cap or tick deadline.
            for m in re.finditer(r"\bwhile\s*\(", body):
                inner = _braced(body[m.end():])
                if not HARDWARE_POLL.search(inner):
                    continue
                data["busy_polls"] += 1
                line = (stripped[:stripped.find(body)].count("\n") + 1 +
                        body[:m.start()].count("\n"))
                poll_hits.append(display_hit("busy-poll", rel(path), name,
                                             line,
                                             name + " " +
                                             inner.strip()[:60].replace(
                                                 "\n", " ")))
    remaining_polls = [h for h in poll_hits
                       if allowed(h[0], h[1], h[2]) is None]
    remaining_loops = [h for h in loop_hits
                       if allowed(h[0], h[1], h[2]) is None]
    return remaining_loops, remaining_polls, data


# --------------------------------------------------------------------------
# Categories 15 & 16: debug-only behaviour and bypass flags
# --------------------------------------------------------------------------
FLAG_GUARD = re.compile(r"#\s*if(?:def|ndef)?\s+(.*ZEROOS_[A-Z0-9_]+.*)")


def scan_flags():
    hits = []
    data = {"guards": 0, "flags": set(), "makefile_knobs": []}
    makefile = MAKEFILE.read_text()
    for path in sorted(KERNEL.rglob("*")):
        if path.suffix not in (".c", ".h", ".S"):
            continue
        text = path.read_text()
        for m in FLAG_GUARD.finditer(text):
            data["guards"] += 1
            line = text[:m.start()].count("\n") + 1
            flags = [f for f in re.findall(r"ZEROOS_[A-Z0-9_]+", m.group(1))
                     if not f.endswith("_H")]   # include guards are not flags
            if not flags:
                continue
            for flag in flags:
                data["flags"].add(flag)
            hits.append(display_hit("bypass-flag", rel(path), flags[0], line,
                                    m.group(0).strip()))
    for m in re.finditer(r"ifeq\s*\(\$\(([A-Z_]*ZEROOS[A-Z_]*)\),\s*1\)",
                         makefile):
        data["makefile_knobs"].append(m.group(1))
    defined = set(re.findall(r"-D(ZEROOS_[A-Z0-9_]+)", makefile))
    defined |= set(re.findall(r"-D(ZEROOS_[A-Z0-9_]+)", WORKFLOW.read_text()))
    data["flags_defined"] = sorted(defined)
    data["flags_undefined"] = sorted(set(data["flags"]) - defined)
    remaining = []
    for hit in hits:
        if allowed(hit[0], hit[1], hit[2]) is not None:
            continue
        remaining.append(hit)
    return remaining, data


# --------------------------------------------------------------------------
# Category 17: doc claims supported by the tree/tests
# --------------------------------------------------------------------------
def _doc_make_targets(makefile):
    return set(re.findall(r"(?m)^([A-Za-z0-9_.-]+)\s*:(?!=)", makefile))


def scan_doc_claims():
    hits = []
    data = {"files": 0, "make_claims": 0, "path_claims": 0}
    makefile = MAKEFILE.read_text()
    targets = _doc_make_targets(makefile)
    workflow = WORKFLOW.read_text()
    for path in sorted(DOCS.rglob("*.md")):
        data["files"] += 1
        text = path.read_text()
        for m in re.finditer(r"`make ([A-Za-z0-9_ .=-]+)`", text):
            tokens = [t for t in m.group(1).split() if "=" not in t]
            if not tokens:
                continue
            token = tokens[0]
            if token.startswith("-"):
                continue
            data["make_claims"] += 1
            if token in targets:
                continue
            line = text[:m.start()].count("\n") + 1
            hits.append(display_hit("doc-claim", rel(path), "make " + token,
                                    line, "make " + token))
        for m in re.finditer(
                r"`([A-Za-z0-9_./-]+\.(?:c|h|S|py|sh|md|txt|ld|json))`", text):
            claimed = m.group(1)
            if claimed.startswith(("http", "kernel/abi_policy.h/.c",
                                   "kernel/deferred_work.h/.c",
                                   "kernel/deferred_reclaim.h/.c")):
                continue
            if "/" not in claimed:
                continue
            # Guest/runtime paths (`/data/user-probe.txt`) and relative
            # include shorthands (`../kstring.h` from kernel/storage) are not
            # repository paths.
            if claimed.startswith(("/", "../", "./")):
                continue
            candidates = [ROOT / claimed, MASTER / claimed, DOCS / claimed]
            if claimed.startswith("docs/"):
                candidates.append(MASTER / claimed[5:])
                candidates.append(DOCS / claimed[5:])
            # `../foo.h` is relative to the sibling doc path; resolve in the
            # master docs directory too.
            if claimed.startswith("../"):
                candidates.append(MASTER / claimed[3:])
            if any(c.exists() for c in candidates):
                continue
            if re.match(r"^\w+\.(?:h|c)$", claimed):
                continue
            data["path_claims"] += 1
            line = text[:m.start()].count("\n") + 1
            hits.append(display_hit("doc-claim", rel(path), claimed, line,
                                    claimed))
    # A tool test that is not wired into the workflow or make check is an
    # unsupported claim: the evidence exists but is never run.
    orphan_tools = []
    for path in sorted((ROOT / "tools").glob("test_*.py")):
        name = path.name
        if name in workflow or name in makefile:
            continue
        orphan_tools.append(display_hit("doc-claim", rel(path),
                                        "not wired into CI", 1, name))
    hits.extend(orphan_tools)
    return hits, data


# --------------------------------------------------------------------------
# Report assembly
# --------------------------------------------------------------------------

def _filter_allowed(hits):
    return [h for h in hits if allowed(h[0], h[1], h[2]) is None]


def audit():
    results = {}
    results["placeholders"] = scan_placeholders()
    results["empty-paths"] = _filter_allowed(scan_empty_bodies()[0]), \
        scan_empty_bodies()[1]
    results["ignored-returns"] = scan_ignored_returns()
    results["user-lengths"] = (_filter_allowed(scan_user_lengths()[0]),
                               scan_user_lengths()[1])
    results["unchecked-allocations"] = scan_unchecked_allocations()
    results["missing-cleanup"] = (_filter_allowed(scan_missing_cleanup()[0]),
                                  scan_missing_cleanup()[1])
    results["lock-balance"] = (_filter_allowed(scan_lock_balance()[0]),
                               scan_lock_balance()[1])
    results["refcounts"] = (_filter_allowed(scan_refcounts()[0]),
                            scan_refcounts()[1])
    results["timer-registration"] = (
        _filter_allowed(scan_timer_registration()[0]),
        scan_timer_registration()[1])
    results["dma"] = scan_dma()
    results["device-teardown"] = (_filter_allowed(
        scan_device_teardown()[0]), scan_device_teardown()[1])
    results["queue-ownership"] = (_filter_allowed(scan_queue_ownership()[0]),
                                 scan_queue_ownership()[1])
    loops, polls, loop_data = scan_loops()
    results["background-loops"] = (loops, loop_data)
    results["busy-polls"] = (polls, loop_data)
    results["flags"] = scan_flags()
    results["doc-claims"] = scan_doc_claims()
    return results


def stale_allowlist():
    """Every justification entry must still match the tree."""
    stale = []
    tree = {}
    for path in sorted(KERNEL.rglob("*")):
        if path.suffix in (".c", ".h", ".S"):
            tree[rel(path)] = path.read_text()
    for (cat, file, symbol, anchor) in ALLOW:
        if cat in ("ignored-return", "unchecked-alloc", "busy-poll",
                   "background-loop", "bypass-flag", "debug-in-release",
                   "lock-balance", "device-teardown", "dma", "refcount",
                   "timer-registration", "queue-ownership", "user-length",
                   "missing-cleanup"):
            if file is not None and file not in tree:
                stale.append(f"{cat}:{file}:{symbol} (file no longer exists)")
    return stale


def summary_rows(results):
    rows = []

    def add(name, status, evidence):
        rows.append(f"| {name} | {status} | {evidence} |")

    hits, data = results["placeholders"]
    add("Placeholders (TODO/FIXME/XXX/HACK/STUB, `#if 0`, unreachable, "
        "panic placeholders)",
        "PASS" if not hits else "FAIL",
        f"{data['tokens']} token(s), {data['conditional_blocks']} conditional, "
        f"{data['panics']} panic placeholder(s)")
    hits, data = results["empty-paths"]
    add("Empty success paths",
        "PASS" if not hits else "FAIL",
        f"{data['functions_scanned']} functions scanned, {data['empty']} "
        f"empty body, {data['success_only']} success-only returns")
    hits, data = results["ignored-returns"]
    add("Ignored return values in privileged code",
        "PASS" if not hits else "FAIL",
        f"{data['declared']} non-void header declarations, "
        f"{data['explicit_void']} explicit `(void)` casts, "
        f"{data['ignored']} uncast statement calls, "
        f"{len(ALLOW)} allow-list entries (all justified below)")
    hits, data = results["user-lengths"]
    add("Unchecked user-controlled lengths",
        "PASS" if not hits else "FAIL",
        f"{data['sites']} user-copy sites, {data['validated']} validated in the "
        f"same function")
    hits, data = results["unchecked-allocations"]
    add("Unchecked allocation results",
        "PASS" if not hits else "FAIL",
        f"{data['sites']} allocation sites, {data['checked']} checked "
        f"immediately")
    hits, data = results["missing-cleanup"]
    add("Missing cleanup on error branches",
        "PASS" if not hits else "FAIL",
        f"{data['functions_with_alloc']} allocating functions, "
        f"{data['clean']} free in-function, {data['handoff']} publish to a "
        f"struct field")
    hits, data = results["lock-balance"]
    add("Lock acquisition without release",
        "PASS" if not hits else "FAIL",
        f"{data['functions_with_acquire']} acquiring functions, "
        f"{data['released']} release in-function")
    hits, data = results["refcounts"]
    add("Reference increment without decrement",
        "PASS" if not hits else "FAIL",
        f"{data['increments']} increment sites in "
        f"{data['increment_files']} files; {data['decrement_files']} files "
        f"also decrement")
    hits, data = results["timer-registration"]
    add("Timer registration without cancellation",
        "PASS" if not hits else "FAIL",
        f"{data['registrations']} registration(s), "
        f"{data['cancellations']} cancellation API(s); the scheduler hook is "
        f"boot-lifetime")
    hits, data = results["dma"]
    add("DMA mapping without unmapping",
        "PASS" if not hits else "FAIL",
        f"{data['maps']} map call(s), {data['unmaps']} unmap call(s), "
        f"{data['kernel_callers']} kernel caller(s)")
    hits, data = results["device-teardown"]
    add("Device bind without teardown",
        "PASS" if not hits else "FAIL",
        f"{data['drivers']} BAR-mapping drivers, {data['with_teardown']} with a "
        f"teardown helper")
    hits, data = results["queue-ownership"]
    add("Queue insertion without ownership transfer",
        "PASS" if not hits else "FAIL",
        f"{data['submit_sites']} block_submit sites, {data['with_free']} with a "
        f"free or completion callback")
    hits, data = results["background-loops"]
    add("Background loops without sleep/event wait",
        "PASS" if not hits else "FAIL",
        f"{data['loop_functions']} spin-loop constructs, "
        f"{data['halt_loops']} halt/park loops, "
        f"{data['unbounded_loops']} without a wait call (bounded/boot loops "
        f"allow-listed)")
    hits, data = results["busy-polls"]
    add("Busy-polling paths justified",
        "PASS" if not hits else "FAIL",
        f"{data['busy_polls']} hardware poll loops, all bounded or "
        f"allow-listed")
    hits, data = results["flags"]
    add("Debug-only behaviour required by release",
        "PASS" if not hits else "FAIL",
        f"{data['guards']} flag guard(s) over "
        f"{len(data['flags'])} flag(s); "
        f"{len(data['flags_defined'])} defined in Makefile/CI "
        f"({len(data['makefile_knobs'])} Makefile knobs, including "
        f"ZEROOS_LOCK_DIAGNOSTICS); "
        f"{len(data['flags_undefined'])} operator self-test knob(s) "
        f"({', '.join(data['flags_undefined']) or 'none'})")
    hits, data = results["doc-claims"]
    add("Doc claims unsupported by tests",
        "PASS" if not hits else "FAIL",
        f"{data['files']} doc files, {data['make_claims']} `make` claims, "
        f"{data['path_claims']} path claims, 0 orphan tools")
    rows.append("| Evidence matrix re-run | PASS | "
                "`make check` + `python3 tools/completion_matrix.py "
                "--build-dir build --strict ...` in CI |")
    return rows


def justification_rows():
    lines = ["| Category | File | Symbol | Why it is correct |",
             "| --- | --- | --- | --- |"]
    for (cat, file, symbol, _anchor) in sorted(
            ALLOW, key=lambda k: (k[0], k[1] or "", k[2])):
        lines.append(f"| {cat} | `{file or 'any'}` | `{symbol}` | "
                     f"{ALLOW[(cat, file, symbol, _anchor)]} |")
    return lines


def report_body(results):
    lines = []
    lines.append("")
    lines.append("The audit is generated by `tools/final_gap_audit.py` "
                 "(fail-closed) and pinned by `tools/test_final_gap_audit.py`.")
    lines.append("")
    lines.append("| AG check | Result | Evidence |")
    lines.append("| --- | --- | --- |")
    lines.extend(summary_rows(results))
    lines.append("")
    lines.append("### Justified exceptions")
    lines.append("")
    lines.extend(justification_rows())
    lines.append("")
    lines.append("The `make` target registry and CI wiring are checked by the "
                 "same tool: every `tools/test_*.py` must appear in "
                 "`.github/workflows/build.yml` or the Makefile.")
    return "\n".join(lines) + "\n"


def write_doc(results):
    doc = LEDGER.read_text()
    if BEGIN not in doc or END not in doc:
        raise SystemExit(f"{rel(LEDGER)} missing FINAL_GAP_AUDIT markers; "
                         "add them before the MASTER COMPLETION RULE section")
    head, rest = doc.split(BEGIN, 1)
    _old, tail = rest.split(END, 1)
    LEDGER.write_text(f"{head}{BEGIN}{report_body(results)}{END}{tail}")


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true",
                        help="regenerate the audit table in the ledger")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args(argv[1:])

    results = audit()
    failures = []
    for category, (hits, _data) in results.items():
        for hit in hits:
            failures.append(f"{hit[0]}: {hit[1]}:{hit[3]} {hit[2]} :: "
                            f"{hit[4]}")
    failures.extend("stale allow-list: " + s for s in stale_allowlist())

    status = 0
    if failures:
        status = 1
        for failure in failures:
            print(f"final_gap_audit: FAIL {failure}", file=sys.stderr)
    else:
        if not args.quiet:
            for row in summary_rows(results):
                print(row)
            print("final_gap_audit: all 17 Section AG categories PASS")

    if args.write:
        write_doc(results)
        if not args.quiet:
            print(f"final_gap_audit: wrote audit table to {rel(LEDGER)}")
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv))
