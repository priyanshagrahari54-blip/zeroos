#!/usr/bin/env python3
"""Source-level regression for D-34: DHCP failure must not be terminal.

A failed acquisition sets DHCP_FAILED, which used to be an absorbing state:
dhcp_client_tick matched no branch for it, and the only dhcp_client_start call
sites were boot and lease expiry, so a host that booted before its DHCP server
stayed addressless until reboot. The tick must now restart discovery after a
backoff deadline, and retry exhaustion must schedule that deadline.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
dhcp = (ROOT / "kernel/dhcp_core.c").read_text(encoding="utf-8")
net_nic = (ROOT / "kernel/net_nic.c").read_text(encoding="utf-8")
test = (ROOT / "tests/dhcp_client_test.c").read_text(encoding="utf-8")


def body(source, signature):
    start = source.find(signature)
    assert start >= 0, "missing function: " + signature
    opening = source.index("{", start)
    depth, i = 0, opening
    while i < len(source):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:i]
        i += 1
    raise AssertionError("unterminated function: " + signature)


tick = body(dhcp, "enum dhcp_action dhcp_client_tick(")
assert "DHCP_FAILED" in tick, "tick no longer handles the failed state"

failed_at = tick.index("if (c->state == DHCP_FAILED)")
restart_at = tick.index("dhcp_client_start(c,", failed_at)
failed_branch = tick[failed_at:restart_at]
assert "(int32_t)(now - c->deadline) < 0" in failed_branch, (
    "a failed client must wait out its backoff deadline before re-discovering")
assert "DHCP_ACTION_DISCOVER" in tick[restart_at:restart_at + 260], (
    "recovery must restart discovery")
assert failed_at < tick.index("DHCP_BOUND"), (
    "the failed-state branch must run before the lease branches")

exhausted = tick.index("c->retries >= limit")
seg = tick[exhausted:exhausted + 420]
assert "c->state = DHCP_FAILED" in seg, "retry exhaustion no longer latches failed"
assert "c->deadline = now + interval" in seg, (
    "retry exhaustion must schedule the re-discovery backoff")

assert "dhcp_client_tick(&dhcp," in net_nic
loop = net_nic[net_nic.index("static void net_task("):]
assert "switch (dhcp_client_tick(&dhcp," in loop

assert "D-34" in test
assert "f.state==DHCP_FAILED" in test
assert "f.state==DHCP_SELECTING" in test

print("DHCP retry-exhaustion recovery contract: PASS")
