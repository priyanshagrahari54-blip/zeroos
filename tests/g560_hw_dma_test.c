#include <assert.h>
#include <stdio.h>
#define ZEROOS_HOST_TEST 1
#include "g560_hw_dma.h"

int main(void) {
    /* 1. 32-bit DMA addressability checks (< 4 GiB, no wrap). */
    assert(g560_dma_addr_is_32bit(0x00100000ULL, 4096ULL) == 1);
    assert(g560_dma_addr_is_32bit(0xFFFFF000ULL, 4096ULL) == 1);
    assert(g560_dma_addr_is_32bit(0xFFFFF000ULL, 8192ULL) == 0);
    assert(g560_dma_addr_is_32bit(0x100000000ULL, 4096ULL) == 0);
    assert(g560_dma_addr_is_32bit(0x00100000ULL, 0ULL) == 0);

    /* 2. HDA CORB/RIRB 128B alignment & size bounds. */
    assert(g560_hda_corb_rirb_sizes_valid(1024U, 2048U) == 1);
    assert(g560_hda_corb_rirb_sizes_valid(1000U, 2048U) == 0);
    assert(g560_hda_corb_rirb_sizes_valid(2048U, 2048U) == 0);

    /* 3. Realtek r8169 RX ring build (OWN + LEN + EOR on tail). */
    struct r8169_desc ring[4];
    uint64_t bufs[4] = {0x100000ULL, 0x101000ULL, 0x102000ULL, 0x103000ULL};
    assert(g560_r8169_build_rx_ring(ring, 4U, bufs, 2048U) == 0);
    assert((ring[0].opts1 & R8169_DESC_OWN) != 0U);
    assert((ring[0].opts1 & R8169_DESC_EOR) == 0U);
    assert((ring[0].opts1 & R8169_DESC_LEN_MASK) == 2048U);
    assert((ring[3].opts1 & R8169_DESC_EOR) != 0U);
    assert(ring[2].addr == 0x102000ULL);
    bufs[1] = 0x100000000ULL;
    assert(g560_r8169_build_rx_ring(ring, 4U, bufs, 2048U) == -1);

    /* 4. Ironlake 256-entry Gamma LUT staging table (Warm night mode). */
    uint32_t lut[ILK_GAMMA_LUT_ENTRIES];
    g560_ilk_build_gamma_lut(lut, 100U, 85U, 65U);
    assert(lut[0] == 0U);
    assert(((lut[200] >> 16) & 0xFFU) == 200U);
    assert(((lut[200] >> 8) & 0xFFU) == 170U);
    assert((lut[200] & 0xFFU) == 130U);

    /* 5. Z-BlackBox persisted crash-streak merge (Z-SafeRevert threshold = 2). */
    uint32_t streak = 0;
    uint8_t revert = 0;
    g560_zblackbox_merge_streak(0U, 1U, 2U, &streak, &revert);
    assert(streak == 1U && revert == 0U);
    g560_zblackbox_merge_streak(1U, 1U, 2U, &streak, &revert);
    assert(streak == 2U && revert == 1U);
    g560_zblackbox_merge_streak(2U, 0U, 2U, &streak, &revert);
    assert(streak == 2U && revert == 1U);

    /* 6. Half-page TX buffer packing offset (2 x 2048B slots per 4 KiB page). */
    assert(g560_tx_slot_offset_in_page(0U) == 0ULL);
    assert(g560_tx_slot_offset_in_page(1U) == 2048ULL);
    assert(g560_tx_slot_offset_in_page(2U) == 0ULL);
    assert(g560_tx_slot_offset_in_page(31U) == 2048ULL);

    /* 7. HDA 10 ms cyclic PCM ring invariants (fixes BDL count>=2 & 128B align). */
    assert((G560_HDA_PCM_PERIOD_BYTES % 128U) == 0U);
    assert(G560_HDA_PCM_PERIODS >= 2U);
    assert(G560_HDA_PCM_PERIODS <= HDA_BDL_MAX_ENTRIES);
    assert(G560_HDA_PCM_TOTAL_BYTES == G560_HDA_PCM_PERIOD_BYTES * G560_HDA_PCM_PERIODS);
    assert(G560_HDA_PCM_TOTAL_BYTES <= G560_HDA_PCM_PAGES * 4096U);

    puts("g560-hw-dma-test: PASS");
    return 0;
}
