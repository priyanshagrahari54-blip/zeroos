#ifndef ZEROOS_NET_SOCKET_BRIDGE_H
#define ZEROOS_NET_SOCKET_BRIDGE_H

#include "types.h"
#include "net_socket.h"

/*
 * Bridge between the Ring-3 socket syscalls and the kernel network path.
 *
 * Owns the single system UDP socket table and the net_stack instance used for
 * live traffic:
 *  - Outbound: resolves the next hop MAC through the NIC driver's ARP cache
 *    (gateway for off-link destinations) and transmits through net_stack's
 *    firewall-checked IPv4/UDP builder and the real netif/rtl8139 path.
 *  - Inbound: every non-DHCP IPv4 frame the NIC receives is handed to
 *    net_stack_input, which enforces the firewall and dispatches UDP
 *    payloads into the owner-bound socket table.
 *  - Loopback: 127.0.0.0/8 and the local address deliver directly between
 *    sockets in the same table (firewall still consulted), so local
 *    processes have an address-family-independent local datagram path and
 *    the path is certifiable without external network access.
 *
 * Handles are generation-tagged and owner-bound: a process id is the owner,
 * a stale or foreign handle is rejected, and process teardown closes every
 * socket the process still owns.
 *
 * All functions are host-testable; the NIC hooks (net_nic_interface and
 * net_nic_resolve_mac) are resolved at link time so a host test can supply
 * a fake interface and ARP table.
 */

#define NET_SOCKET_BRIDGE_PORT_MAX 65535U

/* Initialize the socket table and packet filter. Idempotent; returns 0. */
int net_socket_bridge_init(void);

/* Called by the NIC driver when a DHCP lease is applied (0 clears the
 * configured address). Keeps the net_stack local address in sync. */
void net_socket_bridge_set_ipv4(uint32_t ipv4_address);

/* Called by the NIC driver for every received non-DHCP IPv4 frame. */
void net_socket_bridge_frame(const uint8_t *frame, uint16_t length);

/* Ring-3 facing operations. Return 0 on success, negative errno otherwise. */
int net_socket_bridge_bind(uint32_t owner, uint16_t local_port,
                           uint64_t *handle_out);
int net_socket_bridge_send(uint32_t owner, uint64_t handle,
                           uint32_t destination_ipv4,
                           uint16_t destination_port,
                           const uint8_t *payload, uint16_t length);
/* Returns 0 with a datagram, -ZEROOS_EAGAIN when the queue is empty,
 * -ZEROOS_ENOBUFS when the buffer is smaller than the datagram, and
 * -ZEROOS_EBADF for a stale/foreign handle. */
int net_socket_bridge_receive(uint32_t owner, uint64_t handle,
                              uint8_t *buffer, uint16_t capacity,
                              struct net_udp_receive_info *info);
int net_socket_bridge_close(uint32_t owner, uint64_t handle);

/* Process teardown: close every socket still owned by `owner`. */
int net_socket_bridge_close_owner(uint32_t owner);

/* Live IPv4 firewall of the system network stack. Every datagram path
 * (inbound frame, external send, loopback) consults it, so policy added
 * here applies everywhere. NULL before net_socket_bridge_init(). */
struct zd_fw *net_socket_bridge_firewall(void);

/* Diagnostics / self-test: returns 0 when the bridge state is coherent. */
int net_socket_bridge_debug_validate(void);

#endif
