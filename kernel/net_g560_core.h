#ifndef ZEROOS_NET_G560_CORE_H
#define ZEROOS_NET_G560_CORE_H

#include "types.h"

/*
 * Lenovo G560 Networking Fast-Path Core:
 *  1) Realtek RTL810x/8168 (r8169-lite) 16-byte DMA descriptor helpers
 *     with hardware IPv4/TCP/UDP checksum status decoding.
 *  2) Z-NAPI adaptive IRQ <-> poll state machine (instant IRQ when idle,
 *     bounded 64-packet poll budget under burst load).
 *  3) Z-PulseNet tiny lockless-ready in-RAM DNS cache (64 fixed slots,
 *     FNV-1a keyed, TTL expiry, zero heap) + interactive QoS classifier.
 */

/* Realtek r8169/r810x descriptor opts1 bits. */
#define R8169_DESC_OWN       (1U << 31)
#define R8169_DESC_EOR       (1U << 30)
#define R8169_DESC_FS        (1U << 29)
#define R8169_DESC_LS        (1U << 28)
#define R8169_DESC_LEN_MASK  0x3FFFU
#define R8169_DESC_TX_IPCS   (1U << 18)
#define R8169_DESC_TX_UDPCS  (1U << 17)
#define R8169_DESC_TX_TCPCS  (1U << 16)
#define R8169_DESC_RX_IPF    (1U << 16)
#define R8169_DESC_RX_UDPF   (1U << 15)
#define R8169_DESC_RX_TCPF   (1U << 14)

#pragma pack(push, 1)
struct r8169_desc {
    uint32_t opts1;
    uint32_t opts2;
    uint64_t addr;
};
#pragma pack(pop)

/* Z-NAPI adaptive poll/IRQ controller. */
#define ZNAPI_DEFAULT_BUDGET 64U
#define ZNAPI_ENTER_POLL_THRESHOLD 8U

struct znapi_state {
    uint8_t polling;
    uint8_t reserved[3];
    uint32_t budget;
    uint32_t enter_threshold;
    uint64_t irq_events;
    uint64_t poll_cycles;
    uint64_t packets_processed;
};

/* Z-PulseNet DNS cache & QoS. */
#define ZPULSENET_DNS_SLOTS 64U

enum zpulsenet_qos {
    ZNET_QOS_BULK = 0,        /* large TCP downloads / updates */
    ZNET_QOS_NORMAL = 1,      /* regular web/API traffic */
    ZNET_QOS_INTERACTIVE = 2  /* ICMP, DNS, small UDP gaming/VoIP, TCP ACK */
};

struct zpulsenet_dns_entry {
    uint64_t name_hash;
    uint32_t ipv4;
    uint32_t valid;
    uint64_t expires_ms;
};

struct zpulsenet_dns_cache {
    struct zpulsenet_dns_entry slots[ZPULSENET_DNS_SLOTS];
    uint64_t hits;
    uint64_t misses;
    uint64_t inserts;
};

/* Realtek descriptor builders/decoders. */
int r8169_tx_desc_init(struct r8169_desc *desc, uint64_t phys_addr,
                       uint16_t length, int eor, int csum_ip,
                       int csum_tcp, int csum_udp);
int r8169_rx_desc_decode(const struct r8169_desc *desc, uint16_t *len_out,
                         int *csum_ok_out);

/* Z-NAPI state transitions. */
void znapi_init(struct znapi_state *st, uint32_t budget, uint32_t enter_threshold);
int znapi_on_irq(struct znapi_state *st, uint32_t pending_packets, int *mask_irq_out);
int znapi_on_poll_done(struct znapi_state *st, uint32_t processed, int *unmask_irq_out);

/* Z-PulseNet DNS cache + QoS classifier. */
uint64_t zpulsenet_hash_name(const char *name);
void zpulsenet_dns_init(struct zpulsenet_dns_cache *cache);
int zpulsenet_dns_insert(struct zpulsenet_dns_cache *cache, const char *name,
                         uint32_t ipv4, uint64_t now_ms, uint32_t ttl_ms);
int zpulsenet_dns_lookup(struct zpulsenet_dns_cache *cache, const char *name,
                         uint64_t now_ms, uint32_t *ipv4_out);
enum zpulsenet_qos zpulsenet_classify_qos(uint8_t ip_proto, uint16_t dst_port,
                                          uint16_t payload_len, uint8_t tcp_flags);

/* --- G560 TCP Speed & Latency Tuner (BDP / MSS / IW10 / NoDelay) --- */
#define ZNET_MAX_WIN_G560_BYTES (256U * 1024U) /* 256 KiB safe cap for 2 GB RAM */

struct znet_tcp_tune {
    uint16_t mtu;
    uint16_t mss;
    uint32_t rcv_win_bytes;
    uint32_t snd_win_bytes;
    uint8_t init_cwnd_segs; /* RFC 6928 IW10 fast-start */
    uint8_t tcp_nodelay;    /* 1 = disable Nagle for interactive/Wi-Fi */
    uint16_t pacing_kb_s;   /* honest link cap hint in KiB/s */
};

/* Computes BDP-sized TCP buffers, MSS, IW10, and pacing hint for a link. */
int znet_tune_tcp_for_link(uint16_t link_mbps_x10, uint16_t rtt_ms,
                           uint16_t mtu, int interactive,
                           struct znet_tcp_tune *out);

/* --- Win7/10 Parity+: RX IRQ Coalescing, 802.3x Pause & SW GRO Coalescer --- */
struct r8169_irq_coalesce {
    uint16_t rx_timer_us;  /* Interrupt moderation delay */
    uint16_t rx_max_pkts;  /* Flush IRQ after N packets */
};

/* Tunes RX interrupt moderation (instant 15 us interactive vs bulk coalesced). */
void r8169_irq_coalesce_tune(uint32_t pps_estimate, int interactive,
                             struct r8169_irq_coalesce *out);

/* 802.3x PAUSE flow-control hysteresis: 1=XOFF, -1=XON, 0=unchanged. */
int r8169_flow_control_decide(uint32_t rx_ring_used, uint32_t rx_ring_cap,
                              int paused_now);

/* Returns 1 if two consecutive TCP segments can be merged via software GRO. */
struct znet_gro_seg {
    uint32_t src_ip;
    uint32_t dst_ip;
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint16_t payload_len;
    uint8_t  tcp_flags;
    uint8_t  ecn_ce;
};

int znet_gro_can_coalesce(const struct znet_gro_seg *head,
                          const struct znet_gro_seg *next,
                          uint32_t max_merged_bytes);

#endif
