#include "net_icmp.h"

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t fold_sum(uint32_t sum) {
    while (sum >> 16)
        sum = (sum & 0xffffU) + (sum >> 16);
    return sum;
}

static uint32_t sum_bytes(uint32_t sum, const uint8_t *bytes,
                          uint32_t length) {
    uint32_t i = 0;
    while (i + 1U < length) {
        sum += ((uint32_t)bytes[i] << 8) | bytes[i + 1U];
        i += 2U;
    }
    if (i < length)
        sum += (uint32_t)bytes[i] << 8;
    return fold_sum(sum);
}

/* RFC 792: the checksum covers the entire ICMP message starting at the
 * type byte. The reserved byte at offset 1 must be zero for every type
 * except the echo pair (identifier/sequence occupy those bytes) and the
 * parameter-problem message (offset 1 is the pointer, so it is data). */
static int icmp4_checksum_ok(const uint8_t *icmp, uint32_t length) {
    return fold_sum(sum_bytes(0, icmp, length)) == 0xffffU;
}

int net_icmp4_validate(const uint8_t *icmp, uint32_t length,
                       uint8_t *icmp_type_out, uint8_t *icmp_code_out) {
    if (!icmp || length < NET_ICMPV4_ICMP_HEADER_LENGTH)
        return -1;
    if (!icmp4_checksum_ok(icmp, length))
        return -1;
    uint8_t type = icmp[0];
    uint8_t code = icmp[1];
    switch (type) {
    case NET_ICMPV4_ECHO_REPLY:
    case NET_ICMPV4_ECHO_REQUEST:
        /* Echo: code must be zero; the 4-byte identifier/sequence is
         * unconstrained payload framing. */
        if (code != 0)
            return -1;
        break;
    case NET_ICMPV4_DEST_UNREACH:
        /* RFC 792 defines codes 0..15; the 4 unused bytes at offset 4 are
         * header data and must be zero for the standard codes. */
        if (code > 15U)
            return -1;
        if (icmp[4] || icmp[5] || icmp[6] || icmp[7])
            return -1;
        if (length < NET_ICMPV4_ICMP_HEADER_LENGTH + 8U)
            return -1; /* must quote at least the original 8-byte header */
        break;
    case NET_ICMPV4_TIME_EXCEEDED:
        if (code > 1U)
            return -1;
        if (icmp[4] || icmp[5] || icmp[6] || icmp[7])
            return -1;
        if (length < NET_ICMPV4_ICMP_HEADER_LENGTH + 8U)
            return -1;
        break;
    case NET_ICMPV4_PARAM_PROBLEM:
        if (code != 0)
            return -1;
        if (length < NET_ICMPV4_ICMP_HEADER_LENGTH + 8U)
            return -1;
        break;
    default:
        if (icmp_type_out)
            *icmp_type_out = type;
        if (icmp_code_out)
            *icmp_code_out = code;
        return 1; /* well-formed unknown type: dropped as unsupported */
    }
    if (icmp_type_out)
        *icmp_type_out = type;
    if (icmp_code_out)
        *icmp_code_out = code;
    return 0;
}

static uint32_t pseudo6_sum(const uint8_t source[16],
                            const uint8_t destination[16],
                            uint32_t length) {
    uint32_t sum = 0;
    uint8_t tail[8];
    tail[0] = (uint8_t)(length >> 24);
    tail[1] = (uint8_t)(length >> 16);
    tail[2] = (uint8_t)(length >> 8);
    tail[3] = (uint8_t)length;
    tail[4] = 0;
    tail[5] = 0;
    tail[6] = 0;
    tail[7] = 58U; /* IPv6 next header value for ICMPv6 */
    sum = sum_bytes(sum, source, 16U);
    sum = sum_bytes(sum, destination, 16U);
    sum = sum_bytes(sum, tail, sizeof(tail));
    return sum;
}

int net_icmp6_validate(const uint8_t *icmp, uint32_t length,
                       const uint8_t source[16],
                       const uint8_t destination[16],
                       uint8_t *icmp_type_out, uint8_t *icmp_code_out) {
    if (!icmp || !source || !destination ||
        length < NET_ICMPV6_ICMP_HEADER_LENGTH)
        return -1;
    uint32_t sum = pseudo6_sum(source, destination, length);
    sum = sum_bytes(sum, icmp, length);
    if (fold_sum(sum) != 0xffffU)
        return -1;
    /* RFC 4443: the checksum field may not be zero on the wire. */
    if (be16(icmp + 2U) == 0)
        return -1;
    uint8_t type = icmp[0];
    uint8_t code = icmp[1];
    switch (type) {
    case NET_ICMPV6_ECHO_REQUEST:
    case NET_ICMPV6_ECHO_REPLY:
        if (code != 0)
            return -1;
        break;
    case NET_ICMPV6_DEST_UNREACH:
        if (code > 6U)
            return -1;
        if (icmp[4] || icmp[5] || icmp[6] || icmp[7])
            return -1;
        if (length < NET_ICMPV6_ICMP_HEADER_LENGTH + 8U)
            return -1;
        break;
    case NET_ICMPV6_PACKET_TOO_BIG:
        if (code != 0)
            return -1;
        if (be16(icmp + 4U) < 1280U)
            return -1; /* MTU field below the IPv6 minimum link MTU */
        if (length < NET_ICMPV6_ICMP_HEADER_LENGTH + 8U)
            return -1;
        break;
    case NET_ICMPV6_TIME_EXCEEDED:
        if (code > 1U)
            return -1;
        if (icmp[4] || icmp[5] || icmp[6] || icmp[7])
            return -1;
        if (length < NET_ICMPV6_ICMP_HEADER_LENGTH + 8U)
            return -1;
        break;
    case NET_ICMPV6_PARAM_PROBLEM:
        if (code > 2U)
            return -1;
        if (length < NET_ICMPV6_ICMP_HEADER_LENGTH + 8U)
            return -1;
        break;
    default:
        if (icmp_type_out)
            *icmp_type_out = type;
        if (icmp_code_out)
            *icmp_code_out = code;
        return 1;
    }
    if (icmp_type_out)
        *icmp_type_out = type;
    if (icmp_code_out)
        *icmp_code_out = code;
    return 0;
}
