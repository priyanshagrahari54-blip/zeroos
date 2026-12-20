/*
 * Host tests for the Ring-3 UDP socket bridge (kernel/net_socket_bridge.c).
 *
 * The bridge is compiled against a fake netif transmitter and a fake ARP
 * resolver so the full path is exercised without a NIC:
 *  - socket bind/close with generation-tagged, owner-bound handles
 *  - loopback delivery between two sockets in the table (firewall consulted)
 *  - external send through net_stack -> fake netif (valid IPv4/UDP frame)
 *  - inbound frame -> net_stack_input -> socket queue, delivered to the owner
 *  - firewall denial, unresolved next hop, bad handles and buffer sizing
 *  - process teardown closes every socket an owner still holds
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZEROOS_HOST_TEST 1
#include "net_socket_bridge.h"
#include "syscall.h"
#include "net_l2.h"
#include "net_stack.h"
#include "netif.h"
#include "kstring.h"

static int checks;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(condition);
    }
}

/* ---- fake NIC path ---- */

static struct netif fake_interface;
static int fake_attached = 1;
static int fake_tx_calls;
static uint8_t fake_tx_frame[NETIF_FRAME_MAX];
static uint16_t fake_tx_length;
static int fake_route_ok = 1;
static uint8_t fake_route_mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static const uint8_t fake_local_mac[6] = { 0x52, 0x54, 0x00, 0xaa, 0xbb, 0xcc };

static int fake_transmit(void *context, const uint8_t *frame, uint16_t length) {
    (void)context;
    if (length > sizeof(fake_tx_frame))
        return -1;
    memcpy(fake_tx_frame, frame, length);
    fake_tx_length = length;
    ++fake_tx_calls;
    return 0;
}

static uint64_t fake_lock(void *context) { (void)context; return 0; }
static void fake_unlock(void *context, uint64_t state) {
    (void)context;
    (void)state;
}

struct netif *net_nic_interface(void) { return fake_attached ? &fake_interface : 0; }
int net_nic_attached(void) { return fake_attached; }

/* Host stubs for the kernel fast PRNG used by ephemeral bind. */
static uint32_t fake_random_state = 0x13579bdfU;
int fast_random_ready(void) { return 1; }
uint64_t fast_random_u64(void) {
    /* xorshift32 is enough to vary ephemeral candidates. */
    fake_random_state ^= fake_random_state << 13;
    fake_random_state ^= fake_random_state >> 17;
    fake_random_state ^= fake_random_state << 5;
    return (uint64_t)fake_random_state * 2654435761ULL;
}
int net_nic_route_mac(uint32_t destination_ipv4, uint8_t mac_out[6]) {
    (void)destination_ipv4;
    if (!fake_route_ok)
        return -1;
    memcpy(mac_out, fake_route_mac, 6);
    return 0;
}

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint16_t get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint16_t checksum16(const uint8_t *data, uint32_t length) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i + 1 < length; i += 2)
        sum += ((uint32_t)data[i] << 8) | data[i + 1];
    if (length & 1U)
        sum += (uint32_t)data[length - 1U] << 8;
    while (sum >> 16)
        sum = (sum & 0xffffU) + (sum >> 16);
    return (uint16_t)(~sum);
}

/* Build an Ethernet/IPv4/UDP frame addressed to the local identity. */
static uint16_t build_ipv4_udp(uint8_t *frame, uint32_t src_ip, uint32_t dst_ip,
                               uint16_t sport, uint16_t dport,
                               const uint8_t *payload, uint16_t length) {
    uint8_t *ip = frame + 14;
    uint8_t *udp = ip + 20;
    uint16_t udp_len = (uint16_t)(8U + length);
    uint16_t ip_len = (uint16_t)(20U + udp_len);

    memcpy(frame, fake_local_mac, 6);
    memcpy(frame + 6, fake_route_mac, 6);
    put_be16(frame + 12, 0x0800U);
    memset(ip, 0, 20);
    ip[0] = 0x45;
    put_be16(ip + 2, ip_len);
    ip[8] = 64;
    ip[9] = 17;
    ip[12] = (uint8_t)(src_ip >> 24);
    ip[13] = (uint8_t)(src_ip >> 16);
    ip[14] = (uint8_t)(src_ip >> 8);
    ip[15] = (uint8_t)src_ip;
    ip[16] = (uint8_t)(dst_ip >> 24);
    ip[17] = (uint8_t)(dst_ip >> 16);
    ip[18] = (uint8_t)(dst_ip >> 8);
    ip[19] = (uint8_t)dst_ip;
    put_be16(ip + 10, checksum16(ip, 20));
    put_be16(udp, sport);
    put_be16(udp + 2, dport);
    put_be16(udp + 4, udp_len);
    put_be16(udp + 6, 0);
    for (uint16_t i = 0; i < length; ++i)
        udp[8 + i] = payload[i];
    /* UDP checksum over the IPv4 pseudo-header. */
    {
        uint8_t pseudo[12 + 8 + 64];
        uint16_t total = (uint16_t)(12U + udp_len);
        for (uint32_t i = 0; i < 8; ++i)
            pseudo[i] = ip[12 + i];
        pseudo[8] = 0;
        pseudo[9] = 17;
        put_be16(pseudo + 10, udp_len);
        memcpy(pseudo + 12, udp, udp_len);
        put_be16(udp + 6, checksum16(pseudo, total) ? checksum16(pseudo, total)
                                                     : 0xffffU);
    }
    return (uint16_t)(14U + ip_len);
}

int main(void) {
    uint64_t handle_a = 0, handle_b = 0, handle_c = 0;
    uint8_t payload[8] = { 'h', 'e', 'l', 'l', 'o', 'u', 'd', 'p' };
    uint8_t small[4];
    uint8_t frame[64];
    uint16_t frame_len;
    struct net_udp_receive_info info;
    uint16_t port_a = 0;
    int result;

    netif_init(&fake_interface, "net0", 1U, fake_local_mac, 1500U, 0,
               fake_transmit, fake_lock, fake_unlock);
    netif_set_link(&fake_interface, 1);

    check(net_socket_bridge_init() == 0, "bridge init");
    check(net_socket_bridge_init() == 0, "bridge init is idempotent");
    check(net_socket_bridge_debug_validate() == 0, "debug validate");

    check(net_socket_bridge_bind(0, 7000, &handle_a) == -ZEROOS_EINVAL,
          "bind rejects owner 0");

    /* ---- loopback between two owners, no IP lease required ---- */
    check(net_socket_bridge_bind(1U, 7000, &handle_a) == 0 && handle_a,
          "bind owner 1");
    check(net_socket_bridge_bind(2U, 7001, &handle_b) == 0 && handle_b,
          "bind owner 2");
    check(handle_a != handle_b, "distinct handles");

    result = net_socket_bridge_send(1U, handle_a, 0x7f000001U, 7001,
                                    payload, sizeof(payload));
    check(result == (int)sizeof(payload), "loopback send returns byte count");
    result = net_socket_bridge_receive(2U, handle_b, small, sizeof(small),
                                       &info);
    check(result == -ZEROOS_EMSGSIZE, "small buffer keeps datagram queued");
    {
        uint8_t buffer[64];
        result = net_socket_bridge_receive(2U, handle_b, buffer,
                                           sizeof(buffer), &info);
        check(result == (int)sizeof(payload), "loopback receive length");
        check(memcmp(buffer, payload, sizeof(payload)) == 0,
              "loopback payload intact");
        check(info.source_port == 7000, "loopback source port");
        check(info.source_address == 0x7f000001U, "loopback source address");
    }
    check(net_socket_bridge_receive(2U, handle_b, small, sizeof(small),
                                    &info) == -ZEROOS_EAGAIN,
          "queue is empty after receive");

    /* Owner-bound handles: another owner cannot receive or close. */
    check(net_socket_bridge_receive(1U, handle_b, small, sizeof(small),
                                    &info) == -ZEROOS_EBADF,
          "foreign owner cannot receive");
    check(net_socket_bridge_close(1U, handle_b) == -ZEROOS_EBADF,
          "foreign owner cannot close");
    check(net_socket_bridge_send(1U, handle_b, 0x7f000001U, 7000,
                                 payload, 1) == -ZEROOS_EBADF,
          "foreign owner cannot send");

    /* Stale handle after close. */
    check(net_socket_bridge_close(2U, handle_b) == 0, "close owner 2 socket");
    check(net_socket_bridge_close(2U, handle_b) == -ZEROOS_EBADF,
          "double close rejected");
    check(net_socket_bridge_bind(2U, 7001, &handle_b) == 0 && handle_b,
          "rebind same port");
    check(net_socket_bridge_close(1U, handle_a) == 0, "close owner 1 socket");
    check(net_socket_bridge_close(2U, handle_b) == 0, "close rebound socket");

    /* ---- external send path through net_stack + fake netif ---- */
    check(net_socket_bridge_bind(3U, 0, &handle_c) == 0 && handle_c,
          "ephemeral bind");
    check(net_udp_socket_lookup_port(0, 3U, handle_c, NULL) == -1,
          "lookup rejects NULL output");
    /* Without a lease the external path reports network unreachable. */
    fake_attached = 0;
    result = net_socket_bridge_send(3U, handle_c, 0xc0000201U, 53,
                                    payload, sizeof(payload));
    check(result == -ZEROOS_ENETUNREACH, "no NIC -> ENETUNREACH");
    fake_attached = 1;
    result = net_socket_bridge_send(3U, handle_c, 0xc0000201U, 53,
                                    payload, sizeof(payload));
    check(result == -ZEROOS_ENETUNREACH, "no lease -> ENETUNREACH");

    net_socket_bridge_set_ipv4(0xc000020aU);
    fake_tx_calls = 0;
    fake_route_ok = 0;
    result = net_socket_bridge_send(3U, handle_c, 0xc0000201U, 53,
                                    payload, sizeof(payload));
    check(result == -ZEROOS_EAGAIN, "unresolved ARP -> EAGAIN");
    check(fake_tx_calls == 0, "no frame transmitted without a MAC");
    fake_route_ok = 1;
    result = net_socket_bridge_send(3U, handle_c, 0xc0000201U, 53,
                                    payload, sizeof(payload));
    check(result == (int)sizeof(payload), "external send succeeds");
    check(fake_tx_calls == 1, "exactly one frame transmitted");
    check(fake_tx_length >= 14 + 20 + 8 + sizeof(payload),
          "transmitted frame length covers headers + payload");
    check(get_be16(fake_tx_frame + 12) == 0x0800U, "IPv4 ethertype");
    check(fake_tx_frame[14] == 0x45, "IPv4 version/IHL");
    check(fake_tx_frame[14 + 9] == 17, "UDP protocol");
    check(get_be16(fake_tx_frame + 14 + 20 + 2) == 53,
          "UDP destination port 53");
    check(get_be16(fake_tx_frame + 14 + 20 + 0) >= 49152,
          "UDP source port is in the ephemeral range");
    check(memcmp(fake_tx_frame + 14 + 28, payload, sizeof(payload)) == 0,
          "payload at the UDP data offset");

    /* A destination on the local address routes through loopback, not TX. */
    fake_tx_calls = 0;
    result = net_socket_bridge_send(3U, handle_c, 0xc000020aU, 53,
                                    payload, 2);
    check(result == 2 && fake_tx_calls == 0,
          "local destination uses loopback");

    /* ---- inbound frame through net_stack into the socket queue ---- */
    {
        uint8_t reply[64];
        uint16_t sport = 5300;
        uint8_t body[5] = { 'r', 'e', 'p', 'l', 'y' };

        check(net_udp_socket_lookup_port(NULL, 3U, handle_c, &port_a) == -1,
              "lookup rejects a NULL table");
        /* The bridge owns the table; the ephemeral port is discovered by
         * receiving the datagram we are about to generate from the port we
         * bind deterministically instead. Bind a known port for this check. */
        check(net_socket_bridge_close(3U, handle_c) == 0, "close ephemeral");
        check(net_socket_bridge_bind(3U, 5353, &handle_c) == 0,
              "bind known port 5353");
        port_a = 5353;
        frame_len = build_ipv4_udp(frame, 0xc0000201U, 0xc000020aU,
                                   sport, port_a, body, sizeof(body));
        net_socket_bridge_frame(frame, frame_len);
        result = net_socket_bridge_receive(3U, handle_c, reply,
                                           sizeof(reply), &info);
        check(result == (int)sizeof(body), "inbound datagram delivered");
        check(memcmp(reply, body, sizeof(body)) == 0, "inbound payload intact");
        check(info.source_port == sport, "inbound source port");
        check(info.source_address == 0xc0000201U, "inbound source address");
    }
    /* A frame with a bad UDP checksum is dropped by net_stack. */
    {
        uint8_t body[3] = { 1, 2, 3 };
        frame_len = build_ipv4_udp(frame, 0xc0000201U, 0xc000020aU,
                                   5300, port_a, body, sizeof(body));
        frame[14 + 20 + 6] ^= 0xffU;
        net_socket_bridge_frame(frame, frame_len);
        check(net_socket_bridge_receive(3U, handle_c, small, sizeof(small),
                                        &info) == -ZEROOS_EAGAIN,
              "bad UDP checksum dropped");
    }
    /* A frame addressed to another host is dropped. */
    {
        uint8_t body[3] = { 9, 9, 9 };
        frame_len = build_ipv4_udp(frame, 0xc0000201U, 0xc0000299U,
                                   5300, port_a, body, sizeof(body));
        net_socket_bridge_frame(frame, frame_len);
        check(net_socket_bridge_receive(3U, handle_c, small, sizeof(small),
                                        &info) == -ZEROOS_EAGAIN,
              "foreign destination dropped");
    }
    /* A datagram for an unbound port is counted and dropped. */
    {
        uint8_t body[3] = { 7, 7, 7 };
        frame_len = build_ipv4_udp(frame, 0xc0000201U, 0xc000020aU,
                                   5300, 9999, body, sizeof(body));
        net_socket_bridge_frame(frame, frame_len);
        check(net_socket_bridge_receive(3U, handle_c, small, sizeof(small),
                                        &info) == -ZEROOS_EAGAIN,
              "unbound port dropped");
    }

    /* ---- ephemeral binds are unique and valid ---- */
    {
        uint64_t handles[15];
        for (uint32_t i = 0; i < 15U; ++i) {
            check(net_socket_bridge_bind(4U, 0, &handles[i]) == 0,
                  "ephemeral bind in range");
            check(handles[i] != 0, "handle non-zero");
            for (uint32_t j = 0; j < i; ++j)
                check(handles[i] != handles[j], "ephemeral handles distinct");
        }
        /* Owner teardown closes every socket for that owner. */
        check(net_socket_bridge_close_owner(4U) == 15,
              "owner teardown closes all 15 sockets");
        check(net_socket_bridge_close(4U, handles[0]) == -ZEROOS_EBADF,
              "closed by teardown");
        check(net_socket_bridge_close_owner(4U) == 0,
              "second teardown closes nothing");
    }

    /* ---- Section N: PMTU - a datagram above the path MTU is EMSGSIZE ---- */
    {
        uint64_t dh = 0;
        static uint8_t big[600];

        check(net_socket_bridge_bind(12U, 42000, &dh) == 0,
              "pmtu socket bound");
        fake_interface.mtu = 600;
        memset(big, 'p', sizeof(big));
        check(net_socket_bridge_send(12U, dh, 0xc0000201U, 53, big,
                                     sizeof(big)) == -ZEROOS_EMSGSIZE,
              "payload above interface MTU returns EMSGSIZE");
        fake_interface.mtu = 1500;
        check(net_socket_bridge_close(12U, dh) == 0, "pmtu socket closed");
    }

    /* ---- Section N: one firewall for every datagram path ---- */
    {
        uint64_t da = 0, db = 0;
        uint8_t buffer[64];
        struct zd_fw *fw = net_socket_bridge_firewall();
        struct zd_fw_rule deny_udp = {
            .dir = ZD_FW_OUT, .proto = ZD_FW_UDP, .action = ZD_FW_DENY
        };
        uint32_t n;

        check(fw != 0, "bridge exposes its live firewall");
        check(net_socket_bridge_bind(10U, 41000, &da) == 0 &&
              net_socket_bridge_bind(11U, 41001, &db) == 0,
              "bypass-test sockets bound");
        n = fw->rule_count;
        check(n >= 2 && net_fw_add(fw, &deny_udp, 1) == 0,
              "deny-out rule added at the head");
        /* Loopback send is refused by the outbound rule (no alternate path). */
        check(net_socket_bridge_send(10U, da, 0x7f000001U, 41001,
                                     payload, sizeof(payload)) ==
                  -ZEROOS_EACCES,
              "deny-out also blocks loopback");
        check(net_socket_bridge_receive(11U, db, buffer, sizeof(buffer),
                                        &info) == -ZEROOS_EAGAIN,
              "denied loopback datagram not queued");
        /* External send is refused by the same rule. */
        fake_route_ok = 1;
        check(net_socket_bridge_send(10U, da, 0xc0000201U, 53,
                                     payload, sizeof(payload)) ==
                  -ZEROOS_EACCES,
              "deny-out blocks external send");
        check(net_fw_remove(fw, fw->rules[0].id) == 0,
              "deny-out rule removed");
        /* Inbound frame is denied by an inbound deny at the head. */
        {
            struct zd_fw_rule deny_in = {
                .dir = ZD_FW_IN, .proto = ZD_FW_UDP, .action = ZD_FW_DENY
            };
            uint8_t frame3[64];
            uint16_t frame3_len;
            uint8_t body[4] = { 'd', 'e', 'n', 'y' };

            check(net_fw_add(fw, &deny_in, 1) == 0,
                  "deny-in rule added at the head");
            frame3_len = build_ipv4_udp(frame3, 0xc0000201U, 0xc000020aU,
                                        5300, 41001, body, sizeof(body));
            net_socket_bridge_frame(frame3, frame3_len);
            check(net_socket_bridge_receive(11U, db, buffer, sizeof(buffer),
                                            &info) == -ZEROOS_EAGAIN,
                  "deny-in blocks the inbound frame path");
            check(net_fw_remove(fw, fw->rules[0].id) == 0,
                  "deny-in rule removed");
        }
        /* With the default policy back, both paths work again. */
        check(net_socket_bridge_send(10U, da, 0x7f000001U, 41001,
                                     payload, sizeof(payload)) ==
                  (int)sizeof(payload),
              "loopback works after rule removal");
        check(net_socket_bridge_receive(11U, db, buffer, sizeof(buffer),
                                        &info) == (int)sizeof(payload),
              "loopback datagram queued after rule removal");
        check(net_socket_bridge_close(10U, da) == 0 &&
              net_socket_bridge_close(11U, db) == 0,
              "bypass-test sockets closed");
    }

    /* ---- validation edges ---- */
    check(net_socket_bridge_bind(5U, 7000, NULL) == -ZEROOS_EINVAL,
          "bind rejects NULL handle");
    check(net_socket_bridge_send(3U, handle_c, 0, 53, payload, 1) ==
          -ZEROOS_EINVAL, "send rejects zero destination");
    check(net_socket_bridge_send(3U, handle_c, 0xffffffffU, 53, payload, 1) ==
          -ZEROOS_EINVAL, "send rejects broadcast destination");
    check(net_socket_bridge_send(3U, handle_c, 0xc0000201U, 0, payload, 1) ==
          -ZEROOS_EINVAL, "send rejects zero port");
    check(net_socket_bridge_send(3U, handle_c, 0xc0000201U, 53, NULL, 4) ==
          -ZEROOS_EINVAL, "send rejects NULL payload");
    check(net_socket_bridge_receive(3U, handle_c, NULL, 8, &info) ==
          -ZEROOS_EINVAL, "receive rejects NULL buffer");
    check(net_socket_bridge_receive(3U, handle_c, small, 0, &info) ==
          -ZEROOS_EINVAL, "receive rejects zero capacity");
    check(net_socket_bridge_close(3U, handle_c) == 0, "final close");

    printf("net-socket-bridge-test: checks=%d PASS\n", checks);
    return 0;
}
