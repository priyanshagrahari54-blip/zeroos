# ZEROOS Full-Repo Bug Audit — V4 (Cumulative, D-01…D-37)

**Branch:** `arena/da9d1e88-zeroos` · **Base:** `668b82b` · **Mode:** report-only, zero source changes
**Preceded by:** `AUDIT_REPORT.md` (V1, F-01…F-17) · `AUDIT_REPORT_V2.md` (V2, D-01…D-24) · `AUDIT_REPORT_V3.md` (V3, D-01…D-32 — master index for full root-cause detail of those findings)
**This pass (V4):** maximum-depth push — strict-warning compiles, static analyzers, completed sanitizer matrix, optimization-level sweeps, ABI/tooling gate audits, and the remaining unread code (net TX/RX path, boot sequence, session main loop, compat rest, storage manager).

> **No fixes have been applied.** Every finding below is report-only; line numbers are against the current working tree.

---

## 1. New findings from the V4 pass (D-33…D-37)

### D-33 — LOW — `ramdisk_create` leaks all ramdisk pages when `block_register` fails
- **Where:** `kernel/storage/ramdisk.c:227–303`, fail path at `:276–280`.
- **Root cause:** every other error branch in the constructor jumps to the `fail:` label (frees `disk->pages` array, `disk->log`, and data pages), but the `block_register(device)` failure branch returns directly:
  ```c
  if (block_register(device)!=0) {
      device->in_use=0;
      disk->device=0;
      return 0;          /* disk->pages, disk->log, and ALL data pages leak */
  }
  ```
  Worse, `disk->device=0` frees the slot for the next `ramdisk_create`, whose `memset(disk,0,…)` at `:238` **orphans the pointers permanently** — the leak is unrecoverable even by a later successful create.
- **Reachability:** only when the 32-slot block device table is full (or register fails otherwise) at ramdisk creation — boot/test-time, rare.
- **Impact:** leaks the full ramdisk backing store (can be MBs) + pointer/log arrays.
- **Fix direction (not applied):** route the branch through the existing `fail:` cleanup (it already handles partial allocation correctly).

### D-34 — MEDIUM — DHCP discovery is terminal: no retry/backoff once retries are exhausted
- **Where:** `kernel/net_nic.c:722–737` (driver switch, `default: break` at `:736`), `kernel/dhcp_core.c:4–6` (`dhcp_client_tick` state machine), call sites `net_nic.c:709,734`.
- **Root cause (two-layer):**
  1. `dhcp_client_tick` (dhcp_core.c:6): when `retries >= limit` (net_task passes `limit=6`, `interval=300` ticks) in `DHCP_SELECTING`/`DHCP_REQUESTING`, it sets `state=DHCP_FAILED` and returns `DHCP_ACTION_NONE`. `DHCP_FAILED` matches **no branch** in tick thereafter → it is an absorbing state; `DHCP_ACTION_NONE` hits `default: break` in the driver switch.
  2. `dhcp_client_start` (the only escape into a fresh discovery) is called from exactly two places: net_task init (`net_nic.c:709`) and the `DHCP_ACTION_EXPIRED` case (`:734`). **Nothing ever restarts a FAILED client.**
- **Reachability:** ordinary — boot the machine before the DHCP server/LAN is ready (or unplug for >~18 s: 6 × 300 ticks × 2-tick sleep). The lease-expiry path *does* recover (EXPIRED → restart), which shows the restart mechanism exists; the discovery-exhaustion path simply never uses it.
- **Impact:** network stays down **until reboot** even after a server appears; no backoff, no re-discovery.
- **Fix direction (not applied):** on `retries >= limit`, either keep `DHCP_SELECTING` with a longer backoff deadline instead of `DHCP_FAILED`, or have the driver treat `DHCP_FAILED` like `EXPIRED` (clear address + `dhcp_client_start`).
- **Note:** V3 listed this candidate as INFO from the switch reading alone; the tick-state analysis (absorbing `FAILED`, only two `dhcp_client_start` call sites) escalates it to MEDIUM.

### D-35 — LOW — `rtl8139_attach` leaks rx/tx buffers on partial allocation failure
- **Where:** `kernel/net_nic.c:605–616` (alloc loop), `:656–660` (`netif_init` failure path).
- **Root cause:** `rx_buf = page_alloc_contiguous(RTL_RX_PAGES)` at `:605`; the TX loop at `:612` then does `if (!rtl_device.tx_buf[i]) return -1;` — **without freeing `rx_buf` or the already-allocated `tx_buf[0..i-1]`**, and without unmapping BAR1. Likewise, if `netif_init` fails after a successful attach (`:656`), the code sets `rtl_device.present=0` and `continue`s — the ring buffers stay allocated, and a later successful re-attach would overwrite the pointers (second leak).
- **Reachability:** boot-time page exhaustion only (one-shot probe path); no runtime path.
- **Impact:** leaked contiguous pages + BAR mapping on a failed NIC bring-up; boot continues without network.
- **Fix direction (not applied):** unwind allocations in reverse order on each `return -1` (mirror the `ramdisk_create` `fail:` pattern).

### D-36 — INFO — production desktop session has no respawn; one input error kills the desktop until reboot
- **Where:** `userspace/session/session.c:741` (`return fail("persistent input wait", …)`), `kernel/session.c:115–124` (launcher).
- **Root cause:** in production (`#else` branch), the kernel launcher task creates the session process/thread, marks `session_done=1`, and `task_exit()`s — documented as intentional ("the launcher task can finish without reclaiming the live session address space"). There is **no supervisor**: `session_start()` is guarded by `session_started` and never re-invoked. Inside the interactive loop the only failure path is a `zeroos_input_wait` return that is neither `0` nor `-EINTR`; that `return fail(…)` ends the sole desktop process.
- **Reachability:** narrow — requires the kernel input-wait syscall to return an unexpected error (kernel-side anomaly or IRQ layer fault).
- **Impact:** the desktop/shell disappears permanently for that boot; only a reboot restores it. Fail-fast is a defensible design, but there is no log-and-retry or respawn option.
- **Fix direction (not applied):** log + continue on transient input errors, or add a kernel-side session supervisor/restart.

### D-37 — INFO — DHCP transaction ID is a compile-time constant
- **Where:** `kernel/net_nic.c:709` — `dhcp_client_start(&dhcp, 0x5A05C0DEU, now)`.
- **Root cause:** the xid is fixed for every boot and every discovery; `dhcp_client_receive` accepts replies whose `v.xid == c->xid`, so any replayed/spoofed OFFER/ACK bearing the well-known constant passes the only transaction check. RFC 2131 expects a random xid (it is the protocol's only anti-spoofing token before an address exists).
- **Reachability:** always (design-level).
- **Impact:** on-path is trivial anyway (broadcast LAN), so this is a hardening gap, not a break: predictable xid + fixed client UDP port enables low-effort off-path reply injection on segments where the attacker cannot sniff.
- **Fix direction (not applied):** derive xid from `timer_ticks()` + a kernel entropy counter.

---

## 2. V4 verification coverage (what was executed this pass)

| Check | Scope | Result |
|---|---|---|
| **Strict-warning compile** (`-Wshadow -Wpointer-arith -Wcast-align -Wjump-misses-init -Wdouble-promotion -Wformat=2 -Wstrict-prototypes -Wmissing-prototypes -Wold-style-definition -Wvla -Wundef -Winit-self -Wswitch-enum`) | all `kernel/*.c`, `kernel/storage/*.c` | only style hits: `elf.c:310` shadow (inner var re-computes same value), redundant declarations in `kernel.c/task.c/thread.c/scheduler_stress.c`, `net_nic.c:722` switch missing `DHCP_ACTION_NONE` case (→ D-34 evidence). **No correctness hits.** |
| Same strict pass | all `userspace/` (60 desktop + 3 compat + session + runtime + probe) | **clean** — only missing-prototype style on entry points (`session_main`, `probe_main`). |
| `-Wjump-misses-init` candidates | `user.c:1524/1528`, `ramdisk.c:247/254` | read every `fail:` label body → **false alarms** (labels never read the skipped vars). |
| **gcc `-fanalyzer`** | userspace: compat (3), runtime, session, probe; desktop parsing-heavy set (url, browser, filemgr, term, pdf, ocr, search, settings, nlp, notes, launcher) | **zero findings** (session needed `-Iuserspace/desktop/include`; that include is in the real build). Kernel-wide fanalyzer was already clean in V2 (1 known FP at `process.c:118`). |
| **Sanitizer matrix completed** | `tests/` = 26/26 rebuilt ASan+UBSan `-fno-sanitize-recover=all -g -O1`; plus `desktop-tests`, `compat-tests` | previously missing **`crypto-core-test` (22 checks) and `block-op-stats-test` (9 checks) now sanitized → PASS. Full matrix green except scancode (D-01, by design). |
| **`-O3` UBSan sweep** (opt-dependent UB) | crypto, net_stack (exact Makefile source list), net_ipv6, dns, dhcp, input, mouse, usb | **all PASS** at `-O3` (one apparent failure was my own wrong link list — missing `net_udp`/extra objs; re-run with the Makefile's exact sources passed). |
| **`-Wconversion -Wsign-conversion`** | `block.c`, `zjfs.c`, `vfs.c`, `net_nic.c`, `net_stack.c` | **0 warnings** — integer conversion hygiene is real, not just claimed. |
| **ABI gate audit** | `userspace/tests/abi_consistency.py` read in full | **strong**: enum-by-enum, macro-by-macro, and *byte-for-byte struct body* drift detection between public headers, `kernel/*.h`, `input_core.h`, `mouse_core.h`; feature-bit uniqueness; fail-closed on unparseable items. (`userspace-abi-check` alone is fsyntax-only — D-04-era note stands, but the consistency gate covers the real risk.) |
| **Test-harness audit** (`tools/test_*.py`) | all scripts; 4 initially appeared assert-free | all are `unittest` suites with strong assertions (e.g. `test_boot_gate_fail_closed.py` fakes QEMU/timeout and proves fail-closed behavior; `test_process_child_reap_claim.py` has 16+ source-contract assertions). **Auditors are trustworthy.** |
| **Net TX path** | `net_stack_send_udp_ipv4` (`net_stack.c:302–395`) full read | validated chain: unicast/broadcast MAC filter, MTU + `sizeof(frame)` + `u16` ip_length checks, firewall + sandbox policy, checksums over validated lengths, DF set, payload copy bounded by `frame_length ≤ sizeof(frame)`. **Clean.** |
| **Net RX path** | `net_handle_arp/ipv4/frame`, `net_apply_lease`, `net_resolve_gateway`, `rtl8139_attach`, `net_nic_probe_all` | all bounds-checked (`length ≥ 34`, `14+hl+udp_len ≤ length` before `dhcp_client_receive`), ARP builders' return checked `>0`, zero-MAC rejected, anti-spoof (eth.source ≡ ARP sender). Clean except D-35. |
| **Boot sequence** | `kernel_main` (`kernel.c:1418–1561`) | guard → serial → cpu → multiboot magic → memory (+empty-map panic) → GDT → VMM → fb → APIC/ACPI invariants → sync → IDT → input → SMP (+startup/recovery self-tests) → scheduler self-test → production `storage_start/net_start/session_start` → `sti;hlt`. Panic-on-invariant design; **clean.** (Certification flavor launches the trio from the cert task instead — consistent.) |
| **Session main loop** | `session_main` + interactive shell loop (`session.c:468–768`) | paint-before-contracts documented; `line_buf` write guarded (`pos < sizeof ? pos : sizeof-1`); shell input bounded (`shell_len+1 < sizeof`); PCI probe bounded to 16 records; EINTR retried. Clean except D-36. |
| **compat.c remainder** | registry/DLL/path translate (`:120–404`) | hive-token boundary check, capacity check before every copy, DLL refcount underflow guard (`refcount==0 → ERR` before `--`), UNC/colon/ADS rejection, drive-letter canonicalisation. **Clean.** (No pause state exists → the android-style resident double-count cannot occur here.) |
| **storage.c manager** | mount policy + persistence check | type-GUID + superblock gate (never auto-formats), bounded boot-count parse (`text[32]`), fsync-verified counter write, CRC loop bounded to 4096/page. **Clean.** |
| **url.c parser** | first 80 lines (contract style) | bounded `u_copy`, control-char reject, case-insensitive prefix match with null termination. Clean (rest matches this pattern per V3 module sweep). |
| **`make check` full run** | all gates | everything that ran **PASSED** (stage1–stage10, hardware-core-test, block-op-stats, desktop/compat/font, abi×3, storage self-test, completion-matrix `--strict`×8, multiboot2). **`iso` target fails in this sandbox because `grub-mkrescue` is not installed — `tools/build_iso.py` then refuses (by design, fail-closed: "refusing to write a non-bootable image").** That is the documented environment limitation, not a repo bug; with `-j4` the iso failure also aborted the remaining stage certs, which were then re-run serially and passed. |

---

## 3. Cumulative index — all findings D-01…D-37

| ID | Sev | Stage | Summary (full root cause in V2/V3 report where applicable) |
|---|---|---|---|
| D-01 | **HIGH** | 4 Input | scancode table `SCANCODER_TABLE_SIZE=128`, byte index 128–255 reads past table into kernel BSS + forges key events (UBSan `:186:35 index200`; ASan repro `/tmp/oob_repro.c`) |
| D-02 | **HIGH** | 1 Scheduler/SMP | TLB shootdown spins for acks with IRQs off (`tlb.c:66–95,196–206`) → SMP deadlock/panic |
| D-03 | MEDIUM | 1 Sync | wait timeout `≥ 2⁶³` wraps signed deadline |
| D-04 | MEDIUM | Cert tools | stage certs grep source markers instead of asserting runtime evidence |
| D-05 | MEDIUM | 8 Compat | android `package_name` directory-traversal on install path |
| D-06…D-17 | LOW ×12 | 1–3 | exit double-`irq_exit`, reap status, TLB ack budget, `vmm_space_destroy` partial, unmap no-rollback, ipc cap leak, IST guard unread, `fs_mmap` wrap, `boot.S` zero-extend, android resident double-count, `zj_rec_fill` bounds, `vmm_map_page` leak |
| D-18 | PERF | 2 IPC | timed-IPC busy-poll burns CPU |
| D-19…D-24 | INFO ×6 | 5–7 | fb width gate, MSI BSP delivery, audio ring SPSC, force-unmount slot-reuse, zjfs rename depth 4096, `open(".")`→EINVAL |
| D-25 | LOW | 3 NVMe | `nvme_admin` consumes CQ without lock (`nvme.c`) |
| D-26 | LOW | 3 Ramdisk | `ramdisk_peek/poke` `lba+sectors` wrapping bypass (block path itself contract-safe) |
| D-27…D-32 | INFO ×6 | various | V3-only informational notes (see V3 §2) |
| **D-33** | **LOW** | 3 Ramdisk | **`ramdisk_create` leaks data pages + pointer/log arrays on `block_register` failure; next create's `memset` orphans them (ramdisk.c:276–280)** — *new in V4* |
| **D-34** | **MEDIUM** | 4 Net | **DHCP `FAILED` is absorbing: discovery never restarts after 6 retries; network down until reboot even if server appears later (dhcp_core.c:6, net_nic.c:736, only 2 `dhcp_client_start` sites)** — *new in V4 (escalated from V3 candidate)* |
| **D-35** | **LOW** | 4 NIC driver | **`rtl8139_attach` leaks rx/tx ring pages (and BAR) on partial alloc or `netif_init` failure (net_nic.c:605–616,656–660)** — *new in V4* |
| **D-36** | **INFO** | 2/5 Session | **production session has no respawn; single non-EINTR `input_wait` error ends the desktop until reboot (session.c:741, kernel/session.c launcher exits)** — *new in V4* |
| **D-37** | **INFO** | 4 Net | **DHCP xid hard-coded `0x5A05C0DE` — predictable transaction token (net_nic.c:709)** — *new in V4* |

**Totals: 37 findings = 2 HIGH · 4 MEDIUM · 16 LOW · 1 PERF · 14 INFO.**

---

## 4. Verified-clean master list (updated with V4)

Everything in V3 §4, plus this pass:
- `net_stack.c` send path (full validation chain), `net_nic.c` RX/ARP/IPv4/DHCP-inbound, rtl8139 probe (except D-35).
- `kernel_main` boot order and all boot self-test invariants; production vs certification launch paths.
- `session_main` + interactive shell loop bounds (except D-36 resilience note).
- `compat.c` registry/DLL/path-translate state machine (no pause-state double-count possible).
- `storage.c` mount policy + persistence/boot-counter verification.
- `url.c` parser contract (bounded copies, control-char rejection).
- **Strict-warning pass**: kernel + entire userspace — zero correctness hits.
- **`-fanalyzer`**: entire userspace + desktop parsing modules — zero findings.
- **`-Wconversion`**: block/zjfs/vfs/net_nic/net_stack — zero warnings.
- **Sanitizer matrix**: 26/26 host tests + desktop + compat (crypto & block-op-stats newly added) — all PASS except D-01.
- **`-O3` UBSan sweep**: 8 core modules — all PASS.
- **ABI cross-header consistency gate** and **all `tools/test_*.py` unittest suites** — audited and strong.
- **`make check`**: every gate passes in-sandbox; `iso` requires `grub-mkrescue` (absent here) and correctly fail-closes without it.

## 5. Standing limitations (unchanged)

1. No QEMU/`grub-mkrescue` in this sandbox → no boot-time execution, no ISO production (`make check`'s `iso` step fails-closed by design here).
2. `kernel/storage/test_*.c` run only inside the guest — not host-sanitizable.
3. Sanitizer CI recommendation from V2 §6 remains unaddressed (no fixes permitted by task scope).
4. No clang/cppcheck/sparse available; GCC toolchain only (`-fanalyzer` + strict warnings + sanitizers + `-Wconversion` used instead).
