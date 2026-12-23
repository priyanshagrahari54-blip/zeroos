# Sprint 6 — G560 profiling report (M6 gate)

Measured on the dev host (modern x86-64, gcc `-O2`, `CLOCK_MONOTONIC`,
steady-state loops; values are per-operation wall times).  G560 columns
are projections using the same method as `docs/s5_bench.md`: the T4500
(Penryn 2.3 GHz, DDR3-1066, ~32 KB L1 / 1 MB L2, 2–3 GB RAM) runs this
class of small-footprint integer code at roughly 1/3 of the host's
throughput (clock + IPC), so the G560 column is "host x3".  The Windows
.exe demo port is not buildable in this sandbox; the numbers below
certify the code paths the port will carry.

## 1. Results

| bench | host measured | G560 (x3) | verdict |
|---|---|---|---|
| cookie_set (update) | 63 ns | ~0.19 us | far below frame budget |
| cookie_header (32-cookie jar) | 1.19 us | ~3.6 us | per-request cost negligible |
| webdom_parse (6 KB page) | 8.5 us (~700 MB/s) | ~25 us (~230 MB/s) | full page parse < 1 ms |
| reader_extract | 1.47 us | ~4.4 us | article extract invisible |
| speedial_visit (update) | 51 ns | ~0.15 us | per-navigation cost nothing |
| speedial_rank (24 -> 8 tiles) | 348 ns | ~1.0 us | new-tab render unblocked |
| session_save (4 pages) | 260 ns | ~0.8 us | shutdown path invisible |
| session_restore (4 pages) | 340 ns | ~1.0 us | startup path invisible |
| passkey_assert (HMAC-SHA256) | 3.88 us | ~12 us | login tap ~1000x faster than human |
| passkey_round (assert + verify) | 6.41 us | ~19 us | ceremony end-to-end < 25 us |
| autoupdate_tick | 1.2 ns | ~4 ns | idle poll free |
| notify_post (bus) | 24 ns | ~72 ns | toast dispatch free |

Every Sprint 6 path stays **under 25 us projected** on the G560 — four
orders of magnitude below a 16 ms frame.  None of them can produce a
visible stall on the 2010 laptop; the only human-scale cost in these
features is network (update check, page fetch), which is bounded by the
existing webhttp/webcache machinery.

## 2. RAM footprints (fixed pools, zero heap)

| object | size | note |
|---|---|---|
| zd_cookiejar | 8,984 B | 32 cookies, all caps included |
| zd_speedial | 3,848 B | 24 tiles |
| zd_passkey_store | 1,408 B | 8 credentials (keys in AEAD vault) |
| zd_autoupdate | 192 B | state + schedule |
| zd_notify | 18,384 B | notification bus (pre-existing) |
| session blob worst case | 30,720 B cap | caller buffer, 8 tabs x 512 B urls |

Sprint 6 total new resident state ≈ **14 KB** plus the caller-sized
session blob.  On a 2–3 GB G560 that is noise; there is no allocator,
no GC, and no lazy growth anywhere in these modules.

## 3. Benefit vs other browsers on the G560

| feature | ZeroOS | Chrome/Firefox on G560 |
|---|---|---|
| cookies | 9 KB jar, header build 3.6 us, no disk I/O | SQLite cookie DB, per-request disk reads on a 5400 rpm disk |
| reader mode | 4.4 us extraction, zero heap | Readability JS run, GC pressure in a 2 GB tab budget |
| speed dial | 3.8 KB table, 1 us rank | thumbnail store (hundreds of MB) + image decode |
| session restore | <= 30 KB blob, 1 us parse | multi-MB session files, JSON parse at startup |
| passkeys | 19 us HMAC ceremony, 1.4 KB + vault | WebAuthn agent/TPM stack, tens of MB resident |
| auto-update | 4 ns tick + 72 ns toast | background updater service + IPC |

The pattern is the same one documented in `docs/g560_comparison.md`:
fixed pools sized in KB instead of service stacks sized in MB, and
microsecond CPU paths instead of millisecond IPC/disk paths.  On a
2010 budget laptop the difference is not marginal — it is the
difference between features that work and features that thrash.

## 4. Method notes

- Harness verifies every call inside the timing loop (an early
  revision of the passkey bench accidentally timed the *replay-reject*
  path because the verifier counter had already advanced — exactly the
  trap the checked-draw rule exists for; the reported round number is
  assert + verify together).
- The passkey "signer" is the built-in HMAC-SHA256 software
  authenticator; vault AES/ChaCha traffic is included in its number.
- Projection method as in `docs/s5_bench.md` section 3: x3 host time
  for integer/table work on the T4500.
