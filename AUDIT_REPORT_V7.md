# ZEROOS — Deep Audit Report V7 (cumulative D-01 … D-46)

Seventh pass ("Kro") at the deepest level: desktop **browser/term/filemgr modules**, **zjfs fsck/repair tail**, **build tools** (build_iso.py / verify_iso.py / completion_matrix.py), plus a third-generation fuzz harness over the terminal byte-stream state machine, formula parser and NLP parser. Same rules as before: **read-only audit, nothing fixed, workspace code untouched**.

**Totals across V1–V7: 46 findings = 2 HIGH · 5 MEDIUM · 21 LOW · 1 PERF · 17 INFO.** (V6 totals were 44 = 2H · 5M · 19L · 1P · 17I.)

---

## 1. New findings this pass (D-45 … D-46)

### D-45 — LOW — `zd_term_row_text`: buffer overrun on multi-byte rows + `cell.ch` NUL contract break

**Where:** `userspace/desktop/src/term.c` — `zd_term_row_text` (line ~459–481); cell contract at `term.h` ("NUL-terminated char[4]").

**Code (the write loop):**

```c
uint32_t zd_term_row_text(const struct zd_term *t, uint32_t y,
                          char *out, uint32_t cap) {
    uint32_t n = 0;
    for (uint32_t x = 0; x < t->cols; ++x) {
        const struct zd_term_cell *c = &t->grid[y][x];
        if (n + 1 < cap) {                       /* room for ONE more byte + NUL */
            const uint8_t *ch = c->ch;
            uint32_t k = 0;
            while (k < 4 && ch[k]) out[n++] = (char)ch[k++];   /* up to 4 bytes! */
        }
        ...
    }
    if (cap) out[n < cap ? n : cap - 1] = 0;
    return n;
}
```

**Root cause (two coupled defects):**

1. **Per-cell accounting error.** The guard `n + 1 < cap` reserves space for *one* byte plus the final NUL, but the inner loop then writes **up to 4 bytes** for a single cell (UTF-8 encoding of a wide glyph). Worst case: entry at `n = cap - 2` with a 4-byte cell → writes `out[cap-2] … out[cap+1]` (2 bytes past the buffer), and the final `out[n] = 0` writes one more past that. The guard must reserve `min_bytes_for_cell + 1`, i.e. check per cell that `n + 4 < cap` (or accumulate and clamp).
2. **`cell.ch` is not always NUL-terminated.** `term.h` documents `ch[4]` as a NUL-terminated byte sequence, but `zd_term_char_put` (line ~411) writes a 4-byte UTF-8 sequence into `ch[0..3]` **without a NUL slot**. Consequences:
   - `zd_term_row_text`'s `while (k < 4 && ch[k])` runs to `k == 4` — correct by accident, but only because the loop caps at 4; any other consumer using `strlen(cell->ch)` or `%s` on `ch` over-reads into `attr` (memory-safety hazard at the API boundary).
   - The test file itself proves multi-byte cells are in scope: `test_term.c:184` feeds a 3-byte Euro (`0xE2 0x82 0xAC`) through the parser.

**PoC (ASan-confirmed — `/tmp/v6/poc_term_row.c`):**

```c
#include <stdlib.h>
#include <string.h>
#include "zeroos/desktop/term.h"
int main(void) {
    struct zd_term t; zd_term_init(&t, 4, 8);
    /* two 4-byte cells: ch[0..3] all nonzero, NO NUL terminator */
    memcpy(t.grid[0][0].ch, "\xF0\x9F\x98\x80", 4);
    memcpy(t.grid[0][1].ch, "\xF0\x9F\x98\x80", 4);
    char *out = malloc(6);            /* cap 6: entry allowed at n=4 (4+1<6) */
    zd_term_row_text(&t, 0, out, 6);  /* writes out[4], out[5], then NUL at out[6] */
    free(out); return 0;
}
```

**ASan output:**

```
WRITE of size 1 at … term.c:479   (zd_term_row_text+0x…)
0 bytes to the right of 6-byte region [0x…,0x…)
    #0 zd_term_row_text term.c:479
    #1 main poc_term_row.c:14
```

**Reachability:** grep over `userspace/` shows the **only callers are `test_term.c`** (lines 26, 31, 58, 64, 99, 105, 110, 116), all using `char line[160]` with `sizeof(line)` — a generous cap that no current test row can overrun (max ASCII row on an 80-col term = 81 bytes; the multi-byte tests write only a handful of glyphs). **No production caller exists in the tree today**, and there is no evidence of the natural `cap = cols + 1` usage pattern — so the defect is latent. It becomes an exploitable heap/stack overflow the moment any code renders a terminal row into a row-sized buffer (the obvious sizing for a screen renderer), which is precisely what a future desktop shell will do.

**Impact if reached:** out-of-bounds heap/stack WRITE of up to 3 bytes per overflowing cell — memory corruption in whatever buffer the renderer passes.

**Fix direction:** per-cell guard (`n + 4 < cap` before emitting a cell, or emit into a temp of 5 bytes and check remaining space), and either store `len` alongside `ch` or reserve a NUL by capping stored sequences at 3 bytes + NUL (documenting the change).

**Classification: LOW** — no in-tree production caller; contract/API defect with a demonstrated ASan crash and a natural future trigger.

---

### D-46 — LOW — ISO boot sector-count never validated by builder or verifier (fail-open boot gate)

**Where:** `tools/build_iso.py` (`boot_catalog`, line 261–284; `build_iso`, line 286+) and `tools/verify_iso.py` (boot catalog checks, line 210–256).

**Root cause — a missing cross-validation on both sides of the gate:**

1. **Builder (`build_iso.py:281`):**
   ```c
   initial[6:8] = le16(boot_sectors)   /* sectors to load — written unchecked */
   ```
   `boot_sectors` (CLI `--boot-sectors`, default 4) is written into the El Torito catalog **without checking `boot_sectors >= 1` or `boot_sectors * 512 <= len(boot_image)`**. The image extent is sized independently (`lba += (len(boot_image) + SECTOR - 1) // SECTOR`, line 380), so a boot image smaller than the declared load size produces a catalog that instructs firmware to read sectors past the end of the image.
2. **Verifier (`verify_iso.py:243–256`):**
   ```python
   sector_count = struct.unpack_from("<H", initial, 6)[0]
   ...
   boot_bytes = img[load_rba*SECTOR : (load_rba + max(sector_count, 1)) * SECTOR]
   nonzero = boot_bytes.strip(b"\x00")
   if len(nonzero) == 0: rep.fail(...)
   else: rep.ok(...)
   ```
   Three gaps compose:
   - `sector_count == 0` (firmware loads nothing → guaranteed boot failure) is **never rejected** — `max(sector_count, 1)` silently upgrades the *check* to one sector while the *catalog still says 0*.
   - `load_rba + sector_count` is never checked against the image's sector count; Python slice truncation means an oversized count still yields a non-empty prefix → `rep.ok`.
   - The verifier therefore confirms "there are some non-zero bytes at load RBA", not "firmware can actually load `sector_count` sectors".

**Concrete trigger:** `make iso ZEROOS_ELTORITO=/path/to/tiny.img` where `tiny.img < 2048` bytes (default `boot_sectors=4`), or any direct run with `--boot-sectors 0` / an oversized value. Both `build_iso.py` and `verify_iso.py` report success; firmware then reads past EOF and boots to nothing. The Makefile default path (no `ZEROOS_ELTORITO`, no `--no-boot`) correctly refuses to build (`build_iso.py:292–300`), so the default pipeline is safe — the hole is in the explicit-boot-image path and in the verifier that is supposed to be the independent safety net.

**Impact:** silently unbootable ISO that passes both project gates — undermines exactly the fail-closed property `verify_iso.py` exists for (the same property `completion_matrix.py` documents at line 21).

**Fix direction:** builder — `SystemExit` unless `1 <= boot_sectors and boot_sectors*512 <= len(boot_image)`; verifier — fail when `sector_count == 0` or `load_rba + sector_count > image_sectors`, and compare against the catalog's own boot-image extent rather than a truncated slice.

**Classification: LOW** — build-tooling correctness, non-default trigger, no runtime/OS impact; but it is a genuine fail-open in a gate that advertises fail-closed behavior.

---

## 2. Third-generation fuzz: terminal state machine + formula + NLP

**Harness:** `/home/user/zeroos/audit_v7_fuzz.c` (untracked), compile line:

```
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-builtin \
    -Iuserspace/desktop/include -Iuserspace/include -Ikernel \
    audit_v7_fuzz.c userspace/desktop/src/term.c userspace/desktop/src/formula.c \
    userspace/desktop/src/nlp.c userspace/desktop/src/update.c kernel/crypto.c \
    -lm -o /tmp/v7fuzz
```

**Targets & invariants:**

| Target | Invariants asserted per iteration |
|---|---|
| `zd_term_write` streams (16 seeds: CSI/OSC/SGR/charset/UTF-8/truncated-UTF-8/param-overflow +150k random streams with ESC/CSI-final/printable/byte pressure) | `cur_x <= cols && cur_y < rows` (note: `cur_x == cols` is the *legal* deferred-wrap state), `seq_len <= ZD_TERM_OSC_MAX` (OSC uses seq_len as a 64-cap counter), `row_text` returns `n < cap` with `out[n] == 0` |
| `zd_formula_parse`/`zd_formula_eval` (21 seeds incl. 64-deep parens, `1e308*10`, `0/0`, `2^2^…`, +4k mutations each +120k random expressions) | rc ∈ {0, −22}; on success `node_count <= 64`, `0 <= root < node_count`; eval rc ∈ {0, −22, −2}, `*out` finite on success |
| `zd_nlp_parse` (16 seeds incl. Hinglish commands +3k mutations each +150k random word/byte soup) | rc ∈ {0, negative}; on success `0 <= kind < ZD_NLP_INTENT_COUNT`, `confidence <= 1000`, `target[32]`/`version[16]` NUL-terminated, `negated <= 1` |

**Result: `V7 FUZZ ALL PASSED`** — `term: chk=246,634` · `formula: acc=19,510 rej=192,513 chk=271,546` · `nlp: acc=9,653 rej=188,363 chk=246,281` — **≈764k checks, exit 0, no sanitizer report.**

Two harness-side corrections were made during bring-up (both were *my* invariants, not product bugs — recorded to prevent re-litigating): (a) `cur_x == cols` is legal deferred-wrap state written by `zd_term_put`; (b) OSC accumulation legitimately drives `seq_len` to 64 (`ZD_TERM_OSC_MAX`), above the CSI buffer bound of 33.

Combined fuzz totals across V5–V7: **≈7.5M checks over 12 fuzzed components** (url, arp, dhcp, dns, pe, gpt, zcompat, zandroid, net_ipv6, ksnprintf, term, formula, nlp).

---

## 3. Module reads this pass — verdicts

| Surface | Scope read | Verdict |
|---|---|---|
| **`browser.c` (200 L)** | full: state machine, tab alloc/free, title/URL, address parse, tabs/back/forward | **CLEAN.** Deferred monotonic `now` only on failure paths (no fake time), `tab_count` maintained honestly (open/free), `next_id` wrap unreachable while `MAX_TABS` live slots bound the id space, `zd_browser_reset` fully self-contained, `browser_url` bounds via `f_url_write`-style caps. |
| **`term.c` (486 L)** | full: `t_byte`/`t_esc`/`t_csi`/`t_param`/`t_sgr`/`t_put`/scroll/scrollback/`row_text` | **One defect: D-45.** Everything else bounded: CSI param accumulators cap at 32 bytes with `uint32` wrap arithmetic proven safe (`999…9 × 10 + 9` stays positive, clamps to `t_param` default), OSC accumulates to `ZD_TERM_OSC_MAX` without buffer writes, `t_csi` final byte handled before `ESC_INT` re-entry, scrollback ring indices module-private, `zd_term_cell`/`scrollback_line` range-checked at entry, `zd_term_scrollback_line` caps `max` to `nlines`. Note (not a defect): `CSI H/f` re-parses both params and lets the second `t_param` overwrite `ok` — a malformed first param is silently defaulted (behavioral quirk only). |
| **`filemgr.c` (432 L)** | full: path/name guards, sort, history, visible-index mapping, selection bitmaps, remove/mkdir ops | **CLEAN.** `f_path_ok` rejects non-absolute, `≥ 96`-byte and any `..` substring (stricter than segment-wise — conservative); `f_name_ok` rejects `.`, `..`, `/`, `≥ 48` bytes; `f_join` proves `d + 1 + n + 1 ≤ cap` *before* writing with a root special-case and a second post-slash recheck; selection words = `(64+63)/64 = 1` with `raw ≤ 63` so `raw/64` is always 0; history shift on overflow reassigns `hist_pos = hist_count - 1` after the intermediate `--` (the underflow-prone decrement is dead but harmless); `f_load` clamps source `n > ZD_FM_MAX` and sets `truncated` honestly. Minor nit (no finding): `truncated` also fires when a source returns *exactly* `ZD_FM_MAX` entries with nothing more — indistinguishable without a source flag. |
| **zjfs fsck/repair tail (`zjfs.c` 2378–2955)** | `zj_process_orphans`, `zj_open` recovery policy, `zj_write_clean`/`zj_close`, checker struct, `zjc_mark/walk/load/bit/run`, `zjfs_check` | **CLEAN.** Orphan cycle guard (`orphan_head == 0` after drain) + idempotent re-run; `zj_open` replays whenever the *device* is writable (read-only mount of a dirty journal is refused with `-SE_ROFS`), recounts after replay/backup, and all failure paths unlock+free; `zj_write_clean` retires the checkpoint (so replay cannot resurrect the DIRTY image) and invalidates the cached block-0 buffer. **The repair-transaction question resolves in favour of the design:** `zj_begin` is a *headroom check* (commit-if-would-overflow, then return 0) — not an open/close primitive — so the many `zj_begin(fs, N)` calls inside `zjc_run` never strand an open transaction; each may trigger an incremental commit of prior repairs, and `zj_close` commits the tail. Bitmap/queue allocations are sized from `inode_count`/`total_blocks` with explicit caps (`used/refs/queue ≤ 64/64/128` pages → `-SE_NOTSUP` beyond), `queue[tail++]` guarded `tail < ninodes`, cross-linked blocks counted fatal, dir-entry targets validated against `allocated[]` before `refs[]` bumps, lost+found repair recomputes `links = 2 + subdirs`. Nuance consistent with **D-41**: because `zj_begin` never *rejects* (only commits), a journal smaller than `credits+1` passes the check with zero real headroom — D-41 already covers the consequences. |
| **`build_iso.py` (506 L)** | structure: `scan` + 8.3 collision detection, path-table probe sizing, provisional dir-extent pass, El Torito refusal path, `main` | **CLEAN except D-46.** Refuses non-bootable builds without explicit `--no-boot`/`--eltorito`, rejects empty boot images, raises on 8.3 identifier collisions (prevents silent file drops), raises on unsupported FS entries, missing source dir → non-zero exit (exceptions propagate, only `except` is date parsing). |
| **`verify_iso.py` (363 L)** | boot catalog section (header/key/checksum/platform/load RBA/sector count/boot image) + earlier volume checks | **Strong — but D-46:** validation-entry checksum (16-bit word sum), key bytes, `0x88` indicator, platform gating (`--require-bios-boot`), catalog-LBA bounds and non-empty boot image are all checked; the *sector count* semantics are the hole (§1). Optional `pycdlib` cross-check degrades to a warning when absent (acceptable — documented as optional). |
| **`completion_matrix.py` (554 L)** | `read`/`exists`/`kernel_symbols`/`host_binaries`/`classify`/`main --strict` | **CLEAN, fail-closed confirmed.** `read()` returns `""` on `OSError` → missing artifacts classify to the lowest state → `--strict` fails; unknown area/state names in `--strict` rules exit non-zero (lines 533/536); `kernel_symbols` swallows `CalledProcessError` → empty symbol set → lower state (safe direction). An empty-but-present directory counts as *missing* (`exists` uses `listdir` emptiness) — also the safe direction. |

---

## 4. Cumulative ledger (V1–V7)

| Sev | IDs | Count |
|---|---|---|
| HIGH | D-01 scancode OOB read, D-02 TLB shootdown IRQ-off ack spin | 2 |
| MEDIUM | D-03 wait-time wrap, D-04 cert grep markers, D-05 package-name traversal, D-34 DHCP FAILED absorbs errors, D-41 credit invariant unenforced | 5 |
| LOW | D-06, D-08, D-09, D-12, D-15, D-16, D-18, D-19, D-20, D-21, D-23, D-26, D-27, D-30, D-31, D-32, D-35, D-42, D-43, **D-45 term row_text**, **D-46 ISO boot sector validation** | 21 |
| PERF | D-13 string compare loops | 1 |
| INFO | D-07, D-10, D-11, D-14, D-17, D-22, D-24, D-25, D-28, D-29, D-33, D-36, D-37, D-38, D-39, D-40, D-44 | 17 |
| **Total** | | **46** |

## 5. Coverage achieved in this pass

- **Desktop:** browser (full), term (full + ASan PoC), filemgr (full) — plus V5/V6 coverage of compositor, window, settings, session, formula, nlp, url, scancode (D-01), clipboard/notify/audio/events (fuzzed).
- **zjfs:** now **fully covered** (V1 alloc/free/log, V2 commit/replay/sb/bmap, V5 create/unlink/link/rename/readdir, V6 map_page/set_size, V7 orphan/open/close/fsck/check) — remaining unread region: none.
- **Build tools:** build_iso.py, verify_iso.py, completion_matrix.py, verify_multiboot2.py (V6), cert stage scripts (V5, D-39), abi_consistency.py (V4 byte-for-byte).
- **Fuzz:** 12 components, ≈7.5M checks (V5 url/arp/dhcp/dns/pe/gpt, V6 zcompat/zandroid/ipv6/ksnprintf, V7 term/formula/nlp).
- **Gates:** 26 host tests + desktop + compat in `build-san/` (ASan+UBSan) all PASS except D-01; `-O3` sweeps PASS; `make -j4 check` green except environment-only `iso` (grub-mkrescue absent, designed fail-closed).

## 6. Reproduction quick-reference (V7)

```bash
# D-45 (ASan heap OOB write in zd_term_row_text)
gcc -std=c11 -O1 -g -fsanitize=address -Iuserspace/desktop/include \
    /tmp/v6/poc_term_row.c userspace/desktop/src/term.c -o /tmp/poc45 && /tmp/poc45

# D-46 (unbootable ISO passes both gates — needs a <2 KiB boot image)
python3 tools/build_iso.py /tmp/bad.iso build/iso --eltorito tiny.img --boot-sectors 0
python3 tools/verify_iso.py /tmp/bad.iso     # reports OK

# V7 fuzz (term + formula + nlp, ASan+UBSan) — compile line in §2
/tmp/v7fuzz    # -> V7 FUZZ ALL PASSED
```

*No fixes have been applied — all findings remain open by task scope. Priority if fixing ever becomes allowed: D-01/D-02 (HIGH) → D-41/D-34/D-05 (MEDIUM) → D-45 (first production caller will activate it) → D-46 (next time anyone ships an ISO from a custom boot image).*
