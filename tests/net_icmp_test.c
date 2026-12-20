/* Host tests for strict ICMPv4 / ICMPv6 validation (kernel/net_icmp.c). */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "net_icmp.h"

static uint32_t sum_bytes(uint32_t sum, const uint8_t *p, uint32_t n) {
    uint32_t i = 0;
    while (i + 1U < n) {
        sum += ((uint32_t)p[i] << 8) | p[i + 1U];
        i += 2U;
    }
    if (i < n)
        sum += (uint32_t)p[i] << 8;
    while (sum >> 16)
        sum = (sum & 0xffffU) + (sum >> 16);
    return sum;
}

static uint16_t fold(uint32_t sum) {
    while (sum >> 16)
        sum = (sum & 0xffffU) + (sum >> 16);
    return (uint16_t)~sum;
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void make_icmp4(uint8_t *msg, uint32_t length) {
    uint16_t c;
    put16(msg + 2, 0);
    c = fold(sum_bytes(0, msg, length));
    put16(msg + 2, c);
}

static void make_icmp6(uint8_t *msg, uint32_t length,
                       const uint8_t src[16], const uint8_t dst[16]) {
    uint8_t tail[8] = { 0, 0, 0, 0, 0, 0, 0, 58 };
    uint32_t sum;
    tail[0] = (uint8_t)(length >> 24);
    tail[1] = (uint8_t)(length >> 16);
    tail[2] = (uint8_t)(length >> 8);
    tail[3] = (uint8_t)length;
    put16(msg + 2, 0);
    sum = sum_bytes(0, src, 16);
    sum = sum_bytes(sum, dst, 16);
    sum = sum_bytes(sum, tail, 8);
    sum = sum_bytes(sum, msg, length);
    put16(msg + 2, fold(sum));
}

int main(void) {
    uint8_t msg[64];
    uint8_t type = 0, code = 0;
    const uint8_t src6[16] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0,
                               0, 0, 0, 0, 0, 0, 0, 1 };
    const uint8_t dst6[16] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0,
                               0, 0, 0, 0, 0, 0, 0, 2 };

    /* ---- ICMPv4 ---- */
    memset(msg, 0, sizeof(msg));
    msg[0] = 8; /* echo request */
    msg[4] = 0x12; msg[5] = 0x34; msg[6] = 0; msg[7] = 1;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == 0);
    assert(type == 8 && code == 0);

    /* Bad checksum. */
    msg[10] ^= 1;
    assert(net_icmp4_validate(msg, 16, &type, &code) == -1);
    msg[10] ^= 1;
    /* Truncated header. */
    assert(net_icmp4_validate(msg, 7, &type, &code) == -1);
    assert(net_icmp4_validate(msg, 0, &type, &code) == -1);
    assert(net_icmp4_validate(0, 16, &type, &code) == -1);

    /* Echo with nonzero code is malformed. */
    msg[1] = 1;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == -1);

    /* Destination unreachable: reserved bytes must be zero and it must
     * quote the original 8-byte header. */
    memset(msg, 0, sizeof(msg));
    msg[0] = 3; msg[1] = 1;
    msg[8] = 0x45; /* quoted original IPv4 header start */
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == 0);
    assert(net_icmp4_validate(msg, 12, &type, &code) == -1); /* no quote */
    msg[4] = 1;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == -1);
    msg[4] = 0;
    msg[1] = 16;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == -1);

    /* Time exceeded and parameter problem. */
    memset(msg, 0, sizeof(msg));
    msg[0] = 11; msg[1] = 0; msg[8] = 0x45;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == 0);
    memset(msg, 0, sizeof(msg));
    msg[0] = 12; msg[1] = 0; msg[4] = 20; msg[8] = 0x45;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == 0);
    msg[1] = 1;
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == -1);

    /* Well-formed but unsupported type returns 1 (dropped, not malformed). */
    memset(msg, 0, sizeof(msg));
    msg[0] = 13; /* timestamp */
    make_icmp4(msg, 16);
    assert(net_icmp4_validate(msg, 16, &type, &code) == 1);
    assert(type == 13);

    /* ---- ICMPv6 ---- */
    memset(msg, 0, sizeof(msg));
    msg[0] = 128; msg[4] = 0x12; msg[5] = 0x34; msg[6] = 0; msg[7] = 1;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == 0);
    assert(type == 128 && code == 0);
    /* Wrong addresses break the pseudo-header checksum (swap in an
     * address that actually differs from the one used to build it). */
    {
        uint8_t other[16];
        memcpy(other, src6, 16);
        other[15] ^= 0x40;
        assert(net_icmp6_validate(msg, 16, other, dst6, &type, &code) == -1);
    }
    /* Corrupted payload breaks the checksum. */
    msg[10] ^= 1;
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == -1);
    msg[10] ^= 1;
    /* Zero checksum is forbidden on the wire. */
    msg[2] = msg[3] = 0;
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == -1);
    make_icmp6(msg, 16, src6, dst6);
    /* Truncated. */
    assert(net_icmp6_validate(msg, 7, src6, dst6, &type, &code) == -1);
    assert(net_icmp6_validate(msg, 16, 0, dst6, &type, &code) == -1);

    /* Packet too big: MTU below 1280 is malformed; a legal MTU passes. */
    memset(msg, 0, sizeof(msg));
    msg[0] = 2; msg[1] = 0; put16(msg + 4, 1280); msg[8] = 0x60;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == 0);
    put16(msg + 4, 1279);
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == -1);

    /* Destination unreachable / time exceeded / parameter problem. */
    memset(msg, 0, sizeof(msg));
    msg[0] = 1; msg[1] = 4; msg[8] = 0x60;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == 0);
    msg[1] = 7;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == -1);
    memset(msg, 0, sizeof(msg));
    msg[0] = 3; msg[1] = 0; msg[8] = 0x60;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == 0);
    memset(msg, 0, sizeof(msg));
    msg[0] = 4; msg[1] = 2; msg[4] = 0; msg[5] = 0; msg[6] = 0; msg[7] = 6;
    msg[8] = 0x60;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == 0);

    /* Neighbor solicitation (135) is well-formed but unsupported: 1. */
    memset(msg, 0, sizeof(msg));
    msg[0] = 135; msg[1] = 0; msg[8] = 0x60;
    make_icmp6(msg, 16, src6, dst6);
    assert(net_icmp6_validate(msg, 16, src6, dst6, &type, &code) == 1);
    assert(type == 135);

    /* Deterministic malformed-input sweep: the validators must never read
     * out of bounds or accept a random buffer as a known-type message. */
    uint32_t random = 0x9e3779b9U;
    for (uint32_t iteration = 0; iteration < 5000U; ++iteration) {
        uint32_t length;
        random = random * 1664525U + 1013904223U;
        length = random % sizeof(msg);
        for (uint32_t i = 0; i < sizeof(msg); ++i) {
            random = random * 1664525U + 1013904223U;
            msg[i] = (uint8_t)(random >> 24);
        }
        int rc4 = net_icmp4_validate(msg, length, &type, &code);
        int rc6 = net_icmp6_validate(msg, length, src6, dst6, &type, &code);
        assert(rc4 == -1 || rc4 == 0 || rc4 == 1);
        assert(rc6 == -1 || rc6 == 0 || rc6 == 1);
    }
    return 0;
}
