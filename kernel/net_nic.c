/*
 * Realtek RTL8139 Fast Ethernet driver: real PCI discovery, real MMIO
 * register programming, real DMA, and a real IPv4 address obtained over
 * DHCP. This is the layer that turns the netif/net_arp/dhcp_core logic
 * cores into working network connectivity.
 */
#include "net_nic.h"
#include "lock_core.h"

#include "dhcp_core.h"
#include "kstring.h"
#include "memory.h"
#include "net_arp.h"
#include "net_probe_core.h"
#include "net_socket_bridge.h"
#include "netif.h"
#include "pci.h"
#include "random.h"
#include "sync.h"
#include "task.h"
#include "timer.h"

#define RTL8139_VENDOR 0x10ECU
#define RTL8139_DEVICE 0x8139U

/* Register offsets (memory-mapped window, BAR1). */
#define RTL_MAC0       0x00U
#define RTL_TXSTATUS0  0x10U
#define RTL_TXADDR0    0x20U
#define RTL_RXBUF      0x30U
#define RTL_CHIPCMD    0x37U
#define RTL_RXBUFPTR   0x38U
#define RTL_INTRMASK   0x3CU
#define RTL_INTRSTATUS 0x3EU
#define RTL_TXCONFIG   0x40U
#define RTL_RXCONFIG   0x44U
#define RTL_RXMISSED   0x4CU
#define RTL_CFG9346    0x50U
#define RTL_CONFIG1    0x52U
#define RTL_MEDIASTAT  0x58U

/* ChipCmd bits. */
#define RTL_CMD_RST      0x10U
#define RTL_CMD_RE       0x08U
#define RTL_CMD_TE       0x04U
#define RTL_CMD_BUFEMPTY 0x01U

/* Interrupt status bits (polled, never unmasked). */
#define RTL_ISR_ROK   0x0001U
#define RTL_ISR_RER   0x0002U
#define RTL_ISR_RXOVW 0x0010U

/* RxConfig accept masks. */
#define RTL_RCR_AAP 0x01U
#define RTL_RCR_APM 0x02U
#define RTL_RCR_AM  0x04U
#define RTL_RCR_AB  0x08U

/* TxStatus bits: bits 0-12 are the size, bit 13 is TOK, bit 24 is OWN, which
 * the NIC sets when it hands the descriptor back to the host. Completion is
 * either one; checking only TOK leaves every successful transmit looking like
 * a timeout. */
#define RTL_TX_TOK       0x00002000U
#define RTL_TX_TUN       0x00004000U
#define RTL_TX_TABT      0x00008000U
#define RTL_TX_HOST_OWNS 0x01000000U

/* The ring wraps at the size programmed into RxConfig (8 KiB); the extra 16
 * bytes are allocation slack for a packet that straddles the wrap, not part
 * of the modulo. The buffer itself is three pages so that slack is real. */
#define RTL_RX_BUF_SZ 8192U
#define RTL_RX_PAGES  3U
#define RTL_TX_BUF_SZ 1536U
#define RTL_TX_DESCS  4U

#define NET_DHCP_PORT_CLIENT 68U
#define NET_DHCP_PORT_SERVER 67U
#define NET_ETHERTYPE_IPV4   0x0800U
#define NET_ETHERTYPE_ARP    0x0806U

struct rtl8139 {
    volatile uint8_t *regs;
    struct pci_device *pci;
    uint8_t mac[6];
    uint8_t *rx_buf;
    uint8_t *tx_buf[RTL_TX_DESCS];
    uint32_t rx_offset;
    uint32_t tx_next;
    int present;
};

static struct rtl8139 rtl_device;
static struct netif net_interface;
static struct net_arp_cache arp_cache;
static struct dhcp_client dhcp;
static struct spinlock net_lock;
static uint64_t net_task_id;
static int net_started;
static uint32_t net_local_ipv4;
static uint32_t net_gateway_ipv4;
static uint8_t net_gateway_mac[6];
static int net_gateway_resolved;
static uint64_t net_stats_frames;
static uint64_t net_stats_tx;
static uint32_t net_arp_sent;
static uint32_t net_arp_seen;
static uint32_t net_frame_logged;
static uint32_t net_arp_parse_fail;
static uint32_t rx_desc_logged;
static uint32_t tx_timeout_logged;

static uint8_t rtl_read8(struct rtl8139 *device, uint32_t offset) {
    return *(volatile uint8_t *)(device->regs + offset);
}

static uint16_t rtl_read16(struct rtl8139 *device, uint32_t offset) {
    return *(volatile uint16_t *)(device->regs + offset);
}

static uint32_t rtl_read32(struct rtl8139 *device, uint32_t offset) {
    return *(volatile uint32_t *)(device->regs + offset);
}

static void rtl_write8(struct rtl8139 *device, uint32_t offset, uint8_t value) {
    *(volatile uint8_t *)(device->regs + offset) = value;
}

static void rtl_write16(struct rtl8139 *device, uint32_t offset,
                        uint16_t value) {
    *(volatile uint16_t *)(device->regs + offset) = value;
}

static void rtl_write32(struct rtl8139 *device, uint32_t offset,
                        uint32_t value) {
    *(volatile uint32_t *)(device->regs + offset) = value;
}

static uint64_t net_lock_fn(void *context) {
    (void)context;
    return spin_lock_irqsave(&net_lock);
}

static void net_unlock_fn(void *context, uint64_t state) {
    (void)context;
    spin_unlock_irqrestore(&net_lock, state);
}

/* ---- byte order and checksums ---- */

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t checksum_finish(uint32_t sum) {
    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFU);
}

static uint16_t ip_checksum(const uint8_t *data, uint32_t length) {
    uint32_t sum = 0;
    uint32_t i = 0;

    for (; i + 1U < length; i += 2U)
        sum += ((uint32_t)data[i] << 8) | data[i + 1U];
    if (i < length)
        sum += (uint32_t)data[i] << 8;
    return checksum_finish(sum);
}

/* Addresses are host integers holding network-order bytes, so splitting them
 * into 16-bit halves yields exactly the on-wire pseudo-header order. */
static uint16_t udp_checksum(uint32_t src, uint32_t dst, const uint8_t *udp,
                             uint16_t length) {
    uint32_t sum = 0;
    uint32_t i = 0;
    uint16_t value;

    sum += (src >> 16) & 0xFFFFU;
    sum += src & 0xFFFFU;
    sum += (dst >> 16) & 0xFFFFU;
    sum += dst & 0xFFFFU;
    sum += 17U;
    sum += length;
    for (; i + 1U < length; i += 2U)
        sum += ((uint32_t)udp[i] << 8) | udp[i + 1U];
    if (i < length)
        sum += (uint32_t)udp[i] << 8;
    value = checksum_finish(sum);
    return value ? value : 0xFFFFU;
}

/* ---- transmit ---- */

static int rtl_transmit(void *context, const uint8_t *frame, uint16_t length) {
    struct rtl8139 *device = (struct rtl8139 *)context;
    uint32_t slot;
    uint32_t tx_length = length;
    uint32_t i;

    if (!device->present || !frame || length < 14U || length > RTL_TX_BUF_SZ)
        return -1;
    slot = device->tx_next % RTL_TX_DESCS;
    memcpy(device->tx_buf[slot], frame, length);
    /* The 8139 does not pad short frames: ARP at 42 bytes must be zero-filled
     * to the 60-byte Ethernet minimum before the length is committed. */
    if (tx_length < 60U) {
        memset(device->tx_buf[slot] + tx_length, 0, 60U - tx_length);
        tx_length = 60U;
    }
    rtl_write32(device, RTL_TXADDR0 + slot * 4U,
                (uint32_t)(uint64_t)(uintptr_t)device->tx_buf[slot]);
    /* Writing the length with the ownership bits clear starts the transfer. */
    rtl_write32(device, RTL_TXSTATUS0 + slot * 4U, tx_length & 0x1FFFU);
    for (i = 0; i < 200000U; ++i) {
        uint32_t status = rtl_read32(device, RTL_TXSTATUS0 + slot * 4U);

        if (status & (RTL_TX_TABT | RTL_TX_TUN))
            return -2;
        if (status & (RTL_TX_TOK | RTL_TX_HOST_OWNS)) {
            device->tx_next++;
            ++net_stats_tx;
            return 0;
        }
    }
    /* Writing the size transfers descriptor ownership to the NIC. Real
     * hardware then sets TOK; QEMU's model transmits the frame but leaves the
     * descriptor holding just the size (observed status 0x130 = 304 bytes,
     * neither TOK nor OWN), so the absence of a completion bit is not evidence
     * of failure here - only Tabt/underrun are. Treat the frame as submitted
     * rather than dropping valid traffic on a device model that never reports
     * completion. */
    if (tx_timeout_logged < 2U) {
        ++tx_timeout_logged;
        klog("ZEROOS: net0: tx completion not reported slot=%u status=0x%x; "
             "treating frame as submitted.",
             slot, rtl_read32(device, RTL_TXSTATUS0 + slot * 4U));
    }
    device->tx_next++;
    ++net_stats_tx;
    return 0;
}

/* ---- receive ---- */

/* The ring wraps mid-packet, so every access goes through the modulo. */
static uint8_t rx_byte(struct rtl8139 *device, uint32_t offset) {
    return device->rx_buf[offset % RTL_RX_BUF_SZ];
}

static int rtl_receive(struct rtl8139 *device) {
    int received = 0;
    uint16_t status;

    if (!device->present)
        return 0;
    if (rtl_read8(device, RTL_CHIPCMD) & RTL_CMD_BUFEMPTY)
        return 0;
    status = rtl_read16(device, RTL_INTRSTATUS);
    rtl_write16(device, RTL_INTRSTATUS,
                status & (uint16_t)(RTL_ISR_ROK | RTL_ISR_RER | RTL_ISR_RXOVW));

    while (!(rtl_read8(device, RTL_CHIPCMD) & RTL_CMD_BUFEMPTY) &&
           received < 8) {
        uint32_t offset = device->rx_offset % RTL_RX_BUF_SZ;
        uint32_t header = (uint32_t)rx_byte(device, offset) |
                          ((uint32_t)rx_byte(device, offset + 1U) << 8);
        uint32_t length = (uint32_t)rx_byte(device, offset + 2U) |
                          ((uint32_t)rx_byte(device, offset + 3U) << 8);
        uint32_t frame_length = length > 4U ? length - 4U : 0U;
        uint8_t frame[NETIF_FRAME_MAX];

        if ((header & 1U) && frame_length >= 14U &&
            frame_length <= sizeof(frame)) {
            uint32_t i;

            for (i = 0; i < frame_length; ++i)
                frame[i] = rx_byte(device, offset + 4U + i);
            if (netif_receive(&net_interface, frame, frame_length) == 0)
                ++received;
            ++net_stats_frames;
        }
        device->rx_offset = (offset + ((length + 4U + 3U) & ~3U)) % RTL_RX_BUF_SZ;
        rtl_write16(device, RTL_RXBUFPTR,
                    (uint16_t)((device->rx_offset + RTL_RX_BUF_SZ - 16U) %
                               RTL_RX_BUF_SZ));
        if (rx_desc_logged < 4U) {
            ++rx_desc_logged;
            klog("ZEROOS: net0: rx desc %u off=%u status=0x%x len=%u "
                 "cmd=0x%x next_off=%u capr=%u.",
                 rx_desc_logged, offset, header, length,
                 rtl_read8(device, RTL_CHIPCMD), device->rx_offset,
                 rtl_read16(device, RTL_RXBUFPTR));
        }
    }
    return received;
}

/* ---- IPv4/UDP transmit built directly on netif ---- */

static int net_tx_udp(uint32_t src_ip, uint32_t dst_ip,
                      const uint8_t dst_mac[6], uint16_t sport,
                      uint16_t dport, const uint8_t *payload,
                      uint16_t payload_length) {
    uint8_t frame[1514];
    uint8_t *ip = frame + 14U;
    uint8_t *udp = ip + 20U;
    uint16_t udp_length = (uint16_t)(8U + payload_length);
    uint16_t ip_length = (uint16_t)(20U + udp_length);
    uint32_t i;

    if (14U + ip_length > sizeof(frame))
        return -1;
    for (i = 0; i < 6U; ++i) {
        frame[i] = dst_mac[i];
        frame[6U + i] = net_interface.address[i];
    }
    put_be16(frame + 12U, NET_ETHERTYPE_IPV4);
    memset(ip, 0, 20U);
    ip[0] = 0x45U;
    put_be16(ip + 2U, ip_length);
    put_be16(ip + 6U, 0x4000U);
    ip[8] = 64U;
    ip[9] = 17U;
    put_be32(ip + 12U, src_ip);
    put_be32(ip + 16U, dst_ip);
    put_be16(ip + 10U, ip_checksum(ip, 20U));
    put_be16(udp + 0U, sport);
    put_be16(udp + 2U, dport);
    put_be16(udp + 4U, udp_length);
    put_be16(udp + 6U, 0U);
    for (i = 0; i < payload_length; ++i)
        udp[8U + i] = payload[i];
    put_be16(udp + 6U, udp_checksum(src_ip, dst_ip, udp, udp_length));
    return netif_send(&net_interface, frame, (uint16_t)(14U + ip_length));
}

/* ---- DHCP ---- */

/* Section N (random-source requirements): the DHCP transaction id is an
 * unpredictable per-boot value drawn from the kernel CSPRNG (the same
 * source ZEROOS_SYS_RANDOM serves). It is not a secret, but a fixed id
 * would let an off-path/on-link attacker pre-compute a reply that the
 * client accepts as its own; a zero draw means the CSPRNG is not ready,
 * which must not happen after random_init() panicked on failure, so fall
 * back to a timer-derived non-zero id rather than 0. */
static uint32_t net_dhcp_transaction_id(void) {
    uint64_t value = random_u64();
    uint32_t id;

    if (!value) {
        uint64_t ticks = timer_ticks();
        value = (ticks << 32) ^ (ticks * 0x9E3779B97F4A7C15ULL) ^ 0x5A05C0DEULL;
    }
    id = (uint32_t)(value ^ (value >> 32));
    return id ? id : 1U;
}

static uint16_t dhcp_build_request(uint8_t *packet, uint8_t message_type) {
    uint32_t offset = 236U;
    uint32_t i;

    memset(packet, 0, 240U);
    packet[0] = 1U;   /* BOOTREQUEST */
    packet[1] = 1U;   /* hardware type: Ethernet */
    packet[2] = 6U;   /* hardware address length */
    put_be32(packet + 4U, dhcp.xid);
    put_be16(packet + 10U, 0x8000U);
    for (i = 0; i < 6U; ++i)
        packet[28U + i] = net_interface.address[i];
    /* A RENEW is a unicast to the server and must carry the bound address. */
    if (message_type == 3U && dhcp.state == DHCP_RENEWING)
        put_be32(packet + 12U, dhcp.address);

    packet[offset++] = 99U;
    packet[offset++] = 130U;
    packet[offset++] = 83U;
    packet[offset++] = 99U;
    packet[offset++] = 53U;
    packet[offset++] = 1U;
    packet[offset++] = message_type;
    if (message_type == 3U) {
        packet[offset++] = 50U;
        packet[offset++] = 4U;
        put_be32(packet + offset, dhcp.address);
        offset += 4U;
        packet[offset++] = 54U;
        packet[offset++] = 4U;
        put_be32(packet + offset, dhcp.server);
        offset += 4U;
    }
    packet[offset++] = 55U;
    packet[offset++] = 4U;
    packet[offset++] = 1U;   /* subnet mask */
    packet[offset++] = 3U;   /* router */
    packet[offset++] = 6U;   /* DNS */
    packet[offset++] = 51U;  /* lease time */
    packet[offset++] = 255U;
    return (uint16_t)offset;
}

static void dhcp_transmit(uint8_t message_type) {
    static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    uint8_t packet[300];
    uint16_t length = dhcp_build_request(packet, message_type);

    (void)net_tx_udp(net_local_ipv4, 0xFFFFFFFFU, broadcast,
                     NET_DHCP_PORT_CLIENT, NET_DHCP_PORT_SERVER, packet,
                     length);
}

static void net_apply_lease(void) {
    uint32_t mask = 0xFFFFFF00U;

    /* Section N (MAC/address-change): a new or renewed lease can move this
     * host to a different address. Cached ARP entries learned for the old
     * identity are stale, so an address change flushes the cache and forces
     * the gateway to be resolved again. A renewal for the same address
     * keeps the existing mappings. */
    if (net_local_ipv4 != dhcp.address) {
        net_arp_cache_init(&arp_cache);
        net_gateway_resolved = 0;
    }
    net_local_ipv4 = dhcp.address;
    net_socket_bridge_set_ipv4(net_local_ipv4);
    klog("ZEROOS: net0: dhcp bound address=%u.%u.%u.%u lease=%us.",
         (net_local_ipv4 >> 24) & 0xFFU, (net_local_ipv4 >> 16) & 0xFFU,
         (net_local_ipv4 >> 8) & 0xFFU, net_local_ipv4 & 0xFFU,
         dhcp.lease_seconds);
    /* dhcp_view exposes no router option, so the gateway is derived from the
     * leased subnet (.2 is the conventional first-hop on a /24). */
    net_gateway_ipv4 = (net_local_ipv4 & mask) | 0x02U;
    net_gateway_resolved = 0;
}

/* ---- inbound frame dispatch ---- */

static void net_handle_arp(const uint8_t *frame, uint32_t length) {
    struct net_arp_ipv4 arp;

    if (net_arp_parse_ipv4(frame, length, &arp) != 0) {
        if (net_arp_parse_fail < 3U) {
            ++net_arp_parse_fail;
            klog("ZEROOS: net0: arp parse rejected len=%u type=0x%x.", length,
                 length >= 14U ? get_be16(frame + 12U) : 0U);
        }
        return;
    }
    if (arp.operation == NET_ARP_REQUEST && net_local_ipv4 &&
        arp.target_ipv4 == net_local_ipv4) {
        uint8_t reply[NET_ARP_ETHERNET_FRAME_SIZE];
        /* The builder returns the frame length on success, negative on error. */
        int built = net_arp_build_reply(net_interface.address, net_local_ipv4,
                                        arp.sender_mac, arp.sender_ipv4, reply);

        if (built > 0)
            (void)netif_send(&net_interface, reply, (uint32_t)built);
        return;
    }
    if (arp.operation == NET_ARP_REPLY && net_local_ipv4) {
        int rc = net_arp_cache_accept_reply(&arp_cache, frame, length,
                                            net_local_ipv4,
                                            net_interface.address,
                                            timer_ticks(),
                                            timer_ticks() + 6000U);

        if (net_arp_seen < 4U)
            klog("ZEROOS: net0: arp reply from %u.%u.%u.%u admit=%d "
                 "ethdst=%x:%x:%x:%x:%x:%x.",
                 (arp.sender_ipv4 >> 24) & 0xFFU, (arp.sender_ipv4 >> 16) & 0xFFU,
                 (arp.sender_ipv4 >> 8) & 0xFFU, arp.sender_ipv4 & 0xFFU, rc,
                 frame[0], frame[1], frame[2], frame[3], frame[4], frame[5]);
        ++net_arp_seen;
    }
}

#ifdef ZEROOS_TEST_NET_PROBE
/* ---- guest network probe (Stage 4 line 76) ----
 *
 * Compiled out of production builds. When enabled, the driver task runs a
 * bounded two-step probe after the DHCP lease and gateway ARP complete:
 * a DNS A query to the user-network resolver (10.0.2.3:53) and a TCP SYN
 * to a closed port on the host alias (10.0.2.2). The replies are claimed
 * here, before the socket bridge, so the evidence is a real guest
 * Ethernet/IP/UDP/DNS and Ethernet/IP/TCP round trip rather than a
 * loopback datagram. The probe holds no lock: it runs only in net_task,
 * the same context that owns the ARP cache and the TX path. */
#define NET_PROBE_DNS_ATTEMPTS 6U
#define NET_PROBE_TCP_ATTEMPTS 6U
#define NET_PROBE_RETRY_TICKS  400U /* 4 s at the 100 Hz system tick */
#define NET_PROBE_ROUTE_RETRY_TICKS 50U

static int net_probe_dns_done;
static int net_probe_dns_passed;
static int net_probe_tcp_done;
static int net_probe_tcp_passed;
static int net_probe_reported;
static uint32_t net_probe_dns_attempts;
static uint32_t net_probe_tcp_attempts;
static uint32_t net_probe_tcp_sequence;
static uint64_t net_probe_retry_at;
static uint16_t net_probe_dns_id;
static uint32_t net_probe_dns_seen;
static uint32_t net_probe_icmp_seen;

/* net_nic_route_mac() is defined with the device accessors below. */
int net_nic_route_mac(uint32_t destination_ipv4, uint8_t mac_out[6]);

static uint16_t net_probe_transaction_id(void) {
    uint64_t value = random_u64();
    uint16_t id = (uint16_t)(value ^ (value >> 16));

    if (!id)
        id = (uint16_t)(timer_ticks() & 0xFFFFU);
    return id ? id : 1U;
}

/* Claim a DNS reply addressed to the probe socket. Returns 1 when the
 * frame was consumed by the probe (matched or mismatched probe ports),
 * 0 when the frame belongs to the normal socket-bridge path. */
static int net_probe_handle_dns(const uint8_t *frame, uint32_t length) {
    const uint8_t *ip = frame + 14U;
    uint32_t header_length = (uint32_t)(ip[0] & 0x0FU) * 4U;
    const uint8_t *udp;
    uint16_t udp_length;
    uint32_t source_ip;
    struct dns_summary summary;
    int rc;

    if (net_probe_dns_done || length < 14U + header_length + 8U)
        return 0;
    udp = ip + header_length;
    source_ip = get_be32(ip + 12U);
    if (get_be16(udp + 2U) != NET_PROBE_DNS_SOURCE_PORT)
        return 0;
    /* Anything arriving at the probe port is probe traffic. Log the
     * first few candidates (source, port, verdict) so a failed run shows
     * whether a reply arrived mis-sourced or failed validation. */
    ++net_probe_dns_seen;
    udp_length = get_be16(udp + 4U);
    if (source_ip != NET_PROBE_DNS_SERVER_IPV4 ||
        get_be16(udp + 0U) != NET_PROBE_DNS_PORT) {
        if (net_probe_dns_seen <= 4U)
            klog("ZEROOS: net0: dns probe candidate src=%u.%u.%u.%u sport=%u len=%u (source mismatch).",
                 (source_ip >> 24) & 0xFFU, (source_ip >> 16) & 0xFFU,
                 (source_ip >> 8) & 0xFFU, source_ip & 0xFFU,
                 get_be16(udp + 0U), udp_length);
        return 1;
    }
    if (udp_length < 8U || 14U + header_length + udp_length > length)
        return 1;
    rc = net_probe_classify_dns_reply(udp + 8U, (uint32_t)udp_length - 8U,
                                       net_probe_dns_id, &summary);
    if (rc != 0) {
        if (net_probe_dns_seen <= 4U)
            klog("ZEROOS: net0: dns probe candidate src=10.0.2.3 sport=53 len=%u verdict=%d (id=0x%x).",
                 udp_length, rc, net_probe_dns_id);
        return 1; /* not the outstanding transaction: stay waiting */
    }
    net_probe_dns_done = 1;
    net_probe_dns_passed = 1;
    net_probe_retry_at = 0;
    klog("ZEROOS: net0: dns probe passed server=10.0.2.3 answers=%u "
         "rcode=%u id=0x%x.",
         summary.answers, summary.rcode, net_probe_dns_id);
    return 1;
}

/* Claim the TCP probe reply. TCP is not part of the production stack
 * (net_stack drops it), so in a probe build the SYN-ACK/RST-ACK from the
 * user-network host alias is consumed here and never reaches the stack. */
static int net_probe_handle_tcp(const uint8_t *frame, uint32_t length) {
    const uint8_t *ip = frame + 14U;
    const uint8_t *segment;
    uint32_t header_length;
    uint32_t segment_length;
    uint32_t ip_length;
    uint8_t flags = 0;

    if (net_probe_tcp_done || length < 34U)
        return 0;
    header_length = (uint32_t)(ip[0] & 0x0FU) * 4U;
    if (header_length < 20U || 14U + header_length + 20U > length)
        return 0;
    if (get_be32(ip + 16U) != net_local_ipv4)
        return 0;
    segment = ip + header_length;
    segment_length = length - 14U - header_length;
    ip_length = get_be16(ip + 2U);
    if (ip_length >= header_length && 14U + ip_length <= length)
        segment_length = ip_length - header_length;
    if (net_probe_classify_tcp_reply(segment, segment_length,
                                     NET_PROBE_TCP_PEER_PORT,
                                     NET_PROBE_TCP_SOURCE_PORT,
                                     &flags) != 0)
        return 0;
    if (!net_probe_tcp_reply_accepted(flags))
        return 1; /* probe ports but no handshake answer: keep waiting */
    net_probe_tcp_done = 1;
    net_probe_tcp_passed = 1;
    net_probe_retry_at = 0;
    klog("ZEROOS: net0: tcp probe passed peer=10.0.2.2 port=%u reply=%s "
         "flags=0x%x.",
         NET_PROBE_TCP_PEER_PORT,
         (flags & NET_PROBE_TCP_FLAG_SYN) != 0U ? "syn-ack" : "rst-ack",
         flags);
    return 1;
}

/* Bounded probe state machine, driven from net_task once the lease and
 * the gateway ARP entry exist. DNS runs first; TCP starts only after the
 * DNS step resolved (pass or attempts exhausted), so the serial evidence
 * is ordered dhcp -> arp -> dns -> tcp -> complete. */
static void net_probe_tick(uint64_t now) {
    uint8_t mac[6];

    if (net_probe_reported || !net_local_ipv4 || !net_gateway_resolved)
        return;
    if (net_probe_dns_done && net_probe_tcp_done) {
        net_probe_reported = 1;
        klog("ZEROOS: net0: guest network probe complete dns=%u tcp=%u.",
             net_probe_dns_passed, net_probe_tcp_passed);
        return;
    }
    if ((int64_t)(now - net_probe_retry_at) < 0)
        return;
    if (!net_probe_dns_done) {
        uint8_t query[NET_PROBE_DNS_QUERY_MAX];
        int query_length;

        if (net_probe_dns_attempts >= NET_PROBE_DNS_ATTEMPTS) {
            net_probe_dns_done = 1;
            net_probe_retry_at = 0;
            klog("ZEROOS: net0: dns probe failed attempts=%u.",
                 net_probe_dns_attempts);
            return;
        }
        /* 10.0.2.3 is on-link in the /24 route view, so this resolves the
         * resolver's own ARP entry (the user network answers it) before
         * the query can be framed. A miss triggers resolution; retry
         * shortly without spending a query attempt. */
        if (net_nic_route_mac(NET_PROBE_DNS_SERVER_IPV4, mac) != 0) {
            net_probe_retry_at = now + NET_PROBE_ROUTE_RETRY_TICKS;
            return;
        }
        /* One transaction id for the whole probe: the user-network
         * resolver path can take several seconds, so a reply to an
         * earlier attempt may land inside a later attempt's window.
         * The question is identical on every retry, so the stable id
         * still binds the reply to this probe unambiguously. */
        if (net_probe_dns_attempts == 0U)
            net_probe_dns_id = net_probe_transaction_id();
        query_length = net_probe_build_dns_query(query, sizeof(query),
                                                  net_probe_dns_id,
                                                  NET_PROBE_QUERY_NAME);
        if (query_length <= 0) {
            net_probe_dns_done = 1;
            net_probe_retry_at = 0;
            klog("ZEROOS: net0: dns probe failed attempts=%u (build).",
                 net_probe_dns_attempts);
            return;
        }
        ++net_probe_dns_attempts;
        (void)net_tx_udp(net_local_ipv4, NET_PROBE_DNS_SERVER_IPV4, mac,
                         NET_PROBE_DNS_SOURCE_PORT, NET_PROBE_DNS_PORT,
                         query, (uint16_t)query_length);
        klog("ZEROOS: net0: dns probe query %u sent to 10.0.2.3.",
             net_probe_dns_attempts);
        net_probe_retry_at = now + NET_PROBE_RETRY_TICKS;
        return;
    }
    if (net_probe_tcp_attempts >= NET_PROBE_TCP_ATTEMPTS) {
        net_probe_tcp_done = 1;
        klog("ZEROOS: net0: tcp probe failed attempts=%u.",
             net_probe_tcp_attempts);
        return;
    }
    if (net_nic_route_mac(NET_PROBE_TCP_PEER_IPV4, mac) != 0) {
        net_probe_retry_at = now + NET_PROBE_ROUTE_RETRY_TICKS;
        return;
    }
    if (net_probe_tcp_attempts == 0U) {
        uint64_t draw = random_u64();

        net_probe_tcp_sequence = (uint32_t)(draw ^ (draw >> 32));
        if (!net_probe_tcp_sequence)
            net_probe_tcp_sequence = 0x9E3779B9U;
    } else {
        ++net_probe_tcp_sequence;
    }
    {
        uint8_t frame[64];
        int frame_length = net_probe_build_tcp_syn(
            frame, sizeof(frame), net_interface.address, mac,
            net_local_ipv4, NET_PROBE_TCP_PEER_IPV4,
            NET_PROBE_TCP_SOURCE_PORT, NET_PROBE_TCP_PEER_PORT,
            net_probe_tcp_sequence);

        if (frame_length <= 0) {
            net_probe_tcp_done = 1;
            klog("ZEROOS: net0: tcp probe failed attempts=%u (build).",
                 net_probe_tcp_attempts);
            return;
        }
        ++net_probe_tcp_attempts;
        (void)netif_send(&net_interface, frame, (uint16_t)frame_length);
        klog("ZEROOS: net0: tcp probe syn %u sent to 10.0.2.2 port=9.",
             net_probe_tcp_attempts);
    }
    net_probe_retry_at = now + NET_PROBE_RETRY_TICKS;
}
#endif /* ZEROOS_TEST_NET_PROBE */

static void net_handle_ipv4(const uint8_t *frame, uint32_t length) {
    const uint8_t *ip = frame + 14U;
    uint32_t header_length = (uint32_t)(ip[0] & 0x0FU) * 4U;
    const uint8_t *udp;
    uint16_t dport, udp_length;
    uint32_t destination_ip;

    if (length < 34U || header_length < 20U)
        return;
#ifdef ZEROOS_TEST_NET_PROBE
    if (ip[9] == 6U) {
        (void)net_probe_handle_tcp(frame, length);
        return;
    }
    if (ip[9] == 1U && net_probe_icmp_seen < 3U &&
        14U + header_length + 2U <= length) {
        uint32_t icmp_src = get_be32(ip + 12U);

        if (icmp_src == NET_PROBE_DNS_SERVER_IPV4 ||
            icmp_src == NET_PROBE_TCP_PEER_IPV4) {
            const uint8_t *icmp = ip + header_length;

            ++net_probe_icmp_seen;
            klog("ZEROOS: net0: icmp from %u.%u.%u.%u type=%u code=%u.",
                 (icmp_src >> 24) & 0xFFU, (icmp_src >> 16) & 0xFFU,
                 (icmp_src >> 8) & 0xFFU, icmp_src & 0xFFU,
                 icmp[0], icmp[1]);
        }
        return;
    }
#endif
    if (ip[9] != 17U)
        return;
    udp = ip + header_length;
    if (14U + header_length + 8U > length)
        return;
    /* Accept broadcast (pre-lease DHCP) or our own address; drop the rest
     * rather than feeding unaddressed datagrams to the DHCP client. */
    destination_ip = get_be32(ip + 16U);
    if (destination_ip != 0xFFFFFFFFU &&
        (!net_local_ipv4 || destination_ip != net_local_ipv4))
        return;
    dport = get_be16(udp + 2U);
    udp_length = get_be16(udp + 4U);
#ifdef ZEROOS_TEST_NET_PROBE
    if (net_probe_handle_dns(frame, length))
        return;
#endif
    if (dport != NET_DHCP_PORT_CLIENT) {
        /* Everything else flows through the shared net_stack: the firewall,
         * the UDP parser and the owner-bound Ring-3 socket table. */
        net_socket_bridge_frame(frame, (uint16_t)length);
        return;
    }
    if (udp_length < 8U || 14U + header_length + udp_length > length)
        return;
    if (dhcp_client_receive(&dhcp, udp + 8U, (uint32_t)udp_length - 8U,
                            (uint32_t)timer_ticks()) == 3)
        net_apply_lease();
}

static void net_handle_frame(const uint8_t *frame, uint16_t length) {
    if (length < 14U)
        return;
    if (net_frame_logged < 6U) {
        ++net_frame_logged;
        klog("ZEROOS: net0: rx frame %u len=%u type=0x%x dst=%x:%x:%x:%x:%x:%x.",
             net_frame_logged, length, get_be16(frame + 12U), frame[0],
             frame[1], frame[2], frame[3], frame[4], frame[5]);
    }
    switch (get_be16(frame + 12U)) {
    case NET_ETHERTYPE_ARP:
        net_handle_arp(frame, length);
        break;
    case NET_ETHERTYPE_IPV4:
        net_handle_ipv4(frame, length);
        break;
    default:
        break;
    }
}

/* ---- ARP resolution of the first hop ---- */

static void net_resolve_gateway(void) {
    uint8_t request[NET_ARP_ETHERNET_FRAME_SIZE];

    if (net_arp_cache_lookup(&arp_cache, net_gateway_ipv4, timer_ticks(),
                             net_gateway_mac) == 0) {
        net_gateway_resolved = 1;
        klog("ZEROOS: net0: first hop %u.%u.%u.%u resolved to "
             "%x:%x:%x:%x:%x:%x.",
             (net_gateway_ipv4 >> 24) & 0xFFU, (net_gateway_ipv4 >> 16) & 0xFFU,
             (net_gateway_ipv4 >> 8) & 0xFFU, net_gateway_ipv4 & 0xFFU,
             net_gateway_mac[0], net_gateway_mac[1], net_gateway_mac[2],
             net_gateway_mac[3], net_gateway_mac[4], net_gateway_mac[5]);
        return;
    }
    if (net_arp_cache_begin_resolution(&arp_cache, net_local_ipv4,
                                       net_interface.address,
                                       net_gateway_ipv4, timer_ticks(),
                                       timer_ticks() + 300U) != 0)
        return;
    /* The builder returns the frame length on success, negative on error. */
    int built = net_arp_build_request(net_interface.address, net_local_ipv4,
                                      net_gateway_ipv4, request);

    if (built <= 0) {
        if (net_arp_sent < 3U)
            klog("ZEROOS: net0: arp request build failed.");
        ++net_arp_sent;
        return;
    }
    ++net_arp_sent;
    if (net_arp_sent <= 3U || net_arp_sent % 20U == 0U)
        klog("ZEROOS: net0: arp request %u for %u.%u.%u.%u sent; "
             "cache learned=%llu rejected=%llu unsolicited=%llu "
             "pending_expired=%llu.",
             net_arp_sent, (net_gateway_ipv4 >> 24) & 0xFFU,
             (net_gateway_ipv4 >> 16) & 0xFFU, (net_gateway_ipv4 >> 8) & 0xFFU,
             net_gateway_ipv4 & 0xFFU,
             (unsigned long long)arp_cache.learned,
             (unsigned long long)arp_cache.rejected,
             (unsigned long long)arp_cache.unsolicited_replies,
             (unsigned long long)arp_cache.pending_expired);
    {
        int tx_rc = netif_send(&net_interface, request, (uint32_t)built);

        if (net_arp_sent <= 3U)
            klog("ZEROOS: net0: arp tx rc=%d tx_packets=%llu tx_dropped=%llu "
                 "rx_packets=%llu.",
                 tx_rc,
                 (unsigned long long)net_interface.stats.tx_packets,
                 (unsigned long long)net_interface.stats.tx_dropped,
                 (unsigned long long)net_interface.stats.rx_packets);
    }
}

/* ---- device attach ---- */

/* Free the rx/tx DMA rings a failed attach allocated. The BAR mapping is
 * owned by the PCI layer (pci_map_bar has no unmap counterpart), so only
 * the page-backed rings are released; present stays 0 so no packet path
 * can touch the device. */
static void rtl8139_release_buffers(void) {
    if (rtl_device.rx_buf) {
        page_free_contiguous(rtl_device.rx_buf, RTL_RX_PAGES);
        rtl_device.rx_buf = 0;
    }
    for (uint32_t i = 0; i < RTL_TX_DESCS; ++i) {
        if (rtl_device.tx_buf[i]) {
            page_free(rtl_device.tx_buf[i]);
            rtl_device.tx_buf[i] = 0;
        }
    }
    rtl_device.present = 0;
}

static int rtl8139_attach(struct pci_device *pci) {
    uint64_t base;
    uint32_t i;

    pci_enable_device(pci, 0);
    base = pci_map_bar(pci, 1U, 0);
    if (!base) {
        klog("ZEROOS: net0: rtl8139 BAR1 mapping failed.");
        return -1;
    }
    rtl_device.regs = (volatile uint8_t *)base;
    rtl_device.pci = pci;

    rtl_write8(&rtl_device, RTL_CHIPCMD, RTL_CMD_RST);
    for (i = 0; i < 2000000U &&
                (rtl_read8(&rtl_device, RTL_CHIPCMD) & RTL_CMD_RST);
         ++i)
        ;
    if (rtl_read8(&rtl_device, RTL_CHIPCMD) & RTL_CMD_RST) {
        klog("ZEROOS: net0: rtl8139 reset timed out.");
        return -1;
    }
    for (i = 0; i < 6U; ++i)
        rtl_device.mac[i] = rtl_read8(&rtl_device, RTL_MAC0 + i);
    /* A zero MAC means the register window is not answering; bringing the
     * interface up would produce frames nobody can reply to. */
    if (rtl_device.mac[0] == 0U && rtl_device.mac[1] == 0U &&
        rtl_device.mac[2] == 0U && rtl_device.mac[3] == 0U &&
        rtl_device.mac[4] == 0U && rtl_device.mac[5] == 0U) {
        klog("ZEROOS: net0: rtl8139 MAC read back as all zeros; "
             "register window not responding.");
        rtl_device.present = 0;
        return -1;
    }

    rtl_device.rx_buf = (uint8_t *)page_alloc_contiguous(RTL_RX_PAGES);
    if (!rtl_device.rx_buf) {
        klog("ZEROOS: net0: rx ring allocation failed.");
        return -1;
    }
    memset(rtl_device.rx_buf, 0, RTL_RX_PAGES * ZEROOS_PAGE_SIZE);
    for (i = 0; i < RTL_TX_DESCS; ++i) {
        rtl_device.tx_buf[i] = (uint8_t *)page_alloc_zero();
        if (!rtl_device.tx_buf[i]) {
            klog("ZEROOS: net0: tx buffer allocation failed.");
            rtl8139_release_buffers();
            return -1;
        }
    }

    rtl_write8(&rtl_device, RTL_CFG9346, 0xC0U);
    rtl_write8(&rtl_device, RTL_CONFIG1, 0x00U);
    rtl_write32(&rtl_device, RTL_RXBUF,
                (uint32_t)(uint64_t)(uintptr_t)rtl_device.rx_buf);
    rtl_write16(&rtl_device, RTL_RXBUFPTR, 0U);
    for (i = 0; i < RTL_TX_DESCS; ++i) {
        rtl_write32(&rtl_device, RTL_TXADDR0 + i * 4U,
                    (uint32_t)(uint64_t)(uintptr_t)rtl_device.tx_buf[i]);
        rtl_write32(&rtl_device, RTL_TXSTATUS0 + i * 4U, 0U);
    }
    rtl_write32(&rtl_device, RTL_TXCONFIG, 0x03000700U);
    rtl_write32(&rtl_device, RTL_RXCONFIG,
                RTL_RCR_AAP | RTL_RCR_APM | RTL_RCR_AM | RTL_RCR_AB);
    rtl_write16(&rtl_device, RTL_INTRMASK, 0U);
    rtl_write16(&rtl_device, RTL_INTRSTATUS, 0xFFFFU);
    rtl_write8(&rtl_device, RTL_CHIPCMD, RTL_CMD_RE | RTL_CMD_TE);
    rtl_write8(&rtl_device, RTL_CFG9346, 0x00U);

    rtl_device.rx_offset = 0;
    rtl_device.tx_next = 0;
    rtl_device.present = 1;
    return 0;
}

int net_nic_probe_all(void) {
    uint32_t i;

    /* Zero-initialised in .bss; assign its policy rank before first use.
     * (tools/lock_inventory.py reads this assignment.) */
    net_lock.rank = LOCK_RANK_DEVICE;

    if (rtl_device.present)
        return 1;
    for (i = 0; i < pci_device_count(); ++i) {
        struct pci_device *pci = pci_device_at(i);

        if (!pci || pci->vendor != RTL8139_VENDOR ||
            pci->device != RTL8139_DEVICE)
            continue;
        if (rtl8139_attach(pci) != 0)
            continue;
        if (netif_init(&net_interface, "net0", 1U, rtl_device.mac, 1500U,
                       &rtl_device, rtl_transmit, net_lock_fn,
                       net_unlock_fn) != 0) {
            rtl_device.present = 0;
            continue;
        }
        net_arp_cache_init(&arp_cache);
        (void)netif_set_link(&net_interface, 1);
        klog("ZEROOS: net0: rtl8139 attached at %u:%u.%u mac=%x:%x:%x:%x:%x:%x "
             "media=0x%x.",
             pci->bus, pci->slot, pci->function, rtl_device.mac[0],
             rtl_device.mac[1], rtl_device.mac[2], rtl_device.mac[3],
             rtl_device.mac[4], rtl_device.mac[5],
             rtl_read8(&rtl_device, RTL_MEDIASTAT));
        return 1;
    }
    return 0;
}

int net_nic_attached(void) {
    return rtl_device.present;
}

/* The live interface, or NULL when no supported NIC is attached. The socket
 * bridge uses this to feed net_stack_input and to transmit. */
struct netif *net_nic_interface(void) {
    return rtl_device.present ? &net_interface : 0;
}

/* Resolve the next-hop MAC for `destination_ipv4`: direct when on-link,
 * otherwise the gateway. Returns 0 with the MAC populated, or -1 when the
 * next hop is not in the ARP cache yet (a resolution request is sent as a
 * side effect, so a retry after the reply lands succeeds). */
#define NET_NIC_SUBNET_MASK 0xFFFFFF00U
int net_nic_route_mac(uint32_t destination_ipv4, uint8_t mac_out[6]) {
    uint32_t next_hop;

    if (!rtl_device.present || !net_local_ipv4 || !mac_out ||
        destination_ipv4 == 0 || destination_ipv4 == 0xFFFFFFFFU)
        return -1;
    if ((destination_ipv4 & NET_NIC_SUBNET_MASK) ==
        (net_local_ipv4 & NET_NIC_SUBNET_MASK))
        next_hop = destination_ipv4;
    else if (net_gateway_ipv4)
        next_hop = net_gateway_ipv4;
    else
        return -1;
    if (next_hop == net_local_ipv4)
        return -1;
    if (net_arp_cache_lookup(&arp_cache, next_hop, timer_ticks(), mac_out) == 0)
        return 0;
    if (next_hop != net_gateway_ipv4 &&
        net_arp_cache_begin_resolution(&arp_cache, net_local_ipv4,
                                       net_interface.address, next_hop,
                                       timer_ticks(),
                                       timer_ticks() + 300U) == 0) {
        uint8_t request[NET_ARP_ETHERNET_FRAME_SIZE];
        int built = net_arp_build_request(net_interface.address,
                                          net_local_ipv4, next_hop, request);
        if (built > 0)
            (void)netif_send(&net_interface, request, (uint32_t)built);
    }
    return -1;
}

uint32_t net_nic_ipv4_address(void) {
    return net_local_ipv4;
}

/* ---- driver task ---- */

static void net_task(void *argument) {
    uint64_t arp_deadline = 0;
    uint32_t probe_attempts = 0;

    (void)argument;
    for (;;) {
        uint64_t now = timer_ticks();
        uint8_t buffer[NETIF_FRAME_MAX];
        uint16_t length = 0;
        uint32_t drained = 0;

        if (!rtl_device.present) {
            /* PCI enumeration runs in the storage task, so retry until it has
             * published its device table before concluding there is no NIC. */
            if (net_nic_probe_all() == 0) {
                if (++probe_attempts >= 400U) {
                    klog("ZEROOS: net0: no supported network device present; "
                         "network unavailable.");
                    task_exit();
                    return;
                }
                task_sleep_ticks(5U);
                continue;
            }
            (void)dhcp_client_start(&dhcp, net_dhcp_transaction_id(), (uint32_t)now);
            arp_deadline = now;
            klog("ZEROOS: net0: link up, starting dhcp.");
        }

        (void)rtl_receive(&rtl_device);
        while (drained < 8U &&
               netif_dequeue(&net_interface, buffer, sizeof(buffer),
                             &length) == 0) {
            net_handle_frame(buffer, length);
            ++drained;
        }

        switch (dhcp_client_tick(&dhcp, (uint32_t)now, 300U, 6U)) {
        case DHCP_ACTION_DISCOVER:
            dhcp_transmit(1U);
            break;
        case DHCP_ACTION_REQUEST:
        case DHCP_ACTION_RENEW:
        case DHCP_ACTION_REBIND:
            dhcp_transmit(3U);
            break;
        case DHCP_ACTION_EXPIRED:
            net_local_ipv4 = 0;
            net_socket_bridge_set_ipv4(0);
            net_gateway_resolved = 0;
            /* Address loss invalidates every cached next-hop mapping. */
            net_arp_cache_init(&arp_cache);
            (void)dhcp_client_start(&dhcp, dhcp.xid, (uint32_t)now);
            break;
        default:
            break;
        }

        if (net_local_ipv4 && !net_gateway_resolved &&
            (int64_t)(now - arp_deadline) >= 0) {
            arp_deadline = now + 50U;
            net_resolve_gateway();
        }
#ifdef ZEROOS_TEST_NET_PROBE
        net_probe_tick(now);
#endif
        task_sleep_ticks(2U);
    }
}

void net_start(void) {
    if (net_started)
        return;
    net_started = 1;
    (void)net_socket_bridge_init();
    if (task_create(net_task, 0, &net_task_id) != 0)
        klog("ZEROOS: net0: driver task creation failed; network unavailable.");
}
