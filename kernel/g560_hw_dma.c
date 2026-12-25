#include "g560_hw_dma.h"
#include "dma.h"
#include "g560_hw_bind.h"
#include "g560_hw_engines.h"
#include "interrupts.h"
#include "kstring.h"
#include "memory.h"
#include "pci.h"
#include "zblackbox.h"

static struct g560_hw_dma_state dma_state;
static struct dma_owner g560_dma_owner;
static uint32_t g560_lan_rx_count;
static uint64_t g560_lan_rx_bufs[G560_LAN_RING_SIZE];
static uint32_t g560_lan_tx_page_count;
static uint64_t g560_lan_tx_pages[G560_LAN_TX_POOL_PAGES];
static struct g560_lan_binding *g560_lan_isr_ctx;
static uint64_t g560_hda_mmio_isr_va;
static volatile uint8_t g560_lan_irq_pending;
static volatile uint8_t g560_hda_irq_pending;

static int g560_identity_dma_map(void *ctx, uint64_t physical, uint64_t length,
                                 uint8_t direction, uint64_t *bus_out) {
    (void)ctx;
    (void)direction;
    if (!g560_dma_addr_is_32bit(physical, length))
        return -1;
    *bus_out = physical;
    return 0;
}

static int g560_identity_dma_unmap(void *ctx, uint64_t bus, uint64_t length,
                                   uint8_t direction) {
    (void)ctx;
    (void)bus;
    (void)length;
    (void)direction;
    return 0;
}

static struct pci_device *find_pci_bdf(uint8_t bus, uint8_t slot, uint8_t func) {
    uint32_t count = pci_device_count();
    for (uint32_t i = 0; i < count; ++i) {
        struct pci_device *d = pci_device_at(i);
        if (d && d->bus == bus && d->slot == slot && d->function == func)
            return d;
    }
    return 0;
}

static void g560_hda_isr(uint8_t irq, struct interrupt_frame *frame, void *ctx) {
    (void)irq;
    (void)frame;
    (void)ctx;
    __atomic_fetch_add(&dma_state.hda_irq_hits, 1ULL, __ATOMIC_RELAXED);
    if (g560_hda_mmio_isr_va) {
        /* W1C clear RIRBSTS.RINTFL (0x5D bit 0) to prevent IRQ storms. */
        uint8_t sts = *(volatile uint8_t *)(g560_hda_mmio_isr_va + HDA_REG_RIRBSTS);
        if (sts == 0xFFU)
            return;
        if (sts & 0x05U)
            *(volatile uint8_t *)(g560_hda_mmio_isr_va + HDA_REG_RIRBSTS) = sts;
    }
    __atomic_store_n(&g560_hda_irq_pending, 1U, __ATOMIC_RELEASE);
}

static void g560_lan_isr(uint8_t irq, struct interrupt_frame *frame, void *ctx) {
    (void)irq;
    (void)frame;
    (void)ctx;
    __atomic_fetch_add(&dma_state.lan_irq_hits, 1ULL, __ATOMIC_RELAXED);
    struct g560_lan_binding *lan = g560_lan_isr_ctx;
    if (lan && lan->mmio_va) {
        /* W1C clear Realtek ISR (0x3E) immediately. */
        uint16_t isr = *(volatile uint16_t *)(lan->mmio_va + RTL_REG_ISR);
        if (isr == 0xFFFFU)
            return;
        if (isr)
            *(volatile uint16_t *)(lan->mmio_va + RTL_REG_ISR) = isr;
        int mask_irq = 0;
        uint32_t hint = (isr & RTL_IRQ_ROK) ? ZNAPI_ENTER_POLL_THRESHOLD : 1U;
        (void)znapi_on_irq(&lan->napi, hint, &mask_irq);
        if (mask_irq)
            *(volatile uint16_t *)(lan->mmio_va + RTL_REG_IMR) = 0U;
    }
    __atomic_store_n(&g560_lan_irq_pending, 1U, __ATOMIC_RELEASE);
}

static void *alloc_zero_32bit_page(void) {
    void *p = page_alloc_below(G560_DMA_LIMIT_32BIT);
    if (!p)
        return 0;
    uint8_t *b = (uint8_t *)p;
    for (uint64_t i = 0; i < ZEROOS_PAGE_SIZE; ++i)
        b[i] = 0U;
    return p;
}

static void prepare_hda_dma(const struct g560_hw_state *hw,
                            const struct g560_boot_flags *flags) {
    if (!hw->hda.bound)
        return;
    void *corb = alloc_zero_32bit_page();
    void *rirb = alloc_zero_32bit_page();
    void *bdl = alloc_zero_32bit_page();
    void *pcm = page_alloc_contiguous(G560_HDA_PCM_PAGES);
    if (!corb || !rirb || !bdl || !pcm ||
        !g560_dma_addr_is_32bit((uint64_t)pcm,
                                G560_HDA_PCM_PAGES * ZEROOS_PAGE_SIZE)) {
        if (corb) page_free(corb);
        if (rirb) page_free(rirb);
        if (bdl) page_free(bdl);
        if (pcm) page_free_contiguous(pcm, G560_HDA_PCM_PAGES);
        klog("ZEROOS: G560 HDA DMA alloc failed (32-bit safe check).");
        return;
    }

    uint32_t bdl_count = 0;
    struct dma_mapping t_corb = {0}, t_rirb = {0}, t_bdl = {0}, t_pcm = {0};
    if (!g560_hda_corb_rirb_sizes_valid(HDA_CORB_MAX_ENTRIES * 4U,
                                        HDA_RIRB_MAX_ENTRIES * 8U) ||
        dma_map(&g560_dma_owner, (uint64_t)corb, ZEROOS_PAGE_SIZE,
                DMA_TO_DEVICE, &t_corb) != 0 ||
        dma_map(&g560_dma_owner, (uint64_t)rirb, ZEROOS_PAGE_SIZE,
                DMA_FROM_DEVICE, &t_rirb) != 0 ||
        dma_map(&g560_dma_owner, (uint64_t)bdl, ZEROOS_PAGE_SIZE,
                DMA_TO_DEVICE, &t_bdl) != 0 ||
        dma_map(&g560_dma_owner, (uint64_t)pcm,
                G560_HDA_PCM_PAGES * ZEROOS_PAGE_SIZE,
                DMA_TO_DEVICE, &t_pcm) != 0 ||
        hda_bdl_build((struct hda_bdl_entry *)bdl, HDA_BDL_MAX_ENTRIES,
                      (uint64_t)pcm, G560_HDA_PCM_TOTAL_BYTES,
                      G560_HDA_PCM_PERIOD_BYTES, &bdl_count) != 0) {
        if (t_pcm.active) (void)dma_unmap(&g560_dma_owner, &t_pcm);
        if (t_bdl.active) (void)dma_unmap(&g560_dma_owner, &t_bdl);
        if (t_rirb.active) (void)dma_unmap(&g560_dma_owner, &t_rirb);
        if (t_corb.active) (void)dma_unmap(&g560_dma_owner, &t_corb);
        page_free(corb);
        page_free(rirb);
        page_free(bdl);
        page_free_contiguous(pcm, G560_HDA_PCM_PAGES);
        klog("ZEROOS: G560 HDA DMA map/BDL build failed (cleaned up).");
        return;
    }

    dma_state.hda_corb_phys = (uint64_t)corb;
    dma_state.hda_rirb_phys = (uint64_t)rirb;
    dma_state.hda_bdl_phys = (uint64_t)bdl;
    dma_state.hda_pcm_phys = (uint64_t)pcm;
    dma_state.hda_bdl_count = bdl_count;
    dma_state.hda_dma_ready = 1U;
    g560_hda_mmio_isr_va = hw->hda.mmio_va;

    if (g560_feature_enabled(flags, G560_FLAG_NO_MSI) && pci_msi_supported()) {
        struct pci_device *dev =
            find_pci_bdf(hw->hda.bus, hw->hda.slot, hw->hda.func);
        int vec = irq_vector_alloc(g560_hda_isr, 0);
        if (dev && vec >= 0 && pci_enable_msi(dev, (uint8_t)vec) == 0)
            dma_state.hda_msi_vector = vec;
        else if (vec >= 0)
            (void)irq_vector_free(vec);
    }

    klog("ZEROOS: G560 HDA DMA ready (bdl=%u period=%uB total=%uB msi_vec=%d).",
         dma_state.hda_bdl_count, G560_HDA_PCM_PERIOD_BYTES,
         G560_HDA_PCM_TOTAL_BYTES, dma_state.hda_msi_vector);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x30U,
                            dma_state.hda_bdl_phys,
                            (uint64_t)(dma_state.hda_msi_vector + 1));
}

static void free_lan_rx_bufs(void) {
    for (uint32_t i = 0; i < g560_lan_rx_count; ++i) {
        if (g560_lan_rx_bufs[i]) {
            page_free((void *)g560_lan_rx_bufs[i]);
            g560_lan_rx_bufs[i] = 0ULL;
        }
    }
    g560_lan_rx_count = 0U;
}

static void free_lan_tx_pages(void) {
    for (uint32_t i = 0; i < g560_lan_tx_page_count; ++i) {
        if (g560_lan_tx_pages[i]) {
            page_free((void *)g560_lan_tx_pages[i]);
            g560_lan_tx_pages[i] = 0ULL;
        }
    }
    g560_lan_tx_page_count = 0U;
}

static void prepare_lan_dma(struct g560_hw_state *hw,
                            const struct g560_boot_flags *flags) {
    if (!hw->lan.bound)
        return;
    void *rx_ring = alloc_zero_32bit_page();
    void *tx_ring = alloc_zero_32bit_page();
    if (!rx_ring || !tx_ring) {
        if (rx_ring) page_free(rx_ring);
        if (tx_ring) page_free(tx_ring);
        klog("ZEROOS: G560 LAN DMA ring alloc failed.");
        return;
    }

    g560_lan_rx_count = 0U;
    for (uint32_t i = 0; i < G560_LAN_RING_SIZE; ++i) {
        void *buf = alloc_zero_32bit_page();
        if (!buf)
            break;
        g560_lan_rx_bufs[g560_lan_rx_count++] = (uint64_t)buf;
    }
    /* Allocate compact half-page-packed TX pool (< 4 GiB, 2 slots/page). */
    g560_lan_tx_page_count = 0U;
    for (uint32_t i = 0; i < G560_LAN_TX_POOL_PAGES; ++i) {
        void *pg = alloc_zero_32bit_page();
        if (!pg)
            break;
        g560_lan_tx_pages[g560_lan_tx_page_count++] = (uint64_t)pg;
    }

    struct dma_mapping t_rx = {0}, t_tx = {0};
    if (g560_lan_rx_count == 0U || g560_lan_tx_page_count == 0U ||
        g560_r8169_build_rx_ring((struct r8169_desc *)rx_ring,
                                 g560_lan_rx_count, g560_lan_rx_bufs,
                                 G560_LAN_RX_BUF_BYTES) != 0 ||
        dma_map(&g560_dma_owner, (uint64_t)rx_ring, ZEROOS_PAGE_SIZE,
                DMA_BIDIRECTIONAL, &t_rx) != 0 ||
        dma_map(&g560_dma_owner, (uint64_t)tx_ring, ZEROOS_PAGE_SIZE,
                DMA_BIDIRECTIONAL, &t_tx) != 0) {
        if (t_tx.active) (void)dma_unmap(&g560_dma_owner, &t_tx);
        if (t_rx.active) (void)dma_unmap(&g560_dma_owner, &t_rx);
        free_lan_tx_pages();
        free_lan_rx_bufs();
        page_free(rx_ring);
        page_free(tx_ring);
        klog("ZEROOS: G560 LAN DMA setup failed (cleaned up).");
        return;
    }

    dma_state.lan_rx_ring_phys = (uint64_t)rx_ring;
    dma_state.lan_tx_ring_phys = (uint64_t)tx_ring;
    dma_state.lan_rx_count = g560_lan_rx_count;
    dma_state.lan_tx_pages = g560_lan_tx_page_count;
    dma_state.lan_dma_ready = 1U;
    g560_lan_isr_ctx = &hw->lan;

    if (g560_feature_enabled(flags, G560_FLAG_NO_MSI) && pci_msi_supported()) {
        struct pci_device *dev =
            find_pci_bdf(hw->lan.bus, hw->lan.slot, hw->lan.func);
        int vec = irq_vector_alloc(g560_lan_isr, 0);
        if (dev && vec >= 0 && pci_enable_msi(dev, (uint8_t)vec) == 0)
            dma_state.lan_msi_vector = vec;
        else if (vec >= 0)
            (void)irq_vector_free(vec);
    }

    klog("ZEROOS: G560 LAN DMA ready (rx=%u tx_slots=%u msi_vec=%d).",
         g560_lan_rx_count, g560_lan_tx_page_count * 2U,
         dma_state.lan_msi_vector);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x31U,
                            dma_state.lan_rx_ring_phys,
                            (uint64_t)g560_lan_rx_count);
}

static void prepare_ehci_dma(const struct g560_hw_state *hw) {
    uint32_t count = hw->ehci_count;
    if (count > G560_EHCI_MAX_CONTROLLERS)
        count = G560_EHCI_MAX_CONTROLLERS;
    uint32_t ready = 0U;
    for (uint32_t i = 0; i < count; ++i) {
        if (!hw->ehci[i].bound)
            continue;
        void *qtd_pool = alloc_zero_32bit_page();
        if (!qtd_pool) {
            klog("ZEROOS: G560 EHCI[%u] qTD pool alloc failed.", i);
            continue;
        }
        struct dma_mapping tok = {0};
        if (dma_map(&g560_dma_owner, (uint64_t)qtd_pool, ZEROOS_PAGE_SIZE,
                    DMA_BIDIRECTIONAL, &tok) != 0) {
            page_free(qtd_pool);
            continue;
        }
        struct ehci_qtd *q = (struct ehci_qtd *)qtd_pool;
        q[0].next = EHCI_QTD_TERMINATE;
        q[0].alt_next = EHCI_QTD_TERMINATE;
        dma_state.ehci_qtd_pools[i] = (uint64_t)qtd_pool;
        if (i == 0U)
            dma_state.ehci_qtd_pool_phys = (uint64_t)qtd_pool;
        ready++;
    }
    if (ready > 0U) {
        dma_state.ehci_dma_ready = 1U;
        klog("ZEROOS: G560 EHCI RMH qTD DMA ready (ctls=%u slots=%u each phys0=0x%llx).",
             ready, G560_EHCI_QTD_POOL_SLOTS,
             (unsigned long long)dma_state.ehci_qtd_pool_phys);
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x32U,
                                dma_state.ehci_qtd_pool_phys, ready);
    }
}

static void prepare_uhci_dma(const struct g560_hw_state *hw) {
    uint32_t count = hw->uhci_count;
    if (count > G560_UHCI_MAX_CONTROLLERS)
        count = G560_UHCI_MAX_CONTROLLERS;
    uint32_t ready = 0U;
    for (uint32_t i = 0; i < count; ++i) {
        if (!hw->uhci[i].io_base)
            continue;
        void *fl = alloc_zero_32bit_page();
        void *td_pool = alloc_zero_32bit_page();
        if (!fl || !td_pool) {
            if (fl) page_free(fl);
            if (td_pool) page_free(td_pool);
            klog("ZEROOS: G560 UHCI[%u] DMA alloc failed.", i);
            continue;
        }
        struct dma_mapping m_fl = {0}, m_td = {0};
        if (dma_map(&g560_dma_owner, (uint64_t)fl, ZEROOS_PAGE_SIZE,
                    DMA_BIDIRECTIONAL, &m_fl) != 0 ||
            dma_map(&g560_dma_owner, (uint64_t)td_pool, ZEROOS_PAGE_SIZE,
                    DMA_BIDIRECTIONAL, &m_td) != 0) {
            if (m_td.active) (void)dma_unmap(&g560_dma_owner, &m_td);
            if (m_fl.active) (void)dma_unmap(&g560_dma_owner, &m_fl);
            page_free(td_pool);
            page_free(fl);
            klog("ZEROOS: G560 UHCI[%u] DMA map failed (cleaned up).", i);
            continue;
        }
        /* Terminate all 1024 frame list entries so HW never chases garbage. */
        uint32_t *entries = (uint32_t *)fl;
        for (uint32_t e = 0; e < G560_UHCI_FRAME_ENTRIES; ++e)
            entries[e] = UHCI_TD_TERMINATE;
        dma_state.uhci_fl_phys[i] = (uint64_t)fl;
        dma_state.uhci_td_pool_phys[i] = (uint64_t)td_pool;
        ready++;
    }
    dma_state.uhci_ctl_count = (uint8_t)ready;
    dma_state.uhci_dma_ready = (uint8_t)(ready > 0U ? 1U : 0U);
    if (ready > 0U) {
        klog("ZEROOS: G560 UHCI DMA ready (controllers=%u, 1024-entry FL + TD pool each).",
             ready);
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x33U, ready,
                                dma_state.uhci_fl_phys[0]);
    }
}

int g560_hw_dma_init_all(const struct g560_boot_flags *flags) {
    if (dma_state.initialized)
        return 0;
    dma_state = (struct g560_hw_dma_state){0};
    dma_state.hda_msi_vector = -1;
    dma_state.lan_msi_vector = -1;
    dma_state.initialized = 1U;

    g560_ilk_build_gamma_lut(dma_state.ilk_gamma_lut, 100U, 100U, 100U);
    dma_state.ilk_lut_ready = 1U;

    struct g560_hw_state *hw = g560_hw_state_mut();
    if (!hw || !hw->initialized || hw->safe_mode_skipped)
        return 0;
    if (dma_owner_init(&g560_dma_owner, 0x6560U, 0,
                       g560_identity_dma_map, g560_identity_dma_unmap) != 0)
        return -1;

    prepare_hda_dma(hw, flags);
    prepare_lan_dma(hw, flags);
    prepare_ehci_dma(hw);
    prepare_uhci_dma(hw);
    return 0;
}

const struct g560_hw_dma_state *g560_hw_dma_state_get(void) {
    return &dma_state;
}

uint32_t g560_lan_rx_ring_count(void) {
    return g560_lan_rx_count;
}

uint32_t g560_lan_tx_slot_count(void) {
    uint32_t slots = g560_lan_tx_page_count * 2U;
    return slots > G560_LAN_RING_SIZE ? G560_LAN_RING_SIZE : slots;
}

uint64_t g560_lan_tx_slot_phys(uint32_t slot) {
    if (g560_lan_tx_page_count == 0U)
        return 0ULL;
    uint32_t max_slots = g560_lan_tx_page_count * 2U;
    uint32_t idx = slot % max_slots;
    uint32_t pg = idx >> 1;
    return g560_lan_tx_pages[pg] + g560_tx_slot_offset_in_page(idx);
}

uint64_t g560_uhci_fl_phys(uint32_t idx) {
    if (idx >= G560_UHCI_MAX_CONTROLLERS)
        return 0ULL;
    return dma_state.uhci_fl_phys[idx];
}

uint64_t g560_uhci_td_pool_phys(uint32_t idx) {
    if (idx >= G560_UHCI_MAX_CONTROLLERS)
        return 0ULL;
    return dma_state.uhci_td_pool_phys[idx];
}

int g560_lan_consume_irq_pending(void) {
    return __atomic_exchange_n(&g560_lan_irq_pending, 0U, __ATOMIC_ACQ_REL) != 0U;
}

int g560_hda_consume_irq_pending(void) {
    return __atomic_exchange_n(&g560_hda_irq_pending, 0U, __ATOMIC_ACQ_REL) != 0U;
}
