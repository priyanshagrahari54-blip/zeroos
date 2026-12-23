#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "r8169_netif_glue.h"

static uint16_t last_tx_len;
static uint64_t mock_lock(void *ctx) { (void)ctx; return 0ULL; }
static void mock_unlock(void *ctx, uint64_t state) { (void)ctx; (void)state; }
static int mock_tx(void *ctx, const uint8_t *frame, uint16_t length) {
    (void)ctx;
    (void)frame;
    last_tx_len = length;
    return 0;
}

int main(void) {
    struct r8169_netif_glue g;
    uint8_t mac[6] = {0x00U, 0x26U, 0xB9U, 0xAAU, 0xBBU, 0xCCU};
    assert(r8169_glue_init(&g, 1U, mac, 0, mock_tx, mock_lock, mock_unlock) == 0);
    assert(r8169_glue_set_link(&g, 1) == 0);

    /* 1. Valid IPv4 Ethernet frame flows cleanly into netif RX queue. */
    uint8_t frame[60];
    memset(frame, 0, sizeof(frame));
    memcpy(frame, mac, 6);
    frame[12] = 0x08U;
    frame[13] = 0x00U; /* IPv4 */
    assert(r8169_glue_on_rx_frame(&g, frame, sizeof(frame)) == 0);
    assert(g.rx_valid_frames == 1ULL && g.rx_ipv4_frames == 1ULL);

    uint8_t out[128];
    uint16_t out_len = 0U;
    assert(netif_dequeue(&g.iface, out, sizeof(out), &out_len) == 0);
    assert(out_len == sizeof(frame));

    /* 2. ARP frame counted & runt/oversize rejected. */
    frame[12] = 0x08U;
    frame[13] = 0x06U;
    assert(r8169_glue_on_rx_frame(&g, frame, sizeof(frame)) == 0);
    assert(g.rx_arp_frames == 1ULL);
    assert(r8169_glue_on_rx_frame(&g, frame, 10U) == -1);
    assert(r8169_glue_on_rx_frame(&g, frame, 2000U) == -1);
    assert(g.rx_bad_frames == 2ULL);

    /* 3. Outbound frame dispatches cleanly through mock HW TX. */
    last_tx_len = 0U;
    assert(r8169_glue_send_frame(&g, frame, 60U) == 0);
    assert(last_tx_len == 60U && g.tx_submitted == 1ULL);

    puts("r8169-netif-glue-test: PASS");
    return 0;
}
