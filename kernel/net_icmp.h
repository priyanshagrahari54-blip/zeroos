#ifndef ZEROOS_NET_ICMP_H
#define ZEROOS_NET_ICMP_H

/*
 * Strict ICMPv4 / ICMPv6 message validation (Section N).
 *
 * ZEROOS never emits ICMP and never replies to it. Inbound ICMP is dropped
 * after validation, but validation itself is security-relevant: an echo
 * reply must not be used as an amplification reflector, an error message
 * must not be trusted as an alternative transport header, and an ICMPv6
 * Neighbor Discovery record must not be fed to an unvalidated parser.
 *
 * The rules here mirror the IPv4/IPv6 parsers in kernel/net_core.c and
 * kernel/net_ipv6.c: strict length bounds, checksum verification for ICMPv4
 * (mandatory) and ICMPv6 (mandatory, pseudo-header scoped), reserved
 * fields must be zero, and only the small fixed set of message types this
 * stack understands is accepted without an "unsupported" outcome.
 */

#include "types.h"

/* ICMPv4 message types with a fixed layout ZEROOS validates. */
#define NET_ICMPV4_ECHO_REPLY 0U
#define NET_ICMPV4_DEST_UNREACH 3U
#define NET_ICMPV4_ECHO_REQUEST 8U
#define NET_ICMPV4_TIME_EXCEEDED 11U
#define NET_ICMPV4_PARAM_PROBLEM 12U
#define NET_ICMPV4_ICMP_HEADER_LENGTH 8U

/* ICMPv6 message types ZEROOS validates before dropping. */
#define NET_ICMPV6_DEST_UNREACH 1U
#define NET_ICMPV6_PACKET_TOO_BIG 2U
#define NET_ICMPV6_TIME_EXCEEDED 3U
#define NET_ICMPV6_PARAM_PROBLEM 4U
#define NET_ICMPV6_ECHO_REQUEST 128U
#define NET_ICMPV6_ECHO_REPLY 129U
#define NET_ICMPV6_ICMP_HEADER_LENGTH 8U

/*
 * Validate an ICMPv4 message (the ICMP payload after the IPv4 header).
 * `ip_source`/`ip_destination` are the enclosing IPv4 addresses (network
 * order host integers) used for the pseudo-header-free checksum rule; the
 * whole IPv4 payload must be present (ICMP is never a fragment here -
 * fragments are already dropped by net_stack_input).
 *
 * Returns 0 when the message is a well-formed ICMPv4 message of a known
 * type, 1 when it is well-formed but of a type this stack does not
 * interpret (dropped as unsupported), and -1 when it is malformed.
 * `icmp_type` is written on success.
 */
int net_icmp4_validate(const uint8_t *icmp, uint32_t length,
                       uint8_t *icmp_type_out, uint8_t *icmp_code_out);

/*
 * Validate an ICMPv6 message (the payload after the IPv6 header and any
 * extension headers). The checksum covers the IPv6 pseudo-header, so the
 * source and destination addresses are required.
 *
 * Returns 0 (known type), 1 (well-formed, unsupported type) or -1
 * (malformed, including a bad checksum). `icmp_type` is written on success.
 */
int net_icmp6_validate(const uint8_t *icmp, uint32_t length,
                       const uint8_t source[16],
                       const uint8_t destination[16],
                       uint8_t *icmp_type_out, uint8_t *icmp_code_out);

#endif
