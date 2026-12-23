# S5 Code Review — Network + Web Stack (`arena/ec24c1dc-zeroos`)

Review of the 24 Sprint-5 commits (`5b7ec27..cb71aa6`, base `2a6b3cc`) against
the S5 handoff spec (`docs/s5_handoff_prompt.md`). Focus: quality, tests,
security, and the merge decision with `arena/950ab28f-zeroos` (S4 media).

## Verdict

**PASS with minor findings. Ship it.** Independently verified: all sources
compile clean under `-std=c11 -Wall -Wextra -Werror -O2`, and the full desktop
test binary passes with **131,013 checks, 0 failures** on a host build
(`gcc ... userspace/desktop/src/*.c userspace/desktop/tests/*.c kernel/crypto.c`).

## Verification performed

1. Host build of every `userspace/desktop/src/*.c` — clean, no warnings.
2. Linked and ran the complete test binary: `checks=131013 failures=0 PASS`.
3. Grepped the whole S5 module set for discipline violations (heap, unsafe
   string functions) — none found.
4. Spot-read the riskiest parsers (zx509 DER reader, zhttp2 frame header,
   zjs interpreter loop) and the TLS handshake integration.

## Module inventory (25 modules, 9,619 LOC)

| Module | LOC | Tests (asserts) | Notes |
|---|---|---|---|
| zsha | 193 | 23 | SHA-256/HMAC/HKDF, FIPS 180-4 + RFC 4231/5869 vectors |
| zaes + zaes_gcm | 366 | 45 | FIPS 197 + SP 800-38D GCM |
| zrsa | 346 | 29 | PKCS#1 v1.5 + PSS verify, EM length checks |
| zx25519 | 184 | 19 | RFC 7748 vectors |
| zecdsa | 440 | 20 | P-256 raw + DER, python-cryptography vectors |
| zx509 | 768 | 63 | Strict DER, chain verify, hostname match |
| zct | 198 | 39 | RFC 6962 SCT, x509 + precert |
| zocsp | 360 | 60 | RFC 6960 basic response |
| zcrlite | 116 | 29 | Cascade revocation + builder |
| zhpack | 511 | 48 | RFC 7541 with dynamic table |
| zdoh | 155 | 27 | RFC 1035 wire |
| zhttp2 | 171 | 57 | Framing, SETTINGS, flow control |
| zh2conn | 520 | 136 | H2 connection/stream state machine |
| ztls13 | 682 | 87 | RFC 8446 client, RSA-PSS + ECDSA verify |
| ztls12 | 578 | 64 | ECDHE-GCM, EMS |
| webhttp / webcache / webpolicy | 1151 | 221 | HTTP/1.x layer, cache, CSP/CORS |
| zdemux / zjs / zwasm / webdom / weblayout / webengine | 2880 | 352 | overlap set — see merge section |

Vector tooling: `tools/z{ct,ecdsa,ocsp,rlite,ls12,ls13}_vectors.py` generate
the `tests/test_*_vec.h` golden tables from `cryptography`/OpenSSL — good
practice (generated once, committed, test-time has no python dependency).

## Strengths

1. **Parsing discipline is excellent.** The zx509 DER reader (`dr_next`)
   rejects indefinite lengths, non-minimal lengths, and high-tag forms, checks
   `l > avail - hdr` before advancing, and caps every loop (DER_MAX_ITEMS=256).
   zhttp2 frame parsing enforces `max_frame` and masks the reserved stream-id
   bit. This is the area where parsers usually fail review; S5's is textbook.
2. **No heap anywhere** in the 25 modules — fixed pools throughout, matching
   the G560/4GB freestanding target.
3. **Crypto hygiene**: TLS 1.3 server-Finished comparison is constant-time
   (`diff |= expect[i] ^ b[i]`); client_random comes from injected entropy
   (no hidden RNG); HKDF/HMAC wired through the vetted zsha path.
4. **Real integration depth**, not stubs: ztls13/ztls12 parse the certificate
   chain and run `zx509_verify_chain` with hostname + time checks, then verify
   CertificateVerify via zecdsa/zrsa-pss. zh2conn implements per-stream and
   connection flow-control windows with SETTINGS updates and CONTINUATION
   emission. zjs enforces its step budget in the interpreter loop.
5. **Tests are broad and honest**: 131k checks; per-module vector headers cite
   FIPS 180-4/CAVP, RFC 4231/5869/7748/6960/6962, with a note that digests
   were cross-checked against an independent implementation.

## Findings (minor)

1. **`zd_memcmp` is not constant-time** (early-exit + ordering result). All
   current uses compare public data (log ids, RSA padding of a public
   signature) so nothing leaks today, but the name invites misuse. Recommend
   renaming to `zd_memcmp_order` or adding a `zd_memeq_ct` for future secret
   compares (e.g. if ztls ever verifies MACs in a non-constant-time path).
2. **ztls record layer is byte-buffer oriented** — fine for TCP-style feeds,
   but QUIC (S5 module 4) needs the handshake to run over CRYPTO streams.
   Plan a small `ztls_io` abstraction (feed/pull crypto bytes) before zquic;
   the handoff already calls this out as the trickiest integration.
3. **zjs budgets are small by design** (SRC 4K, 200K steps) — adequate for the
   handoff's "bounded" requirement, but see the merge section: the S4 branch
   carries a much larger VM with a JIT that the zbrowser roadmap needs.
4. **No negative tests for parser fuzzing at scale** — the strict DER reader is
   good, but a few crafted-truncation cases per parser (every prefix of a valid
   input) would raise confidence cheaply. Not a blocker.

## Merge analysis vs `arena/950ab28f-zeroos` (S4)

`git merge-tree` shows **23 conflicted files** (all add/add): zjs, zwasm,
zdemux, webdom, weblayout, webengine, webhttp, webcache, webpolicy (+ headers
+ tests + test_main.c). Both branches built these independently off `2a6b3cc`.

Size/feature comparison (src LOC; tests LOC):

| File | S4 branch | S5 branch | Recommendation |
|---|---|---|---|
| zjs | 3,821 (vm+jit+api) / 611 tests | 978 / 191 | **keep S4** (VM + JIT; task 3 targets zjs_jit). Port S5's `zjs_run` signature as a thin compat wrapper for webengine (5 call sites). |
| zwasm | 3,605 / 928 | 961 / 430 | **keep S4** — strict superset (tables, globals, imports, elems vs "none of those" in S5's header comment). |
| zdemux | MP4/WebM | RIFF/WAVE | **combine** — complementary container sets; one `zdm_open` sniff router, keep both parsers. |
| webdom | 936 | 393 | keep S4 (larger feature set), port S5 per-module tests. |
| weblayout | 644 | 246 | keep S4, port S5 tests. |
| webengine | 513 | 182 | keep S4 + adapt its script hook to S5's CSP-gated path (S5's webengine calls `zjs_run` directly with CSP gating — merge the CSP gating into S4's engine). |
| webhttp | 1,079 | 465 | keep S4 (HTTP/1.x superset), verify against S5's 407-line test. |
| webcache | 388 | 310 | keep S4, port S5 tests. |
| webpolicy | 261 | 376 | **evaluate per diff** — S5's is larger (CSP source lists + mixed content); likely keep S5 and fold S4 extras in. |
| test_main.c | registers S4 tests | registers S5 tests | **union** of registrations. |

S5's 16 new modules (zsha, zaes, zaes_gcm, zrsa, zx25519, zecdsa, zx509, zct,
zocsp, zcrlite, zhpack, zdoh, zhttp2, zh2conn, ztls13, ztls12) merge clean.

**Recommended merge plan** (order matters):
1. Take all S5-only modules as-is (zero conflicts).
2. Resolve each overlap pair per the table above; run BOTH test suites after
   each file.
3. Union test_main registrations; run the full `desktop-check` gate.
4. Keep S5's vector tooling in `tools/`.

## S5 completeness vs the handoff DoD

S5 as delivered covers handoff modules 1–3 (ztls/zx509-family/zhttp2) plus web
layers and the re-built zjs/zwasm/zdemux/webdom stack. Handoff modules 4–6
were continued on `arena/950ab28f-zeroos` (S5B) and are **delivered** — see
the addendum below. (`docs/s5b_handoff_prompt.md` is the S5B spec.)

---

# ADDENDUM — final state at the formal S5 merge

This addendum closes the review: it records what landed after the original
review was written and the formal-merge decision.

## A. Modules 4–6 delivered on `arena/950ab28f-zeroos` (S5B)

| spec | delivered in | commits |
|---|---|---|
| §3.1–3.2 zquic (RFC 9000/9001/9002) + zhttp3 (RFC 9114) + QPACK | zquic/zhttp3/zhpack, RFC 9001 App. A KATs (aioquic-derived vectors, `tools/zquic_vectors.py`) | `316edb5`, `44f621d` |
| §3.3 zdoh over webhttp (RFC 8484 GET, base64url, dns-message) | `zd_webhttp_doh_resolve`, binary-safe test transport | `b4284e5` |
| §4.3 rasterizer pipeline | zwgsl flat IR + zwebgl2 software raster (top-left rule, perspective-correct, depth/cull/discard) | `84c1aae` |
| §5.1 hybrid GPU process | zgpu_proc + zgpu_ipc: 64×256KB TLV rings, 64B doorbells, handles+offsets, 10k-check bogus-offset battery | `9500b35` |
| §5.2 WebGPU subset | zwebgpu surface (adapter/device/buffers/textures/pipelines/render-pass/drawIndexed/present) + zgpu render TLVs | `20d421f` |
| §5.4/§7 tests + perf | quic 24.6k pps, gl_fill 5234 Mpx/s, tri50k 9.5 Mvert/s — all targets met (`docs/s5_bench.md`) | `90ce2e2` |
| §6 integration | webhttp h3/DoH caps + Alt-Svc, browser getContext(2d/webgl2/webgpu), stage7 cert markers | `49018ed`, `c59099d` |

Sprint 6 (M6: cookie manager, incognito, reader, speed dial, session
restore, passkeys+vault, auto-update notify, G560 profiling) landed as
`8330e72..c7ff5f6`; every path projects < 25 µs on the G560
(`docs/s6_g560_profile.md`).

## B. Outstanding S5B depth items (NOT in this repository)

Per user direction (2026-12-23) the remaining S5B depth was assigned to a
parallel builder to avoid duplication. As of this merge those items are
**not present in any branch of this repository** (checked: this branch,
`origin/main`, `arena/60b81923-zeroos`):

- §4.1 zwebgl2 API surface completion (the "implement for real" list)
- §4.2 GLSL ES 3.00 subset compiler + executor (front end over zwgsl IR)
- §4.4 shader goldens + perf battery for the GLSL path
- §5.3 WGSL-subset extension goldens (zwgsl reuse of the IR backend)

They must land as a follow-up PR when the parallel builder pushes; this
merge deliberately does not block on them. The zero-heap / time-parameter
/ negative-battery house rules apply to that work as written in
`docs/s5b_handoff_prompt.md` §1.

## C. Formal merge

`arena/950ab28f-zeroos` (PR #104) carries S4 media, the 25-module S5
stack (this review), S5B modules 4–6, and Sprint 6. Pre-merge gates on
the combined tree (this branch merged with `origin/main` incl. the
Dec-23 integrity snapshot):

- `make desktop-check` — PASS (146k+ checks, 0 failures)
- `make hardware-core-test` — 22/0
- `bash tools/stage7_gpu_media_browser_apps_cert.sh build` — PASS
- `python3 tools/test_iso_boot_extent.py` — OK
- `bash tools/storage/host_selftest.sh` — PASS

Merge decision: **merge** (the original verdict, now covering the full
branch). S5 is closed by this merge; the S5B depth items in section B
are the only open follow-up.
