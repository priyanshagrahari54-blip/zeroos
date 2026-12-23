#ifndef ZEROOS_G560_HW_DMA_H
#define ZEROOS_G560_HW_DMA_H

#include "types.h"
#include "g560_profile.h"
#include "hda_core.h"
#include "ehci_core.h"
#include "net_g560_core.h"
#include "i915_ironlake_core.h"
#include "uhci_usb_hid_bot.h"

/*
 * Lenovo G560 / HM55 Active DMA Ring & MSI/IRQ Data-Path Layer.
 *
 * Bridges bound G560 devices (from g560_hw_bind) to 32-bit-safe (< 4 GiB)
 * contiguous DMA buffers tracked by kernel/dma.h and MSI interrupt vectors
 * allocated via kernel/interrupts.h:
 *  - HDA: 128B-aligned CORB/RIRB/BDL + 25 ms 48 kHz stereo PCM buffer.
 *  - LAN (r8169-lite): 32-slot TX/RX descriptor rings + Z-NAPI MSI ISR.
 *  - EHCI: 32B-aligned qTD pool (128 slots in 1 page) + DMA scratch page.
 *  - Ironlake: 256-entry Pipe-A Gamma LUT staging table (eye protection).
 *
 * Safety contract:
 *  - Pure integer, zero heap, -mgeneral-regs-only compatible.
 *  - Never writes live hardware registers on unbound devices or safe=1.
 *  - Never touches active firmware GOP/VESA display BARs.
 *  - Graceful degradation under QEMU or constrained RAM.
 */

#define G560_DMA_LIMIT_32BIT     0x100000000ULL
#define G560_HDA_PCM_PERIOD_BYTES 1920U /* 48 kHz * 2 ch * 2 B * 10 ms (15 * 128 B aligned) */
#define G560_HDA_PCM_PERIODS     4U     /* 40 ms cyclic ring, 4 x 128B-aligned BDL entries */
#define G560_HDA_PCM_TOTAL_BYTES (G560_HDA_PCM_PERIOD_BYTES * G560_HDA_PCM_PERIODS) /* 7680 B */
#define G560_HDA_PCM_PAGES       2U     /* 8192 B >= 7680 B total ring */
#define G560_LAN_RING_SIZE       32U
#define G560_LAN_RX_BUF_BYTES    2048U
#define G560_LAN_TX_BUF_BYTES    2048U
#define G560_LAN_TX_POOL_PAGES   16U    /* 2 x 2048B TX slots per 4 KiB page */
#define G560_EHCI_QTD_POOL_SLOTS 128U   /* 128 * 32 B = 4096 B */
#define G560_EHCI_MAX_CONTROLLERS 2U    /* HM55 dual RMH: 3B3C + 3B34 */
#define G560_UHCI_MAX_CONTROLLERS 4U
#define G560_UHCI_FRAME_ENTRIES  1024U  /* 1024 * 4 B = 4096 B */

/* Shared pure integer helpers (host-tested in tests/g560_hw_dma_test.c). */
static inline int g560_dma_addr_is_32bit(uint64_t phys, uint64_t len) {
    if (!len || phys >= G560_DMA_LIMIT_32BIT)
        return 0;
    if (len > G560_DMA_LIMIT_32BIT - phys)
        return 0;
    return 1;
}

static inline int g560_hda_corb_rirb_sizes_valid(uint32_t corb_bytes,
                                                 uint32_t rirb_bytes) {
    if (!corb_bytes || !rirb_bytes)
        return 0;
    if ((corb_bytes & 127U) || (rirb_bytes & 127U))
        return 0;
    if (corb_bytes > HDA_CORB_MAX_ENTRIES * 4U ||
        rirb_bytes > HDA_RIRB_MAX_ENTRIES * 8U)
        return 0;
    return 1;
}

static inline int g560_r8169_build_rx_ring(struct r8169_desc *ring,
                                           uint32_t count,
                                           const uint64_t *buf_phys,
                                           uint16_t buf_len) {
    if (!ring || !buf_phys || !count || count > 256U ||
        !buf_len || buf_len > R8169_DESC_LEN_MASK)
        return -1;
    for (uint32_t i = 0; i < count; ++i) {
        if (!g560_dma_addr_is_32bit(buf_phys[i], buf_len))
            return -1;
        uint32_t opts1 = R8169_DESC_OWN | (uint32_t)buf_len;
        if (i + 1U == count)
            opts1 |= R8169_DESC_EOR;
        ring[i].opts1 = opts1;
        ring[i].opts2 = 0U;
        ring[i].addr = buf_phys[i];
    }
    return 0;
}

static inline void g560_ilk_build_gamma_lut(uint32_t out_lut[ILK_GAMMA_LUT_ENTRIES],
                                            uint32_t r_pct, uint32_t g_pct,
                                            uint32_t b_pct) {
    if (!out_lut)
        return;
    for (uint32_t i = 0; i < ILK_GAMMA_LUT_ENTRIES; ++i)
        out_lut[i] = ilk_gamma_lut_entry(i, r_pct, g_pct, b_pct);
}

static inline void g560_zblackbox_merge_streak(uint32_t saved_streak,
                                               uint8_t saved_in_progress,
                                               uint32_t threshold,
                                               uint32_t *new_streak_out,
                                               uint8_t *safe_revert_out) {
    uint32_t streak = saved_streak;
    if (saved_in_progress && streak < 0xFFFFFFFFU)
        streak++;
    if (new_streak_out)
        *new_streak_out = streak;
    if (safe_revert_out)
        *safe_revert_out = (uint8_t)(streak >= threshold ? 1U : 0U);
}

/* Pure half-page TX buffer offset helper (saves 50% RAM on 2 GB systems). */
static inline uint64_t g560_tx_slot_offset_in_page(uint32_t slot) {
    return (uint64_t)(slot & 1U) * G560_LAN_TX_BUF_BYTES;
}

#ifndef ZEROOS_HOST_TEST
struct g560_hw_dma_state {
    uint8_t initialized;
    uint8_t hda_dma_ready;
    uint8_t lan_dma_ready;
    uint8_t ehci_dma_ready;
    uint8_t uhci_dma_ready;
    uint8_t uhci_ctl_count;
    uint8_t ilk_lut_ready;
    uint8_t reserved;
    uint32_t hda_bdl_count;
    uint32_t lan_rx_count;
    uint32_t lan_tx_pages;
    int hda_msi_vector;
    int lan_msi_vector;
    uint64_t hda_irq_hits;
    uint64_t lan_irq_hits;
    uint64_t hda_corb_phys;
    uint64_t hda_rirb_phys;
    uint64_t hda_bdl_phys;
    uint64_t hda_pcm_phys;
    uint64_t lan_rx_ring_phys;
    uint64_t lan_tx_ring_phys;
    uint64_t ehci_qtd_pool_phys;
    uint64_t ehci_qtd_pools[G560_EHCI_MAX_CONTROLLERS];
    uint64_t uhci_fl_phys[G560_UHCI_MAX_CONTROLLERS];
    uint64_t uhci_td_pool_phys[G560_UHCI_MAX_CONTROLLERS];
    uint32_t ilk_gamma_lut[ILK_GAMMA_LUT_ENTRIES];
};

/* Prepare DMA rings & MSI handlers for all bound G560 devices. Idempotent. */
int g560_hw_dma_init_all(const struct g560_boot_flags *flags);

/* Read-only snapshot of prepared DMA/IRQ data-paths. */
const struct g560_hw_dma_state *g560_hw_dma_state_get(void);

/* Accessors for g560_hw_engines.c (eliminates hardcoded ring-size bugs). */
uint32_t g560_lan_rx_ring_count(void);
uint32_t g560_lan_tx_slot_count(void);
uint64_t g560_lan_tx_slot_phys(uint32_t slot);
uint64_t g560_uhci_fl_phys(uint32_t idx);
uint64_t g560_uhci_td_pool_phys(uint32_t idx);
int g560_lan_consume_irq_pending(void);
int g560_hda_consume_irq_pending(void);
#endif

#endif
