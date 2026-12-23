#ifndef ZEROOS_R8169_NETIF_GLUE_H
#define ZEROOS_R8169_NETIF_GLUE_H

#include "types.h"
#include "netif.h"
#include "net_l2.h"
#include "net_g560_core.h"

/*
 * Realtek r8169-lite <-> ZeroOS netif Stack Glue (Host-Testable, Zero Heap).
 *
 * Bridges completed DMA frames from r8169-lite directly into the existing
 * certified kernel/netif.h + kernel/net_l2.h pipeline with zero L2/ARP/DHCP
 * duplication, while enforcing Ethernet frame bounds and tracking Z-NAPI
 * / QoS counters cleanly.
 */

#define R8169_ETH_MIN_LEN 14U
#define R8169_ETH_MAX_LEN 1522U

typedef int (*r8169_glue_hw_tx_fn)(void *hw_ctx, const uint8_t *frame,
                                   uint16_t length);

struct r8169_netif_glue {
    struct netif iface;
    void *hw_ctx;
    r8169_glue_hw_tx_fn hw_tx;
    uint64_t rx_valid_frames;
    uint64_t rx_bad_frames;
    uint64_t rx_arp_frames;
    uint64_t rx_ipv4_frames;
    uint64_t rx_ipv6_frames;
    uint64_t tx_submitted;
    uint64_t tx_errors;
};

int r8169_glue_init(struct r8169_netif_glue *g, uint32_t if_index,
                    const uint8_t mac[6], void *hw_ctx,
                    r8169_glue_hw_tx_fn hw_tx,
                    netif_lock_fn lock_fn, netif_unlock_fn unlock_fn);

int r8169_glue_set_link(struct r8169_netif_glue *g, int up);

/* Submit one completed RX Ethernet frame from the DMA ring into netif. */
int r8169_glue_on_rx_frame(struct r8169_netif_glue *g, const uint8_t *frame,
                           uint32_t length);

/* Send one outbound Ethernet frame through netif -> hw_tx callback. */
int r8169_glue_send_frame(struct r8169_netif_glue *g, const uint8_t *frame,
                          uint32_t length);

#endif
