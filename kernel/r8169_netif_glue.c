#include "r8169_netif_glue.h"

static int glue_netif_tx_cb(void *ctx, const uint8_t *frame, uint16_t length) {
    struct r8169_netif_glue *g = (struct r8169_netif_glue *)ctx;
    if (!g || !g->hw_tx || !frame || length < R8169_ETH_MIN_LEN ||
        length > R8169_ETH_MAX_LEN) {
        if (g)
            g->tx_errors++;
        return -1;
    }
    int rc = g->hw_tx(g->hw_ctx, frame, length);
    if (rc == 0)
        g->tx_submitted++;
    else
        g->tx_errors++;
    return rc;
}

int r8169_glue_init(struct r8169_netif_glue *g, uint32_t if_index,
                    const uint8_t mac[6], void *hw_ctx,
                    r8169_glue_hw_tx_fn hw_tx,
                    netif_lock_fn lock_fn, netif_unlock_fn unlock_fn) {
    if (!g || !mac)
        return -1;
    *g = (struct r8169_netif_glue){0};
    g->hw_ctx = hw_ctx;
    g->hw_tx = hw_tx;
    return netif_init(&g->iface, "eth0", if_index, mac, 1500U, g,
                      glue_netif_tx_cb, lock_fn, unlock_fn);
}

int r8169_glue_set_link(struct r8169_netif_glue *g, int up) {
    if (!g)
        return -1;
    return netif_set_link(&g->iface, up);
}

int r8169_glue_on_rx_frame(struct r8169_netif_glue *g, const uint8_t *frame,
                           uint32_t length) {
    if (!g || !frame || length < R8169_ETH_MIN_LEN || length > R8169_ETH_MAX_LEN) {
        if (g)
            g->rx_bad_frames++;
        return -1;
    }
    struct net_eth_view eth;
    if (net_ethernet_parse(frame, length, &eth) != 0) {
        g->rx_bad_frames++;
        return -1;
    }
    if (eth.ethertype == 0x0806U)
        g->rx_arp_frames++;
    else if (eth.ethertype == 0x0800U)
        g->rx_ipv4_frames++;
    else if (eth.ethertype == 0x86DDU)
        g->rx_ipv6_frames++;
    if (netif_receive(&g->iface, frame, length) != 0) {
        g->rx_bad_frames++;
        return -1;
    }
    g->rx_valid_frames++;
    return 0;
}

int r8169_glue_send_frame(struct r8169_netif_glue *g, const uint8_t *frame,
                          uint32_t length) {
    if (!g || !frame || length < R8169_ETH_MIN_LEN || length > R8169_ETH_MAX_LEN)
        return -1;
    return netif_send(&g->iface, frame, length);
}
