/*
 * Host checks for the guest network probe wire core (kernel/net_probe_core.c):
 * the DNS query builder, the TCP SYN frame builder, and both reply
 * classifiers, including malformed/mismatched reply rejection.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/net_probe_core.h"

static int checks;

#define CHECK(cond) do { ++checks; assert(cond); } while (0)

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/* Build a well-formed DNS response for example.com: one A answer whose
 * name is the compression pointer to the question, TTL 60, 203.0.113.7. */
static uint32_t build_dns_reply(uint8_t *msg, uint16_t id, uint8_t rcode,
                                uint16_t rdlength) {
    uint8_t *p = msg;

    memset(p, 0, 12);
    p[0] = (uint8_t)(id >> 8);
    p[1] = (uint8_t)id;
    p[2] = 0x81U; /* QR + RD */
    p[3] = rcode;
    p[5] = 1U;    /* QDCOUNT */
    p[7] = 1U;    /* ANCOUNT */
    p += 12;
    *p++ = 7U;
    memcpy(p, "example", 7);
    p += 7;
    *p++ = 3U;
    memcpy(p, "com", 3);
    p += 3;
    *p++ = 0U;
    *p++ = 0U;
    *p++ = 1U; /* QTYPE A */
    *p++ = 0U;
    *p++ = 1U; /* QCLASS IN */
    *p++ = 0xC0U;
    *p++ = 0x0CU; /* answer name -> question */
    *p++ = 0U;
    *p++ = 1U; /* TYPE A */
    *p++ = 0U;
    *p++ = 1U; /* CLASS IN */
    *p++ = 0U;
    *p++ = 0U;
    *p++ = 0U;
    *p++ = 60U; /* TTL */
    *p++ = (uint8_t)(rdlength >> 8);
    *p++ = (uint8_t)rdlength;
    *p++ = 203U;
    *p++ = 0U;
    *p++ = 113U;
    *p++ = 7U;
    return (uint32_t)(p - msg);
}

static uint32_t fold_sum(const uint8_t *data, uint32_t length) {
    uint32_t sum = 0;
    uint32_t i;

    for (i = 0; i + 1U < length; i += 2U)
        sum += ((uint32_t)data[i] << 8) | data[i + 1U];
    if (i < length)
        sum += (uint32_t)data[i] << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);
    return sum;
}

int main(void) {
    uint8_t query[128];
    uint8_t frame[128];
    struct dns_summary summary;
    int length;
    static const uint8_t src_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    static const uint8_t dst_mac[6] = {0x52, 0x55, 0x0a, 0x00, 0x02, 0x02};

    /* --- DNS query builder: exact wire shape --- */
    length = net_probe_build_dns_query(query, sizeof(query), 0x1234U,
                                       "example.com");
    CHECK(length == 29);
    CHECK(rd16(query + 0) == 0x1234U);
    CHECK(rd16(query + 2) == 0x0100U);
    CHECK(rd16(query + 4) == 1U && rd16(query + 6) == 0U &&
          rd16(query + 8) == 0U && rd16(query + 10) == 0U);
    CHECK(query[12] == 7U && memcmp(query + 13, "example", 7) == 0);
    CHECK(query[20] == 3U && memcmp(query + 21, "com", 3) == 0);
    CHECK(query[24] == 0U && rd16(query + 25) == 1U && rd16(query + 27) == 1U);
    CHECK(dns_validate_message(query, (uint32_t)length, &summary) == 0 &&
          !summary.response && summary.questions == 1U);

    /* Builder rejects malformed names and short buffers fail closed. */
    CHECK(net_probe_build_dns_query(query, sizeof(query), 1, "") == -1);
    CHECK(net_probe_build_dns_query(query, sizeof(query), 1, ".example.com") == -1);
    CHECK(net_probe_build_dns_query(query, sizeof(query), 1, "example..com") == -1);
    CHECK(net_probe_build_dns_query(query, sizeof(query), 1, "example.com.") == -1);
    CHECK(net_probe_build_dns_query(query, sizeof(query), 1, "-bad.com") == -1);
    CHECK(net_probe_build_dns_query(query, sizeof(query), 1, "bad_.com") == -1);
    CHECK(net_probe_build_dns_query(query, 10, 1, "example.com") == -1);
    CHECK(net_probe_build_dns_query(NULL, sizeof(query), 1, "example.com") == -1);
    {
        char long_label[80];

        memset(long_label, 'a', sizeof(long_label) - 1U);
        long_label[sizeof(long_label) - 1U] = '\0';
        CHECK(net_probe_build_dns_query(query, sizeof(query), 1, long_label) == -1);
    }

    /* --- DNS reply classifier --- */
    {
        uint8_t reply[128];
        uint32_t reply_length = build_dns_reply(reply, 0x1234U, 0, 4);

        CHECK(net_probe_classify_dns_reply(reply, reply_length, 0x1234U,
                                           &summary) == 0);
        CHECK(summary.response == 1U && summary.answers == 1U &&
              summary.rcode == 0U && summary.id == 0x1234U);
        /* Wrong transaction id: well-formed but not ours. */
        CHECK(net_probe_classify_dns_reply(reply, reply_length, 0x1235U,
                                           &summary) == -2);
        /* Truncated and over-long messages are malformed. */
        CHECK(net_probe_classify_dns_reply(reply, reply_length - 1U, 0x1234U,
                                           &summary) == -1);
        CHECK(net_probe_classify_dns_reply(reply, reply_length + 1U, 0x1234U,
                                           &summary) == -1);
        /* A query is not a reply even with the right id. */
        CHECK(net_probe_classify_dns_reply(query, (uint32_t)length, 0x1234U,
                                           &summary) == -2);
        CHECK(net_probe_classify_dns_reply(NULL, reply_length, 0x1234U,
                                           &summary) == -1);
        /* RDLENGTH beyond the message must not validate. */
        reply_length = build_dns_reply(reply, 0x1234U, 0, 40);
        CHECK(net_probe_classify_dns_reply(reply, reply_length, 0x1234U,
                                           &summary) == -1);
    }

    /* --- TCP SYN builder --- */
    length = net_probe_build_tcp_syn(frame, sizeof(frame), src_mac, dst_mac,
                                     0x0A00020FU, NET_PROBE_TCP_PEER_IPV4,
                                     NET_PROBE_TCP_SOURCE_PORT,
                                     NET_PROBE_TCP_PEER_PORT, 0xC001D00DU);
    CHECK(length == 54);
    CHECK(frame[12] == 0x08U && frame[13] == 0x00U); /* EtherType IPv4 */
    CHECK(memcmp(frame + 0, dst_mac, 6) == 0);
    CHECK(memcmp(frame + 6, src_mac, 6) == 0);
    CHECK(frame[14] == 0x45U && rd16(frame + 16) == 40U);
    CHECK(frame[23] == 6U); /* protocol TCP */
    CHECK(fold_sum(frame + 14, 20) == 0xFFFFU); /* IPv4 header checksum */
    CHECK(rd16(frame + 34) == NET_PROBE_TCP_SOURCE_PORT);
    CHECK(rd16(frame + 36) == NET_PROBE_TCP_PEER_PORT);
    CHECK(frame[38] == 0xC0U && frame[39] == 0x01U &&
          frame[40] == 0xD0U && frame[41] == 0x0DU); /* seq */
    CHECK(frame[46] == 0x50U);                     /* data offset 5 */
    CHECK(frame[47] == (uint8_t)NET_PROBE_TCP_FLAG_SYN);
    {
        uint8_t pseudo_segment[32];

        memcpy(pseudo_segment + 0, frame + 26, 8); /* src+dst addresses */
        pseudo_segment[8] = 0U;
        pseudo_segment[9] = 6U;
        pseudo_segment[10] = 0U;
        pseudo_segment[11] = 20U;
        memcpy(pseudo_segment + 12, frame + 34, 20); /* TCP segment */
        CHECK(fold_sum(pseudo_segment, sizeof(pseudo_segment)) == 0xFFFFU);
    }
    CHECK(net_probe_build_tcp_syn(frame, 12, src_mac, dst_mac, 0x0A00020FU,
                                  NET_PROBE_TCP_PEER_IPV4,
                                  NET_PROBE_TCP_SOURCE_PORT,
                                  NET_PROBE_TCP_PEER_PORT, 1U) == -1);
    CHECK(net_probe_build_tcp_syn(frame, sizeof(frame), NULL, dst_mac,
                                  0x0A00020FU, NET_PROBE_TCP_PEER_IPV4,
                                  NET_PROBE_TCP_SOURCE_PORT,
                                  NET_PROBE_TCP_PEER_PORT, 1U) == -1);
    CHECK(net_probe_build_tcp_syn(frame, sizeof(frame), src_mac, dst_mac, 0,
                                  NET_PROBE_TCP_PEER_IPV4,
                                  NET_PROBE_TCP_SOURCE_PORT,
                                  NET_PROBE_TCP_PEER_PORT, 1U) == -1);

    /* --- TCP reply classifier --- */
    {
        uint8_t segment[20];
        uint8_t flags = 0;

        memset(segment, 0, sizeof(segment));
        segment[0] = (uint8_t)(NET_PROBE_TCP_PEER_PORT >> 8);
        segment[1] = (uint8_t)NET_PROBE_TCP_PEER_PORT;
        segment[2] = (uint8_t)(NET_PROBE_TCP_SOURCE_PORT >> 8);
        segment[3] = (uint8_t)NET_PROBE_TCP_SOURCE_PORT;
        segment[12] = 0x50U;
        segment[13] = (uint8_t)(NET_PROBE_TCP_FLAG_RST |
                                NET_PROBE_TCP_FLAG_ACK);
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment),
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == 0);
        CHECK(flags == (NET_PROBE_TCP_FLAG_RST | NET_PROBE_TCP_FLAG_ACK));
        CHECK(net_probe_tcp_reply_accepted(flags) == 1);

        segment[13] = (uint8_t)(NET_PROBE_TCP_FLAG_SYN |
                                NET_PROBE_TCP_FLAG_ACK);
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment),
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == 0);
        CHECK(net_probe_tcp_reply_accepted(flags) == 1);

        segment[13] = (uint8_t)NET_PROBE_TCP_FLAG_ACK;
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment),
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == 0);
        CHECK(net_probe_tcp_reply_accepted(flags) == 0);

        segment[13] = (uint8_t)NET_PROBE_TCP_FLAG_SYN;
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment),
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == 0);
        CHECK(net_probe_tcp_reply_accepted(flags) == 0);

        /* Wrong peer port, short segment, bogus data offset all reject. */
        segment[13] = (uint8_t)(NET_PROBE_TCP_FLAG_SYN |
                                NET_PROBE_TCP_FLAG_ACK);
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment), 80U,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == -1);
        CHECK(net_probe_classify_tcp_reply(segment, 10U,
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == -1);
        segment[12] = 0xF0U;
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment),
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == -1);
        segment[12] = 0x10U;
        CHECK(net_probe_classify_tcp_reply(segment, sizeof(segment),
                                           NET_PROBE_TCP_PEER_PORT,
                                           NET_PROBE_TCP_SOURCE_PORT,
                                           &flags) == -1);
    }

    printf("net-probe-test: %d checks passed\n", checks);
    return 0;
}
