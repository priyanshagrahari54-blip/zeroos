#!/usr/bin/env python3
"""Post-fix audit regressions for the seven MEDIUM ledger findings.

The V18 audit ledger (`61 = 2 HIGH · 7 MEDIUM · 25 LOW · 1 PERF · 26 INFO`)
carried seven MEDIUM entries. The 2026-12-17 MEDIUM pass re-verified each
against current code (see the re-signing section in
docs/ZEROOS_MASTER/MASTER_INDEX.md):

- D-03 (wait-time wrap): SYS_WAIT clamped timeouts > 2^63-1 to EINVAL and
  compared elapsed ticks in the unsigned domain with one start-tick read;
  the old signed `(deadline - now) <= 0` expiry test is gone.
- D-04 (cert markers grep source): require_marker matches comment-stripped
  source, require_compiled searches linked-artifact bytes, and
  require_runtime_marker asserts against captured serial logs.
- D-05 (Android package path traversal): za_valid_package_name enforces a
  dot-separated identifier grammar at install and lookup, so `/`, `\\` and
  `..` segments can never reach a path splice.
- D-34 (DHCP FAILED absorbing): the tick state machine restarts discovery
  from DHCP_FAILED after a backoff deadline instead of staying dead.
- D-41 (ZJFS credit invariant): zj_begin refuses credits > txn_max with
  -SE_NOSPC before touching metadata or committing.
- D-51 (IPv6 firewall direction bypass): net_fw_check_ipv6 no longer
  overwrites flow.dir with rule->dir inside the loop; host regression in
  tests/net_stack_test.c proves OUT-only rules cannot authorize IN packets.
- D-58 (fsck fail-open): zjfs_check sets the sticky ZJ_STATE_ERROR flag on
  unrepairable fatal findings and returns -SE_UCLEAN when fatal > 0.

This guard pins those invariants fail-closed, mirroring
tools/test_critical_audit_regressions.py (which pins the two HIGH fixes).
"""

from __future__ import annotations

import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def function_body(text: str, signature: str) -> str:
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 0
    for index in range(brace, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:index + 1]
    raise AssertionError(f"unterminated function body: {signature}")


class TestD03WaitTimeoutWrap(unittest.TestCase):
    def test_wait_clamps_oversized_timeout_and_compares_unsigned(self) -> None:
        syscall = read("kernel/syscall.c")
        wait_body = function_body(syscall, "case ZEROOS_SYS_WAIT:")
        self.assertIn("timeout>0x7fffffffffffffffULL", wait_body)
        self.assertIn("ZEROOS_EINVAL", wait_body)
        self.assertIn("(timer_ticks()-start_tick)>=timeout", wait_body)
        self.assertNotIn("(long long)(deadline", wait_body)
        deadline_h = read("kernel/deadline.h")
        self.assertIn("ZEROOS_DEADLINE_MAX_DELTA 0x7fffffffffffffffULL", deadline_h)


class TestD04CertRuntimeEvidence(unittest.TestCase):
    def test_cert_lib_has_all_three_evidence_layers(self) -> None:
        cert_lib = read("tools/cert_lib.sh")
        self.assertIn("require_runtime_marker()", cert_lib)
        self.assertIn("require_compiled()", cert_lib)
        marker_body = function_body(cert_lib, "require_marker()")
        self.assertIn("cert_strip_comments", marker_body)
        runtime_body = function_body(cert_lib, "require_runtime_marker()")
        self.assertIn('grep -Fq "$pattern" "$log_file"', runtime_body)
        self.assertIn("runtime serial log not found", runtime_body)

    def test_require_runtime_marker_behaves(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "serial.log"
            log.write_text("ZEROOS: marker present.\n", encoding="utf-8")
            script = (
                'source "$1"; '
                'require_runtime_marker demo "$2" -- "ZEROOS: marker present."'
            )
            ok = subprocess.run(
                ["bash", "-c", script, "demo", str(ROOT / "tools" / "cert_lib.sh"), str(log)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(ok.returncode, 0, ok.stderr)
            bad = subprocess.run(
                ["bash", "-c", 'source "$1"; require_runtime_marker demo "$2" -- "absent"',
                 "demo", str(ROOT / "tools" / "cert_lib.sh"), str(log)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(bad.returncode, 1)
            missing = subprocess.run(
                ["bash", "-c", 'source "$1"; require_runtime_marker demo "$2" -- "x"',
                 "demo", str(ROOT / "tools" / "cert_lib.sh"), str(Path(tmp) / "nope.log")],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(missing.returncode, 1)


class TestD05AndroidPackageName(unittest.TestCase):
    def test_package_name_grammar_enforced_at_install(self) -> None:
        android = read("userspace/compat/src/android.c")
        grammar = function_body(android, "static int za_valid_package_name")
        # Whitelist grammar: dot-separated segments, first char alpha,
        # later chars alnum/underscore — '/', '\\' and '..' never survive.
        self.assertIn("segment_start", grammar)
        self.assertIn("dots > 0", grammar)
        self.assertIn("!alpha && !digit && c != '_'", grammar)
        install = function_body(android, "int zandroid_install_apk")
        self.assertIn("za_valid_package_name(apk->package_name", install)


class TestD34DhcpFailedRestart(unittest.TestCase):
    def test_failed_state_restarts_discovery_after_backoff(self) -> None:
        dhcp = read("kernel/dhcp_core.c")
        tick = function_body(dhcp, "enum dhcp_action dhcp_client_tick")
        failed_branch = tick[tick.index("c->state == DHCP_FAILED"):]
        self.assertIn("dhcp_client_start(c,", failed_branch)
        self.assertIn("DHCP_ACTION_DISCOVER", failed_branch)
        # entering FAILED arms a backoff deadline, it does not park forever
        self.assertIn("c->deadline = now + interval;", tick)


class TestD41ZjfsCreditInvariant(unittest.TestCase):
    def test_zj_begin_refuses_overlarge_credits_before_commit(self) -> None:
        zjfs = read("kernel/storage/zjfs.c")
        begin = function_body(zjfs, "static int zj_begin(struct zj_fs *fs, uint32_t credits)")
        guard = begin.index("if (credits>fs->txn_max)")
        self.assertIn("return -SE_NOSPC;", begin[guard:])
        self.assertLess(guard, begin.index("zj_commit_locked"))


class TestD51Ipv6FirewallDirection(unittest.TestCase):
    def test_ipv6_check_never_copies_rule_direction(self) -> None:
        firewall = read("kernel/firewall.c")
        body = function_body(firewall, "int net_fw_check_ipv6")
        self.assertNotIn("flow.dir = rule->dir", body)
        self.assertIn("flow.dir = ZD_FW_IN;", body)

    def test_host_regression_exists(self) -> None:
        test = read("tests/net_stack_test.c")
        self.assertIn("Audit D-51 regression", test)
        self.assertIn("net_fw_check_ipv6(&dir_fw,src6,dst6,6,49152,443)==ZD_FW_DENY", test)


class TestD58FsckFailClosed(unittest.TestCase):
    def test_check_sets_error_flag_and_returns_uclean_on_fatal(self) -> None:
        zjfs = read("kernel/storage/zjfs.c")
        check = function_body(zjfs, "int zjfs_check(struct block_device *device")
        self.assertIn("fs->sb.state|=ZJ_STATE_ERROR;", check)
        self.assertIn("if (rc==0 && report->fatal)", check)
        self.assertIn("rc=-SE_UCLEAN;", check)


if __name__ == "__main__":
    unittest.main(verbosity=2)
