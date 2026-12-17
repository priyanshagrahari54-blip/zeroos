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

## 5. Limitations (explicitly not claimed)

- UDP only. TCP (handshake/retransmit/window), ICMP, IPv6 sockets, DNS
  resolution and routing tables are not exposed to Ring-3.
- The subnet mask is the driver's fixed /24 (`net_nic.c`), and the gateway
  is derived as `.2` of the leased /24 (the DHCP view exposes no router
  option). Non-/24 networks are not supported.
- No receive wakeup: `receive` is non-blocking (`-EAGAIN` when empty); a
  caller polls or waits on an event.
- No PMTU, no SO_* options, no multicast, no raw sockets.
- Section N items such as SYN/resource-exhaustion defence, ICMP validation
  and network namespaces remain open in the gap-closure checklist.

## 6. Evidence

| Claim | Evidence |
| --- | --- |
| Bridge state machine: binds, ownership, loopback, external send, inbound delivery, checksum/destination/port drops, ephemeral uniqueness, teardown | `tests/net_socket_bridge_test.c` — 194 checks, `net-socket-bridge-test` in `hardware-core-test` |
| Socket table + net stack + firewall behaviour | `net-socket-test`, `net-stack-test`, `net-stack-tx-test`, `net-firewall`-backed suites |
| Boot path reaches the bridge | `kernel/kernel.c` calls `net_socket_bridge_init()`; `net_nic.c` forwards frames and lease updates |
| Ring-3 syscalls work end-to-end (loopback send/receive, EAGAIN, EMSGSIZE, EADDRINUSE, EBADF) | `userspace/session/session.c` section 10; boot milestone `ZEROOS: session clock, entropy and UDP socket syscalls passed.` |
| Live NIC path (rtl8139 + DHCP) | existing milestones `ZEROOS: net0: rtl8139 attached`, `dhcp bound address=10.0.2.15`, `first hop 10.0.2.2 resolved` |
| Matrix row | `Networking | QEMU_CERTIFIED` in `docs/ZEROOS_MASTER/COMPLETION_MATRIX.md` |
