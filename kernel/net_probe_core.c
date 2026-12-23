/*
 * Pure wire helpers for the guest network probe: DNS query builder,
 * TCP SYN frame builder, and the two reply classifiers used by the
 * ZEROOS_TEST_NET_PROBE state machine in net_nic.c. See net_probe_core.h.
 */
#include "net_probe_core.h"

#include "kstring.h"

static void probe_put_be16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void probe_put_be32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint16_t probe_get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint16_t probe_checksum_finish(uint32_t sum) {
    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFU);
}

static uint32_t probe_sum16(const uint8_t *data, uint32_t length,
                             uint32_t sum) {
    uint32_t i = 0;

    for (; i + 1U < length; i += 2U)
        sum += ((uint32_t)data[i] << 8) | data[i + 1U];
    if (i < length)
        sum += (uint32_t)data[i] << 8;
    return sum;
}

static uint16_t probe_ip_checksum(const uint8_t *data, uint32_t length) {
    return probe_checksum_finish(probe_sum16(data, length, 0));
}

/* TCP checksum over the IPv4 pseudo-header plus the segment, with the
 * checksum field treated as zero by the caller. A zero result is sent
 * as 0xFFFF so it is never confused with "no checksum" (UDP-only). */
static uint16_t probe_tcp_checksum(uint32_t source, uint32_t destination,
                                    const uint8_t *segment, uint32_t length) {
    uint32_t sum = 0;
    uint16_t value;

    sum += (source >> 16) & 0xFFFFU;
    sum += source & 0xFFFFU;
    sum += (destination >> 16) & 0xFFFFU;
    sum += destination & 0xFFFFU;
    sum += 6U;
    sum += length;
    sum += probe_sum16(segment, length, 0);
    value = probe_checksum_finish(sum);
    return value ? value : 0xFFFFU;
}

static int probe_name_char_ok(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-';
}

int net_probe_build_dns_query(uint8_t *out, uint32_t capacity, uint16_t id,
                               const char *name) {
    uint32_t wire_length = 12U + 1U + 4U;
    uint32_t pos = 12U;
    uint32_t i = 0;
    uint32_t labels;

    if (!out || !name || name[0] == '\0')
        return -1;
    /* First pass: validate the dotted name and size the wire form so a
     * malformed name never produces a partial packet. The label count is
     * bounded: every label costs at least 2 wire bytes under the 255-byte
     * cap checked below, so 128 iterations always suffice. */
    for (labels = 0; labels < 128U; ++labels) {
        uint32_t label_start = i;
        uint32_t label_length = 0;

        while (name[i] != '\0' && name[i] != '.') {
            if (!probe_name_char_ok(name[i]))
                return -1;
            ++label_length;
            ++i;
            if (label_length > 63U)
                return -1;
        }
        if (label_length == 0U)
            return -1;
        if (name[label_start] == '-' ||
            name[label_start + label_length - 1U] == '-')
            return -1;
        wire_length += label_length + 1U;
        if (wire_length > 255U)
            return -1;
        if (name[i] == '\0')
            break;
        ++i; /* dot separator */
        if (name[i] == '\0' || name[i] == '.')
            return -1;
    }
    if (capacity < wire_length)
        return -1;

    memset(out, 0, 12U);
    probe_put_be16(out + 0U, id);
    probe_put_be16(out + 2U, 0x0100U); /* RD set, standard query */
    probe_put_be16(out + 4U, 1U);      /* QDCOUNT */
    i = 0;
    for (labels = 0; labels < 128U; ++labels) {
        uint32_t label_start = i;
        uint32_t label_length = 0;

        while (name[i] != '\0' && name[i] != '.') {
            ++label_length;
            ++i;
        }
        out[pos++] = (uint8_t)label_length;
        memcpy(out + pos, name + label_start, label_length);
        pos += label_length;
        if (name[i] == '\0')
            break;
        ++i;
    }
    out[pos++] = 0U;
    probe_put_be16(out + pos, 1U); /* QTYPE A */
    probe_put_be16(out + pos + 2U, 1U); /* QCLASS IN */
    pos += 4U;
    return (int)pos;
}

int net_probe_build_tcp_syn(uint8_t *frame, uint32_t capacity,
                             const uint8_t source_mac[6],
                             const uint8_t destination_mac[6],
                             uint32_t source_ipv4, uint32_t destination_ipv4,
                             uint16_t source_port, uint16_t destination_port,
                             uint32_t sequence) {
    uint8_t *ip;
    uint8_t *tcp;
    uint32_t i;

    if (!frame || !source_mac || !destination_mac || capacity < 54U ||
        !source_ipv4 || !destination_ipv4 || !source_port ||
        !destination_port)
        return -1;
    for (i = 0; i < 6U; ++i) {
        frame[i] = destination_mac[i];
        frame[6U + i] = source_mac[i];
    }
    probe_put_be16(frame + 12U, 0x0800U);
    ip = frame + 14U;
    memset(ip, 0, 20U);
    ip[0] = 0x45U;
    probe_put_be16(ip + 2U, 40U);
    probe_put_be16(ip + 4U, 0x2A2AU);
    probe_put_be16(ip + 6U, 0x4000U);
    ip[8] = 64U;
    ip[9] = 6U;
    probe_put_be32(ip + 12U, source_ipv4);
    probe_put_be32(ip + 16U, destination_ipv4);
    probe_put_be16(ip + 10U, probe_ip_checksum(ip, 20U));
    tcp = ip + 20U;
    memset(tcp, 0, 20U);
    probe_put_be16(tcp + 0U, source_port);
    probe_put_be16(tcp + 2U, destination_port);
    probe_put_be32(tcp + 4U, sequence);
    tcp[12] = 0x50U; /* data offset 5 words, no options */
    tcp[13] = (uint8_t)NET_PROBE_TCP_FLAG_SYN;
    probe_put_be16(tcp + 14U, 8192U);
    probe_put_be16(tcp + 16U,
                   probe_tcp_checksum(source_ipv4, destination_ipv4, tcp, 20U));
    return 54;
}

int net_probe_classify_dns_reply(const uint8_t *payload, uint32_t length,
                                  uint16_t expected_id,
                                  struct dns_summary *summary_out) {
    struct dns_summary summary;
    int rc = dns_validate_message(payload, length, &summary);

    if (rc != 0)
        return -1;
    if (!summary.response || summary.id != expected_id)
        return -2;
    if (summary_out)
        *summary_out = summary;
    return 0;
}

int net_probe_classify_tcp_reply(const uint8_t *segment, uint32_t length,
                                  uint16_t expected_peer_port,
                                  uint16_t expected_local_port,
                                  uint8_t *flags_out) {
    uint32_t header_length;

    if (!segment || !flags_out || length < 20U)
        return -1;
    if (probe_get_be16(segment + 0U) != expected_peer_port ||
        probe_get_be16(segment + 2U) != expected_local_port)
        return -1;
    header_length = (uint32_t)(segment[12] >> 4) * 4U;
    if (header_length < 20U || header_length > length)
        return -1;
    *flags_out = segment[13];
    return 0;
}

int net_probe_tcp_reply_accepted(uint8_t flags) {
    if ((flags & (NET_PROBE_TCP_FLAG_SYN | NET_PROBE_TCP_FLAG_ACK)) ==
            (NET_PROBE_TCP_FLAG_SYN | NET_PROBE_TCP_FLAG_ACK))
        return 1;
    if ((flags & (NET_PROBE_TCP_FLAG_RST | NET_PROBE_TCP_FLAG_ACK)) ==
            (NET_PROBE_TCP_FLAG_RST | NET_PROBE_TCP_FLAG_ACK))
        return 1;
    return 0;
}
