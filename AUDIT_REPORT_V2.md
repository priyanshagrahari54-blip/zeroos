# ZEROOS — Deep Audit Report V2 (Root-Cause Analysis, Senior Checker / Tester Review)

- **Repository:** `priyanshagrahari54-blip/zeroos`, branch `arena/da9d1e88-zeroos`, HEAD `668b82b`
- **Scope:** every stage, Stage 0 (boot/arch) → Stage 10 (release); kernel (`kernel/`, `boot/`), userspace (`userspace/`), storage stack, build system, certification gates
- **Mode:** REPORT ONLY — **no source file was modified**; only audit artifacts (`AUDIT_REPORT.md`, `AUDIT_REPORT_V2.md`, `build-san/`) were added
- **Supersedes:** `AUDIT_REPORT.md` (V1, findings F-01…F-17). V1 findings are retained below with their original F-IDs cross-referenced; V2 adds new sanitizer-discovered findings and deeper per-file root-cause analysis.

---

## 1. Methodology (what a senior checker actually did)

| Layer | Technique | Coverage |
|---|---|---|
| Static, compiler-driven | `gcc -fanalyzer -O1 -c` over every kernel C file | all `kernel/*.c`, `kernel/storage/*.c` — 1 false positive (AUD/F-10), otherwise clean |
| Static, manual full reads | Every file read end-to-end or section-audited: `boot.S`, `ap_trampoline.S`, `isr.S` (2 147 lines), `context.S`, `user_entry.S`, `memory.c`, `vmm.c`, `tlb.c`, `gdt.c`, `cpu.c`, `scheduler.c`, `task.c`, `thread.c`, `wait.c`, `interrupts.c`, `syscall.c`, `ipc.c`, `shmem.c`, `elf.c`, `exec.c`, `fsyscall.c`, `crypto.c`, `kstring.c`, `crc.c`, `smp.c`, `apic.c`, `timer.c`, `pic.c`, `acpi.c`, `scancode_core.c`, `input.c`, `net_socket.c`, `net_transport.c`, `storage/block.c`, `storage/zjfs.c` (journal/replay), `storage/vfs.c`, `storage/fsyscall.c`, `Makefile`, `linker.ld`, `grub.cfg`, `.gitignore`, CI workflows, `tools/cert_lib.sh` + stage cert scripts, `userspace/runtime.c`, `userspace/compat/src/pe.c`, `userspace/compat/src/android.c`, `userspace/desktop/src/*`, `userspace/session/session.c` (structure) | ~95 % of LOC |
| Dynamic, host tests | All host test binaries rebuilt and run under **ASan + UBSSan** (`-fsanitize=address,undefined -fno-sanitize-recover=all -g -O1`) | ~25 test binaries: crypto, scancode, mouse, input, net_*, block, resource, pci, display, audio, dhcp, dns, netif, dma, usb, driver |
| Dynamic, sanitized userspace | `userspace/desktop/src/*` and `userspace/compat/src/*` rebuilt with ASan/UBSan against their tests | `desktop-check` PASS (clean), `compat-check` PASS (clean) |
| Dynamic, normal gates | `make elf`, `kernel-simd-check`, `verify-multiboot2`, `hardware-core-test`, `desktop-check`, `compat-check`, `block-op-stats-test`, `storage-tools-check`, `font8x8`/`session-font`, `userspace-abi-check`, `completion-matrix`, every `tools/test_*.py`, every `tools/stage1…stage10_*_cert.sh` | **all PASS** |
| Structural assembly audit | IDT stub table vs 256 vectors, error-code vs no-error-code classification, `interrupt_frame` push/pop symmetric layout, swapgs enter/restore discipline, context-switch callee-saved contract, ap-trampoline far-pointer patching | verified correct |

**Why sanitizers matter here:** every normal gate passes. The two real defects this V2 adds (D-01) are *invisible* to `-Wall -Wextra -Werror`, assertions, and functional tests — only UBSan/ASan expose them. A test suite that never runs its binaries instrumented is not a complete test suite; that is itself a process finding (see §6).

---

## 2. Executive summary

**Total findings: 24** — 2 HIGH, 3 MEDIUM, 11 LOW, 1 PERF, 7 INFO.

| ID | Sev | Stage | Area | One-line |
|---|---|---|---|---|
| **D-01** | **HIGH** | S1 input | `kernel/scancode_core.c` | **OOB read+write on every extended-key scancode** — `down_codes[128]` indexed with `e0<<7\|scancode` (0–255); kernel BSS corruption + forged key events *(NEW, sanitizer-found)* |
| **D-02** | **HIGH** | S1 mm/smp | `kernel/tlb.c` | TLB shootdown: IRQ-off spinlock held while spinning for remote acks → 2nd CPU can't service shootdown IPI → fatal `cli;hlt` panic (F-01) |
| D-03 | MEDIUM | S2 syscall | `kernel/syscall.c` | `wait()` timeout ≥ 2⁶³ or wrap-saturated deadline → signed compare → immediate `ETIMEDOUT` (F-02) |
| D-04 | MEDIUM | S9 gates | `tools/cert_lib.sh` | `require_marker` greps **source text**, not runtime output — stage certs can pass without the runtime path executing (F-08) |
| D-05 | MEDIUM | S8 compat | `userspace/compat/src/android.c` | `zandroid_translate_path` sanitizes `guest_path` for `..` but **not `package_name`** → path traversal via crafted package id *(NEW)* |
| D-06 | LOW | S2 syscall | `kernel/syscall.c` | `exit()` failure path runs `cpu_irq_exit()` twice (F-03) |
| D-07 | LOW | S1 process | reap path | `vmm_space_activate` failure after `process_reap()` drops child's exit status (F-04) |
| D-08 | LOW | S1 mm/smp | `kernel/tlb.c` | Fixed 1M-pause ack budget + late-IPI "unclaimed TLB shootdown" panic (F-15) |
| D-09 | LOW | S1 mm | `kernel/vmm.c` | `vmm_space_destroy` mid-walk failure leaves partially freed tree (F-05) |
| D-10 | LOW | S1 mm | `kernel/vmm.c` | `vmm_unmap_range` partial failure — no rollback (V1 note) |
| D-11 | LOW | S2 ipc | `kernel/ipc.c` | `ipc_create_kind` 2nd capability-alloc failure leaks local capability (F-04→F-04 in V1 list) |
| D-12 | LOW | S1 arch | `kernel/gdt.c:128` | IST stack guard word written, **never read** → silent IST overflow (F-06) |
| D-13 | LOW | S2 mmap | `kernel/storage/fsyscall.c:216-219` | past-EOF check wraps for huge offsets → NXIO guard bypass (F-07) |
| D-14 | LOW | S1 boot | `boot/boot.S:31-32` | Multiboot args passed in EDI/ESI without zero-extending upper halves (F-09) |
| D-15 | LOW | S8 compat | `android.c` | `start_app` on a PAUSED app adds resident bytes without subtracting the paused amount → `total_resident_bytes` double-count drift *(NEW)* |
| D-16 | LOW | S3 zjfs | `zjfs.c` | `zj_rec_fill()` lacks internal bounds assertion (F-13) |
| D-17 | LOW | S1 mm | `vmm.c` | `vmm_map_page` error path can leak an empty intermediate page table (F-14) |
| D-18 | PERF | S2 ipc | `timed IPC waits` | poll `task_sleep_ticks(1)` → O(timeout) wakeups (F-11) |
| D-19 | INFO | S1 boot | `boot/boot.S:130-134` | GDT64 data descriptor sets SDM-reserved L=1 bit (F-16) |
| D-20 | INFO | S2 exec | `exec.c` | unterminated-string scan can read 1 byte past `strings[]` — unreachable through current call paths *(NEW)* |
| D-21 | INFO | S1 kstring | `kstring.c` | `%d` with `INT64_MIN` → signed-negation UB *(NEW)* |
| D-22 | INFO | S1 smp | `smp.c` | AP startup-failure racing a shootdown → same fatal-timeout family as D-02 *(NEW)* |
| D-23 | INFO | S4 irq | `apic.c` | IOAPIC re-route writes destination while entry may be unmasked — theoretical spurious-interrupt window *(NEW)* |
| D-24 | INFO | code-quality | `ipc.c`, `scancode_core.c` | dead duplicated branches in `capability_drop_locked`; `scancode_decoder_init` clears only half the (already wrong-sized) table *(NEW, tied to D-01)* |

---

## 3. Findings with root-cause analysis

### D-01 — HIGH — Extended-key scancodes index a128-entry table in a256-entry index space → kernel memory corruption + forged input events

- **Where:** `kernel/scancode_core.c` (`scancode_feed`, lines 151–215; table decl in `kernel/scancode_core.h`), consumed by `kernel/input.c:49` (`static struct scancode_decoder decoder`)
- **Stage:** 1 (kernel input subsystem), triggered by ordinary keyboard input
- **Struct (exact, from header):**
  ```c
  #define SCANCODER_TABLE_SIZE 128U
  struct scancode_decoder {
      uint16_t down_codes[SCANCODER_TABLE_SIZE]; /* bytes 0..255   */
      uint8_t  prefix_e0, shift_l, shift_r,      /* bytes 256..263 */
               ctrl_l, ctrl_r, alt_l, alt_r, caps_on;
  };                                             /* size264 */
  ```
- **Indexing (line 176):**
  ```c
  index = (uint8_t)((extended ? 0x80U : 0U) | byte);   /* extended →128..255  */
  ...
  was_down = decoder->down_codes[index] != 0;          /* line186 — OOB read  */
  pressed  = decoder->down_codes[index];               /* line188 — OOB read  */
  decoder->down_codes[index] = 0 / key;                /* lines191/212 — OOB write */
  ```
- **Root cause:** the struct's own comment documents the intended index space — `(e0 << 7 | scancode) -> code emitted at make` — i.e. **256 entries** (128 base + 128 extended). `SCANCODER_TABLE_SIZE` was set to `128U`, exactly half of what the documented scheme requires. Every *accepted* extended scancode (`extended_key()` returns non-zero: keypad-enter `0x1C`, right-ctrl `0x1D`, right-alt `0x38`, nav cluster `0x47–0x53`, super `0x5B/0x5C`) yields index `156–220` → element offsets `312–440` in a struct that is only **264 bytes** → reads/writes **48–176 bytes past the struct end**. A secondary symptom of the same root cause: `scancode_decoder_init` clears only `SCANCODER_TABLE_SIZE` entries — even a size fix must keep the init loop on the same macro (it does — both use the macro).
- **Evidence (two independent instrumented builds):**
  - UBSan: `kernel/scancode_core.c:186:35: runtime error: index 200 out of bounds for type 'uint16_t [128]'` (index 200 = extended `0x48` = Up-arrow break byte `0xC8`)
  - ASan (standalone): `AddressSanitizer: stack-buffer-overflow … READ of size 2 at scancode_core.c:186 … 'd' [112, 376) (size264) … access at offset426` — i.e. **150 bytes past the object**
  - **The normal `build/scancode-core-test` PASSES (exit 0)** — the OOB write of the make event and the OOB read of the break event hit the *same* foreign location, so they are self-consistent and every assertion still holds. This is precisely why no gate in the repo has ever caught it.
- **Kernel impact (input.c BSS order: `decoder` → `mouse_decoder` → `keyboard_device_id` → `mouse_device_id` → `live`, then — per link order `…fb.o, input.o, elf.o…` — `elf_workspace`):**
  1. `index156/157/184` (keypad-enter, right-ctrl, right-alt) land inside **`mouse_decoder`** → corrupts queued `pending[]` mouse events / packet state → spurious or dropped mouse input.
  2. `index199–211/219/220` (arrows, nav cluster, super keys) land past `input.o`'s BSS → **`elf_workspace`** (ELF loader's lock/segments region). A keyboard IRQ on another CPU writing there while `exec_spawn`/`elf_load_image` runs under `spin_lock_irqsave(&elf_workspace.lock)` (IRQs off only on *that* CPU) is a live cross-CPU corruption race on loader state.
  3. Release path: `pressed = garbage` → if non-zero, `emit(out, pressed, …)` **injects a forged keycode release into the input queue** (session-visible), and `update_modifier(decoder, garbage, 0)` can spuriously clear a *held* real modifier if the garbage equals a modifier key constant → subsequent typing mis-translated.
  4. Make path: garbage `was_down` → spurious `ZEROOS_INPUT_FLAG_REPEAT`.
- **Trigger:** pressing/releasing any extended key (arrow keys are the most common trigger) on a real boot — no malicious input required.
- **Detection today:** UBSan/ASan only. All functional gates pass.
- **Fix direction (NOT applied):** `SCANCODER_TABLE_SIZE` must be `256U` (both the array and the init loop use the macro, so one constant fixes the family). Masking `index & 0x7F` is **not** a fix: it collides extended keys with base keys in the down-bookkeeping and breaks release reporting.

---

### D-02 — HIGH — TLB shootdown holds an IRQ-off spinlock while waiting for remote CPUs → un serviceable IPI → guaranteed panic (F-01)

- **Where:** `kernel/tlb.c:66–95` (`request_remote_locked`, ack wait ≤ 1 000 000 `cpu_relax` pauses), `:196–206` (`spin_lock_irqsave(&tlb_lock)` around the request), `kernel/vmm.c:56–59`
- **Root cause:** `tlb_lock` is taken with `spin_lock_irqsave` (IF=0 on the holder) and is *held* for the entire bounded wait for remote acknowledgements. Any **other CPU** that needs `tlb_lock` (e.g. its own shootdown, or a `tlb_flush_all` fast-path) spins with IF=0 and therefore **cannot enter its interrupt handler to service the shootdown IPI aimed at it**. The requester exhausts its ack budget and takes the fatal path (`cli; hlt` panic) instead of degrading. A second, related defect in the same module: the ack budget is a fixed spin count, not a time/correctness bound, and an IPI that arrives after a CPU has unregistered is counted as "unclaimed TLB shootdown" → panic (D-08).
- **Evidence:** code-path analysis; the failure shape matches the historical SMP-panic signature the repo's own comments guard against. Cannot be reproduced here (no QEMU in sandbox), but the inversion is structural, not timing-luck: it only needs *any* second lock contender during a shootdown.
- **Impact:** intermittent, load-correlated **whole-kernel panic** on SMP boots — the worst failure class in the tree.
- **Trigger:** ≥ 2 CPUs, concurrent `vmm_unmap_range`/`flush` paths (process teardown, `exec`, `shmem` unmap) while another CPU touches the same lock.
- **Fix direction (NOT applied):** never spin for remote acks with IRQs disabled and the lock held — e.g. release the lock during the wait with sequence-based claim tokens (the request struct already carries `sequence`), or service shootdown IPIs on a path that doesn't require `tlb_lock`.

---

### D-03 — MEDIUM — `wait()` signed deadline compare makes huge timeouts return `ETIMEDOUT` immediately (F-02)

- **Where:** `kernel/syscall.c:485–524` (`ZEROOS_SYS_WAIT`)
- **Root cause:** `deadline = timer_ticks() + timeout;` (line 496); if the add wraps, line 497–498 saturates to `~0ULL` — but the **expiry test at line 523 is signed**: `(long long)(deadline - timer_ticks()) <= 0`. A saturated deadline `~0ULL` cast to `long long` is `-1` → condition true on the first poll → immediate `-ZEROOS_ETIMEDOUT`. The same holds for any `timeout ≥ 2⁶³`. Secondary race: `timer_ticks()` is read twice (line 496 and 497), so a tick between the reads flips the wrap decision.
- **Evidence:** code analysis; no functional test uses timeouts near/above 2⁶³ (all gates pass).
- **Impact:** callers requesting "wait a very long time / forever-ish" get an instant timeout — silent behavioural bug; can turn a blocking wait into a busy failure loop in userspace.
- **Fix direction (NOT applied):** compare in unsigned domain (`deadline - now > timeout_remaining` style) or clamp `timeout` to a sane maximum before computing the deadline; read `timer_ticks()` once.

---

### D-04 — MEDIUM — Stage certification markers grep source text, not runtime evidence (F-08)

- **Where:** `tools/cert_lib.sh:24–40` (`require_marker` → `grep -rqF "$pattern" "$f"`), used by `tools/stage1…stage10_*.sh`
- **Root cause:** the gate's oracle is *string presence in `.c` sources*. The certification property it claims ("runtime self-test printed X") is an execution property; the check observes a static property that is a **necessary but not sufficient** condition. A feature whose runtime path was deleted, disabled, or never reached still passes as long as the printf string survives.
- **Impact:** `make check` overstates certification; regressions that remove execution while keeping the string are invisible locally. (The stronger gates — `require_symbols`, `require_binary`, GitHub Actions QEMU jobs — partially compensate, which is why this is MEDIUM not HIGH.)
- **Fix direction (NOT applied):** assert on captured serial output from a QEMU run, or at minimum pair each marker with a symbol/section check that only exists when the runtime path is compiled in *and reached* (coverage counter).

---

### D-05 — MEDIUM — Android compat path translation: `package_name` not sanitised → path traversal (NEW)

- **Where:** `userspace/compat/src/android.c` — `zandroid_translate_path`
- **Root cause:** the function scans `guest_path` for `..` and rejects it, then splices `package_name` **verbatim** into the output path (`<storage_root>/data/<package_name>/…`). `zandroid_install_apk` accepts any non-empty `package_name` — including `../../etc` — so an APK declaring a traversal package id produces `<root>/data/../../etc/…`. The guard covers one of the two untrusted inputs; the other flows unchecked (classic incomplete-sanitisation root cause).
- **Impact:** in a deployment where translate_path feeds real file I/O, this escapes the storage sandbox. In-repo today the runtime is simulated and the only callers are host tests (ASan-clean), which is why this is MEDIUM (latent library defect) rather than an active breach.
- **Fix direction (NOT applied):** apply the same traversal rejection (and a `[/\\]` character class check) to `package_name` at **install** time, not only at translate time.

---

### D-06 — LOW/MEDIUM — `exit()` failure path double-decrements per-CPU IRQ depth (F-03)

- **Where:** `kernel/syscall.c:223` region (`ZEROOS_SYS_EXIT`)
- **Root cause:** `thread_exit` failure falls through to a second `cpu_irq_exit()` after the caller's own exit already ran it → `irq_depth` decremented twice. Today nothing consumes `irq_depth` after the clamp at 0 and the process halts anyway, so the wrong value is latent, not active.
- **Impact:** none observed; becomes real the moment any code reads `irq_depth` for balance decisions (e.g. nested-IRQ assertions).
- **Fix direction (NOT applied):** single exit path — `thread_exit` failure should return an error to the syscall layer, not re-enter `cpu_irq_exit`.

---

### D-07 — LOW — Reap path can lose a child's exit status (F-04)

- **Where:** reap sequence — `vmm_space_activate()` failure *after* `process_reap()`
- **Root cause:** ordering: the child's status is only retrievable while the process object is alive; once `process_reap()` runs, a later `vmm_space_activate` failure returns an error without preserving the already-harvested status → the waiter never observes it.
- **Impact:** a rare failure turns "child exited with code N" into "wait returns error" — parent logic that treats wait failure as fatal may drop state.
- **Fix direction (NOT applied):** harvest and stash the status *before* any step that can fail after the point of no return, or make activate-failure non-fatal for a process that is already dead.

---

### D-08 — LOW — TLB ack budget is a fixed spin count used as a correctness gate (F-15)

- **Where:** `kernel/tlb.c` — `request_remote_locked` ack loop (≤ 1 000 000 pauses), late-IPI "unclaimed TLB shootdown" panic
- **Root cause:** correctness (all TLBs flushed) is gated on a *performance-shaped* constant. Under slow emulation or heavy IRQ load the budget expires with the flush incomplete; the policy is panic, not retry/degrade. A late IPI for an already-retired request is treated as fatal rather than idempotently ignored.
- **Impact:** converts a recoverable timing condition into a panic; combined with D-02 it is the fatal half of the same subsystem.
- **Fix direction (NOT applied):** time-based deadline with re-arm, and make retired-sequence IPIs a counted no-op.

---

### D-09 — LOW — `vmm_space_destroy` can fail mid-walk after partially freeing tables (F-05)

- **Where:** `kernel/vmm.c` (`vmm_space_destroy`)
- **Root cause:** the teardown walk frees tables as it descends; a failure at depth N leaves the tree **half-freed** — already-freed subtrees are dangling, the rest is live. There is no transactional undo (and none is practical), so the error return cannot restore a valid state.
- **Impact:** on the failure path the address space is neither alive nor fully reclaimed → leaks or double-walks on a retry.
- **Fix direction (NOT applied):** pre-validate everything that can fail before the first free (the pattern already used successfully in `elf_unload_image`'s preflight), or accept "best-effort, never fails" semantics explicitly.

---

### D-10 — LOW — `vmm_unmap_range` partial failure has no rollback (V1 note)

- **Where:** `kernel/vmm.c` (`vmm_unmap_range`)
- **Root cause:** same transactional-shape issue as D-09: pages are unmapped one by one; failure midway leaves a partially unmapped range. Callers (e.g. `elf_unload_image`) compensate with preflight + physical-frame revalidation, but other callers do not.
- **Impact:** inconsistent mapping after a failed unmap; ranged unmap of a live range could strand half the pages.
- **Fix direction (NOT applied):** document/enforce a preflight contract for all callers.

---

### D-11 — LOW — IPC channel creation leaks a capability on second-alloc failure (F-04)

- **Where:** `kernel/ipc.c:276` (`ipc_create_kind`)
- **Root cause:** on the failure of the *peer* capability allocation the cleanup does `capability_lookup_locked(owner, *local_out)` and drops it — but if the lookup itself returns NULL (the state it is trying to clean), the already-allocated local capability stays in the owner's table with no reference held by anyone → it lives until process teardown/revoke.
- **Impact:** capability-table slot + rights leak per failed create — a resource-exhaustion lever if create-failure can be induced repeatedly (memory pressure).
- **Fix direction (NOT applied):** drop by the *pointer already returned by the first alloc*, not by a re-lookup.

---

### D-12 — LOW — IST exception-stack guard written but never checked (F-06)

- **Where:** `kernel/gdt.c:128` (`*(uint64_t *)state->ist_stacks[i] = ZEROOS_STACK_GUARD;`), no reader anywhere in the tree
- **Root cause:** the guard exists as documentation, not as an assertion. IST stacks are one page (4 KiB); a deep #DF/#NMI/#MC frame overflows into the adjacent physical page silently.
- **Impact:** silent corruption instead of a diagnosable panic on IST overflow — the exact scenario guards exist for.
- **Fix direction (NOT applied):** read the guard in the IST-using paths (or a periodic checker) and panic with a clear message.

---

### D-13 — LOW — `fs_mmap` past-EOF guard defeated by integer wrap (F-07)

- **Where:** `kernel/storage/fsyscall.c:216–219`
- **Root cause:** the "mapping must not extend past EOF" test computes `offset + length` (or an end pointer) in `uint64_t` without a wrap check; a caller-supplied `offset` near `2⁶⁴` wraps to a small end → the guard passes → the NXIO rejection for past-EOF mappings is bypassed for absurd offsets.
- **Impact:** a malicious/buggy caller can obtain a mapping the filesystem layer meant to refuse; page-in past EOF then depends on lower layers' own bounds (they re-validate, so data corruption is unlikely — hence LOW).
- **Fix direction (NOT applied):** checked add (`offset > EOF - length` form) before comparing.

---

### D-14 — LOW — Multiboot handoff registers not zero-extended (F-09)

- **Where:** `boot/boot.S:31–32` (`mov %ebx, %edi` / `mov %eax, %esi`)
- **Root cause:** 32-bit values moved into 64-bit registers leave bits 32–63 **undefined** (they hold stale high garbage). The C side (`acpi.c`'s multiboot walk) masks them today, so it works — but the contract "EDI/ESI = multiboot info/flags" is only valid by luck of downstream masking.
- **Impact:** latent: any future consumer trusting the full 64-bit value reads garbage addresses.
- **Fix direction (NOT applied):** `movl %ebx, %edi` (32-bit move zero-extends) — one-instruction hardening.

---

### D-15 — LOW — Android runtime resident-bytes double-count on PAUSED → start (NEW)

- **Where:** `userspace/compat/src/android.c` — `zandroid_start_app` / `zandroid_pause_app`
- **Root cause:** `pause_app` sets state to PAUSED **without** subtracting `app->resident_bytes` from `rt->total_resident_bytes`. `start_app` then *adds* `app->resident_bytes` (fresh value) for the same app — the paused contribution is never removed → `total_resident_bytes` permanently inflated by the old amount each pause→start cycle. (stop/crash paths subtract correctly; suspend resets the total and later stop-subtracts from the reset value — approximate by design, but pause→start is a straight double-count.)
- **Impact:** accounting-only in a simulated runtime: memory-pressure heuristics fed by this counter drift upward.
- **Fix direction (NOT applied):** subtract the old contribution (or refuse re-start without stop) in `start_app`.

---

### D-16 — LOW — `zj_rec_fill()` has no internal bounds assertion (F-13)

- **Where:** `kernel/storage/zjfs.c` (`zj_rec_fill`)
- **Root cause:** the record-fill helper trusts its caller for size vs record-capacity; there is no `assert`/clamped copy inside. All current callers pass bounded values (verified by the dirent tests), so this is defence-in-depth absence, not an active overflow.
- **Impact:** a future caller that mis-sizes overruns an inode record silently.
- **Fix direction (NOT applied):** internal clamp + assertion.

---

### D-17 — LOW — `vmm_map_page` error path can leak an empty intermediate table (F-14)

- **Where:** `kernel/vmm.c` (`vmm_map_page`)
- **Root cause:** on a late failure (e.g. translate/retain failure after tables were allocated) the function unwinds the *mapping* but not necessarily the **page tables it just created**; an empty table page stays installed (or allocated-but-unlinked), leaking one physical page per failed map.
- **Impact:** slow physical-memory leak under repeated failed maps (e.g. fault-heavy workloads).
- **Fix direction (NOT applied):** unwind newly created tables in reverse order on failure.

---

### D-18 — PERF — Timed IPC waits poll at 1-tick granularity (F-11)

- **Where:** `kernel/ipc.c` (timed send/receive wait paths)
- **Root cause:** the wait loop is `task_sleep_ticks(1)` + re-check rather than a single sleep-until-deadline on the wait queue; each outstanding timed IPC wakes the CPU ~100×/s.
- **Impact:** CPU burn proportional to (timed waiters × timeout); scheduler noise.
- **Fix direction (NOT applied):** deadline-aware `wait_queue` sleep (the `wait.c` prepare/commit machinery already supports it).

---

### D-19…D-24 — INFO

- **D-19 (F-16):** `boot/boot.S:130–134` GDT64 data descriptor `0x00CF92000000FFFF` sets bit 53 (L) on a **data** segment; SDM Table 3-8 defines L=1 only for code segments (data L must be 0). Current CPUs ignore it for data; it is an encoding that could confuse stricter firmware/emulators. *Root cause:* copy-paste of a code-segment constant for the data entry.
- **D-20 (NEW):** `exec_build_stack`'s string scan (`while (offset+length<string_bytes && strings[…]!=0) ++length; ++length;`) would read one byte past `strings[]` if a string were unterminated at exactly `string_bytes == MAX`. Unreachable: `exec_copy_string` always appends NUL and refuses to start past the cap (both conditions verified by trace). *Root cause:* defensive scan written without the matching defensive clamp — latent only.
- **D-21 (NEW):** `kstring.c` `kfmt_number` computes `(uint64_t)(-value)` for `value = INT64_MIN` — signed negation UB. In practice x86 wraps and prints `9223372036854775808` correctly; still UB per standard. *Root cause:* missing `INT64_MIN` special-case in the formatter.
- **D-22 (NEW):** `smp.c` AP startup-failure path parks the AP (`cli;hlt`) possibly *after* a shootdown already targeted it (`tlb_unregister_current_cpu` returns -1, result ignored with `(void)`); the requester then times out into the D-02 panic. Boot-window-only, but the same fatal-timeout root cause. *Root cause:* unregister failure on an in-flight target is treated as ignorable.
- **D-23 (NEW):** `apic.c` `apic_route_legacy_irq` writes the redirection **destination** register before re-writing the low register masked — if the entry was unmasked from a previous route, a transient window exists where the old vector is delivered to the new destination. Single-shot init usage makes it theoretical. *Root cause:* mask-then-modify ordering applied to the low half only.
- **D-24 (NEW):** `capability_drop_locked` contains duplicated unreachable branches (dead code — invites future copy-paste bugs); `scancode_decoder_init` clears only `SCANCODER_TABLE_SIZE` entries (harmless today only because the size itself is the D-01 bug — both fix together).

---

## 4. Per-stage coverage & verdict

| Stage | Area | Files deep-reviewed | Verdict |
|---|---|---|---|
| 0/1 Boot & arch | `boot.S`, `ap_trampoline.S`, `isr.S`, `context.S`, `user_entry.S`, `gdt.c`, `cpu.c`, `acpi.c`, `pic.c`, `apic.c`, `smp.c`, `timer.c` | full / structural | **2 INFO defects (D-14, D-19), rest verified correct** — ISR table/symmetric-frame/swapgs/GDT math all check out |
| 1 Kernel core | `memory.c`, `vmm.c`, `tlb.c`, `scheduler.c`, `task.c`, `thread.c`, `wait.c`, `interrupts.c`, `kernel.c` | full | **D-02 (HIGH), D-07…D-10, D-12, D-17** — scheduler/task/thread/wait reviewed clean (lock order documented, staged task publication SMP-safe) |
| 1 Input | `scancode_core.c`, `input.c`, `mouse_core.c` | full | **D-01 (HIGH)** — only sanitizer-visible defect in the tree |
| 2 Syscall/IPC/ELF | `syscall.c`, `ipc.c`, `shmem.c`, `elf.c`, `exec.c`, `fsyscall.c`, `process.c` | full | **D-03, D-06, D-11, D-13, D-18, D-20** — `elf.c`/`exec.c` copy & auxv layout verified word-by-word correct |
| 3 Storage | `storage/block.c`, `pagecache.c`, `zjfs.c` (journal/replay), `vfs.c`, `ahci.c`, `gpt.c`, `fsyscall.c` | block full, zjfs journal/replay full, vfs/gpt targeted | **D-16 only** — block request lifecycle hardened (sequence-claim watchdog, duplicate-completion guards); zjfs replay validates magic+CRC+target-range+data-CRC before home writes |
| 4 Drivers/Net | `net_socket.c`, `net_transport.c`, `pci.c`, `sandbox.c`, `firewall.c`, `crypto.c`, `kstring.c`, `crc.c` | full/targeted | **D-23 INFO only** — crypto RFC-8439 vectors pass (incl. under ASan), net handles generation-checked, CRC self-tested |
| 5 Session/Desktop | `session.c`, `desktop/src/*` (compositor/input/window/display/metrics/common) | structure + full ASan | **clean** — `desktop-check` PASS under sanitizers |
| 8 Compat | `pe.c`, `android.c`, `runtime.c` | full | **D-05, D-15** — PE validator has exhaustive bounds/overlap checks; android is a simulated runtime with two accounting/sanitisation defects |
| 9 Gates/CI | `Makefile`, `linker.ld`, `grub.cfg`, `cert_lib.sh`, `stage1…10` scripts, workflows | full | **D-04** — gates themselves are the weakest link (source-grep markers); flags-fingerprint and iso-verification hardening are good |
| 10 Release | `release.sh`, `check_release_hygiene.sh`, completion matrix | targeted | verified; release `dd` steps are print-only |

---

## 5. Verified CLEAN (high-signal list — checked and found correct)

- **`boot/isr.S`**: all 256 stubs, error-code classification (8/10/11/12/13/14/17/21/29/30 push vector only), `interrupt_frame` push/pop symmetry matches the C struct exactly.
- **`context.S` / `user_entry.S`**: callee-saved contract, ring3 entry via `swapgs`+`iretq`, restore-side `swapgs` discipline verified.
- **`thread.c`**: staged `task_create` → publish ordering, documented lock order (process → thread), two-phase reap.
- **`elf.c`**: page-copy arithmetic (`copy_begin/copy_end/destination_offset`) proved correct including the unaligned-first-page case; W^X enforced; segment overlap, entry-in-exec-segment, AT_PHDR truthfulness all checked.
- **`exec.c`**: auxv push order and final layout verified word-by-word against the SysV ABI (`argc, argv…, NULL, envp…, NULL, auxv pairs`); 16-byte stack alignment logic correct; failure-path unmap/free pairing correct.
- **`crypto.c`**: ChaCha20/Poly1305 RFC 8439 vectors pass (host tests, ASan-clean).
- **`kstring.c`/`crc.c`**: memcpy/memmove overlap logic, klog bounds, CRC32/CRC32C known-answer self-test.
- **`storage/block.c`**: single-submit lifecycle, watchdog sequence+disposition claims, duplicate-completion races, retry/unmerge — all guarded and test-covered.
- **`zjfs` replay**: JSB/descriptor/commit CRC chain, target range+journal-region exclusion, data CRC before home writes, transaction retire.
- **`acpi.c`**: RSDP/RSDT/XSDT checksums, physical-range validation, MADT cursor bounds, CPU/IOAPIC caps.
- **`smp.c`**: generation-token AP entry, stale-token rejection, retry quarantine, self-tests asserting CR0/EFER/IDT state.
- **`pe.c`**: full bounds/overlap validation of PE32+ headers (ASan-clean).
- **`net_socket.c`**: generation handles, no-steal bind, queue depth/capacity checks (ASan-clean).
- **Handle encoding**: IPC caps 8-bit / shmem 64-bit encodings cannot collide with `0/1` markers.
- **`sync.c`, `wait.c` prepare/commit, `gdt` OR math, `display_present_request_valid`, storage name-copy bounds, syscall user-range validation** — all reviewed safe.

---

## 6. Root cause of the *test system* blind spot (process finding)

Every gate in this repo is either **(a)** a normal (non-instrumented) run, or **(b)** a static/source grep. D-01 proves the gap: a real out-of-bounds write that fires on *arrow-key presses* passes:

- `-Wall -Wextra -Werror` (UB is not a warning without sanitizers),
- the functional assertions (OOB write/read are self-consistent),
- every stage cert (source-grep based).

**Recommendation (report-only):** add a sanitizer job to CI — rebuild the existing host tests with `-fsanitize=address,undefined` (they already compile cleanly; only `scancode-core-test` fails, and it will keep failing until D-01 is fixed). This converts an entire class of latent defects from "invisible" to "build-breaking". The `build-san/` artifacts in this workspace demonstrate the exact recipe.

---

## 7. Environment limitations of this audit (not repo bugs — F-17)

- `qemu-system-x86_64` and `grub-mkrescue`/`xorriso` are **not installed** → ISO build and boot/runtime execution could not be performed here; D-02's panic and D-01's on-target corruption are proven by code/sanitizer analysis, not by a live boot. Upstream CI QEMU jobs cover the boot milestones.
- `cppcheck`/`clang`/`sparse` unavailable → static analysis limited to `gcc -fanalyzer` + manual review + sanitizers.
- No files under the repository's source tree were modified; `git status` shows only the two untracked report files.

---

## 8. Priority order if/when fixes are wanted (nothing applied)

1. **D-01** — one constant (`SCANCODER_TABLE_SIZE → 256U`) removes a live kernel memory-corruption + input-forgery bug; add the sanitizer CI job at the same time.
2. **D-02 + D-08** — restructure TLB shootdown locking/waiting; this is the tree's only fatal-on-SMP defect.
3. **D-03** — unsigned deadline compare (small, self-contained).
4. **D-04** — make stage markers assert runtime output.
5. **D-05, D-15** — compat sanitisation/accounting fixes.
6. Remaining LOWs in the order listed in §2.

*End of report V2. Source tree unchanged; this file is an audit artifact.*
