# ZEROOS — Networking: Ring-3 UDP Sockets on the Live NIC Path

This document describes the user-visible networking path added on top of the
existing kernel net stack and rtl8139 driver, and maps it to
`ZEROOS_REMAINING_GAP_CLOSURE.md` sections F and N.

## 1. Layers

```
Ring-3 process
  zeroos_socket_bind/send/receive/close      userspace/include/zeroos/syscall.h
        | int 0x80 (ZEROOS_SYS_SOCKET_*)
kernel/syscall.c  syscall_socket()           user-pointer validation, copy in/out
        |
kernel/net_socket_bridge.c                   owner-bound table, default policy,
        |                                    loopback delivery, next-hop lookup
        +-- kernel/net_socket.c              generation-tagged UDP socket slots
        +-- kernel/net_stack.c               IPv4/UDP parse/build + firewall
        +-- kernel/netif.c + kernel/net_nic.c rtl8139 TX/RX, ARP, DHCP
```

Before this change `net_udp_socket_*` and `net_stack_*` were host-tested
library code that nothing in the boot path called, and the NIC driver parsed
only DHCP. The bridge is the missing wire between them and Ring-3.

## 2. Syscall ABI

| Syscall | Arguments | Returns |
| --- | --- | --- |
| `ZEROOS_SYS_SOCKET_BIND` (59) | `rdi` = local port (0 = ephemeral) | handle (>0) or negative errno |
| `ZEROOS_SYS_SOCKET_SEND` (60) | `rdi` handle, `rsi` destination IPv4 (host integer, network byte order), `rdx` destination port, `r10` payload, `r8` length | bytes queued or negative errno |
| `ZEROOS_SYS_SOCKET_RECEIVE` (61) | `rdi` handle, `rsi` buffer, `rdx` capacity, `r10` `struct zeroos_socket_receive_info *` | datagram length or negative errno |
| `ZEROOS_SYS_SOCKET_CLOSE` (62) | `rdi` handle | 0 or negative errno |

`struct zeroos_socket_receive_info { uint32_t source_address; uint16_t
source_port; uint16_t length; }` uses the same host-integer network-order
IPv4 encoding as the kernel net stack (192.0.2.1 = `0xc0000201U`).

Errors: `EINVAL` (bad arguments/port/address), `EBADF` (stale or
foreign-owner handle), `EAGAIN` (queue empty or next hop unresolved),
`EMSGSIZE` (receive buffer too small; datagram stays queued; or send payload
above 1472), `EACCES` (firewall denied), `ENETUNREACH` (no NIC or no
lease), `EADDRINUSE` (port already bound), `ENOBUFS` (table full),
`ENODEV` (no interface handle). ABI feature bits: `ZEROOS_ABI_FEATURE_NET`
(1 << 15).

## 3. Ownership and lifecycle

- The owner id is the low 32 bits of the process id, so handles are bound to
  the process that created them. Another process receives `-EBADF` on
  receive/send/close.
- Handles are generation-tagged (`net_socket.c`): after close, a reused slot
  gets a new generation and the old handle fails. Generation wraparound
  refuses new binds rather than recycling a handle.
- `process_reap()` and `process_abort_new()` close every socket the process
  still owned (`net_socket_bridge_close_owner`), so handles can never
  outlive their process.
- 16 sockets, 4 queued datagrams per socket, 1472-byte datagram max. A full
  queue drops the newest datagram and counts it; RX never blocks.

## 4. Packet path

### 4.1 Inbound

`kernel/net_nic.c: net_handle_ipv4()` forwards every non-DHCP IPv4 frame to
`net_socket_bridge_frame()` → `net_stack_input()` → firewall (inbound UDP
rule) → UDP parse + checksum → `net_udp_socket_dispatch()` → owner queue.
Frames for another IPv4 destination, fragments, bad checksums and unknown
ports are dropped and counted. ARP replies still feed the driver's ARP cache
used for next-hop resolution.

### 4.2 Outbound

`net_socket_bridge_send()` looks up the socket's local port, then:

- **Loopback** (`127.0.0.0/8` or the configured local address): evaluates
  both firewall directions, then dispatches directly into the same socket
  table. Needs no NIC and no DHCP lease.
- **External**: requires an attached NIC and a DHCP lease. The next hop is
  the destination itself when it is on the /24 subnet, else the gateway. The
  MAC is resolved from the driver's ARP cache; a miss starts an ARP request
  and returns `-EAGAIN` so the caller retries after the reply lands.
  Transmission goes through `net_stack_send_udp_ipv4()` (firewall outbound
  UDP rule, IPv4/UDP build with checksums) → `netif_send()` → rtl8139.

### 4.3 Default policy

`net_socket_bridge_init()` installs two firewall rules at the head of the
stack's rule list: UDP egress allow and UDP ingress allow (system-wide).
Per-port ownership is enforced by the owner-bound socket table, not by
port-number firewall rules. The firewall remains in the path for every
socket datagram, so adding narrower rules restricts this API as well.

### 4.4 Ephemeral ports

`bind(0)` picks a candidate in the IANA dynamic range 49152–65535:
`random_u64()` when the entropy core is ready, a sequential cursor over the
range otherwise, probing past collisions. The whole bind is under the bridge
lock, so two processes cannot race to the same port.

### 4.5 ICMPv4 and ICMPv6 validation

ZEROOS never emits, replies to or forwards ICMP. Inbound ICMP is still
validated so a malformed message can never be mistaken for a valid probe or
used as a parsing oracle:

- **ICMPv4** (`net_icmp4_validate` in `kernel/net_icmp.c`): the ICMP header
  checksum is mandatory and covers the whole message; the header must be at
  least 8 bytes; echo requires code 0; destination-unreachable, time-exceeded
  and parameter-problem require zero reserved bytes and must quote at least
  the original 8-byte header (destination-unreachable code ≤ 15,
  time-exceeded code ≤ 1, parameter-problem code 0). A valid message of a
  known type is dropped as `unsupported` and counted in
  `stats.icmp_validated`; a valid message of an unknown type is dropped the
  same way; a malformed message is counted as `malformed` and fails closed.
- **ICMPv6** (`net_icmp6_validate`): next header 58 is parsed after the
  extension-header chain, the checksum is verified over the IPv6 pseudo-header
  (the checksum field may not be all-zeroes), and the same per-type layout
  rules apply with ICMPv6 types (destination-unreachable ≤ 6, packet-too-big
  MTU ≥ 1280, time-exceeded ≤ 1, parameter-problem ≤ 2). The firewall's
  fail-closed IPv6 check still runs after validation and denies the message,
  so ICMPv6 is validated *then* dropped, never delivered.

### 4.6 Random-source requirements

- The DHCP transaction id is drawn per boot from the kernel CSPRNG
  (`random_u64()` in `kernel/net_nic.c: net_dhcp_transaction_id`) so an
  on-link attacker cannot pre-compute a reply the client accepts as its own;
  a zero draw falls back to a timer-mixed value, never to 0.
- Ephemeral ports use `fast_random_u64()` only while `fast_random_ready()`
  is true; the fast PRNG is seeded from the CSPRNG and is never exposed
  through `ZEROOS_SYS_RANDOM` (`docs/ZEROOS_MASTER/ENTROPY_AND_TIME.md` §1).
- No network protocol here is a cryptographic secret source; the CSPRNG
  remains the only cryptographic source and fails closed if unseeded.

### 4.7 MTU and PMTU behaviour

- Every outbound IPv4 frame is built with Don't Fragment (`0x4000`) and is
  never fragmented. A datagram whose IPv4+UDP frame would exceed the
  interface MTU is refused with `-ZEROOS_EMSGSIZE` (socket bridge maps
  `net_stack_send_udp_ipv4`'s `-2` to `EMSGSIZE`), so a caller can shrink
  the payload; the socket API's 1472-byte ceiling already fits a 1500-byte
  Ethernet MTU.
- Inbound fragments are counted (`stats.fragments`) and dropped; ZEROOS
  never reassembles, so there is no fragment-reassembly memory exposure.
- There is no path-MTU discovery: ICMP packet-too-big/destination-unreachable
  messages are validated and dropped (§4.5), so PMTU is static at the
  interface MTU (1500 for rtl8139). A future PMTU cache would consume the
  validated ICMP packet-too-big case.

### 4.8 Checksum-offload and hardware-offload assumptions

- Checksums are computed in software by the kernel: IPv4 header checksum and
  UDP checksum in `net_stack_send_udp_ipv4()`, and ICMPv4/ICMPv6 checksums
  are verified in software on receive.
- The rtl8139 is programmed with no TX/RX checksum offload
  (`RTL_TXCONFIG`/`RTL_RXCONFIG` in `kernel/net_nic.c`, polled, interrupts
  masked), so there is no NIC-provided checksum metadata to trust or fail to
  trust.
- Hardware-offload fallback policy: ZEROOS does not enable, advertise or
  negotiate any hardware offload (checksum, segmentation, scatter-gather,
  VLAN). If a future driver enables one, the fallback is the current software
  path: the core builders/parsers above remain authoritative and a driver
  that cannot complete an offloaded transmit must fall back to
  `netif_send()`'s software frame, not drop silently. The single NIC driver
  in-tree needs no such fallback because it never enables an offload.

### 4.9 MAC and address-change handling

- The interface MAC is read from the NIC at attach and used as the source
  address for every frame; a zero MAC aborts attach rather than transmitting
  with an unusable identity.
- A DHCP lease that moves the host to a different IPv4 address flushes the ARP
  cache and re-resolves the gateway (`net_apply_lease`); a lease expiry does
  the same. A renewal for the same address keeps existing mappings.
- Inbound Ethernet frames must be addressed to this interface's unicast MAC
  (or broadcast/multicast) and carry a non-zero unicast source MAC
  (`net_stack_input`), so a foreign unicast frame is a policy drop.

### 4.9a DHCP retry and lease-loss recovery

- Retry exhaustion is not terminal (audit D-34). When discovery or a lease
  request exhausts its retry budget the client latches `DHCP_FAILED` and
  schedules a backoff deadline; the next tick at or after the deadline
  restarts discovery from scratch through `dhcp_client_start()`. A host that
  boots before its DHCP server, or loses its link and regains it, therefore
  recovers without a reboot.
- A lease that expires also reports `DHCP_ACTION_EXPIRED` with a backoff
  deadline, so the driver drops the address and the next discovery cycle
  begins after the backoff. Renewing and rebinding keep retrying every
  interval while the lease is still valid instead of going silent.
- The driver loop runs one `dhcp_client_tick()` per iteration, so the failed
  state is driven by the same tick path as every other state.

### 4.10 Network namespace policy

- ZEROOS has one global network identity per boot: one `struct netif`, one
  IPv4 address obtained by DHCP, one socket table. There are no per-process
  network namespaces and Ring-3 cannot create, enter or configure one.
- The kernel sandbox's `ZD_SANDBOX_RES_NETWORK`/interface-name rule
  (`net_stack_input`, `net_stack_send_udp_ipv4`) is interface-scoped system
  policy, not a namespace; process attribution is the owner-bound socket
  table (handle = process pid, §3).
- Per-user network resource ceilings use the Section G per-user accounting
  table (`docs/ZEROOS_MASTER/PROCESS.md` "Per-user limits").

### 4.11 Firewall coverage: no alternate data path

Every datagram path evaluates the same `ipv4_firewall` instance on
`network_stack` (reachable for policy/tests as `net_socket_bridge_firewall()`):

- **Inbound**: `net_nic.c: net_handle_ipv4` → `net_socket_bridge_frame` →
  `net_stack_input` → `net_fw_decide(IN)` (UDP and, before the unsupported
  drop, TCP/ICMP via the same decision function).
- **External send**: `bridge_send_locked` → `net_stack_send_udp_ipv4` →
  `net_fw_decide(OUT)`.
- **Loopback**: `bridge_send_locked` evaluates **both** the outbound and
  inbound rule for the looped flow before dispatching into the socket table,
  so a deny rule at the head of either direction blocks loopback as well as
  external traffic (`tests/net_socket_bridge_test.c`: "one firewall for every
  datagram path", "deny-out also blocks loopback", "deny-in blocks the inbound
  frame path").

There is no raw socket, no loopback shortcut that skips the firewall, and no
driver path that injects payloads into the socket table without passing
`net_stack_input`.

### 4.12 Guest network probe (Stage 4 evidence, test builds only)

Production builds keep the behaviour above: TCP is validated then dropped
and there is no DNS resolver for Ring-3. The certification image built
with `ZEROOS_TEST_NET_PROBE` (`make iso-net-probe`) additionally runs a
bounded probe in the driver task. Once the DHCP lease and the first-hop
ARP entry exist, the guest sends one DNS A query to the QEMU
user-network resolver at 10.0.2.3:53 and one TCP SYN to a closed port on
the host alias 10.0.2.2, then validates the replies:

- the DNS reply must be a well-formed response with the outstanding
  transaction id, checked by `net_probe_classify_dns_reply` over the
  `dns_validate_message` core (`kernel/dns_core.c`);
- the TCP reply must be a SYN-ACK (listening peer) or a RST-ACK (the
  user network refusing the closed port), checked by
  `net_probe_classify_tcp_reply` and `net_probe_tcp_reply_accepted`.

Wire-format builders and classifiers live in the pure host-tested core
`kernel/net_probe_core.c` (`net-probe-test`, 54 checks in
`hardware-core-test`). The probe consumes only its own reply flows
before the socket bridge; it injects nothing into the socket table and
holds no lock (it runs in `net_task`, the context that owns the ARP
cache and TX path). Ordered serial markers (`dhcp bound` -> `first hop
resolved` -> `dns probe passed` -> `tcp probe passed` -> `guest network
probe complete dns=1 tcp=1.`) are asserted by `tools/net_guest_test.sh`
and the CI step `Guest network probe certification`; the regression
guard is `tools/test_net_guest_gate_fail_closed.py`.

## 5. Limitations (explicitly not claimed)

- UDP only. TCP (handshake/retransmit/window), ICMP, IPv6 sockets, DNS
  resolution and routing tables are not exposed to Ring-3.
- The subnet mask is the driver's fixed /24 (`net_nic.c`), and the gateway
  is derived as `.2` of the leased /24 (the DHCP view exposes no router
  option). Non-/24 networks are not supported.
- No receive wakeup: `receive` is non-blocking (`-EAGAIN` when empty); a
  caller polls or waits on an event.
- No PMTU, no SO_* options, no multicast, no raw sockets.
- Section N: TCP is not implemented (no SYN state is ever allocated, so SYN
  exhaustion is structurally impossible; inbound TCP is validated then
  dropped); ICMP/ICMPv6 are validated then dropped, not answered (§4.5);
  there is no PMTU discovery (§4.7); and per-process network namespaces are
  not supported (§4.10).

## 6. Evidence

| Claim | Evidence |
| --- | --- |
| Bridge state machine: binds, ownership, loopback, external send, inbound delivery, checksum/destination/port drops, ephemeral uniqueness, teardown | `tests/net_socket_bridge_test.c` — 210 checks, `net-socket-bridge-test` in `hardware-core-test` |
| Socket table + net stack + firewall behaviour | `net-socket-test`, `net-stack-test`, `net-stack-tx-test`, `net-firewall`-backed suites |
| Boot path reaches the bridge | `kernel/kernel.c` calls `net_socket_bridge_init()`; `net_nic.c` forwards frames and lease updates |
| Ring-3 syscalls work end-to-end (loopback send/receive, EAGAIN, EMSGSIZE, EADDRINUSE, EBADF) | `userspace/session/session.c` section 10; boot milestone `ZEROOS: session clock, entropy and UDP socket syscalls passed.` |
| Live NIC path (rtl8139 + DHCP) | existing milestones `ZEROOS: net0: rtl8139 attached`, `dhcp bound address=10.0.2.15`, `first hop 10.0.2.2 resolved` |
| ICMPv4/ICMPv6 strict validation and malformed-input sweep | `tests/net_icmp_test.c` (`net-icmp-test` in `hardware-core-test`), `tests/net_stack_test.c` ICMP checks (`stats.icmp_validated`), guard `tools/test_network_security.py` |
| Firewall cannot be bypassed by loopback or inbound paths | `tests/net_socket_bridge_test.c` Section N block, `net_socket_bridge_firewall()` |
| DHCP xid from CSPRNG, ARP flush on address change, PMTU refusal | `kernel/net_nic.c` (`net_dhcp_transaction_id`, `net_apply_lease`, `DHCP_ACTION_EXPIRED`), `kernel/net_socket_bridge.c` (`-ZEROOS_EMSGSIZE`) |
| DHCP retry exhaustion re-discovers after backoff | `kernel/dhcp_core.c` (`dhcp_client_tick`), `tests/dhcp_client_test.c` (D-34 blocks), guard `tools/test_dhcp_recovery_contract.py` |
| Guest Ethernet/IP/TCP/DNS/DHCP round trips in QEMU | `kernel/net_probe_core.c` + `tests/net_probe_test.c` (`net-probe-test`, 54 checks); guest gate `tools/net_guest_test.sh` (`make iso-net-probe`, CI step `Guest network probe certification`), guard `tools/test_net_guest_gate_fail_closed.py` |
| Matrix row | `Networking | QEMU_CERTIFIED` in `docs/ZEROOS_MASTER/COMPLETION_MATRIX.md` |
