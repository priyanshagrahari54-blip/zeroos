# ZEROOS — Deep Audit Report V13: stage-by-stage REAL dynamic testing (D-01 … D-51)

Thirteenth pass ("har ek stage ko real me deeply, detail me, har ek test karke, root cause ke saath"): every one of the 10 certification stages was executed, every host test suite was re-run, and each stage received **new dynamic probes beyond what its cert does** — producing **one new confirmed finding: D-51 (MEDIUM)**.

**Ledger: 51 findings = 2 HIGH · 6 MEDIUM · 21 LOW · 1 PERF · 21 INFO.**

---

## New finding — D-51 (MEDIUM): IPv6 firewall ignores rule direction (cross-direction policy bypass)

| | |
|---|---|
| **Where** | `kernel/firewall.c:181` (assignment) vs `kernel/firewall.c:80` (check it defeats) — reached from live RX path `kernel/net_stack.c:250` |
| **Dynamic proof** | New harness `audit_v13_fw_test.c` (host-built against `kernel/firewall.c`): rule `{dir=OUT, proto=TCP, action=ALLOW, ports=443, no IP range}` then `net_fw_check_ipv6(IN packet, nexthdr=6, dport=443)` → **returns ALLOW**. Converse control in the same run: the TCP path (`check_tcp`, dir forced OUT) correctly refuses an IN-only rule → the defect is isolated to the IPv6 path. Test output: `FINDING D-51 ipv6 dir bypass: IN packet matched OUT-only rule -> ALLOW (BUG)` |
| **Root cause** | Inside `net_fw_check_ipv6`'s per-rule loop: `flow.dir = rule->dir;` is executed **before** `fw_match_common`, so the guard `if ((int)r->dir != f->dir) return 0;` compares the rule's direction against *itself* — always equal, hence vacuous. The initial `flow.dir = ZD_FW_IN` (set before the loop) is dead. Effect: every rule is evaluated as if the packet travelled in the rule's own direction. |
| **Impact** | Inbound IPv6 packets can be authorized by **outbound-only** ALLOW rules (and vice versa). Compounding factor: the stack passes the **shared `stack->ipv4_firewall`** rule set (`net_stack.c:250`), so ordinary IPv4 OUT-ALLOW rules silently leak to IPv6 inbound. Unaffected: default-deny, rules with IP ranges (forced DENY), unsupported next-headers (forced DENY), and the IPv4/TCP/ICMP paths. |
| **Severity** | **MEDIUM** — security-policy bypass on one protocol path; requires a pre-existing cross-direction ALLOW rule to be exploitable; default-deny posture intact. |
| **Repro** | `gcc -std=c11 -Wall -Ikernel -o fwtest audit_v13_fw_test.c kernel/firewall.c && ./fwtest` |
| **Fix direction (not applied)** | Evaluate the packet once with its true direction (`flow.dir` set once, never overwritten), or explicitly reject IPv6 evaluation for rules whose `dir` cannot be honored — one line moved out of the loop. |

---

## Stage-by-stage execution matrix (all10 run this pass)

| Stage | Cert (executed) | Extra dynamic probes this pass | Verdict |
|---|---|---|---|
| 1 scheduler | PASS (12s) | Cert = presence of in-kernel self-test markers (`task.c`); host-side: full `tools/test_process_*.py` suite (in 33/33) | PASS — self-test *execution* is boot-time only (no QEMU here; environment limit) |
| 2 userspace | PASS | `abi_consistency.py`, `abi_compile -fsyntax-only`, runtime-check (run inside cert) | PASS |
| 3 storage | PASS (10s) | **New10-probe GPT matrix** (below) + `storage host_selftest` + block-op-stats + block `tools/test_*.py` | PASS — all fail-closed behaviors confirmed |
| 4 hardware | PASS | display/input/usb/driver/dma binaries + full `hardware-core-test` (26 suites) as prereq | PASS |
| 5 desktop | PASS (22s) | `desktop-tests` (121,311 checks) + session-font (4,688) | PASS |
| 6 security | PASS | crypto-core + net-stack binaries + **NEW firewall harness (`audit_v13_fw_test.c`)** → **D-51 found** | **1 NEW FINDING** |
| 7 gpu-media | PASS | display/audio/input-core binaries re-executed | PASS |
| 8 compat | PASS | `compat-tests` (182 checks) | PASS |
| 9 ai-perf | PASS (24s) | nm symbol-linkage + freshness gate + resource-core-test | PASS |
| 10 release | PASS | **New negative test**: hostile `--measurements` (`total_idle_ram_mb=999999`) → `g560_benchmark` exit 1 → `stage10-certification-release` **Error 1 (rc=2)**; normal run PASS restored | PASS — gate genuinely fail-closed |

## GPT host-tool probe matrix (stage 3 extra, `tools/storage/gpt.py`)

| Probe | Result |
|---|---|
| create `zjfs:1` + `scratch:rest` on 4 MiB image | ✅ aligned LBAs `2048-4095`, `4096-8158` |
| list round-trip | ✅ both partitions |
| primary header signature corrupted | ✅ warn + graceful **backup fallback** (documented recovery, read-only) |
| `repair` with backup intact | ✅ rebuilds primary from backup |
| **both** copies corrupted | ✅ `rc=2` **refusing to write** (fail-closed) |
| image size not sector-multiple | ✅ `rc=1` refused |
| partition `does not fit` / negative size / oversized | ✅ refused (`rc=1`) — sizes are **MiB with 1 MiB alignment** (probe note: a 1 MiB image can never fit; not a defect) |
| `offset` valid / partition 99 / missing image / empty image | ✅ `rc=0` / `rc=1 partition not found` / `rc=1` / `rc=1` |

## Full test-suite re-execution (this pass)

- **10/10 stage certificates PASS** (75 s total).
- `hardware-core-test` (26 host suites), `desktop-check` (121,311), `compat-check` (182), `session-font-check` (4,688), `block-op-stats` (9), ABI trio, `storage-tools-check` — PASS (several re-run inside their stage certs).
- **33/33 `tools/test_*.py`** PASS (the two relative-path tests must run from repo root — re-confirmed).
- **Fuzz rebuilt and re-run: V5 `ALL PARSER FUZZ PASSED` (≈5.26M), V6 ALL PASSED, V7 ALL PASSED** (sanitizers, `-fno-sanitize-recover`).

## Harness corrections (recorded so they are never mistaken for product bugs)

1. My first firewall expectations were wrong twice (a rule without a port range legitimately matches all ports; `check_tcp` forces dir=OUT so an IN-rule cannot match it) — corrected the assertions; both then PASS, isolating D-51 as the only failure.
2. GPT probes initially used wrong subcommands (`show`/`init` don't exist → `create/list/offset/repair`) and a 1 MiB image under a 1 MiB alignment rule.
3. Stage-10's first "negative" probe overlaid an *unevaluated* section (`target_profile`) — the correct probe targets `RANGE_TARGETS` keys and does fail.
4. `tools/test_*.py` relative paths require repo-root cwd (repeated once, corrected).

## Environment limits (unchanged)

No QEMU/grub-mkrescue → stage-1 in-kernel self-tests and boot-time paths are marker-verified only; no pyyaml. Fixes remain out of scope per standing instruction.

*Prior reports V1–V12 in repo root; new harness `audit_v13_fw_test.c` (host-run, does not touch product sources).*
