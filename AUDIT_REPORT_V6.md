# ZEROOS Full-Repo Bug Audit — V6 (Cumulative, D-01…D-44)

**Branch:** `arena/da9d1e88-zeroos` · **Base:** `668b82b` · **Mode:** report-only, zero source changes
**Preceded by:** V1 `AUDIT_REPORT.md` · V2 `AUDIT_REPORT_V2.md` · V3 `AUDIT_REPORT_V3.md` (master index D-01…D-32) · V4 `AUDIT_REPORT_V4.md` (…D-37) · V5 `AUDIT_REPORT_V5.md` (…D-41)
**This pass (V6):** **(1) second fuzz wave** — path translators + IPv6 parser + the kernel formatter (each with ASan/UBSan proofs), **(2) targeted PoCs for3 new findings**, **(3) O3+ASan full-suite re-runs**, **(4) deep reads** of ZJFS create/unlink/link/map_page/set_size, `verify_multiboot2.py`, and `pc_mark_dirty` semantics.

> **No fixes applied.** Artifacts: `audit_v6_fuzz.c` (harness, repo root, untracked), PoCs under `/tmp/v6/`.

---

## 1. New findings from the V6 pass (D-42…D-44)

### D-42 — LOW — `zandroid_translate_path`: stack buffer overflow when `strlen(storage_root) ≥ out_cap+1`, plus package_name traversal in the output
- **Where:** `userspace/compat/src/android.c:290–296` (both `/sdcard` and `/data` branches); ASan proof: `poc_android_oob.c` →
  ```
  AddressSanitizer: stack-buffer-overflow  WRITE of size 1
  #0 za_copy android.c:15
  #1 zandroid_translate_path android.c:296
  ```
- **Root cause:** `uint32_t rlen = za_len(rt->storage_root);` is the **full** length of the stored root (init accepts up to `ZANDROID_PATH_MAX-1 = 127` chars), but the first `za_copy(out_path, root, out_cap)` truncates the visible copy to `out_cap-1`. The next line computes `out_cap - rlen` as a `uint32_t`: when `rlen ≥ out_cap+1` this **underflows to a huge cap**, and `za_copy(out_path + rlen, "/shared", …)` writes at `out_path + rlen` — already past the caller's buffer. (`rlen == out_cap` happens to be safe: `za_copy` with cap 0 returns without writing.)
- **Second defect, same function:** the `..` scan only covers `guest_path`; `package_name` is concatenated into the result unchecked. PoC: package `"../../etc"` + guest `"/data/data/evil"` → `rc=0`, `out="/data/android/data/../../etcevil"` — **escapes storage_root while reporting success**, defeating the function's own "Prevent path traversal / escape attempts" claim. This is the **same root cause as D-05** (unvalidated `package_name`) in a second sink.
- **Reachability:** the symbol is exported (`android.h:160`) and exercised only by `compat/tests/test_android.c`, always with `path[128]` and root `/data/android` (13 chars) — the safe side. No production caller exists today → **latent**, one caller with a small buffer (the API's own floor is `out_cap ≥ 32`) or a long root away from a stack smash.
- **Fix direction (not applied):** compute the effective root length as `min(rlen, out_cap-1)` and derive caps from it (or reject `rlen + needed > out_cap` up front); run the `..`/separator scan over `package_name` too (and validate it at install — D-05).

### D-43 — LOW — `ksnprintf("%lld", INT64_MIN)`: signed-negation UB in the core formatter
- **Where:** `kernel/kstring.c:142` — `kfmt_number(&out, value<0 ? (uint64_t)(-value) : (uint64_t)value, …)`; UBSan proof:
  ```
  kernel/kstring.c:142:59: runtime error: negation of -9223372036854775808
  cannot be represented in type 'long long int'
  ```
- **Root cause:** for `%lld`/`%ld`, `value` is `int64_t`; `-value` on `INT64_MIN` is undefined behavior. (Non-long `%d` is safe: the `int` is widened to `int64_t` first, where negation always fits.)
- **Reachability:** all current `ksnprintf`/`klog` callers pass **literal formats** (verified by grep — only the two definitions matched a non-literal pattern), but the *value* is caller data: any `int64` difference (timestamps, deltas) equal to `INT64_MIN` triggers it. On today's build the two's-complement wrap happens to print the correct digits, so impact is "UB that is benign in practice" — hence LOW, not higher.
- **Fix direction (not applied):** cast before negating: `(uint64_t)0 - (uint64_t)value` or `value < 0 ? -(uint64_t)value : (uint64_t)value` with the unsigned type doing the wrapping.

### D-44 — INFO — `ksnprintf` width field parsed into an unbounded `int` (overflow + O(width) pad loop)
- **Where:** `kernel/kstring.c:120–121` — `while (*format>='0' && *format<='9') width=width*10+(*format++-'0');`; UBSan proof:
  ```
  kernel/kstring.c:121:24: runtime error: signed integer overflow: 999999999 * 10
  cannot be represented in type 'int'
  ```
- **Root cause / reachability:** width digits accumulate without a cap → signed overflow (UB) at ≥10 digits, and a large (even non-overflowing) width drives `kfmt_number`'s pad loop `for (i=count; i<width; ++i)` for O(width) iterations — a soft-lockup lever **if** an untrusted format ever reaches `ksnprintf`/`klog`. Today every call site passes a compile-time literal (grep-verified), so the trusted-format assumption holds → INFO. Output stays NUL-bounded regardless (`kfmt_putc` counts but caps writes), so no memory-safety impact.
- **Fix direction (not applied):** clamp `width` (e.g., ≤ 4096) during parse, and/or accumulate in `uint32_t` with saturation.

---

## 2. V6 verification coverage (what was executed this pass)

### 2.1 Fuzz wave 2 (`audit_v6_fuzz.c`) — ASan+UBSan `-fno-sanitize-recover=all -O1`
| Target | Iterations | Accepts | Invariant checks | Result |
|---|---|---|---|---|
| `zcompat_translate_path` (seed muts + random paths + **out_cap 2…127**, long-mount drive) | ~163k | 10,394 | 64,133 | PASS — every accept NUL-bounded **within out_cap**, absolute output |
| `zandroid_translate_path` (safe config: root13 < cap128; seed muts + random guests; containment + `..`-rejection invariants) | ~159k | 3,709 | 11,135 | PASS — outputs always under `storage_root`, guest `..` never survives (the broken configs are D-42, proven by PoC) |
| `net_ipv6_parse` (version-biased random + payload-length framing) | 300k | 56,552 | 169,656 | PASS — `payload`/`upper_layer_length` always inside the packet, ext-header caps held |
| `ksnprintf` (fixed-order specifier grammar: s,d,u,x,ll,p,c each ≤1, literals/`%%`/`%q`/width0–999/`l` modifiers interleaved, NULL `%s`, exact-size heap buffers, size-0 edge) | 200k | 200,000 | 600,002 | PASS — always NUL-terminated within size, `return < size`, size-0 writes nothing |
| **Wave-2 total** | **~822k** | **270,655** | **~845k** | **zero source findings;3 proven separately (D-42/43/44)** |

Cumulative fuzz across V5+V6: **~6.75M invariant checks** over9 parsers/formatters.

Two harness-only failures were root-caused and fixed during the run (documented so they are not mistaken for source bugs): mismatched format/arg order (caller-side printf UB) and a macro double-evaluation in the harness's `APPEND`.

### 2.2 Targeted PoCs (all reproduce outside the harness)
- **D-42:** `poc_android_oob.c` → ASan `stack-buffer-overflow` at `android.c:296` (WRITE, `za_copy`).
- **D-42b:** `poc_pkg_escape.c` → `install=0 rc=0 out=/data/android/data/../../etcevil escapes_root=1`.
- **D-43:** `poc_ksn_llmin.c` → UBSan `kstring.c:142` negation of `INT64_MIN`.
- **D-44:** `poc_ksn_width.c` → UBSan `kstring.c:121` `999999999*10` int overflow.

### 2.3 O3 + ASan/UBSan full-suite re-runs
- `desktop-tests` (all60 src +54 tests + crypto.c) at `-O3` ASan+UBSan → **PASS,121,311 checks**.
- `compat-tests` (all src + tests) at `-O3` ASan+UBSan → **PASS,182 checks**.
- (V5 already covered every hardware-core test at `-O3`; scancode remains the sole known failure D-01.)

### 2.4 Deep reads completed this pass
- **ZJFS VFS ops:** `zjop_lookup/read_inode/create/unlink/link` — STALE re-validation, ENOSPC pre-checks (`free_inodes/ free_blocks` before touching anything), MLINK guard, orphan-list flow, abort-on-error; `zjop_map_page` — zero-filled dirty page ordered **before** the allocating transaction commits (no stale-block exposure), NOSPC fallback when the block already exists; `zjop_set_size` — FBIG guard, `pc_invalidate` failure (mmap pin) aborts the shrink safely, partial-page tail zeroing with correct dirty marking. **Clean.**
- **`pc_mark_dirty(page, block)` semantics** (suspected `block=0` bug at `zjfs.c:1940`): `if (block) page->block=block;` — passing 0 means "keep existing block, mark dirty only" — the call site is correct. **Refuted.**
- **`tools/verify_multiboot2.py`** (first90 lines + structure): spec-faithful checks (magic/arch/checksum, 32 KiB search window, segment containment, tag termination, entry/framebuffer agreement), `Report.check` accumulates failures, `SystemExit` on malformed ELF → non-zero exit = gate still fails closed. **Clean.**
- **`kstring.c` memcpy/memmove/memset/ksnprintf implementation** read in full (it participates in every fuzz link): fast paths guard alignment, byte loops bounded by `length`, `kfmt_putc` counts-then-caps, NUL always written within `size`, `return` matches the "bytes written excluding NUL" contract, unknown specifiers print `?`, `%s` NULL → `"(null)"`. Clean apart from D-43/D-44.

---

## 3. Cumulative index — all findings D-01…D-44

| ID | Sev | Stage | Summary |
|---|---|---|---|
| D-01 | **HIGH** | 4 | scancode table OOB (index128–255) → kernel BSS corruption + forged key events |
| D-02 | **HIGH** | 1 | TLB shootdown IRQ-off ack spin → SMP deadlock/panic |
| D-03 | MEDIUM | 1 | wait timeout ≥2⁶³ signed-deadline wrap |
| D-04 | MEDIUM | Cert | stage certs grep source markers instead of runtime evidence |
| D-05 | MEDIUM | 8 | android `package_name` traversal — **now two sinks: install path + translate output (D-42b)** |
| D-06…D-17 | LOW ×12 | 1–3 | (V2/V3 list — see V3 §3) |
| D-18 | PERF | 2 | timed-IPC busy-poll |
| D-19…D-24 | INFO ×6 | 5–7 | fb width gate, MSI BSP, audio SPSC, force-unmount slot reuse, rename depth4096, open(".") EINVAL |
| D-25 | LOW | 3 | `nvme_admin` unlocked CQ consumption |
| D-26 | LOW | 3 | `ramdisk_peek/poke` add-wrap bypass |
| D-27…D-32 | INFO ×6 | various | V3 informational notes |
| D-33 | LOW | 3 | `ramdisk_create` leaks on `block_register` failure |
| D-34 | MEDIUM | 4 | DHCP `FAILED` absorbing — no restart ever |
| D-35 | LOW | 4 | `rtl8139_attach` partial-alloc leak |
| D-36 | INFO | 2/5 | production session no respawn |
| D-37 | INFO | 4 | DHCP xid constant `0x5A05C0DE` |
| D-38 | LOW | 5 | `zd_url_parse` success leaves `reject_reason=1` (fuzz-found) |
| D-39 | INFO | Cert | freshness gate only in stage9; stages4–8 can certify stale binaries |
| D-40 | INFO | 3 | `zj_write_batch` ignores alloc returns (pagecache guards same call) |
| D-41 | MEDIUM | 3 | credit invariant unenforced → small-journal truncate aborts fs yet returns success |
| **D-42** | **LOW** | 8 | **`zandroid_translate_path`: `out_cap-rlen` uint32 underflow → stack OOB (ASan `android.c:296`) when `strlen(storage_root) ≥ out_cap+1`; latent — tests-only caller, safe params. Plus package_name `..` escape in output (D-05 second sink, PoC `escapes_root=1`)** — *new in V6* |
| **D-43** | **LOW** | 2 | **`ksnprintf("%lld", INT64_MIN)` signed-negation UB (`kstring.c:142`, UBSan-proven); formats all literal, value-dependent** — *new in V6* |
| **D-44** | **INFO** | 2 | **`ksnprintf` width parsed unbounded → int overflow + O(width) pad loop (`kstring.c:121`, UBSan-proven); trusted-format assumption holds today** — *new in V6* |

**Totals: 44 findings = 2 HIGH · 5 MEDIUM · 19 LOW · 1 PERF · 17 INFO.**

---

## 4. Verified-clean master list (updated with V6)

Everything in V5 §4, plus:
- **Fuzz wave2:** `zcompat_translate_path` (incl. tiny out_caps), `zandroid_translate_path` safe configs, `net_ipv6_parse`, `ksnprintf` grammar — ~845k checks, zero memory-safety findings.
- **ZJFS VFS op layer:** create/unlink/link/lookup/read_inode/map_page/set_size — abort discipline, ENOSPC pre-checks, ordered zero-fill, pin-aware shrink all correct; `pc_mark_dirty(page,0)` semantics correct (refuted suspicion).
- **`kstring.c` memory primitives + formatter core** (beyond D-43/44): bounded, contract-conformant.
- **`verify_multiboot2.py`:** spec-faithful, fail-closed.
- **`desktop-tests` & `compat-tests` at `-O3` + ASan/UBSan:** green (121k +182 checks).

## 5. Standing limitations (unchanged)

1. No QEMU/`grub-mkrescue` in-sandbox → no guest boot execution; `iso` fail-closes by design here.
2. `kernel/storage/test_*.c` guest-only — D-41's abort-on-truncate is proven by code reading, not executed.
3. Sanitizer-CI recommendation (V2 §6) still unaddressed — no fixes permitted by task scope.
4. GCC-only toolchain; fuzzing is deterministic-PRNG harness-based (no libFuzzer).
