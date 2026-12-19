# ZEROOS — Full-Repo Bug Audit Report (Stage 0 → Stage 10)

- **Date:** 2026-12-17
- **Branch:** `arena/da9d1e88-zeroos` (base `668b82bb`)
- **Role:** Senior developer / hacker / OS-dev team audit — **findings only, no fixes applied**
- **Scale audited:** ~35k LOC kernel + ~26k LOC userspace + tools/CI (~61k C/S lines total)

---

## 1. Methodology

| Layer | What was run / reviewed |
|---|---|
| Build | `make elf` — clean under `-Wall -Wextra -Werror -O2` (no warnings) |
| Host test suites | `hardware-core-test` (all net/crypto/input/usb/audio/dma/pci tests), `desktop-check` (**121,311 checks, 0 failures**), `compat-check` (182), `block-op-stats-test`, `storage-tools-check` (GPT/ZJFS/fsck host self-test), `userspace-abi-check`, `session-font-check` |
| Stage gates | `stage1…stage10` cert scripts — **all PASS** |
| Python regression | every `tools/test_*.py` — **ALL PASS** |
| Static analysis | `gcc -fanalyzer` over **all** kernel translation units (scheduler, process, thread, task, memory, vmm, syscall, ipc, user, exec, elf, gdt, interrupts, smp, apic, timer, storage/*, net_*, pci, fb, input, dma, …) — 1 warning total (false positive, see F-10) |
| Multiboot | `verify_multiboot2.py` — PASS |
| Manual deep review | `boot.S`, `ap_trampoline.S`, `isr.S` epilogue, `context.S`, `task.c` (scheduler core), `memory.c`, `vmm.c`, `tlb.c`, `gdt.c`, `interrupts.c`, `syscall.c`, `ipc.c`, `wait.c`, `shmem.c` (structure), `fsyscall.c`, `vfs.c`, `zjfs.c` (dirent paths), `cert_lib.sh`, stage cert scripts, Makefile, workflows |
| Not runnable here | `make iso` (grub-mkrescue/xorriso not installed in sandbox), QEMU boot tests (qemu-system-x86_64 absent) — CI covers these upstream |

**Bottom line:** this codebase is unusually hardened (lock-order docs, invariant panics, provenance checks, self-tests at boot). Everything below was found by targeted hunting, not by the test suites — i.e., these are precisely the bugs the gates do **not** catch.

---

## 2. Findings

Severity: **HIGH** > **MEDIUM** > **LOW** > **INFO**. IDs are stable for tracking.

### F-01 — HIGH — SMP TLB-shootdown ack-timeout → guaranteed kernel panic (deadlock-shaped race)

- **Where:** `kernel/tlb.c:66-95` (`request_remote_locked`), `kernel/tlb.c:196-206` (`tlb_invalidate_page`), `kernel/sync.c:70-75` (`spin_lock_irqsave` = `read_rflags(); cli; spin`), consumer `kernel/vmm.c:56-59` (`invalidate_page` → `cli; hlt` on failure)
- **Bug:** `tlb_invalidate_page()` / `tlb_flush_all()` acquire `tlb_lock` **with interrupts disabled** and then busy-wait (fixed **1,000,000** `pause` spins) for *remote* CPUs to acknowledge the shootdown IPI. A second CPU that reaches `spin_lock_irqsave(&tlb_lock)` in that window is spinning **with IF=0** and therefore **cannot service the very IPI** the lock holder is waiting for. The holder's spin budget expires → returns `-1` → `vmm.c invalidate_page()` executes `cli; hlt` → **permanent panic**. Symmetric case: any CPU sitting in a long *other* `irqsave` critical section (e.g., `process_lock` copies, `task_lock` table validation) misses the IPI the same way.
- **Impact:** intermittent, timing-dependent **SMP kernel panic** under concurrent unmap/protect activity from two CPUs (process exit + munmap storms, exec, TLB churn during stress). Narrow window (µs) but repeatable; the failure mode is fatal by design (`cli;hlt`), not a recoverable error.
- **Why tests miss it:** host tests never run 2 CPUs contending on `tlb_lock`; QEMU CI windows are too tight to hit it reliably.
- **Direction (not applied):** never wait for remote acks with local IF=0 while holding the lock the receivers might need; or make the wait interruptible / raise the timeout and treat timeout as retryable rather than fatal.

### F-02 — MEDIUM — `wait()` syscall: large/wrapping timeouts return `ETIMEDOUT` immediately

- **Where:** `kernel/syscall.c:482-499` (deadline build, `deadline=~0ULL` at :498) + signed expiry checks (`(long long)(deadline-timer_ticks())<=0`, e.g. :521 and the non-block path below it)
- **Bug:**
  1. `deadline=timer_ticks()+timeout; if (deadline<timer_ticks()) deadline=~0ULL;` — saturates to `~0ULL` on wrap. But `~0 - now` interpreted as `long long` is **negative** (`-(now+1)`), so the very first expiry check concludes "already expired" → **instant `ETIMEDOUT`**.
  2. Independently, any `timeout ≥ 2^63` (no wrap needed) makes `(long long)(deadline-now)` negative (bit63 set) → also **instant `ETIMEDOUT`**.
  3. Minor: `timer_ticks()` is read twice for the wrap test (`t1` for addition, `t2` for compare) — a tick between the reads can falsely saturate a *tiny* timeout.
- **Impact:** user passes a "very long" wait (e.g., `2^63` ticks or all-ones) expecting a long/infinite wait and gets immediate timeout — wrong syscall semantics; apps built on `ZEROOS_SYS_WAIT` with large timeouts misbehave. Compare: `task_sleep_until()` *rejects* half-range deadlines with `-1`, and IPC validates `timeout>0x7fffffffffffffff → -EINVAL` — only the WAIT path converts them to instant timeouts. Inconsistent contract.
- **Direction:** validate `timeout` against the signed half-range up front (`EINVAL` or clamp to a representable future deadline), compute the deadline from a single `timer_ticks()` snapshot.

### F-03 — MEDIUM/LOW — `exit()` syscall double-decrements per-CPU IRQ depth on failure path

- **Where:** `kernel/syscall.c:220-230` (`cpu_irq_exit()` then `thread_exit()`; on failure `break`) + `kernel/interrupts.c:224-230` (syscall vector always calls `cpu_irq_exit()` after `syscall_dispatch`)
- **Bug:** success path of `ZEROOS_SYS_EXIT` never returns (task handed off), so the explicit `cpu_irq_exit()` correctly compensates for the skipped epilogue. But if `thread_exit()` **fails** (thread already ZOMBIE/UNUSED or `process_thread_exited` error), control `break`s out and `interrupt_dispatch` calls `cpu_irq_exit()` **again** → `irq_depth` transiently reads 0 **while still inside the ISR**.
- **Impact:** today `cpu_irq_depth()` has **no consumers**, and `cpu_irq_exit()` guards `if (irq_depth)` so no underflow — so no visible breakage *yet*. It is a latent invariant corruption: any future safety check keyed on "in interrupt context" would be wrong exactly on this path. (The sibling path `contain_user_exception()` is safe — failure there halts.)
- **Direction:** move `cpu_irq_exit()` after the failure check, or don't call it on the failure path.

### F-04 — LOW — IPC channel create leaks a capability on second-alloc failure

- **Where:** `kernel/ipc.c:268-283`
- **Bug:** if `capability_alloc_locked(owner, peer, …)` (2nd) fails (table full), the cleanup does `capability_lookup_locked(owner, *local_out)` then `capability_drop_locked(capability)`. If the lookup returns NULL (it shouldn't, but the code tolerates NULL elsewhere), `capability_drop_locked(NULL)` no-ops and `*local_out=0` — the **local capability slot stays `used=1`** forever (until `ipc_process_revoke` at process exit), and `endpoint_destroy_locked(local)` is never reached for that path (only `peer` is destroyed while `local` may still hold a ref → local endpoint also never destroyed → `reserved` refcount stuck).
- **Impact:** capability-table / endpoint-slot exhaustion under repeated create failures (a process can burn all 128 slots by racing ENOMEM paths); only reclaimed at process exit.
- **Direction:** drop the local capability via the already-known slot/index rather than a re-lookup, and destroy `local` explicitly.

### F-05 — LOW — `vmm_space_destroy()` can fail mid-walk after partially freeing page tables

- **Where:** `kernel/vmm.c:590-630` (returns `-1` at :615-616 *after* earlier `page_free(pt)`/`page_free(pd)` iterations)
- **Bug:** if `mapped_pages` accounting is short (or `memory_page_release` fails on any owned leaf), the function returns `-1` **half-way**: some `pt`/`pd` pages are already `page_free`d but `space->root` still points at the partially-freed hierarchy. A caller that treats `-1` as "space still alive" now walks **freed page-table pages** (UAF), and a retry double-frees.
- **Impact:** only triggers on an already-inconsistent accounting state, but the "defensive" check converts a detectable inconsistency into use-after-free/double-free — worse than the condition it guards.
- **Direction:** validate/complete the walk in two phases (count first, free second), or on error force a full teardown instead of returning with a half-destroyed tree.

### F-06 — LOW — IST exception stacks: 4 KiB, guard word written but **never checked**

- **Where:** `kernel/gdt.c:118-131` (`ist_stacks[i]=page_alloc()` = one page; `*(uint64_t*)stack = ZEROOS_STACK_GUARD`)
- **Bug:** repo-wide grep shows the IST guard constant is **written but never read** (only the *boot* stack guard is verified via `boot_stack_guard_ok()`, and task stacks via `task_stack_guard_ok()`). An IST stack overflow (deep #PF/#GP path — e.g., nested fault while formatting the panic dump) silently corrupts the adjacent physical page; nothing detects it. IST stacks are also only 4 KiB with no expansion.
- **Impact:** silent memory corruption on the most critical error paths — the panic/diagnostic path itself can be the thing that corrupts memory.
- **Direction:** check IST guards when handling any exception on IST, and/or enlarge IST stacks (2–4 pages) with a real guard page.

### F-07 — LOW — `fs_mmap` past-EOF guard defeated by integer overflow

- **Where:** `kernel/storage/fsyscall.c:218`
- **Bug:** `if (offset + pages*4096U > ((inode->size+4095U)&~4095ULL)) rc=-SE_NXIO;` — `offset` is a full `uint64_t` (only `offset%4096==0` checked at :162). A huge `offset` (e.g., `~0ULL-4095` rounded) makes `offset+pages*4096` **wrap** to a small value → guard passes → the populate loop runs `map_page(inode, index=offset/4096+i, …)` with an absurd index. Safety then depends entirely on ZJFS rejecting the block index (which it does for sane limits) — the stated "Mapping past-EOF is refused" contract itself is bypassable.
- **Impact:** contract bypass; worst case is an unexpected sparse-file extent creation or error-path confusion rather than memory unsafety (ZJFS bounds still apply).
- **Direction:** check `offset > ~0ULL - pages*4096` (overflow) before the comparison.

### F-08 — LOW (process/gate) — Stage certification markers grep **source text**, not runtime output

- **Where:** `tools/cert_lib.sh:24-40` (`require_marker` → `grep -rqF "$pattern" "$f"`), used by `tools/stage1…stage10_*.sh`
- **Bug:** `stageN-cert` gates pass as long as the marker **string exists in the .c sources** (e.g., `"ZEROOS: scheduler certification passed."`). A feature whose runtime self-test was deleted/disabled/never reached still passes `make check`'s stage gate. The stronger evidence (serial-log assertion, symbols, host binaries) exists only partly (`require_symbols`, `require_binary`) and the real boot evidence lives only in GitHub Actions QEMU jobs.
- **Impact:** local `make check` overstates certification; a regression that removes runtime execution but keeps the printf string is invisible to the stage gate.
- **Direction:** assert markers against captured serial output from a boot (as CI does), not against source files.

### F-09 — LOW (theoretical) — Multiboot handoff passed in EDI/ESI without zero-extending upper halves

- **Where:** `boot/boot.S:31-32` (`mov %ebx, %edi` / `mov %eax, %esi` in 32-bit/compatibility mode) consumed by `call kernel_main` in long mode
- **Bug:** in compatibility mode a 32-bit `mov` does **not** zero the upper 32 bits of the 64-bit register (zero-extension is a 64-bit-mode-only rule). `kernel_main(uint64 magic, uint64 info)` therefore reads `RDI/RSI` whose upper halves are whatever firmware/GRUB left. Real GRUB/QEMU leave them 0, which is why boots work — but the Multiboot2 spec does not guarantee it.
- **Impact:** theoretical garbage magic/pointer → immediate fault at boot on a stricter firmware path.
- **Direction:** `xor %edi,%edi` before, or move with explicit 64-bit zeroing after entering long mode.

### F-10 — INFO (false positive, documented) — `gcc -fanalyzer` NULL-deref at `kernel/process.c:118`

- The analyzer reports `dereference of NULL 'parent'` in `process_child_link_locked`. Manual trace: every caller guards (`!parent` return in preflight :146-148, `parent &&` in `process_create` :246, `!process_pointer_valid(parent)` in lookup/wait/reap paths), and the function itself rejects NULL via `process_pointer_valid()` at :81 before reaching :118. The analyzer loses the "valid ⇒ non-NULL" implication across the inlined range check. **Not a real bug** — recorded so it isn't re-reported.

### F-11 — INFO — Timed IPC waits poll at 1-tick granularity

- **Where:** `kernel/ipc.c` — `ipc_send_timeout` / `ipc_receive_timeout` / `ipc_pipe_*` / `ipc_event_wait_timeout` all do `task_sleep_ticks(1)` in a loop after unlocking, instead of sleeping directly to the deadline (`task_sleep_until(deadline)` exists).
- **Impact:** a 10-second timed send wakes the task ~1000× (timer-tick churn, cache/lock traffic). Correctness OK; efficiency O(timeout).

### F-12 — INFO — `capability_drop_locked()` duplicated branches

- **Where:** `kernel/ipc.c:145-165` — the `endpoint->count==0` branch and the `else` branch perform **identical** refcount-decrement/destroy logic. The condition on queued-message count is meaningless for a capability refcount. Dead code / misleading intent; no functional effect today.

### F-13 — INFO — `zj_rec_fill()` has no internal bounds assertion

- **Where:** `kernel/storage/zjfs.c:1313-1322` — `memcpy(d+off+8, name, length)` trusts the caller that `rec_len >= 8+length`. Current callers all check `need=ZJ_REC_ALIGN(8+length)` first (`zj_dir_add` :1347, :1359, :1367, and fixed strings at :1383/:2287) and VFS caps names at 255 — safe **today**, but one future caller skipping the check overflows a 4 KiB directory block. Defense-in-depth gap.

### F-14 — INFO — `vmm_map_page()` error path leaks empty intermediate tables

- **Where:** `kernel/vmm.c:246-262` — `ensure_table()` may allocate a new `pdpt`/`pd`/`pt` page; if a later step fails (e.g., target leaf already present, `memory_page_retain` fails), the freshly allocated empty tables are left installed (never rolled back). Repeated failed maps can slowly consume free pages. Bounded in practice (tables reused once installed).

### F-15 — INFO — TLB ack timeout is a fixed spin budget used as a correctness gate

- **Where:** `kernel/tlb.c:80` (`spins<1000000ULL`) — related to F-01: even without lock contention, a remote CPU delayed >~1–2 ms with IF=0 (long `irqsave` section under load / slow vCPU) turns a routine shootdown into a fatal `cli;hlt`. Timeouts should be retried, not fatal.

### F-16 — INFO — Boot GDT data descriptor sets L=1

- **Where:** `boot/boot.S:116` — `.quad 0x00af92000000ffff` gives the **data** segment `L=1` (SDM reserves L for data segments; convention is `0x00cf92…`). Harmless on all tested CPUs (L ignored for data in long mode), but it is a spec nit that a stricter emulator could flag.

### F-17 — INFO — Sandbox environment limitations (not repo bugs)

- `make iso` fails here because `grub-mkrescue`/`xorriso` are absent (Makefile's `tools/build_iso.py` fallback also requires an El Torito boot image). `qemu-system-x86_64` absent → boot/runtime milestone tests could not be executed in this audit; upstream CI (`.github/workflows/build.yml`, `stage1-scheduler.yml`) covers them. All non-boot gates were executed locally and pass.

---

## 3. Per-stage coverage summary

| Stage | Area | Result |
|---|---|---|
| 0 | Governance/build | Build clean, all python gates pass; F-08 (weak local cert gates), F-17 (toolchain) |
| 1 | Boot / GDT / interrupts / scheduler / memory / VMM / SMP | Deep review; **F-01 (TLB SMP panic race)**, F-03, F-06, F-09, F-10, F-14, F-16 — core scheduler/memory reviewed with **no defects found** (task.c invariants are extensive) |
| 2 | Userspace / syscalls / IPC / shmem / exec-ELF | **F-02 (wait timeout)**, F-03, F-04, F-11, F-12; syscall ABI pointer validation is thorough; handle encoding verified in-range (IPC 128 ≤ 255, shmem 64 ≤ 255) |
| 3 | Block / GPT / VFS / ZJFS / page cache / fsyscall | **F-05, F-07, F-13**; dirent/path/mount bounds verified manually; host self-tests + fsck recovery pass |
| 4 | PCI / net stack / input / audio / USB / drivers | No defects found beyond INFO; packet-length validation spot-checked (`net_udp_parse` etc. bounds-checked); full host suites pass |
| 5 | Display / desktop compositor / session | `display_present_request_valid` arithmetic fully verified (no div-0, no overflow); 121,311 desktop checks pass |
| 6–10 | Security / GPU-media / compat / AI-perf / release | Stage certs pass; `require_symbols`/`require_binary` are real checks; release `dd` instructions are print-only (not executed); stage10 gate fixed a prior always-PASS bug (documented in script) |

## 4. What was reviewed and found CLEAN (high-signal)

- `memory.c` allocator: bitmap/summary/refcount math, multiboot range policy, wrap guards — no defects.
- `task.c` scheduler: lock order, handoff markers, runqueue ownership, sleep-queue wrap ordering, affinity/offline races — no defects found; invariant panics cover the classic failure modes.
- `context.S` / `isr.S` epilogue / `interrupt_dispatch` tagged-return contract — consistent (bit0 = cooperative, bit1 = handoff).
- `wait.c` two-phase prepare/commit — correct IF handling in both in-ISR and hypothetical IF=1 callers; no lost-wakeup window.
- `gdt.c` descriptor math, TSS/IST wiring, `load_runtime_gdt` far-return — correct (after byte-level verification).
- `syscall.c` copy paths: all user pointers validated via `process_address_space_is_user_range` before copy; `DISPLAY_PRESENT` chunking math verified against `display_present_request_valid`.
- `smp.c` AP trampoline far-pointer patching (offset + selector 0x08) — correct.

## 5. Priority order if/when fixes are wanted

1. **F-01** (intermittent SMP panic) — highest practical risk.
2. **F-02** (wrong syscall semantics for large timeouts).
3. **F-06 / F-05** (silent corruption paths on error handling).
4. **F-03, F-04, F-07, F-09** (latent/edge-case correctness).
5. **F-08** (make local certification gates mean what they claim).

*No code was modified in this audit — per request, findings only.*
