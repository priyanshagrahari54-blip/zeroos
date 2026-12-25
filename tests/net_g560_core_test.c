#include <assert.h>
#include <stdio.h>
#include "net_g560_core.h"

int main(void) {
    /* 1. Realtek r8169/r810x TX/RX descriptor encode/decode. */
    struct r8169_desc desc;
    uint16_t len = 0;
    int csum_ok = 0;

    assert(r8169_tx_desc_init(&desc, 0x200000ULL, 1500U, 1, 1, 1, 0) == 0);
    assert((desc.opts1 & R8169_DESC_OWN) != 0U);
    assert((desc.opts1 & R8169_DESC_EOR) != 0U);
    assert((desc.opts1 & R8169_DESC_TX_IPCS) != 0U);
    assert((desc.opts1 & R8169_DESC_TX_TCPCS) != 0U);
    assert((desc.opts1 & R8169_DESC_LEN_MASK) == 1500U);

    /* Reject still-NIC-owned RX descriptor. */
    desc.opts1 = R8169_DESC_OWN | R8169_DESC_FS | R8169_DESC_LS | 64U;
    assert(r8169_rx_desc_decode(&desc, &len, &csum_ok) == -1);

    /* Valid RX packet with clean checksum. */
    desc.opts1 = R8169_DESC_FS | R8169_DESC_LS | 128U;
    assert(r8169_rx_desc_decode(&desc, &len, &csum_ok) == 0);
    assert(len == 128U && csum_ok == 1);

    /* Hardware checksum failure detected cleanly. */
    desc.opts1 = R8169_DESC_FS | R8169_DESC_LS | R8169_DESC_RX_TCPF | 128U;
    assert(r8169_rx_desc_decode(&desc, &len, &csum_ok) == 0 && csum_ok == 0);

    /* 2. Z-NAPI adaptive poll/IRQ state machine. */
    struct znapi_state napi;
    int mask = 0, unmask = 0;
    znapi_init(&napi, 64U, 8U);
    assert(znapi_on_irq(&napi, 2U, &mask) == 0 && mask == 0 && napi.polling == 0U);
    assert(znapi_on_irq(&napi, 16U, &mask) == 0 && mask == 1 && napi.polling == 1U);
    assert(znapi_on_poll_done(&napi, 64U, &unmask) == 0 && unmask == 0 && napi.polling == 1U);
    assert(znapi_on_poll_done(&napi, 12U, &unmask) == 0 && unmask == 1 && napi.polling == 0U);
    assert(napi.packets_processed == 76ULL);

    /* 3. Z-PulseNet case-insensitive DNS cache + TTL expiry. */
    struct zpulsenet_dns_cache cache;
    uint32_t ip = 0;
    zpulsenet_dns_init(&cache);
    assert(zpulsenet_dns_insert(&cache, "ZeroOS.Local", 0x0A00020FU, 1000ULL, 5000U) == 0);
    assert(zpulsenet_dns_lookup(&cache, "zeroos.local", 2000ULL, &ip) == 0 && ip == 0x0A00020FU);
    assert(zpulsenet_dns_lookup(&cache, "zeroos.local", 6000ULL, &ip) == -1); /* expired */
    assert(cache.hits == 1ULL && cache.misses == 1ULL);

    /* 4. Interactive QoS classifier. */
    assert(zpulsenet_classify_qos(1U, 0U, 64U, 0U) == ZNET_QOS_INTERACTIVE);
    assert(zpulsenet_classify_qos(17U, 53U, 96U, 0U) == ZNET_QOS_INTERACTIVE);
    assert(zpulsenet_classify_qos(17U, 27015U, 120U, 0U) == ZNET_QOS_INTERACTIVE);
    assert(zpulsenet_classify_qos(6U, 443U, 0U, 0x10U) == ZNET_QOS_INTERACTIVE);
    assert(zpulsenet_classify_qos(6U, 443U, 1400U, 0x18U) == ZNET_QOS_BULK);
    assert(zpulsenet_classify_qos(6U, 443U, 512U, 0x18U) == ZNET_QOS_NORMAL);

    /* 5. G560 TCP BDP/MSS/IW10/pacing tuner (BCM4313 HT20 & RTL810xE 100M). */
    struct znet_tcp_tune tn;
    assert(znet_tune_tcp_for_link(722U, 20U, 1500U, 1, &tn) == 0);
    assert(tn.mtu == 1500U && tn.mss == 1460U && tn.init_cwnd_segs == 10U);
    assert(tn.tcp_nodelay == 1U && tn.rcv_win_bytes <= ZNET_MAX_WIN_G560_BYTES);
    assert(tn.rcv_win_bytes >= 180000U && tn.pacing_kb_s > 8000U);
    assert(znet_tune_tcp_for_link(1000U, 100U, 1500U, 0, &tn) == 0);
    assert(tn.rcv_win_bytes == ZNET_MAX_WIN_G560_BYTES); /* capped for 2 GB RAM */

    /* 6. RX IRQ coalescing, 802.3x pause hysteresis & SW GRO coalescer. */
    struct r8169_irq_coalesce ic;
    r8169_irq_coalesce_tune(5000U, 1, &ic);
    assert(ic.rx_timer_us == 15U && ic.rx_max_pkts == 4U);
    r8169_irq_coalesce_tune(20000U, 0, &ic);
    assert(ic.rx_timer_us == 150U && ic.rx_max_pkts == 48U);
    assert(r8169_flow_control_decide(90U, 100U, 0) == 1);
    assert(r8169_flow_control_decide(60U, 100U, 1) == 0);
    assert(r8169_flow_control_decide(35U, 100U, 1) == -1);

    struct znet_gro_seg s0 = {1, 2, 443, 50000, 1000, 200, 1460, 0x10, 0};
    struct znet_gro_seg s1 = {1, 2, 443, 50000, 2460, 200, 1460, 0x10, 0};
    struct znet_gro_seg s2 = {1, 2, 443, 50000, 3920, 200, 1460, 0x11, 0}; /* FIN */
    assert(znet_gro_can_coalesce(&s0, &s1, 65535U) == 1);
    assert(znet_gro_can_coalesce(&s1, &s2, 65535U) == 0);

    puts("net-g560-core-test: PASS");
    return 0;
}
