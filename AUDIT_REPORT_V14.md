# ZEROOS — Deep Audit Report V14: reachability sweep + crypto/transport fuzz (D-01 … D-54)

Fourteenth pass ("Aur dhundho"): three new angles — (1) **cert-marker reachability sweep** across all stage scripts, (2) **dead-object linkage proof** via `nm` on the linked image, (3) **new fuzz harness** over the crypto and transport layers (never dynamically fuzzed before). Result: **3 new findings (2 LOW · 1 INFO)** and **1.5M green checks**.

**Ledger: 54 findings = 2 HIGH · 6 MEDIUM · 23 LOW · 1 PERF · 22 INFO.**

---

## New findings

### D-52 (LOW): stage6 cert greps two symbols that production code never calls

| | |
|---|---|
| **Where** | `tools/stage6_security_update_recovery_cert.sh` required patterns `net_fw_check_tcp`, `net_fw_check_icmp`; symbols defined in `kernel/firewall.c:124,140` |
| **Evidence** | Repo-wide reference count: **0 production callers** for both (the only references are this audit's own harness `audit_v13_fw_test.c`). Meanwhile the *live* IPv4 enforcement is `net_fw_decide` at `kernel/net_stack.c:163` (inbound TCP/ICMP), `:197` (inbound UDP), `:342` (outbound UDP) — and `net_fw_decide` is **not** in stage6's required list. |
| **Root cause** | Wrappers were added to firewall.c as a protocol-specific API surface but never wired into the data path (the stack enforces via `net_fw_decide` directly). The cert greps *symbol presence*, not *call-graph reachability*, so removing every live `net_fw_decide` call would still leave stage6 PASSing. |
| **Impact** | Certification gives false assurance that "TCP/ICMP firewall checks" are hooked; a regression that unwires live enforcement would not be caught by this gate. No security hole in the current code (enforcement itself is real). |
| **Fix direction (not applied)** | Cert should `require_symbol`/grep for `net_fw_decide` call sites (or `nm`+objdump relocations), and either delete the dead wrappers or wire them in. |

### D-53 (LOW): `kernel/scheduler_stress.c` is fully unreachable yet linked into the kernel image

| | |
|---|---|
| **Where** | `kernel/scheduler_stress.c` — exports `run_scheduler_stress_test` (line81) and `stress_task_entry` (line31) |
| **Evidence** | Reference sweep: `run_scheduler_stress_test` has **0 references anywhere** (source, tests, scripts); `stress_task_entry` is referenced only *inside* the same file (line86, called by the dead entry). **`nm build/zeroos.elf` shows both as live text symbols**: `0000000000125490 T run_scheduler_stress_test`, `0000000000125350 T stress_task_entry` — physically in the image because `Makefile:315` lists `$(BUILD)/scheduler_stress.o` in `KERNEL_OBJS` and `LDFLAGS` (line21) has **no `--gc-sections`**. |
| **Root cause** | The register-integrity/stress harness was superseded by the boot self-tests that actually run (`task.c`'s `task_context_bounds_self_test`, `task_scheduler_policy_self_test`, invoked from `task_system_init` at boot) — but the old file was never unhooked from the object list. |
| **Impact** | Dead code shipped in every kernel image (small size cost), `-Wmissing-prototypes` noise (already logged as M-0012/M-0013 in the mass corpus), and a reader may assume the stress path is live. |
| **Fix direction (not applied)** | Drop `scheduler_stress.o` from `KERNEL_OBJS` (or delete the file / gate it behind `ZEROOS_BOOT_CERTIFICATION` with a real caller). |

### D-54 (INFO): `net_tcp_input` returns an undocumented `-2`

| | |
|---|---|
| **Where** | `kernel/net_transport.c:8` — `case TCP_ESTABLISHED: if(seq!=c->rcv_nxt) return -2;` |
| **Evidence** | New fuzz `audit_v14_fuzz.c`: 13,657 invocations returned `-2` out of a presumed `{-1,0,1}` contract. `net_transport.h` documents no return values. Production impact = none today: **`net_tcp_input`/`net_tcp_timeout` have zero production callers** (TCP is a foundation layer; `net_stack.c` firewall-checks inbound TCP then records `unsupported` and drops it — consistent with the completion matrix, which makes **no TCP claims**). |
| **Root cause** | Sequence-mismatch signal added without documenting the extended return set in the header; callers (currently tests only) must know `-2` means "out-of-window, drop silently, keep state". |
| **Note** | Minor semantics wrinkle (INFO): `TCP_FIN_WAIT_1` returns `1` even when the packet matched neither the ACK nor FIN condition — inconsistent with `TCP_ESTABLISHED`'s explicit `0` no-op, though harmless with no production consumer. |
| **Fix direction (not applied)** | Document `{-2,-1,0,1}` in `net_transport.h` (or map `-2` to `-1`). |

---

## New fuzz coverage — `audit_v14_fuzz.c` (1,502,616 checks, ALL PASSED)

| Area | Checks | Result |
|---|---|---|
| **AEAD (ChaCha20-Poly1305) tamper matrix** — every single-bit ct flip, tag flip, wrong key, AAD flip, roundtrip | 200 iterations × full matrix | ✅ **0 accepted tampers** (auth holds) |
| **Poly1305 chunking** — random split updates vs one-shot equality; msg-tamper changes tag | 300 iterations | ✅ identical tags, tamper-sensitive |
| **ChaCha20** — double-XOR identity, counter0≠counter1 | 100 iterations | ✅ |
| **TCP state machine invariants** — random state×flags×seq×ack (200k): state stays in enum, `snd_una` never rewinds, `snd_una≤snd_nxt`, rc ranges (actual contract `{-2,-1,0,1}`), retries bounded, timeout path | 200,000 iterations | ✅ all invariants hold |
| **UDP parser** — random buffers (100k): length within buffer, payload bounds, payload_len==length−8 | 100,000 iterations | ✅ 0 OOB |

Harness-development corrections (recorded, all test-side): wrong chacha argument order, `out[16]` vs required `out[64]`, an un-restored tag in the sanity step, and the initially-assumed `{-1,0,1}` rc contract — each fixed before the final green run; **no product defect was hidden behind them** (per-type failure breakdown isolated the single real signal, which became D-54).

## Also executed this pass

- **Cert-marker reachability sweep**: all **50 symbol-like required patterns** across the 10 stage scripts counted for production references — 48 healthy (refs 2–23), **2 dead (D-52)**.
- `nm` linkage proof for D-53; `net_stack` TCP/ICMP paths re-read (firewall + drop semantics verified as fail-closed).
- Completion-matrix cross-check: **no TCP claims exist** → TCP-not-wired is tracked reality, not a false claim.

*Prior reports V1–V13 in repo root; new harness `audit_v14_fuzz.c` (host-run, product sources untouched).*
