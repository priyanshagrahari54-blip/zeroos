#include "net_g560_core.h"

int r8169_tx_desc_init(struct r8169_desc *desc, uint64_t phys_addr,
                       uint16_t length, int eor, int csum_ip,
                       int csum_tcp, int csum_udp) {
    if (!desc || length == 0U || length > R8169_DESC_LEN_MASK || phys_addr == 0ULL)
        return -1;
    uint32_t opts1 = R8169_DESC_OWN | R8169_DESC_FS | R8169_DESC_LS |
                     (uint32_t)length;
    if (eor)
        opts1 |= R8169_DESC_EOR;
    if (csum_ip)
        opts1 |= R8169_DESC_TX_IPCS;
    if (csum_tcp)
        opts1 |= R8169_DESC_TX_TCPCS;
    if (csum_udp)
        opts1 |= R8169_DESC_TX_UDPCS;
    desc->addr = phys_addr;
    desc->opts2 = 0U;
    desc->opts1 = opts1;
    return 0;
}

int r8169_rx_desc_decode(const struct r8169_desc *desc, uint16_t *len_out,
                         int *csum_ok_out) {
    if (!desc || !len_out || !csum_ok_out)
        return -1;
    if ((desc->opts1 & R8169_DESC_OWN) != 0U)
        return -1; /* still owned by NIC DMA */
    if ((desc->opts1 & (R8169_DESC_FS | R8169_DESC_LS)) !=
        (R8169_DESC_FS | R8169_DESC_LS))
        return -1; /* reject incomplete fragmented frames */
    uint16_t len = (uint16_t)(desc->opts1 & R8169_DESC_LEN_MASK);
    if (len < 14U)
        return -1;
    *len_out = len;
    *csum_ok_out = (desc->opts1 &
                    (R8169_DESC_RX_IPF | R8169_DESC_RX_UDPF | R8169_DESC_RX_TCPF)) == 0U;
    return 0;
}

void znapi_init(struct znapi_state *st, uint32_t budget, uint32_t enter_threshold) {
    if (!st)
        return;
    st->polling = 0U;
    st->reserved[0] = st->reserved[1] = st->reserved[2] = 0U;
    st->budget = budget ? budget : ZNAPI_DEFAULT_BUDGET;
    st->enter_threshold = enter_threshold ? enter_threshold : ZNAPI_ENTER_POLL_THRESHOLD;
    st->irq_events = 0ULL;
    st->poll_cycles = 0ULL;
    st->packets_processed = 0ULL;
}

int znapi_on_irq(struct znapi_state *st, uint32_t pending_packets, int *mask_irq_out) {
    if (!st || !mask_irq_out)
        return -1;
    st->irq_events++;
    if (!st->polling && pending_packets >= st->enter_threshold) {
        st->polling = 1U;
        *mask_irq_out = 1;
    } else {
        *mask_irq_out = st->polling ? 1 : 0;
    }
    return 0;
}

int znapi_on_poll_done(struct znapi_state *st, uint32_t processed, int *unmask_irq_out) {
    if (!st || !unmask_irq_out)
        return -1;
    st->poll_cycles++;
    st->packets_processed += processed;
    if (st->polling && processed < st->budget) {
        st->polling = 0U;
        *unmask_irq_out = 1; /* ring drained -> return to low-latency IRQ mode */
    } else {
        *unmask_irq_out = 0;
    }
    return 0;
}

uint64_t zpulsenet_hash_name(const char *name) {
    if (!name)
        return 0ULL;
    uint64_t h = 14695981039346656037ULL;
    for (uint32_t i = 0; i < 255U && name[i] != '\0'; ++i) {
        uint8_t c = (uint8_t)name[i];
        if (c >= 'A' && c <= 'Z')
            c = (uint8_t)(c + ('a' - 'A'));
        h ^= (uint64_t)c;
        h *= 1099511628211ULL;
    }
    return h;
}

void zpulsenet_dns_init(struct zpulsenet_dns_cache *cache) {
    if (!cache)
        return;
    for (uint32_t i = 0; i < ZPULSENET_DNS_SLOTS; ++i) {
        cache->slots[i].name_hash = 0ULL;
        cache->slots[i].ipv4 = 0U;
        cache->slots[i].valid = 0U;
        cache->slots[i].expires_ms = 0ULL;
    }
    cache->hits = 0ULL;
    cache->misses = 0ULL;
    cache->inserts = 0ULL;
}

int zpulsenet_dns_insert(struct zpulsenet_dns_cache *cache, const char *name,
                         uint32_t ipv4, uint64_t now_ms, uint32_t ttl_ms) {
    if (!cache || !name || name[0] == '\0' || ipv4 == 0U || ttl_ms == 0U)
        return -1;
    uint64_t hash = zpulsenet_hash_name(name);
    uint32_t idx = (uint32_t)(hash & (ZPULSENET_DNS_SLOTS - 1U));
    cache->slots[idx].name_hash = hash;
    cache->slots[idx].ipv4 = ipv4;
    cache->slots[idx].valid = 1U;
    cache->slots[idx].expires_ms = (now_ms > 0xFFFFFFFFFFFFFFFFULL - ttl_ms)
                                       ? 0xFFFFFFFFFFFFFFFFULL
                                       : (now_ms + ttl_ms);
    cache->inserts++;
    return 0;
}

int zpulsenet_dns_lookup(struct zpulsenet_dns_cache *cache, const char *name,
                         uint64_t now_ms, uint32_t *ipv4_out) {
    if (!cache || !name || !ipv4_out || name[0] == '\0')
        return -1;
    uint64_t hash = zpulsenet_hash_name(name);
    uint32_t idx = (uint32_t)(hash & (ZPULSENET_DNS_SLOTS - 1U));
    struct zpulsenet_dns_entry *e = &cache->slots[idx];
    if (e->valid && e->name_hash == hash && now_ms < e->expires_ms) {
        *ipv4_out = e->ipv4;
        cache->hits++;
        return 0;
    }
    cache->misses++;
    return -1;
}

enum zpulsenet_qos zpulsenet_classify_qos(uint8_t ip_proto, uint16_t dst_port,
                                          uint16_t payload_len, uint8_t tcp_flags) {
    /* ICMP (1) and DNS (53) are always interactive. */
    if (ip_proto == 1U || dst_port == 53U)
        return ZNET_QOS_INTERACTIVE;
    /* Small UDP datagrams (gaming ticks / VoIP / NTP). */
    if (ip_proto == 17U && payload_len <= 256U)
        return ZNET_QOS_INTERACTIVE;
    /* Pure TCP ACK/SYN/FIN (flags: ACK=0x10, SYN=0x02, FIN=0x01) w/ tiny payload. */
    if (ip_proto == 6U && payload_len <= 40U &&
        (tcp_flags & 0x13U) != 0U)
        return ZNET_QOS_INTERACTIVE;
    /* Large payloads default to bulk so interactive flows never starve. */
    if (payload_len >= 1200U)
        return ZNET_QOS_BULK;
    return ZNET_QOS_NORMAL;
}

int znet_tune_tcp_for_link(uint16_t link_mbps_x10, uint16_t rtt_ms,
                           uint16_t mtu, int interactive,
                           struct znet_tcp_tune *out) {
    if (!out || link_mbps_x10 == 0U)
        return -1;
    uint16_t eff_mtu = (mtu < 576U) ? 576U : (mtu > 1500U ? 1500U : mtu);
    uint16_t mss = (uint16_t)(eff_mtu - 40U);
    uint16_t eff_rtt = (rtt_ms == 0U) ? 1U : (rtt_ms > 500U ? 500U : rtt_ms);

    /* BDP (bytes) = (link_mbps * 125_000) * rtt_ms / 1000 = link_mbps_x10 * 125 * rtt_ms / 10 */
    uint32_t bdp = ((uint32_t)link_mbps_x10 * 25U * (uint32_t)eff_rtt) / 2U;
    uint32_t win = bdp * 2U; /* 2x BDP covers wireless jitter / ACK compression */
    if (win < (uint32_t)mss * 10U)
        win = (uint32_t)mss * 10U;
    if (win > ZNET_MAX_WIN_G560_BYTES)
        win = ZNET_MAX_WIN_G560_BYTES;

    out->mtu = eff_mtu;
    out->mss = mss;
    out->rcv_win_bytes = win;
    out->snd_win_bytes = win;
    out->init_cwnd_segs = 10U; /* RFC 6928 IW10 fast page/video start */
    out->tcp_nodelay = interactive ? 1U : 0U;
    /* Pacing hint = ~95% of link speed in KiB/s to cut bufferbloat. */
    uint32_t kb_s = ((uint32_t)link_mbps_x10 * 119U) / 10U;
    out->pacing_kb_s = (kb_s > 65535U) ? 65535U : (uint16_t)kb_s;
    return 0;
}

void r8169_irq_coalesce_tune(uint32_t pps_estimate, int interactive,
                             struct r8169_irq_coalesce *out)
{
    if (!out) {
        return;
    }
    if (interactive || pps_estimate < 1000U) {
        out->rx_timer_us = 15U;
        out->rx_max_pkts = 4U;
    } else if (pps_estimate < 10000U) {
        out->rx_timer_us = 60U;
        out->rx_max_pkts = 16U;
    } else {
        out->rx_timer_us = 150U;
        out->rx_max_pkts = 48U;
    }
}

int r8169_flow_control_decide(uint32_t rx_ring_used, uint32_t rx_ring_cap,
                              int paused_now)
{
    if (rx_ring_cap == 0U) {
        return 0;
    }
    if (!paused_now && rx_ring_used * 100U >= rx_ring_cap * 85U) {
        return 1;  /* Send 802.3x PAUSE (XOFF) */
    }
    if (paused_now && rx_ring_used * 100U <= rx_ring_cap * 40U) {
        return -1; /* Resume (XON) */
    }
    return 0;
}

int znet_gro_can_coalesce(const struct znet_gro_seg *head,
                          const struct znet_gro_seg *next,
                          uint32_t max_merged_bytes)
{
    if (!head || !next || head->payload_len == 0U || next->payload_len == 0U) {
        return 0;
    }
    /* Match 5-tuple, ACK, exact sequence continuity, and no FIN/SYN/RST/PSH break. */
    if (head->src_ip != next->src_ip || head->dst_ip != next->dst_ip ||
        head->src_port != next->src_port || head->dst_port != next->dst_port ||
        head->ack != next->ack || head->ecn_ce != next->ecn_ce) {
        return 0;
    }
    if ((head->tcp_flags & 0x2FU) != 0x00U || (next->tcp_flags & 0x27U) != 0x00U) {
        return 0; /* Do not merge SYN/FIN/RST/URG */
    }
    if (head->seq + (uint32_t)head->payload_len != next->seq) {
        return 0;
    }
    if ((uint32_t)head->payload_len + (uint32_t)next->payload_len > max_merged_bytes) {
        return 0;
    }
    return 1;
}
