# ZEROOS — Deep Audit Report V3 (Low → High → Advanced, per-stage, root-cause)

- **Repository:** `priyanshagrahari54-blip/zeroos`, branch `arena/da9d1e88-zeroos`, HEAD `668b82b`
- **Mode:** REPORT ONLY — **no source file modified**. Artifacts: `AUDIT_REPORT.md` (V1), `AUDIT_REPORT_V2.md` (V2), this file (V3).
- **Findings total: 32** — 2 HIGH, 3 MEDIUM, 14 LOW, 1 PERF, 12 INFO. V3 adds **D-25…D-32** and extends verified-clean coverage to essentially every remaining file.

---

## 1. What V3 added (methodology)

| Tier | Technique | New coverage this pass |
|---|---|---|
| **Low level** (bytes/registers/DMAs) | Full reads: `pagecache.c`, `gpt.c`, `fb.c`, `pci.c`, `dma.c`, `vfs.c` (1 506 L), `netif.c`, `firewall.c`, `sandbox.c`, `ksync.c`, `mouse_core.c`, `resource_core.c`, `input_core.c`, `display_core.c`, `dns_core.c`, `dhcp_core.c`, `net_l2.c`, `driver_core.c`, `usb_core.c`, `audio_core.c`; section reads: `zjfs.c` (inode/dirent/alloc), `ahci.c` (PRDT/slot/FIS), `nvme.c` (CID/PRP/phase), `block.c` (submit/rw), `net_nic.c` (rtl8139), `net_stack.c`, `net_arp.c`, `net_ipv6.c`, `net_core.c`, `ramdisk.c`, `storage.c`, `shmem.c`, `session.c` (launcher + shell), `kernel.c` (self-tests), `compat.c`, `probe.c` | every parser re-checked for off-by-one, wrap, compression-loop, and DMA-length truncation |
| **High level** (contracts/state) | Refcount/lock-order tracing through VFS inode/file/fdtable lifecycle, pagecache ref/pin/writeback state machine, block request state machine, shmem/ipc generation handles, exec/elf spawn failure paths, mount/unmount/DYING contracts | all verified; contracts documented in-code |
| **Advanced** (races/ordering/adversarial) | Cross-context race search (ISR↔task, CPU↔CPU), lock-held-spin analysis, atomic vs plain mixed access, adversarial-input walks (GPT/DNS/DHCP/IPv6/USB descriptors/PE), size-contract end-to-end trace (`max_sectors` → merge guard → driver FIS/NLB) | new latent races found: **D-25**, defensive gaps: **D-26, D-27**; several INFO hardening notes |

Sanitizer evidence from V2 still stands (all ~25 host tests + desktop + compat rebuilt with ASan/UBSan; only `scancode-core-test` fails → D-01).

---

## 2. New findings in V3 (root cause)

### D-25 — LOW (latent) — `nvme_admin()` consumes completions without the queue lock

- **Where:** `kernel/storage/nvme.c:197–233`
- **Root cause:** the submission half runs under `q->lock`, but the wait/completion half **releases the lock** and then mutates `q->cq_head`, `q->phase`, `q->sq_head` and rings the CQ doorbell with no serialization. Two concurrent `nvme_admin()` calls can observe the *same* CQE (both see the phase bit), both advance `cq_head` → **double-advance skips a completion, desynchronizes the phase bit**, and subsequent polls wait until wrap-around; a `got != cid` mismatch is only checked *after* the head has already been moved.
- **Reachability:** all callers (`nvme_controller_init`, `nvme_enable`, `nvme_create_io_queues`, shutdown path) run single-threaded at boot or inside the block layer's **global `reset_lock`** (`block.c:1156`), so the race is currently unreachable — a latent defect that becomes live the moment a second admin path (e.g. async controller reset from a second thread) appears.
- **Fix direction (NOT applied):** keep `q->lock` across the completion-consumption loop (IRQ-safe variant), or hand consumption to the single IRQ/reap context with a per-waiter completion object.

### D-26 — LOW — `ramdisk_peek/poke` bounds check wraps; `ramdisk_sector_ptr` has no internal bounds

- **Where:** `kernel/storage/ramdisk.c:34–37` (`ramdisk_sector_ptr`), `:334–358` (peek/poke)
- **Root cause:** the guard is `if (lba + sectors > root->sectors)` — a **wrapping add**: an absurd `lba` (e.g. `~0ULL-1`) makes `lba+sectors` wrap to a small value, the check passes, and `ramdisk_sector_ptr` computes `disk->pages[byte/4096]` **with no bounds check of its own** → out-of-bounds read/write of the `pages[]` array and beyond. The block-submit path is safe (checked arithmetic `lba > sectors || n > sectors - lba`), so this only affects the direct peek/poke helpers.
- **Reachability:** kernel-internal, test/fault-injection callers only — not reachable from ring 3.
- **Fix direction (NOT applied):** `if (lba > root->sectors || sectors > root->sectors - lba)` and an assert inside `ramdisk_sector_ptr`.

### D-27 — INFO — Framebuffer console assumes `width ≥ 16`

- **Where:** `kernel/fb.c` — `fb_splash()` sets `console_ready` from **height only**; `console_char()` draws at `console_x` ≥ `CONSOLE_LEFT(8)` with an 8-px glyph and only checks `console_x + 8 > width` *before* the glyph, re-running newline but never refusing to draw when `width < 16`.
- **Root cause:** the ready-gate validates one axis, the writer assumes both. In a hypothetical RGB mode narrower than 16 px, the final-row glyph write computes `y*pitch + x*bytes_pp` past `byte_size` → write beyond the mapped FB pages.
- **Reachability:** grub.cfg forces 1024×768×32; no known firmware path produces <16-px RGB modes → defensive gap only.
- **Fix direction (NOT applied):** require `width ≥ 16` (and `width ≥ CONSOLE_LEFT+8`) in `console_ready`.

### D-28 — INFO — MSI always targets the BSP

- **Where:** `kernel/pci.c` — `pci_msi_address()` uses `cpu_local_for_id(0)->apic_id` for every device.
- **Root cause:** no IRQ-affinity concept exists; all MSI/MSI-X interrupts land on CPU 0. Not a correctness bug (delivery works), but it serialises device IRQ handling onto one core and interacts poorly with D-02's SMP lock behaviour (all NIC/disk IRQs on the shootdown-prone CPU).
- **Fix direction (NOT applied):** per-queue affinity using the APIC id of the servicing CPU.

### D-29 — INFO — `audio_ring` is lock-free but its SPSC assumption is undocumented

- **Where:** `kernel/audio_core.c` — `read_at`/`write_at`/`used` are plain fields; producer and consumer update `used` with non-atomic `++/--`.
- **Root cause:** correct only as single-producer/single-consumer *with* an external ordering story; no in-repo DAC driver exists yet, so no caller violates it today. When a real IRQ-driven DAC lands, an ISR writer + task reader on `used` is a lost-update race unless the ring is made atomic or the caller locks.
- **Fix direction (NOT applied):** document/enforce SPSC or make the counters atomic.

### D-30 — INFO — Forced unmount vs transient inode holders (slot-reuse window)

- **Where:** `kernel/storage/vfs.c` — `vfs_unmount(..., force=1)`
- **Root cause:** `DYING` blocks *new* path resolution, and `sb->refcount` blocks unmount while files are open, but a transient `vfs_iget` holder (in-flight lookup on another CPU) is only surfaced as `still_busy` — the forced path then frees the inode **slot** while that holder still has a pointer. If the slot is recycled by the next mount before the holder's `vfs_inode_put`, the put decrements the *new* occupant's refcount. Window requires force-unmount racing an in-flight lookup; shutdown (`vfs_unmount_all`) is single-threaded, so only an exposed force-unmount syscall would make this live.
- **Fix direction (NOT applied):** refuse force-unmount while `still_busy`, or quarantine slots (generation-stamp inode pointers).

### D-31 — INFO — zjfs rename cycle-walk gives up silently at depth 4096

- **Where:** `kernel/storage/vfs.c` `vfs_rename` parent walk (`depth < 4096U`)
- **Root cause:** on a corrupt FS whose `fs_parent` chain exceeds 4096, the loop exits with `rc == 0` and proceeds with the rename — the cycle check's guarantee degrades to "best effort". A malicious/corrupt image can therefore still construct a directory cycle (subsequent walks are bounded elsewhere, so impact is DoS-flavoured, not memory-safety).
- **Fix direction (NOT applied):** treat depth exhaustion as `-SE_INVAL`.

### D-32 — INFO — `open("/x/.")` / `open("/x/..")` return `-EINVAL`

- **Where:** `kernel/storage/vfs.c` `vfs_resolve` final-component branch
- **Root cause:** deliberate simplification: with `want_parent`, a final `.` or `..` is rejected instead of resolving to the parent directory (POSIX would succeed). No in-tree caller depends on it; external expectations would see a surprising errno. Design note, not memory unsafety.

---

## 3. Per-stage coverage: LOW → HIGH → ADVANCED

Each cell states what was checked at that level and the verdict. (✓ = clean, ⚠ = findings as tagged.)

### Stage 0/1 — Boot, arch, interrupts, CPU bring-up

| Level | Checked | Verdict |
|---|---|---|
| **Low** | `boot.S` multiboot2 header placement/args; GDT descriptor bytes (incl. data-L bit → **D-19**); IDT 256-stub table, error-code classification, `interrupt_frame` push/pop symmetry; swapgs enter/restore; IST stack tops16-aligned, guard word present; ap-trampoline far-pointer patch, generation token encoding; PIT divisor, CMOS BCD/leap/range math | ✓ except D-14 (zero-extend), D-19, D-12 (guard unread) |
| **High** | GDT/TSS load ordering per CPU; AP state machine (PREPARED→STARTING→ONLINE/FAILED) with stale-token rejection; PIC mask/cascade; IOAPIC route + mask-then-publish; LAPIC timer calibration bounds; IDT installed before device init on APs | ✓ (smp self-tests assert CR0/EFER/IDT/GDT state) |
| **Advanced** | Shootdown lock inversion (**D-02/D-08**); AP-fail vs in-flight shootdown (**D-22**); IOAPIC re-route unmasked window (**D-23**); boot arg zero-extension (**D-14**); `irq_depth` double-decrement (**D-06**) | ⚠ as tagged |

### Stage 1 — Memory, VMM, scheduler, processes, threads

| Level | Checked | Verdict |
|---|---|---|
| **Low** | page-allocator free-list/ref accounting (self-test enforced at boot); PTE flag math, W^X, user-range/canonical checks; TLB entry invalidation encodings; context.S callee-saved contract; `memory.c` reserve/identity-map window | ✓ |
| **High** | lock order (documented: process→thread; tlb/vfs/block per-subsystem); staged task create→publish; two-phase reap; wait-queue prepare/commit used consistently across vfs/pc/block/ksync; kmutex recursion panic + non-blockable fallback | ✓ (D-07 reap status, D-09/D-10/D-17 teardown-shape notes) |
| **Advanced** | IRQ-off spin-for-ack inversion (**D-02**); fixed ack budget as correctness gate (**D-08**); `vmm_space_destroy` mid-walk partial state (**D-09**); empty-table leak on map failure (**D-17**); scheduler-stress register-integrity harness reviewed (frame-pointer-safe under `-O2`) | ⚠ as tagged |

### Stage 1 — Input subsystem ← **the tree's only live memory-corruption bug**

| Level | Checked | Verdict |
|---|---|---|
| **Low** | struct layout of `scancode_decoder` (264 B) vs index space (256); `mouse_decoder` packet/sync/overflow/sign-extension; input ring queue bounds | ⚠ **D-01 (HIGH)** |
| **High** | decoder state machine (E0 prefix, modifier identity, caps, typematic); resync policy; registry id wrap | ✓ (logic correct *around* the OOB) |
| **Advanced** | sanitizer proof (UBSan index-200 + ASan +150 B past object); BSS/link-order blast radius (mouse queue → `elf_workspace`); forged-release + modifier-clear consequences; why every functional test passes (self-consistent OOB) | ⚠ **D-01** |

### Stage 2 — Syscalls, IPC, shmem, ELF/exec, FS syscalls

| Level | Checked | Verdict |
|---|---|---|
| **Low** | user-pointer range validation on every copy-in/out; handle encodings (IPC 8-bit slot, shmem 8-bit slot, generation in high bits, `0/1` reserved); auxv/stack layout word-by-word (SysV ABI); ELF segment copy arithmetic incl. unaligned first page; W^X + overlap + entry-in-exec checks | ✓ |
| **High** | capability alloc/drop pairing (D-11 leak on 2nd-fail path); spawn failure unwind (unmap/free pairing correct); wait prepare/commit; exit paths (D-06) | ⚠ as tagged |
| **Advanced** | wait-timeout signed wrap (**D-03**); timed-IPC poll loop (**D-18**); fs_mmap EOF wrap (**D-13**); exec string-scan theoretical OOB (**D-20**); shmem/ipc generation-token staleness (both reject `gen==0` and wrap) | ⚠ as tagged |

### Stage 3 — Storage: block, page cache, VFS, zjfs, GPT, AHCI/NVMe, ramdisk

| Level | Checked | Verdict |
|---|---|---|
| **Low** | AHCI PRDT bounds/alignment (32 entries, 4 MB pieces, dword-aligned guaranteed upstream by `block_request_add_buffer`); FIS construction; NVMe CID bitmap, PRP list per-CID page, `cdw12` NLB vs `max_sectors` (**end-to-end size contract traced:** driver `max_sectors` ≤ 128 KB → merge guard `block.c:568` → submit guard `block.c:882` → `block_rw` chunking → NVMe `build_prps` 128 KB cap: **no truncation possible**); GPT header/entry CRC + range/overlap/unique-GUID validation; zjfs dinode checksums, reserved-ino guards, journal CRC chain + target-range + data-CRC before replay; ramdisk sector math (D-26 wrap in peek/poke only) | ✓ except D-26 |
| **High** | block request state machine (single-submit, sequence-claimed watchdog, duplicate-completion double guards, retry/unmerge); pagecache refcount/pin/writeback/evict invariants (evict skips DIRTY\|WRITEBACK\|LOCKED\|pinned; submit holds ref until `pc_writeback_done`); VFS inode ref/busy/loading lifecycle, fdtable state machine (0/1/2), mount DYING protocol, unmount writeback-then-free order; zjfs txn commit→flush→checkpoint ordering with abort semantics | ✓ (D-16, D-30, D-31, D-32 as notes) |
| **Advanced** | pagecache `pc_get` fill-failure race (both orderings traced — safe); writeback completion vs invalidate (BUSY/WRITEBACK gates hold); forced-unmount slot reuse (**D-30**); `nvme_admin` unlocked completion consumption (**D-25**); `pc_dirty_count` mixed atomic/plain access (x86-safe, formally UB — INFO); zjfs replay torn-write discard logic (commit CRC present but image CRC mismatch → discard: correct per protocol) | ⚠ as tagged |

### Stage 4 — Drivers, net stack, firewall/sandbox, display, audio, DNS/DHCP

| Level | Checked | Verdict |
|---|---|---|
| **Low** | rtl8139 TX length field (13-bit) vs `RTL_TX_BUF_SZ=1536` ✓; RX wrap + `frame_length ≤ sizeof(frame)` gate; ethernet/ARP/IPv4/IPv6/UDP/TCP parsers (all with explicit length, checksum, fragmentation, compression-loop guards — IPv6 ext-header walk has count+bytes caps and underflow-safe `offset > length - ext_length`); USB descriptor walk (config_end containment, singleton device/config, exact-end rule); DNS name compression loop detector (32-jump cap + seen-set); DHCP option walk + T1<T2<lease validation; PE32+ validator (all bounds + section overlap) | ✓ |
| **High** | firewall default-deny + IPv6-vs-IPv4 rule scoping (no truncation bypass); sandbox fail-closed enforcement; netif lock discipline (**driver callback never under queue lock** — reviewed); display present-request arithmetic (u64 last-row guard); PCI config serialization under lock; BAR sizing restores command register; MSI/MSI-X mask-before-enable | ✓ |
| **Advanced** | ARP anti-spoof (eth.source must equal ARP sender MAC); IPv4 header checksum + reserved-fragment-flag reject; TCP state machine is deliberately minimal (no data path — scope note, not a defect); MSI affinity = BSP (**D-28**); `audio_ring` SPSC assumption (**D-29**); `net_fw_check_icmp` ignores type/code (rules are IP-scoped — design note) | ⚠ as tagged |

### Stage 5 — Session, desktop (60 modules), launcher

| Level | Checked | Verdict |
|---|---|---|
| **Low** | session shell buffer bounds (`ls` 278/280, `cat` 256/257, `write` 63/64 — traced); multi-page stack mapping + ref handoff (`page_free` after map); probe line builder caps (200/230/250 < 256) | ✓ |
| **High** | launcher certification lifecycle (timeouts bounded, reap claim exclusivity, production path documented); desktop pattern sweep over all 60 modules: **zero** `strcpy/strcat/sprintf/gets`; `notes.c` length-gated memcpy; module tests incl. soak/stress | ✓ |
| **Advanced** | full ASan/UBSan rebuild of desktop sources + tests → **PASS**; integration/fault tests present | ✓ |

### Stage 8 — Compat (PE, Android, Win-compat runtime)

| Level | Checked | Verdict |
|---|---|---|
| **Low** | `pe.c` full bounds/overlap validation; `android.c` bounded `za_copy`; `compat.c` `zc_copy` caps everywhere | ✓ |
| **High** | android state machine accounting (**D-15** pause→start double-count); permission grant checks | ⚠ D-15 |
| **Advanced** | path traversal via `package_name` (**D-05**); `..` scan reads only to NUL (in-bounds); ASan/UBSan rebuild of compat + tests → PASS | ⚠ D-05 |

### Stage 9/10 — Build system, gates, release

| Level | Checked | Verdict |
|---|---|---|
| **Low** | Makefile flags-fingerprint (stale-flavour bug fixed & documented); `-include *.d` dep files; linker.ld section order + discard; grub.cfg matches `verify_multiboot2` expectation; `.gitignore` | ✓ |
| **High** | `require_marker` greps sources not runtime (**D-04**); `require_symbols`/`require_binary` are real; iso writer refuses unbootable images without explicit override | ⚠ D-04 |
| **Advanced** | sanitizer CI gap as process finding (V2 §6); completion-matrix `--strict` floor mechanism is sound | ⚠ (process) |

---

## 4. Master verified-clean list (V3 cumulative, high-signal)

`isr.S` structural audit · `context.S`/`user_entry.S` contracts · swapgs discipline · `thread.c` · `elf.c` copy math · `exec.c` ABI layout · `crypto.c` RFC vectors · `kstring.c`/`crc.c` · `memory.c`/`vmm.c` core paths · `gdt.c` math · `smp.c` generation protocol · `acpi.c` parsers · `pic.c`/`timer.c`/`apic.c` routes · `block.c` lifecycle+size contract · `pagecache.c` ref/pin/writeback · `vfs.c` full lifecycle · `zjfs.c` journal/replay/inode/dirent · `gpt.c` validator · `ahci.c` PRDT/FIS · `nvme.c` PRP/CID (except D-25 admin path) · `ramdisk.c` (except D-26 helper) · `shmem.c`/`ipc.c` handles · `net_core/stack/nic/if/l2/arp/ipv6/route/conntrack/transport/socket` parsers · `firewall.c`/`sandbox.c` fail-closed · `dns_core`/`dhcp_core` · `usb_core` descriptor walk · `input_core`/`mouse_core` · `resource_core` ranges · `pci.c` BAR/MSI · `dma.c` generations · `fb.c` geometry/present (except D-27 console gate) · `scheduler_stress.c` · `session.c` launcher+shell · `kernel.c` self-tests · desktop ×60 modules (pattern + ASan) · `compat.c`/`pe.c`/`android.c` (except D-05/D-15) · `runtime.c` · `probe.c` · Makefile/linker/grub · stage cert scripts.

---

## 5. Full finding index (V1+V2+V3)

| ID | Sev | One-line | First found |
|---|---|---|---|
| **D-01** | HIGH | scancode `down_codes[128]` indexed 128–255 → kernel BSS corruption + forged key events (UBSan+ASan proof) | V2 |
| **D-02** | HIGH | TLB shootdown IRQ-off lock held while spinning for acks → SMP panic (F-01) | V1 |
| D-03 | MED | `wait()` timeout ≥2⁶³/wrap → immediate ETIMEDOUT (F-02) | V1 |
| D-04 | MED | stage cert markers grep source, not runtime (F-08) | V1 |
| D-05 | MED | android `translate_path`: `package_name` unsanitised → traversal | V2 |
| D-06 | LOW | `exit()` failure double `cpu_irq_exit` (F-03) | V1 |
| D-07 | LOW | reap loses exit status on `vmm_space_activate` failure (F-04) | V1 |
| D-08 | LOW | fixed TLB ack budget + late-IPI panic (F-15) | V1 |
| D-09 | LOW | `vmm_space_destroy` partial-frees on failure (F-05) | V1 |
| D-10 | LOW | `vmm_unmap_range` no rollback | V1 |
| D-11 | LOW | ipc2nd-cap-alloc failure leaks capability (F-04) | V1 |
| D-12 | LOW | IST guard written, never read (F-06) | V1 |
| D-13 | LOW | `fs_mmap` EOF-check wrap (F-07) | V1 |
| D-14 | LOW | boot.S multiboot args not zero-extended (F-09) | V1 |
| D-15 | LOW | android pause→start resident double-count | V2 |
| D-16 | LOW | `zj_rec_fill` no internal bounds (F-13) | V1 |
| D-17 | LOW | `vmm_map_page` empty-table leak (F-14) | V1 |
| D-18 | PERF | timed IPC waits poll1-tick (F-11) | V1 |
| D-19 | INFO | GDT64 data descriptor L=1 (F-16) | V1 |
| D-20 | INFO | exec string scan theoretical1-byte OOB (unreachable) | V2 |
| D-21 | INFO | `kfmt %d` INT64_MIN UB | V2 |
| D-22 | INFO | AP-fail vs shootdown race → D-02 family | V2 |
| D-23 | INFO | IOAPIC re-route unmasked window | V2 |
| D-24 | INFO | dead branches in `capability_drop_locked`; init clears half table (tied to D-01) | V2 |
| **D-25** | LOW | `nvme_admin` completion loop unlocked → cq_head double-advance (latent) | **V3** |
| **D-26** | LOW | `ramdisk_peek/poke` add-wrap + `sector_ptr` no bounds (kernel-internal) | **V3** |
| **D-27** | INFO | FB console ready-gate checks height only (width≥16 assumed) | **V3** |
| **D-28** | INFO | MSI affinity hard-wired to BSP | **V3** |
| **D-29** | INFO | `audio_ring` SPSC assumption undocumented | **V3** |
| **D-30** | INFO | forced-unmount transient-holder slot-reuse window | **V3** |
| **D-31** | INFO | zjfs rename depth-4096 walk gives up silently | **V3** |
| D-32 | INFO | `open("/x/.")` → EINVAL (POSIX divergence, design) | **V3** |

*(V1 F-IDs in parentheses where the finding carries over unchanged.)*

---

## 6. Environment limits (unchanged)

No `qemu-system-x86_64`, no `grub-mkrescue`/`xorriso` → boot-time execution and ISO build not possible here (upstream CI QEMU jobs cover them). No cppcheck/clang/sparse; analysis = `gcc -fanalyzer` + full manual reads + ASan/UBSan host builds. Kernel boot self-tests (`kernel/storage/test_*.c`) run only in QEMU CI, not host-sanitizable.

## 7. Priority order for future fixes (nothing applied)

1. **D-01** — `SCANCODER_TABLE_SIZE → 256U` + sanitizer CI job (recipe in V2 §6).
2. **D-02 + D-08** — TLB shootdown locking/waiting redesign.
3. **D-03** — unsigned deadline compare.
4. **D-04** — runtime-output assertions in stage certs.
5. **D-05, D-15, D-25, D-26** — targeted small fixes.
6. Remaining LOWs/INFOs as listed.

*End of V3. Source tree unchanged; all three reports are untracked audit artifacts.*
