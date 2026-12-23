# S5 HANDOFF PROMPT — ZeroOS Browser: Network + Graphics Stack (Phase 4)

> **Hinglish TL;DR:** Tumhe ZeroOS browser ka S5 (Phase 4) implement karna hai:
> (1) Network stack — TLS 1.2+1.3 client library, HTTP/2 + HPACK, HTTP/3 + QUIC,
> DNS-over-HTTPS, certificate validation (X.509 chains + CT + OCSP + CRLite);
> (2) Graphics stack — WebGL2 (OpenGL ES 3.0) software rasterizer with SSE2,
> WebGPU + WGSL, aur hybrid GPU process model. Sab kuch freestanding C11 me,
> zero external libraries, fixed-size pools (zero heap), G560 CPU + 4GB RAM
> target. Har module ke saath real tests, aur sab gates green hone chahiye.
> Neeche EK-EK choti se choti cheez likhi hai — kya chahiye, kaise likhna hai,
> kaunse RFC/spec sections follow karne hain, kya galat mat karna. Poora padho.
> Scope change chahiye to USER se pehle poochho (MCQ options + example/benefit
> bata ke).
> **KAAM KA TAREEKA (bohot zaroori):** poora S5 EK HI CONTINUOUS RUN me
> khatam karo — har chhote step/module/commit ke baad rukna nahi hai,
> "continue karun?" ya "aage badhu?" poochhna nahi hai, beech me progress
> report dekar wait karna nahi hai. Bas chalte raho jab tak sab modules
> complete + sab gates green + final commit na ho jaye (§0.1 padho).

---

## 0. HOW TO USE THIS DOCUMENT

This document is **self-contained**. You do NOT need any earlier conversation
or context. Everything you need is here or in the repo files referenced here.

- Repo root: `zeroos` git repository (branch will be given by the user; work
  only on that branch, never create/switch branches yourself).
- Read these repo files first (in this order):
  1. `docs/zbrowser.md` — the LOCKED product spec. Do not change it without
     asking the user first.
  2. `docs/zbrowser_plan.md` — plan/milestones. S5 = Phase 4 (Network +
     Graphics). M4 = TLS/HTTP2+3, M5 = WebGL2/WebGPU.
  3. `Makefile` — build + test wiring (`desktop-check`, `hardware-core-test`).
  4. `userspace/desktop/include/zeroos/desktop/common.h` — error codes +
     memory helpers.
  5. `userspace/desktop/tests/test_harness.h` + `tests/test_main.c` — how
     tests are written and registered.
- Work style: small commits, green gates before every commit, terse English
  commit messages of the form `Sprint 5: <module> — <what>`.

### 0.1 EXECUTION MODE — ONE CONTINUOUS RUN (read this before anything else)

Earlier attempts of this handoff kept stopping every few lines and asking the
user "continue?". Do NOT do that. Obey these rules literally:

1. **Ek baar me pura khatam karo.** Start at Module 1 and do not stop until
   ALL of §4–§14 are implemented, tested, gated, and committed. There is no
   reason to pause between steps — every decision you need is already in this
   document.
2. **Never ask "continue?", "aage badhu?", "should I proceed?", "shall I
   write the next file?"** — the answer is always yes. Just do it immediately.
3. **No mid-way status reports that end your turn.** Do the work silently in
   one uninterrupted flow. Write code → write tests → run gates → fix →
   commit → next module. You may emit ONE final summary at the very end.
4. **Small commits are checkpoints, NOT stopping points.** After
   `git commit`/`git push`, continue to the next module in the SAME turn.
5. **If your output length limit cuts you off, immediately continue in the
   next message yourself** — do not wait for the user to say anything. If the
   platform says "continue", continue. The only text that may precede more
   work is a one-line "continuing: <what>".
6. **Stop ONLY in these cases:**
   (a) everything is done (all modules + tests + gates green + final commit
   pushed + summary written);
   (b) a genuine SCOPE change is needed (§15 rule — then ask the user with
   MCQ + examples + benefits + losses, and WAIT only for that answer);
   (c) something truly external is broken (GitHub auth, sandbox missing) and
   no workaround exists.
   Ordinary technical decisions? Decide yourself per this document. Never
   ask the user about them.
7. **If a test/gate fails, you debug and fix it yourself in the same run.**
   Do not report the failure and stop. Read error → reason → patch → re-run.
8. **Never deliver partial work as "done".** A module is done when its tests
   are green in `make desktop-check` and it is committed. Keep a mental (or
   scratch-file) checklist of §4→§14 and tick items off continuously.

Work role by role, module by module, but always FORWARD. Rukna nahi hai.

---

## 1. YOUR ROLES (wear these hats; switch deliberately)

You are one AI, but you must think through **six roles**. Each phase of work
has a primary role and a reviewer role. Never skip the reviewer role.

| # | Role | Responsibility | When you wear it |
|---|------|----------------|------------------|
| R1 | **Architect** | Module boundaries, fixed-pool budgets (RAM!), API headers (`z*.h`), state machines. Writes the header + a design comment block at the top of each `.c` file BEFORE any code. | Start of each module. |
| R2 | **Security/Crypto Engineer** | TLS, X.509, CT, OCSP, CRLite, constant-time crypto, threat model (what we defend against, what we explicitly do NOT). | ztls, zx509, zct, zocsp, zcrlite, zquic crypto. |
| R3 | **Protocol Engineer** | HTTP/2 frames+HPACK, QUIC packets+streams+loss recovery, HTTP/3, DoH wire format. Byte-exact RFC compliance. | zhttp2, zquic, zhttp3, zdoh. |
| R4 | **Graphics Engineer** | Rasterizer pipeline, SIMD inner loops, shader compiler, GPU process/IPC design. Every hot loop justified against 1080p60 budget. | zwebgl2, zwgsl, zwebgpu, zgpu_proc. |
| R5 | **Test Engineer** | Unit tests with hand-crafted byte streams + golden vectors from RFCs; fail-closed and bounded-work tests; makes every gate green. BEFORE you commit any module, you switch to this role and audit the tests. | Continuous; mandatory before each commit. |
| R6 | **Integrator** | Wiring into `webhttp.c`/`browser.c`/cert script markers, Makefile, bench parity, docs updates, final `make desktop-check` + cert script + hardware tests. | End of each module + sprint end. |

**Workflow rule:** for every module: R1 writes header/design → R2/R3/R4 write
implementation → R5 writes/audits tests → R6 integrates and runs ALL gates.
If two roles disagree (e.g., R2 says "that API is not constant-time"), the
stricter role wins. If a change would alter `docs/zbrowser.md` scope → STOP and
ask the user first (give options with real examples + benefits + losses, as
the user requested).

---

## 2. WHAT ZEROOS IS (context)

ZeroOS is a from-scratch, stage-wise **browser + OS for Linux Mint/Ubuntu 22**
on modest hardware (Intel Celeron/Pentium-class G560, 4GB RAM). The browser is
built **into the OS** as userspace components in freestanding C11.

Hard engineering rules (non-negotiable):

1. **Freestanding C11** — `userspace/desktop/src/*.c` must compile with
   `-ffreestanding -fno-builtin -m64 -std=c11 -Wall -Wextra -Werror`.
   No libc calls (no `printf`, `malloc`, `memcpy`… use `zd_memcpy` etc. from
   `common.h`).
2. **Zero heap / fixed pools** — no `malloc`, ever. All state lives in
   `struct`s owned by the caller (usually one big static/stack struct), or in
   statically sized arrays. Document the RAM budget of every big array in a
   comment. 4GB machine must never swap or OOM.
3. **Zero external libraries** — everything is implemented in-repo. Need AES?
   Implement it. Need Huffman? Implement it.
4. **SSE2 only** in SIMD paths (target machine is SSE2-era; assume nothing
   newer). Intrinsics via `<emmintrin.h>` in code that is allowed to include
   it (hosted tests can; freestanding core code should use plain C that the
   compiler auto-vectorizes OR guarded `#ifdef __SSE2__` intrinsics).
5. **Real working level only** — no mockups, no stubs that pretend to work,
   no "foundation for future work". If you write it, it must actually
   process real bytes correctly (proven by tests).
6. **Everything is tested** — every exported function has tests in
   `userspace/desktop/tests/test_<module>.c`, registered in `test_main.c`.

### Where the browser currently stands (completed, all green)

- **S1 (`zjs`)** — JavaScript engine (interpreter): parser, bytecode VM,
  objects, closures, GC-free arena semantics. `zjs.h/.c`, `zjs_vm.c`.
- **S2 (`zjs_jit`)** — baseline JIT compiler for the VM (x86-64 emitter).
- **S3 (`zwasm`)** — WebAssembly engine (AOT-ish compile + run).
- **Sprint 4 partial (`zdemux`)** — MP4 (ISO-BMFF) + WebM/Matroska demuxer:
  `zdemux.h/.c` reads tracks/samples from MP4/WebM containers (H.264/AAC/VP8/
  VP9/Opus codecs recognized). Media decode pipeline is next (H.264 decoder
  `zavc` is in progress in-tree — you may ignore it; it is not your scope).
- Phase-1 browser modules exist: `webhttp`, `webcache`, `webdom`, `weblayout`,
  `webpolicy`, `webengine`, `browser.c`, `url.c`, `nav.c`, `downloads.c` —
  these give you integration points (see §8).

**Your scope is ONLY S5** = Network + Graphics as described below. Media
decoders (H.264/AAC/VP8/9/Opus) are being built by someone else — do not
touch `zavc.c`/`zaac.c`/`zvpx.c`/`zopus.c`/`zeme.c`/`zwebcodecs.c`/
`zmediasource.c`.

---

## 3. REPO CONVENTIONS (follow EXACTLY; this is where new code usually breaks)

### 3.1 File layout

```
userspace/desktop/include/zeroos/desktop/zNEW.h      # public API header
userspace/desktop/src/zNEW.c                         # implementation
userspace/desktop/tests/test_zNEW.c                  # tests
userspace/desktop/tests/test_main.c                  # register suite here
```

Naming: prefix everything `z` + short name: `ztls`, `zx509`, `zhttp2`, `zquic`,
`zdoh`, `zwebgl2`, `zwgsl`, `zwebgpu`. Internal `static` helpers have short
plain names (`parse_rec`, `mc_luma` style). Exported functions:
`z<module>_<verb>` e.g. `ztls_handshake`, `zhttp2_submit_get`.

### 3.2 Error handling

`common.h` defines the error enum. Return `0` on success or `-ZD_Exxx` on
failure. NEVER return raw positive errors, never set errno, never abort.

```
ZD_EINVAL=1  bad args/format        ZD_ENOENT=2  missing state
ZD_ESTATE=3  wrong state machine    ZD_EOVERFLOW=4  buffer/pool too small
... (read common.h for the full list)
```

Tests assert errors with `ZD_CHECK_ERR(expr, err)` which expects `-(err)`.

### 3.3 Test harness (READ test_harness.h BEFORE writing tests)

- `ZD_CHECK(expr)` — ONE argument only (do NOT pass a label string!).
- `ZD_CHECK_ERR(expr, err)` — expects `-(err)`.
- `ZD_EQ(a, b)`, `ZD_NE(a, b)`, `ZD_OK(expr)`.
- Each module defines `void zd_test_<module>_suite(void)` which sets
  `zd_test_current = "<module>"` and runs its cases (use the `ZD_RUN(fn)`
  macro per case: it prints `  RUN  fn` and runs it).
- Register in `test_main.c`: add `void zd_test_<module>_suite(void);` to the
  extern block AND a call in `main()` in the same order as the others.
- All tests must be **deterministic**, **bounded** (no infinite loops on bad
  input — every parser has a hard iteration cap), and **fail-closed** (bad
  bytes → error return, never crash, never read OOB).
- When you write a parser, tests MUST include: empty input, 1-byte input,
  truncated input mid-field, huge declared lengths (e.g. `0xffffffff`),
  invalid enum values, and one full valid golden example (byte array in the
  test file, with the bytes justified in comments referencing the spec).

### 3.4 The Makefile gate

`make desktop-check` does ALL of this and must exit 0 with `failures=0`:
1. compiles every `userspace/desktop/src/*.c` **hosted** AND **freestanding**
   (`-ffreestanding -fno-builtin -m64`) per-file with
   `-std=c11 -Wall -Wextra -Werror -O2 -Iuserspace/include
   -Iuserspace/desktop/include -Ikernel`;
2. links all `src/*.c` + `tests/*.c` + `kernel/crypto.c` → `build/desktop-tests`
   and runs it.

Your code must pass **both** modes. Freestanding means: no libc headers except
`<stdint.h>/<stddef.h>/<stdarg.h>/<stdatomic.h>` style freestanding headers,
no libc functions. (Hosted build uses the same source; if you need memcpy etc.
use `zd_memcpy`/`zd_memset`/`zd_memcmp` from `common.h` — both modes have them.)

Also required before every commit (the full battery):
```
make desktop-check                  # must say RESULT: PASS
make hardware-core-test             # 22/0 expected
bash tools/stage7_gpu_media_browser_apps_cert.sh   # must PASS
```
The cert script greps for marker strings (see `required_patterns` near the
top of the script) and runs `build/{display,audio,input}-core-test`. At sprint
end, ADD marker lines for your new modules to that script (see §9).

### 3.5 Memory budget discipline

Every struct you create: write a comment with its total size. Example:
`/* ~128KB total: 64K ring + 32K window + 32K HPACK tables */`. If a struct
would exceed ~2MB, rethink (fixed pools of stream state must be bounded:
e.g. `ZHTTP2_MAX_STREAMS 32`, `ZQUIC_MAX_STREAMS 64`).

### 3.6 Byte-level parsing discipline (this bites everyone)

- All multibyte integers on the wire are **network byte order** (big-endian).
  Use small helpers (`rd16/rd32/rd64`, `wr16/wr32`) defined in each parser or
  a shared `zbytes.h` if you add one.
- Every parser loop MUST have a bound: `while (p < end && guard++ < MAX)`.
- Never trust lengths from the wire: check `declared <= (end - p)` before
  advancing.
- Bit-readers: define one per module (like `struct zbits` in `zavc.c` if you
  see it) with explicit `err` flag; never read past the end.

### 3.7 Python patching gotchas (if you use scripts to edit files)

- `str.replace` silently does NOTHING on mismatch → `assert old in src`
  before every replace, then write the file immediately after each fix.
- Bash commands are capped at 64,000 chars → split big file writes into
  `cat >> file <<'EOF'` chunks.
- A python script that asserts mid-loop aborts BEFORE the final
  `open(p,'w')` → per-fix asserts + immediate write.

---

## 4. S5 MODULE 1 — `ztls`: TLS 1.2 + TLS 1.3 CLIENT LIBRARY

**Role: R2 (Security) primary, R1 for API, R5 for test vectors.**

### 4.1 Scope (what to build)

A TLS **client** (browser side) supporting:
- TLS 1.3 (RFC 8446) — MUST work against real servers (openssl s_server,
  google.com) in hosted tests.
- TLS 1.2 (RFC 5246 + RFC 5288/5289/7905) — client-only, for servers that
  don't do 1.3.
- Cipher suites (TLS 1.3): `TLS_AES_128_GCM_SHA256` (mandatory),
  `TLS_CHACHA20_POLY1305_SHA256` (use `kernel/crypto.c` ChaCha20/Poly1305!),
  `TLS_AES_256_GCM_SHA384` (optional if time is short).
- Cipher suites (TLS 1.2): `TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256` (mandatory),
  `TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256` (if RSA parse done, ECDSA is the
  same shape), `TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305` (optional).
- Key exchange: X25519 (mandatory, RFC 7748) + `secp256r1`/P-256 (optional
  stretch). X25519 only is acceptable for v1 if you advertise only
  `supported_groups = x25519` (many servers accept it; document the limit).
- Signature algorithms: `rsa_pss_rsae_sha256` (TLS 1.3), `rsa_pkcs1_sha256`
  (TLS 1.2 + 1.3 optional), `ecdsa_secp256r1_sha256` (optional).
- Features: SNI, ALPN (`h2`, `http/1.1`; later `h3`), session tickets (store/
  resume), renegotiation-safe (reject renegotiation in 1.2), record
  fragmentation, alert handling, close_notify.
- NOT in scope: TLS server, DTLS, client certificates, 0-RTT (but leave the
  API hook), post-handshake auth.

### 4.2 Crypto primitives you must implement (in `ztls_crypto.c` or split)

`kernel/crypto.c` provides ChaCha20, Poly1305, and an AEAD wrapper ONLY. It
has **NO AES** (known limitation). So implement:

1. **AES-128/256 block cipher** (`zaes.c`): key expansion + encrypt+decrypt.
   Use the classic T-table implementation (4KB tables) OR a small constant-time
   bitsliced variant — T-tables are fine for this project, BUT note in a
   comment that table lookups are cache-timing-prone and mark the function
   `/* not constant-time: acceptable for v1 */`. AES-NI is optional behind
   `#ifdef __AES__` (G560 has it) but MUST have the plain-C fallback.
2. **AES-GCM** (`zaes_gcm.c`): GHASH (4-bit or 8-bit table, do it simply:
   16×16 byte table = 256B, per-key), J0 construction, AAD + ciphertext
   auth, 16-byte tag. Test vectors: AES-GCM spec (NIST) — 2 known-answer
   tests minimum.
3. **SHA-256 + SHA-384 + HMAC** (`zsha.c`): standard implementations. Test
   vectors: RFC 4231 (HMAC), NIST CAVP short vectors for SHA.
4. **HKDF** (RFC 5869): extract+expand on top of HMAC. Vectors: RFC 5869.
5. **X25519** (`zx25519.c`): RFC 7748 field arithmetic mod 2^255-19 using
   64-bit limbs (uint64_t[5] or [4]), Montgomery ladder (constant-ish
   structure), clamping, and the all-zero-output check (reject). Vectors:
   RFC 7748 §6.1.
6. **RSA verify** (`zrsa.c`): PKCS#1 v1.5 (`rsa_pkcs1_sha256`) AND PSS
   (`rsa_pss_rsae_sha256`). NO RSA private-key ops needed (client only
   verifies). Modexp with square-and-multiply on 2048/4096-bit numbers =
   implement bignum modexp (fixed buffers: `uint32_t[128]` enough for 4096).
   Vectors: RFC 8017 style known answers; verify against a real cert in an
   integration test.
7. **ECDSA verify P-256** (optional, only if you advertise ecdsa sigalgs).

### 4.3 TLS 1.3 record + handshake state machine (RFC 8446)

Follow the RFC section numbers below — they are precise:

- Record layer (§5.1): `struct ztls_record` — header `0x16`/`0x17`/`0x15`,
  legacy version `0x0303`, length ≤ 2^14+256. Inner plaintext =
  content_type || zeros (padding). Build a `ztls_rec_send/rec_recv` pair.
- Handshake messages (§4): ClientHello (§4.1.2 — build all required
  extensions: server_name, supported_versions, supported_groups,
  signature_algorithms, key_share (x25519), psk_key_exchange_modes if
  resuming, early_data NOT), ServerHello parse, EncryptedExtensions,
  Certificate (§4.4.2 — DER list), CertificateVerify (§4.4.3 — the
  `0x20 * 64 || context_string || 0x00 || TBS` signed content!), Finished
  (§4.4.4 — HMAC over transcript).
- Key schedule (§7.1): HKDF-Extract/Expand-Label with the exact label prefix
  `"tls13 "` — implement `hkdf_expand_label(secret, label, context, len)`
  exactly per §7.1. Derive handshake secrets (early/handshake/master),
  `c_ap_traffic`, `s_ap_traffic`, `traffic keys`, `resumption_master`.
  Write the key schedule as ONE function `ztls_ks_*` mirroring the RFC figure;
  comment each line with the RFC formula.
- Transcript hash: running SHA-256/384 over handshake messages (including
  headers). Keep `struct ztls_transcript`.
- Certificate verification (§4.4.3 + §6): the CertificateVerify signature is
  over the transcript — different content for ECDSA vs RSA as the RFC says.
- Alerts: map every failure to a proper alert record (`decode_error`,
  `handshake_failure`, `certificate_unknown`, ...) and return the right
  `-ZD_E*`.
- Finished verification: constant-time compare (`zd_memcmp` is NOT
  constant-time — write `ct_memcmp` that ORs all byte diffs).

### 4.4 TLS 1.2 subset (RFC 5246)

- ClientHello with version `0x0303`, cipher suites, extensions (elliptic
  curves, ec_point_formats, signature_algorithms, renegotiation_info empty).
- ServerHello + Certificate + ServerKeyExchange (ECDHE params + signature) +
  ServerHelloDone. ClientKeyExchange (ECDHE public), ChangeCipherSpec,
  Finished (PRF = TLS1.2 PRF with P_SHA256 — implement `tls12_prf`).
- Record protection: AES-128-GCM with explicit 8-byte nonce (RFC 5288).
- Reject renegotiation requests (send `no_renegotiation` alert) — simplest
  safe behavior.

### 4.5 API (`ztls.h`)

```c
struct ztls_cfg {                 /* caller-owned config */
    const char *sni;              /* host name */
    const char *alpn;             /* e.g. "h2" or "http/1.1,h2" */
    const uint8_t *ca_pool;       /* concatenated DER certs */
    uint32_t ca_pool_len;
    uint8_t want_tls13_only;      /* 1 = fail if server picks 1.2 */
};

struct ztls_conn { /* ~64KB: keys, record buffers, transcript, bignum scratch */ };

int ztls_init(struct ztls_conn *c, const struct ztls_cfg *cfg);
int ztls_connect(struct ztls_conn *c);      /* runs handshake over zio */
int ztls_write(struct ztls_conn *c, const uint8_t *buf, uint32_t n, uint32_t *sent);
int ztls_read(struct ztls_conn *c, uint8_t *buf, uint32_t cap, uint32_t *got);
int ztls_close(struct ztls_conn *c);        /* close_notify */
```

**I/O abstraction (IMPORTANT):** the library must NOT call sockets directly.
Define `struct ztls_io { int (*send)(void *h, const uint8_t*, uint32_t);
int (*recv)(void *h, uint8_t*, uint32_t); void *h; }` and pass it in cfg.
Hosted tests use a real socket or a memory pipe; the OS later binds it to
`webhttp`. This keeps everything testable in-process.

### 4.6 Tests (`test_ztls.c`)

1. Known-answer tests for every crypto primitive (AES-GCM 2 vectors, SHA
   vectors, HMAC RFC 4231 cases 1-2, HKDF RFC 5869 case 1-2, X25519 RFC 7748
   §5.2 vectors, RSA verify against a fixed cert/CSR vector).
2. Handshake state machine tests with **recorded handshakes**: store a
   captured ClientHello/ServerHello/... byte sequence in the test (you can
   capture one from `openssl s_server` in the hosted environment and paste
   the bytes) and replay through the parser. If capturing is impossible in
   the execution environment, construct minimal synthetic handshakes with a
   tiny "test server" implemented IN THE TEST FILE (the test acts as server
   using the same crypto — that's allowed and self-contained).
3. Negative tests: truncated records, wrong tags (must fail with
   `bad_record_mac`), huge lengths, wrong version, duplicate extensions.
4. Interop smoke test (hosted only, behind `#ifdef` or a runtime check):
   connect to `https://example.com` if network is available; skip gracefully
   if not. (The sandbox may not have network — make the test SKIP not FAIL.)

### 4.7 Performance / size

Handshake bignum ops: X25519 ladder ~ 10-20ms is fine on G560. AES-GCM record
throughput target: ≥ 100MB/s with SSE2 (`__m128i` T-table or GCM without
PCLMUL — GHASH tables are fine). Record buffering: exactly 2 × 17KB buffers.

---

## 5. S5 MODULE 2 — `zx509` + `zct` + `zocsp` + `zcrlite`: CERTIFICATES

**Role: R2. Test against real DER certs (paste base64 into tests).**

### 5.1 `zx509` — X.509 certificate parsing + chain validation

Parse DER (ASN.1 subset: SEQUENCE/SET/INTEGER/OCTET STRING/OID/BIT STRING/
UTCTime/GeneralizedTime/NULL/context tags). You need a minimal `der_tlv`
reader with strict bounds checking (this is the #1 source of parser CVEs in
real browsers — every TLV length is checked against the remaining buffer).

Parse per RFC 5280:
- TBSCertificate: version, serial, signature alg, issuer (RDN list — keep
  raw DER + extracted CN/O strings), validity (UTCTime `YYMMDDHHMMSSZ`),
  subject, SPKI (RSA: modulus+exponent; EC: curve OID + point), extensions:
  - BasicConstraints (CA flag, pathLen) — enforce in chain builder.
  - KeyUsage + ExtendedKeyUsage — enforce for serverAuth.
  - SubjectAltName (dNSName + iPAddress) — THIS drives hostname matching.
  - AuthorityKeyIdentifier / SubjectKeyIdentifier (for chain linking).
  - CertificatePolicies (store OIDs for EV later — just parse).
  - SignedCertificateTimestamps (§9.1.2 of RFC 6962 — OCTET STRING list;
    parse here and hand to `zct`).
- Signature verification: hash TBS with SHA-256, verify with `zrsa` (or ECDSA).

Chain building (top-down from leaf):
- Build path to a root in `ca_pool` (match AKI/SKI or issuer/subject DER).
- Verify each signature, validity window (against a caller-supplied
  `now_unix` — no system clock calls; testability!), BasicConstraints,
  KeyUsage. Reject if chain > 4 deep or any CA lacks CA:TRUE.
- Hostname matching: exact + single-label wildcard `*.example.com` (RFC 6125
  rules: wildcard only leftmost label). CN matching ONLY if no SAN (legacy).

API:
```c
struct zx509_cert { /* parsed fields; keep raw DER pointer + len for verify */
    const uint8_t *der; uint32_t der_len;
    /* ... issuer/subject raw, spki, not_before/not_after, san list ... */
};
int zx509_parse(struct zx509_cert *out, const uint8_t *der, uint32_t len);
int zx509_verify_chain(const struct zx509_cert *chain, uint32_t n,
                       const uint8_t *ca_pool, uint32_t ca_len,
                       uint32_t now_unix, const char *hostname);
```

### 5.2 `zct` — Certificate Transparency (RFC 6962)

- Parse SCTs (SignedCertificate Timestamps) from: (a) the cert extension,
  (b) the TLS `signed_certificate_timestamp` extension. Structure:
  version(1) + logid(32) + timestamp(8) + extensions(2) + signature(2+len).
- Verify the SCT signature over `0x00 || 0x00 || timestamp || ...` per
  RFC 6962 §3.2 against an embedded log public key list
  (`struct zct_log { const char *name; const uint8_t *spki_der; uint32_t len; }`
  static array — hardcode 2-3 real Google/Cloudflare log keys as byte arrays).
- Policy: `zct_check()` returns OK if ≥1 SCT verifies and timestamp is sane.
  (Full gossip/monitoring is out of scope.)

### 5.3 `zocsp` — OCSP (RFC 6960) — parse + check, no full protocol client

- Parse an OCSP response (BasicOCSPResponse → SingleResponses): certID
  (hash of issuer name/key + serial), certStatus (good/revoked/unknown),
  thisUpdate/nextUpdate. Verify responder signature (same `zrsa`) and
  delegated responder rules (id-pkix-ocsp-basic + EKU id-kp-OCSPSigning).
- API: `zocsp_check(resp_der, len, chain, now_unix)` → REVOKED/GOOD/UNKNOWN.
- The actual OCSP *request* over HTTP comes from `webhttp` — you just provide
  `zocsp_build_request(issuer, serial, out, cap)` (RFC 6960 request DER) and
  `zocsp_check` for the response.

### 5.4 `zcrlite` — CRLite (compressed revocation, Mozilla-style)

Implement the *filter format* used by CRLite (RFC 9162-style cascading bloom
filters shipped as `filter` files): levels of bloom filter buckets; a cert is
"not revoked" if it misses in ALL levels; "revoked" if it hits every level.
- `zcrlite_init(filter_bytes, len)` → parse header (magic, levels, hashes).
- `zcrlite_check(sha256_of_cert)` → 0 = not in filter (not revoked), 1 =
  possibly revoked. False-positive rate documented in a comment (~2^-14).
- ALSO provide a plain CRL parser fallback (`zcrl_parse_crl` — DER list of
  revoked serials) since CRLite filters may not be at hand.
- Note in the header: no network fetching here — the browser downloads
  filters/CRLs via `webhttp` and passes bytes in.

### 5.5 Tests

- Paste one real leaf + intermediate (e.g. Let's Encrypt) DER as base64
  arrays in the test; verify chain to an ISRG root array; hostname match
  cases (exact, wildcard ok, wildcard bad `*.example.com` vs `a.b.example.com`
  must FAIL, SAN precedence over CN).
- DER fuzz cases: truncated SEQUENCE, length 0x84 with impossible size,
  negative serial, UTCTime without Z, 3 deep chain with broken middle sig.
- SCT parse from a real cert extension blob (paste bytes). OCSP: parse one
  real response blob if available, else hand-build a minimal good/revoked one.
- CRLite: build a tiny filter in the test (construct the bloom bytes for 3
  certs, check membership of each + 2 non-members).

---

## 6. S5 MODULE 3 — `zhttp2`: HTTP/2 + HPACK (RFC 7540/7541)

**Role: R3 primary.**

### 6.1 What to build

A full HTTP/2 client core over `ztls` (ALPN `h2`):

- Connection preface: `PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n` + SETTINGS frame.
- Frame layer (RFC 7540 §4): DATA, HEADERS, PRIORITY, RST_STREAM, SETTINGS,
  PUSH_PROMISE (accept+ignore or reject), PING, GOAWAY, WINDOW_UPDATE,
  CONTINUATION. Every frame: 9-byte header, length ≤ 16384 (our
  `ZHTTP2_MAX_FRAME 16384`), strict type/flags/stream-id validation.
- HPACK (RFC 7541) encoder AND decoder:
  - Static table (Appendix A) — the full 61 entries, exact.
  - Dynamic table with size accounting (§4.1) + `SETTINGS_HEADER_TABLE_SIZE`
    and dynamic table size updates (§4.3).
  - Integer encoding N-bit prefix (§5.1), string literals with/without
    Huffman.
  - **Huffman table** (Appendix B — all 257 codes). Implement as a canonical
    decode table (fast) + encode table. This is pure transcription work:
    generate the tables with a python script from the RFC bit strings and
    paste the C arrays; add a test that round-trips every byte 0..255 plus
    the RFC's example encodings (C.2 examples — the RFC gives exact bytes!).
  - Decoding must be hardened: huffman padding must be EOS-padded (>= 7
    ones), never crash on bad codes, dynamic table index OOB → error.
- Streams (§5): state machine idle→open→half-closed→closed; per-stream send
  + recv windows (default 65535), connection-level windows, WINDOW_UPDATE
  accounting (flow control: respect both!), max concurrent streams from peer
  SETTINGS, stream ID exhaustion → GOAWAY.
- Requests: `zhttp2_request(cfg, path, host, method, headers, body)` →
  response headers + body callback (DATA frames, with flow-control
  WINDOW_UPDATEs sent as buffers drain — for the browser, auto-update).
- Server push: send `RST_STREAM(refused_stream)` on PUSH_PROMISE (v1 policy;
  comment it).
- GOAWAY + graceful shutdown, PING keepalive (answer pings, optional sending).

### 6.2 API sketch

```c
struct zhttp2_conn;   /* ~256KB: 32 streams x (2KB hdr bufs) + 64KB windows */
int zhttp2_open(struct zhttp2_conn *c, struct ztls_conn *tls);
int zhttp2_submit(struct zhttp2_conn *c, const struct zhttp2_req *req,
                  uint32_t *stream_id);
int zhttp2_pump(struct zhttp2_conn *c);   /* read/parse/dispatch loop */
int zhttp2_get_response(struct zhttp2_conn *c, uint32_t stream_id,
                        struct zhttp2_resp *out);
```

### 6.3 Tests

- RFC 7541 Appendix C examples are GOLDEN VECTORS — test every one (C.1
  literal, C.2 Huffman, C.3 request sequence, C.4 with huffman).
- HPACK fuzz: truncated index, huffman with invalid padding (must error),
  dynamic table size update > SETTINGS limit (must error).
- Frame tests: bad length, wrong stream id parity (client odd/even rules),
  CONTINUATION flood (guard: max 4 CONTINUATIONs then error), WINDOW_UPDATE
  overflow (must error with FLOW_CONTROL_ERROR semantics).
- End-to-end: a tiny in-test "h2 server" (reads our frames, answers with
  headers+data) — same pattern as ztls tests.

---

## 7. S5 MODULE 4 — `zquic` + `zhttp3`: QUIC v1 + HTTP/3

**Role: R3 + R2 (crypto handshake). This is the biggest module — budget
time accordingly.**

### 7.1 QUIC core (RFC 9000 + 9001 + 9002)

Implement QUIC v1 (`0x00000001`):

- **Packets** (RFC 9000 §17): Initial (long header), 0-RTT (parse-only),
  Handshake, Retry (accept), Version Negotiation (reject unsupported), 1-RTT
  (short header). Long header: version, DCID/SCID lengths+values, token,
  length (variable-length integer!), packet number (1-4 bytes, protected).
- **Variable-length integers** (§16): 2/4/8-byte forms — one helper, tested.
- **Frames** (§12-19): PADDING, PING, ACK (with ranges + ECN counts), CRYPTO,
  STREAM (with off/fin/len), RESET_STREAM, STOP_SENDING, NEW_CONNECTION_ID,
  RETIRE_CONNECTION_ID, PATH_CHALLENGE/RESPONSE (respond only), CLOSE
  (CONNECTION/STREAM), HANDSHAKE_DONE, DATAGRAM (ignore). Unknown frames →
  FRAME_ENCODING_ERROR.
- **Packet protection** (RFC 9001): initial secrets from DCID via HKDF
  (§5.2 — the exact salt `38762cf7f55934b34d179ae6a4c80cadccbb7f0a` for v1),
  header protection (AES-128-ECB sample — reuse your AES!), AEAD nonce =
  packet number XOR IV. Key update support (§6) optional v1 but leave hook.
  Handshake carries the TLS 1.3 messages in CRYPTO frames — **reuse ztls**:
  factor ztls so the handshake messages can run over "CRYPTO stream" instead
  of TCP records (abstract the record layer with `ztls_io`; QUIC feeds
  crypto bytes in/out). This is the trickiest integration: TLS1.3 handshake
  logic is the same, only transport differs. Keep ztls handshake state
  machine transport-agnostic.
- **Loss recovery** (RFC 9002): packet number spaces (Initial/Handshake/App),
  sent-packet ring (fixed pool `ZQUIC_SENT_PKTS 256`), RTT estimator (min/
  smoothed/variance), PTO timers, ACK processing with largest_acked ranges,
  declaring loss (time threshold 9/8 * max(latest, smoothed_rtt)), congestion
  control: NewReno (§B.1 of RFC 9002 — implement exactly; CUBIC optional).
- **Streams** (RFC 9000 §2-3): bidirectional + unidirectional, stream state
  machine (idle/open/half-closed/reset), send+recv flow control (MAX_DATA,
  MAX_STREAM_DATA, MAX_STREAMS), reassembly of out-of-order STREAM data into
  a fixed ring (`ZQUIC_STREAM_BUF 64KB` × 64 streams is 4MB — too big! Use
  `ZQUIC_STREAM_BUF 32KB` × 32 = 1MB, document).
- **Connection IDs + migration**: parse NEW_CONNECTION_ID, respond to
  PATH_CHALLENGE with PATH_RESPONSE; no active migration needed.

### 7.2 HTTP/3 (RFC 9114) + QPACK (RFC 9204) minimal

- Control stream (unidirectional type 0x00), QPACK encoder/decoder streams
  (0x02/0x03 — create but can be minimal), request streams (bidi).
- Frame layer: DATA, HEADERS, SETTINGS, GOAWAY. Settings identifier
  `QPACK_MAX_TABLE_CAPACITY = 0` (v1: **static-only QPACK** — no dynamic
  table; encode/decode with the static table + literal names; this is legal
  and dramatically simpler; leave TODO for dynamic).
- Request: pseudo-headers `:method/:scheme/:authority/:path`, header block =
  QPACK-encoded. Response parse into `struct zhttp3_resp`.
- Over ALPN `h3`. The ztls QUIC integration advertises `h3`.

### 7.3 `zdoh` — DNS over HTTPS (RFC 8484)

- `zdoh_build_query(name, type, out, cap)` — DNS wire message (RFC 1035:
  header + QNAME labels + QTYPE/QCLASS). Compression not needed in queries.
- `zdoh_parse_response(buf, len, answers[], max)` — parse A/AAAA/CNAME/HTTPS
  records with strict bounds (label loop guard, pointer loop guard: visited
  bitmap!).
- The HTTPS fetch of the DoH endpoint (`application/dns-message` POST/GET)
  uses `zhttp2`/`zhttp1` from `webhttp` — you implement wire format only.

### 7.4 Tests

- Varint: boundaries 0x3f/0x40/0x3fff/0x4000/0x3fffffff.
- Initial packet: construct one with the RFC 9001 Appendix A test vector
  (the famous `8394c8f0...` Initial sample — use it! it's a known-answer test
  for header protection + AEAD).
- ACK range encode/decode round-trip with fuzz; loss timer unit tests with a
  fake clock (inject `now_ms` — NEVER call a clock directly; take time as
  parameter for testability).
- Stream reassembly: out-of-order, overlapping, gaps, FIN before data, and
  flow-control violations.
- QPACK static-only round-trip of a sample request (RFC 9114 §4.3 examples).
- DoH: query for `example.com A` bytes against a golden array; response parse
  of a real captured answer.

---

## 8. S5 MODULE 5 — `zwebgl2` + `zwgsl`: WEBGL2 (OpenGL ES 3.0) SOFTWARE RASTER

**Role: R4 primary. This must hit 1080p60 for typical web content.**

### 8.1 Scope

A software implementation of the WebGL2 API surface that the browser's
canvas needs (see `docs/zbrowser.md` for the exact canvas contract). Real
rasterization, real GLSL ES 3.00 shader execution — no faking.

**API surface (implement these entry points for real):**
context creation (`webgl2` attributes: alpha/depth/stencil/antialias/
preserveDrawingBuffer), `viewport`, `scissor`, `clear`(+color/depth/stencil
buffers), `enable/disable` (BLEND, DEPTH_TEST, CULL_FACE, SCISSOR_TEST,
STENCIL_TEST), `blendFunc/blendFuncSeparate/blendEquation`, `depthFunc/
depthMask`, `cullFace/frontFace`, `createBuffer/bindBuffer/bufferData/
bufferSubData`, `createVertexArray/bindVertexArray/vertexAttribPointer/
enableVertexAttribArray`, `createProgram/shaderSource/compileShader/
attachShader/linkProgram/getProgramParameter/getShaderParameter/
getAttribLocation/getUniformLocation/uniform*`, `createTexture/bindTexture/
texImage2D/texParameteri/generateMipmap`, `createFramebuffer/bindFramebuffer/
framebufferTexture2D`, `drawArrays/drawElements`, `readPixels`, `getError`,
`finish/flush` (trivial), `getParameter` (common pnames).

Buffers/textures/programs come from **fixed pools**:
`ZGL_MAX_TEXTURES 64`, `ZGL_MAX_BUFS 128`, `ZGL_MAX_PROGS 16`, texture RAM
budget e.g. 64MB total (`ZGL_TEX_MEM (64<<20)`), typed as one big static
arena with a free-list. Exceeding pool → `GL_OUT_OF_MEMORY` behavior (error
flag + null object) — WebGL semantics, never crash.

### 8.2 `zwgsl` — GLSL ES 3.00 compiler (subset) + shader executor

- Lexer/parser for the ES 3.00 subset used by real web content:
  - Types: `float`, `vec2/3/4`, `mat2/3/4`, `int`, `ivec*`, `bool`, `bvec*`,
    `sampler2D`. Precision qualifiers (`highp/mediump/lowp`) — parse, map all
    to highp (document).
  - Storage: `attribute`-equivalent `in` (vertex), `varying`-equivalent
    `out`/`in`, `uniform`, `const`.
  - Statements: declarations, assignment, `if/else`, `for`, `while`,
    `return`, `break`, `continue`, blocks.
  - Expressions: arithmetic `+ - * / %`, comparison, logical `&& || !`,
    ternary, swizzles (`v.xyzw`, writeable), constructors
    (`vec3(1.0, v.xy)`, `mat4(...)`), indexing matrices/vectors,
    function calls (user functions + builtins).
  - Builtins to implement (as IR ops): `radians degrees sin cos tan asin
    acos atan pow exp log exp2 log2 sqrt inversesqrt abs sign floor ceil
    fract mod min max clamp mix step smoothstep length distance dot cross
    normalize reflect refract texture(texture,uv) texture(texture,uv,bias)`.
- Architecture: AST → SSA-ish typed IR (a linear bytecode, e.g. 3-address
  with virtual regs, fixed pool `ZGSL_IR_OPS 8192`) → executor. Two
  execution modes from the SAME IR:
  1. **interpreter** (per-vertex/per-fragment VM — always correct path),
  2. **SSE2 kernel generators** for the common fragment pattern: the raster
     inner loop evaluates the IR over 4 pixels at once where possible
     (vec4 = `__m128i`/`__m128` mapping for float ops) — or, simpler v1:
     build the fragment shader IR into a straight-line C-compiled-equivalent
     interpreter loop with SSE2 in the float primitives. Measure; if the
     interpreter can't hit 1080p60 for the target benchmark (see §10), then
     implement the 4-wide SIMD executor. Comment the budget math.
  3. Linking: attribute locations, uniform packing (uniform block-style flat
     array `float uniforms[256]`), varying packing (max 16 vec4).

### 8.3 Rasterizer pipeline (in `zwebgl2.c` / `zgl_rast.c`)

- Vertex fetch (indexed/non-indexed, byte/int/float attribs, strides) →
  vertex shader → clip (homogeneous; near-plane only for v1 + guard-band
  huge coordinates) → viewport transform → triangle setup (edge functions,
  fixed-point 28.8 or float), **top-left fill rule** (important!), scissor,
  depth test (func + write mask), blending (all standard factors), stencil
  (basic ops), 1-pixel-wide line (optional) and point raster.
- Fragment shader runs per-pixel (interpreter) with interpolated varyings
  (perspective-correct — required).
- Textures: RGBA8 + RGBA32F(optional) + LINEAR/NEAREST + CLAMP/REPEAT wrap,
  mipmap chain generation (box filter), `texture()` with derivatives for mip
  selection — v1 can use LOD 0 only + bias ignore if documented, but mipmaps
  must WORK via `textureLod` at minimum.
- FBO: color texture attachment + depth renderbuffer; `readPixels`.
- Clear + viewport/scissor rectangles.
- Output: a canvas framebuffer `uint8_t rgba[1920*1080*4]` in fixed pool
  (that's 8MB — one canvas; document).

### 8.4 Tests

- Shader compiler: golden IR/execution tests — a tiny `run_shader(src,
  in_vars, out_vars)` helper in tests; 15+ shaders covering every builtin;
  syntax-error cases must fail cleanly.
- Raster golden tests: draw a red triangle over blue clear → readPixels and
  verify exact edge pixels (top-left rule!), a textured quad (checkerboard
  texture, NEAREST), a depth-tested pair, a blended pair (src-alpha), scissor
  clipping. Keep expected images as compact byte checks (not full images —
  sample specific pixels + counts).
- Vertex shader with a mat4 transform: project a known cube corner to known
  pixel coords (compute expected in the test comments).
- Pool exhaustion tests: create 65th texture → error path, no crash.

### 8.5 Performance target (make this concrete)

Benchmark (add `bench_zwebgl` to the bench harness or a standalone
`build/bench` case): 1080p fullscreen textured quad + 50k-triangle model at
1920×1080. Targets on G560-class: fill ≥ 300Mpixel/s for trivial fragment
(≈ 16ms for 2 full frames at 1080p → 60fps headroom), vertex ≥ 5M verts/s.
If interpreter-only misses this, SIMD executor is REQUIRED (that is why the
IR is 4-wide friendly). Measure and print MB/s in the bench.

---

## 9. S5 MODULE 6 — `zwebgpu` + `zgpu_proc`: WEBGPU + WGSL + HYBRID GPU PROCESS

**Role: R4 + R1 (process/IPC architecture).**

### 9.1 What "hybrid GPU process" means here

Browser security model: GPU work runs in a **separate process** with a
restricted shared-memory interface (like Chromium's GPU process), so a
malicious shader can't read browser memory. You build:

1. `zgpu_proc.c` — the **GPU side**: a render service that accepts command
   buffers over an IPC channel and executes them on the software renderer
   (reusing `zwebgl2`'s raster core behind a WebGPU-shaped abstraction).
2. `zgpu_ipc.h` — the **protocol**: fixed-size command buffers in shared
   memory rings (`struct zgpu_chan { ring of 64 x 256KB command buffers }`),
   request/response doorbells via a 64-byte mailbox. Everything is
   length-prefixed TLV commands (`ZGPU_CMD_CREATE_BUF`, `..._MAP_WRITE`,
   `..._SET_PIPELINE`, `..._DRAW`, `..._PRESENT`, ...). Bounds-checked on
   both ends.
3. In hosted tests, the "process" is simulated by running the GPU side on
   the same address space with the channel abstraction (two struct handles).
   The real fork()/exec() wiring is OS-level (S6) — your job is the
   protocol + service, such that swapping in a real process boundary later
   is mechanical. Document exactly which struct becomes the process entry.

### 9.2 WebGPU API subset (`zwebgpu.h`)

Implement requestAdapter/requestDevice (single software adapter),
createBuffer (mapped-at-creation + mapAsync with fixed pool),
createTexture (rgba8unorm, 2d), createSampler, createShaderModule,
createRenderPipeline (vertex+fragment state), beginRenderPass (color
attachments + load/store ops, clear), setPipeline/setVertexBuffer/
setIndexBuffer/draw/drawIndexed, copyTextureToBuffer, queue.writeBuffer/
writeTexture/submit, getCurrentTexture + present (canvas). Errors via the
WebGPU "error scope" model simplified: `zwebgpu_get_error()` returns the
first error string/code (WebGPU semantics: validation errors never crash).

### 9.3 `zwgsl` extension — WGSL (webgpu shading language) subset

WGSL has C-like syntax: `fn`, `var`, `let`, `struct`, `@location/@builtin`
attributes, `vec3<f32>`, `array`, pointer params, `for`, `while`, `if/else`,
operators, swizzles, most of the same builtin math functions as GLSL (the
SAME IR backend can compile both languages — extend the parser, reuse IR!).
Support: vertex+fragment entry points with attributes, uniform/storage
buffers (std140-ish layout rules — implement WGSL's alignment rules exactly:
align of vec3 is 16 etc.), textures/samplers (`texture_2d<f32>`,
`textureSample`). 10+ golden WGSL shader tests.

### 9.4 Tests

- IPC channel: fuzz the TLV decoder (truncated commands, huge lengths,
  unknown opcodes), round-trip every command.
- WebGPU: clear-pass golden pixels, textured draw golden pixels, buffer
  map/write/read round-trip, validation errors (draw without pipeline →
  error, not crash).
- WGSL: compile+run 10 shaders with expected outputs (similar harness to
  zwgsl tests).
- Process-isolation contract test: assert the GPU service never reads a
  pointer from the channel (all references are handles/offsets into shared
  rings — design the API so this is structurally true, and prove it with a
  test that passes bogus offsets → clean error).

---

## 10. INTEGRATION (Role: R6)

1. `webhttp.c` — add fetch scheme selection: `http://` → existing HTTP/1.1,
   `https://` → `ztls` + `zhttp2` (ALPN h2) with HTTP/1.1 fallback inside
   TLS, `h3` upgrade path via `zquic`/`zhttp3` behind a flag
   (`webpolicy` config: `use_http3`). DoH: `url.c`/`webhttp` resolution via
   `zdoh` when the policy enables it (config flag `doh_endpoint`).
2. `browser.c` / canvas: route canvas contexts to `zwebgl2`/`zwebgpu`
   (`getContext("webgl2")`, `getContext("webgpu")`).
3. `tools/stage7_gpu_media_browser_apps_cert.sh`: append marker strings for
   your modules (grep the script's `required_patterns` list to see the
   expected format — add e.g. `zhttp2_hpack_decode`, `ztls13_handshake`
   markers as comments/asserts in your code so the grep passes) and ensure
   it still runs green.
4. `docs/zbrowser_plan.md`: tick off M4/M5 items as they land.

## 11. TESTING + BENCH DISCIPLINE (Role: R5)

- Every RFC with example bytes → golden vector test. No exceptions.
- Every parser gets the 6-case negative battery (§3.3).
- All network state machines take time/clock as PARAMETER (fake clock in
  tests). Never call `time()` in library code.
- Benchmarks: `tls_throughput` (MB/s encrypt+decrypt), `h2_req_per_sec`
  (loopback), `quic_pps` (packets/s encode+decode), `gl_fill`, `gl_tri50k`,
  `wgsl_compile_us`. Keep a `docs/s5_bench.md` with numbers from your runs.
- The full battery before EACH commit:
  ```
  make desktop-check && make hardware-core-test && \
  bash tools/stage7_gpu_media_browser_apps_cert.sh
  ```
  All green or no commit. (If a gate is red because of pre-existing breakage
  NOT caused by you — stop and tell the user; do not "fix" others' modules.)

## 12. PITFALLS FROM EARLIER SPRINTS (do not repeat these)

1. `-Werror=unused-function` kills mid-write builds — write modules in one
   pass per file, or add temporary `(void)fn;` uses while assembling.
2. `str.replace` no-ops silently — assert-then-write (§3.7).
3. Multi-byte bit/byte order: H.264/QUIC/HPACK all differ. QUIC = network
   order; HPACK integers = prefix MSB-first; TLS records = network order.
   Write round-trip tests for each codec BEFORE using it.
4. Static buffers in tests: `static` = zero-init; stack arrays are garbage —
   zero them or the bit-writer ORs into garbage (this bit us).
5. Uninitialized struct pointers in fixed pools: wire up every internal
   pointer at init (memset-to-NULL then dereference = SEGV; a whole evening
   went into this).
6. Spec edge cases that look optional but aren't: TLS 1.3
   `CertificateVerify` content string differs for client/server and
   RSA/ECDSA; HPACK huffman EOS padding rule; QUIC packet-number
   protection sample offset; WebGL top-left fill rule; WGSL vec3 alignment.
7. Ternary/bit-shift precedence: `a >> 1 + b` is `a >> (1+b)` — parenthesize
   aggressively; `-Werror=parentheses` will save you if you don't silence it.
8. Big test file = one segfault hides another — keep each suite's buffers
   `static`, and when debugging, run ONE suite in a standalone harness first.
9. The Makefile compiles EVERYTHING every run — a stray `printf` (freestanding
   violation) fails the whole battery. Use the existing `zd_` helpers only.
10. Never trust a length field; never skip bounds checks "because the
    encoder always writes sane values".

## 13. ORDER OF WORK (follow unless user says otherwise)

1. `ztls` crypto primitives (`zaes`, `zsha`, `zx25519`, `zrsa`) + tests.
2. `ztls` 1.3 handshake + records + tests (RFC 8448-style vectors).
3. `ztls` 1.2 subset + tests.
4. `zx509` + `zct` + `zocsp` + `zcrlite` + tests (they gate HTTPS trust).
5. `zhttp2` + HPACK + tests (big transcription tables — do them via script).
6. `zdoh` (small — fits between big modules).
7. `zquic` + `zhttp3` (largest; keep milestones: packets+protection →
   handshake over ztls → loss recovery+CC → streams → h3+QPACK).
8. `zwgsl` compiler + `zwebgl2` raster (interpreter first, then SSE2).
9. `zwebgpu` + `zwgsl` WGSL + `zgpu_proc` IPC.
10. Integration + cert script markers + docs + final battery.

Milestone commits along the way (one per numbered step) — never a giant
final commit.

## 14. DEFINITION OF DONE (ALL must be true)

- [ ] Every module in §4-§9 exists, real implementations only.
- [ ] `make desktop-check` → `RESULT: PASS` (0 failures), hosted+freestanding.
- [ ] `make hardware-core-test` → 22/0 (or updated count, no failures).
- [ ] `bash tools/stage7_gpu_media_browser_apps_cert.sh` → PASS with your
      new markers present.
- [ ] Golden-vector tests for every RFC example you can extract.
- [ ] Bench numbers recorded in `docs/s5_bench.md` with the target verdicts
      (GL ≥ 300Mpixel/s fill, TLS ≥ 100MB/s, QUIC ≥ 20k pps encode+decode).
- [ ] `docs/zbrowser_plan.md` M4/M5 marked complete with notes.
- [ ] No scope changes without asking the user first (MCQ + examples +
      benefits + losses, per the user's standing instruction).

## 15. WHAT NOT TO DO

- Do NOT modify `docs/zbrowser.md` (locked) without user approval.
- Do NOT touch media modules (`zavc/zaac/zvpx/zopus/zeme/zwebcodecs/
  zmediasource`) — another workstream owns them.
- Do NOT add external libraries, submodules, or downloads at build time.
- Do NOT use dynamic allocation or file-backed stores for library state.
- Do NOT commit large binaries (images/, capture blobs) — keep golden
  vectors as small C arrays inline in tests.
- Do NOT switch/create git branches; commit to the branch the user gives you.
- Do NOT ask the user for secrets/tokens/passwords.

---

_Good luck. Work role by role, gate by gate, RFC section by RFC section. Yaad
rakho (§0.1): EK HI CONTINUOUS RUN me poora S5 khatam karo — beech me rukna
nahi, "continue?" nahi poochna. Jab tak sab modules + gates + final commit
na ho, tab tak chalte raho. Sirf scope-level doubt ho tab rukna, aur user se
MCQ pucho with examples._
