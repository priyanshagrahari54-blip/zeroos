# ZEROOS Full-Repo Bug Audit — V5 (Cumulative, D-01…D-41)

**Branch:** `arena/da9d1e88-zeroos` · **Base:** `668b82b` · **Mode:** report-only, zero source changes
**Preceded by:** `AUDIT_REPORT.md` (V1) · `AUDIT_REPORT_V2.md` (V2) · `AUDIT_REPORT_V3.md` (V3, master index D-01…D-32) · `AUDIT_REPORT_V4.md` (V4, D-01…D-37)
**This pass (V5):** four new workstreams — **(1) host parser fuzzing under ASan+UBSan (new dynamic dimension)**, **(2) full optimization-level (-O3) sanitizer sweep**, **(3) stage-cert script / harness strength audit**, **(4) deep reads of ZJFS transaction core, pe.c, compositor/window coordinate paths**.

> **No fixes applied.** Harness artifact: `audit_v5_fuzz.c` (repo root, untracked) — deterministic-PRNG mutational fuzzer for6 parsers.

---

## 1. New findings from the V5 pass (D-38…D-41)

### D-38 — LOW — `zd_url_parse` never clears `reject_reason` on success
- **Where:** `userspace/desktop/src/url.c:76` (entry init) vs success returns `:257/:262/:290`; contract `url.h:30` (`ZD_URL_OK_REJECT = 0`) and `url.h:42–44`.
- **Root cause:** every parse begins with `out->reject_reason = ZD_URL_R_NULL;` (value **1**, "input was NULL"). **No code path ever writes `ZD_URL_OK_REJECT`(0)** — grep shows only `R_*` assignments. So a fully valid URL returns `rc=0` with `reject_reason=1`, claiming the input was NULL.
- **Found by:** the V5 fuzz harness (seed-invariant: "on success, reason must be `ZD_URL_OK_REJECT`" — failed immediately on the first valid seed).
- **Impact:** contract/diagnostic inconsistency — any consumer reading `reject_reason` after `rc==0` (browser "why blocked" diagnostics, logging, or a future caller using `reason != 0` as a secondary check) gets a false `ZD_URL_R_NULL`. The sole in-repo consumer, `nav.c:40`, reads the field only when `r < 0`, so nothing is misbehaving **today**.
- **Fix direction (not applied):** set `out->reject_reason = ZD_URL_OK_REJECT;` on each success return (or right before them).

### D-39 — INFO — cert freshness gate exists only in stage9; stages 4–8 certify possibly-stale test binaries on direct invocation
- **Where:** `tools/cert_lib.sh:71–88` (`require_binary` runs whatever executable exists — no mtime check) used by `stage4_hardware_cert.sh`, `stage5_desktop_cert.sh`; inline runners in `stage6/7/8` scripts likewise. Contrast: `stage9_zero_ai_ecosystem_performance_cert.sh:44–51` explicitly refuses a `desktop-tests` older than any `userspace/desktop/src/*.c`, with the comment *"A gate that reads a stale artifact is not a gate… it is also run directly."*
- **Root cause:** the freshness hardening was applied to stage9 only. When the scripts are invoked through `make check`, prerequisites (`hardware-core-test`, `desktop-check`, …) rebuild first, so the Makefile path is safe; **direct invocation** (`bash tools/stage4_hardware_cert.sh`) executes whatever binary is lying around, including one built from different sources.
- **Impact:** a stale pass can be certified as current. Same family as D-04 (evidence strength), but artifact-freshness flavored; stage9 proves the project already considers this a real gate property.
- **Fix direction (not applied):** share stage9's `-nt` freshness loop in `require_binary`.

### D-40 — INFO — `zj_write_batch` ignores `block_request_alloc`/`block_request_add_buffer` results (pagecache guards the same calls)
- **Where:** `kernel/storage/zjfs.c:176–181`:
  ```c
  struct block_request *r=block_request_alloc(fs->device,BLOCK_PRIO_NORMAL,1);
  requests[i]=r;
  r->op=BLOCK_OP_WRITE;                 /* no NULL check */
  ...
  (void)block_request_add_buffer(...);  /* return discarded */
  ```
- **Root cause / reachability:** `block_request_alloc(..., wait=1)` returns NULL only when the device has no request pool (`block.c:243–246`), which a mounted ZJFS device always has; `add_buffer` cannot fail for these inputs (4096-aligned buffer, length 4096). So both are unreachable **under current invariants** — but the precedent in the same tree, `pagecache.c:235–247`, explicitly guards the identical call (`if (!request) { /* Cannot happen with wait=1; keep the page dirty. */ … }`). A failed `add_buffer` here would submit a segment-less write silently.
- **Impact:** defense-in-depth inconsistency; no reachable bug today.
- **Fix direction (not applied):** mirror pagecache's guard (or `_Static_assert`-style comment tying the invariant to `block_register`).

### D-41 — MEDIUM — ZJFS credit invariant unenforced: `zj_begin(credits)` never requires `credits ≤ txn_max`; small-journal images make truncate abort the filesystem **while returning success**
- **Where:** `kernel/storage/zjfs.c:480–496` (`zj_begin`), `:425–433` (`zj_bdirty` overflow → `zj_abort`, comment *"Credits are reserved in zj_begin; reaching this is a bug"*), `:1499–1517` (`zj_truncate_blocks` → **`zj_begin(fs,72)`** unconditionally), format range `:2171` (`journal<16 → -SE_INVAL`, i.e. **16 accepted**), super validation `:2110` (`journal_blocks<16 → invalid`, i.e. **16 accepted**), host mirror `tools/storage/zjfs.py:246` (same `<16` floor, `--journal-blocks` CLI).
- **Root cause (chain):**
  1. `txn_max = min(journal_blocks − 3, 192, 128)` (`:2460–2463`) → a legal 16-block journal gives **txn_max = 13**.
  2. `zj_begin(fs, credits)` adds +1 for the superblock and, if `txn_count + credits > txn_max`, commits the *current* transaction and **returns 0 without ever checking `credits ≤ txn_max`** — the reservation it claims to perform is never verified.
  3. The operation then dirties buffers one by one; at buffer #txn_max, `zj_bdirty` hits its overflow branch → logs *"transaction credit overflow"* → **`zj_abort` mid-operation** (txn discarded, fs marked ERROR/READONLY, on-disk state = last commit).
  4. `zj_bdirty` is `void` and the abort is not surfaced: `zj_truncate_blocks`'s `zj_free_range`/`zj_write_inode` keep returning 0, so the wrapper **returns success**. The caller (setattr `:1972`, destroy `:1521`, fsck `:2389`) believes the truncate/unlink happened; it never reaches disk.
- **Reachability:**
  - Credits across ops: truncate **72** (+1 = 73), rename 20 (21), create 14 (15), destroy 6, most others ≤ 12.
  - Legal journals **16–22** break create/rename/destroy too; **16–75** breaks truncate. Both the kernel formatter and `zjfs.py mkfs --journal-blocks` accept 16.
  - Default formula `min(1024, max(64, total/32))` yields txn_max 61 → **truncate-safe only when total ≥ 2336 blocks (~9.1 MB)**; devices smaller than that with default formatting abort on first truncate.
  - Production `/ram` is safe *by accident of ordering*: `storage.c:291` runs `storage_selftest_fs()` first (creates `ramfs0` at **24 MB** → journal 192 → txn_max 128 ≥ 73) before `storage_mount_ram()` at `:322`. Any other default-formatted ZJFS under ~9.1 MB, or any explicitly small journal, is exposed.
- **Impact:** silent operation loss (truncate/unlink reported OK, never applied), filesystem forced read-only mid-op with ERROR persisted to the superblock, half-modified metadata served from the buffer cache until remount, fsck required. Crash *consistency* is preserved (the aborted txn is discarded — no on-disk corruption), so this is availability/correctness, not data corruption → MEDIUM.
- **Fix direction (not applied):** in `zj_begin`, after any pre-commit, `if (credits > fs->txn_max) return -SE_NOSPC;` (fail closed before touching metadata); and/or raise the format/super floor to `max_journal_ops_credits + 3` (≥ 76).

---

## 2. V5 verification coverage (what was executed this pass)

### 2.1 Parser fuzzing — NEW dynamic dimension (`audit_v5_fuzz.c`)
Deterministic xorshift64 PRNG; structured seeds + bit/byte mutation; ASan+UBSan `-fno-sanitize-recover=all -O1`; invariant checks on every accepted parse (enum ranges, pointer-into-buffer, length caps, overlap/uniqueness postconditions, loop termination).

| Parser | Iterations (approx) | Accepts | Invariant checks | Result |
|---|---|---|---|---|
| `zd_url_parse` (url.c) | 217k (21 seeds ×4k muts +120k random) | 1,523 | 424,515 | **found D-38**, else clean |
| `net_arp_parse_ipv4` (round-trip + mutate-valid-frame) | 200k | 36,490 | 661,010 | PASS (anti-spoof accept path exercised) |
| `dhcp_parse` (framed options + random) | 120k | 18+ | 661,048 | PASS |
| `dns_validate_message` (valid seed muts + pointer-loop seeds) | 260k | 20,912 | 681,967 | PASS (self-loop & 2-cycle rejected, no hang) |
| `zpe_validate` (valid PE32+ seed muts + random) | 400k | 90,732 | 1,263,432 | PASS |
| `gpt_parse_entries` (geometry/chaos headers) | 200k | 99,842 | 1,563,274 | PASS (overlap + GUID-uniqueness postconditions held) |
| **Total** | **~1.4M parses** | — | **~5.9M checks** | **zero ASan/UBSan findings besides D-38** |

Harness iterations also proved: DNS compression loops terminate (jump cap + seen-set), GPT entry postconditions hold on every accept, PE `section_count ≤ 96` and `file_size` echo on accept.

### 2.2 Full `-O3` UBSan sweep (optimization-dependent UB)
Every host test re-run at `-O3` (O1 matrix was green in V2/V4): net_core, net_route, net_transport, net_conntrack, net_l2, **netif (with net_l2.c per Makefile:202)**, net_socket, net_arp, net_ipv6, net_stack (exact Makefile source list), dns, dhcp, dhcp_client, input, mouse, usb, audio, display, driver, dma, resource, pci_bar, crypto, block-op-stats, scancode → **all PASS except scancode (D-01, known)**. Two apparent failures during the sweep were **my own link-list mistakes** (netif missing `net_l2.c`; a nonexistent `tests/firewall_test.c` — firewall is covered inside `net-stack-test`), both re-run correctly and green.

### 2.3 Stage-cert scripts & harness strength (D-04 family, complete)
- `cert_lib.sh`: `require_marker` = source grep (weak, D-04); `require_symbols` = `nm` on the linked ELF (real artifact check); **`require_binary` = existence AND execution** (`cert_lib.sh:83` runs the binary, fails on nonzero) — stronger than the name suggests.
- stage2: markers + ELF symbols + **runs `abi_consistency.py`** + fsyntax ABI compile. stage4/5: markers + symbols + run test binaries. stage6/7/8: raw greps + execute 1–3 real test binaries. stage9: greps + **freshness `-nt` check + `nm` symbol presence + runs resource-core-test** — the strongest script (and the source of D-39's contrast).
- All `tools/test_*.py` previously audited (V4) as strong unittest suites.

### 2.4 Deep reads completed this pass
- **ZJFS transaction core:** `zj_begin`/`zj_commit_locked`/`zj_replay`/`zj_sb_to_txn`/`zj_write_batch`/`zj_open`/`zj_super_valid`/`zj_bmap`/`zj_get_indirect`/`zjop_rename`/`zjop_readdir`/`zj_truncate_blocks`/`zj_destroy`/`zj_abort`. Verified-good: descriptor/IO-batch capacity via `_Static_assert(ZJ_TXN_MAX ≤ ZJ_DESC_MAX)` and `io_targets[ZJ_DESC_MAX+3]`; replay validates targets against `total_blocks` **and** the journal region before any home-block write; torn-write detection via commit `data_crc`; `journal_blocks ≥ 16` kills the `journal−3` underflow; `total_blocks ≤ 0xFFFFFFFF` enforced at super validation (uint32 block-pointer truncation impossible); bmap index math exact-fits the 1022-pointer blocks; rename has STALE/empty-dir/MLINK/NOSPC pre-checks and re-locates the old entry after add-split; readdir walks with `zj_rec_valid`. Found D-40, D-41.
- **`pe.c` (full):** every offset in `uint64_t` arithmetic, section overlap checks in both VA and raw space, `raw_offset/size` guards short-circuit before subtraction — **clean**.
- **compositor.c:** damage merge/collapse bounded by `ZD_MAX_DAMAGE_RECTS` with coalescing overflow path; `zd_rect_area` multiplies in `uint64_t` (`common.h:79–83`) — clean.
- **window.c:** structure + `move_resize`/`snap`/`assign_monitor`/`hit_test` coordinate paths — clamping via `clamp_to_monitor`/`apply_size_limits` everywhere, region enum bounds-checked, no unsafe string APIs — clean.
- **Desktop tests:** 53/54 suites use `ZD_CHECK` (the exception, `test_main.c`, is the dispatcher); harness macro counts failures and drives the exit code.

---

## 3. Cumulative index — all findings D-01…D-41

| ID | Sev | Stage | Summary |
|---|---|---|---|
| D-01 | **HIGH** | 4 | scancode table OOB (index 128–255) → kernel BSS corruption + forged key events |
| D-02 | **HIGH** | 1 | TLB shootdown IRQ-off ack spin → SMP deadlock/panic |
| D-03 | MEDIUM | 1 | wait timeout ≥2⁶³ signed-deadline wrap |
| D-04 | MEDIUM | Cert | stage certs grep source markers instead of runtime evidence |
| D-05 | MEDIUM | 8 | android `package_name` install-path traversal |
| D-06…D-17 | LOW ×12 | 1–3 | (V2/V3 list: exit double-irq_exit, reap status, TLB ack budget, vmm_space_destroy partial, unmap no-rollback, ipc cap leak, IST guard unread, fs_mmap wrap, boot.S zero-extend, android resident double-count, zj_rec_fill bounds, vmm_map_page leak) |
| D-18 | PERF | 2 | timed-IPC busy-poll |
| D-19…D-24 | INFO ×6 | 5–7 | fb width gate, MSI BSP, audio SPSC, force-unmount slot reuse, rename depth 4096, open(".") EINVAL |
| D-25 | LOW | 3 | `nvme_admin` unlocked CQ consumption |
| D-26 | LOW | 3 | `ramdisk_peek/poke` add-wrap bypass (block path contract-safe) |
| D-27…D-32 | INFO ×6 | various | V3 informational notes |
| D-33 | LOW | 3 | `ramdisk_create` leaks pages/log on `block_register` failure; next `memset` orphans pointers |
| D-34 | MEDIUM | 4 | DHCP `FAILED` absorbing — discovery never restarts after 6 retries; network dead until reboot |
| D-35 | LOW | 4 | `rtl8139_attach` leaks rx/tx rings on partial alloc / `netif_init` failure |
| D-36 | INFO | 2/5 | production session has no respawn; one input-wait error ends the desktop |
| D-37 | INFO | 4 | DHCP xid hard-coded `0x5A05C0DE` |
| **D-38** | **LOW** | 5 | **`zd_url_parse` success leaves `reject_reason=ZD_URL_R_NULL(1)`; `ZD_URL_OK_REJECT(0)` never written (found by fuzz)** — *new in V5* |
| **D-39** | **INFO** | Cert | **freshness check exists only in stage9; stages 4–8 can certify stale test binaries on direct invocation** — *new in V5* |
| **D-40** | **INFO** | 3 | **`zj_write_batch` ignores alloc/add_buffer returns; pagecache guards the same calls** — *new in V5* |
| **D-41** | **MEDIUM** | 3 | **credit invariant unenforced: `zj_begin(72)` vs legal `txn_max≥13` → small-journal truncate aborts fs mid-op yet returns success (silent op loss, fsck needed)** — *new in V5* |

**Totals: 41 findings = 2 HIGH · 5 MEDIUM · 17 LOW · 1 PERF · 16 INFO.**

---

## 4. Verified-clean master list (updated with V5)

Everything in V4 §4, plus:
- **Fuzz-proven:** url (beyond D-38), arp (incl. anti-spoof accept path), dhcp option parser, dns validator (incl. compression-loop termination), PE validator, GPT entry parser — ~5.9M invariants, zero memory-safety findings.
- **`-O3` UBSan:** every host test green (scancode excepted).
- **ZJFS:** commit/replay/super/open/bmap/rename/readdir logic — capacity asserts, target-range validation, torn-write CRC, journal-underflow and uint32-device guards all present and correct (except D-40/D-41).
- **pe.c** full read; **compositor damage pipeline**; **window.c coordinate paths**; **desktop test harness** (53 suites + dispatcher).
- **Cert scripts:** `require_binary` executes tests; stage9 is a model gate (freshness + symbols + execution).

## 5. Standing limitations (unchanged)

1. No QEMU/`grub-mkrescue` in-sandbox → no guest boot execution; `make check`'s `iso` step fail-closes by design here.
2. `kernel/storage/test_*.c` (fs crash-consistency suite) runs guest-only — D-41's exact abort-on-truncate sequence is provable by code reading but was not executed (it would run in QEMU CI).
3. Sanitizer-CI recommendation (V2 §6) still unaddressed — no fixes permitted by task scope.
4. GCC-only toolchain (no clang/libFuzzer); fuzzing is harness-based with a deterministic PRNG.
