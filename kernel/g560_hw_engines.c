#include "g560_hw_engines.h"
#include "audio_core.h"
#include "cpu.h"
#include "g560_hw_bind.h"
#include "g560_hw_dma.h"
#include "input.h"
#include "kstring.h"
#include "pci.h"
#include "r8169_netif_glue.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "uhci_usb_hid_bot.h"
#include "zblackbox.h"

static struct g560_hw_engines_state eng;
static struct r8169_netif_glue g560_netif;
static struct spinlock g560_netif_lock;
static struct spinlock g560_lan_tx_lock;
static struct spinlock g560_hda_lock;
static struct spinlock g560_uhci_lock;
static struct audio_ring g560_hda_pcm_ring;
static int16_t g560_hda_pcm_storage[G560_HDA_PCM_TOTAL_BYTES / 2U]; /* 3840 <= 4096 */
static uint8_t g560_uhci_prev_keys[6];
static uint8_t g560_uhci_prev_key_count;
static uint8_t g560_service_started;
static uint64_t g560_service_task_id;
static int g560_last_prochot;

static inline uint8_t mmio_r8(uint64_t va, uint32_t off) {
    return *(volatile uint8_t *)(va + off);
}
static inline void mmio_w8(uint64_t va, uint32_t off, uint8_t v) {
    *(volatile uint8_t *)(va + off) = v;
}
static inline uint16_t mmio_r16(uint64_t va, uint32_t off) {
    return *(volatile uint16_t *)(va + off);
}
static inline void mmio_w16(uint64_t va, uint32_t off, uint16_t v) {
    *(volatile uint16_t *)(va + off) = v;
}
static inline uint32_t mmio_r32(uint64_t va, uint32_t off) {
    return *(volatile uint32_t *)(va + off);
}
static inline void mmio_w32(uint64_t va, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(va + off) = v;
}
static inline void dma_store_barrier(void) {
    __asm__ volatile ("sfence" ::: "memory");
}
static inline void io_w8(uint16_t port, uint8_t v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint16_t io_r16(uint16_t port) {
    uint16_t v;
    __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void io_w16(uint16_t port, uint16_t v) {
    __asm__ volatile ("outw %0, %1" : : "a"(v), "Nd"(port));
}
static inline void io_w32(uint16_t port, uint32_t v) {
    __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}

static uint64_t netif_cb_lock(void *ctx) {
    (void)ctx;
    return spin_lock_irqsave(&g560_netif_lock);
}
static void netif_cb_unlock(void *ctx, uint64_t flags) {
    (void)ctx;
    spin_unlock_irqrestore(&g560_netif_lock, flags);
}

static int r8169_tx_frame_locked(uint64_t buf_phys, uint16_t length) {
    const struct g560_hw_state *hw = g560_hw_state_get();
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    uint32_t tx_cap = g560_lan_tx_slot_count();
    if (!eng.r8169_active || !hw->lan.mmio_va || !dma->lan_tx_ring_phys || !tx_cap)
        return -1;
    if (!g560_dma_addr_is_32bit(buf_phys, length))
        return -1;

    struct r8169_desc *tx = (struct r8169_desc *)dma->lan_tx_ring_phys;
    uint32_t idx = eng.r8169_tx_head % tx_cap;
    if (tx[idx].opts1 & R8169_DESC_OWN)
        return -1; /* ring full */
    int eor = (idx + 1U == tx_cap);
    if (r8169_tx_desc_init(&tx[idx], buf_phys, length, eor, 1, 1, 0) != 0)
        return -1;
    dma_store_barrier();
    mmio_w8(hw->lan.mmio_va, RTL_REG_TPPOLL, RTL_TPPOLL_NPQ);
    eng.r8169_tx_head = g560_r8169_ring_wrap(idx, tx_cap);
    eng.r8169_tx_packets++;
    return 0;
}

static int r8169_tx_copy_cb(void *ctx, const uint8_t *frame, uint16_t length) {
    (void)ctx;
    if (!frame || length < R8169_ETH_MIN_LEN || length > G560_LAN_TX_BUF_BYTES)
        return -1;
    uint64_t flags = spin_lock_irqsave(&g560_lan_tx_lock);
    uint32_t tx_cap = g560_lan_tx_slot_count();
    if (!tx_cap) {
        spin_unlock_irqrestore(&g560_lan_tx_lock, flags);
        return -1;
    }
    uint32_t slot = eng.r8169_tx_head % tx_cap;
    uint64_t slot_phys = g560_lan_tx_slot_phys(slot);
    if (!slot_phys) {
        spin_unlock_irqrestore(&g560_lan_tx_lock, flags);
        return -1;
    }
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    if (!dma->lan_tx_ring_phys) {
        spin_unlock_irqrestore(&g560_lan_tx_lock, flags);
        return -1;
    }
    struct r8169_desc *tx = (struct r8169_desc *)dma->lan_tx_ring_phys;
    if (tx[slot].opts1 & R8169_DESC_OWN) {
        spin_unlock_irqrestore(&g560_lan_tx_lock, flags);
        return -1; /* do not overwrite live hardware-owned TX slot */
    }
    uint8_t *dst = (uint8_t *)slot_phys;
    for (uint16_t i = 0U; i < length; ++i)
        dst[i] = frame[i];
    int rc = r8169_tx_frame_locked(slot_phys, length);
    spin_unlock_irqrestore(&g560_lan_tx_lock, flags);
    return rc;
}

static void start_r8169_engine(struct g560_hw_state *hw,
                               const struct g560_hw_dma_state *dma,
                               int safe_mode) {
    if (!hw->lan.is_realtek ||
        !g560_engine_should_arm(safe_mode, hw->lan.bound, dma->lan_dma_ready))
        return;
    uint64_t va = hw->lan.mmio_va;
    if (!va)
        return;

    /* 1. Bounded soft reset. */
    mmio_w8(va, RTL_REG_CHIPCMD, RTL_CMD_RESET);
    uint32_t i;
    for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
        if (!(mmio_r8(va, RTL_REG_CHIPCMD) & RTL_CMD_RESET))
            break;
    }
    if (i == G560_ENGINE_POLL_LIMIT) {
        klog("ZEROOS: r8169-lite reset timeout.");
        return;
    }

    /* 2. Unlock config, read 6-byte hardware MAC, program <4 GiB ring bases. */
    mmio_w8(va, RTL_REG_CFG9346, RTL_CFG9346_UNLOCK);
    for (uint32_t m = 0; m < 6U; ++m)
        eng.r8169_mac[m] = mmio_r8(va, RTL_REG_IDR0 + m);
    mmio_w32(va, RTL_REG_RDSAR_LO, (uint32_t)(dma->lan_rx_ring_phys & 0xFFFFFFFFU));
    mmio_w32(va, RTL_REG_RDSAR_HI, (uint32_t)(dma->lan_rx_ring_phys >> 32));
    mmio_w32(va, RTL_REG_TNPDS_LO, (uint32_t)(dma->lan_tx_ring_phys & 0xFFFFFFFFU));
    mmio_w32(va, RTL_REG_TNPDS_HI, (uint32_t)(dma->lan_tx_ring_phys >> 32));
    mmio_w16(va, RTL_REG_RXMAXSIZE, RTL_RX_MAX_FRAME);
    mmio_w8(va, RTL_REG_MAXTXPKT, RTL_TX_MAX_128B_UNITS);
    mmio_w8(va, RTL_REG_CHIPCMD, RTL_CMD_RX_ENABLE | RTL_CMD_TX_ENABLE);
    mmio_w32(va, RTL_REG_RXCONFIG, RTL_RXCFG_ACCEPT_DEF);
    mmio_w8(va, RTL_REG_CFG9346, RTL_CFG9346_LOCK);

    /* 3. Bind live netif glue & enable ROK/TOK/LINKCHG interrupts. */
    spinlock_init(&g560_netif_lock);
    spinlock_init(&g560_lan_tx_lock);
    (void)r8169_glue_init(&g560_netif, 2U, eng.r8169_mac, 0,
                          r8169_tx_copy_cb, netif_cb_lock, netif_cb_unlock);
    mmio_w16(va, RTL_REG_ISR, 0xFFFFU);
    mmio_w16(va, RTL_REG_IMR, RTL_IRQ_ROK | RTL_IRQ_TOK | RTL_IRQ_LINKCHG);
    eng.r8169_link_up = (uint8_t)g560_r8169_phy_link_up(mmio_r8(va, RTL_REG_PHYSTATUS));
    (void)r8169_glue_set_link(&g560_netif, eng.r8169_link_up);
    eng.r8169_active = 1U;
    klog("ZEROOS: r8169-lite engine ACTIVE mac=%02x:%02x:%02x:%02x:%02x:%02x link=%u rx_ring=%u tx_ring=%u.",
         eng.r8169_mac[0], eng.r8169_mac[1], eng.r8169_mac[2],
         eng.r8169_mac[3], eng.r8169_mac[4], eng.r8169_mac[5],
         eng.r8169_link_up, g560_lan_rx_ring_count(), g560_lan_tx_slot_count());
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x50U,
                            g560_r8169_mac_pack(eng.r8169_mac),
                            eng.r8169_link_up);
}

int g560_r8169_tx_frame(uint64_t buf_phys, uint16_t length) {
    uint64_t flags = spin_lock_irqsave(&g560_lan_tx_lock);
    int rc = r8169_tx_frame_locked(buf_phys, length);
    spin_unlock_irqrestore(&g560_lan_tx_lock, flags);
    return rc;
}

int g560_r8169_send_netif(const uint8_t *frame, uint32_t length) {
    if (!eng.r8169_active)
        return -1;
    return r8169_glue_send_frame(&g560_netif, frame, length);
}

int g560_r8169_rx_poll(uint32_t budget, uint32_t *received_out) {
    if (received_out)
        *received_out = 0U;
    struct g560_hw_state *hw = g560_hw_state_mut();
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    uint32_t ring_count = g560_lan_rx_ring_count();
    if (!eng.r8169_active || !dma->lan_rx_ring_phys || !ring_count)
        return -1;

    struct r8169_desc *rx = (struct r8169_desc *)dma->lan_rx_ring_phys;
    uint32_t done = 0U;
    while (done < budget) {
        uint32_t idx = eng.r8169_rx_head % ring_count;
        uint32_t opts1 = rx[idx].opts1;
        if (opts1 & R8169_DESC_OWN)
            break;
        uint16_t raw_len = 0U;
        int csum_ok = 0;
        if (r8169_rx_desc_decode(&rx[idx], &raw_len, &csum_ok) == 0 && csum_ok) {
            uint16_t pay_len = g560_r8169_rx_payload_len(opts1, raw_len);
            if (pay_len > 0U && rx[idx].addr)
                (void)r8169_glue_on_rx_frame(&g560_netif,
                                             (const uint8_t *)rx[idx].addr,
                                             pay_len);
        }
        uint32_t eor = (idx + 1U == ring_count) ? R8169_DESC_EOR : 0U;
        rx[idx].opts2 = 0U;
        dma_store_barrier();
        rx[idx].opts1 = R8169_DESC_OWN | eor | G560_LAN_RX_BUF_BYTES;
        eng.r8169_rx_head = g560_r8169_ring_wrap(idx, ring_count);
        eng.r8169_rx_packets++;
        done++;
    }
    if (received_out)
        *received_out = done;
    int unmask = 0;
    (void)znapi_on_poll_done(&hw->lan.napi, done, &unmask);
    if (unmask && hw->lan.mmio_va)
        mmio_w16(hw->lan.mmio_va, RTL_REG_IMR,
                 RTL_IRQ_ROK | RTL_IRQ_TOK | RTL_IRQ_LINKCHG);
    return 0;
}

static void start_hda_engine(struct g560_hw_state *hw,
                             const struct g560_hw_dma_state *dma,
                             int safe_mode) {
    if (!g560_engine_should_arm(safe_mode, hw->hda.bound, dma->hda_dma_ready))
        return;
    uint64_t va = hw->hda.mmio_va;
    if (!va)
        return;

    /* 1. Bounded controller reset (GCTL.CRST 0 -> 1). */
    mmio_w32(va, HDA_REG_GCTL, mmio_r32(va, HDA_REG_GCTL) & ~HDA_GCTL_CRST);
    uint32_t i;
    for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
        if (!(mmio_r32(va, HDA_REG_GCTL) & HDA_GCTL_CRST))
            break;
    }
    mmio_w32(va, HDA_REG_GCTL, mmio_r32(va, HDA_REG_GCTL) | HDA_GCTL_CRST);
    for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
        if (mmio_r32(va, HDA_REG_GCTL) & HDA_GCTL_CRST)
            break;
    }
    if (i == G560_ENGINE_POLL_LIMIT) {
        klog("ZEROOS: HDA GCTL.CRST exit reset timeout.");
        return;
    }

    /* 2. Stop CORB/RIRB, program <4 GiB bases, spec-exact CORBRP.RST handshake. */
    mmio_w8(va, HDA_REG_CORBCTL, 0U);
    mmio_w8(va, HDA_REG_RIRBCTL, 0U);
    mmio_w32(va, HDA_REG_CORBLBASE, (uint32_t)(dma->hda_corb_phys & 0xFFFFFFFFU));
    mmio_w32(va, HDA_REG_CORBUBASE, (uint32_t)(dma->hda_corb_phys >> 32));
    mmio_w8(va, HDA_REG_CORBSIZE, HDA_RING_SIZE_256);
    mmio_w16(va, HDA_REG_CORBWP, 0U);
    mmio_w16(va, HDA_REG_CORBRP, HDA_CORBRP_RST);
    for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
        if (mmio_r16(va, HDA_REG_CORBRP) & HDA_CORBRP_RST)
            break;
    }
    mmio_w16(va, HDA_REG_CORBRP, 0U);
    for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
        if (!(mmio_r16(va, HDA_REG_CORBRP) & HDA_CORBRP_RST))
            break;
    }

    mmio_w32(va, HDA_REG_RIRBLBASE, (uint32_t)(dma->hda_rirb_phys & 0xFFFFFFFFU));
    mmio_w32(va, HDA_REG_RIRBUBASE, (uint32_t)(dma->hda_rirb_phys >> 32));
    mmio_w8(va, HDA_REG_RIRBSIZE, HDA_RING_SIZE_256);
    mmio_w16(va, HDA_REG_RIRBWP, HDA_RIRBWP_RST);
    mmio_w8(va, HDA_REG_RIRBSTS, 0x05U); /* W1C stale status */
    mmio_w16(va, HDA_REG_RINTCNT, 1U);

    /* 3. Enable global interrupts + start CORB/RIRB. */
    mmio_w32(va, HDA_REG_INTCTL, HDA_INTCTL_GIE | HDA_INTCTL_CIE);
    mmio_w8(va, HDA_REG_CORBCTL, HDA_CORBCTL_RUN);
    mmio_w8(va, HDA_REG_RIRBCTL, HDA_RIRBCTL_RUN | HDA_RIRBCTL_INTEN);

    /* 4. Pre-program output stream 0 BDL + 48 kHz 16-bit stereo format. */
    spinlock_init(&g560_hda_lock);
    (void)audio_ring_init(&g560_hda_pcm_ring, g560_hda_pcm_storage,
                          (uint32_t)(G560_HDA_PCM_TOTAL_BYTES / 2U));
    eng.hda_last_period = 0U;
    eng.hda_oss0_off = g560_hda_oss0_offset(hw->hda.gcap);
    uint16_t fmt48 = 0U;
    (void)hda_encode_format_48k(16U, 2U, &fmt48);
    uint32_t oss = eng.hda_oss0_off;
    mmio_w32(va, oss + HDA_SD_BDPL, (uint32_t)(dma->hda_bdl_phys & 0xFFFFFFFFU));
    mmio_w32(va, oss + HDA_SD_BDPU, (uint32_t)(dma->hda_bdl_phys >> 32));
    mmio_w32(va, oss + HDA_SD_CBL, G560_HDA_PCM_TOTAL_BYTES);
    mmio_w16(va, oss + HDA_SD_LVI, (uint16_t)(dma->hda_bdl_count ? dma->hda_bdl_count - 1U : 0U));
    mmio_w16(va, oss + HDA_SD_FMT, fmt48);

    eng.hda_active = 1U;
    eng.hda_volume_pct = G560_HDA_DEFAULT_VOL_PCT;
    eng.hda_muted = 0U;
    eng.hda_hp_plugged = 0U;
    eng.hda_stream_running = 0U;
    if (hw->hda.statests != 0U) {
        eng.hda_scan_codec = 0U;
        for (uint8_t ca = 0U; ca < 4U; ++ca) {
            if (hw->hda.statests & (uint16_t)(1U << ca)) {
                eng.hda_scan_codec = ca;
                break;
            }
        }
        eng.hda_scan_state = HDA_SCAN_WAIT_VENDOR;
        (void)g560_hda_submit_verb(
            hda_encode_verb12(eng.hda_scan_codec, 0U, HDA_VERB_GET_PARAM,
                              HDA_PARAM_VENDOR_ID));
    }

    klog("ZEROOS: HDA engine ACTIVE oss0=0x%x fmt=0x%x corb/rirb running.",
         eng.hda_oss0_off, fmt48);
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x51U,
                            eng.hda_oss0_off, fmt48);
}

int g560_hda_submit_verb(uint32_t verb) {
    struct g560_hw_state *hw = g560_hw_state_mut();
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    if (!eng.hda_active || !hw->hda.mmio_va || !dma->hda_corb_phys)
        return -1;
    uint64_t flags = spin_lock_irqsave(&g560_hda_lock);
    /* Sync hardware CORBRP so the ring never stalls full after 255 verbs. */
    if (hw->hda.corb.entries > 0U)
        hw->hda.corb.rp = (uint16_t)(
            (mmio_r16(hw->hda.mmio_va, HDA_REG_CORBRP) & 0xFFU) %
            hw->hda.corb.entries);
    uint16_t slot = 0U;
    if (hda_corb_push_slot(&hw->hda.corb, &slot) != 0) {
        spin_unlock_irqrestore(&g560_hda_lock, flags);
        return -1;
    }
    uint32_t *corb = (uint32_t *)dma->hda_corb_phys;
    corb[slot] = verb;
    dma_store_barrier();
    mmio_w16(hw->hda.mmio_va, HDA_REG_CORBWP, hw->hda.corb.wp);
    eng.hda_verbs_sent++;
    spin_unlock_irqrestore(&g560_hda_lock, flags);
    return 0;
}

int g560_hda_poll_rirb(uint32_t *response_out, int *is_unsol_out, uint8_t *tag_out) {
    const struct g560_hw_state *hw = g560_hw_state_get();
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    if (!eng.hda_active || !hw->hda.mmio_va || !dma->hda_rirb_phys)
        return -1;
    uint64_t flags = spin_lock_irqsave(&g560_hda_lock);
    uint16_t wp = (uint16_t)(mmio_r16(hw->hda.mmio_va, HDA_REG_RIRBWP) & 0xFFU);
    if ((uint16_t)eng.hda_rirb_rp == wp) {
        spin_unlock_irqrestore(&g560_hda_lock, flags);
        return 0;
    }
    eng.hda_rirb_rp = (eng.hda_rirb_rp + 1U) & 0xFFU;
    const struct hda_rirb_entry *rirb = (const struct hda_rirb_entry *)dma->hda_rirb_phys;
    uint8_t codec = 0U, tag = 0U;
    int unsol = 0;
    uint32_t payload = 0U;
    int rc = hda_rirb_decode(&rirb[eng.hda_rirb_rp], &codec, &unsol, &tag, &payload);
    if (rc != 0) {
        spin_unlock_irqrestore(&g560_hda_lock, flags);
        return -1;
    }
    uint8_t sts = mmio_r8(hw->hda.mmio_va, HDA_REG_RIRBSTS);
    if (sts & 0x05U)
        mmio_w8(hw->hda.mmio_va, HDA_REG_RIRBSTS, sts);
    int first_vendor = 0;
    uint8_t scan_next_state = HDA_SCAN_IDLE;
    uint32_t scan_next_verb = 0U;
    int scan_finished = 0;
    if (!unsol) {
        uint8_t cur_nid = (uint8_t)(eng.hda_afg_start_nid + eng.hda_scan_idx);
        switch (eng.hda_scan_state) {
        case HDA_SCAN_WAIT_VENDOR:
            if (payload != 0U) {
                eng.hda_codec_vendor = payload;
                first_vendor = 1;
                eng.hda_scan_state = HDA_SCAN_WAIT_SUBNODES;
                scan_next_state = HDA_SCAN_WAIT_SUBNODES;
                scan_next_verb = hda_encode_verb12(
                    codec, 1U, HDA_VERB_GET_PARAM, HDA_PARAM_SUB_NODE_COUNT);
            }
            break;
        case HDA_SCAN_WAIT_SUBNODES: {
            uint8_t sn = 0U, cnt = 0U;
            hda_decode_sub_node_count(payload, &sn, &cnt);
            eng.hda_afg_start_nid = sn;
            eng.hda_afg_node_count = g560_hda_clamp_scan_count(cnt);
            eng.hda_scan_idx = 0U;
            if (eng.hda_afg_node_count > 0U) {
                eng.hda_scan_state = HDA_SCAN_WAIT_AWC;
                scan_next_state = HDA_SCAN_WAIT_AWC;
                scan_next_verb = hda_encode_verb12(
                    codec, eng.hda_afg_start_nid, HDA_VERB_GET_PARAM,
                    HDA_PARAM_AUDIO_WIDGET_CAP);
            } else {
                eng.hda_scan_state = HDA_SCAN_DONE;
                scan_finished = 1;
            }
            break;
        }
        case HDA_SCAN_WAIT_AWC: {
            uint8_t wtype = hda_decode_widget_type(payload);
            if (wtype == HDA_WIDGET_TYPE_AUDIO_OUT && !eng.hda_dac_nid)
                eng.hda_dac_nid = cur_nid;
            if (wtype == HDA_WIDGET_TYPE_PIN_COMPLEX) {
                eng.hda_scan_state = HDA_SCAN_WAIT_PINCFG;
                scan_next_state = HDA_SCAN_WAIT_PINCFG;
                scan_next_verb = hda_encode_verb12(
                    codec, cur_nid, HDA_VERB_GET_CONFIG_DEF, 0x00U);
            } else {
                eng.hda_scan_idx++;
                if (eng.hda_scan_idx < eng.hda_afg_node_count) {
                    scan_next_state = HDA_SCAN_WAIT_AWC;
                    scan_next_verb = hda_encode_verb12(
                        codec, (uint8_t)(eng.hda_afg_start_nid + eng.hda_scan_idx),
                        HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP);
                } else {
                    eng.hda_scan_state = HDA_SCAN_DONE;
                    scan_finished = 1;
                }
            }
            break;
        }
        case HDA_SCAN_WAIT_PINCFG: {
            enum hda_pin_role role = hda_classify_pin_default(payload);
            if (role == HDA_PIN_ROLE_SPEAKER_INT && !eng.hda_pin_spk_nid)
                eng.hda_pin_spk_nid = cur_nid;
            else if (role == HDA_PIN_ROLE_HEADPHONE_OUT && !eng.hda_pin_hp_nid)
                eng.hda_pin_hp_nid = cur_nid;
            else if (role == HDA_PIN_ROLE_MIC_INT && !eng.hda_pin_mic_int_nid)
                eng.hda_pin_mic_int_nid = cur_nid;
            else if (role == HDA_PIN_ROLE_MIC_EXT && !eng.hda_pin_mic_ext_nid)
                eng.hda_pin_mic_ext_nid = cur_nid;
            else if (role == HDA_PIN_ROLE_HDMI_OUT && !eng.hda_pin_hdmi_nid)
                eng.hda_pin_hdmi_nid = cur_nid;
            eng.hda_scan_idx++;
            if (eng.hda_scan_idx < eng.hda_afg_node_count) {
                eng.hda_scan_state = HDA_SCAN_WAIT_AWC;
                scan_next_state = HDA_SCAN_WAIT_AWC;
                scan_next_verb = hda_encode_verb12(
                    codec, (uint8_t)(eng.hda_afg_start_nid + eng.hda_scan_idx),
                    HDA_VERB_GET_PARAM, HDA_PARAM_AUDIO_WIDGET_CAP);
            } else {
                eng.hda_scan_state = HDA_SCAN_DONE;
                scan_finished = 1;
            }
            break;
        }
        default:
            break;
        }
    }
    uint8_t spk_nid = eng.hda_pin_spk_nid;
    uint8_t hp_nid = eng.hda_pin_hp_nid;
    uint8_t mic_int_nid = eng.hda_pin_mic_int_nid;
    uint8_t mic_ext_nid = eng.hda_pin_mic_ext_nid;
    uint8_t hdmi_nid = eng.hda_pin_hdmi_nid;
    uint8_t dac_nid = eng.hda_dac_nid;
    int pin_sense_reply = 0;
    if (!unsol && eng.hda_scan_state == HDA_SCAN_DONE &&
        eng.hda_pin_sense_pending) {
        eng.hda_pin_sense_pending = 0U;
        pin_sense_reply = 1;
    }
    spin_unlock_irqrestore(&g560_hda_lock, flags);

    if (unsol) {
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x53U,
                                ((uint64_t)codec << 8) | tag, payload);
        if (tag == G560_HDA_HP_UNSOL_TAG && hp_nid) {
            uint64_t f2 = spin_lock_irqsave(&g560_hda_lock);
            eng.hda_pin_sense_pending = 1U;
            spin_unlock_irqrestore(&g560_hda_lock, f2);
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, hp_nid, HDA_VERB_GET_PIN_SENSE, 0x00U));
        }
    } else if (pin_sense_reply) {
        int plugged = (payload & HDA_PIN_SENSE_PRESENCE) != 0U;
        (void)g560_hda_set_hp_route(plugged);
    } else if (first_vendor) {
        klog("ZEROOS: HDA codec%u vendor_id=0x%08x (%s).",
             codec, payload, g560_hda_codec_name(payload));
    }
    if (scan_next_state != HDA_SCAN_IDLE && scan_next_verb != 0U)
        (void)g560_hda_submit_verb(scan_next_verb);
    if (scan_finished) {
        /* Wake DAC (D0, stream 1 ch 0, 48 kHz 16-bit stereo) & pin controls. */
        if (dac_nid) {
            uint16_t fmt48 = 0U;
            (void)hda_encode_format_48k(16U, 2U, &fmt48);
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, dac_nid, HDA_VERB_SET_POWER_STATE,
                                  HDA_POWER_D0));
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, dac_nid, HDA_VERB_SET_STREAM_CH,
                                  hda_encode_stream_ch(G560_HDA_STREAM_TAG, 0U)));
            (void)g560_hda_submit_verb(
                hda_encode_verb4(codec, dac_nid, HDA_VERB4_SET_CONV_FORMAT, fmt48));
            (void)g560_hda_set_master_volume_pct(eng.hda_volume_pct);
        }
        /* Wake EAPD amp & pin directions on Speaker/HP/Mic pins. */
        if (spk_nid) {
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, spk_nid, HDA_VERB_SET_PIN_CTL,
                                  HDA_PIN_CTRL_OUT_EN));
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, spk_nid, HDA_VERB_SET_EAPD_BTL,
                                  G560_HDA_EAPD_ENABLE));
        }
        if (hp_nid) {
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, hp_nid, HDA_VERB_SET_PIN_CTL,
                                  HDA_PIN_CTRL_OUT_EN | HDA_PIN_CTRL_HP_EN));
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, hp_nid, HDA_VERB_SET_EAPD_BTL,
                                  G560_HDA_EAPD_ENABLE));
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, hp_nid, HDA_VERB_SET_UNSOL_ENABLE,
                                  g560_hda_unsol_enable_param(G560_HDA_HP_UNSOL_TAG)));
        }
        if (mic_int_nid)
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, mic_int_nid, HDA_VERB_SET_PIN_CTL,
                                  HDA_PIN_CTRL_IN_EN));
        if (mic_ext_nid)
            (void)g560_hda_submit_verb(
                hda_encode_verb12(codec, mic_ext_nid, HDA_VERB_SET_PIN_CTL,
                                  HDA_PIN_CTRL_IN_EN));
        eng.hda_eapd_armed = (uint8_t)((spk_nid || hp_nid) ? 1U : 0U);
        klog("ZEROOS: HDA map codec%u dac=0x%x spk=0x%x hp=0x%x mic_int=0x%x mic_ext=0x%x hdmi=0x%x eapd=%u vol=%u%%.",
             codec, dac_nid, spk_nid, hp_nid, mic_int_nid, mic_ext_nid,
             hdmi_nid, eng.hda_eapd_armed, eng.hda_volume_pct);
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x57U,
                                ((uint64_t)codec << 24) | ((uint64_t)spk_nid << 16) |
                                ((uint64_t)hp_nid << 8) | mic_int_nid,
                                ((uint64_t)dac_nid << 16) |
                                ((uint64_t)mic_ext_nid << 8) | hdmi_nid);
    }
    if (response_out) *response_out = payload;
    if (is_unsol_out) *is_unsol_out = unsol;
    if (tag_out) *tag_out = tag;
    return 1;
}

static int hda_apply_dac_amp(void) {
    if (!eng.hda_active || !eng.hda_dac_nid)
        return -1;
    uint8_t gain = hda_percent_to_amp_gain(eng.hda_volume_pct,
                                           G560_HDA_SAFE_AMP_STEPS);
    uint16_t amp = hda_encode_amp_payload(1, 0, 1, 1, 0U,
                                          eng.hda_muted != 0U, gain);
    return g560_hda_submit_verb(
        hda_encode_verb4(eng.hda_scan_codec, eng.hda_dac_nid,
                         HDA_VERB4_SET_AMP_GAIN, amp));
}

int g560_hda_set_master_volume_pct(uint32_t pct) {
    eng.hda_volume_pct = g560_hda_clamp_pct(pct);
    return hda_apply_dac_amp();
}

int g560_hda_set_mute(int muted) {
    eng.hda_muted = muted ? 1U : 0U;
    return hda_apply_dac_amp();
}

int g560_hda_set_hp_route(int hp_plugged) {
    if (!eng.hda_active)
        return -1;
    eng.hda_hp_plugged = hp_plugged ? 1U : 0U;
    uint8_t ca = eng.hda_scan_codec;
    if (eng.hda_pin_spk_nid) {
        uint8_t ctl = eng.hda_hp_plugged ? 0x00U : HDA_PIN_CTRL_OUT_EN;
        (void)g560_hda_submit_verb(
            hda_encode_verb12(ca, eng.hda_pin_spk_nid, HDA_VERB_SET_PIN_CTL, ctl));
    }
    if (eng.hda_pin_hp_nid) {
        uint8_t ctl = eng.hda_hp_plugged
                          ? (HDA_PIN_CTRL_OUT_EN | HDA_PIN_CTRL_HP_EN)
                          : 0x00U;
        (void)g560_hda_submit_verb(
            hda_encode_verb12(ca, eng.hda_pin_hp_nid, HDA_VERB_SET_PIN_CTL, ctl));
    }
    klog("ZEROOS: HDA route -> %s.", eng.hda_hp_plugged ? "headphones" : "speakers");
    kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x58U,
                            eng.hda_hp_plugged, eng.hda_pin_hp_nid);
    return 0;
}

int g560_hda_set_stream_run(int run) {
    const struct g560_hw_state *hw = g560_hw_state_get();
    if (!eng.hda_active || !hw->hda.mmio_va || !eng.hda_oss0_off)
        return -1;
    uint64_t va = hw->hda.mmio_va;
    uint32_t oss = eng.hda_oss0_off;
    mmio_w8(va, oss + HDA_SD_CTL2, g560_hda_sd_ctl2_encode(G560_HDA_STREAM_TAG));
    mmio_w8(va, oss + HDA_SD_CTL, g560_hda_sd_ctl0_encode(run, run));
    eng.hda_stream_running = run ? 1U : 0U;
    return 0;
}

uint32_t g560_hda_write_pcm(const int16_t *stereo_frames, uint32_t frames) {
    if (!eng.hda_active || !stereo_frames || !frames)
        return 0U;
    uint64_t flags = spin_lock_irqsave(&g560_hda_lock);
    uint32_t wrote = audio_ring_write(&g560_hda_pcm_ring, stereo_frames, frames);
    spin_unlock_irqrestore(&g560_hda_lock, flags);
    return wrote;
}

int g560_hda_service_bdl(void) {
    const struct g560_hw_state *hw = g560_hw_state_get();
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    if (!eng.hda_active || !eng.hda_stream_running ||
        !hw->hda.mmio_va || !dma->hda_pcm_phys || !eng.hda_oss0_off)
        return 0;
    uint64_t va = hw->hda.mmio_va;
    uint32_t oss = eng.hda_oss0_off;
    uint8_t sts = mmio_r8(va, oss + HDA_SD_STS);
    if (sts & HDA_SD_STS_W1C_MASK)
        mmio_w8(va, oss + HDA_SD_STS, (uint8_t)(sts & HDA_SD_STS_W1C_MASK));
    uint32_t lpib = mmio_r32(va, oss + HDA_SD_LPIB);
    uint32_t cur_period = g560_hda_lpib_to_period(lpib,
                                                  G560_HDA_PCM_PERIOD_BYTES,
                                                  G560_HDA_PCM_PERIODS);
    int refilled = 0;
    const uint32_t period_samples = G560_HDA_PCM_PERIOD_BYTES / 2U;
    uint64_t flags = spin_lock_irqsave(&g560_hda_lock);
    while (eng.hda_last_period != cur_period) {
        uint32_t p = eng.hda_last_period;
        int16_t *dst = (int16_t *)(dma->hda_pcm_phys +
                                   (uint64_t)p * G560_HDA_PCM_PERIOD_BYTES);
        uint32_t got = audio_ring_read(&g560_hda_pcm_ring, dst, period_samples);
        if (got < period_samples) {
            /* Zero-fill tail cleanly on underrun (no static loop glitches). */
            for (uint32_t i = got; i < period_samples; ++i)
                dst[i] = 0;
            eng.hda_pcm_underruns++;
        }
        eng.hda_periods_refilled++;
        eng.hda_last_period = (p + 1U) % G560_HDA_PCM_PERIODS;
        refilled++;
    }
    spin_unlock_irqrestore(&g560_hda_lock, flags);
    if (refilled > 0)
        dma_store_barrier();
    return refilled;
}

static void start_ehci_engine(const struct g560_hw_state *hw,
                              const struct g560_hw_dma_state *dma,
                              int safe_mode) {
    if (hw->ehci_count == 0U || safe_mode || !dma->ehci_dma_ready)
        return;
    uint32_t count = hw->ehci_count;
    if (count > G560_EHCI_MAX_CONTROLLERS)
        count = G560_EHCI_MAX_CONTROLLERS;
    uint8_t active = 0U;
    for (uint32_t c = 0; c < count; ++c) {
        if (!g560_engine_should_arm(safe_mode, hw->ehci[c].bound,
                                    dma->ehci_qtd_pools[c] != 0ULL))
            continue;
        uint64_t va = hw->ehci[c].mmio_va;
        if (!va)
            continue;
        uint8_t caplen = mmio_r8(va, G560_EHCI_CAP_LENGTH);
        if (caplen < 0x10U || caplen > 0x80U)
            continue;
        uint64_t op = va + caplen;

        /* 1. Clear ASE/PSE/RS per EHCI 1.0 §2.3.1, wait HCH, then HCRESET. */
        uint32_t cmd = mmio_r32(op, EHCI_OP_USBCMD);
        cmd &= ~(EHCI_CMD_RS | EHCI_CMD_ASE | EHCI_CMD_PSE);
        mmio_w32(op, EHCI_OP_USBCMD, cmd);
        uint32_t i;
        for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
            if (mmio_r32(op, EHCI_OP_USBSTS) & EHCI_STS_HCH)
                break;
        }
        mmio_w32(op, EHCI_OP_USBCMD, EHCI_CMD_HCRESET);
        for (i = 0; i < G560_ENGINE_POLL_LIMIT; ++i) {
            if (!(mmio_r32(op, EHCI_OP_USBCMD) & EHCI_CMD_HCRESET))
                break;
        }
        if (i == G560_ENGINE_POLL_LIMIT) {
            klog("ZEROOS: EHCI[%u] HCRESET timeout.", c);
            continue;
        }

        /* 2. 32-bit DMA segment, async base, route ports (CF=1). */
        uint64_t pool = dma->ehci_qtd_pools[c];
        mmio_w32(op, EHCI_OP_CTRLDSSEG, 0U);
        mmio_w32(op, EHCI_OP_ASYNCLISTADDR, (uint32_t)(pool & 0xFFFFFFE0U));
        mmio_w32(op, EHCI_OP_USBINTR, EHCI_INTR_DEFAULT);
        mmio_w32(op, EHCI_OP_CONFIGFLAG, 1U);
        eng.ehci_active_mask |= (uint8_t)(1U << c);
        eng.ehci_active = 1U;
        active++;
        klog("ZEROOS: EHCI[%u] RMH engine ACTIVE (cf=1 ports=%u async=0x%llx).",
             c, hw->ehci[c].n_ports, (unsigned long long)pool);
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x52U,
                                ((uint64_t)c << 8) | hw->ehci[c].n_ports, pool);
    }
    if (active > 0U)
        klog("ZEROOS: HM55 EHCI total active=%u mask=0x%x.", active, eng.ehci_active_mask);
}

static struct pci_device *find_pci_bdf_eng(uint8_t bus, uint8_t slot, uint8_t func) {
    uint32_t count = pci_device_count();
    for (uint32_t i = 0; i < count; ++i) {
        struct pci_device *d = pci_device_at(i);
        if (d && d->bus == bus && d->slot == slot && d->function == func)
            return d;
    }
    return 0;
}

static void start_uhci_engines(const struct g560_hw_state *hw,
                               const struct g560_hw_dma_state *dma,
                               int safe_mode) {
    if (safe_mode || hw->uhci_count == 0U || !dma->uhci_dma_ready)
        return;
    spinlock_init(&g560_uhci_lock);
    uint32_t count = hw->uhci_count;
    if (count > G560_UHCI_MAX_CONTROLLERS)
        count = G560_UHCI_MAX_CONTROLLERS;
    uint8_t active_ctls = 0U;
    uint8_t total_conn = 0U;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t base = hw->uhci[i].io_base;
        uint64_t fl = g560_uhci_fl_phys(i);
        if (!g560_uhci_io_base_valid(base) || !g560_dma_addr_is_32bit(fl, 4096ULL))
            continue;
        struct pci_device *dev =
            find_pci_bdf_eng(hw->uhci[i].bus, hw->uhci[i].slot, hw->uhci[i].func);
        if (dev) {
            /* Enable I/O Space (bit 0) + Bus Master (bit 2); release legacy SMI. */
            uint16_t cmd = pci_config_read16(dev, 0x04U);
            pci_config_write16(dev, 0x04U, (uint16_t)(cmd | 0x0005U));
            pci_config_write16(dev, UHCI_LEGSUP_OFF, UHCI_LEGSUP_CLEAR);
        }
        uint16_t io = (uint16_t)base;
        io_w16((uint16_t)(io + UHCI_REG_USBCMD), UHCI_CMD_HCRESET);
        uint32_t p;
        for (p = 0; p < G560_ENGINE_POLL_LIMIT; ++p) {
            if (!(io_r16((uint16_t)(io + UHCI_REG_USBCMD)) & UHCI_CMD_HCRESET))
                break;
        }
        if (p == G560_ENGINE_POLL_LIMIT) {
            klog("ZEROOS: UHCI[%u] HCRESET timeout (io=0x%x).", i, base);
            continue;
        }
        io_w16((uint16_t)(io + UHCI_REG_USBINTR), 0U);
        io_w16((uint16_t)(io + UHCI_REG_FRNUM), 0U);
        io_w32((uint16_t)(io + UHCI_REG_FLBASEADD), (uint32_t)fl);
        io_w8((uint16_t)(io + UHCI_REG_SOFMOD), UHCI_SOFMOD_DEFAULT);
        io_w16((uint16_t)(io + UHCI_REG_USBCMD), UHCI_CMD_RS | UHCI_CMD_CF);

        uint8_t bm = 0U;
        for (uint8_t port = 0U; port < 2U; ++port) {
            uint16_t reg = (uint16_t)(io + g560_uhci_portsc_offset(port));
            uint16_t sc = io_r16(reg);
            if (sc & (UHCI_PORT_CSC | UHCI_PORT_PEDC))
                io_w16(reg, sc); /* W1C stale boot status flags */
            if (uhci_port_connected(sc)) {
                bm |= (uint8_t)(1U << port);
                total_conn++;
                klog("ZEROOS: UHCI[%u] port%u connected (%s).", i, (uint32_t)port + 1U,
                     uhci_port_lowspeed(sc) ? "low-speed" : "full-speed");
            }
        }
        eng.uhci_port_bitmap[i] = bm;
        eng.uhci_active_mask |= (uint8_t)(1U << i);
        active_ctls++;
    }
    eng.uhci_connected_ports = total_conn;
    if (active_ctls > 0U) {
        klog("ZEROOS: UHCI companion engines ACTIVE (ctls=%u mask=0x%x connected=%u).",
             active_ctls, eng.uhci_active_mask, total_conn);
        kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x55U,
                                eng.uhci_active_mask, total_conn);
    }
}

static void poll_uhci_hotplug(uint64_t now_ms) {
    if (!eng.uhci_active_mask)
        return;
    const struct g560_hw_state *hw = g560_hw_state_get();
    uint8_t total_conn = 0U;
    for (uint32_t i = 0; i < G560_UHCI_MAX_CONTROLLERS; ++i) {
        if (!(eng.uhci_active_mask & (1U << i)))
            continue;
        uint16_t io = (uint16_t)hw->uhci[i].io_base;
        uint8_t prev = eng.uhci_port_bitmap[i];
        uint8_t cur = 0U;
        for (uint8_t port = 0U; port < 2U; ++port) {
            uint16_t reg = (uint16_t)(io + g560_uhci_portsc_offset(port));
            uint16_t sc = io_r16(reg);
            if (sc & (UHCI_PORT_CSC | UHCI_PORT_PEDC))
                io_w16(reg, sc);
            if (uhci_port_connected(sc)) {
                cur |= (uint8_t)(1U << port);
                total_conn++;
            }
        }
        if (cur != prev) {
            eng.uhci_port_bitmap[i] = cur;
            eng.uhci_hotplug_events++;
            kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x56U,
                                    ((uint64_t)i << 8) | cur, now_ms);
        }
    }
    eng.uhci_connected_ports = total_conn;
}

int g560_uhci_submit_hid_kbd_report(const uint8_t raw[8]) {
    if (!raw)
        return -1;
    struct hid_kbd_report rep;
    if (hid_decode_kbd_boot(raw, &rep) != 0)
        return -1;
    uint8_t rel[6] = {0}, prs[6] = {0};
    uint8_t rn = 0U, pn = 0U;
    uint64_t flags = spin_lock_irqsave(&g560_uhci_lock);
    g560_uhci_kbd_diff(g560_uhci_prev_keys, g560_uhci_prev_key_count,
                       rep.keys, rep.key_count, rel, &rn, prs, &pn);
    for (uint8_t i = 0U; i < 6U; ++i)
        g560_uhci_prev_keys[i] = (i < rep.key_count) ? rep.keys[i] : 0U;
    g560_uhci_prev_key_count = rep.key_count;
    eng.uhci_hid_events += (uint64_t)(rn + pn);
    spin_unlock_irqrestore(&g560_uhci_lock, flags);
    for (uint8_t i = 0U; i < rn; ++i)
        (void)input_inject(UHCI_INPUT_DEVICE_ID, rel[i], 0U);
    for (uint8_t i = 0U; i < pn; ++i)
        (void)input_inject(UHCI_INPUT_DEVICE_ID, prs[i], 1U);
    return (int)(rn + pn);
}

int g560_uhci_build_bot_read_td(struct usb_bot_cbw *cbw_out,
                                uint64_t cbw_phys,
                                struct uhci_td *td_out,
                                uint32_t tag, uint8_t lun,
                                uint32_t lba, uint16_t blocks,
                                uint32_t block_size,
                                uint8_t dev_addr, uint8_t out_ep,
                                uint8_t toggle, int lowspeed) {
    if (!cbw_out || !td_out)
        return -1;
    if (!g560_dma_addr_is_32bit(cbw_phys, sizeof(*cbw_out)))
        return -1;
    if (usb_bot_build_read10_cbw(cbw_out, tag, lun, lba, blocks, block_size) != 0)
        return -1;
    if (uhci_td_build(td_out, UHCI_TD_TERMINATE, UHCI_TD_PID_OUT,
                      dev_addr, out_ep, toggle, cbw_phys,
                      (uint16_t)sizeof(*cbw_out), lowspeed) != 0)
        return -1;
    uint64_t flags = spin_lock_irqsave(&g560_uhci_lock);
    eng.uhci_bot_cmds_built++;
    spin_unlock_irqrestore(&g560_uhci_lock, flags);
    return 0;
}

int g560_ilk_arm_mmio(uint64_t bar0_va) {
    if (!bar0_va)
        return -1;
    eng.ilk_bar0_va = bar0_va;
    eng.ilk_mmio_armed = 1U;
    return 0;
}

int g560_ilk_apply_gamma_lut(const uint32_t lut[ILK_GAMMA_LUT_ENTRIES]) {
    if (!eng.ilk_mmio_armed || !eng.ilk_bar0_va || !lut)
        return -1;
    for (uint32_t i = 0; i < ILK_GAMMA_LUT_ENTRIES; ++i)
        mmio_w32(eng.ilk_bar0_va, ILK_LGC_PALETTE_A + i * 4U, lut[i]);
    return 0;
}

int g560_ilk_set_cursor_pos(int32_t x, int32_t y) {
    if (!eng.ilk_mmio_armed || !eng.ilk_bar0_va)
        return -1;
    mmio_w32(eng.ilk_bar0_va, ILK_CURAPOS, ilk_cursor_pos_encode(x, y));
    return 0;
}

int g560_ilk_set_backlight_pct(uint32_t pct) {
    if (!eng.ilk_mmio_armed || !eng.ilk_bar0_va)
        return -1;
    uint32_t ctl = mmio_r32(eng.ilk_bar0_va, ILK_BLC_PWM_CTL);
    uint16_t max_period = (uint16_t)(ctl >> 16);
    if (max_period == 0U)
        return -1;
    mmio_w32(eng.ilk_bar0_va, ILK_BLC_PWM_CTL,
             g560_ilk_pwm_merge_duty(ctl, max_period, pct));
    return 0;
}

int g560_ilk_flip_surface(uint64_t surf_phys, uint32_t stride_bytes) {
    if (!eng.ilk_mmio_armed || !eng.ilk_bar0_va)
        return -1;
    uint32_t sreg = 0U, streg = 0U;
    if (ilk_dspsurf_encode(surf_phys, stride_bytes, &sreg, &streg) != 0)
        return -1;
    dma_store_barrier();
    mmio_w32(eng.ilk_bar0_va, ILK_DSPASTRIDE, streg);
    mmio_w32(eng.ilk_bar0_va, ILK_DSPASURF, sreg); /* atomic flip trigger */
    return 0;
}

static void g560_runtime_service_task(void *arg) {
    (void)arg;
    uint64_t sleep_ticks = (uint64_t)(timer_frequency_hz() / 4U); /* 250 ms */
    if (!sleep_ticks)
        sleep_ticks = 1U;
    for (;;) {
        const struct g560_hw_state *hw = g560_hw_state_get();
        uint64_t now_ms = timer_monotonic_ns() / 1000000ULL;
        if (eng.r8169_active && hw->lan.mmio_va) {
            if (g560_lan_consume_irq_pending() || hw->lan.napi.polling) {
                uint32_t rx = 0U;
                (void)g560_r8169_rx_poll(ZNAPI_DEFAULT_BUDGET, &rx);
            }
            uint8_t up = (uint8_t)g560_r8169_phy_link_up(
                mmio_r8(hw->lan.mmio_va, RTL_REG_PHYSTATUS));
            if (up != eng.r8169_link_up) {
                eng.r8169_link_up = up;
                (void)r8169_glue_set_link(&g560_netif, up);
                kernel_zblackbox_record(ZBB_EVT_DRIVER_STATE, 0x54U, up, now_ms);
            }
        }
        if (eng.hda_active) {
            (void)g560_hda_service_bdl();
            if (g560_hda_consume_irq_pending()) {
                for (uint32_t i = 0; i < 16U; ++i) {
                    if (g560_hda_poll_rirb(0, 0, 0) <= 0)
                        break;
                }
            }
            uint8_t ns = 0U;
            (void)g560_hw_record_hda_idle_tick(now_ms, 0, &ns);
        }
        poll_uhci_hotplug(now_ms);
        int prochot = 0;
        if (cpu_read_bd_prochot(&prochot) == 0 && prochot != g560_last_prochot) {
            g560_last_prochot = prochot;
            kernel_zblackbox_record(ZBB_EVT_MSR_PROCHOT, (uint16_t)prochot,
                                    0x1FCULL, now_ms);
        }
        task_sleep_ticks(sleep_ticks);
    }
}

void g560_runtime_service_start(void) {
    if (g560_service_started)
        return;
    if (!eng.r8169_active && !eng.hda_active && !eng.ehci_active &&
        !eng.uhci_active_mask)
        return;
    g560_service_started = 1U;
    (void)task_create(g560_runtime_service_task, 0, &g560_service_task_id);
}

int g560_hw_engines_start_all(const struct g560_boot_flags *flags) {
    if (eng.initialized)
        return 0;
    eng = (struct g560_hw_engines_state){0};
    eng.initialized = 1U;
    int safe_mode = flags && ((flags->mask & G560_FLAG_SAFE_MODE) ||
                              (flags->mask & G560_FLAG_DISABLE_G560));
    struct g560_hw_state *hw = g560_hw_state_mut();
    const struct g560_hw_dma_state *dma = g560_hw_dma_state_get();
    if (!hw || !dma)
        return -1;
    start_r8169_engine(hw, dma, safe_mode);
    start_hda_engine(hw, dma, safe_mode);
    start_ehci_engine(hw, dma, safe_mode);
    start_uhci_engines(hw, dma, safe_mode);
    g560_runtime_service_start();
    return 0;
}

const struct g560_hw_engines_state *g560_hw_engines_state_get(void) {
    return &eng;
}
