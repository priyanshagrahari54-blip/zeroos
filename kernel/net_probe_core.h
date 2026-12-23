#ifndef ZEROOS_NET_PROBE_CORE_H
#define ZEROOS_NET_PROBE_CORE_H

#include "types.h"
#include "dns_core.h"

/*
 * Pure wire helpers for the guest network probe (ZEROOS_TEST_NET_PROBE).
 *
 * The probe runs inside the RTL8139 driver task after the DHCP lease and
 * the first-hop ARP resolution complete. It sends one DNS A query to the
 * QEMU user-network resolver (10.0.2.3:53) and one TCP SYN to a closed
 * loopback-alias port on the QEMU host alias (10.0.2.2), then validates
 * the replies with the classifiers below. Everything here is pure and
 * host-testable; the driver owns the send/receive plumbing.
 *
 * Addresses are host integers holding network-order bytes, matching the
 * convention in net_nic.c/net_stack.h (0x0A000203 is 10.0.2.3).
 */

#define NET_PROBE_DNS_SERVER_IPV4 0x0A000203U
#define NET_PROBE_TCP_PEER_IPV4   0x0A000202U
#define NET_PROBE_DNS_PORT        53U
#define NET_PROBE_DNS_SOURCE_PORT 53535U
#define NET_PROBE_TCP_SOURCE_PORT 54321U
#define NET_PROBE_TCP_PEER_PORT   9U
#define NET_PROBE_QUERY_NAME      "example.com"
/* Wire cap for the probe query buffer (the builder fail-closes above it). */
#define NET_PROBE_DNS_QUERY_MAX   64U

/* TCP flag bits (RFC 9293) used by the SYN builder and reply classifier. */
#define NET_PROBE_TCP_FLAG_FIN 0x01U
#define NET_PROBE_TCP_FLAG_SYN 0x02U
#define NET_PROBE_TCP_FLAG_RST 0x04U
#define NET_PROBE_TCP_FLAG_ACK 0x10U

/*
 * Build one DNS A/IN query for `name` with transaction `id`.
 * Returns the message length, or -1 when the name is malformed or the
 * output capacity is too small. No allocation, no globals.
 */
int net_probe_build_dns_query(uint8_t *out, uint32_t capacity, uint16_t id,
                               const char *name);

/*
 * Build one Ethernet/IPv4/TCP SYN frame (54 bytes): flags byte exactly
 * SYN, zero-length payload, correct IPv4 and TCP checksums.
 * Returns the frame length, or -1 on bad arguments/capacity.
 */
int net_probe_build_tcp_syn(uint8_t *frame, uint32_t capacity,
                             const uint8_t source_mac[6],
                             const uint8_t destination_mac[6],
                             uint32_t source_ipv4, uint32_t destination_ipv4,
                             uint16_t source_port, uint16_t destination_port,
                             uint32_t sequence);

/*
 * Validate a DNS reply payload against the outstanding query id.
 * Returns 0 when the message is a well-formed response (QR=1) carrying
 * `expected_id`, -1 when it is malformed, and -2 when it is well-formed
 * but belongs to a different transaction or is not a response. On
 * success *summary_out (when non-NULL) receives the parsed summary.
 */
int net_probe_classify_dns_reply(const uint8_t *payload, uint32_t length,
                                  uint16_t expected_id,
                                  struct dns_summary *summary_out);

/*
 * Validate one TCP segment against the probe's port pair. Returns 0 and
 * stores the flags byte in *flags_out when the ports match the expected
 * peer/local pair, -1 otherwise. The caller decides acceptance with
 * net_probe_tcp_reply_accepted().
 */
int net_probe_classify_tcp_reply(const uint8_t *segment, uint32_t length,
                                  uint16_t expected_peer_port,
                                  uint16_t expected_local_port,
                                  uint8_t *flags_out);

/* A SYN-ACK proves a listening peer; a RST-ACK to a closed loopback-alias
 * port proves the peer stack answered the SYN. Anything else (bare ACK,
 * SYN without ACK, ...) is not a completed handshake response. */
int net_probe_tcp_reply_accepted(uint8_t flags);

#endif
