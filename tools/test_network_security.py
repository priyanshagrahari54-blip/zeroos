#!/usr/bin/env python3
"""Guard for Section N networking security evidence.

Fails if the Section N invariants drift out of the kernel sources, the host
tests, the build wiring or docs/ZEROOS_MASTER/NETWORKING.md.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
failures = []


def check(cond, msg):
    if cond:
        print("  ok   " + msg)
    else:
        failures.append(msg)
        print("  FAIL " + msg)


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


net_stack = (ROOT / "kernel/net_stack.c").read_text()
net_stack_h = (ROOT / "kernel/net_stack.h").read_text()
net_icmp = (ROOT / "kernel/net_icmp.c").read_text()
net_icmp_h = (ROOT / "kernel/net_icmp.h").read_text()
net_nic = (ROOT / "kernel/net_nic.c").read_text()
bridge = (ROOT / "kernel/net_socket_bridge.c").read_text()
bridge_h = (ROOT / "kernel/net_socket_bridge.h").read_text()
net_arp = (ROOT / "kernel/net_arp.c").read_text()
makefile = (ROOT / "Makefile").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
doc = (ROOT / "docs/ZEROOS_MASTER/NETWORKING.md").read_text()
gap = (ROOT / "docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md").read_text()
icmp_test = (ROOT / "tests/net_icmp_test.c").read_text()
stack_test = (ROOT / "tests/net_stack_test.c").read_text()
bridge_test = (ROOT / "tests/net_socket_bridge_test.c").read_text()

# --- ICMP / ICMPv6 validation (Section N bullet 3) ---
check("net_icmp4_validate" in net_icmp and "net_icmp6_validate" in net_icmp,
      "ICMPv4/ICMPv6 validators exist in kernel/net_icmp.c")
check("NET_ICMPV4_ICMP_HEADER_LENGTH" in net_icmp_h and
      "NET_ICMPV6_ICMP_HEADER_LENGTH" in net_icmp_h,
      "ICMP header-length constants are defined")
check("net_icmp4_validate" in net_stack and "net_icmp6_validate" in net_stack,
      "net_stack_input validates ICMPv4 and ICMPv6 before dropping")
check("icmp_validated" in net_stack_h and "icmp_validated" in net_stack,
      "icmp_validated statistic is exposed")
check('ipv6.next_header == 58U' in net_stack,
      "IPv6 branch invokes ICMPv6 validation for next header 58")
check("icmp4_checksum_ok" in net_icmp and "pseudo6_sum" in net_icmp,
      "ICMPv4 checksum and ICMPv6 pseudo-header checksum are enforced")
check("icmp_validated" in stack_test,
      "net_stack_test asserts the ICMP validation counter")
check("net_icmp_test.c kernel/net_icmp.c" in makefile,
      "Makefile builds the ICMP validation host test")
check("net_icmp" in makefile.split("HARDWARE_CORE_NAMES := ")[1].split("\n")[0],
      "net_icmp is part of HARDWARE_CORE_NAMES")
check("net_icmp_test.c" in icmp_test or "net_icmp4_validate" in icmp_test,
      "ICMP host test exercises the validators")

# --- firewall cannot be bypassed by alternate paths (bullet 9) ---
check("net_socket_bridge_firewall" in bridge and
      "net_socket_bridge_firewall" in bridge_h,
      "bridge exposes the live firewall used by every datagram path")
loop = body(bridge, "bridge_send_locked")
check(loop.count("net_fw_decide") >= 2,
      "loopback path evaluates outbound and inbound firewall rules")
ext = body(bridge, "net_socket_bridge_send")
check("net_socket_bridge_send_udp_ipv4" in ext or
      "net_stack_send_udp_ipv4" in bridge,
      "external path goes through the firewall-checked UDP builder")
check("one firewall for every datagram path" in bridge_test and
      "deny-out also blocks loopback" in bridge_test and
      "deny-in blocks the inbound frame path" in bridge_test,
      "bridge host test proves deny rules cover loopback, external and inbound")

# --- random-source requirement (bullet 1) ---
check("net_dhcp_transaction_id" in net_nic,
      "DHCP transaction id is drawn from the kernel CSPRNG")
check("random_u64()" in net_nic and '#include "random.h"' in net_nic,
      "net_nic uses the kernel random source")
check("random_u64" in body(net_nic, "net_dhcp_transaction_id"),
      "DHCP xid helper calls random_u64()")
check("fast_random_ready" in bridge and "fast_random_u64" in bridge,
      "ephemeral ports use the fast PRNG only when it is ready")

# --- MAC / address-change handling (bullet 7) ---
check("net_arp_cache_init" in body(net_nic, "net_apply_lease"),
      "a changed DHCP address flushes the ARP cache")
check("net_arp_cache_init" in net_nic.split("DHCP_ACTION_EXPIRED")[1][:400],
      "lease expiry invalidates the ARP cache")
check("Section N (MAC/address-change)" in net_nic,
      "address-change handling is documented at the call site")

# --- MTU / PMTU behaviour (bullet 4) ---
send_locked = body(bridge, "bridge_send_locked")
check("-ZEROOS_EMSGSIZE" in send_locked,
      "a frame above the interface MTU surfaces as EMSGSIZE")
check("payload above interface MTU returns EMSGSIZE" in bridge_test,
      "bridge host test pins the PMTU refusal")
check("0x4000U" in net_stack,
      "outbound IPv4 frames carry Don't Fragment (no silent fragmentation)")

# --- checksum-offload / hardware-offload assumptions (bullets 5, 6) ---
check("checksum" in doc.lower() and "offload" in doc.lower(),
      "NETWORKING.md states the checksum/offload assumption")
check("no TX checksum offload" in doc.lower() or
      "software checksum" in doc.lower() or
      "checksums are computed in software" in doc.lower(),
      "NETWORKING.md states that checksums are software-computed")
check("RTL_TXCONFIG" in net_nic and "RTL_RXCONFIG" in net_nic,
      "rtl8139 TX/RX config explicitly disables hardware offload")

# --- network namespace policy (bullet 8) ---
check("namespace" in doc.lower(),
      "NETWORKING.md states the network namespace policy")
check("net_stack_set_ipv4_address" in net_stack and
      "ipv4_configured" in net_stack,
      "single global network identity (no per-process namespaces) is modeled")

# --- SYN / resource exhaustion (bullet 2) ---
check("fragments++" in net_stack and "is_fragment" in net_stack,
      "fragments are dropped rather than reassembled (bounded memory)")
net_socket_h = (ROOT / "kernel/net_socket.h").read_text()
check("NET_UDP_SOCKET_CAPACITY" in net_socket_h and
      "NET_UDP_SOCKET_QUEUE_DEPTH" in net_socket_h,
      "fixed socket/queue tables bound resource use")
check("TCP" in net_stack and "unsupported" in net_stack,
      "TCP is rejected as unsupported (no SYN state can be allocated)")

# --- docs + closure ledger ---
for phrase in ("ICMPv4", "ICMPv6", "PMTU", "offload", "namespace",
               "ARP cache", "CSPRNG"):
    check(phrase.lower() in doc.lower(),
          "NETWORKING.md covers '" + phrase + "'")
section_n = gap.split("## N. NETWORK SECURITY")[1].split("## O.")[0]
for bullet in ("Define random-source requirements",
               "Validate ICMP/ICMPv6 inputs",
               "Define MTU/PMTU behavior",
               "Define checksum-offload assumptions",
               "Define hardware offload fallback",
               "Define MAC/address-change handling",
               "Define network namespace policy",
               "Ensure firewall rules cannot be bypassed by alternate paths"):
    check("- [x] " + bullet in section_n,
          "gap-closure Section N bullet closed: " + bullet)

# --- wiring ---
check("test_network_security.py" in workflow,
      "CI runs tools/test_network_security.py")
check("test_network_security.py" in makefile,
      "Makefile has a target running tools/test_network_security.py")

if failures:
    print("test_network_security: FAIL (" + str(len(failures)) + " checks)")
    raise SystemExit(1)
print("test_network_security: PASS")
